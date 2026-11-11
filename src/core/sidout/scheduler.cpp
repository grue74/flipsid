// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/scheduler.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace flipsid::sidout {

namespace {

constexpr std::uint64_t backlogMask = backlogCapacity - 1;
static_assert((backlogCapacity & backlogMask) == 0);

constexpr std::uint32_t palMilliHz = 985'248'611;
constexpr std::uint32_t ntscMilliHz = 1'022'727'143;

constexpr std::uint32_t allRegisters = (std::uint32_t{1} << sidRegisterCount) - 1;
// A voice's registers, from its base ($00, $07, $0E).
constexpr std::uint8_t voiceStride = 7;
constexpr std::uint8_t regFreqLo = 0;
constexpr std::uint8_t regFreqHi = 1;
constexpr std::uint8_t regControl = 4;
// What the silence leaves at 0: frequency, control, attack/decay and sustain/release.
constexpr std::uint32_t silenceVoiceMask = 0b111'0011;
constexpr std::uint32_t silenceMask =
    silenceVoiceMask | (silenceVoiceMask << voiceStride) | (silenceVoiceMask << (2 * voiceStride));

// What an op's delay may be cut to by the drift trim. A filler keeps the write gap too:
// the write after it may have no delay of its own.
constexpr std::uint32_t trimFloor = minWriteGap;
// The most one op's delay grows by, which keeps it far inside 32 bits.
constexpr std::int64_t trimStepMax = 50'000;
// The trim's allowance doesn't pile up over a stretch with nothing to correct.
constexpr double trimBudgetMax = 200.0;

// What prime() puts into the outbox at most: the throwaway delay, and for each chip 19
// plain registers and three frequency pairs of up to four ops.
constexpr std::size_t primeOps = 1 + maxChips * (19 + voicesPerChip * 2 * maxOpsPerWrite);

constexpr std::int64_t nsPerSecond = 1'000'000'000;
// Device cycles are milliHz x ns / this.
constexpr std::uint64_t milliHzNs = 1'000'000'000'000;

std::int64_t signedDiff(std::uint64_t a, std::uint64_t b) noexcept
{
    return static_cast<std::int64_t>(a - b);
}

bool isMarker(RecordKind kind) noexcept
{
    return kind == RecordKind::Begin || kind == RecordKind::Sync;
}

} // namespace

const char* schedulerStateName(SchedulerState state) noexcept
{
    switch (state) {
    case SchedulerState::NoDevice: return "no device";
    case SchedulerState::Idle:     return "idle";
    case SchedulerState::Held:     return "held";
    case SchedulerState::Starting: return "starting";
    case SchedulerState::Playing:  return "playing";
    case SchedulerState::Ending:   return "ending";
    case SchedulerState::Ended:    return "ended";
    }
    return "?";
}

Scheduler::Scheduler(SidStream& stream, SidDevice& device)
    : stream_(stream), device_(device), backlog_(std::make_unique<SidRecord[]>(backlogCapacity))
{
    resetSeen_ = stream_.resetRequests();
}

Scheduler::~Scheduler() = default;

void Scheduler::configure(const SchedulerConfig& config)
{
    SchedulerConfig wanted = config;
    if (!(wanted.deviceHz >= minDeviceHz && wanted.deviceHz <= maxDeviceHz)) {
        wanted.deviceHz = defaultDeviceHz;
    }
    if (wanted == config_) {
        return;
    }
    // "Play on", the defaults and the tunes' choices only change which sockets play.
    const bool onlyPlan = wanted.sockets == config_.sockets && wanted.deviceHz == config_.deviceHz
                            && wanted.pitch == config_.pitch;
    config_ = wanted;
    deviceMilliHz_ = static_cast<std::uint64_t>(std::llround(config_.deviceHz * 1000.0));
    spanCycles_ = static_cast<std::uint64_t>(packageSpanNs) * deviceMilliHz_ / milliHzNs;
    if (deviceUp_ && live_) {
        if (onlyPlan) {
            // "Play on" or a default names the sockets the tune has anyway (or one with no
            // chip, or another kind of tune's): the notes that sound aren't touched.
            const SocketPlan plan = makePlan();
            if (plan.sockets == plan_.sockets) {
                plan_ = plan;
                updateStatus();
                return;
            }
        }
        // The plan and the adapter belong to the old settings: start over from a Begin.
        if (primed_) {
            halt();
        }
        live_ = false;
        needBegin_ = true;
        clearBacklog();
        stream_.requestBegin();
    }
    updateStatus();
}

void Scheduler::deviceOpened(std::int64_t nowNs)
{
    nowNs_ = nowNs;
    deviceUp_ = true;
    abortPending_ = false;
    primed_ = false;
    mapValid_ = false;
    ending_ = false;
    ended_ = false;
    live_ = false;
    needBegin_ = true;
    outboxHead_ = 0;
    outboxCount_ = 0;
    stagedCount_ = 0;
    clearBacklog();
    // The open sequence reset every socket it was given, with $18 = 0.
    for (Image& image : chip_) {
        image.fill(0);
    }
    known_.fill(allRegisters);
    inFlight_.fill(false);
    connected_ = noSocket;
    chipsReset_ = true;
    everReset_ = true;
    lastResetNs_ = nowNs;
    resetPending_ = false;
    resetSeen_ = stream_.resetRequests();
    resyncPosition(false);
    status_.deviceResult = DeviceResult::Ok;
    status_.wedged = false;
    // What the ring holds is from before the open. A Begin waiting there would start the
    // tune, and the one asked for below would start it again some ms later: an abort and
    // a silence 10 ms into the first notes (seen on the unit, bring-up run 22).
    while (stream_.drain(std::span<SidRecord>(staged_)) != 0) {
    }
    stream_.requestBegin();
    updateStatus();
    nextWakeNs_ = nowNs + schedulerTickNs;
}

void Scheduler::deviceClosed() noexcept
{
    lost(DeviceResult::NotOpen, false);
    updateStatus();
}

void Scheduler::lost(DeviceResult result, bool wedged) noexcept
{
    deviceUp_ = false;
    abortPending_ = false;
    primed_ = false;
    mapValid_ = false;
    ending_ = false;
    live_ = false;
    needBegin_ = true;
    outboxHead_ = 0;
    outboxCount_ = 0;
    clearBacklog();
    status_.deviceResult = result;
    status_.wedged = wedged;
}

