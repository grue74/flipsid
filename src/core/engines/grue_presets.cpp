// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/engines/grue_presets.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <vector>

namespace flipsid {
namespace {

// The ranges are the VICE fork's (vice/src/sid/sid.h, RESIDFP_..._MIN/_MAX): its resource
// setters clamp to them, and so does a profile it loads (residfp_param_clamp()).
constexpr std::array<GrueField, 34> fields6581{{
    {"filterC1", "SidResidFilterC1", &Grue6581::filterC1, -200, 200},
    {"filterC2", "SidResidFilterC2", &Grue6581::filterC2, -200, 200},
    {"dacRatio", "SidResid6581DacRatio", &Grue6581::dacRatio, 1900, 2600},
    {"dacSlope", "SidResid6581DacSlope", &Grue6581::dacSlope, 500, 2000},
    {"vthOffset", "SidResid6581VthOffset", &Grue6581::vthOffset, -500, 500},
    {"opampLoad", "SidResid6581OpampLoad", &Grue6581::opampLoad, 0, 8000},
    {"leakLevel", "SidResid6581LeakLevel", &Grue6581::leakLevel, 0, 4000},
    {"leakEnv0", "SidResid6581LeakEnv0", &Grue6581::leakEnv0, 0, 4000},
    {"snake", "SidResid6581Snake", &Grue6581::snake, 250, 4000},
    {"resonanceQ", "SidResid6581ResonanceQ", &Grue6581::resonanceQ, 500, 2000},
    {"waveOffset", "SidResid6581WaveOffset", &Grue6581::waveOffset, 384, 1792},
    {"dacSaturation", "SidResid6581DacSaturation", &Grue6581::dacSaturation, 0, 1},
    {"voiceRange", "SidResid6581VoiceRange", &Grue6581::voiceRange, 500, 3000},
    {"voiceDc", "SidResid6581VoiceDC", &Grue6581::voiceDc, -2000, 2000},
    {"summerShift", "SidResid6581SummerShift", &Grue6581::summerShift, -1000, 1000},
    {"summerSpread", "SidResid6581SummerSpread", &Grue6581::summerSpread, 0, 2000},
    {"mixerSpread", "SidResid6581MixerSpread", &Grue6581::mixerSpread, 0, 2000},
    {"curveK0", "SidResid6581CurveK0", &Grue6581::curveK0, -1000, 1000},
    {"curveK1", "SidResid6581CurveK1", &Grue6581::curveK1, -1000, 1000},
    {"curveK2", "SidResid6581CurveK2", &Grue6581::curveK2, -1000, 1000},
    {"curveK3", "SidResid6581CurveK3", &Grue6581::curveK3, -1000, 1000},
    {"curveK4", "SidResid6581CurveK4", &Grue6581::curveK4, -1000, 1000},
    {"curveK5", "SidResid6581CurveK5", &Grue6581::curveK5, -1000, 1000},
    {"curveK6", "SidResid6581CurveK6", &Grue6581::curveK6, -1000, 1000},
    {"curveK7", "SidResid6581CurveK7", &Grue6581::curveK7, -1000, 1000},
    {"curveK8", "SidResid6581CurveK8", &Grue6581::curveK8, -1000, 1000},
    {"resonanceStrength", "SidResidResonanceStrength", &Grue6581::resonanceStrength, 250, 4000},
    {"opampGain", "SidResid6581OpampGain", &Grue6581::opampGain, 500, 2500},
    {"volumeDiv", "SidResid6581VolumeDiv", &Grue6581::volumeDiv, 600, 1600},
    {"outputStage", "SidResid6581OutputStage", &Grue6581::outputStage, 0, 10000},
    {"outputBody", "SidResid6581OutputBody", &Grue6581::outputBody, 0, 2000},
    {"filterCurve", "SidResid6581FilterCurve", &Grue6581::filterCurve, 0, 1000},
    {"filterRange", "SidResid6581FilterRange", &Grue6581::filterRange, 0, 1000},
    {"combinedStrength", "SidResidCombinedWaveformStrength", &Grue6581::combinedStrength, 0, 2},
}};

struct Row {
    std::string_view name;
    std::string_view key;
    std::string_view viceName;
    std::string_view about;
    std::string_view values;
};

constexpr Row rows[] = {
    {"Default", "default", "reSIDfp default",
     "The library's own 6581, as stock reSIDfp models it: no chip profile", ""},
#include "grue_chip_profiles.inc"
};

std::vector<GruePresetInfo> buildPresets()
{
    std::vector<GruePresetInfo> presets;
    presets.reserve(std::size(rows));
    for (const Row& row : rows) {
        presets.push_back({row.name, row.key, row.viceName, row.about,
                           parseGrueProfile(row.values)});
    }
    return presets;
}

const std::vector<GruePresetInfo>& presets()
{
    static const std::vector<GruePresetInfo> list = buildPresets();
    return list;
}

const GruePresetInfo default8580{"Default", "default", "reSIDfp default",
                                 "Grue's 8580: the library's own, with the cutoff DAC's bit "
                                 "weights and the resonance measured on real chips",
                                 Grue6581{}};

bool sameKey(std::string_view a, std::string_view b)
{
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
    });
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

std::span<const GrueField> grueFields6581()
{
    return fields6581;
}

std::span<const GruePresetInfo> gruePresets6581()
{
    return presets();
}

const GruePresetInfo* gruePreset(ChipModel model, GruePreset preset)
{
    if (model == ChipModel::Mos8580) {
        return preset == GruePreset::Default ? &default8580 : nullptr;
    }
    const auto index = static_cast<std::size_t>(preset);
    if (preset == GruePreset::Custom || index >= presets().size()) {
        return nullptr;
    }
    return &presets()[index];
}

std::string_view gruePresetName(ChipModel model, GruePreset preset)
{
    const GruePresetInfo* found = gruePreset(model, preset);
    return found != nullptr ? found->name : std::string_view("Custom");
}

std::string_view gruePresetKey(ChipModel model, GruePreset preset)
{
    const GruePresetInfo* found = gruePreset(model, preset);
    return found != nullptr ? found->key : std::string_view("custom");
}

std::optional<GruePreset> gruePresetFromKey(ChipModel model, std::string_view key)
{
    if (model == ChipModel::Mos8580) {
        return sameKey(key, default8580.key) ? std::optional(GruePreset::Default) : std::nullopt;
    }
    const auto& list = presets();
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (sameKey(key, list[i].key)) {
            return static_cast<GruePreset>(i);
        }
    }
    return std::nullopt;
}

