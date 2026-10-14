// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID's rand() for reSID; see resid_rand.h.

#include "resid_rand.h"

namespace reSID {

namespace {

// Any non-zero value: xorshift32 stays at zero once there.
constexpr std::uint32_t defaultState = 0x2545F491u;

// Per thread, so chips built on different threads (the player's render thread and its
// worker, a loudness scan) neither race nor take each other's values.
thread_local std::uint32_t state = defaultState;

} // namespace

int rand()
{
    // Marsaglia's xorshift32 (Journal of Statistical Software 8(14), 2003).
    std::uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return static_cast<int>(x >> 1);
}

void seed_rand(std::uint32_t seed)
{
    state = seed != 0 ? seed : defaultState;
}

} // namespace reSID
