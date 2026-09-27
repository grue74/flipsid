// SPDX-License-Identifier: GPL-2.0-or-later
//
// Whether the tests run under a sanitizer (the tsan and asan presets).

#pragma once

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

} // namespace flipsid::test
