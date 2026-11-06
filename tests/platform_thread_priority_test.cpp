// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// platform: the raised priority of the render and SID-out threads (DESIGN §2.1).

#include <flipsid/platform/thread_priority.h>

#include <doctest/doctest.h>

#include <string>
#include <thread>

namespace flipsid {

TEST_CASE("TimeCriticalThread raises a thread, and MMCSS comes and goes")
{
    std::string base;
    std::string engaged;
    std::string again;
    bool first = false;
    bool released = true;
    bool second = false;
    std::thread thread([&] {
        platform::TimeCriticalThread priority;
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
    CHECK_FALSE(first);
    CHECK(engaged == "QoS user-interactive");
#else
    CHECK_FALSE(first);
    CHECK(engaged == "default priority");
#endif
}

} // namespace flipsid
