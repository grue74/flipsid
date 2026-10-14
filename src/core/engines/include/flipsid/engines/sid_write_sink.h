// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The write tee (DESIGN §7.3): a builder that wraps whichever builder the factory made and
// hands every SID register write on to a sink, for USB SID devices. The emulation runs on
// underneath, unchanged: the clock, the visuals, register reads and local audio need it.
//
// No libsidplayfp headers: a sink's owner needn't know the library. Callers of the
// functions that take a sidbuilder have <sidplayfp/sidbuilder.h> already.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

class sidbuilder;

namespace flipsid {

// Registers $00-$18: the ones a SID can be written. The rest ($19-$1C) are read-only.
inline constexpr std::size_t sidWriteRegisters = 25;

// Gets the writes of a live tee. Called on the thread that runs the engine, from inside
// sidplayfp::play(), which is the render path: wait-free, so no allocation, lock, I/O
// or logging.
class SidWriteSink
{
public:
    // chip: 0 for the tune's first SID, 1 and 2 for the others. cycle: the emulated CPU
    // cycle (PHI1) of the write, counted from the engine's last reset, so it starts over
    // when a tune loads; it never goes backwards in between. reg: $00-$18. value: what
    // reaches the chip, so with libsidplayfp's voice mutes and filter switch applied.
    virtual void onWrite(unsigned chip, std::int64_t cycle, std::uint8_t reg,
                         std::uint8_t value) noexcept = 0;

protected:
    ~SidWriteSink() = default;
};

// Wraps inner, which must not have made chips yet. The tee takes inner's name and credits,
// and starts out not live. sink must outlive the tee. Null gives null.
//
// Use the tee as the engine's builder (makeSidConfig()) in inner's place. Setters of the
// wrapped builder go to innerBuilder(); applyAfterLoad() finds it by itself.
std::unique_ptr<sidbuilder> wrapWithWriteTee(std::unique_ptr<sidbuilder> inner,
                                             SidWriteSink& sink);

// The builder a tee wraps, or maybeTee itself when it isn't one.
sidbuilder& innerBuilder(sidbuilder& maybeTee) noexcept;

// False when a chip of the tee has no chip of the wrapped builder behind it: the tee
// takes that one when libsidplayfp sets the chip's model, where it can't report a
// failure. Such a chip stays silent, so check after every load() and config(), and fail
// the session. True for a builder that isn't a tee.
bool teeHealthy(const sidbuilder& tee) noexcept;

// Whether writes go on to the sink. Off, the tee still keeps its shadows, so a snapshot
// taken when it goes live is right. Wait-free, from any thread; the engine's thread sees
// the change at its next write. Does nothing on a builder that isn't a tee.
void setTeeLive(sidbuilder& tee, bool live) noexcept;
bool teeLive(const sidbuilder& tee) noexcept;

// Copies what the tune has last written to each register of a chip, as the sink got it or
// would have: zero after a reset, except $18, which libsidplayfp sets to the volume
// inside the chip. False, and out untouched, when the builder isn't a tee or has no such
// chip. On the engine's thread only: the shadow isn't synchronised.
bool teeShadow(const sidbuilder& tee, unsigned chip,
               std::span<std::uint8_t, sidWriteRegisters> out) noexcept;

// The emulated CPU cycle (PHI1) the engine has reached, on the clock of the sink's stamps:
// after sidplayfp::play() it is where that call stopped, so a sink's owner knows how far
// the timeline got through a stretch with no write in it. -1 when the builder isn't a tee
// or has no chip (no tune loaded). On the engine's thread only.
std::int64_t teeCycle(const sidbuilder& tee) noexcept;

} // namespace flipsid
