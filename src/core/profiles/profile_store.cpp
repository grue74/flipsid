// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/profiles/profile_store.h>

#include "sound_json.h"

#include <flipsid/common/file_io.h>
#include <flipsid/profiles/ready_made.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <limits>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

namespace flipsid {
namespace {

// The preferred clock's spellings, Pal then Ntsc.
constexpr std::array<std::string_view, 2> clockKeys{"pal", "ntsc"};

// A thousand profiles are well under 1 MB; anything this big isn't a profiles file.
constexpr std::uintmax_t maxFileBytes = 4 * 1024 * 1024;

std::string& defaultIdFor(ProfileDefaults& defaults, ChipModel model)
{
    return model == ChipModel::Mos8580 ? defaults.for8580 : defaults.for6581;
}

bool isCustom(Preset6581 preset)
{
    return preset == Preset6581::Custom;
}
bool isCustom(Preset8580 preset)
{
    return preset == Preset8580::Custom;
}
bool isCustom(LankilaPreset preset)
{
    return preset == LankilaPreset::Custom;
}
bool isCustom(GruePreset preset)
{
    return preset == GruePreset::Custom;
}

// Whether two JSON values are the same, numbers to float precision: the sliders work in
// float, so a curve dragged back to the saved 0.37 comes back as 0.3700000047. The profile
// file's "hash" member doesn't count (it follows from the rest).
bool sameToFloat(yyjson_mut_val* a, yyjson_mut_val* b)
{
    if (yyjson_mut_is_num(a) && yyjson_mut_is_num(b)) {
        const double x = yyjson_mut_get_num(a);
        const double y = yyjson_mut_get_num(b);
        return x == y || static_cast<float>(x) == static_cast<float>(y);
    }
    if (yyjson_mut_is_obj(a) && yyjson_mut_is_obj(b)) {
        if (yyjson_mut_obj_size(a) != yyjson_mut_obj_size(b)) {
            return false;
        }
        yyjson_mut_obj_iter it = yyjson_mut_obj_iter_with(a);
        while (yyjson_mut_val* key = yyjson_mut_obj_iter_next(&it)) {
            const char* name = yyjson_mut_get_str(key);
            if (std::string_view(name, yyjson_mut_get_len(key)) == "hash") {
                continue;
            }
            yyjson_mut_val* other = yyjson_mut_obj_getn(b, name, yyjson_mut_get_len(key));
            if (other == nullptr || !sameToFloat(yyjson_mut_obj_iter_get_val(key), other)) {
                return false;
            }
        }
        return true;
    }
    if (yyjson_mut_is_arr(a) && yyjson_mut_is_arr(b)) {
        if (yyjson_mut_arr_size(a) != yyjson_mut_arr_size(b)) {
            return false;
        }
        for (std::size_t i = 0; i < yyjson_mut_arr_size(a); ++i) {
            if (!sameToFloat(yyjson_mut_arr_get(a, i), yyjson_mut_arr_get(b, i))) {
                return false;
            }
        }
        return true;
    }
    return yyjson_mut_equals(a, b);
}

// Whether a draft is no change from the saved profile: equal, or equal to float precision.
bool sameAsSaved(const Profile& draft, const Profile& saved)
{
    if (draft == saved) {
        return true;
    }
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return false;
    }
    const auto written = [&](const Profile& profile) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        json::Writer writer(doc.get(), object);
        writeProfile(writer, profile);
        return object;
    };
    return sameToFloat(written(draft), written(saved));
}

// A hand edit makes the preset Custom even when the values come back to the preset's: the
// saved profile's names then go back on, so editing a value back clears Modified.
void renameBackToSaved(Profile& draft, const Profile& saved)
{
    if (draft.model != saved.model || draft.sound.engine() != saved.sound.engine()) {
        return;
    }
    Profile renamed = draft;
    std::visit(
        [&](auto& values) {
            using Values = std::decay_t<decltype(values)>;
            const Values& original = std::get<Values>(saved.sound.values);
            const bool custom = draft.model == ChipModel::Mos8580 ? isCustom(values.preset8580)
                                                                  : isCustom(values.preset6581);
            if (custom) {
                values.preset6581 = original.preset6581;
                values.preset8580 = original.preset8580;
            }
        },
        renamed.sound.values);
    if (sameAsSaved(renamed, saved)) {
        draft = std::move(renamed);
    }
}

