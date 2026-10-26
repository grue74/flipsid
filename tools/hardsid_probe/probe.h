// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hardsid_probe's shared pieces: the options, the tracing transport that prints every
// transfer, the simulated unit behind --dry-run, and the Session that paces packages and
// leaves the chips silent however a command ends.

#pragma once

#include <flipsid/hardsid/device.h>
#include <flipsid/hardsid/protocol.h>
#include <flipsid/hardsid/transport.h>
#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <optional>
#include <string>

namespace flipsid::probe {

inline constexpr unsigned socketCount = sidout::maxSockets;
using SocketSet = std::array<bool, socketCount>;

// The scheduler's package span (DESIGN §7.3): a package holds at most this much of the
// timeline, so at most 8 x 15 ms are ever in the unit and a command can stop within that.
inline constexpr std::uint32_t packageSpan = 15'000;

struct Options {
    std::string command;
    bool help = false;
    bool dryRun = false;
    bool verbose = false;
    hardsid::PackageShape shape = hardsid::PackageShape::A;
    // What is in each socket, for the texts only: nothing detects a chip. The default is
    // the unit this was written for (DESIGN §7.3, user decision 2026-10-10).
    std::array<std::string, socketCount> chips = {"6581", "6581", "6581", "8580"};
    std::string port;
    // --model: which of the family (#304). Not given: the model of the unit found, and
    // the 4U on a dry run.
    std::optional<hardsid::Model> model;

    int socket = 0;  // 1-4 as numbered on the unit; 0: not given
    unsigned fn = 0;
    std::string wave;
    double seconds = -1.0;
    double hold = -1.0;
    double wait = 60.0;
    std::uint32_t delay = 0;
    std::uint32_t packages = 0;
    std::uint32_t gap = 4;
    std::string variant = "a";
    // --dry-run only, and not in the usage text: how long the simulated unit stays
    // unplugged in `replug`, so the "it never came back" path can be seen without hardware.
    double simulatedUnplug = 2.0;
};

// Exit codes.
inline constexpr int exitPass = 0;
inline constexpr int exitFail = 1;
inline constexpr int exitUsage = 2;
inline constexpr int exitNotSilenced = 3;

// Set by SIGINT and SIGTERM, and on POSIX by SIGHUP, SIGQUIT and SIGTSTP. Every wait in
// the probe looks at it; the handler does no I/O. Also ignores SIGPIPE, so a closed
// stdout can't end the probe before the silence.
bool stopRequested() noexcept;
void installStopHandler() noexcept;

// --- Clocks -----------------------------------------------------------------------------

// --dry-run's time: it moves only when something sleeps or a simulated transfer runs, so a
// ten-minute run prints at once.
class VirtualClock final : public hardsid::DeviceClock {
public:
    std::int64_t nowUs() noexcept override { return now_; }
    void sleepUs(std::int64_t us) noexcept override { now_ += us > 0 ? us : 0; }

private:
    std::int64_t now_ = 0;
};

// --- The simulated unit -----------------------------------------------------------------

// What --dry-run talks to instead of USB: a 16-slot ring that executes the delays of the
// packages it gets on the virtual clock at exactly 1 MHz, and answers status reads as the
// unit was measured to (docs/hardsid-bringup-log.md, runs 3-8): pkgCount a running count
// of packages received, the play cursor on the slot that is executing or was executed
// last, a slot taken by the abort and the mode block each, the head of the ring's first
// slot from 0x20. It starts cold and unconfigured. It shows that the probe's own logic holds together; what it
// wasn't taught from a measurement, it can't show.
class SimulatedUnit final : public hardsid::UsbTransport {
public:
    explicit SimulatedUnit(VirtualClock& clock) noexcept : clock_(clock) {}

    hardsid::UsbResult open() override;
    hardsid::UsbResult configuration(int& value) override;
    hardsid::UsbResult setConfiguration(int value) override;
    hardsid::UsbResult claim(int interfaceNumber) override;
    hardsid::UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                                 unsigned timeoutMs) override;
    hardsid::UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data,
                                unsigned timeoutMs) override;
    void close() noexcept override;

    // "Unplugs" the unit for this stretch of virtual time, for the replug command.
    void unplugBetween(std::int64_t fromUs, std::int64_t toUs) noexcept;
    bool present() const noexcept;
    // Packages that arrived with 15 slots between the cursors (a 16th would read as an
    // empty ring): the probe must keep this at 0.
    unsigned overfills() const noexcept { return overfills_; }
    std::uint64_t writes() const noexcept { return writes_; }

