// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// load_spin: busy threads at a chosen priority, the load of DESIGN §2.1's playback tests
// (#425). Started while a tune plays, its threads arrive all at once, which is what found
// the macOS tick's stall (#463): a steady load at the same priority did much less.
//
//     load_spin THREADS [--seconds S] [--priority default|low|high|realtime]
//
// | --priority | macOS                      | Linux                           | Windows               |
// |------------|----------------------------|---------------------------------|-----------------------|
// | low        | QoS utility                | nice 10                         | BELOW_NORMAL class    |
// | high       | QoS user-interactive (ours)| nice -11 (needs RLIMIT_NICE)    | HIGH class            |
// | realtime   | time-constraint 10/5 ms    | SCHED_FIFO 10 (RLIMIT_RTPRIO)   | REALTIME class (admin)|
//
// Each thread says what it got, once. A developer tool, built with the tests, never shipped.

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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
#elif defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

enum class Priority { Default, Low, High, Realtime };

std::atomic<bool> stop{false};
std::mutex printMutex;

// What the calling thread got, for the report.
std::string raiseThread(Priority priority)
{
    if (priority == Priority::Default) {
        return "default priority";
    }
#if defined(__APPLE__)
    if (priority == Priority::Realtime) {
        mach_timebase_info_data_t timebase{};
        mach_timebase_info(&timebase);
        const auto ticks = [&](std::uint64_t ms) {
            return static_cast<std::uint32_t>(ms * 1'000'000 * timebase.denom / timebase.numer);
        };
        // Like an audio thread's, but it never blocks: the kernel's failsafe demotes it
        // after a while, which is part of what such a load does.
        thread_time_constraint_policy_data_t policy{ticks(10), ticks(5), ticks(10), TRUE};
        const kern_return_t result = thread_policy_set(
            pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
            reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        return result == KERN_SUCCESS ? "time-constraint 10/5 ms"
                                      : "time-constraint refused (" + std::to_string(result) + ")";
    }
    const qos_class_t qos = priority == Priority::High ? QOS_CLASS_USER_INTERACTIVE : QOS_CLASS_UTILITY;
    if (pthread_set_qos_class_self_np(qos, 0) != 0) {
        return "QoS refused";
    }
    return priority == Priority::High ? "QoS user-interactive" : "QoS utility";
#elif defined(__linux__)
    if (priority == Priority::Realtime) {
        sched_param param{};
        param.sched_priority = 10;
        if (sched_setscheduler(0, SCHED_FIFO, &param) == 0) {
            return "SCHED_FIFO 10";
        }
        return std::string("SCHED_FIFO refused (") + std::strerror(errno) + ")";
    }
    const int nice = priority == Priority::High ? -11 : 10;
    const auto tid = static_cast<id_t>(syscall(SYS_gettid));
    if (setpriority(PRIO_PROCESS, tid, nice) == 0) {
        return "nice " + std::to_string(nice);
    }
    return "nice " + std::to_string(nice) + " refused (" + std::strerror(errno) + ")";
#else
    (void)priority;
    return "the process's class";
#endif
}

bool setProcessClass(Priority priority)
{
#if defined(_WIN32)
    // A class, not a thread priority: the Windows test's load was 24 threads in a High
    // class process (base 13), above flipSID's HIGHEST threads (base 10).
    DWORD cls = NORMAL_PRIORITY_CLASS;
    switch (priority) {
    case Priority::Default: return true;
    case Priority::Low: cls = BELOW_NORMAL_PRIORITY_CLASS; break;
    case Priority::High: cls = HIGH_PRIORITY_CLASS; break;
    case Priority::Realtime: cls = REALTIME_PRIORITY_CLASS; break;
    }
    if (!SetPriorityClass(GetCurrentProcess(), cls)) {
        return false;
    }
    // Without the privilege Windows quietly gives HIGH for REALTIME.
    const DWORD got = GetPriorityClass(GetCurrentProcess());
    std::printf("process class: %s\n", got == REALTIME_PRIORITY_CLASS ? "REALTIME"
                                        : got == HIGH_PRIORITY_CLASS   ? "HIGH"
                                        : got == BELOW_NORMAL_PRIORITY_CLASS ? "BELOW_NORMAL"
                                                                             : "NORMAL");
    return true;
#else
    (void)priority;
    return true;
#endif
}

void spin(int index, Priority priority)
{
    const std::string got = raiseThread(priority);
    if (index == 0) {
        std::lock_guard lock(printMutex);
        std::printf("threads at %s\n", got.c_str());
        std::fflush(stdout);
    }
    volatile std::uint64_t counter = 0;
    while (!stop.load(std::memory_order_relaxed)) {
        counter = counter + 1;
    }
}

int usage()
{
    std::fprintf(stderr, "usage: load_spin THREADS [--seconds S] [--priority default|low|high|realtime]\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        return usage();
    }
    const int threads = std::atoi(argv[1]);
    double seconds = 60.0;
    Priority priority = Priority::Default;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--seconds" && i + 1 < argc) {
            seconds = std::strtod(argv[++i], nullptr);
        } else if (arg == "--priority" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (value == "default") {
                priority = Priority::Default;
            } else if (value == "low") {
                priority = Priority::Low;
            } else if (value == "high") {
                priority = Priority::High;
            } else if (value == "realtime") {
                priority = Priority::Realtime;
            } else {
                return usage();
            }
        } else {
            return usage();
        }
    }
    if (threads < 1 || threads > 1024 || !(seconds > 0)) {
        return usage();
    }
    if (!setProcessClass(priority)) {
        std::fprintf(stderr, "the priority class was refused\n");
    }
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    for (int i = 0; i < threads; ++i) {
        pool.emplace_back(spin, i, priority);
    }
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    stop.store(true);
    for (std::thread& thread : pool) {
        thread.join();
    }
    return 0;
}
