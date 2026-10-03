// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/profiles/profile_store.h>

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace flipsid {
namespace {

// The preferred clock's spellings, Pal then Ntsc, as the engine settings write them.
constexpr std::array<std::string_view, 2> clockKeys{"pal", "ntsc"};

// A thousand profiles are well under 1 MB; anything this big isn't a profiles file.
constexpr std::uintmax_t maxFileBytes = 4 * 1024 * 1024;

std::string& defaultIdFor(ProfileDefaults& defaults, ChipModel model)
{
    return model == ChipModel::Mos8580 ? defaults.for8580 : defaults.for6581;
}

std::string_view builtInIdFor(ChipModel model)
{
    return model == ChipModel::Mos8580 ? builtIn8580Id : builtIn6581Id;
}

// The object in `profiles` (an array) whose id is `id`, if any.
yyjson_val* profileWithId(yyjson_val* profiles, std::string_view id)
{
    yyjson_arr_iter iter = yyjson_arr_iter_with(profiles);
    while (yyjson_val* profile = yyjson_arr_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_get(profile, "id");
        if (yyjson_is_str(value) &&
            std::string_view(yyjson_get_str(value), yyjson_get_len(value)) == id) {
            return profile;
        }
    }
    return nullptr;
}

} // namespace

ProfileSet::ProfileSet()
    : builtIns_{builtInProfile(ChipModel::Mos6581), builtInProfile(ChipModel::Mos8580)}
{
}

const Profile* ProfileSet::find(std::string_view id) const
{
    for (const Profile& profile : builtIns_) {
        if (profile.id == id) {
            return &profile;
        }
    }
    const auto it = std::ranges::find(user_, id, &Profile::id);
    return it != user_.end() ? &*it : nullptr;
}

const Profile& ProfileSet::defaultFor(ChipModel model) const
{
    if (model == ChipModel::Auto) {
        model = defaults_.unknown;
    }
    const std::string& id = model == ChipModel::Mos8580 ? defaults_.for8580 : defaults_.for6581;
    if (const Profile* profile = find(id)) {
        return *profile;
    }
    return model == ChipModel::Mos8580 ? builtIns_[1] : builtIns_[0];
}

std::string ProfileSet::add(Profile profile)
{
    normalize(profile);
    if (profile.id.empty() || find(profile.id) != nullptr) {
        profile.id = newProfileId();
    }
    user_.push_back(std::move(profile));
    return user_.back().id;
}

bool ProfileSet::update(Profile profile)
{
    const auto it = std::ranges::find(user_, profile.id, &Profile::id);
    if (it == user_.end()) {
        return false;
    }
    normalize(profile);
    *it = std::move(profile);
    return true;
}

bool ProfileSet::remove(std::string_view id)
{
    const auto it = std::ranges::find(user_, id, &Profile::id);
    if (it == user_.end()) {
        return false;
    }
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        std::string& chosen = defaultIdFor(defaults_, model);
        if (chosen == id) {
            chosen = builtInIdFor(model);
        }
    }
    user_.erase(it);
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

    if (const auto schema = top.integer("schema", 1, std::numeric_limits<int>::max())) {
        read.schema = static_cast<int>(*schema);
        if (read.schema > profilesSchemaVersion) {
            read.notes.push_back("written by a newer flipSID (schema " +
                                 std::to_string(read.schema) + "); reading what this version "
                                 "knows, and keeping the rest");
        }
    } else if (top.get("schema") == nullptr) {
        read.notes.push_back("schema: missing; reading it as schema " +
                             std::to_string(profilesSchemaVersion));
    }

    ProfileSet& set = read.profiles;
    if (yyjson_val* profiles = top.get("profiles"); profiles != nullptr) {
        if (!yyjson_is_arr(profiles)) {
            top.note("profiles", "expected an array");
        } else {
            std::size_t index = 0;
            yyjson_arr_iter iter = yyjson_arr_iter_with(profiles);
            while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
                const std::string path = "profiles[" + std::to_string(index++) + "]";
                if (!yyjson_is_obj(value)) {
                    read.notes.push_back(path + ": expected an object");
                    continue;
                }
                const json::Reader reader(value, path, &read.notes);
                Profile profile;
                readProfile(reader, profile);
                if (isBuiltIn(profile.id)) {
                    // The built-ins come from this version of flipSID, not the file.
                    reader.note("id", "a built-in profile's; skipped");
                    continue;
                }
                const std::string id = profile.id;
                if (set.add(std::move(profile)) != id) {
                    reader.note("id", "\"" + id + "\" is taken; gave it a new one");
                }
            }
        }
    }

    const json::Reader defaults = top.object("defaults");
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string_view key = modelKey(model);
        if (const auto id = defaults.string(key); id && !set.setDefault(model, *id)) {
            defaults.note(key, "no profile \"" + *id + "\"; using the built-in");
        }
    }
    if (const auto index = defaults.oneOf("unknown", modelKeys)) {
        set.setUnknownDefault(modelFromKeyIndex(*index));
    }
    if (const auto index = defaults.oneOf("clock", clockKeys)) {
        set.setPreferredClock(*index == 1 ? ClockMode::Ntsc : ClockMode::Pal);
    }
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

    yyjson_mut_val* list = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "profiles", list);
    yyjson_val* oldList = yyjson_obj_get(oldRoot, "profiles");
    for (const Profile& profile : profiles.userProfiles()) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        yyjson_mut_arr_append(list, object);
        json::Writer writer(doc.get(), object);
        writeProfile(writer, profile);
        json::mergeMissing(doc.get(), object, profileWithId(oldList, profile.id));
    }
    // The list itself is ours: arrays aren't merged, so a profile removed here stays
    // removed.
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

} // namespace flipsid
