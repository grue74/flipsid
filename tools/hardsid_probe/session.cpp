// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "probe.h"

#include <flipsid/sidout/sequences.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace flipsid::probe {

using hardsid::DeviceResult;
using hardsid::DeviceState;
using hardsid::Status;
using hardsid::UsbResult;
using hardsid::UsbTransfer;
using sidout::DeviceOp;

// --- Stop requests ----------------------------------------------------------------------

namespace {

volatile std::sig_atomic_t stopFlag = 0;
volatile std::sig_atomic_t stopCount = 0;

extern "C" void onStopSignal(int signal)
{
    // No USB I/O from here (DESIGN §7.3): the main thread sees the flag within one
    // transfer timeout and silences the chips itself. A third Ctrl-C gives up on that, in
    // case the probe is stuck. Only Ctrl-C counts: a closing terminal can send its hangup
    // more than once (the system's and the shell's), and that mustn't skip the silence.
    stopFlag = 1;
    if (signal == SIGINT) {
        stopCount = stopCount + 1;
        if (stopCount >= 3) {
            std::_Exit(130);
        }
    }
    // Windows resets the handler each time it runs.
    std::signal(signal, onStopSignal);
}

} // namespace

bool stopRequested() noexcept
{
    return stopFlag != 0;
}

void installStopHandler() noexcept
{
    std::signal(SIGINT, onStopSignal);
    std::signal(SIGTERM, onStopSignal);
#if defined(_WIN32)
    std::signal(SIGBREAK, onStopSignal);
#else
    // Every way a terminal can end the probe has to end in the silence, not in a note left
    // sounding. A closed terminal or a dropped ssh session (SIGHUP) and Ctrl-\ (SIGQUIT)
    // stop it like Ctrl-C. So does Ctrl-Z (SIGTSTP): suspended, the probe would stop
    // pacing with the gate on.
    std::signal(SIGHUP, onStopSignal);
    std::signal(SIGQUIT, onStopSignal);
    std::signal(SIGTSTP, onStopSignal);
    // The exit path prints before it sends, so a reader that went away (`| tee`, `| head`,
    // both of which Ctrl-C kills first) would end the probe on its next line, before the
    // silence. Ignored, the print just fails and the silence goes out.
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

// --- The simulated unit -----------------------------------------------------------------

namespace {

// What things take on the virtual clock, rounded from the bring-up log: a 512-byte OUT
// 3-4 ms, a status read about 1 ms, 0x0081 3 ms after the mode block, and pkgCount 0
// 6-12 ms after an abort block's 0xFFFF.
constexpr std::int64_t simulatedOutUs = 3500;
constexpr std::int64_t simulatedInUs = 1000;
constexpr std::int64_t simulatedModeUs = 3000;
constexpr std::int64_t simulatedAbortUs = 12'000;
constexpr std::size_t echoOffset = 0x20;

std::uint16_t slotAfter(std::uint16_t cursor, unsigned slots) noexcept
{
    const unsigned offset =
        (cursor - hardsid::ringBase + slots * hardsid::packageSize) % hardsid::ringSize;
    return static_cast<std::uint16_t>(hardsid::ringBase + offset);
}

std::uint16_t nextSlot(std::uint16_t cursor) noexcept
{
    return slotAfter(cursor, 1);
}

void putWord(std::span<std::uint8_t> bytes, std::size_t at, std::uint16_t value) noexcept
{
    bytes[at] = static_cast<std::uint8_t>(value & 0xFF);
    bytes[at + 1] = static_cast<std::uint8_t>(value >> 8);
}

} // namespace

void SimulatedUnit::unplugBetween(std::int64_t fromUs, std::int64_t toUs) noexcept
{
    unpluggedFromUs_ = fromUs;
    unpluggedToUs_ = toUs;
}

bool SimulatedUnit::present() const noexcept
{
    const std::int64_t now = clock_.nowUs();
    return unpluggedFromUs_ < 0 || now < unpluggedFromUs_ || now >= unpluggedToUs_;
}

void SimulatedUnit::run() noexcept
{
    const std::int64_t now = clock_.nowUs();
    while (!queue_.empty() && frontEndsUs_ <= now) {
        queue_.pop_front();
        // The play cursor moves on only when another package follows: run empty, it stays
        // on the slot it executed last.
        if (!queue_.empty()) {
            playCursor_ = nextSlot(playCursor_);
            frontEndsUs_ += static_cast<std::int64_t>(queue_.front());
        }
    }
    if (modeReadyUs_ >= 0 && now >= modeReadyUs_) {
        sysMode_ = hardsid::sysModeReady;
        modeReadyUs_ = -1;
    }
    if (abortDoneUs_ >= 0 && now >= abortDoneUs_) {
        finishAbort();
    }
}

// What the status shows once pkgCount is back from 0xFFFF (runs 8 and 10): the abort block
// has taken the slot at circBuffCursor, the play cursor is on it, so the cursors read one
// package in the unit, and the bytes from 0x20 are 0xFF again.
void SimulatedUnit::finishAbort() noexcept
{
    playCursor_ = circBuffCursor_;
    circBuffCursor_ = nextSlot(circBuffCursor_);
    pkgCount_ = 0;
    slotZeroHead_.fill(0xFF);
    abortDoneUs_ = -1;
}

// Status bytes 0x20-0x3F fit the head of the ring's first slot in every block of runs 3-10.
void SimulatedUnit::land(std::span<const std::uint8_t> package) noexcept
{
    if (circBuffCursor_ == hardsid::ringBase) {
        std::copy_n(package.begin(), slotZeroHead_.size(), slotZeroHead_.begin());
    }
}

UsbResult SimulatedUnit::open()
{
    if (!present()) {
        return UsbResult::NotFound;
    }
    open_ = true;
    return UsbResult::Ok;
}

UsbResult SimulatedUnit::configuration(int& value)
{
    value = configuration_;
    return open_ ? UsbResult::Ok : UsbResult::Gone;
}

UsbResult SimulatedUnit::setConfiguration(int value)
{
    if (open_) {
        configuration_ = value;
    }
    return open_ ? UsbResult::Ok : UsbResult::Gone;
}

UsbResult SimulatedUnit::claim(int)
{
    return open_ ? UsbResult::Ok : UsbResult::Gone;
}

void SimulatedUnit::close() noexcept
{
    open_ = false;
}

UsbTransfer SimulatedUnit::bulkOut(std::uint8_t, std::span<const std::uint8_t> data, unsigned)
{
    if (!open_ || !present()) {
        return {UsbResult::Gone, 0};
    }
    clock_.sleepUs(simulatedOutUs);
    run();
    for (std::size_t at = 0; at + hardsid::packageSize <= data.size(); at += hardsid::packageSize) {
        const std::span<const std::uint8_t> package = data.subspan(at, hardsid::packageSize);
        const PackageSummary summary = summarise(package);
        if (abortDoneUs_ >= 0) {
            // The driver never sends into an abort; if something did, the abort ends first.
            finishAbort();
        }
        if (summary.command) {
            if (package[2] == 0xFF && package[3] == 0xFF) {
                // Nothing executes from here on; the cursors move when the abort is done.
                queue_.clear();
                abortDoneUs_ = clock_.nowUs() + simulatedAbortUs;
            } else if (package[2] == 0x01) {
                // Seen on a cold unit only (run 5): the block's bytes in the slot at
                // circBuffCursor, which stayed where it was, and the play cursor one slot
                // behind it.
                queue_.clear();
                land(package);
                playCursor_ = slotAfter(circBuffCursor_, hardsid::ringPackages - 1);
                pkgCount_ = 0;
                modeReadyUs_ = clock_.nowUs() + simulatedModeUs;
            }
            continue;
        }
        if (hardsid::packagesInUnit(playCursor_, circBuffCursor_) >= hardsid::ringPackages - 1) {
            ++overfills_;
            continue;
        }
        if (queue_.empty()) {
            // An idle unit starts it at once, and the play cursor goes to its slot.
            playCursor_ = circBuffCursor_;
            frontEndsUs_ = clock_.nowUs() + static_cast<std::int64_t>(summary.cycles);
        }
        queue_.push_back(summary.cycles);
        land(package);
        circBuffCursor_ = nextSlot(circBuffCursor_);
        ++pkgCount_;
        writes_ += summary.writes;
    }
    return {UsbResult::Ok, data.size()};
}

UsbTransfer SimulatedUnit::bulkIn(std::uint8_t, std::span<std::uint8_t> data, unsigned)
{
    if (!open_ || !present()) {
        return {UsbResult::Gone, 0};
    }
    clock_.sleepUs(simulatedInUs);
    run();
    if (data.size() < hardsid::statusSize) {
        return {UsbResult::Error, 0};
    }
    std::fill(data.begin(), data.end(), std::uint8_t{0});
    // The two constants every status of the unit had, whatever they mean.
    putWord(data, 0x12, 0x2000);
    putWord(data, 0x16, 0x07D0);
    // A running count of the packages received, not a queue length; 0xFFFF while an abort
    // is carried out.
    putWord(data, hardsid::statusOffsetPkgCount,
            abortDoneUs_ >= 0 ? hardsid::pkgCountAborting : pkgCount_);
    std::copy(slotZeroHead_.begin(), slotZeroHead_.end(), data.begin() + echoOffset);
    putWord(data, hardsid::statusOffsetPlayCursor, playCursor_);
    putWord(data, hardsid::statusOffsetCircBuffCursor, circBuffCursor_);
    putWord(data, hardsid::statusOffsetSysMode, sysMode_);
    return {UsbResult::Ok, hardsid::statusSize};
}

// --- Tracing ----------------------------------------------------------------------------

PackageSummary summarise(std::span<const std::uint8_t> package) noexcept
{
    PackageSummary summary;
    const std::size_t words = std::min(package.size() / 2, hardsid::wordsPerPackage);
    for (std::size_t i = 0; i < words; ++i) {
        const std::uint8_t data = package[2 * i];
        const std::uint8_t command = package[2 * i + 1];
        if (command == hardsid::commandEnd && data == 0xFF) {
            summary.endMarker = true;
            summary.command = i == 0;
            break;
        }
        if (command == hardsid::commandDelayLow) {
            summary.cycles += data;
        } else if (command == hardsid::commandDelayHigh) {
            summary.cycles += static_cast<std::uint64_t>(data) << 8;
        } else {
            ++summary.writes;
        }
        ++summary.words;
    }
    return summary;
}

namespace {

// A package is mostly zeros after its end marker, so those are counted, not printed. A
// status block is printed whole: what its unnamed bytes mean is still to be found out.
void printHex(std::span<const std::uint8_t> bytes, bool trimZeros = true)
{
    std::size_t end = bytes.size();
    while (trimZeros && end > 0 && bytes[end - 1] == 0) {
        --end;
    }
    end = std::min(bytes.size(), (end + 1) & ~std::size_t{1});
    for (std::size_t at = 0; at < end; at += 16) {
        std::printf("                  %04zx ", at);
        for (std::size_t i = at; i < std::min(at + 16, end); ++i) {
            std::printf(" %02X", bytes[i]);
        }
        std::printf("\n");
    }
    if (end < bytes.size()) {
        std::printf("                  %04zx  (%zu zero bytes)\n", end, bytes.size() - end);
    }
}

void printPackage(std::span<const std::uint8_t> package)
{
    const PackageSummary summary = summarise(package);
    if (summary.command) {
        const bool abort = package[2] == 0xFF && package[3] == 0xFF;
        std::printf("                  %s block\n", abort ? "abort" : "mode");
    } else {
        std::printf("                  package: %zu words, %zu writes, %llu cycles of delay, %s\n",
                    summary.words, summary.writes,
                    static_cast<unsigned long long>(summary.cycles),
                    summary.endMarker ? "then FF FF" : "no FF FF");
    }
    printHex(package);
}

} // namespace

void TraceTransport::reportSame() noexcept
{
    if (sameIn_ != 0) {
        std::printf("                  (%llu more status reads the same)\n",
                    static_cast<unsigned long long>(sameIn_));
    }
    sameIn_ = 0;
}

void TraceTransport::reportHidden() noexcept
{
    reportSame();
    if (hiddenOut_ != 0 || hiddenIn_ != 0) {
        std::printf("                  (not shown: %llu bulk OUT, %llu status reads; --verbose "
                    "shows all)\n",
                    static_cast<unsigned long long>(hiddenOut_),
                    static_cast<unsigned long long>(hiddenIn_));
    }
    hiddenOut_ = 0;
    hiddenIn_ = 0;
}

void TraceTransport::all() noexcept
{
    reportHidden();
    limited_ = false;
}

void TraceTransport::budget(int packages, int changes) noexcept
{
    reportHidden();
    limited_ = true;
    packagesLeft_ = packages;
    changesLeft_ = changes;
}

UsbResult TraceTransport::open()
{
    const UsbResult result = inner_.open();
    reportSame();
    std::printf("[%10.3f ms] usb open -> %s\n", sinceMarkMs(), hardsid::usbResultName(result));
    return result;
}

UsbResult TraceTransport::configuration(int& value)
{
    const UsbResult result = inner_.configuration(value);
    reportSame();
    std::printf("[%10.3f ms] get configuration -> %s, value %d\n", sinceMarkMs(),
                hardsid::usbResultName(result), value);
    return result;
}

UsbResult TraceTransport::setConfiguration(int value)
{
    const UsbResult result = inner_.setConfiguration(value);
    reportSame();
    std::printf("[%10.3f ms] set configuration %d -> %s\n", sinceMarkMs(), value,
                hardsid::usbResultName(result));
    return result;
}

UsbResult TraceTransport::claim(int interfaceNumber)
{
    const UsbResult result = inner_.claim(interfaceNumber);
    reportSame();
    std::printf("[%10.3f ms] claim interface %d -> %s\n", sinceMarkMs(), interfaceNumber,
                hardsid::usbResultName(result));
    return result;
}

void TraceTransport::close() noexcept
{
    inner_.close();
    reportHidden();
    std::printf("[%10.3f ms] usb close\n", sinceMarkMs());
}

UsbTransfer TraceTransport::bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                                    unsigned timeoutMs)
{
    const UsbTransfer transfer = inner_.bulkOut(endpoint, data, timeoutMs);
    const bool command = data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFF;
    const bool whole = transfer.result == UsbResult::Ok && transfer.transferred == data.size();
    if (limited_ && !verbose_ && !command && whole) {
        if (packagesLeft_ <= 0) {
            ++hiddenOut_;
            return transfer;
        }
        --packagesLeft_;
    }
    reportSame();
    std::printf("[%10.3f ms] OUT 0x%02X %4zu B -> %s, %zu sent\n", sinceMarkMs(), endpoint,
                data.size(), hardsid::usbResultName(transfer.result), transfer.transferred);
    if (data.size() % hardsid::packageSize == 0) {
        for (std::size_t at = 0; at < data.size(); at += hardsid::packageSize) {
            printPackage(data.subspan(at, hardsid::packageSize));
        }
    } else {
        // The rest of a package that stopped part-way.
        printHex(data);
    }
    return transfer;
}

