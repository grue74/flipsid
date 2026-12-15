// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Dual SID (DESIGN §2.4, "Dual SID"): two chips at $D400, like a SIDFX in its mirrored
// mode. A mirror builder wraps two of the factory's builders, one per chip, so that each
// chip has its own engine and values (two 6581 profiles side by side, say). Its chip stands
// in the one SID slot libsidplayfp has at $D400 and holds a chip of each: the first in the
// model libsidplayfp asks for, the second in its own. Both get every write; reads come from
// the first, as on the SIDFX, which answers them from SID 1. libsidplayfp sees and mixes
// only the first chip's buffer; the second one's is mirrorSecondBuffer()'s, for the session
// to mix.
//
// Two engines' resamplers can make a sample more or fewer per chunk than each other, and
// drift apart by about a sample a minute (reSID's rounded step). The mirror keeps the
// second chip's samples in step with the first chip's by the chunk: a short chunk is filled
// up with its last sample, and of a long one at most two samples carry over to the next;
// more are dropped. With one engine on both chips, the counts are the same and nothing is
// filled or dropped.
//
// No libsidplayfp headers, as in sid_write_sink.h.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <memory>

class sidbuilder;

namespace flipsid {

// Wraps first and second, which must not have made chips yet. The mirror takes first's
// name and credits. The second chip is secondModel, or the other model than the first's
// when that is Auto; it samples with secondSampling and gets secondDigiBoost. Null if
// either is null. Use it in first's place, under a write tee if there is one (the tee then
// sees one chip, so its writes and shadow are the tune's own).
std::unique_ptr<sidbuilder> wrapWithMirror(std::unique_ptr<sidbuilder> first,
                                           std::unique_ptr<sidbuilder> second,
                                           ChipModel secondModel, Sampling secondSampling,
                                           bool secondDigiBoost);

// The builder that makes the (first) chips: through a write tee and a mirror, to the
// factory's own; b itself when it is neither.
sidbuilder& engineBuilder(sidbuilder& b) noexcept;

// The mirror inside b (itself, or behind a write tee), or null when there is none.
const sidbuilder* findMirror(const sidbuilder& b) noexcept;

// The builder of the mirror's second chip, or null when b isn't a mirror.
sidbuilder* mirrorSecondBuilder(const sidbuilder& mirror) noexcept;

// False when a chip of the mirror is missing one of its two chips (the mirror takes them
// when libsidplayfp sets the model, where it can't report a failure). True for a builder
// that isn't a mirror.
bool mirrorHealthy(const sidbuilder& mirror) noexcept;

// The error of whichever builder failed to make a chip, or null.
const char* mirrorError(const sidbuilder& mirror) noexcept;

// The second chip's samples for the chunk sidplayfp::play() just made, as many as the
// first chip's; null when the mirror has no chip. On the engine's thread only, after
// play() and before the next one; wait-free.
const short* mirrorSecondBuffer(const sidbuilder& mirror) noexcept;

// The second chip's model; Auto when there is no chip.
ChipModel mirrorSecondModel(const sidbuilder& mirror) noexcept;

} // namespace flipsid
