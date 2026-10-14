// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The SID profiles (DESIGN §4.2): the ready-made ones and the user's own, their unsaved
// changes (drafts), and which one is the default for each chip, kept in profiles.json in
// the settings directory.
//
// The file (DESIGN §4.5):
//   { "schema": 2,
//     "defaults": { "6581": "<id>", "8580": "<id>", "unknown": "6581", "clock": "pal" },
//     "seeded": [ "<id>", ... ],
//     "profiles": [ { "id": ..., "name": ..., "model": ..., "gainDb": ..., "engine": {...} } ],
//     "drafts": [ { the same, with the id of the profile each one changes } ] }
// It's read forgivingly, like settings.json: a bad member keeps its default and is noted,
// a profile's members this version doesn't know are kept (as long as the profile is), and
// a file that isn't JSON is kept as profiles.json.bad. Unlike settings.json, a save writes
// the whole list: the last of two flipSIDs to save wins. A schema-1 file (before #241) is
// converted when read (profile.h, readProfile()).
//
// Thread-safety: none. Loaded and saved on the UI thread.

#pragma once

#include <flipsid/profiles/profile.h>
#include <flipsid/settings/json_file.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// Which profile a tune gets when nothing more specific picks one (DESIGN §4.2's
// resolution, steps 4 and 5): chip detection picks the profile by the tune's header, and
// the profile then decides the chip.
struct ProfileDefaults {
    std::string for6581{defaultProfile6581Id}; // tunes whose header says 6581
    std::string for8580{defaultProfile8580Id}; // tunes whose header says 8580
    // Tunes whose header says neither, or either: that chip's default.
    ChipModel unknown = ChipModel::Mos6581;
    // The clock for tunes whose header says neither PAL nor NTSC, or both (Pal or Ntsc),
    // unless the app's settings force one.
    ClockMode clock = ClockMode::Pal;

    bool operator==(const ProfileDefaults&) const = default;
};

// Every profile, by id, with at most one draft each: a changed copy that plays instead of
// it until it's saved over it or reverted (DESIGN §4.2, "Editing").
class ProfileSet {
public:
    // The ready-made profiles (ready_made.h), with the reSIDfp Defaults as the defaults.
    ProfileSet();
    // No profiles at all: for reading a file into (parseProfiles() seeds what's missing).
    static ProfileSet empty();

    // In the order the UI lists them.
    const std::vector<Profile>& profiles() const { return profiles_; }
    const std::vector<Profile>& drafts() const { return drafts_; }
    const ProfileDefaults& defaults() const { return defaults_; }
    // Every ready-made profile's id this set has ever had: one missing from the set but
    // listed here was deleted, and stays so (parseProfiles()).
    const std::vector<std::string>& seeded() const { return seeded_; }

    // The saved profile; null when there's none. Pointers last until the set changes.
    const Profile* find(std::string_view id) const;
    // The profile's draft; null when it has none (it isn't modified).
    const Profile* draftOf(std::string_view id) const;
    bool modified(std::string_view id) const { return draftOf(id) != nullptr; }
    // What plays for the profile: its draft while there is one, else the profile.
    const Profile* playable(std::string_view id) const;

    // The profile for a tune whose header says `model` (Auto: unknown or either), as
    // playable(). When the default is missing, the first profile of that model.
    const Profile& defaultFor(ChipModel model) const;

    // Whether `id` is the only saved profile of its model: it can't be deleted, nor saved
    // as the other model, or tunes would have no profile of that chip.
    bool lastOfModel(std::string_view id) const;

    // Adds a profile (normalized), after the others. It keeps its id unless that's empty
    // or taken: then it gets a new one. Returns the id.
    std::string add(Profile profile);
    // Every change to a profile, its name included: the changed profile (by its id) as its
    // draft, replacing any draft it had. A draft equal to the saved profile is dropped:
    // changing a value back clears "Modified" [PROPOSED]. False for an unknown id.
    bool setDraft(Profile draft);
    // Save: the draft replaces the profile. False without a draft, or when the draft
    // changes the model of the last profile of its model.
    bool saveDraft(std::string_view id);
    // Save as new: a new profile named `name`, from the draft (or the saved profile when
    // there's none), after the original, which drops its draft. With `takeDefaults`, the
    // defaults that named the original name the new one, so what plays stays the same.
    // Returns the new id; empty for an unknown id.
    std::string saveDraftAs(std::string_view id, std::string name, bool takeDefaults);
    // Revert: drops the draft. False when there was none.
    bool revert(std::string_view id);
    // Removes a profile and its draft. A default that was it moves to the first other
    // profile of its model [PROPOSED]. False for an unknown id or the last of a model.
    bool remove(std::string_view id);

