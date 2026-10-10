// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/hardsid/device.h>

#include <flipsid/sidout/sequences.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace flipsid::hardsid {

namespace {

class SteadyClock final : public DeviceClock {
public:
    std::int64_t nowUs() noexcept override
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    void sleepUs(std::int64_t us) noexcept override
    {
        if (us > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(us));
        }
    }
};

constexpr std::int64_t pollTimeoutUs = static_cast<std::int64_t>(pollTimeoutMs) * 1000;

} // namespace

DeviceClock& steadyDeviceClock() noexcept
{
    static SteadyClock clock;
    return clock;
}

const char* deviceStateName(DeviceState state) noexcept
{
    switch (state) {
    case DeviceState::Closed: return "closed";
    case DeviceState::Claimed: return "claimed";
    case DeviceState::Ready: return "ready";
    case DeviceState::NotConnected: return "not connected";
    case DeviceState::InUse: return "in use";
    case DeviceState::Failed: return "failed";
    }
    return "?";
}

const char* deviceResultName(DeviceResult result) noexcept
{
    switch (result) {
    case DeviceResult::Ok: return "ok";
    case DeviceResult::Busy: return "busy";
    case DeviceResult::Timeout: return "timeout";
    case DeviceResult::Gone: return "gone";
    case DeviceResult::InUse: return "in use";
    case DeviceResult::Failed: return "failed";
    case DeviceResult::NotOpen: return "not open";
    }
    return "?";
}

const char* deviceFailureText(DeviceFailure failure) noexcept
{
    switch (failure) {
    case DeviceFailure::None: return "no failure";
    case DeviceFailure::OpenRefused: return "the system refused to open the unit";
    case DeviceFailure::Configuration: return "the USB configuration couldn't be read or set";
    case DeviceFailure::Claim: return "the USB interface couldn't be claimed";
    case DeviceFailure::Transfer: return "a USB transfer failed";
    case DeviceFailure::ShortStatus: return "the status read was short";
    case DeviceFailure::ModeTimeout: return "the mode didn't read 0x0081 in time";
    case DeviceFailure::AbortTimeout: return "the queue didn't empty after the abort";
    case DeviceFailure::PartialSend: return "a package went out only in part";
    case DeviceFailure::NotResponding:
        return "not responding: switch the HardSID off and on";
    case DeviceFailure::QueueStuck: return "the reset couldn't be queued";
    }
    return "?";
}

HardSidDevice::HardSidDevice(UsbTransport& transport, DeviceClock& clock) noexcept
    : transport_(transport), clock_(clock)
{
}

HardSidDevice::~HardSidDevice()
{
    close();
}

// --- Failures ---------------------------------------------------------------------------

DeviceResult HardSidDevice::fail(DeviceFailure failure, UsbResult usb) noexcept
{
    transport_.close();
    dropUnsent();
    state_ = DeviceState::Failed;
    failure_ = failure;
    lastUsb_ = usb;
    return DeviceResult::Failed;
}

DeviceResult HardSidDevice::gone() noexcept
{
    transport_.close();
    dropUnsent();
    state_ = DeviceState::NotConnected;
    lastUsb_ = UsbResult::Gone;
    return DeviceResult::Gone;
}

DeviceResult HardSidDevice::inUse(UsbResult usb) noexcept
{
    transport_.close();
    dropUnsent();
    state_ = DeviceState::InUse;
    lastUsb_ = usb;
    return DeviceResult::InUse;
}

DeviceResult HardSidDevice::timedOut(unsigned& inARow) noexcept
{
    ++stats_.timeouts;
    if (++inARow >= maxTimeoutsInARow) {
        return fail(DeviceFailure::NotResponding, UsbResult::Timeout);
    }
    lastUsb_ = UsbResult::Timeout;
    return DeviceResult::Timeout;
}

void HardSidDevice::dropUnsent() noexcept
{
    encoder_.reset();
    pendingPackages_ = 0;
}

void HardSidDevice::forgetQueue() noexcept
{
    sentCount_ = 0;
    reckonedEndUs_ = 0;
    queuedCycles_ = 0;
    position_ = stats_.cyclesSent;
}

void HardSidDevice::close() noexcept
{
    if (isOpen()) {
        transport_.close();
    }
    dropUnsent();
    state_ = DeviceState::Closed;
    failure_ = DeviceFailure::None;
}

// --- Open -------------------------------------------------------------------------------