// True for Ok. Busy and a lone timeout pass by themselves; anything else means the driver
// closed the unit.
bool Scheduler::deviceCall(DeviceResult result)
{
    switch (result) {
    case DeviceResult::Ok:
        return true;
    case DeviceResult::Busy:
        ++status_.busy;
        status_.deviceResult = result;
        return false;
    case DeviceResult::Timeout:
        ++status_.timeouts;
        status_.deviceResult = result;
        return false;
    default:
        lost(result, false);
        return false;
    }
}

// --- The tick ---------------------------------------------------------------------------

void Scheduler::tick(std::int64_t nowNs)
{
    nowNs_ = nowNs;
    advanceReckoning(nowNs);
    if (deviceUp_ && abortPending_) {
        finishAbort();
    }
    drainStream();
    clock_ = stream_.latestClock();
    checkReset();

    if (deviceUp_ && !abortPending_) {
        if (primed_ && !wantPlay()) {
            halt();
        }
        // Before anything new goes out: whether the device ran through what it had.
        checkUnderrun();
        pump();
        checkStuck();
        if (deviceUp_ && resetPending_ && !primed_) {
            runReset();
            pump();
        }
        if (deviceUp_ && !primed_ && wantPlay()) {
            prime();
        }
        if (deviceUp_ && primed_ && !ending_) {
            release();
        }
        flushTail();
        observeDevice();
        trimDrift();
        foldExecuted();
        if (deviceUp_ && outboxCount_ == 0 && signedDiff(x_, estX_) <= 0) {
            // Everything handed over has run.
            inFlight_.fill(false);
        }
        if (deviceUp_ && ending_ && outboxCount_ == 0 && signedDiff(x_, estX_) <= 0) {
            ending_ = false;
            ended_ = true;
            primed_ = false;
        }
    }
    updateStatus();
}

// --- The stream side --------------------------------------------------------------------

void Scheduler::drainStream()
{
    for (;;) {
        const std::size_t got =
            stream_.drain(std::span<SidRecord>(staged_).subspan(stagedCount_));
        stagedCount_ += got;
        if (!deviceUp_) {
            // Nothing can play: the ring is kept moving and a Begin is asked for when a
            // device is there again.
            stagedCount_ = 0;
        } else {
            const std::size_t used = processStaged(stagedCount_);
            std::copy(staged_.begin() + static_cast<std::ptrdiff_t>(used),
                      staged_.begin() + static_cast<std::ptrdiff_t>(stagedCount_), staged_.begin());
            stagedCount_ -= used;
        }
        if (got == 0) {
            // The ring is empty; what is left here is the front of a marker.
            return;
        }
    }
}

// Returns how many records are done with. It stops at a marker whose tail isn't there
// yet: the writer puts markers in whole, so the rest is on its way.
std::size_t Scheduler::processStaged(std::size_t count)
{
    std::size_t index = 0;
    while (index < count && deviceUp_) {
        const SidRecord& record = staged_[index];
        if (!isMarker(record.kind)) {
            processRecord(record);
            ++index;
            continue;
        }
        const std::size_t need = markerRecordCount(record);
        if (need == 0) {
            ++status_.droppedRecords;
            ++index;
            continue;
        }
        if (count - index < need) {
            break;
        }
        Marker marker;
        if (!readMarker(std::span<const SidRecord>(staged_.data() + index, need), marker)) {
            // Its Snapshot records follow and are dropped as strays.
            ++status_.droppedRecords;
            ++index;
            continue;
        }
        index += need;
        if (marker.kind == RecordKind::Begin || !live_ || needBegin_ || isNewer(marker.epoch)) {
            // Also a Sync of an epoch whose Begin never came: it carries the same state.
            startEpoch(marker);
        } else if (marker.epoch != epoch_ || stopped_) {
            ++status_.droppedRecords;
        } else if (marker.format != format_) {
            // Another model or clock: the sockets are planned again and everything is
            // written from the snapshot. No reset.
            startEpoch(marker);
        } else {
            syncEpoch(marker);
        }
    }
    return deviceUp_ ? index : count;
}

bool Scheduler::isNewer(std::uint32_t epoch) const noexcept
{
    return !live_ || static_cast<std::int32_t>(epoch - epoch_) > 0;
}

bool Scheduler::accepts(std::uint32_t epoch) const noexcept
{
    return live_ && !needBegin_ && !stopped_ && epoch == epoch_;
}

void Scheduler::processRecord(const SidRecord& record)
{
    switch (record.kind) {
    case RecordKind::Write:
        if (!accepts(record.arg) || record.chip >= format_.chips
            || record.reg > lastWriteRegister) {
            ++status_.droppedRecords;
            return;
        }
        appendWrite(record);
        return;
    case RecordKind::Clock:
        if (accepts(record.arg)) {
            rendered_ = std::max(rendered_, static_cast<std::int64_t>(record.cycle));
        }
        return;
    case RecordKind::End:
        if (accepts(record.arg)) {
            // Nothing is thrown away here: records after the end just aren't released,
            // so a Sync that revokes the end finds them still in order.
            endSet_ = true;
            endCycle_ = static_cast<std::int64_t>(record.cycle);
            rendered_ = std::max(rendered_, endCycle_);
        }
        return;
    case RecordKind::Stop:
        // A Stop of a newer epoch means its Begin was lost; this one is over all the same.
        if (live_ && !needBegin_ && (record.arg == epoch_ || isNewer(record.arg))) {
            stopped_ = true;
            endSet_ = false;
            ended_ = false;
            if (primed_) {
                halt();
            }
            clearBacklog();
        }
        return;
    case RecordKind::Snapshot:
    case RecordKind::Begin:
    case RecordKind::Sync:
        // A Snapshot away from its marker.
        ++status_.droppedRecords;
        return;
    }
}