const Profile* findIn(const std::vector<Profile>& list, std::string_view id)
{
    const auto it = std::ranges::find(list, id, &Profile::id);
    return it != list.end() ? &*it : nullptr;
}

// The object in `list` (an array) whose id is `id`, if any.
yyjson_val* objectWithId(yyjson_val* list, std::string_view id)
{
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* object = yyjson_arr_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_get(object, "id");
        if (yyjson_is_str(value) &&
            std::string_view(yyjson_get_str(value), yyjson_get_len(value)) == id) {
            return object;
        }
    }
    return nullptr;
}

std::string inQuotes(std::string_view name)
{
    return "\"" + std::string(name) + "\"";
}

} // namespace

ProfileSet::ProfileSet() : profiles_(readyMadeProfiles())
{
    for (const Profile& profile : profiles_) {
        seeded_.push_back(profile.id);
    }
}

ProfileSet ProfileSet::empty()
{
    ProfileSet set;
    set.profiles_.clear();
    set.seeded_.clear();
    return set;
}

const Profile* ProfileSet::find(std::string_view id) const
{
    return findIn(profiles_, id);
}

const Profile* ProfileSet::draftOf(std::string_view id) const
{
    return findIn(drafts_, id);
}

const Profile* ProfileSet::playable(std::string_view id) const
{
    if (const Profile* draft = draftOf(id)) {
        return draft;
    }
    return find(id);
}

const Profile& ProfileSet::defaultFor(ChipModel model) const
{
    if (model == ChipModel::Auto) {
        model = defaults_.unknown;
    }
    const std::string& id = model == ChipModel::Mos8580 ? defaults_.for8580 : defaults_.for6581;
    if (const Profile* profile = playable(id)) {
        return *profile;
    }
    for (const Profile& profile : profiles_) {
        if (profile.model == model) {
            return *playable(profile.id);
        }
    }
    if (!profiles_.empty()) {
        return *playable(profiles_.front().id);
    }
    // Only an empty() set being read gets here: the reSIDfp Default stands in.
    static const Profile fallback6581 = readyMadeProfile(readyMadeList()[0]);
    static const Profile fallback8580 = readyMadeProfile(readyMadeList()[1]);
    return model == ChipModel::Mos8580 ? fallback8580 : fallback6581;
}

bool ProfileSet::lastOfModel(std::string_view id) const
{
    const Profile* profile = find(id);
    if (profile == nullptr) {
        return false;
    }
    return std::ranges::count(profiles_, profile->model, &Profile::model) == 1;
}

std::string ProfileSet::add(Profile profile)
{
    normalize(profile);
    if (profile.id.empty() || find(profile.id) != nullptr) {
        profile.id = newProfileId();
    }
    profiles_.push_back(std::move(profile));
    return profiles_.back().id;
}

bool ProfileSet::setDraft(Profile draft)
{
    const Profile* saved = find(draft.id);
    if (saved == nullptr) {
        return false;
    }
    normalize(draft);
    renameBackToSaved(draft, *saved);
    const auto it = std::ranges::find(drafts_, draft.id, &Profile::id);
    // Back where it was saved, to float precision: no draft, and the saved values stay
    // exactly as they were.
    if (sameAsSaved(draft, *saved)) {
        if (it != drafts_.end()) {
            drafts_.erase(it);
        }
    } else if (it != drafts_.end()) {
        *it = std::move(draft);
    } else {
        drafts_.push_back(std::move(draft));
    }
    return true;
}

bool ProfileSet::saveDraft(std::string_view id)
{
    const auto draft = std::ranges::find(drafts_, id, &Profile::id);
    const auto saved = std::ranges::find(profiles_, id, &Profile::id);
    if (draft == drafts_.end() || saved == profiles_.end()) {
        return false;
    }
    if (draft->model != saved->model && lastOfModel(id)) {
        return false;
    }
    *saved = std::move(*draft);
    drafts_.erase(draft);
    return true;
}

