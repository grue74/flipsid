// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A profile's sound as the members of its "engine" object (DESIGN §4.2, §4.5), inside
// core/profiles: profile.cpp writes and reads profiles with it, profile_store.cpp keeps a
// newer version's members with it.
//
// Schema 2 writes only the profile's engine and only its model's half, with schema 1's
// member names: a flipSID from before schema 2 reads the same sound from it.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/settings/json.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::detail {

// The JSON spellings, in enum order.
inline constexpr std::array<std::string_view, 4> engineKeys{"residfp", "resid", "lankila",
                                                            "residfp-grue"};
inline constexpr std::array<std::string_view, 3> clockKeys{"auto", "pal", "ntsc"};

// The members of `sound` for `model`'s profiles (Mos6581 or Mos8580), in a fixed order:
// engine, sampling, reSID's fastSampling, dither, residPassband, residGain and
// residExternalFilter, filter, digiBoost (8580), the preset and its values, then reSIDfp's
// experimental values (dacLeakage, offset6581 on a 6581, dcbRes). Auto writes both models'
// halves.
void writeSoundMembers(json::Writer& engine, const SidSound& sound, ChipModel model);

// Reads the engine object of a `model` profile into `sound`, its engine first. A preset
// named alone brings its values; values beside it override them and make it Custom. What
// is out of range keeps its default, noted.
//
// Schema 2: another engine's or model's members, and schema 1's chip, clock and stereo,
// are noted and dropped. Schema 1 (`schema1` set) had every engine's members for both
// models: they're dropped silently, and the non-default ones are described in `dropped`
// ("reSIDfp/reSID 6581: 6581R2 (SOASC)", "Lankila 6581: 6581R4AR 3488 (Grue)").
void readSoundMembers(const json::Reader& engine, ChipModel model, SidSound& sound,
                      bool schema1, std::vector<std::string>* dropped = nullptr);

// Every member a profile object can have in this version, schema 1's included, with every
// engine's members for both models: what isn't extra. In `doc`.
yyjson_mut_val* knownMembers(yyjson_mut_doc* doc);

// The members of a profile object (`object`) that this version doesn't know: a newer
// version's, kept as extras. Unknown members inside another engine's or model's object
// (engine.lankila6581.x in a reSIDfp profile) go with that object: they're no profile's
// of this engine. Null when there are none.
yyjson_mut_val* unknownMembers(yyjson_mut_doc* doc, yyjson_val* object, Engine engine,
                               ChipModel model);

// Removes from `extra` (a profile's extra members, in `doc`) the objects that belong to
// another engine or model than `engine` and `model`, and "engine" when that leaves it empty.
void dropForeignMembers(yyjson_mut_doc* doc, yyjson_mut_val* extra, Engine engine,
                        ChipModel model);

// Copies the members of `from` that `to` lacks into it, recursively, as json::mergeMissing()
// does for an immutable `from`.
void mergeMissing(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_mut_val* from);

} // namespace flipsid::detail