void Scheduler::startEpoch(const Marker& marker)
{
    if (primed_) {
        halt();
    }
    if (!deviceUp_) {
        return;
    }
    epoch_ = marker.epoch;
    format_ = marker.format;
    live_ = true;
    needBegin_ = false;
    stopped_ = false;
    endSet_ = false;
    ending_ = false;
    ended_ = false;
    overflowed_ = false;
    mapValid_ = false;
    clearBacklog();
    tune_ = marker.registers;
    head_ = marker.registers;
    rendered_ = static_cast<std::int64_t>(marker.cycle);

    plan_ = makePlan();
    connectPlannedSocket();
    muteUnplayedSockets();

    // clockMilliHz is rounded; the adapter wants the exact rational, so the nearer clock.
    const std::int64_t toPal = std::llabs(static_cast<std::int64_t>(format_.clockMilliHz) - palMilliHz);
    const std::int64_t toNtsc =
        std::llabs(static_cast<std::int64_t>(format_.clockMilliHz) - ntscMilliHz);
    const C64Clock clock = toNtsc < toPal ? C64Clock::Ntsc : C64Clock::Pal;
    adapter_.configure(clock, config_.deviceHz, config_.pitch);
    const ClockRational hz = c64ClockHz(clock);
    c64Hz_ = static_cast<double>(hz.numerator) / static_cast<double>(hz.denominator);
    presentationCycles_ = std::llround(c64Hz_ * static_cast<double>(presentationDelayNs) / 1e9);
    queueTargetCycles_ = std::llround(c64Hz_ * static_cast<double>(queueTargetNs) / 1e9);
}

SocketPlan Scheduler::makePlan() const
{
    // Another unit's tune: its choice, its kind's default or the automatic unit is
    // there. Not while "Play on" holds every tune here.
    if (config_.playOn == 0 && format_.chips != 0) {
        const auto findChoice = [&](std::uint32_t subtune) {
            return std::ranges::find_if(config_.choices, [&](const TuneChoice& c) {
                return format_.tune != 0 && c.tune == format_.tune && c.subtune == subtune;
            });
        };
        auto own = findChoice(format_.subtune);
        if (own == config_.choices.end()) {
            own = findChoice(0);
        }
        std::string unit;
        if (own != config_.choices.end()) {
            unit = own->unit;
        } else {
            const SidModel model = format_.models[0];
            const bool alike = std::all_of(format_.models.begin(), format_.models.begin() + format_.chips,
                                           [&](SidModel m) { return m == model; });
            if (alike && (model == SidModel::Mos6581 || model == SidModel::Mos8580)) {
                unit = config_.defaultUnits[model == SidModel::Mos8580 ? 1 : 0][format_.chips - 1];
            }
            if (unit.empty()) {
                unit = config_.automaticUnit;
            }
        }
        if (!unit.empty()) {
            SocketPlan none;
            none.elsewhere = unit;
            return none;
        }
    }
    if (format_.chips > device_.liveSockets()) {
        SocketPlan none;
        none.dropped = format_.chips;
        none.tooMany = true;
        return none;
    }
    SocketChips usable = config_.sockets;
    for (unsigned socket = device_.socketCount(); socket < maxSockets; ++socket) {
        usable[socket] = SocketChip::NotUsed;
    }
    const std::span<const SidModel> models(format_.models.data(), format_.chips);
    // Its subtune's own, else the whole tune's.
    auto choice = std::ranges::find_if(config_.choices, [&](const TuneChoice& c) {
        return format_.tune != 0 && c.tune == format_.tune && c.subtune == format_.subtune;
    });
    if (choice == config_.choices.end()) {
        choice = std::ranges::find_if(config_.choices, [&](const TuneChoice& c) {
            return format_.tune != 0 && c.tune == format_.tune && c.subtune == 0;
        });
    }
    const auto usableSocket = [&](std::uint8_t socket) {
        return socket < maxSockets && usable[socket] != SocketChip::NotUsed;
    };
    if (choice == config_.choices.end() || format_.chips == 0 || !usableSocket(choice->sockets[0])) {
        return planSockets(models, usable, config_.playOn, config_.defaults);
    }
    // The tune's own choice (#315): its first SID as "Play on" puts one, unless the
    // on-the-fly "Play on" is set; the others where it says, whatever the models, each
    // one the plan put elsewhere trading sockets with the chip that had it.
    const std::uint8_t playOn =
        config_.playOn != 0 ? config_.playOn : static_cast<std::uint8_t>(choice->sockets[0] + 1);
    SocketPlan plan = planSockets(models, usable, playOn, config_.defaults);
    if (config_.playOn == 0) {
        plan.playOn = false;
        plan.chosen[0] = true;
    }
    for (std::size_t chip = 1; chip < format_.chips; ++chip) {
        const std::uint8_t wanted = choice->sockets[chip];
        if (!usableSocket(wanted)
            || std::find(plan.sockets.begin(), plan.sockets.begin() + chip, wanted)
                   != plan.sockets.begin() + chip) {
            continue;
        }
        const auto holder = std::find(plan.sockets.begin() + chip + 1, plan.sockets.begin() + format_.chips, wanted);
        if (holder != plan.sockets.begin() + format_.chips) {
            *holder = plan.sockets[chip];
        } else if (plan.sockets[chip] == noSocket) {
            ++plan.placed;
            --plan.dropped;
        }
        plan.sockets[chip] = wanted;
        plan.mismatch[chip] = false;
        plan.byDefault[chip] = false;
        plan.chosen[chip] = true;
    }
    return plan;
}

// The switch power-cycles the chip, so its registers are 0 afterwards, as after a reset.
// It goes behind the silence the halt queued, and the tune's start behind it: prime()
// counts what is queued.
void Scheduler::connectPlannedSocket()
{
    if (device_.liveSockets() >= device_.socketCount() || plan_.placed == 0) {
        return;
    }
    const std::uint8_t socket = plan_.sockets[0];
    if (socket == connected_ || socket >= maxSockets) {
        return;
    }
    std::array<DeviceOp, maxConnectOps> ops{};
    const std::size_t count = device_.connectOps(socket, ops);
    if (count == 0 || outboxRoom() < count) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        pushOp(ops[i]);
    }
    connected_ = socket;
    chip_[socket].fill(0);
    known_[socket] = allRegisters;
    ++status_.switches;
}

