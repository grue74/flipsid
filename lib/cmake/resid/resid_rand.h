// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID's stand-in for the C library's rand() in reSID. The generated siddefs.h includes
// it, so every reSID header and source sees it (update_generated.sh).
//
// filter8580new.h fills each Filter's 1024-entry input-noise table with
// rand() % (1 << 19) in the Filter constructor (VICE r45514, "remove aliasing noise by
// dithering"). The C library's rand() is one sequence for the whole process, so:
// - which noise a chip gets depends on everything that called rand() before, on any
//   thread, and renders don't repeat;
// - POSIX doesn't require it to be thread-safe (glibc makes it so with a lock);
// - MSVC's RAND_MAX is 32767, which leaves the noise at 1/16 of its range on Windows.
// The call is unqualified and inside namespace reSID, so name lookup finds reSID::rand()
// below and never reaches ::rand(), without touching reSID's sources.

#ifndef FLIPSID_RESID_RAND_H
#define FLIPSID_RESID_RAND_H

#include <cstdint>

namespace reSID {

// The next value of this thread's xorshift32 sequence, 0..2^31 - 1: the range of glibc's
// and macOS's rand(), so rand() % (1 << 19) is uniform as upstream intends.
int rand();

// Restarts this thread's sequence. flipSID's ReSIDEmu seeds it for each chip right before
// it constructs the reSID::SID, so a chip gets the same noise table every time.
void seed_rand(std::uint32_t seed);

} // namespace reSID

#endif // FLIPSID_RESID_RAND_H
