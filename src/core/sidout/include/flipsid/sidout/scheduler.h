// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The scheduler (DESIGN §7.3, "Scheduler, pacing and the running gate"): takes the record
// stream from the render thread and feeds a SidDevice so that the hardware executes stream
// cycle C when the audible clock reads C + P.
//
// Pure logic with the time passed in: no thread, no clock of its own, no allocation after
// the constructor, no log. One thread owns a scheduler and its device (the SID-out
// service, which comes later):
//
//     Scheduler scheduler(stream, device);
//     scheduler.configure(config);                  // sockets, the unit's clock, pitch
//     if (device.open(mask) == DeviceResult::Ok) {
//         scheduler.deviceOpened(nowNs);            // asks the render thread for a Begin
//     }
//     for (;;) {
//         scheduler.tick(nowNs());
//         if (scheduler.status().state == SchedulerState::NoDevice) { ... reopen ... }
//         sleepUntil(scheduler.nextWakeNs());       // or a hotplug event, whichever is first
//     }
//     scheduler.quiesce(nowNs());                   // on quit: abort, silence, $18 = 0
//
// What one tick does, in order: takes the stream's records (markers, epochs, the two
// counters), reads the audible clock, applies the running gate (abort and silence, or
// restore and prime), releases records up to min(audible - P + D, rendered) with a filler
// delay behind them, and looks at where the device says it is (the reckoned position, the
// drift trim, underruns).

#pragma once

#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/device_op.h>
#include <flipsid/sidout/sequences.h>
#include <flipsid/sidout/sid_device.h>
#include <flipsid/sidout/sid_stream.h>
#include <flipsid/sidout/socket_plan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::sidout {

// P: the device executes cycle C when the audible clock reads C + P.
inline constexpr std::int64_t presentationDelayNs = 30'000'000;
// D: how far ahead of that the device's queue is kept.
inline constexpr std::int64_t queueTargetNs = 100'000'000;
// A package holds this much of the timeline at most, so a position is good to that.
inline constexpr std::int64_t packageSpanNs = 15'000'000;
// What nextWakeNs() asks for: while something plays or is in flight, while an epoch is
// held (paused), and with nothing to play.
inline constexpr std::int64_t schedulerTickNs = 2'000'000;
inline constexpr std::int64_t schedulerHeldTickNs = 10'000'000;
inline constexpr std::int64_t schedulerIdleTickNs = 50'000'000;
// No fresh SidClock for this long while running: silence.
inline constexpr std::int64_t staleClockNs = 50'000'000;
// The audible clock is carried on from its host timestamp by this much at most.
inline constexpr std::int64_t maxClockExtrapolationNs = 20'000'000;
// One reset per this long.
inline constexpr std::int64_t resetIntervalNs = 250'000'000;
// More than one package in the unit and no progress for this long: the unit is wedged.
inline constexpr std::int64_t schedulerStallNs = 500'000'000;
// Nothing sent for this long while a tune plays, with every try Busy: the unit is
// aborted and the timeline primed again, as a pause and play would (#423).
inline constexpr std::int64_t schedulerStuckNs = 1'000'000'000;
inline constexpr std::size_t backlogCapacity = 65'536;
// The throwaway delay that starts a primed timeline: the first delay after idle may not
// count on the unit.
inline constexpr std::uint32_t primeDelayCycles = 4;
// The restore's first write comes this many C64 cycles after the primed timeline's start,
// which is more than the write gap on every clock the adapter takes.
inline constexpr std::int64_t restoreLeadCycles = 16;
// A write scheduled this many device cycles after its own time, or more, is late. The
// write gap alone puts a burst of writes behind by less (a restore of three chips by
// about 560 cycles).
inline constexpr std::uint64_t lateWriteCycles = 1'000;
// The drift trim leaves errors under this alone, and moves the timeline by at most this
// share of the time gone by.
inline constexpr std::int64_t trimDeadbandCycles = 500;
inline constexpr std::int64_t trimSlewPpm = 2'000;

// The SIDs chosen for one tune (#315), as sockets of this unit: what the app resolved
// from the playlist entry and the library, per subtune.
struct TuneChoice {
    std::uint32_t tune = 0;     // StreamFormat::tune
    std::uint32_t subtune = 0;  // 1-based; 0: every subtune without one of its own
    ChipSockets sockets{noSocket, noSocket, noSocket};  // in the tune's SID order
    // The entry of the unit its SIDs are on when that is another unit (#315, part 2):
    // nothing plays here, and the app moves the tune there (SocketPlan::elsewhere).
    std::string unit{};
    bool operator==(const TuneChoice&) const = default;
};