UsbTransfer TraceTransport::bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data,
                                   unsigned timeoutMs)
{
    const UsbTransfer transfer = inner_.bulkIn(endpoint, data, timeoutMs);
    const std::size_t got = std::min(transfer.transferred, data.size());
    const std::optional<Status> status =
        transfer.result == UsbResult::Ok
            ? hardsid::parseStatus(std::span<const std::uint8_t>(data.data(), got))
            : std::nullopt;
    if (!status) {
        reportSame();
        std::printf("[%10.3f ms] IN  0x%02X %4zu B -> %s, %zu read\n", sinceMarkMs(), endpoint,
                    data.size(), hardsid::usbResultName(transfer.result), transfer.transferred);
        if (got != 0) {
            printHex(std::span<const std::uint8_t>(data.data(), got), false);
        }
        return transfer;
    }
    const std::array<std::uint16_t, 4> fields = {status->pkgCount, status->playCursor,
                                                 status->circBuffCursor, status->sysMode};
    const bool changed = !hasShown_ || fields != shown_;
    hasShown_ = true;
    shown_ = fields;
    if (limited_ && !verbose_) {
        if (!changed || changesLeft_ <= 0) {
            ++hiddenIn_;
            return transfer;
        }
        --changesLeft_;
    } else if (!verbose_ && !changed) {
        // A poll loop reads the same status many times: counted, and said in one line.
        ++sameIn_;
        return transfer;
    }
    reportSame();
    std::printf("[%10.3f ms] IN  0x%02X   64 B -> ok: pkgCount 0x%04X  play 0x%04X  circ 0x%04X  "
                "mode 0x%04X  (%u in the unit)\n",
                sinceMarkMs(), endpoint, status->pkgCount, status->playCursor,
                status->circBuffCursor, status->sysMode,
                hardsid::packagesInUnit(status->playCursor, status->circBuffCursor));
    // All 64 bytes whenever one that the line above doesn't name differs from the block
    // last printed in hex.
    std::array<std::uint8_t, hardsid::statusSize> unnamed = status->raw;
    std::fill(unnamed.begin() + hardsid::statusOffsetPkgCount,
              unnamed.begin() + hardsid::statusOffsetSysMode + 2, std::uint8_t{0});
    if ((!limited_ || verbose_) && (verbose_ || !hasHex_ || unnamed != hex_)) {
        printHex(std::span<const std::uint8_t>(data.data(), got), false);
        hasHex_ = true;
        hex_ = unnamed;
    }
    return transfer;
}

