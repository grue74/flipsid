// SPDX-License-Identifier: GPL-2.0-or-later
//
// The user's SID profiles (DESIGN §4.2): the built-in two plus their own, and which one is
// the default for each chip, kept in profiles.json in the settings directory.
//
// The file (DESIGN §4.5):
//   { "schema": 1,
//     "defaults": { "6581": "<id>", "8580": "<id>", "unknown": "6581", "clock": "pal" },
//     "profiles": [ { "id": ..., "name": ..., "model": ..., "gainDb": ..., "engine": {...} } ] }
// It's read forgivingly, like settings.json: a bad member keeps its default and is noted,
// a profile's members this version doesn't know are kept (as long as the profile is), and
// a file that isn't JSON is kept as profiles.json.bad. Unlike settings.json, a save writes
// the whole list: the last of two flipSIDs to save wins.
//
// Thread-safety: none. Loaded and saved on the UI thread.

#pragma once

#include <flipsid/profiles/profile.h>
#include <flipsid/settings/json_file.h>

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// Which profile a tune gets when nothing more specific picks one (DESIGN §4.2's
// resolution, steps 4 and 5): chip detection picks the profile by the tune's header, and
// the profile then decides the chip.
struct ProfileDefaults {
    std::string for6581{builtIn6581Id}; // tunes whose header says 6581
    std::string for8580{builtIn8580Id}; // tunes whose header says 8580
    // Tunes whose header says neither, or either: that chip's default.
    ChipModel unknown = ChipModel::Mos6581;
    // The clock for tunes whose header says neither PAL nor NTSC, or both (Pal or Ntsc),
    // unless the profile forces one.
    ClockMode clock = ClockMode::Pal;

    bool operator==(const ProfileDefaults&) const = default;
};

// The built-in profiles and the user's own, by id.
class ProfileSet {
public:
    ProfileSet();

    // The built-ins, 6581 first; they can't be changed or removed.
    const std::array<Profile, 2>& builtIns() const { return builtIns_; }
    // The user's own, in the order the UI lists them.
    const std::vector<Profile>& userProfiles() const { return user_; }
    const ProfileDefaults& defaults() const { return defaults_; }

    // Built-in or the user's; null when there's none. The pointer lasts until the set
    // changes.
    const Profile* find(std::string_view id) const;

    // The profile for a tune whose header says `model` (Auto: unknown or either).
    const Profile& defaultFor(ChipModel model) const;

    // Adds a user profile (normalized), after the others. It keeps its id unless that's
    // empty, a built-in's or taken: then it gets a new one. Returns the id.
    std::string add(Profile profile);
    // Replaces the user profile with the same id. False for a built-in or an unknown id.
    bool update(Profile profile);
    // Removes a user profile; a default that was it falls back to the built-in for its
    // chip. False for a built-in or an unknown id.
    bool remove(std::string_view id);

    // The default for tunes whose header says `model` (Mos6581 or Mos8580). False when
    // there's no such profile, or model is Auto.
    bool setDefault(ChipModel model, std::string_view id);
    // Which chip's default tunes with an unknown or either chip get (Mos6581 or Mos8580).
    bool setUnknownDefault(ChipModel model);
    // The clock for tunes whose header doesn't say (Pal or Ntsc).
    bool setPreferredClock(ClockMode clock);

    bool operator==(const ProfileSet&) const = default;

private:
    std::array<Profile, 2> builtIns_;
    std::vector<Profile> user_;
    ProfileDefaults defaults_;
};

struct ProfilesRead {
    ProfileSet profiles;
    int schema = 0; // the file's; 0 when there's none
    // What couldn't be used ("profiles[2].engine.chip: expected one of ..."), and other
    // things worth logging. Empty for a clean file.
    std::vector<std::string> notes;
};

inline constexpr int profilesSchemaVersion = 1;

// Reads a profiles document. Returns false, with only the built-ins, when the text isn't
// a JSON object at all (read.notes then says why).
bool parseProfiles(std::string_view json, ProfilesRead& read);

// The profiles as a JSON document. With `preserve` (the document as the file has it),
// members this version doesn't know are carried over from it, a profile's from the one
// with its id, as is its schema number when that's newer. Empty only if yyjson runs out
// of memory.
std::string serializeProfiles(const ProfileSet& profiles, std::string_view preserve = {});

// profiles.json: loads it once, then saves the profiles when they change.
class ProfileStore {
public:
    using Status = json::FileStatus;

    explicit ProfileStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }

    // Reads the file. Never fails: without a usable file, only the built-ins.
    ProfilesRead load(Status* status = nullptr);

    // Writes the profiles atomically, keeping what the file has that this version doesn't
    // know. Refused after an Unreadable load. On failure returns false with the reason in
    // error.
    bool save(const ProfileSet& profiles, std::string& error);

    std::filesystem::path badCopyPath() const { return json::badCopyPath(path_); }

private:
    std::filesystem::path path_;
    std::string preserved_; // the document as last read or written
    bool saveRefused_ = false;
};

} // namespace flipsid