struct SchedulerConfig {
    SocketChips sockets{};
    // The unit's calibrated clock: 1,000,000 x (1 + ppm / 1e6).
    double deviceHz = defaultDeviceHz;
    PitchMode pitch = PitchMode::Corrected;
    // "Play on": 0 for the automatic plan, 1-4 for the socket the tune's first SID plays
    // on (planSockets()).
    std::uint8_t playOn = 0;
    // The user's sockets for 6581 and 8580 tunes of one, two or three SIDs (#334), used
    // while "Play on" is automatic, and for a multi-SID tune's further SIDs with it.
    SocketDefaults defaults;
    // The tunes' own choices (#315): looked up at every Begin by the tune and subtune the
    // marker names, so a choice holds from the tune's first note. They go before the
    // defaults, and "Play on" goes before them. A change that concerns the playing tune
    // moves it at once.
    std::vector<TuneChoice> choices;
    // Without a choice, where a tune plays when that is another unit's: a kind of tune's
    // default (by SocketDefaults' order: [0 the 6581, 1 the 8580][SIDs - 1]) on another
    // unit, else `automatic`, the unit tunes go to when nothing is chosen (the first
    // ticked). Empty: here. "Play on" set keeps every tune here.
    std::array<std::array<std::string, maxChips>, 2> defaultUnits{};
    std::string automaticUnit;
    bool operator==(const SchedulerConfig&) const = default;
};

enum class SchedulerState : std::uint8_t {
    NoDevice,  // not opened yet, or a device call failed: open it and call deviceOpened()
    Idle,      // no epoch to play: none yet, stopped, or no socket for it
    Held,      // an epoch, and the gate is shut: paused, held, a stale clock
    Starting,  // primed; the device hasn't reached the timeline's start yet
    Playing,
    Ending,    // the tune's end is queued, with the silence behind it
    Ended      // and executed
};

const char* schedulerStateName(SchedulerState state) noexcept;

// For the UI and the tests: plain values, copied whole.
struct SchedulerStatus {
    SchedulerState state = SchedulerState::NoDevice;
    // The result that took the device away, while state is NoDevice; else the last one
    // that wasn't Ok (Busy and Timeout pass by themselves).
    DeviceResult deviceResult = DeviceResult::NotOpen;
    bool wedged = false;      // NoDevice because of schedulerStallNs
    bool staleClock = false;
    bool running = false;     // the gate, after every condition
    std::uint32_t epoch = 0;
    StreamFormat format;
    SocketPlan plan;

    std::uint64_t writesSent = 0;      // write ops the device took, of any kind
    std::uint64_t lateWrites = 0;
    std::uint64_t underruns = 0;       // the device ran empty while playing
    std::uint64_t droppedRecords = 0;  // of another epoch, malformed, or found no room
    std::uint64_t backlogOverflows = 0;
    std::uint64_t aborts = 0;
    std::uint64_t silences = 0;
    std::uint64_t resets = 0;
    std::uint64_t switches = 0;        // sockets connected by SidDevice::connectOps() (a UPlay's relay)
    std::uint64_t resetsSkipped = 0;   // requests the rate limit or a start took
    std::uint64_t primes = 0;
    std::uint64_t busy = 0;            // device calls that found no room
    std::uint64_t stuckRestarts = 0;   // aborted and primed again after schedulerStuckNs
    std::uint64_t timeouts = 0;

    std::uint32_t backlog = 0;         // records held: not executed yet
    std::uint32_t unsentOps = 0;       // ops the device hasn't taken
    std::uint64_t queuedCycles = 0;    // device cycles handed over and not executed, by reckoning
    // Where the device is against where it should be, in device cycles: positive is
    // ahead (writes land early). Good to one package.
    std::int64_t driftCycles = 0;
    std::int64_t trimCycles = 0;       // what the drift trim has added since the last prime
    // How old the audible clock's last stamp is, while it runs for this epoch: past
    // staleClockNs the gate shuts. The health line logs the worst of each interval.
    std::int64_t clockAgeNs = 0;
    // The hardware trails the audible clock by this much (P), for sidstate (#167).
    std::int64_t latencyNs = presentationDelayNs;
};

