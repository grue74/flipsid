// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The SID-out service (DESIGN §7.3, "The service as built"): the one thread that owns a
// Scheduler and its SidDevice. It opens the unit, ticks the scheduler against the host's
// monotonic clock, reopens after a failure, and leaves the chips silent when it lets go.
// Shaped like UltimateService: the app sets a configuration and copies a status.
//
//     SidOutService service(hardsid::makeHardSidProvider(), [this] { wake(); });
//     service.start();
//     player.attachSidStream(&service.stream());
//     service.setConfig(configOfTheTickedEntry());
//     const SidOutStatus status = service.status();
//     ...
//     service.shutdown();            // abort, silence, close: at most about a second
//     player.detachSidStream();      // or the player goes; then the service, with its stream
//
// No USB type is here: the unit comes from a DeviceProvider, which hardsid implements and
// the tests fake. Everything a provider does except wake() happens on the service thread,
// so a USB host that is bound to its thread's run loop (IOKit) is made and used there.
//
// The service logs its state changes and, while a tune plays, a health line every few
// seconds; counters that say something went wrong (late writes, underruns, lost records)
// are logged when they move, at most once a second.

#pragma once

#include <flipsid/sidout/clock_calibration.h>
#include <flipsid/sidout/scheduler.h>
#include <flipsid/sidout/sid_device.h>
#include <flipsid/sidout/sid_stream.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid::sidout {

// A provider's wait is cut short by these.
struct ProviderEvents {
    bool arrived = false;  // a unit was plugged in
    bool left = false;     // one was unplugged
};

enum class UnitPresence : std::uint8_t {
    Absent,
    Present,
    OtherModel, // of the family, but not the model the entry is for
    // Plugged in, but the system has no driver on it that flipSID can open it with
    // (Windows without WinUSB, where libusb doesn't list the unit at all). The setup help
    // applies, as to a refused open.
    NoDriver,
    // Plugged in with its driver, which couldn't start it: the USB controller had too
    // little bandwidth left, as another device on it had taken it (Windows; libusb doesn't
    // list the unit). The dropout help applies.
    NoBandwidth
};

// A unit the system has but flipSID can't open: it has no location, and isn't a device.
constexpr bool unopenable(UnitPresence presence) noexcept
{
    return presence == UnitPresence::NoDriver || presence == UnitPresence::NoBandwidth;
}

struct UnitInfo {
    UnitPresence presence = UnitPresence::Absent;
    // Present: the unit's device, not opened. It stays valid until the next find() gives
    // another, or stop().
    SidDevice* device = nullptr;
    // "HardSID 4U, USB 0-1.2", for the log and the device row.
    std::string description;
    // Where it is ("0-1.2"): what an entry's port names (#315, part 2).
    std::string location;
    // The entry kind it would be ("hardsid4u"); list() only.
    std::string model;
};

// Whether another program has the unit, as far as the system says without an open.
enum class UnitHold : std::uint8_t {
    Unknown,  // the system can't say: only an open tells
    Free,     // the unit is there and nobody has it
    Held,     // `owner` has it
    Absent    // no unit is there
};

struct UnitHolder {
    UnitHold hold = UnitHold::Unknown;
    std::string owner;  // Held: "flipSID (pid 71004)", when the system names it
};

// Where the service gets its unit from. One thread calls it (the service's), except wake().
class DeviceProvider {
public:
    virtual ~DeviceProvider() = default;

    // Starts whatever finds units (the USB host). Called once, before anything else, and
    // only when a configuration first asks for a unit. False with the reason in `error`.
    virtual bool start(std::string& error) = 0;
    // Ends it. The device is closed by then.
    virtual void stop() noexcept = 0;

    // Looks for the unit of `model` (the entry's kind, "hardsid4u"; empty: any) at `port`
    // (empty: the first one found) without opening anything. OtherModel when only another
    // model of the family is there.
    virtual UnitInfo find(std::string_view port, std::string_view model,
                          std::span<const std::string> taken = {}) = 0;
    // Why the device's last open() or call failed, in English, for the log and the row.
    virtual std::string failureText() = 0;
    // The last open() failed because the system wouldn't open a unit that is there: on
    // Linux no udev rule gives the user the device, on Windows no WinUSB driver is bound.
    // The app offers its setup help then (#419).
    virtual bool openRefused() { return false; }
    // After an open() that gave InUse: who has the unit, when the system says, as "in use
    // by flipSID (pid 71004)". Empty otherwise: the service then says "another program".
    virtual std::string inUseText() { return {}; }
    // Every unit of the family plugged in, without opening any (#315, part 2: Add device
    // lists the ones without an entry). Only description, location and model are set.
    virtual std::vector<UnitInfo> list() { return {}; }
    // Who has the unit at `port` now, read without opening it or sending it anything (on
    // macOS from the registry). The service asks every inUseRecheckNs while the unit is in
    // use, and opens it once it reads Free. Unknown where the system doesn't tell: the
    // unit is then only tried again on an event.
    virtual UnitHolder holder(std::string_view port)
    {
        (void)port;
        return {};
    }