std::string ProfileSet::saveDraftAs(std::string_view id, std::string name, bool takeDefaults)
{
    const Profile* source = playable(id);
    if (source == nullptr) {
        return {};
    }
    Profile copy = *source;
    copy.id = newProfileId();
    copy.name = std::move(name);
    normalize(copy);
    const std::string original(id);
    const auto at = std::ranges::find(profiles_, original, &Profile::id);
    const std::string newId = copy.id;
    profiles_.insert(at + 1, std::move(copy));
    std::erase_if(drafts_, [&](const Profile& p) { return p.id == original; });
    if (takeDefaults) {
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            if (std::string& chosen = defaultIdFor(defaults_, model); chosen == original) {
                chosen = newId;
            }
        }
    }
    return newId;
}

bool ProfileSet::revert(std::string_view id)
{
    return std::erase_if(drafts_, [id](const Profile& p) { return p.id == id; }) > 0;
}

bool ProfileSet::remove(std::string_view id)
{
    const auto it = std::ranges::find(profiles_, id, &Profile::id);
    if (it == profiles_.end() || lastOfModel(id)) {
        return false;
    }
    const std::string gone(id);
    const ChipModel model = it->model;
    profiles_.erase(it);
    std::erase_if(drafts_, [&](const Profile& p) { return p.id == gone; });
    const auto next = std::ranges::find(profiles_, model, &Profile::model);
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        if (std::string& chosen = defaultIdFor(defaults_, chip); chosen == gone) {
            chosen = next->id; // there is one: it wasn't the last of its model
        }
    }
    return true;
}

bool ProfileSet::setDefault(ChipModel model, std::string_view id)
{
    if (model == ChipModel::Auto || find(id) == nullptr) {
        return false;
    }
    defaultIdFor(defaults_, model) = id;
    return true;
}

bool ProfileSet::setPreferredClock(ClockMode clock)
{
    if (clock == ClockMode::Auto) {
        return false;
    }
    defaults_.clock = clock;
    return true;
}

bool ProfileSet::setUnknownDefault(ChipModel model)
{
    if (model == ChipModel::Auto) {
        return false;
    }
    defaults_.unknown = model;
    return true;
}

void ProfileSet::markSeeded(std::string_view id)
{
    if (std::ranges::find(seeded_, id) == seeded_.end()) {
        seeded_.emplace_back(id);
    }
}

RestorePlan planRestore(const ProfileSet& set)
{
    RestorePlan plan;
    for (const ReadyMade& entry : readyMadeList()) {
        if (set.find(entry.id) != nullptr) {
            continue;
        }
        Profile profile = readyMadeProfile(entry);
        const auto clash = std::ranges::find(set.profiles(), profile.name, &Profile::name);
        if (clash != set.profiles().end()) {
            plan.clashes.push_back({profile.id, clash->id});
        }
        plan.missing.push_back(std::move(profile));
    }
    return plan;
}

std::size_t restore(ProfileSet& set, const RestorePlan& plan, bool replaceClashes)
{
    std::size_t added = 0;
    for (const Profile& profile : plan.missing) {
        if (set.find(profile.id) != nullptr) {
            continue; // the set changed since the plan was made
        }
        const auto clash = std::ranges::find(plan.clashes, profile.id, &RestorePlan::Clash::readyMadeId);
        const bool clashes = clash != plan.clashes.end() && set.find(clash->existingId) != nullptr;
        if (clashes && !replaceClashes) {
            continue;
        }
        // Added first, so a replacement of the same model never trips "the last of a
        // model".
        set.add(profile);
        set.markSeeded(profile.id);
        ++added;
        if (!clashes) {
            continue;
        }
        const ProfileDefaults before = set.defaults();
        if (set.remove(clash->existingId)) {
            // Defaults that named the replaced profile follow it to its replacement.
            if (before.for6581 == clash->existingId) {
                set.setDefault(ChipModel::Mos6581, profile.id);
            }
            if (before.for8580 == clash->existingId) {
                set.setDefault(ChipModel::Mos8580, profile.id);
            }
        }
    }
    return added;
}