// A socket the tune left (another "Play on", another model) keeps its volume register, and
// with it the chip's own noise in the mix beside the socket that plays now: $18 = 0 there,
// behind the silence that is queued for it. A step in the volume clicks on a 6581, once
// per move; the socket that plays is never touched this way.
void Scheduler::muteUnplayedSockets()
{
    constexpr std::uint8_t regVolume = lastWriteRegister;
    for (unsigned socket = 0; socket < maxSockets; ++socket) {
        const auto s = static_cast<std::uint8_t>(socket);
        const bool plays = std::find(plan_.sockets.begin(), plan_.sockets.end(), s) != plan_.sockets.end();
        const bool zero = (known_[socket] & (std::uint32_t{1} << regVolume)) != 0
                          && chip_[socket][regVolume] == 0;
        if (socketSet(socket) && !plays && !zero) {
            // No room: it stays as it is until the next start, which looks again.
            pushOp(writeOp(sequenceWriteGap, s, regVolume, 0));
        }
    }
}

// The registers as they are now, in the running epoch and with the same chips: only what
// differs from the state the records so far add up to is written, as writes at the
// snapshot's cycle. That also makes up for records the stream lost.
void Scheduler::syncEpoch(const Marker& marker)
{
    if (endSet_) {
        // The end is revoked. If its silence is queued or has run, that goes and the
        // next prime restores the registers.
        endSet_ = false;
        if (ending_ || ended_) {
            abortQueue();
            ending_ = false;
            ended_ = false;
            if (!deviceUp_) {
                return;
            }
        }
    }
    for (std::uint8_t chip = 0; chip < format_.chips; ++chip) {
        for (std::uint8_t reg = 0; reg < sidRegisterCount; ++reg) {
            if (marker.registers[chip][reg] != head_[chip][reg]) {
                appendWrite(SidRecord{marker.cycle, RecordKind::Write, chip, reg,
                                      marker.registers[chip][reg], epoch_});
            }
        }
    }
    rendered_ = std::max(rendered_, static_cast<std::int64_t>(marker.cycle));
}

SidRecord& Scheduler::backlogAt(std::uint64_t index) noexcept
{
    return backlog_[index & backlogMask];
}

void Scheduler::clearBacklog() noexcept
{
    execIndex_ = 0;
    sendIndex_ = 0;
    tail_ = 0;
}

void Scheduler::appendWrite(const SidRecord& record)
{
    if (!plan_.plays()) {
        // No socket for any chip: nothing would ever take the records out again.
        return;
    }
    if (backlogSize() == backlogCapacity) {
        ++status_.droppedRecords;
        ++status_.backlogOverflows;
        if (!overflowed_) {
            // The registers are no longer what the tune's are: a new Begin puts that right.
            overflowed_ = true;
            stream_.requestBegin();
        }
        return;
    }
    backlogAt(tail_) = record;
    ++tail_;
    head_[record.chip][record.reg] = record.value;
    rendered_ = std::max(rendered_, static_cast<std::int64_t>(record.cycle));
}

// --- The gate ---------------------------------------------------------------------------

bool Scheduler::wantPlay() const noexcept
{
    return deviceUp_ && !abortPending_ && live_ && !needBegin_ && !stopped_ && !ended_
           && plan_.plays() && clock_.epoch == epoch_ && clock_.running
           && nowNs_ - clock_.hostNs <= staleClockNs;
}

// The audible stream cycle now: the published one, carried on by the host's clock.
std::int64_t Scheduler::audibleNow() const noexcept
{
    const std::int64_t age = std::clamp<std::int64_t>(nowNs_ - clock_.hostNs, 0,
                                                      maxClockExtrapolationNs);
    return static_cast<std::int64_t>(clock_.cycle)
           + std::llround(static_cast<double>(age) * c64Hz_ / 1e9);
}

// After an abort: which of the queued writes ran, nobody knows.
void Scheduler::markUnknown() noexcept
{
    for (unsigned socket = 0; socket < maxSockets; ++socket) {
        if (inFlight_[socket]) {
            known_[socket] = 0;
        }
    }
    inFlight_.fill(false);
}

// Takes back everything the device hasn't executed: the records go back to "waiting", the
// ops not handed over are forgotten, and the device drops its queue.
void Scheduler::abortQueue()
{
    foldExecuted();
    sendIndex_ = execIndex_;
    outboxHead_ = 0;
    outboxCount_ = 0;
    primed_ = false;
    ending_ = false;
    mapValid_ = false;
    trimPending_ = 0;
    if (signedDiff(x_, estX_) <= 0) {
        // Nothing is in flight by the reckoning: no USB traffic for a unit that is idle.
        return;
    }
    ++status_.aborts;
    markUnknown();
    const DeviceResult result = device_.abort();
    if (result == DeviceResult::Timeout) {
        ++status_.timeouts;
        status_.deviceResult = result;
        abortPending_ = true;
        return;
    }
    if (deviceCall(result)) {
        resyncPosition(true);
    }
}

bool Scheduler::finishAbort()
{
    const DeviceResult result = device_.abort();
    if (result == DeviceResult::Timeout) {
        ++status_.timeouts;
        return false;
    }
    if (!deviceCall(result)) {
        return false;
    }
    abortPending_ = false;
    resyncPosition(true);
    return true;
}

// The gate shuts: abort and silence at once.
void Scheduler::halt()
{
    abortQueue();
    if (!deviceUp_) {
        return;
    }
    enqueueSilence(VolumeRegister::Keep, false);
}

bool Scheduler::socketSet(unsigned socket) const noexcept
{
    // On a unit that sounds one socket at a time every write reaches the connected chip,
    // whatever its socket says: the others aren't there to silence or reset.
    const bool connected = connected_ == noSocket || device_.liveSockets() >= device_.socketCount()
                           || socket == connected_;
    return socket < maxSockets && socket < device_.socketCount()
           && config_.sockets[socket] != SocketChip::NotUsed && connected;
}

SocketState Scheduler::socketState(std::uint8_t socket) const noexcept
{
    SocketState state = socketStateFromImage(
        socket, std::span<const std::uint8_t, sidRegisterCount>(chip_[socket]));
    if ((known_[socket] & silenceMask) != silenceMask) {
        state.silent = false;
    }
    return state;
}