    // Blocks for up to `timeoutNs`, or until wake(), or until a unit comes or goes.
    virtual ProviderEvents wait(std::int64_t timeoutNs) = 0;
    // Ends a wait(). The one call that is safe from another thread; a wake() with no wait
    // in progress ends the next one.
    virtual void wake() noexcept = 0;
};

// DESIGN §7.3, "Device model and the Output tab".
enum class ServiceState : std::uint8_t {
    Inactive,      // no entry is ticked: the unit isn't claimed
    NotConnected,  // no unit is there; it is opened when one arrives
    Opening,
    Ready,         // open, the chips reset and silent
    Playing,
    InUse,         // another program has the unit
    Failed         // `message` says why
};

const char* serviceStateName(ServiceState state) noexcept;

// What the service drives: the ticked entry, or nothing.
struct SidOutConfig {
    bool active = false;
    std::string id;    // the entry's, for the status
    std::string name;  // for the log
    std::string port;  // the unit's USB location; empty: the first unit found
    std::string model;  // the entry's kind ("hardsid4u"), for DeviceProvider::find()
    // The other entries' ports: an entry without one of its own doesn't take their units
    // (#315, part 2: one entry per unit).
    std::vector<std::string> taken;
    SchedulerConfig scheduler;
    bool operator==(const SidOutConfig&) const = default;
};

// A test the Output tab asks for (DESIGN §7.3, "The Output tab as built"). It runs on the
// service thread, between two ticks, in an open and close of its own.
enum class SidOutTestKind : std::uint8_t {
    Status,    // the row's Test: open the unit, read its status, close. No sound
    Tone,      // a socket's Test: about a second of one note there, then the silence
    Calibrate  // the editor's Measure: minutes of delays alone, timed. No sound
};

struct SidOutTest {
    SidOutTestKind kind = SidOutTestKind::Status;
    std::string id;    // the entry's, for the result
    std::string name;  // for the log
    std::string port;  // the unit's USB location; empty: the first unit found
    std::string model;  // as SidOutConfig's
    std::uint8_t socket = 0;  // Tone: 0-3
    // Calibrate: the run's length in the unit's time; 0 takes calibrationDefaultSeconds.
    double seconds = 0.0;
};

enum class SidOutTestState : std::uint8_t { None, Running, Passed, Failed };

// A Calibrate test, as far as it got: the figure so far while it runs, the result after.
struct SidOutCalibration {
    double totalSeconds = 0.0;  // the run's length
    double sentSeconds = 0.0;   // how much of it the unit was sent
    ClockEstimate estimate;     // not valid until two package boundaries were timed
    std::uint32_t restarts = 0; // the unit ran empty and the timing started over
    bool cancelled = false;     // ended by cancelTest(): no result
    bool operator==(const SidOutCalibration&) const = default;
};

// The last test, or the one that runs.
struct SidOutTestResult {
    std::uint64_t serial = 0;  // goes up with every test taken
    SidOutTestState state = SidOutTestState::None;
    SidOutTestKind kind = SidOutTestKind::Status;
    std::string id;
    std::uint8_t socket = 0;
    std::string unit;     // the provider's description of the unit, when one was found
    std::string message;  // Failed: why
    SidOutCalibration calibration;  // Calibrate
    bool openRefused = false;       // Failed: DeviceProvider::openRefused()
    bool noBandwidth = false;       // Failed: UnitPresence::NoBandwidth (with openRefused)
    bool operator==(const SidOutTestResult&) const = default;
};

