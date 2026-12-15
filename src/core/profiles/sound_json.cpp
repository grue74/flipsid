// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "sound_json.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <type_traits>
#include <utility>
#include <variant>

namespace flipsid::detail {
namespace {

constexpr std::array<std::string_view, 2> samplingKeys{"interpolate", "resample"};
constexpr std::array<std::string_view, 3> waveformKeys{"average", "weak", "strong"};
constexpr std::array<ChipModel, 2> bothModels{ChipModel::Mos6581, ChipModel::Mos8580};
constexpr std::array<Engine, 4> allEngines{Engine::ReSidFp, Engine::ReSid, Engine::Lankila,
                                           Engine::Grue};
// Schema 1's engine members that aren't a profile's any more: the profile's model decides
// the chip, and the clock and the stereo mix are the app's settings (DESIGN §4.2).
constexpr std::array<std::string_view, 3> legacyKeys{"chip", "clock", "stereo"};

// A model's member names; schema 1 had both models' side by side.
struct ModelKeys {
    const char* preset;
    const char* curve;
    const char* waveforms;
    const char* bias;
    const char* lankilaPreset;
    const char* lankila;
    const char* gruePreset;
    const char* grue;
};
constexpr ModelKeys keys6581{"preset6581",   "filter6581Curve",   "combinedWaveforms6581",
                             "residBias6581", "lankilaPreset6581", "lankila6581",
                             "gruePreset6581", "grue6581"};
constexpr ModelKeys keys8580{"preset8580",   "filter8580Curve",   "combinedWaveforms8580",
                             "residBias8580", "lankilaPreset8580", "lankila8580",
                             "gruePreset8580", "grue8580"};

const ModelKeys& keysOf(ChipModel model)
{
    return model == ChipModel::Mos8580 ? keys8580 : keys6581;
}

// The models a profile of `model` has values for: its own, or both for Auto.
std::vector<ChipModel> modelsOf(ChipModel model)
{
    if (model == ChipModel::Auto) {
        return {bothModels.begin(), bothModels.end()};
    }
    return {model};
}

template <typename Enum, std::size_t N>
std::string_view nameOf(const std::array<std::string_view, N>& names, Enum value)
{
    const auto index = static_cast<std::size_t>(value);
    return index < N ? names[index] : names[0];
}

template <typename Enum, std::size_t N>
void readEnum(const json::Reader& reader, std::string_view key,
              const std::array<std::string_view, N>& names, Enum& value)
{
    if (const auto index = reader.oneOf(key, names)) {
        value = static_cast<Enum>(*index);
    }
}

double finiteOr(double value, double fallback)
{
    return std::isfinite(value) ? value : fallback;
}

// Preset keys are matched ignoring case (preset6581FromKey(), lankilaPresetFromKey()), so
// "custom" is too.
bool isCustomKey(std::string_view key)
{
    return std::ranges::equal(key, std::string_view("custom"), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    });
}

std::string_view soascKey(Preset6581 preset)
{
    const ChipPreset* p = chipPreset(preset);
    return p != nullptr ? p->key : "custom";
}

std::string_view soascKey(Preset8580 preset)
{
    const ChipPreset* p = chipPreset(preset);
    return p != nullptr ? p->key : "custom";
}

// --- writing --------------------------------------------------------------------------

void writeHalf(json::Writer& writer, const ReSidFpSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    const bool is8580 = model == ChipModel::Mos8580;
    writer.string(k.preset, is8580 ? soascKey(values.preset8580) : soascKey(values.preset6581));
    const ReSidFpChip& chip = chipValues(values, model);
    writer.number(k.curve, finiteOr(chip.filterCurve, ReSidFpChip{}.filterCurve));
    writer.string(k.waveforms, nameOf(waveformKeys, chip.combinedWaveforms));
}

// reSIDfp's experimental values, after the halves: offset6581 only where there's a 6581.
void writeEngineValues(json::Writer& writer, const ReSidFpSettings& values, ChipModel model)
{
    const ReSidFpExperimental& x = values.experimental;
    const ReSidFpExperimental d;
    writer.number("dacLeakage", finiteOr(x.dacLeakage, d.dacLeakage));
    if (model != ChipModel::Mos8580) {
        writer.number("offset6581", finiteOr(x.offset6581, d.offset6581));
    }
    writer.number("dcbRes", finiteOr(x.dcbRes, d.dcbRes));
}

void writeEngineValues(json::Writer&, const ReSidSettings&, ChipModel) {}
void writeEngineValues(json::Writer&, const LankilaSettings&, ChipModel) {}
void writeEngineValues(json::Writer&, const GrueSettings&, ChipModel) {}

void writeHalf(json::Writer& writer, const ReSidSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    const bool is8580 = model == ChipModel::Mos8580;
    writer.string(k.preset, is8580 ? soascKey(values.preset8580) : soascKey(values.preset6581));
    writer.number(k.bias, finiteOr(chipValues(values, model).bias, 0.0));
}

void writeHalf(json::Writer& writer, const LankilaSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    if (model == ChipModel::Mos8580) {
        writer.string(k.lankilaPreset, lankilaPresetKey(model, values.preset8580));
        const Lankila8580 d;
        json::Writer object = writer.object(k.lankila);
        object.number("k", finiteOr(values.mos8580.k, d.k));
        object.number("b", finiteOr(values.mos8580.b, d.b));
        return;
    }
    writer.string(k.lankilaPreset, lankilaPresetKey(model, values.preset6581));
    const Lankila6581& v = values.mos6581;
    const Lankila6581 d;
    json::Writer object = writer.object(k.lankila);
    object.number("attenuation", finiteOr(v.attenuation, d.attenuation));
    object.number("distortionNonlinearity",
                  finiteOr(v.distortionNonlinearity, d.distortionNonlinearity));
    object.number("voiceNonlinearity", finiteOr(v.voiceNonlinearity, d.voiceNonlinearity));
    object.number("baseResistance", finiteOr(v.baseResistance, d.baseResistance));
    object.number("offset", finiteOr(v.offset, d.offset));
    object.number("steepness", finiteOr(v.steepness, d.steepness));
    object.number("minimumFetResistance",
                  finiteOr(v.minimumFetResistance, d.minimumFetResistance));
}

// All of a model's values, the defaults too: a profile carries its whole sound
// (DESIGN §4.2), and VICE's chip profiles change most of them.
void writeHalf(json::Writer& writer, const GrueSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    if (model == ChipModel::Mos8580) {
        writer.string(k.gruePreset, gruePresetKey(model, values.preset8580));
        json::Writer object = writer.object(k.grue);
        for (const GrueField8580& field : grueFields8580()) {
            object.integer(field.key, values.mos8580.*(field.value));
        }
        return;
    }
    writer.string(k.gruePreset, gruePresetKey(model, values.preset6581));
    json::Writer object = writer.object(k.grue);
    for (const GrueField& field : grueFields6581()) {
        object.integer(field.key, values.mos6581.*(field.value));
    }
}

// --- reading --------------------------------------------------------------------------

template <typename Preset>
void readSoascPreset(const json::Reader& reader, const char* key, Preset& preset)
{
    const auto name = reader.string(key);
    if (!name) {
        return;
    }
    std::optional<Preset> found;
    if constexpr (std::is_same_v<Preset, Preset6581>) {
        found = preset6581FromKey(*name);
    } else {
        found = preset8580FromKey(*name);
    }
    if (isCustomKey(*name)) {
        preset = Preset::Custom;
    } else if (found) {
        preset = *found;
    } else {
        reader.note(key, "unknown preset \"" + *name + "\"");
    }
}

const ReSidFpChip& presetHalf(const ChipPreset& preset, const ReSidFpChip&)
{
    return preset.values.residFp;
}

const ReSidChip& presetHalf(const ChipPreset& preset, const ReSidChip&)
{
    return preset.values.resid;
}

// A preset's name only means something while the values are its values: a file edited by
// hand (or by a version with other preset values) makes it Custom. Only this engine's
// values count: the other engine's half of a SOASC preset isn't the profile's.
template <typename Preset, typename Chip>
void checkSoascPreset(const json::Reader& reader, const char* key, Preset& preset,
                      const Chip& values)
{
    const ChipPreset* p = chipPreset(preset);
    if (p != nullptr && values != presetHalf(*p, values)) {
        reader.note(key, "the values aren't the preset's any more; it's Custom now");
        preset = Preset::Custom;
    }
}

void readHalf(const json::Reader& reader, ReSidFpSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    if (model == ChipModel::Mos8580) {
        readSoascPreset(reader, k.preset, values.preset8580);
        applyPreset(values, values.preset8580);
    } else {
        readSoascPreset(reader, k.preset, values.preset6581);
        applyPreset(values, values.preset6581);
    }
    ReSidFpChip& chip = model == ChipModel::Mos8580 ? values.mos8580 : values.mos6581;
    if (const auto value = reader.number(k.curve, 0.0, 1.0)) {
        chip.filterCurve = *value;
    }
    readEnum(reader, k.waveforms, waveformKeys, chip.combinedWaveforms);
    if (model == ChipModel::Mos8580) {
        checkSoascPreset(reader, k.preset, values.preset8580, chip);
    } else {
        checkSoascPreset(reader, k.preset, values.preset6581, chip);
    }
}

void readHalf(const json::Reader& reader, ReSidSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    const bool is8580 = model == ChipModel::Mos8580;
    if (is8580) {
        readSoascPreset(reader, k.preset, values.preset8580);
        applyPreset(values, values.preset8580);
    } else {
        readSoascPreset(reader, k.preset, values.preset6581);
        applyPreset(values, values.preset6581);
    }
    ReSidChip& chip = is8580 ? values.mos8580 : values.mos6581;
    const double range = is8580 ? maxResidBias8580 : maxResidBias6581;
    if (const auto value = reader.number(k.bias, -range, range)) {
        chip.bias = *value;
    }
    if (is8580) {
        checkSoascPreset(reader, k.preset, values.preset8580, chip);
    } else {
        checkSoascPreset(reader, k.preset, values.preset6581, chip);
    }
}

void readRanged(const json::Reader& reader, std::string_view key, const ValueRange& range,
                double& value)
{
    if (const auto number = reader.number(key, range.min, range.max)) {
        value = *number;
    }
}

void readHalf(const json::Reader& reader, LankilaSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    const bool is8580 = model == ChipModel::Mos8580;
    LankilaPreset& preset = is8580 ? values.preset8580 : values.preset6581;
    // A preset named alone brings its values; an unknown one is noted and becomes Default.
    if (const auto name = reader.string(k.lankilaPreset)) {
        if (isCustomKey(*name)) {
            preset = LankilaPreset::Custom;
        } else if (const auto found = lankilaPresetFromKey(model, *name)) {
            preset = *found;
        } else {
            reader.note(k.lankilaPreset, "unknown preset \"" + *name + "\"; using Default");
            preset = LankilaPreset::Default;
        }
    }
    applyLankilaPreset(values, model, preset);
    const json::Reader object = reader.object(k.lankila);
    if (is8580) {
        readRanged(object, "k", lankilaRanges8580.k, values.mos8580.k);
        readRanged(object, "b", lankilaRanges8580.b, values.mos8580.b);
        const LankilaPreset8580Info* p = lankilaPreset8580(preset);
        if (p != nullptr && values.mos8580 != p->values) {
            reader.note(k.lankilaPreset, "the values aren't the preset's any more; it's Custom now");
            preset = LankilaPreset::Custom;
        }
        return;
    }
    const LankilaRanges6581& r = lankilaRanges6581;
    Lankila6581& v = values.mos6581;
    readRanged(object, "attenuation", r.attenuation, v.attenuation);
    readRanged(object, "distortionNonlinearity", r.distortionNonlinearity,
               v.distortionNonlinearity);
    readRanged(object, "voiceNonlinearity", r.voiceNonlinearity, v.voiceNonlinearity);
    readRanged(object, "baseResistance", r.baseResistance, v.baseResistance);
    readRanged(object, "offset", r.offset, v.offset);
    readRanged(object, "steepness", r.steepness, v.steepness);
    readRanged(object, "minimumFetResistance", r.minimumFetResistance, v.minimumFetResistance);
    const LankilaPreset6581Info* p = lankilaPreset6581(preset);
    if (p != nullptr && v != p->values) {
        reader.note(k.lankilaPreset, "the values aren't the preset's any more; it's Custom now");
        preset = LankilaPreset::Custom;
    }
}

void readHalf(const json::Reader& reader, GrueSettings& values, ChipModel model)
{
    const ModelKeys& k = keysOf(model);
    const bool is8580 = model == ChipModel::Mos8580;
    GruePreset& preset = is8580 ? values.preset8580 : values.preset6581;
    // As Lankila's: a preset named alone brings its values; an unknown one becomes Default.
    if (const auto name = reader.string(k.gruePreset)) {
        if (isCustomKey(*name)) {
            preset = GruePreset::Custom;
        } else if (const auto found = gruePresetFromKey(model, *name)) {
            preset = *found;
        } else {
            reader.note(k.gruePreset, "unknown preset \"" + *name + "\"; using Default");
            preset = GruePreset::Default;
        }
    }
    applyGruePreset(values, model, preset);
    const json::Reader object = reader.object(k.grue);
    const auto readInt = [&object](std::string_view key, int min, int max, int& value) {
        if (const auto number = object.integer(key, min, max)) {
            value = static_cast<int>(*number);
        }
    };
    if (is8580) {
        for (const GrueField8580& field : grueFields8580()) {
            readInt(field.key, field.min, field.max, values.mos8580.*(field.value));
        }
        const GruePresetInfo* p8580 = gruePreset(model, preset);
        if (p8580 != nullptr && values.mos8580 != p8580->values8580) {
            reader.note(k.gruePreset, "the values aren't the preset's any more; it's Custom now");
            preset = GruePreset::Custom;
        }
        return;
    }
    for (const GrueField& field : grueFields6581()) {
        readInt(field.key, field.min, field.max, values.mos6581.*(field.value));
    }
    const GruePresetInfo* p = gruePreset(model, preset);
    if (p != nullptr && values.mos6581 != p->values) {
        reader.note(k.gruePreset, "the values aren't the preset's any more; it's Custom now");
        preset = GruePreset::Custom;
    }
}

// The engine's members of a `model` sound (no engine member, no notes about others).
void readMembers(const json::Reader& reader, ChipModel model, SidSound& sound)
{
    readEnum(reader, "sampling", samplingKeys, sound.sampling);
    if (const auto value = reader.boolean("filter")) {
        sound.filter = *value;
    }
    if (model != ChipModel::Mos6581) {
        if (const auto value = reader.boolean("digiBoost")) {
            sound.digiBoost = *value;
        }
    }
    if (auto* resid = std::get_if<ReSidSettings>(&sound.values)) {
        if (const auto value = reader.boolean("fastSampling")) {
            resid->fastSampling = *value;
        }
        if (const auto value = reader.boolean("dither")) {
            resid->dither = *value;
        }
        readRanged(reader, "residPassband", residPassbandRange, resid->passband);
        readRanged(reader, "residGain", residGainRange, resid->resamplerGain);
        // Missing (an older file): on, as reSID always had it.
        if (const auto value = reader.boolean("residExternalFilter")) {
            resid->externalFilter = *value;
        }
    }
    for (const ChipModel half : modelsOf(model)) {
        std::visit([&](auto& values) { readHalf(reader, values, half); }, sound.values);
    }
    // Not in any preset, so read after them; missing (schema 1, an older file): libresidfp's
    // defaults.
    if (auto* fp = std::get_if<ReSidFpSettings>(&sound.values)) {
        ReSidFpExperimental& x = fp->experimental;
        readRanged(reader, "dacLeakage", residFpExperimentalRange, x.dacLeakage);
        if (model != ChipModel::Mos8580) {
            readRanged(reader, "offset6581", residFpExperimentalRange, x.offset6581);
        }
        readRanged(reader, "dcbRes", residFpExperimentalRange, x.dcbRes);
    }
}

// The members writeSoundMembers() writes for an engine and model, in `doc`.
yyjson_mut_val* membersOf(yyjson_mut_doc* doc, Engine engine, ChipModel model)
{
    yyjson_mut_val* object = yyjson_mut_obj(doc);
    json::Writer writer(doc, object);
    writeSoundMembers(writer, defaultSound(engine), model);
    return object;
}

bool hasKey(yyjson_mut_val* object, std::string_view key)
{
    return yyjson_mut_obj_getn(object, key.data(), key.size()) != nullptr;
}

std::string modelName(ChipModel model)
{
    return model == ChipModel::Mos8580 ? "8580" : "6581";
}

// The half of a `model` sound that `engine` has, as a schema-1 object holds it, when its
// values aren't the engine's Default: its preset's name, or nullopt.
std::optional<std::string> nonDefaultHalf(const json::Reader& engineObject, Engine engine,
                                          ChipModel model)
{
    // Silently: the conversion reports what it drops in one line, not member by member.
    const json::Reader quiet(engineObject.value(), {}, nullptr);
    SidSound sound = defaultSound(engine);
    readMembers(quiet, model, sound);
    SidSound defaults = defaultSound(engine);
    // The values decide: a Custom name over the default values (schema 1 shared a SOASC
    // preset's name between reSIDfp and reSID) loses nothing.
    const bool same = std::visit(
        [&](const auto& values) {
            using Values = std::decay_t<decltype(values)>;
            const Values& d = std::get<Values>(defaults.values);
            return model == ChipModel::Mos8580 ? values.mos8580 == d.mos8580
                                               : values.mos6581 == d.mos6581;
        },
        sound.values);
    if (same) {
        return std::nullopt;
    }
    return std::string(presetName(sound, model));
}

// What a schema-1 profile of `engine` and `model` loses: the other engines' and the other
// model's values that aren't their defaults.
void describeDropped(const json::Reader& reader, Engine own, ChipModel model,
                     std::vector<std::string>& dropped)
{
    for (const ChipModel half : bothModels) {
        std::array<std::optional<std::string>, allEngines.size()> names{};
        for (const Engine engine : allEngines) {
            if (engine == own && half == model) {
                continue;
            }
            names[static_cast<std::size_t>(engine)] = nonDefaultHalf(reader, engine, half);
        }
        auto& residFp = names[static_cast<std::size_t>(Engine::ReSidFp)];
        auto& resid = names[static_cast<std::size_t>(Engine::ReSid)];
        // Schema 1 had one SOASC preset for both engines: named once. When it's the
        // profile's own model, the profile keeps it in its own engine.
        if (residFp && resid && *residFp == *resid && *residFp != "Custom") {
            const bool kept = half == model && (own == Engine::ReSidFp || own == Engine::ReSid);
            if (!kept) {
                dropped.push_back("reSIDfp/reSID " + modelName(half) + ": " + *residFp);
            }
            residFp.reset();
            resid.reset();
        }
        for (const Engine engine : allEngines) {
            if (const auto& name = names[static_cast<std::size_t>(engine)]) {
                dropped.push_back(std::string(engineName(engine)) + " " + modelName(half) +
                                  ": " + *name);
            }
        }
    }
}

} // namespace