// --- RateMeter --------------------------------------------------------------------------

void RateMeter::sample(const Status& status, std::uint64_t position, bool idle,
                       std::int64_t nowUs) noexcept
{
    if (previousUs >= 0) {
        longestGapUs = std::max(longestGapUs, nowUs - previousUs);
    }
    previousUs = nowUs;

    if (idle) {
        ++emptySeen;
    }
    mostInUnit = std::max(mostInUnit,
                          hardsid::packagesInUnit(status.playCursor, status.circBuffCursor));
    if (status.sysMode != hardsid::sysModeReady) {
        if (modeNotReady++ == 0) {
            firstBadMode = status.sysMode;
        }
    }
    const bool cursorMoved = hasCursor && status.playCursor != lastCursor;
    if (cursorMoved) {
        const auto step =
            static_cast<std::uint16_t>((status.playCursor - lastCursor) & (hardsid::ringSize - 1));
        ++cursorMoves;
        cursorBytes += step;
        smallestStep = smallestStep == 0 ? step : std::min(smallestStep, step);
        largestStep = std::max(largestStep, step);
    }
    hasCursor = true;
    lastCursor = status.playCursor;

    // A package boundary: the play cursor went on to the next package since the last
    // sample. The time is that of the read that saw it, late by up to one poll at both
    // ends of a run alike. Only a cursor move counts: the end of a queue's last package is
    // told by the host's reckoning, which would time the unit by the host's own clock.
    if (samples != 0 && cursorMoved && position > lastSeenPosition) {
        if (firstUs < 0) {
            firstUs = nowUs;
            firstPosition = position;
        }
        lastUs = nowUs;
        lastPosition = position;
    }
    lastSeenPosition = position;
    ++samples;
}

