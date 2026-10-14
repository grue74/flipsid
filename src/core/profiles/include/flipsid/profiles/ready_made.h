// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The ready-made profiles (DESIGN §4.2): the engines' defaults for each chip, SOASC's
// fitted chips for reSIDfp, and resid-fp's community presets for Lankila, one sound each.
// They're put into profiles.json on first run (profile_store.h) and are ordinary profiles
// there: the user can change and delete them, and "Restore default profiles" brings back
// missing ones. Their ids are fixed, so a file, a playlist or a later version can tell
// them apart; the reSIDfp Defaults have the built-in profiles' ids from before.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/profiles/profile.h>

#include <span>
#include <string_view>
#include <vector>

namespace flipsid {

struct ReadyMade {
    std::string_view id;
    Engine engine;
    ChipModel model;        // Mos6581 or Mos8580
    std::string_view preset; // the engine's preset key: "default", "r3", "grue-6581r4ar-3488"
};

// Every ready-made profile, in the order a new profiles.json lists them: by engine, then
// model, Default first.
std::span<const ReadyMade> readyMadeList();

// The entry with this id; null when it isn't a ready-made profile's.
const ReadyMade* readyMade(std::string_view id);

// The profile an entry stands for: "reSIDfp · SOASC 6581R3", "Lankila · 6581R4AR 3488
// (Grue)", with the preset's values, sampling Resample, the filter on and no gain.
Profile readyMadeProfile(const ReadyMade& entry);

// All of them, in readyMadeList()'s order.
std::vector<Profile> readyMadeProfiles();

} // namespace flipsid