void Scheduler::enqueueSilence(VolumeRegister volume, bool everySocket)
{
    std::array<SocketState, maxSockets> states{};
    std::size_t count = 0;
    const unsigned sockets = std::min(device_.socketCount(), maxSockets);
    for (unsigned socket = 0; socket < sockets; ++socket) {
        const SocketState state = socketState(static_cast<std::uint8_t>(socket));
        if (everySocket || (socketSet(socket) && !state.silent)) {
            states[count++] = state;
        }
    }
    if (count == 0) {
        return;
    }
    const OpSequence sequence = silenceSequence(std::span<const SocketState>(states.data(), count), volume);
    if (outboxRoom() < sequence.size) {
        return;
    }
    for (const DeviceOp& op : sequence) {
        pushOp(op);
    }
    ++status_.silences;
}

void Scheduler::checkReset() noexcept
{
    const std::uint32_t requests = stream_.resetRequests();
    if (requests != resetSeen_) {
        resetSeen_ = requests;
        resetPending_ = deviceUp_;
    }
}

// One reset for a subtune that will start. It goes behind whatever silence is queued and
// skips its own for the sockets that are silent already.
void Scheduler::runReset()
{
    if (chipsReset_) {
        // Reset, and nothing written since.
        resetPending_ = false;
        ++status_.resetsSkipped;
        return;
    }
    if (everReset_ && nowNs_ - lastResetNs_ < resetIntervalNs) {
        // Waits for the interval; a start that comes first takes the request with it.
        return;
    }
    if (outboxRoom() < maxSequenceOps) {
        return;
    }
    std::array<SocketState, maxSockets> states{};
    std::size_t count = 0;
    for (unsigned socket = 0; socket < maxSockets; ++socket) {
        if (socketSet(socket)) {
            states[count++] = socketState(static_cast<std::uint8_t>(socket));
        }
    }
    resetPending_ = false;
    if (count == 0) {
        return;
    }
    const OpSequence sequence =
        resetSequence(std::span<const SocketState>(states.data(), count), VolumeRegister::Keep);
    for (const DeviceOp& op : sequence) {
        pushOp(op);
    }
    chipsReset_ = true;
    everReset_ = true;
    lastResetNs_ = nowNs_;
    ++status_.resets;
}

// The gate opens: a new timeline behind whatever is still queued (a silence, a reset).
// It starts with the throwaway delay, then the restore, and the records follow from
// release().
void Scheduler::prime()
{
    if (outboxRoom() < primeOps) {
        return;
    }
    const std::uint64_t startX = x_ + outboxCycles();
    if (signedDiff(startX, estX_) > 0) {
        // Something is in flight, by a status that may be old: when the device gets to
        // the start decides where the tune goes, so ask.
        if (!deviceCall(device_.poll())) {
            return;
        }
        observeDevice();
        if (!deviceUp_) {
            return;
        }
    }
    // What is with the device runs before the restore does.
    foldAllSent();

    const std::int64_t aheadCycles = std::max<std::int64_t>(signedDiff(startX, estX_), 0);
    const std::int64_t aheadNs =
        std::llround(static_cast<double>(aheadCycles) * 1e9 / config_.deviceHz);
    // After an abort in this same tick (a Begin or a Sync with other chips while the tune
    // plays) the device's clock is ahead of the tick's by the time the abort took, and
    // what goes out now starts that much later. Without it the whole timeline sat that
    // far behind (33 ms on the unit, bring-up run 22) until the drift trim had it back.
    const std::int64_t fromNs = std::max(nowNs_, estNs_);
    primeX_ = startX;
    primeNs_ = fromNs + aheadNs;
    const std::int64_t audibleThen =
        audibleNow() + std::llround(static_cast<double>(primeNs_ - nowNs_) * c64Hz_ / 1e9);

    pushOp(delayOp(primeDelayCycles));
    adapterBaseX_ = startX + primeDelayCycles;
    // The device is at adapterBaseX_ when the audible clock reads startCycle_ + P.
    startCycle_ = audibleThen - presentationCycles_ + primeDelayCycles;
    adapter_.start(startCycle_);
    trim_ = 0;
    trimPending_ = 0;
    trimBudget_ = 0.0;
    trimNs_ = nowNs_;
    lastCycle_ = startCycle_ + restoreLeadCycles;
    restore(lastCycle_);

    primed_ = true;
    mapValid_ = true;
    chipsReset_ = false;
    if (resetPending_) {
        resetPending_ = false;
        ++status_.resetsSkipped;
    }
    ++status_.primes;
}

// Writes the tune's registers over what the chips hold, control registers last so that a
// voice gets its gate when the rest is in place. Frequencies always go out: the adapter
// starts a timeline with them at 0 and has to learn the tune's.
void Scheduler::restore(std::int64_t cycle)
{
    std::array<DeviceOp, maxOpsPerWrite> ops{};
    const auto write = [&](std::uint8_t chip, std::uint8_t socket, std::uint8_t reg) {
        const std::size_t count = adapter_.write(cycle, chip, socket, reg, tune_[chip][reg], ops);
        for (std::size_t i = 0; i < count; ++i) {
            pushOp(ops[i]);
        }
    };
    const auto isControl = [](std::uint8_t reg) {
        return reg < voicesPerChip * voiceStride && reg % voiceStride == regControl;
    };
    const auto isFrequency = [](std::uint8_t reg) {
        return reg < voicesPerChip * voiceStride
               && (reg % voiceStride == regFreqLo || reg % voiceStride == regFreqHi);
    };
    const auto differs = [&](std::uint8_t chip, std::uint8_t socket, std::uint8_t reg) {
        return (known_[socket] & (std::uint32_t{1} << reg)) == 0
               || chip_[socket][reg] != tune_[chip][reg];
    };

    for (std::uint8_t chip = 0; chip < format_.chips; ++chip) {
        const std::uint8_t socket = plan_.sockets[chip];
        if (socket >= maxSockets) {
            continue;
        }
        for (std::uint8_t voice = 0; voice < voicesPerChip; ++voice) {
            // High first: the low byte's write then scales the whole value once more.
            write(chip, socket, static_cast<std::uint8_t>(voice * voiceStride + regFreqHi));
            write(chip, socket, static_cast<std::uint8_t>(voice * voiceStride + regFreqLo));
        }
        for (std::uint8_t reg = 0; reg < sidRegisterCount; ++reg) {
            if (!isControl(reg) && !isFrequency(reg) && differs(chip, socket, reg)) {
                write(chip, socket, reg);
            }
        }
    }
    for (std::uint8_t chip = 0; chip < format_.chips; ++chip) {
        const std::uint8_t socket = plan_.sockets[chip];
        if (socket >= maxSockets) {
            continue;
        }
        for (std::uint8_t voice = 0; voice < voicesPerChip; ++voice) {
            const auto reg = static_cast<std::uint8_t>(voice * voiceStride + regControl);
            if (differs(chip, socket, reg)) {
                write(chip, socket, reg);
            }
        }
    }
}

