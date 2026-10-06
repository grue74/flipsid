// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/engine_controls.h>

#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace flipsid::ui {

EngineControls engineControls(const EngineSettings& settings, std::span<const ChipModel> playing)
{
    const EngineCaps caps = engineCaps(settings.engine);
    EngineControls controls;
    controls.fastSampling = caps.fastSampling;
    controls.dither = caps.dither;
    controls.filterCurves = caps.filterCurves;
    controls.combinedWaveforms = caps.combinedWaveforms;
    controls.filterBias = caps.bias;
    controls.lankilaFilter = caps.lankilaFilter;
    controls.filterTuning = settings.filter;

    switch (settings.chip) {
    case ChipModel::Mos6581:
        controls.uses6581 = true;
        controls.uses8580 = false;
        break;
    case ChipModel::Mos8580:
        controls.uses6581 = false;
        controls.uses8580 = true;
        break;
    case ChipModel::Auto:
        // Right after a switch to Auto the playing chips may still be the forced ones
        // for a moment; that corrects itself when the switch is heard.
        if (!playing.empty()) {
            controls.uses6581 = std::ranges::find(playing, ChipModel::Mos6581) != playing.end();
            controls.uses8580 = std::ranges::find(playing, ChipModel::Mos8580) != playing.end();
        }
        break;
    }
    return controls;
}

std::array<Engine, 2> compareEngines(Engine engine)
{
    std::array<Engine, 2> others{};
    std::size_t n = 0;
    for (const Engine other : allEngines) {
        if (other != engine && n < others.size()) {
            others[n++] = other;
        }
    }
    return others;
}

std::optional<Engine> toggledCompare(Engine profileEngine, std::optional<Engine> comparing)
{
    if (comparing) {
        return std::nullopt;
    }
    return compareEngines(profileEngine)[0];
}

namespace {

// The formats show the presets' values to better than 0.01 % (ui_format_test.cpp checks),
// not exactly: commit() tells the shown, rounded value from an edit.
constexpr LankilaField<Lankila6581> fields6581[] = {
    {"##attenuation", "Attenuation", "DistortionRate", "",
     "How much of the high-pass node is fed on each cycle: 0.5 is 6 dB down, which "
     "matches the measured chips' resonance.",
     "%.2f", &Lankila6581::attenuation, lankilaRanges6581.attenuation},
    {"##distortion", "Distortion point", "DistortionPoint", "",
     "The level above which the filter's output is halved: lower distorts sooner.", "%.0f",
     &Lankila6581::distortionNonlinearity, lankilaRanges6581.distortionNonlinearity},
    {"##voiceNonlinearity", "Voice nonlinearity", "VoiceNonlinearity", "",
     "How unevenly the chip's DAC bits are weighted, for the waveforms, the envelopes and "
     "the cutoff: 1 is linear, the measured 6581s 0.96.",
     "%.6f", &Lankila6581::voiceNonlinearity, lankilaRanges6581.voiceNonlinearity},
    {"##baseResistance", "Base resistance", "Type3BaseResistance", "ohm",
     "The resistance in parallel with the cutoff FET: it sets the lowest cutoff.", "%.0f",
     &Lankila6581::baseResistance, lankilaRanges6581.baseResistance},
    {"##offset", "Offset", "Type3Offset", "ohm",
     "The FET's resistance at FC 0: where the cutoff curve starts.", "%.0f",
     &Lankila6581::offset, lankilaRanges6581.offset},
    {"##steepness", "Steepness", "Type3Steepness", "",
     "How fast the FET's resistance falls as FC rises: the curve's slope. Each FC step "
     "divides it by this.",
     "%.6f", &Lankila6581::steepness, lankilaRanges6581.steepness},
    {"##minimumFet", "Minimum FET", "Type3MinimumFETResistance", "ohm",
     "The least the FET's resistance gets to: it sets the highest cutoff.", "%.1f",
     &Lankila6581::minimumFetResistance, lankilaRanges6581.minimumFetResistance},
};

constexpr LankilaField<Lankila8580> fields8580[] = {
    {"##k", "Slope (k)", "Type4K", "Hz",
     "Hz per FC step: the 8580's cutoff is a straight line, slope \xC3\x97 FC + offset.",
     "%.2f", &Lankila8580::k, lankilaRanges8580.k},
    {"##b", "Offset (b)", "Type4B", "Hz", "The cutoff at FC 0.", "%.1f", &Lankila8580::b,
     lankilaRanges8580.b},
};

template <typename Values>
bool commit(EngineSettings& settings, Values values, const LankilaField<Values>& field,
            double typed, void (*edit)(EngineSettings&, const Values&))
{
    if (std::isnan(typed)) {
        return false;
    }
    // ImGui re-parses the field's text whenever it's left, typed in or not (Escape and Tab
    // too), so leaving it untouched hands back the shown, rounded value: no edit. Typing
    // exactly that rounded number is no edit either, which is harmless.
    char shown[64];
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    // The fields' formats are literals in the table above.
    std::snprintf(shown, sizeof(shown), field.format, values.*field.value);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    if (typed == std::strtod(shown, nullptr)) {
        return false;
    }
    values.*field.value = std::clamp(typed, field.range.min, field.range.max);
    const EngineSettings before = settings;
    edit(settings, values);
    return !(settings == before);
}

} // namespace

std::span<const LankilaField<Lankila6581>> lankilaFields6581()
{
    return fields6581;
}

std::span<const LankilaField<Lankila8580>> lankilaFields8580()
{
    return fields8580;
}

bool commitLankilaValue(EngineSettings& settings, const LankilaField<Lankila6581>& field,
                        double typed)
{
    return commit(settings, settings.lankila6581, field, typed, &editLankila6581);
}

bool commitLankilaValue(EngineSettings& settings, const LankilaField<Lankila8580>& field,
                        double typed)
{
    return commit(settings, settings.lankila8580, field, typed, &editLankila8580);
}

std::string_view lankilaContributor(std::string_view presetName)
{
    const auto open = presetName.rfind('(');
    if (open == std::string_view::npos || !presetName.ends_with(')')) {
        return {};
    }
    return presetName.substr(open + 1, presetName.size() - open - 2);
}

bool applySliderValue(EngineSettings& settings, ChipModel model, double ChipValues::*field,
                      float value)
{
    ChipValues values = chipValues(settings, model);
    if (value == static_cast<float>(values.*field)) {
        return false;
    }
    values.*field = value;
    editChipValues(settings, model, values);
    return true;
}

} // namespace flipsid::ui