// A socket's test tone: A4 on a 1 MHz chip, a sawtooth at full volume. Its length is in
// the unit's cycles, sent a package at a time so that a quit can end it at once.
inline constexpr std::uint64_t testToneCycles = 1'000'000;
inline constexpr std::uint32_t testTonePackageCycles = 15'000;
// The tone's packages are sent while the unit holds less than this.
inline constexpr std::uint64_t testToneQueueCycles = 60'000;
// What a tone test may take in all before it is given up (and silenced).
inline constexpr std::int64_t testToneLimitNs = 3'000'000'000;
// A calibration's figure so far is published this often, and logged this often.
inline constexpr std::int64_t calibrationPublishNs = 1'000'000'000;
inline constexpr std::int64_t calibrationLogNs = 30'000'000'000;
// A calibration is given up when the unit's position stood still for this long.
inline constexpr std::int64_t calibrationStillNs = 2'000'000'000;

// A copy for the UI thread.
struct SidOutStatus {
    ServiceState state = ServiceState::Inactive;
    std::string id;       // the entry being driven; empty when none
    std::string message;  // InUse and Failed: why
    bool openRefused = false; // Failed: DeviceProvider::openRefused(), the setup help applies
    bool noBandwidth = false; // Failed: UnitPresence::NoBandwidth, the dropout help applies (with openRefused)
    std::string unit;     // the provider's description of the unit, once one was found
    std::string location; // and where it was found ("0-1.2"; UnitInfo::location)
    SchedulerStatus scheduler;
    std::uint64_t lostRecords = 0;  // the stream's: writes the render thread couldn't queue
    std::uint64_t opens = 0;        // open sequences that ended Ok
    // Times an open unit was lost without being asked to let go: unplugged, a failed call,
    // wedged, taken by another program. The app's cue for its notice and the pause rule.
    std::uint64_t losses = 0;
    // suspend() let go of the unit and resume() hasn't come: the state is Inactive.
    bool suspended = false;
    // The unit's clock as its position reports it, over `measuredSeconds` of the tune
    // playing without a break; 0 until a second of that has gone by. A position is good to
    // one package (15 ms), so this is good to 0.1 % after about 30 s.
    double measuredHz = 0.0;
    double measuredSeconds = 0.0;
    SidOutTestResult test;
    // The units plugged in, as the last requestUnitList() found them (#315, part 2), and
    // how many lists there were: the app asks again when Add device opens.
    std::vector<UnitInfo> units;
    std::uint32_t unitLists = 0;
};

// The time quit, or letting go of a unit, may take: abort, silence, the wait for the
// queue, close. One transfer that times out (250 ms) can run past it.
inline constexpr std::chrono::milliseconds sidOutShutdownBudget{1000};
// A blocked service wakes this often at least: a provider's wake() can be lost.
inline constexpr std::int64_t serviceIdleWaitNs = 1'000'000'000;
// While no unit is there, find() is tried this often even without a hotplug event.
inline constexpr std::int64_t notConnectedRetryNs = 2'000'000'000;
// The Failed message of a UnitPresence::NoDriver unit, and of its test.
inline constexpr const char* noDriverMessage = "the unit has no WinUSB driver";
// And of a UnitPresence::NoBandwidth one. The other device may be gone since: Windows doesn't
// start the unit again by itself, only at its next power-on (user report, 2026-10-27).
inline constexpr const char* noBandwidthMessage =
    "Windows couldn't start the unit for lack of USB bandwidth (another USB device on the same "
    "controller, such as a second HardSID, a sound card or a webcam, may have taken it): switch the "
    "HardSID off and on once it's free";
// After an open or a device call failed with the unit still there, the reopen is tried
// after these waits, then no more until the unit is plugged in again, a tune starts or
// the configuration changes: a wedged unit only recovers by its power switch.
inline constexpr std::int64_t reopenBackoffNs[] = {250'000'000, 1'000'000'000, 4'000'000'000};
// A unit that stayed open this long counts as working again: the backoff starts over.
inline constexpr std::int64_t reopenForgiveNs = 10'000'000'000;
// While the unit is in use and the system names who has it, the provider is asked this
// often whether it still is (a registry read, no open). Not faster: an idle app shouldn't
// wake more than about once in 2 s for a unit it can't have.
inline constexpr std::int64_t inUseRecheckNs = 2'000'000'000;
// A wait that came back this much later than asked means the host stood still (system
// sleep without a notice, a stopped process): whatever was queued or held back is stale,
// so the unit is silenced, closed and opened again, as after a re-plug.
inline constexpr std::int64_t hostStallNs = 2'000'000'000;
// After a wake (or such a stall) the unit has this long to be found and opened again
// before it counts as lost: the system brings USB devices back one by one.
inline constexpr std::int64_t wakeGraceNs = 5'000'000'000;
inline constexpr std::int64_t healthLogIntervalNs = 5'000'000'000;
inline constexpr std::int64_t troubleLogIntervalNs = 1'000'000'000;