void writeSoundMembers(json::Writer& writer, const SidSound& sound, ChipModel model)
{
    writer.string("engine", nameOf(engineKeys, sound.engine()));
    writer.string("sampling", nameOf(samplingKeys, sound.sampling));
    if (const auto* resid = std::get_if<ReSidSettings>(&sound.values)) {
        const ReSidSettings d;
        writer.boolean("fastSampling", resid->fastSampling);
        writer.boolean("dither", resid->dither);
        writer.number("residPassband", finiteOr(resid->passband, d.passband));
        writer.number("residGain", finiteOr(resid->resamplerGain, d.resamplerGain));
        writer.boolean("residExternalFilter", resid->externalFilter);
    }
    writer.boolean("filter", sound.filter);
    if (model != ChipModel::Mos6581) {
        writer.boolean("digiBoost", sound.digiBoost);
    }
    for (const ChipModel half : modelsOf(model)) {
        std::visit([&](const auto& values) { writeHalf(writer, values, half); }, sound.values);
    }
    std::visit([&](const auto& values) { writeEngineValues(writer, values, model); },
               sound.values);
}

void readSoundMembers(const json::Reader& reader, ChipModel model, SidSound& sound, bool schema1,
                      std::vector<std::string>* dropped)
{
    Engine engine = Engine::ReSidFp;
    readEnum(reader, "engine", engineKeys, engine);
    sound = defaultSound(engine);
    if (!reader.valid()) {
        return;
    }
    readMembers(reader, model, sound);

    if (schema1) {
        if (dropped != nullptr) {
            describeDropped(reader, engine, model, *dropped);
        }
        return;
    }
    // Schema 2 has only the profile's own members: anything else came from a hand edit or
    // another program, and is said to be unused rather than silently lost.
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return;
    }
    yyjson_mut_val* own = membersOf(doc.get(), engine, model);
    yyjson_mut_val* all = knownMembers(doc.get());
    yyjson_mut_val* known = yyjson_mut_obj_get(all, "engine");
    const std::string profileKind =
        std::string(engineName(engine)) + " " + modelName(model) + " profiles";
    yyjson_obj_iter iter = yyjson_obj_iter_with(reader.value());
    while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
        if (hasKey(own, name) || !hasKey(known, name)) {
            continue; // read above, or a newer version's (an extra)
        }
        if (name == "clock") {
            reader.note(name, "the clock isn't a profile's any more (Defaults); ignored");
        } else if (name == "stereo") {
            reader.note(name, "stereo isn't a profile's any more (the Output panel); ignored");
        } else if (name == "chip") {
            reader.note(name, "the profile's model decides the chip; ignored");
        } else {
            reader.note(name, "not used by " + profileKind + "; dropped");
        }
    }
}