// --- Release ----------------------------------------------------------------------------

// The release rule: every record with cycle <= min(audible - P + D, rendered), then a
// delay up to that bound, so the device's timeline runs on through a silence in the music.
void Scheduler::release()
{
    std::int64_t bound =
        std::min(audibleNow() - presentationCycles_ + queueTargetCycles_, rendered_);
    if (endSet_) {
        bound = std::min(bound, endCycle_);
    }
    for (;;) {
        pump();
        if (!deviceUp_ || abortPending_ || outboxCount_ != 0) {
            // The device has no room: what is converted waits here, the rest in the backlog.
            return;
        }
        bool more = false;
        while (sendIndex_ != tail_) {
            const SidRecord& record = backlogAt(sendIndex_);
            if (static_cast<std::int64_t>(record.cycle) > bound) {
                break;
            }
            if (outboxRoom() < maxOpsPerWrite + 1) {
                more = true;
                break;
            }
            convert(record);
            ++sendIndex_;
        }
        if (more) {
            continue;
        }
        if (bound > lastCycle_) {
            DeviceOp filler;
            if (adapter_.fill(bound, filler)) {
                trimOp(filler);
                pushOp(filler);
            }
            lastCycle_ = bound;
        }
        if (endSet_ && bound >= endCycle_ && outboxRoom() >= maxSequenceOps) {
            // The tune's last cycle is queued: its silence goes right behind it.
            enqueueSilence(VolumeRegister::Keep, false);
            ending_ = true;
        }
        pump();
        return;
    }
}

void Scheduler::convert(const SidRecord& record)
{
    const std::uint8_t socket = plan_.sockets[record.chip];
    if (socket >= maxSockets) {
        return;
    }
    const auto cycle = static_cast<std::int64_t>(record.cycle);
    // A record of before the timeline's start, or of before the last filler: the adapter
    // sends it with the write gap alone.
    const std::int64_t behind = std::max<std::int64_t>(lastCycle_ - cycle, 0);
    lastCycle_ = std::max(lastCycle_, cycle);

    std::array<DeviceOp, maxOpsPerWrite> ops{};
    const std::size_t count =
        adapter_.write(cycle, record.chip, socket, record.reg, record.value, ops);
    if (adapter_.debt() + static_cast<std::uint64_t>(behind) >= lateWriteCycles) {
        ++status_.lateWrites;
    }
    for (std::size_t i = 0; i < count; ++i) {
        trimOp(ops[i]);
        pushOp(ops[i]);
    }
}

// The drift trim, taken out of an op's delay or added to it.
void Scheduler::trimOp(DeviceOp& op) noexcept
{
    if (trimPending_ > 0) {
        const std::int64_t add = std::min(trimPending_, trimStepMax);
        // A write with no delay of its own keeps it, or gets a whole write gap.
        if (op.delay + add >= trimFloor) {
            op.delay += static_cast<std::uint32_t>(add);
            trim_ += add;
            trimPending_ -= add;
        }
    } else if (trimPending_ < 0 && op.delay > trimFloor) {
        const std::int64_t cut =
            std::min<std::int64_t>(-trimPending_, op.delay - trimFloor);
        op.delay -= static_cast<std::uint32_t>(cut);
        trim_ -= cut;
        trimPending_ += cut;
    }
}

bool Scheduler::pushOp(const DeviceOp& op) noexcept
{
    if (outboxCount_ == outbox_.size()) {
        return false;
    }
    outbox_[(outboxHead_ + outboxCount_) % outbox_.size()] = op;
    ++outboxCount_;
    return true;
}

std::uint64_t Scheduler::outboxCycles() const noexcept
{
    std::uint64_t cycles = 0;
    for (std::size_t i = 0; i < outboxCount_; ++i) {
        cycles += outbox_[(outboxHead_ + i) % outbox_.size()].delay;
    }
    return cycles;
}

void Scheduler::account(const DeviceOp& op) noexcept
{
    x_ += op.delay;
    if (op.write && isValid(op)) {
        chip_[op.socket][op.reg] = op.value;
        known_[op.socket] |= std::uint32_t{1} << op.reg;
        inFlight_[op.socket] = true;
        ++status_.writesSent;
    }
}

// Hands the outbox to the device, closing a package wherever the open one would span more
// than packageSpanNs: a long delay is split there.
void Scheduler::pump()
{
    if (!deviceUp_ || abortPending_) {
        return;
    }
    while (outboxCount_ != 0) {
        DeviceOp& op = outbox_[outboxHead_];
        const std::uint64_t unsent = unsentCycles();
        if (op.delay != 0 && unsent + op.delay > spanCycles_) {
            const std::uint64_t room = spanCycles_ > unsent ? spanCycles_ - unsent : 0;
            const std::uint32_t floor = op.write ? minWriteGap : minDeviceDelay;
            // Not when what is left would be under the device's floor: the package then
            // runs that little over.
            if (room >= minDeviceDelay && op.delay - room >= floor) {
                const DeviceOp part = delayOp(static_cast<std::uint32_t>(room));
                const SubmitResult sent = device_.submit(std::span<const DeviceOp>(&part, 1));
                if (sent.accepted != 0) {
                    x_ += room;
                    op.delay -= static_cast<std::uint32_t>(room);
                }
                if (!deviceCall(sent.result) || sent.accepted == 0) {
                    return;
                }
            }
            if (unsentCycles() != 0) {
                if (!deviceCall(device_.flush())) {
                    return;
                }
                continue;
            }
        }
        const SubmitResult sent = device_.submit(std::span<const DeviceOp>(&op, 1));
        if (sent.accepted != 0) {
            account(op);
            outboxHead_ = (outboxHead_ + 1) % outbox_.size();
            --outboxCount_;
        }
        if (!deviceCall(sent.result) || sent.accepted == 0) {
            return;
        }
    }
}

