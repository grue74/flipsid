// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// condition_variable::wait_for() as every module should call it, so the tsan preset
// works on Linux.
//
// GCC 10's libstdc++ waits on steady_clock with pthread_cond_clockwait, which GCC 10's
// ThreadSanitizer doesn't intercept: it then misses the unlock inside the wait and reports
// false double locks and races (130 of them in the library service's tests). Its
// interceptors do know pthread_cond_timedwait, which a system_clock deadline uses. Only in
// such builds: a wall-clock jump would stretch a wait.

#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>

#if defined(__GLIBCXX__) && defined(__SANITIZE_THREAD__)
#define FLIPSID_WAIT_ON_SYSTEM_CLOCK 1
#elif defined(__GLIBCXX__) && defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define FLIPSID_WAIT_ON_SYSTEM_CLOCK 1
#endif
#endif

namespace flipsid {

// cv.wait_for(lock, timeout, predicate): false when the timeout passed with predicate
// still false.
template <typename Rep, typename Period, typename Predicate>
bool waitFor(std::condition_variable& cv, std::unique_lock<std::mutex>& lock,
             std::chrono::duration<Rep, Period> timeout, Predicate predicate)
{
#ifdef FLIPSID_WAIT_ON_SYSTEM_CLOCK
    return cv.wait_until(lock,
                         std::chrono::system_clock::now() +
                             std::chrono::duration_cast<std::chrono::system_clock::duration>(
                                 timeout),
                         std::move(predicate));
#else
    return cv.wait_for(lock, timeout, std::move(predicate));
#endif
}

} // namespace flipsid