private:
    void run() noexcept;
    void finishAbort() noexcept;
    void land(std::span<const std::uint8_t> package) noexcept;
    // 0x20-0x3F of a cold unit's status (run 3).
    static constexpr std::array<std::uint8_t, 32> erasedHead() noexcept
    {
        std::array<std::uint8_t, 32> head{};
        for (std::uint8_t& byte : head) {
            byte = 0xFF;
        }
        return head;
    }

    VirtualClock& clock_;
    bool open_ = false;
    int configuration_ = 0;           // unconfigured, as macOS leaves a cold unit
    std::uint16_t sysMode_ = 0x0000;  // cold, so the mode block is shown
    std::int64_t modeReadyUs_ = -1;
    std::uint16_t pkgCount_ = 0;      // received since the last abort or mode block
    std::uint16_t playCursor_ = hardsid::ringBase;
    std::uint16_t circBuffCursor_ = hardsid::ringBase;
    // The delay sum of each package not yet executed to its end; the front one is running.
    std::deque<std::uint64_t> queue_;
    std::int64_t frontEndsUs_ = 0;
    std::int64_t abortDoneUs_ = -1;   // pkgCount reads 0xFFFF until then
    std::array<std::uint8_t, 32> slotZeroHead_ = erasedHead();
    unsigned overfills_ = 0;
    std::uint64_t writes_ = 0;
    std::int64_t unpluggedFromUs_ = -1;
    std::int64_t unpluggedToUs_ = -1;
};

// --- Tracing ----------------------------------------------------------------------------

// What a 512-byte package holds, read back from its bytes.
struct PackageSummary {
    bool command = false;     // the first word is FF FF: a mode or an abort block
    std::size_t words = 0;    // before the end marker
    std::size_t writes = 0;
    std::uint64_t cycles = 0;
    bool endMarker = false;
};
PackageSummary summarise(std::span<const std::uint8_t> package) noexcept;

// Prints what goes over the transport. A command narrows it for a long loop, so ten
// minutes of packages don't scroll the result away; --verbose keeps everything.
class TraceTransport final : public hardsid::UsbTransport {
public:
    TraceTransport(hardsid::UsbTransport& inner, hardsid::DeviceClock& clock, bool verbose) noexcept
        : inner_(inner), clock_(clock), verbose_(verbose)
    {
        markUs_ = clock_.nowUs();
    }

    // Everything, from now on.
    void all() noexcept;
    // The next `packages` bulk OUTs and the next `changes` status reads that differ from
    // the one before; then nothing but command blocks and failures.
    void budget(int packages, int changes) noexcept;
    // Timestamps count from here.
    void mark() noexcept { markUs_ = clock_.nowUs(); }
    double sinceMarkMs() const noexcept
    {
        return static_cast<double>(clock_.nowUs() - markUs_) / 1000.0;
    }

    hardsid::UsbResult open() override;
    hardsid::UsbResult configuration(int& value) override;
    hardsid::UsbResult setConfiguration(int value) override;
    hardsid::UsbResult claim(int interfaceNumber) override;
    hardsid::UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data,
                                 unsigned timeoutMs) override;
    hardsid::UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data,
                                unsigned timeoutMs) override;
    void close() noexcept override;

private:
    void reportHidden() noexcept;
    void reportSame() noexcept;

    hardsid::UsbTransport& inner_;
    hardsid::DeviceClock& clock_;
    bool verbose_;
    std::int64_t markUs_ = 0;
    bool limited_ = false;
    int packagesLeft_ = 0;
    int changesLeft_ = 0;
    std::uint64_t hiddenOut_ = 0;
    std::uint64_t hiddenIn_ = 0;
    bool hasShown_ = false;
    std::array<std::uint16_t, 4> shown_{};  // pkgCount, play, circ, mode of the last status
    std::uint64_t sameIn_ = 0;
    bool hasHex_ = false;
    // The last block printed in hex, without the four words the status line names.
    std::array<std::uint8_t, hardsid::statusSize> hex_{};
};

// --- Session ----------------------------------------------------------------------------

// What a status-polling loop gathers: where the unit's timeline was, when.
struct RateMeter {
    // `idle`: the device's queueEmpty() as of this status.
    void sample(const hardsid::Status& status, std::uint64_t position, bool idle,
                std::int64_t nowUs) noexcept;
    bool valid() const noexcept { return firstUs >= 0 && lastUs > firstUs; }
    // Device cycles per host second between the first and the last package boundary seen.
    double cyclesPerSecond() const noexcept;

