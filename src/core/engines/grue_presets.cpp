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
constexpr std::array<GrueField, 35> fields6581{{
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
    {"oldCaps", "SidResid6581OldCaps", &Grue6581::oldCaps, 0, 1},
}};

struct Row {
    std::string_view name;
    std::string_view key;
    std::string_view viceName;
    std::string_view about;
    std::string_view values;
};

constexpr Row rows[] = {
    {"Default", "default", "reSIDfp stock",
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

constexpr std::array<GrueField8580, 5> fields8580{{
    {"filterCurve", "SidResid8580FilterCurve", &Grue8580::filterCurve, 0, 1000},
    {"combinedStrength", "SidResidCombinedWaveformStrength", &Grue8580::combinedStrength, 0, 2},
    {"resonance", "SidResid8580Resonance", &Grue8580::resonance, 500, 2000},
    {"switchDc", "SidResid8580SwitchDC", &Grue8580::switchDc, -500, 500},
    {"sampleLevel", "SidResid8580SampleLevel", &Grue8580::sampleLevel, -200, 200},
}};

Grue8580 values8580(int filterCurve, int resonance, int switchDc, int sampleLevel)
{
    Grue8580 values;
    values.filterCurve = filterCurve;
    values.resonance = resonance;
    values.switchDc = switchDc;
    values.sampleLevel = sampleLevel;
    return values;
}

// The VICE fork's 8580 chip profiles (sidfilterpresets.c, 2026-12-15), fitted to five
// recorded 8580R5s. Its "8580 model, reSIDfp sample level" is the library's own: Default.
const std::vector<GruePresetInfo>& presets8580()
{
    static const std::vector<GruePresetInfo> list{
        {"Default", "default", "8580 model, reSIDfp sample level",
         "Grue's 8580 as the library models it: fitted to chips 15 and 23, with reSIDfp's "
         "own volume-register sample level (samples about 13 dB below a voice, louder than "
         "on any measured 8580)",
         {}, values8580(500, 1000, -205, 0)},
        {"8580 average (5 chips)", "average-8580", "8580 average (5 chips)",
         "The average of the five recorded 8580R5s (Grue's chips 15, 16 and 23, Rixa's and "
         "Trurl's): samples about 23 dB below a voice",
         {}, values8580(514, 974, -137, 34)},
        {"8580R5 5092 (Grue)", "grue-8580r5-5092", "8580R5 5092 grue",
         "CSG 8580R5 5092 25 (two of Grue's chips, the same batch): the chips the 8580 model "
         "was fitted to; samples as quiet as on them (about 26 dB below a voice)",
         {}, values8580(500, 1000, -205, 40)},
        {"8580R5 3488 (Grue)", "grue-8580r5-3488", "8580R5 3488 grue",
         "MOS 8580R5 3488 25 (Grue's): a slightly darker filter than the 5092s, a louder click "
         "when a voice is switched into the filter, samples about 22 dB below a voice",
         {}, values8580(516, 1000, 0, 31)},
        {"8580R5 0689 (Rixa)", "rixa-8580r5-0689", "8580R5 0689 Rixa",
         "MOS 8580R5 0689 25 (Rixa's): the darkest measured 8580 filter and the softest "
         "resonance; samples about 23 dB below a voice",
         {}, values8580(552, 770, -205, 33)},
        {"8580R5 1489 (Trurl)", "trurl-8580r5-1489", "8580R5 1489 Trurl",
         "8580R5 1489 25 47 (Trurl's): a little more resonance than the 5092s; samples about "
         "19 dB below a voice, the loudest of the measured 8580s",
         {}, values8580(500, 1100, -205, 25)},
    };
    return list;
}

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

std::span<const GrueField8580> grueFields8580()
{
    return fields8580;
}

std::span<const GruePresetInfo> gruePresets6581()
{
    return presets();
}

std::span<const GruePresetInfo> gruePresets8580()
{
    return presets8580();
}

const GruePresetInfo* gruePreset(ChipModel model, GruePreset preset)
{
    const auto& list = model == ChipModel::Mos8580 ? presets8580() : presets();
    const auto index = static_cast<std::size_t>(preset);
    if (preset == GruePreset::Custom || index >= list.size()) {
        return nullptr;
    }
    return &list[index];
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
    const auto& list = model == ChipModel::Mos8580 ? presets8580() : presets();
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
        if (const GruePresetInfo* found = gruePreset(model, preset)) {
            settings.mos8580 = found->values8580;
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