double RateMeter::cyclesPerSecond() const noexcept
{
    if (!valid()) {
        return 0.0;
    }
    return static_cast<double>(lastPosition - firstPosition) * 1e6
           / static_cast<double>(lastUs - firstUs);
}

// --- Session ----------------------------------------------------------------------------

Session::Session(const Options& options) : options_(options)
{
    if (options_.dryRun) {
        std::printf("DRY RUN: no USB I/O. A simulated unit answers (a 16-slot ring at exactly "
                    "1 MHz, on a\nvirtual clock), with the status words the real one was "
                    "measured to give. It shows what the\nprobe would send; what wasn't "
                    "measured on the HardSID, it can't show.\n\n");
        clock_ = &virtualClock_;
        simulated_ = std::make_unique<SimulatedUnit>(virtualClock_);
        trace_ = std::make_unique<TraceTransport>(*simulated_, *clock_, options_.verbose);
    } else {
        clock_ = &hardsid::steadyDeviceClock();
        std::string error;
        host_ = hardsid::createUsbHost(error);
        if (!host_) {
            std::fprintf(stderr, "FAIL: the USB layer didn't start: %s\n", error.c_str());
            return;
        }
        real_ = host_->transport(options_.port);
        trace_ = std::make_unique<TraceTransport>(*real_, *clock_, options_.verbose);
    }
    device_ = std::make_unique<hardsid::HardSidDevice>(*trace_, *clock_);
    // The model of the unit the transport opens: the one at --port, else the first of the
    // family, as the transport picks it.
    hardsid::Model model = hardsid::Model::FourU;
    std::vector<hardsid::UsbDeviceInfo> units;
    if (host_ && host_->list(units) == hardsid::UsbResult::Ok) {
        for (const hardsid::UsbDeviceInfo& info : units) {
            if (options_.port.empty() || info.location() == options_.port) {
                if (const auto found = hardsid::modelOf(info.productId)) {
                    model = *found;
                    break;
                }
            }
        }
    }
    if (options_.model && *options_.model != model && host_) {
        std::printf("NOTE: --model says another model than the unit found; going by --model.\n");
    }
    model = options_.model.value_or(model);
    device_->setModel(model);
    if (model != hardsid::Model::FourU) {
        std::printf("Model: %s (%u socket%s). Built from the reference code alone: nothing of it "
                    "was run on a unit before.\n\n",
                    model == hardsid::Model::UPlay ? "HardSID UPlay" : "HardSID Uno",
                    hardsid::socketCount(model), hardsid::socketCount(model) == 1 ? "" : "s");
    }
    usable_ = true;
}

