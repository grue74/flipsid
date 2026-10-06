// SPDX-License-Identifier: GPL-2.0-or-later
//
// SID profiles (DESIGN §4.2): named sets of emulation settings that tunes, playlist entries
// and the user's defaults refer to by id. The built-in "Default 6581" and "Default 8580"
// come from code, so they follow the app's defaults; the user's own are in profiles.json
// (profile_store.h).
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
#include <string>
#include <string_view>

namespace flipsid {

namespace json {
class Reader;
class Writer;
} // namespace json

struct Profile {
    static constexpr int schemaVersion = 1;

    std::string id;   // a UUID (lowercase), or anything unique a file brings
    std::string name; // as the UI shows it
    // The chip the profile plays every tune on (Mos6581 or Mos8580), whatever the tune's
    // header says: the header only decides which profile a tune gets (the defaults in
    // profile_store.h). engine.chip is always this model (normalize()).
    ChipModel model = ChipModel::Mos6581;
    // sampleRate isn't part of a profile: the output decides it.
    EngineSettings engine;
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

// The built-in profiles' ids, the same in every flipSID.
inline constexpr std::string_view builtIn6581Id = "6bf9a649-0ee7-4561-a08f-94079cf2a893";
inline constexpr std::string_view builtIn8580Id = "d8817ef9-af7d-42bb-96e8-cfb6263a2cf2";

bool isBuiltIn(std::string_view id);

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

// "Default 6581" (for Mos6581, and Auto) or "Default 8580", with this version's defaults.
Profile builtInProfile(ChipModel model);

// A new random (version 4) UUID, lowercase.
std::string newProfileId();

// Makes a profile consistent: the sample rate the default, and the engine's chip the
// profile's model (Auto becomes Mos6581).
void normalize(Profile& profile);

// The content hash of the profile's sound: "fnv1a64:" and 16 hex digits over its
// normalized settings and its extra members as canonical JSON: compact, with every
// object's keys in byte order, so the order a file has them in doesn't matter. The id,
// name and preset names don't count (a preset only names values), so a renamed profile
// keeps its hash. Lankila's values count only when they aren't the defaults, so profiles
// from before them keep their hashes.
std::string profileHash(const Profile& profile);

// A profile as a JSON object's members, always in this order: id, name, schema, hash,
// model, gainDb and engine (the settings file's engine members, DESIGN §4.5), then the
// extra members.
void writeProfile(json::Writer& writer, const Profile& profile);

// Reads a profile's members, forgivingly like the settings file: what is missing or out of
// range keeps its default, and the notes say so. A missing or empty id gets a new one
// (noted). Members it doesn't know go into Profile::extra. Returns false, with nothing
// read, when `reader` isn't an object.
bool readProfile(const json::Reader& reader, Profile& profile);

} // namespace flipsid