void applyGruePreset(GrueSettings& settings, ChipModel model, GruePreset preset)
{
    switch (model) {
    case ChipModel::Mos6581:
        if (const GruePresetInfo* found = gruePreset(model, preset)) {
            settings.mos6581 = found->values;
            settings.preset6581 = preset;
        } else {
            settings.preset6581 = GruePreset::Custom;
        }
        break;
    case ChipModel::Mos8580:
        if (preset == GruePreset::Default) {
            settings.mos8580 = Grue8580{};
            settings.preset8580 = preset;
        } else {
            settings.preset8580 = GruePreset::Custom;
        }
        break;
    case ChipModel::Auto:
        break;
    }
}

Grue6581 parseGrueProfile(std::string_view text)
{
    // residfp_parse_profile(): "Name=value;Name=value", atoi()'s value, clamped.
    Grue6581 values;
    while (!text.empty()) {
        const std::size_t end = text.find(';');
        const std::string_view item = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        const std::size_t eq = item.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view name = trim(item.substr(0, eq));
        const std::string_view number = trim(item.substr(eq + 1));
        const auto field = std::ranges::find(fields6581, name, &GrueField::resource);
        if (field == fields6581.end()) {
            continue;
        }
        int value = 0;
        const char* first = number.data();
        if (!number.empty() && number.front() == '+') {
            ++first;
        }
        std::from_chars(first, number.data() + number.size(), value);
        values.*(field->value) = std::clamp(value, field->min, field->max);
    }
    return values;
}

} // namespace flipsid
