// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SID profiles (DESIGN §4.2): each one complete sound (an engine with its settings for one
// chip model, the filter, the gain) that tunes, playlist entries and the user's defaults
// refer to by id. They're all in profiles.json (profile_store.h): the ready-made ones
// (ready_made.h) are put there on first run, and can be changed and deleted like the
// user's own.
//
// A profile is identified by its id, and its sound by its hash: two profiles with the
// same hash play every tune the same, whatever their names. Playlists embed the profiles
// they use and compare hashes to tell whether a local profile still sounds the same.
//
// Profiles grow: a later version adds settings as new members. What this version doesn't
// know travels with the profile (Profile::extra), into the file, into playlists and into
// the hash, so a profile from a newer flipSID survives a round trip through this one.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

namespace json {
class Reader;
class Writer;
} // namespace json

struct Profile {
    // 2: one engine's settings for one model, no chip, clock or stereo (#241).
    static constexpr int schemaVersion = 2;

    std::string id;   // a UUID (lowercase), or anything unique a file brings
    std::string name; // as the UI shows it
    // The chip the profile plays every tune on (Mos6581 or Mos8580), whatever the tune's
    // header says: the header only decides which profile a tune gets (the defaults in
    // profile_store.h).
    ChipModel model = ChipModel::Mos6581;
    // Only the model's half of the engine's values is used; normalize() resets the other.
    SidSound sound;
    // Added to the output, in dB (DESIGN §4.2, "Loudness"), because 6581s and 8580s play
    // at quite different levels.
    double gainDb = 0.0;
    // The members this version doesn't know, as a compact JSON object with its keys sorted
    // at every level (nested ones under their known parent, as in {"engine":{"x":1}});
    // empty when there are none. Written back after the known members.
    std::string extra;

    bool operator==(const Profile&) const = default;
};

inline constexpr double maxGainDb = 24.0; // +-

// The ready-made "reSIDfp · Default 6581" and "… 8580" (ready_made.h): the built-in
// profiles' ids from before schema 2, which defaults and playlists may name.
inline constexpr std::string_view defaultProfile6581Id = "6bf9a649-0ee7-4561-a08f-94079cf2a893";
inline constexpr std::string_view defaultProfile8580Id = "d8817ef9-af7d-42bb-96e8-cfb6263a2cf2";

// How the files spell a profile's model: Mos6581 and Mos8580, in that order.
inline constexpr std::array<std::string_view, 2> modelKeys{"6581", "8580"};

constexpr std::string_view modelKey(ChipModel model)
{
    return model == ChipModel::Mos8580 ? modelKeys[1] : modelKeys[0];
}

constexpr ChipModel modelFromKeyIndex(std::size_t index)
{
    return index == 1 ? ChipModel::Mos8580 : ChipModel::Mos6581;
}

// A new random (version 4) UUID, lowercase.
std::string newProfileId();

// Makes a profile consistent: the model Auto becomes Mos6581, the gain finite and in
// range, and the engine's other model's half its defaults (keepOnlyModel()), so that no
// value the profile can't play tells two profiles apart.
void normalize(Profile& profile);

// The settings a session plays the profile with: its sound on its model, with the clock,
// the stereo mix and dual SID as the app decides (resolve.h).
EngineSettings engineSettings(const Profile& profile, ClockMode clock = ClockMode::Auto,
                              bool stereo = true, bool dualSid = false);

// The Engine panel's chip segment [PROPOSED]: the profile plays `model` (Mos6581 or
// Mos8580) with the same engine, whose values for it start from that engine's Default.
void changeModel(Profile& profile, ChipModel model);

// After the Engine panel switched a draft's engine or model: back on the saved profile's
// engine and model, the saved values come back rather than that engine's Default, so
// switching away and back is no edit at all. Otherwise nothing changes.
void restoreSavedValues(Profile& draft, const Profile& saved);

// The content hash of the profile's sound: "fnv1a64:" and 16 hex digits over its
// normalized model, gain, engine members and extra members as canonical JSON: compact,
// with every object's keys in byte order, so the order a file has them in doesn't matter.
// The id, name and preset names don't count (a preset only names values), so a renamed
// profile keeps its hash. The loudness cache keys on it (DESIGN §4.2, "Loudness").
std::string profileHash(const Profile& profile);

// A profile as a JSON object's members, always in this order: id, name, schema, hash,
// model, gainDb and engine (only the profile's engine and model, DESIGN §4.5), then the
// extra members.
void writeProfile(json::Writer& writer, const Profile& profile);

// What converting a schema-1 profile found that isn't the profile's any more.
struct LegacyProfileMembers {
    bool converted = false;         // the profile was schema 1
    std::optional<ClockMode> clock; // its forced clock (Pal or Ntsc), if it had one
    std::optional<bool> stereo;     // false when it mixed multi-SID tunes in mono
    // Its other engines' and model's values that weren't their defaults, one each
    // ("Lankila 6581: 6581R4AR 3488 (Grue)"); the conversion drops them.
    std::vector<std::string> dropped;
};

// Reads a profile's members, forgivingly like the settings file: what is missing or out of
// range keeps its default, and the notes say so. A missing or empty id gets a new one
// (noted). Members it doesn't know go into Profile::extra. Returns false, with nothing
// read, when `reader` isn't an object.
//
// The profile's own "schema" says how to read it, else `fileSchema`. A schema-1 profile is
// converted: it keeps its own engine's values for its model, and `legacy` (if not null)
// gets what it had beside them.
bool readProfile(const json::Reader& reader, Profile& profile,
                 int fileSchema = Profile::schemaVersion, LegacyProfileMembers* legacy = nullptr);

} // namespace flipsid