// Sends the open package when nothing more is coming for it soon, or when the unit is
// about to need it.
void Scheduler::flushTail()
{
    if (!deviceUp_ || abortPending_ || outboxCount_ != 0) {
        return;
    }
    const std::uint64_t unsent = unsentCycles();
    if (unsent == 0) {
        return;
    }
    const std::int64_t depth = signedDiff(sentX(), estX_);
    if (!primed_ || ending_ || unsent >= spanCycles_
        || depth < static_cast<std::int64_t>(spanCycles_)) {
        deviceCall(device_.flush());
    }
}

// --- The device's position --------------------------------------------------------------

std::uint64_t Scheduler::sentX() const noexcept
{
    return device_.sentCycles() - offset_;
}

std::uint64_t Scheduler::unsentCycles() const noexcept
{
    const std::int64_t unsent = signedDiff(x_, sentX());
    return unsent > 0 ? static_cast<std::uint64_t>(unsent) : 0;
}

// After an open or an abort: nothing of ours is unsent, so the device's count of what it
// sent and ours of what we handed over are the same point.
void Scheduler::resyncPosition(bool afterAbort) noexcept
{
    offset_ = device_.sentCycles() - x_;
    estX_ = device_.position() - offset_;
    estRemainder_ = 0;
    // An abort block and its poll take 6-12 ms on a 4U, inside this tick: what goes out
    // next starts that much later than the tick's clock says, and the reckoning with it.
    estNs_ = nowNs_ + (afterAbort ? device_.abortTookUs() * 1000 : 0);
    seenSerial_ = device_.statusSerial();
    havePrevious_ = false;
}

// Dead reckoning: the device executes at its calibrated rate, and never past what it has.
void Scheduler::advanceReckoning(std::int64_t nowNs) noexcept
{
    std::int64_t elapsed = nowNs - estNs_;
    if (elapsed <= 0) {
        // Not there yet (after an abort), or a clock that stood still.
        return;
    }
    estNs_ = nowNs;
    if (!deviceUp_) {
        return;
    }
    while (elapsed > 0) {
        const std::int64_t step = std::min(elapsed, nsPerSecond);
        const std::uint64_t scaled = static_cast<std::uint64_t>(step) * deviceMilliHz_ + estRemainder_;
        estX_ += scaled / milliHzNs;
        estRemainder_ = scaled % milliHzNs;
        elapsed -= step;
    }
    const std::uint64_t sent = sentX();
    if (signedDiff(estX_, sent) > 0) {
        estX_ = sent;
        estRemainder_ = 0;
    }
}

// Corrects the reckoning from the device's own position, which is the start of the
// package it is executing: it is there or further, and when the reading has just moved
// it wasn't there yet at the status read before.
void Scheduler::observeDevice()
{
    if (!deviceUp_) {
        return;
    }
    const std::uint64_t serial = device_.statusSerial();
    if (serial != seenSerial_) {
        seenSerial_ = serial;
        const std::uint64_t reading = device_.position() - offset_;
        if (signedDiff(reading, estX_) > 0) {
            estX_ = reading;
            estRemainder_ = 0;
        }
        if (havePrevious_ && reading != previousX_) {
            const std::uint64_t since = static_cast<std::uint64_t>(
                std::llround(static_cast<double>(nowNs_ - previousNs_) * config_.deviceHz / 1e9));
            const std::uint64_t upper = reading + since;
            if (signedDiff(estX_, upper) > 0) {
                estX_ = upper;
                estRemainder_ = 0;
            }
        }
        havePrevious_ = true;
        previousX_ = reading;
        previousNs_ = nowNs_;
    }
    const std::uint64_t sent = sentX();
    if (signedDiff(estX_, sent) > 0) {
        estX_ = sent;
        estRemainder_ = 0;
    }
    if (device_.stalledUs() * 1000 >= schedulerStallNs) {
        lost(DeviceResult::Failed, true);
    }
}

// The device ran through everything it was sent while the tune plays: the timeline stood
// still for a while, so it is primed again from here.
void Scheduler::checkUnderrun()
{
    if (!deviceUp_ || !primed_ || ending_ || signedDiff(sentX(), primeX_) <= 0
        || signedDiff(sentX(), estX_) > 0) {
        return;
    }
    // By the reckoning. The unit has the last word.
    if (!deviceCall(device_.poll())) {
        return;
    }
    observeDevice();
    if (!deviceUp_ || !device_.queueEmpty()) {
        return;
    }
    ++status_.underruns;
    primed_ = false;
    prime();
}

// Nothing went out for schedulerStuckNs while the tune plays, and every try found the
// device busy: the unit isn't taking what it should have room for. Whatever the cause (in
// #423 the driver took pkgCount's 0xFFFF for an abort under way, and since nothing more
// went out the count stayed there), what a pause and play did mended it: abort, and prime
// again in this tick. A unit that goes on refusing is restarted once a second.
void Scheduler::checkStuck()
{
    const std::uint64_t sent = device_.sentCycles();
    if (!deviceUp_ || abortPending_ || !primed_ || ending_ || sent != stuckSent_) {
        stuckSent_ = sent;
        stuckBusy_ = status_.busy;
        stuckSinceNs_ = nowNs_;
        return;
    }
    if (nowNs_ - stuckSinceNs_ < schedulerStuckNs || status_.busy == stuckBusy_) {
        return;
    }
    // Before the abort, which moves the cursors.
    stuckState_ = device_.stateText();
    ++status_.stuckRestarts;
    abortQueue();
    stuckSent_ = device_.sentCycles();
    stuckBusy_ = status_.busy;
    stuckSinceNs_ = nowNs_;
}