DeviceResult HardSidDevice::claim()
{
    close();
    lastUsb_ = UsbResult::Ok;
    inTimeouts_ = 0;
    outTimeouts_ = 0;
    hasStatus_ = false;
    configurationWasSet_ = false;
    configurationRead_ = 0;
    // What the unit did while it wasn't ours is unknown (a power cycle shows as nothing
    // but a fresh device), so the open sequence's own status read and abort say what is
    // queued, not the packages counted before. Left in place, a count of 8 against a unit
    // that reads empty would hold the reset back until the old end times had passed.
    forgetQueue();

    UsbResult usb = transport_.open();
    if (usb == UsbResult::NotFound || usb == UsbResult::Gone) {
        state_ = DeviceState::NotConnected;
        lastUsb_ = usb;
        return DeviceResult::Gone;
    }
    if (usb != UsbResult::Ok) {
        // Nothing is open, so there is nothing to close.
        state_ = DeviceState::Failed;
        failure_ = DeviceFailure::OpenRefused;
        lastUsb_ = usb;
        return DeviceResult::Failed;
    }

    int configuration = 0;
    usb = transport_.configuration(configuration);
    if (usb != UsbResult::Ok) {
        return usb == UsbResult::Gone ? gone() : fail(DeviceFailure::Configuration, usb);
    }
    configurationRead_ = configuration;
    if (configuration != usbConfiguration) {
        // Only when it isn't set: whether setting it again resets the unit is unverified.
        usb = transport_.setConfiguration(usbConfiguration);
        if (usb == UsbResult::Gone) {
            return gone();
        }
        if (usb == UsbResult::Access || usb == UsbResult::Busy) {
            // Refused because someone else has an interface claimed.
            return inUse(usb);
        }
        if (usb != UsbResult::Ok) {
            return fail(DeviceFailure::Configuration, usb);
        }
        configurationWasSet_ = true;
    }

    for (unsigned attempt = 1;; ++attempt) {
        usb = transport_.claim(usbInterface);
        if (usb == UsbResult::Ok) {
            state_ = DeviceState::Claimed;
            return DeviceResult::Ok;
        }
        if (usb == UsbResult::Access || usb == UsbResult::Busy) {
            // Another program has it. Not retried here: the caller tries again when the
            // entry is ticked, on a re-plug and at a tune start.
            return inUse(usb);
        }
        if (usb == UsbResult::Gone) {
            return gone();
        }
        if (attempt >= claimAttempts) {
            return fail(DeviceFailure::Claim, usb);
        }
        clock_.sleepUs(claimRetryUs);
    }
}

DeviceResult HardSidDevice::open(const OpenParams& params)
{
    DeviceResult result = claim();
    if (result != DeviceResult::Ok) {
        return result;
    }
    encoder_ = PackageEncoder(params.shape);
    reckonGuard_ = params.reckonGuard;

    // A lone timeout leaves a device open elsewhere; an open sequence that didn't get
    // through leaves nothing half-open.
    const auto ended = [this](DeviceResult step) {
        return step == DeviceResult::Timeout ? fail(DeviceFailure::Transfer, UsbResult::Timeout)
                                             : step;
    };

    result = readStatusNow();
    if (result != DeviceResult::Ok) {
        return ended(result);
    }
    lastAbortUs_ = -1;
    // Sends its own abort first when it has a block to send and something is queued.
    result = modeFromStatus();
    if (result != DeviceResult::Ok) {
        return ended(result);
    }
    // For a unit whose mode was set already, and for whatever shows up after the mode
    // block: the status is the mode poll's last one then.
    result = abortFromStatus();
    if (result != DeviceResult::Ok) {
        return ended(result);
    }
    state_ = DeviceState::Ready;

    // What the chips hold is unknown here (a unit just powered, or left droning by a
    // crash), so the control values are 0 and nothing counts as silent: the reset runs its
    // silence first.
    std::array<sidout::SocketState, sidout::maxSockets> sockets{};
    std::size_t count = 0;
    for (std::size_t socket = 0; socket < params.sockets.size(); ++socket) {
        if (params.sockets[socket]) {
            sockets[count++].socket = static_cast<std::uint8_t>(socket);
        }
    }
    if (count == 0) {
        return DeviceResult::Ok;
    }
    const sidout::OpSequence reset = sidout::resetSequence(
        std::span<const sidout::SocketState>(sockets.data(), count), sidout::VolumeRegister::Zero);

    // Two or three packages into a queue the abort just emptied: Busy isn't expected, and
    // is waited out only as long as any other poll.
    const std::int64_t start = clock_.nowUs();
    std::size_t offset = 0;
    for (;;) {
        // Afresh each time round: once every op is taken only the flush is left, and a
        // Busy or a lone timeout there must be tried again like one in submit(). With one
        // to three sockets the whole reset is that one flush.
        result = DeviceResult::Ok;
        if (offset < reset.size) {
            const SubmitResult sent = submit(reset.span().subspan(offset));
            offset += sent.accepted;
            result = sent.result;
        }
        if (result == DeviceResult::Ok) {
            result = flush();
            if (result == DeviceResult::Ok) {
                return DeviceResult::Ok;
            }
        }
        if (result != DeviceResult::Busy && result != DeviceResult::Timeout) {
            return result;
        }
        if (clock_.nowUs() - start >= pollTimeoutUs) {
            return fail(DeviceFailure::QueueStuck, UsbResult::Timeout);
        }
        clock_.sleepUs(pollIntervalUs);
    }
}

