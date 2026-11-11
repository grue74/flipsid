// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// platform: the raised priority of the render and SID-out threads (DESIGN §2.1).

#include <flipsid/platform/thread_priority.h>

#include <doctest/doctest.h>

#include <string>
#include <thread>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#endif

namespace flipsid {

#if defined(__APPLE__)
namespace {

bool timeConstrained()
{
    thread_time_constraint_policy_data_t policy{};
    mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
    boolean_t isDefault = FALSE;
    thread_policy_get(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                      reinterpret_cast<thread_policy_t>(&policy), &count, &isDefault);
    return !isDefault;
}

} // namespace
#endif

TEST_CASE("TimeCriticalThread raises a thread, and MMCSS comes and goes")
{
    std::string base;
    std::string engaged;
    std::string again;
    bool first = false;
    bool released = true;
    bool second = false;
#if defined(__APPLE__)
    bool constrained = false;
#endif
    std::thread thread([&] {
        platform::TimeCriticalThread priority({.periodUs = 2'000, .computationUs = 500});
#if defined(__APPLE__)
        constrained = timeConstrained();
#endif
        base = priority.describe();
        priority.setMmcss(true);
        first = priority.mmcss();
        engaged = priority.describe();
        priority.setMmcss(true);  // already on: nothing
        priority.setMmcss(false);
        released = priority.mmcss();
        // The revert has to leave the thread registrable again.
        priority.setMmcss(true);
        second = priority.mmcss();
        again = priority.describe();
    });  // the destructor lets MMCSS go
    thread.join();
    MESSAGE("thread priority: " << engaged);
    CHECK_FALSE(released);
    CHECK(first == second);
    CHECK(engaged == again);
#if defined(_WIN32)
    CHECK(base == "THREAD_PRIORITY_HIGHEST");
    // MMCSS is a kernel driver since Windows 10, but a machine may have it off: the
    // fallback is then what the thread gets, and says why.
    if (first) {
        CHECK(engaged == "THREAD_PRIORITY_HIGHEST, MMCSS Pro Audio");
    } else {
        WARN_MESSAGE(false, "MMCSS refused: " << engaged);
        CHECK(engaged.rfind("THREAD_PRIORITY_HIGHEST (MMCSS refused, error ", 0) == 0);
    }
#elif defined(__APPLE__)
    // For the thread's life, MMCSS or not.
    CHECK_FALSE(first);
    CHECK(constrained);
    CHECK(base == "time-constraint 2/0.5 ms");
    CHECK(engaged == base);
#elif defined(__linux__)
    // Whichever the user's limits allow; a stock system allows neither.
    CHECK_FALSE(first);
    const bool fifo = engaged.rfind("SCHED_FIFO ", 0) == 0;
    const bool nice = engaged.rfind("nice -", 0) == 0;
    CHECK((fifo || nice || engaged.rfind("default priority", 0) == 0));
#else
    CHECK_FALSE(first);
    CHECK(engaged == "default priority");
#endif
}

TEST_CASE("priorityLimits and a thread raised from inside agree with TimeCriticalThread")
{
    const platform::PriorityLimits limits = platform::priorityLimits();
    std::string own;
    platform::ThreadSchedule raised;
    std::thread thread([&] {
        // A thread flipSID didn't make: raised from inside, as miniaudio's callback is.
        raised = platform::raiseTimeSharingThread();
        platform::TimeCriticalThread priority({.periodUs = 2'000, .computationUs = 500});
        own = priority.describe();
    });
    thread.join();
    char described[32];
    platform::describe(raised, described, sizeof(described));
    MESSAGE("limits: realtime " << limits.realtime << ", nice " << limits.nice << "; raised from inside: "
                                << described << "; TimeCriticalThread: " << own);
#if defined(__linux__)
    // Time-sharing, so lowered to the nice the limits say; and TimeCriticalThread takes real
    // time exactly when they allow it.
    CHECK(raised.kind == platform::ThreadSchedule::Kind::Nice);
    CHECK(raised.value == limits.nice);
    // realtime already counts a kernel that refuses SCHED_FIFO out.
    CHECK((own.rfind("SCHED_FIFO ", 0) == 0) == (limits.realtime > 0));
    CHECK_FALSE((limits.realtime > 0 && limits.realtimeRefused));
    CHECK(limits.enough() == (limits.realtime > 0 || limits.nice <= -11));
#else
    CHECK(raised.kind == platform::ThreadSchedule::Kind::Unknown);
    CHECK(std::string(described) == "default priority");
    CHECK(limits.enough());
#endif
}

} // namespace flipsid
