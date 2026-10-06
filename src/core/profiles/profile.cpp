// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/profiles/profile.h>

#include <flipsid/settings/json.h>
#include <flipsid/settings/settings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <random>

namespace flipsid {
namespace {

// FNV-1a, 64 bits: not for security, only to tell whether two profiles' settings differ.
std::uint64_t fnv1a64(std::string_view data)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const char c : data) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    return hash;
}

// The members that make the sound, in a fixed order, then the extra ones.
void writeSound(json::Writer& writer, const Profile& profile)
{
    writer.string("model", modelKey(profile.model));
    writer.number("gainDb", std::isfinite(profile.gainDb) ? profile.gainDb : 0.0);
    json::Writer engine = writer.object("engine");
    writeEngineSettings(engine, profile.engine);
    if (!profile.extra.empty()) {
        std::string error;
        const json::Doc extra = json::parse(profile.extra, error);
        json::mergeMissing(writer.doc(), writer.value(),
                           extra ? yyjson_doc_get_root(extra.get()) : nullptr);
    }
}

// The members a profile has in this version, all of them: what readProfile() knows.
yyjson_mut_val* knownMembers(yyjson_mut_doc* doc)
{
    yyjson_mut_val* object = yyjson_mut_obj(doc);
    json::Writer writer(doc, object);
    writeProfile(writer, Profile{});
    return object;
}

// Removes the members of engine[key] that this version knows (as writeEngineSettings()
// writes them), and the object itself when nothing else is left in it: an unknown member
// a newer version put there still counts in the hash.
void removeKnownObject(yyjson_mut_doc* doc, yyjson_mut_val* engine, const char* key)
{
    yyjson_mut_val* object = yyjson_mut_obj_get(engine, key);
    if (!yyjson_mut_is_obj(object)) {
        return;
    }
    yyjson_mut_val* known = yyjson_mut_obj(doc);
    json::Writer writer(doc, known);
    writeEngineSettings(writer, EngineSettings{});
    yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(yyjson_mut_obj_get(known, key));
    while (yyjson_mut_val* name = yyjson_mut_obj_iter_next(&iter)) {
        yyjson_mut_obj_remove_keyn(object, yyjson_mut_get_str(name), yyjson_mut_get_len(name));
    }
    if (yyjson_mut_obj_size(object) == 0) {
        yyjson_mut_obj_remove_key(engine, key);
    }
}

} // namespace

bool isBuiltIn(std::string_view id)
{
    return id == builtIn6581Id || id == builtIn8580Id;
}

Profile builtInProfile(ChipModel model)
{
    Profile profile;
    if (model == ChipModel::Mos8580) {
        profile.id = builtIn8580Id;
        profile.name = "Default 8580";
        profile.model = ChipModel::Mos8580;
    } else {
        profile.id = builtIn6581Id;
        profile.name = "Default 6581";
        profile.model = ChipModel::Mos6581;
    }
    normalize(profile);
    return profile;
}

std::string newProfileId()
{
    // random_device alone: a UUID is made rarely (when the user adds a profile), and it
    // needs no state between calls.
    std::random_device device;
    std::array<std::uint8_t, 16> bytes{};
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
        const std::uint32_t value = device();
        for (std::size_t j = 0; j < 4; ++j) {
            bytes[i + j] = static_cast<std::uint8_t>(value >> (8 * j));
        }
    }
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0f) | 0x40); // version 4
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3f) | 0x80); // RFC 4122 variant

    std::string id;
    id.reserve(36);
    constexpr std::string_view hex = "0123456789abcdef";
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            id += '-';
        }
        id += hex[bytes[i] >> 4];
        id += hex[bytes[i] & 0x0f];
    }
    return id;
}

void normalize(Profile& profile)
{
    profile.engine.sampleRate = EngineSettings{}.sampleRate;
    if (profile.model == ChipModel::Auto) {
        profile.model = ChipModel::Mos6581;
    }
    profile.engine.chip = profile.model;
    profile.gainDb =
        std::isfinite(profile.gainDb) ? std::clamp(profile.gainDb, -maxGainDb, maxGainDb) : 0.0;
}