// --- Status -----------------------------------------------------------------------------

DeviceResult HardSidDevice::readStatusNow()
{
    std::array<std::uint8_t, statusSize> bytes{};
    const UsbTransfer transfer = transport_.bulkIn(endpointIn, bytes, transferTimeoutMs);
    ++stats_.statusReads;
    if (transfer.result == UsbResult::Gone) {
        return gone();
    }
    if (transfer.result == UsbResult::Timeout) {
        return timedOut(inTimeouts_);
    }
    if (transfer.result != UsbResult::Ok) {
        return fail(DeviceFailure::Transfer, transfer.result);
    }
    const std::size_t got = std::min(transfer.transferred, bytes.size());
    const std::optional<Status> parsed =
        parseStatus(std::span<const std::uint8_t>(bytes.data(), got));
    if (!parsed) {
        return fail(DeviceFailure::ShortStatus, transfer.result);
    }
    inTimeouts_ = 0;

    const std::int64_t now = clock_.nowUs();
    // With one package or none in the unit a cursor at rest is no sign of trouble.
    const bool moved = !hasStatus_
                       || hardsid::packagesInUnit(parsed->playCursor, parsed->circBuffCursor) <= 1
                       || hardsid::packagesInUnit(status_.playCursor, status_.circBuffCursor) <= 1
                       || parsed->playCursor != status_.playCursor;
    if (moved) {
        cursorMovedUs_ = now;
    }
    statusUs_ = now;
    status_ = *parsed;
    hasStatus_ = true;

    // Where the unit is, taken now: a package sent after this read must not look queued
    // in place of one this status still counted.
    // The cursors count the executing package too, and still count it when it has ended
    // with nothing after it; the reckoning says which of the two it is then.
    std::size_t pending = std::min<std::size_t>(packagesInUnit(), sentCount_);
    if (pending == 1 && reckonedPending() == 0) {
        pending = 0;
    }
    queuedCycles_ = 0;
    for (std::size_t i = sentCount_ - pending; i < sentCount_; ++i) {
        queuedCycles_ += sent_[i].cycles;
    }
    position_ = stats_.cyclesSent - queuedCycles_;
    return DeviceResult::Ok;
}

DeviceResult HardSidDevice::readStatus(Status& out)
{
    if (!isOpen()) {
        return DeviceResult::NotOpen;
    }
    const DeviceResult result = readStatusNow();
    if (result == DeviceResult::Ok) {
        out = status_;
    }
    return result;
}

std::int64_t HardSidDevice::cursorStillUs() const noexcept
{
    return hasStatus_ && packagesInUnit() > 1 ? statusUs_ - cursorMovedUs_ : 0;
}

unsigned HardSidDevice::packagesInUnit() const noexcept
{
    return hardsid::packagesInUnit(status_.playCursor, status_.circBuffCursor);
}

bool HardSidDevice::queueEmpty() const noexcept
{
    return packagesInUnit() <= 1 && reckonedPending() == 0;
}

DeviceResult HardSidDevice::waitEmpty(unsigned timeoutMs)
{
    if (!isOpen()) {
        return DeviceResult::NotOpen;
    }
    const std::int64_t start = clock_.nowUs();
    for (;;) {
        const DeviceResult result = readStatusNow();
        if (result == DeviceResult::Ok && queueEmpty()) {
            return DeviceResult::Ok;
        }
        if (result != DeviceResult::Ok && result != DeviceResult::Timeout) {
            return result;
        }
        if (clock_.nowUs() - start >= static_cast<std::int64_t>(timeoutMs) * 1000) {
            return DeviceResult::Timeout;
        }
        clock_.sleepUs(pollIntervalUs);
    }
}

// --- Transfers out ----------------------------------------------------------------------