class Scheduler {
public:
    // Both outlive the scheduler. The device needn't be open.
    Scheduler(SidStream& stream, SidDevice& device);
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // The sockets, the unit's clock, the pitch mode and "Play on". A change while an epoch
    // is live stops it (abort, silence) and asks the render thread for a new Begin; a new
    // "Play on" that leaves every SID where it plays changes nothing that is heard.
    void configure(const SchedulerConfig& config);
    const SchedulerConfig& config() const noexcept { return config_; }

    // The owner opened the device (SidDevice::open() gave Ok, so every set socket is
    // reset): the scheduler takes it from here and asks the render thread for a Begin.
    void deviceOpened(std::int64_t nowNs);
    // The owner closed it, or will: no device call is made until deviceOpened().
    void deviceClosed() noexcept;

    // One step, with the host's monotonic clock. Never blocks beyond the device's own
    // bounded calls.
    void tick(std::int64_t nowNs);
    // When the next tick is wanted: 2 ms on while something plays or is in flight, longer
    // otherwise. A hint; a tick at any time is right.
    std::int64_t nextWakeNs() const noexcept { return nextWakeNs_; }

    // For quit and before a close: aborts what is queued and silences every socket of the
    // unit with $18 = 0. Ok when all of it went to the device; the owner then waits for
    // the queue (about 41 ms) and closes. The scheduler needs deviceOpened() afterwards.
    DeviceResult quiesce(std::int64_t nowNs);

    const SchedulerStatus& status() const noexcept { return status_; }
    // SidDevice::stateText() as it read before the last stuck restart, for the log.
    const std::string& stuckState() const noexcept { return stuckState_; }

private:
    using Image = RegisterImage;

    // --- the stream side ---
    void drainStream();
    std::size_t processStaged(std::size_t count);
    void processRecord(const SidRecord& record);
    void startEpoch(const Marker& marker);
    SocketPlan makePlan() const;
    void muteUnplayedSockets();
    // A unit that sounds one socket at a time gets the one the plan uses connected.
    void connectPlannedSocket();
    void syncEpoch(const Marker& marker);
    bool isNewer(std::uint32_t epoch) const noexcept;
    bool accepts(std::uint32_t epoch) const noexcept;
    void appendWrite(const SidRecord& record);
    void clearBacklog() noexcept;
    std::size_t backlogSize() const noexcept { return tail_ - execIndex_; }
    SidRecord& backlogAt(std::uint64_t index) noexcept;

    // --- the gate ---
    bool wantPlay() const noexcept;
    std::int64_t audibleNow() const noexcept;
    void abortQueue();
    bool finishAbort();
    void halt();
    void enqueueSilence(VolumeRegister volume, bool everySocket);
    void checkReset() noexcept;
    void runReset();
    void prime();
    void restore(std::int64_t cycle);

    // --- release ---
    void release();
    void convert(const SidRecord& record);
    void trimOp(DeviceOp& op) noexcept;
    bool pushOp(const DeviceOp& op) noexcept;
    std::size_t outboxRoom() const noexcept { return outbox_.size() - outboxCount_; }
    std::uint64_t outboxCycles() const noexcept;
    void pump();
    void account(const DeviceOp& op) noexcept;
    void flushTail();
    bool deviceCall(DeviceResult result);
    void lost(DeviceResult result, bool wedged) noexcept;

    // --- the device's position ---
    std::uint64_t sentX() const noexcept;
    std::uint64_t unsentCycles() const noexcept;
    void resyncPosition(bool afterAbort) noexcept;
    void advanceReckoning(std::int64_t nowNs) noexcept;
    void observeDevice();
    void checkUnderrun();
    void checkStuck();
    void foldExecuted() noexcept;
    void foldAllSent() noexcept;
    std::int64_t streamAtX(std::uint64_t x) const noexcept;
    void trimDrift();

    SocketState socketState(std::uint8_t socket) const noexcept;
    bool socketSet(unsigned socket) const noexcept;
    void markUnknown() noexcept;
    void updateStatus() noexcept;

    SidStream& stream_;
    SidDevice& device_;
    SchedulerConfig config_;
    SchedulerStatus status_;
    ClockAdapter adapter_;