bool parseProfiles(std::string_view text, ProfilesRead& read)
{
    read = ProfilesRead{};
    std::string error;
    const json::Doc doc = json::parse(text, error);
    if (!doc) {
        read.notes.push_back("not valid JSON: " + error);
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        read.notes.push_back("not a JSON object");
        return false;
    }
    const json::Reader top(root, "", &read.notes);

    // A file without one is schema 1's: that version always wrote it, but a hand-made
    // file may not.
    int fileSchema = 1;
    if (const auto schema = top.integer("schema", 1, std::numeric_limits<int>::max())) {
        read.schema = static_cast<int>(*schema);
        fileSchema = read.schema;
        if (read.schema > profilesSchemaVersion) {
            read.notes.push_back("written by a newer flipSID (schema " +
                                 std::to_string(read.schema) + "); reading what this version "
                                 "knows, and keeping the rest");
        }
    } else if (top.get("schema") == nullptr) {
        read.notes.push_back("schema: missing; reading it as schema 1");
    }
    const bool schema1File = fileSchema < 2;
    read.converted = schema1File;

    ProfileSet set = ProfileSet::empty();
    // Each converted profile's legacy clock and stereo, by id, for the global settings.
    std::vector<std::pair<std::string, LegacyProfileMembers>> legacies;
    const auto readList = [&](std::string_view key, bool drafts) {
        yyjson_val* list = top.get(key);
        if (list == nullptr) {
            return;
        }
        if (!yyjson_is_arr(list)) {
            top.note(key, "expected an array");
            return;
        }
        std::size_t index = 0;
        yyjson_arr_iter iter = yyjson_arr_iter_with(list);
        while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
            const std::string path = std::string(key) + "[" + std::to_string(index++) + "]";
            if (!yyjson_is_obj(value)) {
                read.notes.push_back(path + ": expected an object");
                continue;
            }
            const json::Reader reader(value, path, &read.notes);
            Profile profile;
            LegacyProfileMembers legacy;
            readProfile(reader, profile, fileSchema, &legacy);
            if (legacy.converted) {
                read.converted = true;
                if (!legacy.dropped.empty() && !drafts) {
                    std::string line;
                    for (const std::string& dropped : legacy.dropped) {
                        line += (line.empty() ? "" : "; ") + dropped;
                    }
                    read.notes.push_back(path + ": " + inQuotes(profile.name) + " is now a " +
                                         std::string(engineName(profile.sound.engine())) +
                                         " profile for the " +
                                         std::string(modelKey(profile.model)) +
                                         "; its other settings were dropped (" + line + ")");
                }
            }
            if (drafts) {
                if (set.find(profile.id) == nullptr) {
                    reader.note("id", "no profile " + inQuotes(profile.id) + "; draft dropped");
                } else if (set.draftOf(profile.id) != nullptr) {
                    reader.note("id", "a second draft of " + inQuotes(profile.id) + "; dropped");
                } else {
                    set.setDraft(std::move(profile));
                }
                continue;
            }
            const std::string id = profile.id;
            if (set.add(std::move(profile)) != id) {
                reader.note("id", inQuotes(id) + " is taken; gave it a new one");
            }
            if (legacy.converted) {
                legacies.emplace_back(set.profiles().back().id, std::move(legacy));
            }
        }
    };
    readList("profiles", false);
    readList("drafts", true);

    const json::Reader defaults = top.object("defaults");
    std::optional<std::string> named6581 = defaults.string("6581");
    std::optional<std::string> named8580 = defaults.string("8580");

    // Seeding: the ready-made profiles a file should have.
    std::vector<std::string> seeded;
    if (yyjson_val* list = top.get("seeded"); yyjson_is_arr(list)) {
        yyjson_arr_iter iter = yyjson_arr_iter_with(list);
        while (yyjson_val* id = yyjson_arr_iter_next(&iter)) {
            if (yyjson_is_str(id)) {
                seeded.emplace_back(yyjson_get_str(id), yyjson_get_len(id));
            }
        }
    } else if (list != nullptr) {
        top.note("seeded", "expected an array");
    }
    // Kept even for the ones the user deleted (and a later version's): dropping an id here
    // would bring its profile back at the read after the next save.
    for (const std::string& id : seeded) {
        set.markSeeded(id);
    }
    {
        std::vector<Profile> before;
        for (const ReadyMade& entry : readyMadeList()) {
            if (set.find(entry.id) != nullptr) {
                set.markSeeded(entry.id);
                continue;
            }
            const bool deleted = std::ranges::find(seeded, entry.id) != seeded.end();
            const bool named = named6581 == entry.id || named8580 == entry.id;
            if (schema1File) {
                // The ready-made profiles go before the user's own.
                before.push_back(readyMadeProfile(entry));
            } else if (!deleted) {
                // A later version's: new to this file.
                set.add(readyMadeProfile(entry));
                read.notes.push_back("profiles: added the ready-made " +
                                     inQuotes(set.profiles().back().name));
            } else if (named) {
                // A flipSID before #241 skips the old built-ins' ids when it reads the file
                // and so drops them when it saves; the defaults still name them.
                set.add(readyMadeProfile(entry));
                read.notes.push_back("profiles: " + inQuotes(set.profiles().back().name) +
                                     " was missing but is a default; it's back");
            } else {
                continue; // the user deleted it
            }
            set.markSeeded(entry.id);
        }
        if (!before.empty()) {
            ProfileSet seededSet = ProfileSet::empty();
            for (Profile& profile : before) {
                seededSet.add(std::move(profile));
            }
            for (const Profile& profile : set.profiles()) {
                seededSet.add(profile);
            }
            for (const Profile& draft : set.drafts()) {
                seededSet.setDraft(draft);
            }
            for (const std::string& id : set.seeded()) {
                seededSet.markSeeded(id);
            }
            set = std::move(seededSet);
        }
        // Tunes of a model without a profile couldn't play at all.
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            if (std::ranges::find(set.profiles(), model, &Profile::model) != set.profiles().end()) {
                continue;
            }
            const ReadyMade& entry = readyMadeList()[model == ChipModel::Mos8580 ? 1 : 0];
            if (set.find(entry.id) == nullptr) {
                set.add(readyMadeProfile(entry));
                read.notes.push_back("profiles: no " + std::string(modelKey(model)) +
                                     " profile; added " + inQuotes(set.profiles().back().name));
            }
        }
    }

    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string_view key = modelKey(model);
        const auto& id = model == ChipModel::Mos8580 ? named8580 : named6581;
        if (id && !set.setDefault(model, *id)) {
            defaults.note(key, "no profile " + inQuotes(*id) + "; using " +
                                   inQuotes(set.defaultFor(model).name));
        }
    }
    if (const auto index = defaults.oneOf("unknown", modelKeys)) {
        set.setUnknownDefault(modelFromKeyIndex(*index));
    }
    if (const auto index = defaults.oneOf("clock", clockKeys)) {
        set.setPreferredClock(*index == 1 ? ClockMode::Ntsc : ClockMode::Pal);
    }

    // Schema 1's per-profile clock and stereo are global settings now: the default 6581
    // profile's, when any profile had one of its own.
    const bool anyLegacy = std::ranges::any_of(legacies, [](const auto& entry) {
        return entry.second.clock || entry.second.stereo;
    });
    if (anyLegacy) {
        LegacyProfileMembers chosen;
        for (const auto& [id, legacy] : legacies) {
            if (id == set.defaults().for6581) {
                chosen = legacy;
            }
        }
        read.clock = chosen.clock.value_or(ClockMode::Auto);
        read.stereo = chosen.stereo.value_or(true);
        const auto clockText = [](ClockMode clock) {
            return clock == ClockMode::Ntsc ? "NTSC" : clock == ClockMode::Pal ? "PAL" : "Auto";
        };
        for (const auto& [id, legacy] : legacies) {
            const Profile* profile = set.find(id);
            const std::string name = profile != nullptr ? inQuotes(profile->name) : inQuotes(id);
            if (legacy.clock.value_or(ClockMode::Auto) != *read.clock) {
                read.notes.push_back("profiles: " + name + " forced " +
                                     clockText(legacy.clock.value_or(ClockMode::Auto)) +
                                     "; the clock is a global setting now (" +
                                     clockText(*read.clock) + ")");
            }
            if (legacy.stereo.value_or(true) != *read.stereo) {
                read.notes.push_back("profiles: " + name + " mixed multi-SID tunes in " +
                                     (legacy.stereo.value_or(true) ? "stereo" : "mono") +
                                     "; that's a global setting now (" +
                                     (*read.stereo ? "stereo" : "mono") + ")");
            }
        }
    }
    read.profiles = std::move(set);
    return true;
}

