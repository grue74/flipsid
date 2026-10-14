// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#pragma once

#include <cstddef>

namespace flipsid {

// Alignment that keeps data written by different threads out of each other's cache lines.
// 128 rather than 64: Apple Silicon has 128-byte lines, and Intel CPUs prefetch 64-byte
// lines in adjacent pairs. std::hardware_destructive_interference_size would be the
// standard spelling, but GCC warns that its value depends on -mtune, which makes it
// unsuitable for a header shared between translation units.
inline constexpr std::size_t cacheLineSize = 128;

} // namespace flipsid

// MSVC warns (C4324) whenever alignas() pads a structure, which is exactly what we ask for.
#if defined(_MSC_VER) && !defined(__clang__)
#define FLIPSID_BEGIN_CACHE_ALIGNED __pragma(warning(push)) __pragma(warning(disable : 4324))
#define FLIPSID_END_CACHE_ALIGNED __pragma(warning(pop))
#else
#define FLIPSID_BEGIN_CACHE_ALIGNED
#define FLIPSID_END_CACHE_ALIGNED
#endif