    std::int64_t nowNs_ = 0;
    std::int64_t nextWakeNs_ = 0;
    bool deviceUp_ = false;
    bool abortPending_ = false;  // an abort timed out: nothing else goes out before it

    // --- the epoch ---
    std::uint32_t epoch_ = 0;
    bool live_ = false;       // an epoch was begun and may play
    bool needBegin_ = true;   // the device holds nothing of the tune: any marker starts over
    bool stopped_ = false;
    bool endSet_ = false;
    bool ending_ = false;     // the end's silence is queued
    bool ended_ = false;
    bool overflowed_ = false; // the backlog lost a record: a Begin was asked for
    std::int64_t endCycle_ = 0;
    std::int64_t rendered_ = 0;
    StreamFormat format_;
    SocketPlan plan_;
    double c64Hz_ = 985'248.611;
    std::int64_t presentationCycles_ = 0;  // P and D in C64 cycles
    std::int64_t queueTargetCycles_ = 0;
    SidClock clock_;

    // --- reset requests ---
    std::uint32_t resetSeen_ = 0;
    bool resetPending_ = false;
    // The socket a unit that sounds one at a time has connected (SidDevice::liveSockets());
    // noSocket when that isn't known, as after an open.
    std::uint8_t connected_ = noSocket;
    bool chipsReset_ = false;  // reset, and nothing of a tune written since
    bool everReset_ = false;
    std::int64_t lastResetNs_ = 0;

    // --- records ---
    std::array<SidRecord, 1024> staged_{};
    std::size_t stagedCount_ = 0;
    // A ring: [execIndex_, sendIndex_) is with the device, [sendIndex_, tail_) is waiting.
    std::unique_ptr<SidRecord[]> backlog_;
    std::uint64_t execIndex_ = 0;
    std::uint64_t sendIndex_ = 0;
    std::uint64_t tail_ = 0;
    // The tune's registers, per chip: where the device is (`tune_`), and after the last
    // record taken from the stream (`head_`).
    std::array<Image, maxChips> tune_{};
    std::array<Image, maxChips> head_{};
    // What each socket's chip last got, and which of its registers that is sure of.
    std::array<Image, maxSockets> chip_{};
    std::array<std::uint32_t, maxSockets> known_{};
    // Sockets with writes handed over that may not have run yet.
    std::array<bool, maxSockets> inFlight_{};

    // --- ops the device hasn't taken yet ---
    std::array<DeviceOp, 2048> outbox_{};
    std::size_t outboxHead_ = 0;
    std::size_t outboxCount_ = 0;

    // --- the timeline ---
    // "X" is the scheduler's own count of device cycles handed to submit(); the device's
    // count differs by offset_, which changes when an abort drops something.
    std::uint64_t x_ = 0;
    std::uint64_t offset_ = 0;
    std::uint64_t spanCycles_ = 15'000;
    bool primed_ = false;
    bool mapValid_ = false;        // adapterBaseX_ and startCycle_ describe what is queued
    std::uint64_t primeX_ = 0;     // where the primed timeline starts
    std::int64_t primeNs_ = 0;     // and when the device gets there, by reckoning
    std::uint64_t adapterBaseX_ = 0;
    std::int64_t startCycle_ = 0;  // the stream cycle at adapterBaseX_
    std::int64_t lastCycle_ = 0;   // the latest stream cycle converted or filled to
    std::int64_t trim_ = 0;        // device cycles the drift trim has added since the prime
    std::int64_t trimPending_ = 0;
    double trimBudget_ = 0.0;
    std::int64_t trimNs_ = 0;

    // The reckoned position: X executed, carried on at the calibrated rate.
    std::uint64_t estX_ = 0;
    std::uint64_t estRemainder_ = 0;
    std::int64_t estNs_ = 0;
    std::uint64_t deviceMilliHz_ = 1'000'000'000;
    std::uint64_t seenSerial_ = 0;
    bool havePrevious_ = false;
    std::uint64_t previousX_ = 0;
    std::int64_t previousNs_ = 0;

    // checkStuck(): what was sent, and how many calls were Busy, when progress was last seen.
    std::uint64_t stuckSent_ = 0;
    std::uint64_t stuckBusy_ = 0;
    std::int64_t stuckSinceNs_ = 0;
    std::string stuckState_;
};

} // namespace flipsid::sidout
