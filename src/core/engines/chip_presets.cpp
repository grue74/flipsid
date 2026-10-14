// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/engines/chip_presets.h>

#include <cctype>
#include <type_traits>

namespace flipsid {
namespace {

// Fitted 2026-09-27 (#202) to SOASC's real-chip recordings (its HVSC #51-#77 FLAC sets):
// 24 filter-heavy 6581 tunes on each of SOASC's three 6581s, 16 to fit and 8 held out, and
// for the 8580 six 8580 tunes plus the R5 recordings of the 6581 tunes (30 recordings).
// Measure: 1/3-octave spectra per 50 ms against the recording, each file's tilt removed,
// weighted to where the filter is in use; 5,364 renders, classic reSID on
// filter8580new.cc. On the held-out tunes each 6581 preset is nearer its own chip than
// the other presets are in 22 of 24 recordings, and the two engines' presets are within
// 0.06 dB of each other. Method, results and caveats: DESIGN §2.4. [PROPOSED]
//
// Defaults are the per-engine structs' defaults (tested). The two engines' 6581 fits line up
// as reSID bias = 2000 * curve - 500 mV, the models' nominal relation.
constexpr ChipPreset default6581{
    .name = "Default",
    .key = "default",
    .about = "The engines' own defaults",
    .values = {.residFp = {.filterCurve = 0.5, .combinedWaveforms = CombinedWaveforms::Average},
               .resid = {.bias = 0.0}},
};
constexpr ChipPreset soasc6581R2{
    .name = "6581R2 (SOASC)",
    .key = "r2",
    .about = "SOASC's R2: MOS 6581 4982 (week 49, 1982)",
    .values = {.residFp = {.filterCurve = 0.37, .combinedWaveforms = CombinedWaveforms::Average},
               .resid = {.bias = 250.0}},
};
constexpr ChipPreset soasc6581R3{
    .name = "6581R3 (SOASC)",
    .key = "r3",
    .about = "SOASC's R3: MOS 6581 2383 (week 23, 1983; SOASC called it R2 until 2015). "
              "The brightest and cleanest of the three",
    .values = {.residFp = {.filterCurve = 0.60, .combinedWaveforms = CombinedWaveforms::Average},
               .resid = {.bias = 700.0}},
};
// Strong combined waveforms: closer on all four tunes that use them, but by more than
// 0.1 dB on only one, so weak evidence.
constexpr ChipPreset soasc6581R4{
    .name = "6581R4 (SOASC)",
    .key = "r4",
    .about = "SOASC's R4: MOS 6581R4 3387. The darkest of the three, and the most distorted",
    .values = {.residFp = {.filterCurve = 0.06, .combinedWaveforms = CombinedWaveforms::Strong},
               .resid = {.bias = -375.0}},
};
constexpr ChipPreset default8580{
    .name = "Default",
    .key = "default",
    .about = "The engines' own defaults",
    .values = {.residFp = {.filterCurve = 0.5, .combinedWaveforms = CombinedWaveforms::Average},
               .resid = {.bias = 0.0}},
};
// reSID's 8580 at bias 0 is about 1 dB further from this chip on every one of the 30
// recordings; reSIDfp's 0.5 is 0.1-0.2 dB further on 24 of them.
constexpr ChipPreset soasc8580R5{
    .name = "8580R5 (SOASC)",
    .key = "r5",
    .about = "SOASC's CSG 8580R5, in its C64C",
    .values = {.residFp = {.filterCurve = 0.55, .combinedWaveforms = CombinedWaveforms::Average},
               .resid = {.bias = -2200.0}},
};

bool sameKey(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        };
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace

const ChipPreset* chipPreset(Preset6581 preset)
{
    switch (preset) {
    case Preset6581::Default:
        return &default6581;
    case Preset6581::R2Soasc:
        return &soasc6581R2;
    case Preset6581::R3Soasc:
        return &soasc6581R3;
    case Preset6581::R4Soasc:
        return &soasc6581R4;
    case Preset6581::Custom:
        break;
    }
    return nullptr;
}

const ChipPreset* chipPreset(Preset8580 preset)
{
    switch (preset) {
    case Preset8580::Default:
        return &default8580;
    case Preset8580::R5Soasc:
        return &soasc8580R5;
    case Preset8580::Custom:
        break;
    }
    return nullptr;
}

std::string_view presetName(Preset6581 preset)
{
    const ChipPreset* found = chipPreset(preset);
    return found != nullptr ? found->name : "Custom";
}

std::string_view presetName(Preset8580 preset)
{
    const ChipPreset* found = chipPreset(preset);
    return found != nullptr ? found->name : "Custom";
}

std::optional<Preset6581> preset6581FromKey(std::string_view key)
{
    for (const Preset6581 preset : presets6581) {
        if (sameKey(chipPreset(preset)->key, key)) {
            return preset;
        }
    }
    return std::nullopt;
}

std::optional<Preset8580> preset8580FromKey(std::string_view key)
{
    for (const Preset8580 preset : presets8580) {
        if (sameKey(chipPreset(preset)->key, key)) {
            return preset;
        }
    }
    return std::nullopt;
}

namespace {

template <typename Settings>
auto& chipOf(Settings& settings, ChipModel model)
{
    return model == ChipModel::Mos8580 ? settings.mos8580 : settings.mos6581;
}

// The preset's values for the engine whose settings these are.
const ReSidFpChip& presetValues(const ReSidFpSettings&, const ChipPreset& preset)
{
    return preset.values.residFp;
}

const ReSidChip& presetValues(const ReSidSettings&, const ChipPreset& preset)
{
    return preset.values.resid;
}

template <typename Settings, typename Preset>
void apply(Settings& settings, Preset preset)
{
    constexpr ChipModel model =
        std::is_same_v<Preset, Preset6581> ? ChipModel::Mos6581 : ChipModel::Mos8580;
    if (const ChipPreset* found = chipPreset(preset)) {
        chipOf(settings, model) = presetValues(settings, *found);
    }
    if constexpr (model == ChipModel::Mos6581) {
        settings.preset6581 = preset;
    } else {
        settings.preset8580 = preset;
    }
}

template <typename Settings, typename Values>
void edit(Settings& settings, ChipModel model, const Values& values)
{
    if (model == ChipModel::Auto || values == chipOf(settings, model)) {
        return;
    }
    chipOf(settings, model) = values;
    if (model == ChipModel::Mos6581) {
        settings.preset6581 = Preset6581::Custom;
    } else {
        settings.preset8580 = Preset8580::Custom;
    }
}

} // namespace

const ReSidFpChip& chipValues(const ReSidFpSettings& settings, ChipModel model)
{
    return chipOf(settings, model);
}

const ReSidChip& chipValues(const ReSidSettings& settings, ChipModel model)
{
    return chipOf(settings, model);
}

void applyPreset(ReSidFpSettings& settings, Preset6581 preset)
{
    apply(settings, preset);
}

void applyPreset(ReSidFpSettings& settings, Preset8580 preset)
{
    apply(settings, preset);
}

void applyPreset(ReSidSettings& settings, Preset6581 preset)
{
    apply(settings, preset);
}

void applyPreset(ReSidSettings& settings, Preset8580 preset)
{
    apply(settings, preset);
}

void editChip(ReSidFpSettings& settings, ChipModel model, const ReSidFpChip& values)
{
    edit(settings, model, values);
}

void editChip(ReSidSettings& settings, ChipModel model, const ReSidChip& values)
{
    edit(settings, model, values);
}

std::string_view combinedWaveformsName(CombinedWaveforms strength)
{
    switch (strength) {
    case CombinedWaveforms::Average:
        return "average";
    case CombinedWaveforms::Weak:
        return "weak";
    case CombinedWaveforms::Strong:
        return "strong";
    }
    return "?";
}

} // namespace flipsid