yyjson_mut_val* knownMembers(yyjson_mut_doc* doc)
{
    yyjson_mut_val* object = yyjson_mut_obj(doc);
    json::Writer writer(doc, object);
    writer.string("id", "");
    writer.string("name", "");
    writer.integer("schema", 0);
    writer.string("hash", "");
    writer.string("model", "");
    writer.number("gainDb", 0.0);
    json::Writer engine = writer.object("engine");
    for (const Engine e : allEngines) {
        mergeMissing(doc, engine.value(), membersOf(doc, e, ChipModel::Auto));
    }
    for (const std::string_view key : legacyKeys) {
        engine.boolean(key, false);
    }
    return object;
}

void dropForeignMembers(yyjson_mut_doc* doc, yyjson_mut_val* extra, Engine engine,
                        ChipModel model)
{
    yyjson_mut_val* extraEngine = yyjson_mut_obj_get(extra, "engine");
    if (!yyjson_mut_is_obj(extraEngine)) {
        return;
    }
    // What's left under a known member is an unknown member nested in a known object:
    // it stays only under this engine's and model's own objects.
    yyjson_mut_val* own = membersOf(doc, engine, model);
    yyjson_mut_val* known = yyjson_mut_obj_get(knownMembers(doc), "engine");
    std::vector<std::string> foreign;
    yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(extraEngine);
    while (yyjson_mut_val* key = yyjson_mut_obj_iter_next(&iter)) {
        const std::string_view name(yyjson_mut_get_str(key), yyjson_mut_get_len(key));
        if (hasKey(known, name) && !hasKey(own, name)) {
            foreign.emplace_back(name);
        }
    }
    for (const std::string& name : foreign) {
        yyjson_mut_obj_remove_keyn(extraEngine, name.data(), name.size());
    }
    if (yyjson_mut_obj_size(extraEngine) == 0) {
        yyjson_mut_obj_remove_key(extra, "engine");
    }
}

