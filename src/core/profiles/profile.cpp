// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/profiles/profile.h>

#include "sound_json.h"

#include <flipsid/settings/json.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <utility>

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
    detail::writeSoundMembers(engine, profile.sound, profile.model);
    if (!profile.extra.empty()) {
        std::string error;
        const json::Doc extra = json::parse(profile.extra, error);
        json::mergeMissing(writer.doc(), writer.value(),
                           extra ? yyjson_doc_get_root(extra.get()) : nullptr);
    }
}

} // namespace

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
    if (profile.model == ChipModel::Auto) {
        profile.model = ChipModel::Mos6581;
    }
    keepOnlyModel(profile.sound, profile.model);
    profile.gainDb =
        std::isfinite(profile.gainDb) ? std::clamp(profile.gainDb, -maxGainDb, maxGainDb) : 0.0;
    if (!profile.extra.empty()) {
        // A file's unknown members nested in the old engine's or model's object would be
        // written back and hashed, then dropped by the next read: the hash would change
        // without an edit.
        std::string error;
        const json::Doc extra = json::parse(profile.extra, error);
        const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
        if (extra && doc && yyjson_is_obj(yyjson_doc_get_root(extra.get()))) {
            yyjson_mut_val* object =
                yyjson_val_mut_copy(doc.get(), yyjson_doc_get_root(extra.get()));
            detail::dropForeignMembers(doc.get(), object, profile.sound.engine(), profile.model);
            profile.extra = yyjson_mut_obj_size(object) > 0
                                ? json::writeCompact(json::sortedCopy(doc.get(), object))
                                : std::string{};
        }
    }
}

EngineSettings engineSettings(const Profile& profile, ClockMode clock, bool stereo, bool dualSid)
{
    EngineSettings settings;
    settings.sound = profile.sound;
    settings.chip = profile.model == ChipModel::Mos8580 ? ChipModel::Mos8580 : ChipModel::Mos6581;
    settings.clock = clock;
    settings.stereo = stereo;
    settings.dualSid = dualSid;
    return settings;
}

void changeModel(Profile& profile, ChipModel model)
{
    if (model == ChipModel::Auto || model == profile.model) {
        return;
    }
    // The new model's half may hold anything a hand-made Profile put there: Default it is.
    keepOnlyModel(profile.sound, profile.model);
    profile.model = model;
    normalize(profile);
}

void restoreSavedValues(Profile& draft, const Profile& saved)
{
    if (draft.model == saved.model && draft.sound.engine() == saved.sound.engine()) {
        draft.sound.values = saved.sound.values;
    }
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
    for (const char* key : {"preset6581", "preset8580", "lankilaPreset6581", "lankilaPreset8580",
                            "gruePreset6581", "gruePreset8580"}) {
        yyjson_mut_obj_remove_key(engine, key);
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

bool readProfile(const json::Reader& reader, Profile& profile, int fileSchema,
                 LegacyProfileMembers* legacy)
{
    if (!reader.valid()) {
        return false;
    }
    profile = Profile{};
    int schema = fileSchema;
    if (const auto own = reader.integer("schema", 1, std::numeric_limits<int>::max())) {
        schema = static_cast<int>(*own);
    }
    if (schema > Profile::schemaVersion) {
        reader.note("schema", "written by a newer flipSID (schema " + std::to_string(schema) +
                                  "); reading what this version knows");
    }
    const bool schema1 = schema < 2;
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
    const json::Reader engine = reader.object("engine");
    if (const auto modelIndex = reader.oneOf("model", modelKeys)) {
        profile.model = modelFromKeyIndex(*modelIndex);
    } else if (schema1) {
        // A schema-1 file without a model (written by hand): its engine's chip is the one.
        constexpr std::array<std::string_view, 3> chipKeys{"auto", "6581", "8580"};
        if (const auto chip = engine.oneOf("chip", chipKeys); chip && *chip == 2) {
            profile.model = ChipModel::Mos8580;
        }
    }
    if (const auto gain = reader.number("gainDb", -maxGainDb, maxGainDb)) {
        profile.gainDb = *gain;
    }

    LegacyProfileMembers found;
    found.converted = schema1;
    detail::readSoundMembers(engine, profile.model, profile.sound, schema1, &found.dropped);
    if (schema1) {
        if (const auto clock = engine.oneOf("clock", detail::clockKeys); clock && *clock != 0) {
            found.clock = static_cast<ClockMode>(*clock);
        }
        if (const auto stereo = engine.boolean("stereo"); stereo && !*stereo) {
            found.stereo = false;
        }
    }
    if (std::string why; !isValid(profile.sound, &why)) {
        // Every member was range-checked, so this would be a combination.
        reader.note("engine", why + "; using the engine's defaults");
        profile.sound = defaultSound(profile.sound.engine());
    }
    normalize(profile);

    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (doc) {
        if (yyjson_mut_val* extra = detail::unknownMembers(doc.get(), reader.value(),
                                                           profile.sound.engine(), profile.model)) {
            profile.extra = json::writeCompact(json::sortedCopy(doc.get(), extra));
        }
    }
    if (legacy != nullptr) {
        *legacy = std::move(found);
    }
    return true;
}

} // namespace flipsid
