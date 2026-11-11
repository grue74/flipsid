// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/platform/thread_priority.h>

#include <cstdio>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <sys/qos.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <avrt.h>
#elif defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <thread>
#endif

namespace flipsid::platform {

#if defined(__linux__)
namespace {

// Below PipeWire's and JACK's own threads (88 and 83 by default, rtkit's cap is 20) and
// below miniaudio's callback thread (MA_PTHREAD_REALTIME_THREAD_PRIORITY, lib/cmake), whose
// work we feed: ours only have to beat the time-sharing threads.
constexpr int linuxRealtimePriority = 10;
// What PipeWire's own threads get when they can't have real time (pipewire.conf).
constexpr int linuxLowestNice = -11;

// miniaudio's callback thread's, MA_PTHREAD_REALTIME_THREAD_PRIORITY in lib/cmake/miniaudio:
// keep them the same.
constexpr int linuxCallbackPriority = 11;

// RLIMIT_RTPRIO: the highest SCHED_FIFO priority an unprivileged thread may take, 0 on a
// stock system; realtime groups and PAM limits (audio setups) raise it. Ours only when the
// callback's is allowed too: real time for the threads that feed it and not for the
// callback would starve the consumer instead.
int realtimeAllowed()
{
    rlimit limit{};
    if (getrlimit(RLIMIT_RTPRIO, &limit) != 0) {
        return 0;
    }
    return limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur >= linuxCallbackPriority ? linuxRealtimePriority : 0;
}

// Whether the kernel grants it as well: with RT group scheduling a cgroup without real-time
// runtime refuses SCHED_FIFO whatever RLIMIT_RTPRIO says. Tried once, on a thread of its
// own, since a process's limits don't change while it runs.
bool realtimeGranted()
{
    static const bool granted = [] {
        bool ok = false;
        try {
            std::thread probe([&ok] {
                sched_param param{};
                param.sched_priority = linuxRealtimePriority;
                ok = sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &param) == 0;
            });
            probe.join();
        } catch (...) {
        }
        return ok;
    }();
    return granted;
}

// RLIMIT_NICE allows a nice down to 20 - its value (0 on a stock system: no lower than 20,
// so no raise at all).
int lowestNiceAllowed()
{
    rlimit limit{};
    if (getrlimit(RLIMIT_NICE, &limit) != 0) {
        return 20;
    }
    if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur > 40) {
        return -20;
    }
    return 20 - static_cast<int>(limit.rlim_cur);
}

// Below any nice there is: getpriority() failed.
constexpr int unknownNice = 100;

// The calling thread's nice, lowered first as far as the limits allow (down to
// linuxLowestNice); unknownNice when the kernel won't say. On Linux PRIO_PROCESS with a
// thread id sets that thread alone.
int lowerOwnNice(bool& lowered) noexcept
{
    lowered = false;
    const auto tid = static_cast<id_t>(syscall(SYS_gettid));
    errno = 0;
    const int current = getpriority(PRIO_PROCESS, tid);
    if (errno != 0) {
        return unknownNice;
    }
    const int target = std::max(lowestNiceAllowed(), linuxLowestNice);
    if (target < current && setpriority(PRIO_PROCESS, tid, target) == 0) {
        lowered = true;
        return target;
    }
    return current;
}

} // namespace
#endif

PriorityLimits priorityLimits() noexcept
{
    PriorityLimits limits;
#if defined(__linux__)
    const int allowedPriority = realtimeAllowed();
    limits.realtimeRefused = allowedPriority > 0 && !realtimeGranted();
    limits.realtime = limits.realtimeRefused ? 0 : allowedPriority;
    // What a thread started now inherits: this thread's nice (a session's, here -4 from
    // the desktop) unless the limits allow lower.
    errno = 0;
    const int current = getpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)));
    const int allowed = std::max(lowestNiceAllowed(), linuxLowestNice);
    limits.nice = errno == 0 ? std::min(current, allowed) : allowed;
#endif
    return limits;
}

bool PriorityLimits::enough() const noexcept
{
#if defined(__linux__)
    return realtime > 0 || nice <= linuxLowestNice;
#else
    return true;
#endif
}

#if defined(__APPLE__)
namespace {

std::uint32_t machTicks(std::uint32_t us, const mach_timebase_info_data_t& timebase)
{
    // 1/1 on Intel, 125/3 on Apple silicon.
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(us) * 1000 * timebase.denom /
                                      timebase.numer);
}

// A time-constraint policy for the calling thread, with its constraint at the period.
kern_return_t setTimeConstraint(Deadline deadline) noexcept
{
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    thread_time_constraint_policy_data_t policy{};
    policy.period = machTicks(deadline.periodUs, timebase);
    policy.computation = machTicks(deadline.computationUs, timebase);
    policy.constraint = policy.period;
    policy.preemptible = TRUE;
    // pthread_mach_thread_np() takes no port reference, unlike mach_thread_self().
    return thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                             reinterpret_cast<thread_policy_t>(&policy),
                             THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

} // namespace
#endif

ThreadSchedule raiseTimeSharingThread() noexcept
{
    ThreadSchedule schedule;
#if defined(__linux__)
    // Real time already: miniaudio's SCHED_FIFO was granted, or it's JACK's thread.
    sched_param param{};
    const int policy = sched_getscheduler(0);
    if ((policy == SCHED_FIFO || policy == SCHED_RR) && sched_getparam(0, &param) == 0) {
        schedule.kind = policy == SCHED_FIFO ? ThreadSchedule::Kind::Fifo : ThreadSchedule::Kind::RoundRobin;
        schedule.value = param.sched_priority;
        return schedule;
    }
    bool lowered = false;
    const int nice = lowerOwnNice(lowered);
    if (nice != unknownNice) {
        schedule.kind = ThreadSchedule::Kind::Nice;
        schedule.value = nice;
    }
#endif
    return schedule;
}