yyjson_mut_val* unknownMembers(yyjson_mut_doc* doc, yyjson_val* object, Engine engine,
                               ChipModel model)
{
    yyjson_mut_val* extra = json::missingMembers(doc, object, knownMembers(doc));
    dropForeignMembers(doc, extra, engine, model);
    return yyjson_mut_obj_size(extra) > 0 ? extra : nullptr;
}

void mergeMissing(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_mut_val* from)
{
    if (!yyjson_mut_is_obj(to) || !yyjson_mut_is_obj(from)) {
        return;
    }
    yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(from);
    while (yyjson_mut_val* key = yyjson_mut_obj_iter_next(&iter)) {
        yyjson_mut_val* value = yyjson_mut_obj_iter_get_val(key);
        yyjson_mut_val* existing =
            yyjson_mut_obj_getn(to, yyjson_mut_get_str(key), yyjson_mut_get_len(key));
        if (existing == nullptr) {
            yyjson_mut_obj_add(to, yyjson_mut_val_mut_copy(doc, key),
                               yyjson_mut_val_mut_copy(doc, value));
        } else if (yyjson_mut_is_obj(existing) && yyjson_mut_is_obj(value)) {
            mergeMissing(doc, existing, value);
        }
    }
}

} // namespace flipsid::detail