    std::int64_t firstUs = -1;
    std::int64_t lastUs = -1;
    std::uint64_t firstPosition = 0;
    std::uint64_t lastPosition = 0;
    std::uint64_t lastSeenPosition = 0;
    std::uint64_t samples = 0;
    std::uint64_t emptySeen = 0;       // status reads that found the unit idle
    std::uint64_t modeNotReady = 0;    // status reads whose sysMode wasn't 0x0081
    std::uint16_t firstBadMode = 0;
    // The play cursor's moves: how many, and the smallest and largest step seen.
    bool hasCursor = false;
    std::uint16_t lastCursor = 0;
    std::uint64_t cursorMoves = 0;
    std::uint64_t cursorBytes = 0;
    std::uint16_t smallestStep = 0;
    std::uint16_t largestStep = 0;
    unsigned mostInUnit = 0;           // by the cursors, the executing package included
    std::int64_t longestGapUs = 0;     // between two status reads
    std::int64_t previousUs = -1;
};

// One run of the probe against the unit (or the simulated one): the device, its trace,
// paced sending, and the promise that the chips are silent when it ends. The destructor
// keeps that promise too, so an early return or an exception can't skip it.
class Session {
public:
    explicit Session(const Options& options);
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // False when the USB layer couldn't be started; the reason was printed.
    bool usable() const noexcept { return usable_; }
    hardsid::Model model() const noexcept { return device_->model(); }
    hardsid::HardSidDevice& device() noexcept { return *device_; }
    TraceTransport& trace() noexcept { return *trace_; }
    hardsid::DeviceClock& clock() noexcept { return *clock_; }
    hardsid::UsbHost* host() noexcept { return host_.get(); }
    SimulatedUnit* simulated() noexcept { return simulated_.get(); }
    RateMeter& meter() noexcept { return meter_; }
    const Options& options() const noexcept { return options_; }

    // The claim alone (checklist step 3). Prints how it went.
    bool claim();
    // The whole open sequence, with a reset of `sockets`. Prints how it went.
    bool open(const SocketSet& sockets);
    // Says why the last device call failed.
    void explain(hardsid::DeviceResult result) const;

    // A package holds at most this much delay; 0 means the caller ends packages itself
    // with flush(). Ignored with the vendor's shape, whose packages only end when full.
    void setSpan(std::uint32_t cycles) noexcept { span_ = cycles; }
    // Queues ops, waiting out Busy. False on a failure or a stop request.
    bool send(const sidout::DeviceOp& op);
    bool send(std::span<const sidout::DeviceOp> ops);
    // A stretch of the timeline with no write.
    bool idle(std::uint64_t cycles);
    // Ends the open package and sends it.
    bool flush();
    // One status read, sampled into the meter.
    bool status(hardsid::Status& out);
    // Polls until the queue is empty. False on a failure, a stop request or the timeout.
    bool drain(double timeoutMs, double pollMs = 2.0);
    // Polls for a while, whatever the queue does.
    bool watch(double durationMs, double pollMs);
    // Sleeps in slices. False when a stop was requested.
    bool sleepMs(double ms);

    // Silences every socket this session wrote to, with $18 = 0, and waits until the unit
    // has executed it. The device stays open, for a command that checks the status after.
    bool silence();
    // Nothing more needs silencing: the open sequence's reset has just done it.
    void forgetTouched() noexcept { touched_.fill(false); }
    // silence() if anything still needs it, then closes. Returns an exit code: 0, or
    // exitNotSilenced with a loud warning. Safe to call twice. `ranToEnd`: the command
    // played all it meant to, so a long queue is waited out; otherwise (a failure, the
    // destructor) more than 250 ms queued is dropped with an abort. A stop request always
    // takes the abort.
    int finish(bool ranToEnd = false);

private:
    bool sendOne(const sidout::DeviceOp& op, bool ignoreStop);
    bool flushPaced(bool ignoreStop);
    template <typename Call> bool retry(Call&& call, bool ignoreStop);
    void sampleStatus();
    bool silenceNow(bool ranToEnd);

    Options options_;
    bool usable_ = false;
    std::unique_ptr<hardsid::UsbHost> host_;
    VirtualClock virtualClock_;
    hardsid::DeviceClock* clock_ = nullptr;
    std::unique_ptr<hardsid::UsbTransport> real_;
    std::unique_ptr<SimulatedUnit> simulated_;
    std::unique_ptr<TraceTransport> trace_;
    std::unique_ptr<hardsid::HardSidDevice> device_;
    RateMeter meter_;
    std::uint64_t sampledReads_ = 0;

    std::uint32_t span_ = packageSpan;
    std::uint64_t inPackage_ = 0;
    // What each socket's chip last got from this session, for the gate-only silence.
    std::array<std::array<std::uint8_t, sidout::sidRegisterCount>, socketCount> image_{};
    SocketSet touched_{};
    bool finished_ = false;
    int finishCode_ = 0;
};

// --- Commands ---------------------------------------------------------------------------

int runCommand(const Options& options);
void printUsage();

} // namespace flipsid::probe