std::string profileHash(const Profile& original)
{
    Profile profile = original;
    normalize(profile);
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return {};
    }
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);
    json::Writer writer(doc.get(), root);
    writeSound(writer, profile);
    // A preset only names the values next to it.
    yyjson_mut_val* engine = yyjson_mut_obj_get(root, "engine");
    yyjson_mut_obj_remove_key(engine, "preset6581");
    yyjson_mut_obj_remove_key(engine, "preset8580");
    yyjson_mut_obj_remove_key(engine, "lankilaPreset6581");
    yyjson_mut_obj_remove_key(engine, "lankilaPreset8580");
    // Lankila's values came after the hash did: at their defaults they're left out, so a
    // profile from before them keeps its hash (and whatever is keyed by it). An older
    // version reading a newer profile hashes them as unknown members, but only hashes made
    // by the same version are ever compared. Unknown members inside them stay.
    const EngineSettings defaults;
    if (profile.engine.lankila6581 == defaults.lankila6581) {
        removeKnownObject(doc.get(), engine, "lankila6581");
    }
    if (profile.engine.lankila8580 == defaults.lankila8580) {
        removeKnownObject(doc.get(), engine, "lankila8580");
    }

    // Canonical: the known members' order is fixed, but the extra ones are as a file had
    // them, and another program may write the known ones in any order too.
    const std::string text = json::writeCompact(json::sortedCopy(doc.get(), root));
    if (text.empty()) {
        return {};
    }
    const std::uint64_t hash = fnv1a64(text);

    std::array<char, 17> digits{};
    std::snprintf(digits.data(), digits.size(), "%016llx", static_cast<unsigned long long>(hash));
    return "fnv1a64:" + std::string(digits.data());
}

void writeProfile(json::Writer& writer, const Profile& original)
{
    Profile profile = original;
    normalize(profile);
    writer.string("id", profile.id);
    writer.string("name", profile.name);
    writer.integer("schema", Profile::schemaVersion);
    writer.string("hash", profileHash(profile));
    writeSound(writer, profile);
}

bool readProfile(const json::Reader& reader, Profile& profile)
{
    if (!reader.valid()) {
        return false;
    }
    profile = Profile{};
    if (const auto schema = reader.integer("schema", 1, std::numeric_limits<int>::max());
        schema && *schema > Profile::schemaVersion) {
        reader.note("schema", "written by a newer flipSID (schema " + std::to_string(*schema) +
                                  "); reading what this version knows");
    }
    if (const auto id = reader.string("id"); id && !id->empty()) {
        profile.id = *id;
    } else {
        profile.id = newProfileId();
        reader.note("id", "missing; gave it " + profile.id);
    }
    if (const auto name = reader.string("name"); name && !name->empty()) {
        profile.name = *name;
    } else {
        profile.name = "Untitled";
        reader.note("name", "missing; calling it \"Untitled\"");
    }
    const auto modelIndex = reader.oneOf("model", modelKeys);
    if (modelIndex) {
        profile.model = modelFromKeyIndex(*modelIndex);
    }
    if (const auto gain = reader.number("gainDb", -maxGainDb, maxGainDb)) {
        profile.gainDb = *gain;
    }
    const json::Reader engine = reader.object("engine");
    readEngineSettings(engine, profile.engine);
    if (std::string why; !isValid(profile.engine, &why)) {
        // Every member was range-checked, so this would be a combination.
        reader.note("engine", why + "; using the defaults");
        profile.engine = EngineSettings{};
    }
    if (profile.engine.chip != ChipModel::Auto && profile.engine.chip != profile.model) {
        if (modelIndex) {
            engine.note("chip", "not the profile's model; the model decides");
        } else {
            // A file without a model (written by hand): its engine's chip is the one.
            profile.model = profile.engine.chip;
        }
    }
    normalize(profile);

    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (doc) {
        yyjson_mut_val* known = knownMembers(doc.get());
        if (yyjson_mut_val* extra = json::missingMembers(doc.get(), reader.value(), known)) {
            profile.extra = json::writeCompact(json::sortedCopy(doc.get(), extra));
        }
    }
    return true;
}

} // namespace flipsid