ThreadSchedule raiseDeadlineThread(Deadline deadline) noexcept
{
#if defined(__APPLE__)
    ThreadSchedule schedule;
    if (setTimeConstraint(deadline) == KERN_SUCCESS) {
        schedule.kind = ThreadSchedule::Kind::TimeConstraint;
        schedule.value = static_cast<int>(deadline.periodUs);
        schedule.computationUs = static_cast<int>(deadline.computationUs);
    }
    return schedule;
#else
    (void)deadline;
    return raiseTimeSharingThread();
#endif
}

void describe(const ThreadSchedule& schedule, char* out, std::size_t size) noexcept
{
    switch (schedule.kind) {
    case ThreadSchedule::Kind::Fifo: std::snprintf(out, size, "SCHED_FIFO %d", schedule.value); break;
    case ThreadSchedule::Kind::RoundRobin: std::snprintf(out, size, "SCHED_RR %d", schedule.value); break;
    case ThreadSchedule::Kind::Nice: std::snprintf(out, size, "nice %d", schedule.value); break;
    case ThreadSchedule::Kind::TimeConstraint:
        std::snprintf(out, size, "time-constraint %g/%g ms", schedule.value / 1000.0,
                      schedule.computationUs / 1000.0);
        break;
    case ThreadSchedule::Kind::Unknown: std::snprintf(out, size, "default priority"); break;
    }
}


TimeCriticalThread::TimeCriticalThread(Deadline deadline) noexcept
{
#if defined(__APPLE__)
    // QoS first: what the thread keeps if the kernel refuses the policy. The policy is for
    // the thread's life, since a thread that had one can't take a QoS again
    // (pthread_set_qos_class_self_np() says EPERM): set back to the standard policy it would
    // drop below user-interactive between tunes. Unlike MMCSS it acts on this thread
    // alone, and ours block while idle.
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0) {
        std::snprintf(without_, sizeof(without_), "QoS user-interactive");
    }
    const kern_return_t result = setTimeConstraint(deadline);
    if (result == KERN_SUCCESS) {
        std::snprintf(without_, sizeof(without_), "time-constraint %g/%g ms",
                      deadline.periodUs / 1000.0, deadline.computationUs / 1000.0);
    } else {
        char base[sizeof(without_)];
        std::snprintf(base, sizeof(base), "%s", without_);
        std::snprintf(without_, sizeof(without_), "%s (time-constraint refused, error %d)", base,
                      result);
    }
#elif defined(_WIN32)
    (void)deadline;
    // What the thread has between MMCSS registrations, and when MMCSS refuses (its service
    // stopped, or the task missing from the registry). Alone it wasn't enough: a laptop
    // busy with a browser glitched a HardSID at 12 % load.
    if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0) {
        std::snprintf(without_, sizeof(without_), "THREAD_PRIORITY_HIGHEST");
    }
#elif defined(__linux__)
    (void)deadline;
    // Real time first: a nice only weighs the thread's share against the time-sharing
    // threads, and a load at a lower nice than ours starved the null device's clock, the
    // render thread and the HardSID (DESIGN §2.1). Reset on fork, so a process we start
    // doesn't inherit it. No rtkit yet: it needs a D-Bus client (#458).
    const int priority = realtimeAllowed();
    sched_param param{};
    param.sched_priority = priority;
    if (priority > 0 && sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &param) == 0) {
        std::snprintf(without_, sizeof(without_), "SCHED_FIFO %d", priority);
    } else {
        bool lowered = false;
        const int nice = lowerOwnNice(lowered);
        // Lowered now, or already at our target (raised before on this thread).
        // RLIMIT_RTPRIO allowed it but the kernel didn't, or the limit is under 11.
        const char* why = priority > 0 ? "SCHED_FIFO refused" : "no RLIMIT_RTPRIO";
        if (lowered || nice <= linuxLowestNice) {
            std::snprintf(without_, sizeof(without_), "nice %d (%s)", nice, why);
        } else if (nice != unknownNice) {
            std::snprintf(without_, sizeof(without_), "default priority, nice %d (%s, no RLIMIT_NICE)", nice, why);
        }
    }
#endif
    std::snprintf(withMmcss_, sizeof(withMmcss_), "%s, MMCSS Pro Audio", without_);
}

TimeCriticalThread::~TimeCriticalThread()
{
    setMmcss(false);
}

void TimeCriticalThread::setMmcss(bool on) noexcept
{
#if defined(_WIN32)
    if (on == mmcss() || (on && refused_)) {
        return;
    }
    if (on) {
        DWORD taskIndex = 0;
        mmcss_ = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        if (mmcss_ == nullptr) {
            // Once at most, so the formatting is no worry here.
            refused_ = true;
            const unsigned long error = GetLastError();
            char base[sizeof(without_)];
            std::snprintf(base, sizeof(base), "%s", without_);
            std::snprintf(without_, sizeof(without_), "%s (MMCSS refused, error %lu)", base, error);
        }
    } else {
        // The thread returns to the priority it had before: HIGHEST.
        AvRevertMmThreadCharacteristics(mmcss_);
        mmcss_ = nullptr;
    }
#else
    (void)on;
    (void)refused_;
#endif
}

} // namespace flipsid::platform