DeviceResult HardSidDevice::sendBytes(std::span<const std::uint8_t> bytes)
{
    const UsbTransfer first = transport_.bulkOut(endpointOut, bytes, transferTimeoutMs);
    ++stats_.transfersOut;
    if (first.result == UsbResult::Gone) {
        return gone();
    }
    const std::size_t sent = std::min(first.transferred, bytes.size());
    if (sent == bytes.size()) {
        // All of it went, whatever the result says: a timeout can fire as the last packet
        // is acknowledged (libusb on Linux cancels a transfer whose URB still completes;
        // Darwin adds the bytes of a timed-out one). There is no rest to send, and a rest
        // of nothing would be a zero-length packet, which no source shows the unit getting.
        outTimeouts_ = 0;
        return DeviceResult::Ok;
    }
    if (sent == 0) {
        // Nothing went out, so the caller still has the whole package to send.
        if (first.result == UsbResult::Timeout) {
            return timedOut(outTimeouts_);
        }
        return fail(DeviceFailure::Transfer, first.result);
    }

    // It stopped part-way (on Darwin a timed-out transfer reports what it did send). The
    // unit has the front of a package, so exactly the rest must follow, or its ring holds
    // half a package and what comes next would be read from the wrong offset.
    ++stats_.partialSends;
    const std::span<const std::uint8_t> rest = bytes.subspan(sent);
    const UsbTransfer second = transport_.bulkOut(endpointOut, rest, transferTimeoutMs);
    if (second.result == UsbResult::Gone) {
        return gone();
    }
    if (second.result == UsbResult::Ok && second.transferred == rest.size()) {
        outTimeouts_ = 0;
        return DeviceResult::Ok;
    }
    return fail(DeviceFailure::PartialSend, second.result);
}

DeviceResult HardSidDevice::modeFromStatus()
{
    lastModeUs_ = -1;
    if (!modeNeedsSetting(status_.sysMode)) {
        return DeviceResult::Ok;
    }
    // The vendor's order: drop what is queued, then the mode block. The only source never
    // puts a mode block into a queue that isn't empty.
    DeviceResult result = abortFromStatus();
    if (result != DeviceResult::Ok) {
        return result;
    }
    const Package block = modeBlock();
    result = sendBytes(block);
    if (result != DeviceResult::Ok) {
        return result;
    }
    ++stats_.modeBlocks;
    const std::int64_t start = clock_.nowUs();
    for (;;) {
        result = readStatusNow();
        if (result == DeviceResult::Ok && status_.sysMode == sysModeReady) {
            lastModeUs_ = clock_.nowUs() - start;
            return DeviceResult::Ok;
        }
        if (result != DeviceResult::Ok && result != DeviceResult::Timeout) {
            return result;
        }
        if (clock_.nowUs() - start >= pollTimeoutUs) {
            return fail(DeviceFailure::ModeTimeout, UsbResult::Timeout);
        }
        clock_.sleepUs(pollIntervalUs);
    }
}

DeviceResult HardSidDevice::ensureMode()
{
    if (!isOpen()) {
        return DeviceResult::NotOpen;
    }
    const DeviceResult result = readStatusNow();
    lastAbortUs_ = -1;
    return result == DeviceResult::Ok ? modeFromStatus() : result;
}

// lastAbortUs_ is cleared by the public call, not here: the open sequence comes by twice.
DeviceResult HardSidDevice::abortFromStatus()
{
    if (status_.pkgCount == 0) {
        // Idle: an abort block is never sent to an idle unit.
        return DeviceResult::Ok;
    }
    const Package block = abortBlock();
    DeviceResult result = sendBytes(block);
    if (result != DeviceResult::Ok) {
        return result;
    }
    ++stats_.aborts;
    const std::int64_t start = clock_.nowUs();
    for (;;) {
        // 0xFFFF shows briefly, which isn't 0 either.
        result = readStatusNow();
        if (result == DeviceResult::Ok && status_.pkgCount == 0) {
            lastAbortUs_ = clock_.nowUs() - start;
            // What was queued is gone, and with it the reckoning that it is still there.
            forgetQueue();
            return DeviceResult::Ok;
        }
        if (result != DeviceResult::Ok && result != DeviceResult::Timeout) {
            return result;
        }
        if (clock_.nowUs() - start >= pollTimeoutUs) {
            return fail(DeviceFailure::AbortTimeout, UsbResult::Timeout);
        }
        clock_.sleepUs(pollIntervalUs);
    }
}

DeviceResult HardSidDevice::abort()
{
    if (!isOpen()) {
        return DeviceResult::NotOpen;
    }
    dropUnsent();
    lastAbortUs_ = -1;
    const DeviceResult result = readStatusNow();
    return result == DeviceResult::Ok ? abortFromStatus() : result;
}

