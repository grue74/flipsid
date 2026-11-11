// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The raised priority of a thread that feeds audio or SID hardware on a deadline: the
// player's render thread (150 ms of ring) and the SID-out service thread (the unit's
// 100 ms queue). DESIGN §2.1, "Underruns under full CPU load". Always on, no setting.
//
//     void run()
//     {
//         platform::TimeCriticalThread priority({.periodUs = 2000, .computationUs = 500});
//         priority.setMmcss(true);   // a first try, to log what the thread can get
//         logInfo("render thread at %s", priority.describe());
//         priority.setMmcss(false);
//         ...                        // setMmcss(playing) as playback starts and stops
//     }
//
// Windows: THREAD_PRIORITY_HIGHEST for the thread's life, and MMCSS "Pro Audio" (avrt, no
// admin) while it plays, which lifts the thread into the real-time range and leaves the
// rest of the system its share (SystemResponsiveness, 20 % by default). Only while it
// plays, because a registered task has effects on the whole system: Windows may throttle
// other network traffic (NetworkThrottlingIndex) and raise the timer resolution (the
// task's Clock Rate).
// macOS (#427): a time-constraint policy with the thread's Deadline, for its life, no
// privileges needed; QoS user-interactive if the kernel refuses it. QoS alone is still time
// sharing: a display's plugs held the render thread off long enough for the HardSID's clock
// to go stale (DESIGN §2.1). A thread that had the policy can't take a QoS again, so it
// can't come and go with playback as MMCSS does; it acts on this thread alone, and ours
// block while idle.
// Linux (#200): SCHED_FIFO 10 when RLIMIT_RTPRIO allows 11, miniaudio's callback's (a
// realtime or audio group),
// else the lowest nice RLIMIT_NICE allows (down to -11), else the default; rtkit would
// reach stock systems but needs a D-Bus client.

#pragma once

#include <cstddef>
#include <cstdint>

namespace flipsid::platform {

// What this process's limits let its audio threads take on Linux (#200): SCHED_FIFO at
// `realtime` when it's above 0, else `nice` (the inherited one, or lower where RLIMIT_NICE
// allows, down to -11). For the startup log's hint and Help > Playback Priority. Zeros
// elsewhere, where there is nothing for the user to set up.
struct PriorityLimits {
    int realtime = 0;
    int nice = 0;
    // RLIMIT_RTPRIO allows it, but the kernel refuses SCHED_FIFO (RT group scheduling with
    // no real-time runtime for this cgroup): realtime is then 0, and the setup won't help.
    bool realtimeRefused = false;
    // Real time, or a nice of -11 or lower: setting up a realtime group would add little.
    // Always true off Linux.
    bool enough() const noexcept;
};
PriorityLimits priorityLimits() noexcept;

// How a thread uses the processor, for macOS's time-constraint policy: it wakes about every
// period and computes for about computation of it. Ignored elsewhere.
struct Deadline {
    std::uint32_t periodUs = 0;
    std::uint32_t computationUs = 0;
};

// What a thread runs at, read where it can't log: a fixed-size value, described later.
struct ThreadSchedule {
    enum class Kind : std::uint8_t { Unknown, Fifo, RoundRobin, Nice, TimeConstraint };
    Kind kind = Kind::Unknown;
    int value = 0;         // the real-time priority, the nice, or the period in µs
    int computationUs = 0; // TimeConstraint's
};

// For a thread flipSID doesn't create (miniaudio's callback thread, #200): on Linux, lowers
// the calling thread's nice as far as the limits allow (down to -11), unless it runs at real
// time already. A few system calls and nothing else (no allocation, lock or I/O), so an
// audio callback may call it once. Unknown and untouched elsewhere.
ThreadSchedule raiseTimeSharingThread() noexcept;
// The same for a thread flipSID doesn't create that has deadlines of its own (miniaudio's
// null device's, the HardSID's clock when no audio device plays, #427): on macOS a
// time-constraint policy, as TimeCriticalThread gives; raiseTimeSharingThread() elsewhere.
// Never on Core Audio's IO thread, which is real time already, and Core Audio's.
ThreadSchedule raiseDeadlineThread(Deadline deadline) noexcept;
// "SCHED_FIFO 11", "nice -11", "time-constraint 10/2 ms", "default priority".
void describe(const ThreadSchedule& schedule, char* out, std::size_t size) noexcept;


// Make, use and destroy it on the thread it raises. One per thread.
class TimeCriticalThread {
public:
    explicit TimeCriticalThread(Deadline deadline) noexcept;
    ~TimeCriticalThread();
    TimeCriticalThread(const TimeCriticalThread&) = delete;
    TimeCriticalThread& operator=(const TimeCriticalThread&) = delete;

    // Registers the thread with MMCSS or lets it go; no-op when it's already so, and
    // elsewhere than Windows. Neither allocates nor locks, so a real-time thread may call
    // it. After one refusal it doesn't try again: the thread keeps what it has.
    void setMmcss(bool on) noexcept;
    bool mmcss() const noexcept { return mmcss_ != nullptr; }

    // For the log: "THREAD_PRIORITY_HIGHEST, MMCSS Pro Audio", "THREAD_PRIORITY_HIGHEST
    // (MMCSS refused, error 1552)", "time-constraint 2/0.5 ms", "SCHED_FIFO 10", "nice -11
    // (no RLIMIT_RTPRIO)", "default priority".
    const char* describe() const noexcept { return mmcss() ? withMmcss_ : without_; }

private:
    void* mmcss_ = nullptr;  // the AvSetMmThreadCharacteristicsW handle
    bool refused_ = false;
    // Both made before they're needed: formatting may take the C runtime's locale.
    char without_[80] = "default priority";
    char withMmcss_[sizeof(without_) + sizeof(", MMCSS Pro Audio")] = "default priority";
};

} // namespace flipsid::platform