std::string serializeProfiles(const ProfileSet& profiles, std::string_view preserve)
{
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return {};
    }
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);

    json::Doc old;
    if (!preserve.empty()) {
        std::string ignored;
        old = json::parse(preserve, ignored);
    }
    yyjson_val* oldRoot = old ? yyjson_doc_get_root(old.get()) : nullptr;
    int schema = profilesSchemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        // A newer version's file stays theirs, as settings.json does.
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }

    json::Writer top(doc.get(), root);
    top.integer("schema", schema);
    json::Writer defaults = top.object("defaults");
    defaults.string("6581", profiles.defaults().for6581);
    defaults.string("8580", profiles.defaults().for8580);
    defaults.string("unknown", modelKey(profiles.defaults().unknown));
    defaults.string("clock", clockKeys[profiles.defaults().clock == ClockMode::Ntsc ? 1 : 0]);
    yyjson_mut_val* seeded = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "seeded", seeded);
    for (const std::string& id : profiles.seeded()) {
        yyjson_mut_arr_add_strncpy(doc.get(), seeded, id.data(), id.size());
    }

    // Both lists are always written, even empty: arrays aren't merged, so a profile or a
    // draft removed here stays removed (an old "drafts" would otherwise come back).
    const auto writeList = [&](const char* key, const std::vector<Profile>& list) {
        yyjson_mut_val* array = yyjson_mut_arr(doc.get());
        yyjson_mut_obj_add_val(doc.get(), root, key, array);
        yyjson_val* oldList = yyjson_obj_get(oldRoot, key);
        for (const Profile& profile : list) {
            yyjson_mut_val* object = yyjson_mut_obj(doc.get());
            yyjson_mut_arr_append(array, object);
            json::Writer writer(doc.get(), object);
            writeProfile(writer, profile);
            // Only what this version doesn't know comes back from the old object: its known
            // members are what was written above, and another engine's or model's (a
            // schema-1 object's, or before an engine change) mustn't return.
            if (yyjson_mut_val* unknown =
                    detail::unknownMembers(doc.get(), objectWithId(oldList, profile.id),
                                           profile.sound.engine(), profile.model)) {
                detail::mergeMissing(doc.get(), object, unknown);
            }
        }
    };
    writeList("profiles", profiles.profiles());
    writeList("drafts", profiles.drafts());
    json::mergeMissing(doc.get(), root, oldRoot);
    return json::write(doc.get());
}