    // The default for tunes whose header says `model` (Mos6581 or Mos8580). False when
    // there's no such profile, or model is Auto.
    bool setDefault(ChipModel model, std::string_view id);
    // Which chip's default tunes with an unknown or either chip get (Mos6581 or Mos8580).
    bool setUnknownDefault(ChipModel model);
    // The clock for tunes whose header doesn't say (Pal or Ntsc).
    bool setPreferredClock(ClockMode clock);
    // Notes a ready-made profile's id in seeded().
    void markSeeded(std::string_view id);

    bool operator==(const ProfileSet&) const = default;

private:
    std::vector<Profile> profiles_;
    std::vector<Profile> drafts_;
    ProfileDefaults defaults_;
    std::vector<std::string> seeded_;
};

// "Restore default profiles" (DESIGN §4.2): the ready-made profiles missing from a set,
// and which of them have the name of a profile it has, to ask about.
struct RestorePlan {
    std::vector<Profile> missing; // added; clashes among them too, unless they're skipped
    struct Clash {
        std::string readyMadeId;
        std::string existingId; // the set's profile with the same name
    };
    std::vector<Clash> clashes;

    bool empty() const { return missing.empty(); }
};
RestorePlan planRestore(const ProfileSet& set);
// Adds what the plan has missing. A clash either replaces the profile with its name
// (removed, and the defaults that named it name the ready-made one) or skips the
// ready-made one [PROPOSED]. A replacement that would leave a model without a profile
// keeps both. Returns how many were added.
std::size_t restore(ProfileSet& set, const RestorePlan& plan, bool replaceClashes);

struct ProfilesRead {
    ProfileSet profiles;
    int schema = 0; // the file's; 0 when there's none
    // What couldn't be used ("profiles[2].engine.sampling: expected one of ..."), and other
    // things worth logging. Empty for a clean file.
    std::vector<std::string> notes;
    // Some of it was schema 1: the app saves the converted set at once, keeping a copy of
    // the file (ProfileStore::backupBeforeConvert()).
    bool converted = false;
    // The clock and stereo mix schema-1 profiles had, which are global settings now: the
    // default 6581 profile's (Auto and on when it had none), set only when some profile
    // forced a clock or mixed in mono.
    std::optional<ClockMode> clock;
    std::optional<bool> stereo;
};

inline constexpr int profilesSchemaVersion = 2;

// Reads a profiles document. Returns false, with the ready-made profiles, when the text
// isn't a JSON object at all (read.notes then says why).
//
// The ready-made profiles are seeded [PROPOSED]: a schema-1 file gets every one it lacks,
// before its own. A schema-2 file gets only those it has never had (seeded(): new ones
// from a later version), plus a deleted one that a default still names; a model without
// any profile gets its reSIDfp Default back.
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

    // Reads the file. Never fails: without a usable file, the ready-made profiles.
    ProfilesRead load(Status* status = nullptr);

    // Writes the profiles atomically, keeping what the file has that this version doesn't
    // know. Refused after an Unreadable load. On failure returns false with the reason in
    // error.
    bool save(const ProfileSet& profiles, std::string& error);

    // Before a converted file is first saved: the file as it was read, as
    // "profiles.json.schema1" next to it, unless that's there already [PROPOSED]. False
    // with the reason in error when it can't be written.
    bool backupBeforeConvert(std::string& error);
    std::filesystem::path backupPath() const;

    std::filesystem::path badCopyPath() const { return json::badCopyPath(path_); }

private:
    std::filesystem::path path_;
    std::string preserved_; // the document as last read or written
    bool saveRefused_ = false;
};

} // namespace flipsid