class SidOutService {
public:
    // The scheduler's clock; it must be the one the player stamps SidClock::hostNs with
    // (std::chrono::steady_clock, in ns). Only the service thread calls it. Tests wrap it
    // to drive a simulated unit.
    using Clock = std::function<std::int64_t()>;

    // `onChange` is called on the service thread, with no lock held, when the state or
    // its message changed: the app's cue to copy the status.
    explicit SidOutService(std::unique_ptr<DeviceProvider> provider,
                           std::function<void()> onChange = {}, Clock clock = {});
    // shutdown() with the default budget, if it wasn't called.
    ~SidOutService();

    SidOutService(const SidOutService&) = delete;
    SidOutService& operator=(const SidOutService&) = delete;

    // The stream the player's render thread writes and this service reads. It lives as
    // long as the service: detach it from the player, or destroy the player, first.
    SidStream& stream() noexcept { return *stream_; }

    // Starts the thread. Nothing is asked of the provider before a configuration is active.
    void start();
    // What to drive from now on. Inactive lets go of the unit (silence, close). Another
    // port, or other sockets with a chip, reopen it; the rest applies while it plays.
    void setConfig(const SidOutConfig& config);
    SidOutStatus status() const;
    // Asks for a test; the result shows in status().test, and `onChange` is called when it
    // starts and when it ends. One waits at most: a newer request replaces it.
    // - Status: with the unit open for the ticked entry, one status read; otherwise the
    //   unit is opened with no socket (so nothing is reset or written), read and closed.
    // - Tone: refused while a tune plays. An open unit is let go of first (silence, close)
    //   and opened again afterwards, with its whole open sequence. The test opens the unit
    //   with that one socket, which resets it; then the note, the silence with $18 = 0, and
    //   the close. It goes through SidDevice::submit() like every other write.
    // - Calibrate: refused while a tune plays. An open unit is let go of and opened again
    //   afterwards, as for Tone. The test opens the unit with no socket (nothing is reset
    //   or written), sends packages of one delay each for `seconds` and times the steps of
    //   the unit's position against this clock. status().test.calibration has the figure
    //   so far, about once a second. Until it ends the service does nothing else: no tune
    //   reaches the unit, and a new configuration waits.
    void requestTest(const SidOutTest& test);
    // Lists the units plugged in on the service thread, starting the USB layer if it
    // hasn't (status().units). Opens nothing.
    void requestUnitList();
    // Ends a Calibrate test that runs or waits: the queued delays are aborted, the unit is
    // closed, and the result is Failed with `calibration.cancelled`. Nothing else is cut.
    void cancelTest();

    // On quit: aborts what is queued, silences every socket with $18 = 0, waits for the
    // unit's queue to empty and closes it, within `budget`; then the thread ends and the
    // service does nothing more. The stream stays valid.
    void shutdown(std::chrono::milliseconds budget = sidOutShutdownBudget);

    // Before the computer sleeps: aborts what is queued, silences every socket with
    // $18 = 0 and closes the unit, as when the entry is unticked, and opens nothing until
    // resume(). Blocks until that is done, for `budget` and a little more at most (a test
    // that runs is cut short first). The unit has its own power supply: a note left on
    // would sound for as long as the computer sleeps. False when the unit wasn't
    // confirmed closed in time. Does nothing without a thread.
    bool suspend(std::chrono::milliseconds budget = sidOutShutdownBudget);
    // After the wake: the unit is looked for and opened again as after a re-plug (USB
    // devices come back one by one), and a playing tune joins with a Begin and a snapshot.
    void resume();

