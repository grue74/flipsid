// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Whether the tests run under a sanitizer (the tsan and asan presets), and whether checks
// that need the machine's full attention apply.

#pragma once

#include <cstdlib>
#include <cstring>

namespace flipsid::test {

// Sanitizer builds run the emulation several times slower, so checks that are about speed
// (keeping up in real time, no underruns) don't apply there.
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
inline constexpr bool sanitizedBuild = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
inline constexpr bool sanitizedBuild = true;
#else
inline constexpr bool sanitizedBuild = false;
#endif
#else
inline constexpr bool sanitizedBuild = false;
#endif

// Checks that hold only while the machine keeps up in real time: no underruns, a render
// load under 100 %. Off in sanitizer builds, and with FLIPSID_TEST_REALTIME=0 for shared
// or heavily loaded machines (CI runners), where the tests still run and only these
// checks become messages.
// A build without optimisation: the engines emulate at about real time, so a test that
// needs them to outrun playback (an engine switch's catch-up) gives them more room.
#ifdef NDEBUG
inline constexpr bool debugBuild = false;
#else
inline constexpr bool debugBuild = true;
#endif

inline bool realtimeChecks()
{
    if (sanitizedBuild) {
        return false;
    }
    const char* value = std::getenv("FLIPSID_TEST_REALTIME");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

} // namespace flipsid::test