// --- Packages ---------------------------------------------------------------------------

std::size_t HardSidDevice::transferPackages() const noexcept
{
    return encoder_.shape() == PackageShape::Stream ? pendingInfo_.size() : 1;
}

SubmitResult HardSidDevice::submit(std::span<const sidout::DeviceOp> ops)
{
    SubmitResult result;
    if (state_ != DeviceState::Ready) {
        result.result = DeviceResult::NotOpen;
        return result;
    }
    if (pendingPackages_ == transferPackages()) {
        // A transfer is due from an earlier call that ended Busy or timed out: it goes
        // first, and until it has gone nothing more is taken.
        result.result = sendPending();
        if (result.result != DeviceResult::Ok) {
            return result;
        }
    }
    while (result.accepted < ops.size()) {
        if (encoder_.add(ops[result.accepted])) {
            ++result.accepted;
            continue;
        }
        result.result = stage(false);
        if (result.result != DeviceResult::Ok) {
            return result;
        }
    }
    return result;
}

DeviceResult HardSidDevice::flush()
{
    if (state_ != DeviceState::Ready) {
        return DeviceResult::NotOpen;
    }
    return stage(true);
}

// Moves closed packages from the encoder to the transfer buffer and sends the buffer when
// it holds a transfer's worth. Without `flushing` it only makes room in the encoder.
DeviceResult HardSidDevice::stage(bool flushing)
{
    for (;;) {
        const bool transferFull = pendingPackages_ == transferPackages();
        if (transferFull || (flushing && pendingPackages_ != 0 && encoder_.empty())) {
            const DeviceResult result = sendPending();
            if (result != DeviceResult::Ok) {
                return result;
            }
        }
        if (!encoder_.full() && !(flushing && !encoder_.empty())) {
            return DeviceResult::Ok;
        }
        Package package;
        const std::optional<PackageInfo> info = encoder_.take(package);
        if (!info) {
            return DeviceResult::Ok;
        }
        std::memcpy(pending_.data() + pendingPackages_ * packageSize, package.data(), packageSize);
        pendingInfo_[pendingPackages_] = *info;
        ++pendingPackages_;
    }
}

DeviceResult HardSidDevice::sendPending()
{
    // The fill rule needs the unit's own cursors, so this is where the status is read:
    // once for each transfer that is due. It goes by the cursors, as the vendor's code
    // does; pkgCount only counts what was received.
    DeviceResult result = readStatusNow();
    if (result != DeviceResult::Ok) {
        return result;
    }
    const std::size_t count = pendingPackages_;
    if (packagesInUnit() + count > maxPendingPackages
        || (reckonGuard_ && reckonedPending() + count > maxPendingPackages)) {
        ++stats_.busy;
        return DeviceResult::Busy;
    }
    result = sendBytes(std::span<const std::uint8_t>(pending_.data(), count * packageSize));
    if (result != DeviceResult::Ok) {
        // On a timeout nothing went out and the packages stay for the next try.
        return result;
    }
    const std::int64_t now = clock_.nowUs();
    for (std::size_t i = 0; i < count; ++i) {
        noteSent(pendingInfo_[i], now);
    }
    pendingPackages_ = 0;
    return DeviceResult::Ok;
}

void HardSidDevice::noteSent(const PackageInfo& info, std::int64_t nowUs) noexcept
{
    ++stats_.packagesSent;
    stats_.cyclesSent += info.cycles;
    stats_.writesSent += info.writes;

    // A package starts when the one before it ends, or now if the unit was idle. One
    // device cycle is taken as one microsecond: the unit's real rate is within a few
    // hundred ppm of that, which is nothing against a limit of whole packages.
    reckonedEndUs_ = std::max(reckonedEndUs_, nowUs) + static_cast<std::int64_t>(info.cycles);
    if (sentCount_ == sent_.size()) {
        std::copy(sent_.begin() + 1, sent_.end(), sent_.begin());
        --sentCount_;
    }
    sent_[sentCount_++] = Sent{info.cycles, reckonedEndUs_};
}

// --- Position ---------------------------------------------------------------------------

unsigned HardSidDevice::reckonedPending() const noexcept
{
    const std::int64_t now = clock_.nowUs();
    unsigned pending = 0;
    for (std::size_t i = 0; i < sentCount_; ++i) {
        if (sent_[i].endUs > now) {
            ++pending;
        }
    }
    return pending;
}

} // namespace flipsid::hardsid