    // Blocks until the state is `state`; false on timeout. For tests and tools.
    bool waitForState(ServiceState state, std::chrono::milliseconds timeout) const;

private:
    void run();
    std::int64_t now() const;
    void applyConfig(const SidOutConfig& config);
    void tryOpen();
    void retryLater(std::int64_t nowNs);
    std::string inUseMessage();
    void tickDevice(std::int64_t nowNs);
    void deviceLost(std::int64_t nowNs);
    void closeDevice(std::int64_t deadlineNs);
    bool pollOpenUnit(std::int64_t nowNs);
    void runTest(const SidOutTest& test);
    void endTest(bool passed, std::string message);
    DeviceResult sendAll(std::span<const DeviceOp> ops, std::int64_t deadlineNs);
    DeviceResult playTone(std::uint8_t socket);
    DeviceResult calibrate(double seconds);
    bool cancelAsked() const;
    bool cutAsked() const;
    void applySuspend(bool wanted, std::int64_t budgetNs);
    void enterInUse(std::int64_t nowNs);
    bool recheckInUse(std::int64_t nowNs);
    void noteLoss();
    void hostStalled(std::int64_t lateNs);
    void setState(ServiceState state, std::string message = {});
    void publish();
    void measure(std::int64_t nowNs);
    void logHealth(std::int64_t nowNs);

    std::unique_ptr<DeviceProvider> provider_;
    std::function<void()> onChange_;
    Clock clock_;
    // On the heap: 256 KB, aligned to a cache line.
    std::unique_ptr<SidStream> stream_;

    // --- shared with the other threads ---
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    SidOutConfig wanted_;
    bool configDirty_ = false;
    bool listWanted_ = false;      // requestUnitList()
    std::vector<UnitInfo> units_;  // the last list
    std::uint32_t unitLists_ = 0;
    std::optional<SidOutTest> testWanted_;
    bool testCancel_ = false;
    bool quit_ = false;
    std::int64_t quitBudgetNs_ = 0;
    bool suspendWanted_ = false;
    std::int64_t suspendBudgetNs_ = 0;
    bool suspendedNow_ = false;  // the thread's suspended_, for suspend() to wait on
    SidOutStatus published_;
    std::thread thread_;

    // --- the service thread's own ---
    struct Trouble {
        std::uint64_t lateWrites = 0;
        std::uint64_t underruns = 0;
        std::uint64_t backlogOverflows = 0;
        std::uint64_t timeouts = 0;
        std::uint64_t lostRecords = 0;
        bool operator==(const Trouble&) const = default;
    };
    Trouble trouble() const;

    SidOutConfig config_;
    bool providerStarted_ = false;
    bool providerFailed_ = false;
    SidDevice* device_ = nullptr;
    std::unique_ptr<Scheduler> scheduler_;
    bool open_ = false;
    ServiceState state_ = ServiceState::Inactive;
    std::string message_;
    bool openRefused_ = false; // with Failed: SidOutStatus::openRefused
    bool noBandwidth_ = false; // with Failed: SidOutStatus::noBandwidth
    std::string unit_;
    std::string location_;
    SidOutTestResult test_;
    std::uint64_t opens_ = 0;
    std::uint64_t losses_ = 0;
    bool suspended_ = false;
    // The unit was let go of for a sleep or after a stall: if it isn't open again by
    // reopenLossAtNs_, that is a loss.
    bool reopening_ = false;
    std::int64_t reopenLossAtNs_ = 0;
    // When the provider is next asked who has a unit that is in use; 0: not by time.
    std::int64_t inUseCheckAtNs_ = 0;
    // When the next open is tried without an event; 0: only an event brings one.
    std::int64_t retryAtNs_ = 0;
    unsigned failures_ = 0;
    std::int64_t openedNs_ = 0;
    std::uint32_t resetSeen_ = 0;

    // The unit's measured clock: from one position step to the latest, within one prime.
    std::uint64_t meterPrimes_ = 0;
    std::uint64_t meterAborts_ = 0;
    std::uint64_t meterUnderruns_ = 0;
    std::uint64_t meterLast_ = 0;
    bool meterAnchored_ = false;
    std::uint64_t meterAnchor_ = 0;
    std::int64_t meterAnchorNs_ = 0;
    std::uint64_t meterEnd_ = 0;
    std::int64_t meterEndNs_ = 0;

    std::uint32_t loggedEpoch_ = 0;
    SchedulerState loggedScheduler_ = SchedulerState::NoDevice;
    Trouble loggedTrouble_;
    std::uint64_t loggedStuck_ = 0; // SchedulerStatus::stuckRestarts as last logged
    std::int64_t troubleLogNs_ = 0;
    std::int64_t healthLogNs_ = 0;
    // The worst of each health interval: how late this thread woke, how old the clock got.
    std::int64_t worstWakeLateNs_ = 0;
    std::int64_t worstClockAgeNs_ = 0;
};

} // namespace flipsid::sidout