std::int64_t Scheduler::streamAtX(std::uint64_t x) const noexcept
{
    const std::int64_t cycles = signedDiff(x, adapterBaseX_) - trim_;
    if (cycles <= 0) {
        return startCycle_;
    }
    return startCycle_
           + static_cast<std::int64_t>(static_cast<double>(cycles) * c64Hz_ / config_.deviceHz);
}

// Records the device has executed leave the backlog and go into the `tune` image.
void Scheduler::foldExecuted() noexcept
{
    if (!mapValid_) {
        return;
    }
    if (outboxCount_ == 0 && signedDiff(x_, estX_) <= 0) {
        foldAllSent();
        return;
    }
    const std::int64_t executed = streamAtX(estX_);
    while (execIndex_ != sendIndex_) {
        const SidRecord& record = backlogAt(execIndex_);
        if (static_cast<std::int64_t>(record.cycle) > executed) {
            break;
        }
        tune_[record.chip][record.reg] = record.value;
        ++execIndex_;
    }
}

void Scheduler::foldAllSent() noexcept
{
    while (execIndex_ != sendIndex_) {
        const SidRecord& record = backlogAt(execIndex_);
        tune_[record.chip][record.reg] = record.value;
        ++execIndex_;
    }
}

// Compares where the device is with where it should be (audible - P) and moves the
// timeline's tail by a bounded amount, either way. The reckoned position is only good to
// a package, and it only moves off the calibrated rate when the device's own reading
// forces it, so errors inside one package are left alone by construction.
void Scheduler::trimDrift()
{
    if (!deviceUp_ || !primed_ || ending_ || nowNs_ < primeNs_) {
        return;
    }
    const std::int64_t elapsedNs = std::max<std::int64_t>(nowNs_ - trimNs_, 0);
    trimNs_ = nowNs_;
    trimBudget_ = std::min(trimBudgetMax,
                           trimBudget_
                               + static_cast<double>(elapsedNs) * 1e-9 * config_.deviceHz
                                     * static_cast<double>(trimSlewPpm) * 1e-6);

    const std::int64_t streamCycles = audibleNow() - presentationCycles_ - startCycle_;
    if (streamCycles < 0) {
        return;
    }
    const std::uint64_t target =
        adapterBaseX_
        + static_cast<std::uint64_t>(
            std::llround(static_cast<double>(streamCycles) * config_.deviceHz / c64Hz_) + trim_);
    const std::int64_t error = signedDiff(estX_, target);
    status_.driftCycles = error;

    // What is pending moves the target once it reaches an op.
    const std::int64_t effective = error - trimPending_;
    std::int64_t wanted = 0;
    if (effective > trimDeadbandCycles) {
        wanted = effective - trimDeadbandCycles;
    } else if (effective < -trimDeadbandCycles) {
        wanted = effective + trimDeadbandCycles;
    }
    const auto allowed = static_cast<std::int64_t>(trimBudget_);
    const std::int64_t step = std::clamp(wanted, -allowed, allowed);
    trimPending_ += step;
    trimBudget_ -= static_cast<double>(std::llabs(step));
}

// --- Quit -------------------------------------------------------------------------------

DeviceResult Scheduler::quiesce(std::int64_t nowNs)
{
    nowNs_ = nowNs;
    advanceReckoning(nowNs);
    if (!deviceUp_) {
        return DeviceResult::NotOpen;
    }
    if (abortPending_) {
        finishAbort();
    } else {
        abortQueue();
    }
    if (!deviceUp_) {
        return status_.deviceResult;
    }
    if (abortPending_) {
        return DeviceResult::Timeout;
    }
    outboxHead_ = 0;
    outboxCount_ = 0;
    live_ = false;
    needBegin_ = true;
    clearBacklog();
    enqueueSilence(VolumeRegister::Zero, true);
    pump();
    if (deviceUp_ && outboxCount_ == 0 && unsentCycles() != 0) {
        deviceCall(device_.flush());
    }
    updateStatus();
    if (!deviceUp_) {
        return status_.deviceResult;
    }
    return outboxCount_ == 0 && unsentCycles() == 0 ? DeviceResult::Ok : DeviceResult::Busy;
}

// --- Status -----------------------------------------------------------------------------

void Scheduler::updateStatus() noexcept
{
    SchedulerState state = SchedulerState::Held;
    if (!deviceUp_) {
        state = SchedulerState::NoDevice;
    } else if (!live_ || needBegin_ || stopped_ || !plan_.plays()) {
        state = SchedulerState::Idle;
    } else if (ended_) {
        state = SchedulerState::Ended;
    } else if (ending_) {
        state = SchedulerState::Ending;
    } else if (primed_) {
        state = nowNs_ < primeNs_ ? SchedulerState::Starting : SchedulerState::Playing;
    }
    status_.state = state;
    status_.running = wantPlay();
    status_.staleClock = deviceUp_ && live_ && !needBegin_ && clock_.epoch == epoch_
                         && clock_.running && nowNs_ - clock_.hostNs > staleClockNs;
    status_.clockAgeNs = live_ && clock_.epoch == epoch_ && clock_.running
                             ? nowNs_ - clock_.hostNs
                             : 0;
    status_.epoch = live_ ? epoch_ : 0;
    status_.format = format_;
    status_.plan = plan_;
    status_.backlog = static_cast<std::uint32_t>(backlogSize());
    status_.unsentOps = static_cast<std::uint32_t>(outboxCount_);
    const std::int64_t queued = deviceUp_ ? signedDiff(x_, estX_) : 0;
    status_.queuedCycles = queued > 0 ? static_cast<std::uint64_t>(queued) : 0;
    status_.trimCycles = trim_;
    if (!primed_) {
        status_.driftCycles = 0;
    }

    const bool active = deviceUp_
                        && (primed_ || outboxCount_ != 0 || abortPending_ || resetPending_
                            || stagedCount_ != 0 || queued > 0);
    const bool held = state == SchedulerState::Held || state == SchedulerState::Ended;
    nextWakeNs_ = nowNs_
                  + (active ? schedulerTickNs : held ? schedulerHeldTickNs : schedulerIdleTickNs);
}

} // namespace flipsid::sidout
