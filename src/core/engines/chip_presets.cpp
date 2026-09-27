// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/engines/chip_presets.h>

#include <cctype>

namespace flipsid {
namespace {

// Fitted 2026-09-27 (#202) to SOASC's real-chip recordings (the HVSC #55-#70 FLAC sets):
// 24 filter-heavy 6581 tunes on each of SOASC's three 6581s, 16 to fit and 8 held out, and
// for the 8580 six 8580 tunes plus the R5 recordings of the 6581 tunes (30 recordings).
// Measure: 1/3-octave spectra per 50 ms against the recording, each file's tilt removed,
// weighted to where the filter is in use; 5,364 renders, classic reSID on
// filter8580new.cc. On the held-out tunes each 6581 preset is nearer its own chip than
// the other presets are in 22 of 24 recordings, and the two engines' presets are within
// 0.06 dB of each other. Method, results and caveats: DESIGN §2.4. [PROPOSED]
//
// Defaults are the EngineSettings defaults (tested). The two engines' 6581 fits line up
// as reSID bias = 2000 * curve - 500 mV, the models' nominal relation.
constexpr ChipPreset default6581{
    .name = "Default",
    .key = "default",
    .about = "The engines' own defaults",
    .values = {.filterCurve = 0.5, .combinedWaveforms = CombinedWaveforms::Average, .residBias = 0.0},
};
constexpr ChipPreset soasc6581R2{
    .name = "6581R2 (SOASC)",
    .key = "r2",
    .about = "SOASC's R2: MOS 6581 4982 (week 49, 1982)",
    .values = {.filterCurve = 0.37, .combinedWaveforms = CombinedWaveforms::Average, .residBias = 250.0},
};
constexpr ChipPreset soasc6581R3{
    .name = "6581R3 (SOASC)",
    .key = "r3",
    .about = "SOASC's R3: MOS 6581 2383 (week 23, 1983; SOASC called it R2 until 2015). "
              "The brightest and cleanest of the three",
    .values = {.filterCurve = 0.60, .combinedWaveforms = CombinedWaveforms::Average, .residBias = 700.0},
};
// Strong combined waveforms: closer on all four tunes that use them, but by more than
// 0.1 dB on only one, so weak evidence.
constexpr ChipPreset soasc6581R4{
    .name = "6581R4 (SOASC)",
    .key = "r4",
    .about = "SOASC's R4: MOS 6581R4 3387. The darkest of the three, and the most distorted",
    .values = {.filterCurve = 0.06, .combinedWaveforms = CombinedWaveforms::Strong, .residBias = -375.0},
};
constexpr ChipPreset default8580{
    .name = "Default",
    .key = "default",
    .about = "The engines' own defaults",
    .values = {.filterCurve = 0.5, .combinedWaveforms = CombinedWaveforms::Average, .residBias = 0.0},
};
// reSID's 8580 at bias 0 is about 1 dB further from this chip on every one of the 30
// recordings; reSIDfp's 0.5 is 0.1-0.2 dB further on 24 of them.
constexpr ChipPreset soasc8580R5{
    .name = "8580R5 (SOASC)",
    .key = "r5",
    .about = "SOASC's CSG 8580R5, in its C64C",
    .values = {.filterCurve = 0.55, .combinedWaveforms = CombinedWaveforms::Average, .residBias = -2200.0},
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

ChipValues chipValues(const EngineSettings& settings, ChipModel model)
{
    switch (model) {
    case ChipModel::Mos6581:
        return {.filterCurve = settings.filter6581Curve,
                .combinedWaveforms = settings.combinedWaveforms6581,
                .residBias = settings.residBias6581};
    case ChipModel::Mos8580:
        return {.filterCurve = settings.filter8580Curve,
                .combinedWaveforms = settings.combinedWaveforms8580,
                .residBias = settings.residBias8580};
    case ChipModel::Auto:
        break;
    }
    return {};
}

void setChipValues(EngineSettings& settings, ChipModel model, const ChipValues& values)
{
    switch (model) {
    case ChipModel::Mos6581:
        settings.filter6581Curve = values.filterCurve;
        settings.combinedWaveforms6581 = values.combinedWaveforms;
        settings.residBias6581 = values.residBias;
        break;
    case ChipModel::Mos8580:
        settings.filter8580Curve = values.filterCurve;
        settings.combinedWaveforms8580 = values.combinedWaveforms;
        settings.residBias8580 = values.residBias;
        break;
    case ChipModel::Auto:
        break;
    }
}

void applyPreset(EngineSettings& settings, Preset6581 preset)
{
    if (const ChipPreset* found = chipPreset(preset)) {
        setChipValues(settings, ChipModel::Mos6581, found->values);
    }
    settings.preset6581 = preset;
}

void applyPreset(EngineSettings& settings, Preset8580 preset)
{
    if (const ChipPreset* found = chipPreset(preset)) {
        setChipValues(settings, ChipModel::Mos8580, found->values);
    }
    settings.preset8580 = preset;
}

void editChipValues(EngineSettings& settings, ChipModel model, const ChipValues& values)
{
    if (model == ChipModel::Auto || values == chipValues(settings, model)) {
        return;
    }
    setChipValues(settings, model, values);
    if (model == ChipModel::Mos6581) {
        settings.preset6581 = Preset6581::Custom;
    } else {
        settings.preset8580 = Preset8580::Custom;
    }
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