Session::~Session()
{
    finish();
}

void Session::explain(DeviceResult result) const
{
    switch (result) {
    case DeviceResult::Ok:
        break;
    case DeviceResult::Gone:
        std::printf("NOT CONNECTED: no HardSID 4U%s%s (USB: %s).\n",
                    options_.port.empty() ? "" : " at port ", options_.port.c_str(),
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::InUse:
        std::printf("IN USE: another program has the unit (USB: %s at the claim).\n",
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::Failed:
        std::printf("FAILED: %s (USB: %s).\n", hardsid::deviceFailureText(device_->failure()),
                    hardsid::usbResultName(device_->lastUsbResult()));
        break;
    case DeviceResult::Busy:
    case DeviceResult::Timeout:
    case DeviceResult::NotOpen:
        std::printf("FAILED: %s.\n", hardsid::deviceResultName(result));
        break;
    }
}

bool Session::claim()
{
    const DeviceResult result = device_->claim();
    if (result != DeviceResult::Ok) {
        explain(result);
        return false;
    }
    std::printf("Claimed interface %d. The configuration read %d: %s.\n", hardsid::usbInterface,
                device_->configurationRead(),
                device_->configurationWasSet() ? "it had to be set to 1" : "nothing was set");
    return true;
}

bool Session::open(const SocketSet& sockets)
{
    hardsid::OpenParams params;
    params.shape = options_.shape;
    params.sockets = sockets;
    const DeviceResult result = device_->open(params);
    sampleStatus();
    if (result != DeviceResult::Ok) {
        explain(result);
        return false;
    }
    std::string reset;
    for (unsigned socket = 0; socket < socketCount; ++socket) {
        if (sockets[socket]) {
            // The reset left every register it reaches at 0.
            image_[socket].fill(0);
            touched_[socket] = true;
            reset += reset.empty() ? "" : ", ";
            reset += std::to_string(socket + 1);
        }
    }
    std::printf("Open sequence done: configuration %s; mode block %s; abort block %s; reset %s%s.\n",
                device_->configurationWasSet() ? "set to 1" : "was 1 already",
                device_->lastModeUs() >= 0 ? "sent" : "not needed",
                device_->lastAbortUs() >= 0 ? "sent" : "not needed",
                reset.empty() ? "of no socket (no SID write)" : "queued for socket ", reset.c_str());
    inPackage_ = 0;
    return true;
}

void Session::sampleStatus()
{
    const std::uint64_t reads = device_->stats().statusReads;
    if (reads != sampledReads_) {
        sampledReads_ = reads;
        meter_.sample(device_->lastStatus(), device_->position(), device_->queueEmpty(),
                      clock_->nowUs());
    }
}

template <typename Call> bool Session::retry(Call&& call, bool ignoreStop)
{
    std::int64_t busySinceUs = -1;
    std::int64_t limitUs = 0;
    for (;;) {
        if (!ignoreStop && stopRequested()) {
            return false;
        }
        const DeviceResult result = call();
        sampleStatus();
        if (result == DeviceResult::Ok) {
            return true;
        }
        if (result == DeviceResult::Busy) {
            // The unit holds eight packages: one of them ends before long, or it is stuck.
            const std::int64_t now = clock_->nowUs();
            if (busySinceUs < 0) {
                busySinceUs = now;
                limitUs = 3'000'000 + static_cast<std::int64_t>(device_->queuedCycles());
            } else if (now - busySinceUs > limitUs) {
                std::printf("FAIL: the unit stayed busy for %.1f s: its queue isn't draining "
                            "(%u packages in the unit).\n",
                            static_cast<double>(now - busySinceUs) / 1e6, device_->packagesInUnit());
                return false;
            }
            clock_->sleepUs(hardsid::pollIntervalUs);
            continue;
        }
        if (result == DeviceResult::Timeout) {
            // Nothing went out. The device gives up at the third in a row.
            std::printf("[%10.3f ms] a transfer timed out; trying again\n", trace_->sinceMarkMs());
            continue;
        }
        explain(result);
        return false;
    }
}

bool Session::sendOne(const DeviceOp& op, bool ignoreStop)
{
    const bool sent = retry(
        [this, &op] { return device_->submit(std::span<const DeviceOp>(&op, 1)).result; }, ignoreStop);
    if (sent && op.write && sidout::isValid(op)) {
        image_[op.socket][op.reg] = op.value;
        touched_[op.socket] = true;
    }
    return sent;
}

bool Session::flushPaced(bool ignoreStop)
{
    inPackage_ = 0;
    return retry([this] { return device_->flush(); }, ignoreStop);
}

bool Session::flush()
{
    return flushPaced(false);
}

bool Session::send(const DeviceOp& op)
{
    DeviceOp rest = op;
    // The vendor's shape has no package ends of ours: a package goes when it is full.
    const bool spans = span_ != 0 && options_.shape != hardsid::PackageShape::Stream;
    while (spans && rest.delay != 0 && inPackage_ + rest.delay > span_) {
        const std::uint64_t room = span_ > inPackage_ ? span_ - inPackage_ : 0;
        if (room >= hardsid::minDelay) {
            if (rest.delay - room < (rest.write ? hardsid::minWriteDelay : hardsid::minDelay)) {
                // Splitting would leave a remainder under the floor, which the encoder would
                // have to pad: let this package run that little over instead.
                break;
            }
            if (!sendOne(sidout::delayOp(static_cast<std::uint32_t>(room)), false)) {
                return false;
            }
            rest.delay -= static_cast<std::uint32_t>(room);
        }
        if (!flushPaced(false)) {
            return false;
        }
    }
    if (!sendOne(rest, false)) {
        return false;
    }
    inPackage_ += rest.delay;
    return true;
}

bool Session::send(std::span<const DeviceOp> ops)
{
    for (const DeviceOp& op : ops) {
        if (!send(op)) {
            return false;
        }
    }
    return true;
}

bool Session::idle(std::uint64_t cycles)
{
    // One op holds 32 bits of delay; a piece of a minute keeps the arithmetic simple.
    constexpr std::uint64_t piece = 60'000'000;
    while (cycles != 0) {
        const std::uint64_t now = std::min(cycles, piece);
        if (!send(sidout::delayOp(static_cast<std::uint32_t>(now)))) {
            return false;
        }
        cycles -= now;
    }
    return true;
}

bool Session::status(Status& out)
{
    const DeviceResult result = device_->readStatus(out);
    sampleStatus();
    if (result != DeviceResult::Ok) {
        explain(result);
        return false;
    }
    return true;
}

bool Session::sleepMs(double ms)
{
    auto leftUs = static_cast<std::int64_t>(ms * 1000.0);
    while (leftUs > 0) {
        if (stopRequested()) {
            return false;
        }
        const std::int64_t slice = std::min<std::int64_t>(leftUs, 10'000);
        clock_->sleepUs(slice);
        leftUs -= slice;
    }
    return !stopRequested();
}

bool Session::drain(double timeoutMs, double pollMs)
{
    const std::int64_t start = clock_->nowUs();
    for (;;) {
        if (stopRequested()) {
            return false;
        }
        Status now;
        const DeviceResult result = device_->readStatus(now);
        sampleStatus();
        if (result == DeviceResult::Ok && device_->queueEmpty()) {
            return true;
        }
        if (result != DeviceResult::Ok && result != DeviceResult::Timeout) {
            explain(result);
            return false;
        }
        if (static_cast<double>(clock_->nowUs() - start) > timeoutMs * 1000.0) {
            std::printf("FAIL: the queue didn't empty in %.0f ms (%u packages in the unit).\n", timeoutMs,
                        device_->packagesInUnit());
            return false;
        }
        clock_->sleepUs(static_cast<std::int64_t>(pollMs * 1000.0));
    }
}

bool Session::watch(double durationMs, double pollMs)
{
    const std::int64_t start = clock_->nowUs();
    while (static_cast<double>(clock_->nowUs() - start) < durationMs * 1000.0) {
        if (stopRequested()) {
            return false;
        }
        Status now;
        const DeviceResult result = device_->readStatus(now);
        sampleStatus();
        if (result != DeviceResult::Ok && result != DeviceResult::Timeout) {
            explain(result);
            return false;
        }
        clock_->sleepUs(static_cast<std::int64_t>(pollMs * 1000.0));
    }
    return true;
}

bool Session::silence()
{
    if (!silenceNow(true)) {
        return false;
    }
    forgetTouched();
    return true;
}

// The silence for every socket this session wrote to, with $18 = 0 as on quit, and a wait
// until the unit has executed it. The sends don't look at the stop flag: this is what a
// stop asks for. `ranToEnd`: the command finished as it meant to, so what is queued is the
// rest of what it meant to play.
bool Session::silenceNow(bool ranToEnd)
{
    // The silence goes in behind a queue this short; a longer one is dealt with first.
    constexpr std::uint64_t shortQueue = 250'000;

    if (device_->state() != DeviceState::Ready) {
        return false;
    }
    Status now;
    if (device_->readStatus(now) != DeviceResult::Ok) {
        return false;
    }
    std::uint64_t queued = device_->queuedCycles();
    if (queued > shortQueue && ranToEnd && !stopRequested()) {
        // Let it play out. With the vendor's shape a whole note is one package, and without
        // this every note would end by the abort block, which only step 10 checks. The
        // abort stays for what has to be cut short: a stop request or a failure.
        std::printf("Waiting for what is still queued (%llu cycles) to play out.\n",
                    static_cast<unsigned long long>(queued));
        const std::int64_t start = clock_->nowUs();
        const std::int64_t limitUs = 3'000'000 + static_cast<std::int64_t>(queued);
        while (queued > shortQueue && !stopRequested() && clock_->nowUs() - start < limitUs) {
            clock_->sleepUs(5000);
            const DeviceResult result = device_->readStatus(now);
            if (result == DeviceResult::Timeout) {
                continue;
            }
            if (result != DeviceResult::Ok) {
                return false;
            }
            queued = device_->queuedCycles();
        }
    }
    std::uint64_t ahead = queued;
    if (queued > shortQueue) {
        // Too much to wait out with a note sounding: drop it. With a short queue the abort
        // is left alone, because the silence gets its turn soon enough without it.
        std::printf("Dropping what is still queued (%llu cycles) with an abort.\n",
                    static_cast<unsigned long long>(queued));
        if (device_->abort() != DeviceResult::Ok) {
            return false;
        }
        ahead = 0;
    } else {
        device_->discardUnsent();
    }
    inPackage_ = 0;

    std::array<sidout::SocketState, socketCount> states{};
    std::size_t count = 0;
    for (unsigned socket = 0; socket < socketCount; ++socket) {
        if (touched_[socket]) {
            states[count++] = sidout::socketStateFromImage(
                static_cast<std::uint8_t>(socket),
                std::span<const std::uint8_t, sidout::sidRegisterCount>(image_[socket]));
        }
    }
    const sidout::OpSequence sequence = sidout::silenceSequence(
        std::span<const sidout::SocketState>(states.data(), count), sidout::VolumeRegister::Zero);
    for (const DeviceOp& op : sequence) {
        if (!sendOne(op, true)) {
            return false;
        }
    }
    if (!flushPaced(true)) {
        return false;
    }
    const auto waitMs = static_cast<unsigned>(1000 + (ahead + sequence.cycles()) / 1000);
    // Empty by the cursors and by the reckoning: the cursors alone read the same while the
    // last package, the one with the silence in it, still runs.
    return device_->waitEmpty(waitMs) == DeviceResult::Ok;
}

int Session::finish(bool ranToEnd)
{
    if (finished_) {
        return finishCode_;
    }
    finished_ = true;
    if (!usable_) {
        return finishCode_;
    }
    trace_->all();
    const bool sounded = std::any_of(touched_.begin(), touched_.end(), [](bool on) { return on; });
    if (!sounded) {
        // No SID write went out (or the open sequence's reset is the last thing the chips
        // got): there is nothing to silence. A UPlay or a Uno is switched off all the same.
        device_->powerOff();
        device_->close();
        return finishCode_;
    }

    std::printf("\nLeaving the chips silent%s:\n", stopRequested() ? " (stop requested)" : "");
    bool silent = silenceNow(ranToEnd);
    if (!silent) {
        // The open sequence is a silence of its own: it aborts what is queued and resets
        // the sockets. It also is the only way back after a failure.
        std::printf("That didn't go through: opening the unit again, which aborts and resets.\n");
        hardsid::OpenParams params;
        params.shape = options_.shape;
        params.sockets = touched_;
        silent = device_->open(params) == DeviceResult::Ok
                 && device_->waitEmpty(1000) == DeviceResult::Ok;
    }
    device_->powerOff();
    device_->close();
    if (silent) {
        std::printf("Chips silent: silence sequence executed, $18 = 0, queue empty.\n");
    } else {
        std::printf("\n"
                    "*** COULD NOT SILENCE THE UNIT. ***\n"
                    "*** If a note still sounds: run 'hardsid_probe silence', or switch the "
                    "HardSID off. ***\n\n");
        finishCode_ = exitNotSilenced;
    }
    return finishCode_;
}

} // namespace flipsid::probe