ProfileStore::ProfileStore(std::filesystem::path file) : path_(std::move(file)) {}

ProfilesRead ProfileStore::load(Status* status)
{
    ProfilesRead read;
    std::vector<std::string> notes;
    const Status result = json::loadFile(
        path_, maxFileBytes, "profiles",
        [&read](const std::string& text) { return parseProfiles(text, read); }, preserved_,
        notes);
    if (result != Status::Loaded) {
        read.profiles = ProfileSet{};
        read.converted = false;
        read.clock.reset();
        read.stereo.reset();
    }
    read.notes.insert(read.notes.end(), notes.begin(), notes.end());
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
    return read;
}

bool ProfileStore::save(const ProfileSet& profiles, std::string& error)
{
    if (saveRefused_) {
        error = "the profiles file couldn't be read at startup, so it isn't replaced";
        return false;
    }
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
    std::string text =
        serializeProfiles(profiles, onDisk.empty() ? std::string_view(preserved_) : onDisk);
    if (text.empty()) {
        error = "couldn't write the profiles as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    return true;
}

std::filesystem::path ProfileStore::backupPath() const
{
    std::filesystem::path backup = path_;
    backup += ".schema1";
    return backup;
}

bool ProfileStore::backupBeforeConvert(std::string& error)
{
    std::error_code ec;
    if (preserved_.empty() || std::filesystem::exists(backupPath(), ec)) {
        return true;
    }
    return fileio::writeFileAtomically(backupPath(), preserved_, error);
}

} // namespace flipsid
