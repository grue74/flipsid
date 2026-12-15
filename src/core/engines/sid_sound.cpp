// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The sound's own rules (engine_settings.h): the engine switch, a profile's model, the
// presets' names and the range checks. No libsidplayfp: profiles and the UI use them.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>

namespace flipsid {
namespace {

// Written so that NaN fails too.
bool inRange(double value, double low, double high)
{
    return value >= low && value <= high;
}

bool fail(std::string* why, std::string reason)
{
    if (why) {
        *why = std::move(reason);
    }
    return false;
}

std::string number(double x)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%g", x);
    return std::string(text.data());
}

bool knownPresets(Preset6581 p6581, Preset8580 p8580, std::string* why)
{
    if (chipPreset(p6581) == nullptr && p6581 != Preset6581::Custom) {
        return fail(why, "unknown 6581 preset");
    }
    if (chipPreset(p8580) == nullptr && p8580 != Preset8580::Custom) {
        return fail(why, "unknown 8580 preset");
    }
    return true;
}

bool checkRange(double value, const ValueRange& range, std::string_view name, std::string* why)
{
    if (inRange(value, range.min, range.max)) {
        return true;
    }
    return fail(why, std::string(name) + " must be " + number(range.min) + ".." +
                         number(range.max));
}

bool isValid(const ReSidFpSettings& settings, std::string* why)
{
    if (!inRange(settings.mos6581.filterCurve, 0.0, 1.0)) {
        return fail(why, "6581 filter curve must be 0..1");
    }
    if (!inRange(settings.mos8580.filterCurve, 0.0, 1.0)) {
        return fail(why, "8580 filter curve must be 0..1");
    }
    // Enums too, since settings come from files.
    const auto strength = [](CombinedWaveforms value) {
        return value == CombinedWaveforms::Average || value == CombinedWaveforms::Weak ||
               value == CombinedWaveforms::Strong;
    };
    if (!strength(settings.mos6581.combinedWaveforms) ||
        !strength(settings.mos8580.combinedWaveforms)) {
        return fail(why, "combined waveforms must be average, weak or strong");
    }
    const ReSidFpExperimental& x = settings.experimental;
    const ValueRange& unit = residFpExperimentalRange;
    return checkRange(x.dacLeakage, unit, "reSIDfp DAC leakage", why) &&
           checkRange(x.offset6581, unit, "reSIDfp 6581 offset", why) &&
           checkRange(x.dcbRes, unit, "reSIDfp DC blocker resistance", why) &&
           knownPresets(settings.preset6581, settings.preset8580, why);
}

bool isValid(const ReSidSettings& settings, std::string* why)
{
    if (!inRange(settings.mos6581.bias, -maxResidBias6581, maxResidBias6581)) {
        return fail(why, "6581 filter bias must be within +-" +
                             std::to_string(static_cast<int>(maxResidBias6581)) + " mV");
    }
    if (!inRange(settings.mos8580.bias, -maxResidBias8580, maxResidBias8580)) {
        return fail(why, "8580 filter bias must be within +-" +
                             std::to_string(static_cast<int>(maxResidBias8580)) + " mV");
    }
    return checkRange(settings.passband, residPassbandRange, "reSID passband (Hz)", why) &&
           checkRange(settings.resamplerGain, residGainRange, "reSID resampler gain (%)", why) &&
           knownPresets(settings.preset6581, settings.preset8580, why);
}

bool isValid(const LankilaSettings& settings, std::string* why)
{
    if (lankilaPreset6581(settings.preset6581) == nullptr &&
        settings.preset6581 != LankilaPreset::Custom) {
        return fail(why, "unknown Lankila 6581 preset");
    }
    if (lankilaPreset8580(settings.preset8580) == nullptr &&
        settings.preset8580 != LankilaPreset::Custom) {
        return fail(why, "unknown Lankila 8580 preset");
    }
    const auto checkRange = [why](double value, const ValueRange& range, std::string_view name) {
        return flipsid::checkRange(value, range, "Lankila " + std::string(name), why);
    };
    const Lankila6581& l6581 = settings.mos6581;
    const LankilaRanges6581& r6581 = lankilaRanges6581;
    const Lankila8580& l8580 = settings.mos8580;
    const LankilaRanges8580& r8580 = lankilaRanges8580;
    return checkRange(l6581.attenuation, r6581.attenuation, "6581 attenuation") &&
           checkRange(l6581.distortionNonlinearity, r6581.distortionNonlinearity,
                      "6581 distortion nonlinearity") &&
           checkRange(l6581.voiceNonlinearity, r6581.voiceNonlinearity,
                      "6581 voice nonlinearity") &&
           checkRange(l6581.baseResistance, r6581.baseResistance, "6581 base resistance") &&
           checkRange(l6581.offset, r6581.offset, "6581 offset") &&
           checkRange(l6581.steepness, r6581.steepness, "6581 steepness") &&
           checkRange(l6581.minimumFetResistance, r6581.minimumFetResistance,
                      "6581 minimum FET resistance") &&
           checkRange(l8580.k, r8580.k, "8580 k") && checkRange(l8580.b, r8580.b, "8580 b");
}

bool isValid(const GrueSettings& settings, std::string* why)
{
    if (gruePreset(ChipModel::Mos6581, settings.preset6581) == nullptr &&
        settings.preset6581 != GruePreset::Custom) {
        return fail(why, "unknown reSIDfp-grue 6581 preset");
    }
    if (gruePreset(ChipModel::Mos8580, settings.preset8580) == nullptr &&
        settings.preset8580 != GruePreset::Custom) {
        return fail(why, "unknown reSIDfp-grue 8580 preset");
    }
    for (const GrueField& field : grueFields6581()) {
        const int value = settings.mos6581.*(field.value);
        if (value < field.min || value > field.max) {
            return fail(why, "reSIDfp-grue 6581 " + std::string(field.key) + " must be " +
                                 std::to_string(field.min) + ".." + std::to_string(field.max));
        }
    }
    for (const GrueField8580& field : grueFields8580()) {
        const int value = settings.mos8580.*(field.value);
        if (value < field.min || value > field.max) {
            return fail(why, "reSIDfp-grue 8580 " + std::string(field.key) + " must be " +
                                 std::to_string(field.min) + ".." + std::to_string(field.max));
        }
    }
    return true;
}

// The SOASC presets of `from` (reSIDfp's or reSID's) in `to`, the other one: a preset both
// have keeps its name and gets `to`'s values; Custom starts from Default.
template <typename From, typename To>
void carrySoascPresets(const From& from, To& to)
{
    applyPreset(to, from.preset6581 == Preset6581::Custom ? Preset6581::Default : from.preset6581);
    applyPreset(to, from.preset8580 == Preset8580::Custom ? Preset8580::Default : from.preset8580);
}

} // namespace

SidSound defaultSound(Engine engine)
{
    SidSound sound;
    switch (engine) {
    case Engine::ReSidFp:
        sound.values = ReSidFpSettings{};
        break;
    case Engine::ReSid:
        sound.values = ReSidSettings{};
        break;
    case Engine::Lankila:
        sound.values = LankilaSettings{};
        break;
    case Engine::Grue:
        sound.values = GrueSettings{};
        break;
    }
    return sound;
}

bool fastSampling(const SidSound& sound)
{
    const auto* resid = std::get_if<ReSidSettings>(&sound.values);
    return resid != nullptr && resid->fastSampling;
}

void switchEngine(SidSound& sound, Engine to)
{
    if (sound.engine() == to) {
        return;
    }
    EngineValues values = defaultSound(to).values;
    const auto* fromFp = std::get_if<ReSidFpSettings>(&sound.values);
    const auto* fromResid = std::get_if<ReSidSettings>(&sound.values);
    if (auto* resid = std::get_if<ReSidSettings>(&values); resid && fromFp) {
        carrySoascPresets(*fromFp, *resid);
    } else if (auto* residFp = std::get_if<ReSidFpSettings>(&values); residFp && fromResid) {
        carrySoascPresets(*fromResid, *residFp);
    }
    sound.values = values;
}

void keepOnlyModel(SidSound& sound, ChipModel model)
{
    if (model == ChipModel::Auto) {
        return;
    }
    const bool keep6581 = model == ChipModel::Mos6581;
    if (keep6581) {
        sound.digiBoost = false;
    }
    std::visit(
        [keep6581](auto& values) {
            using Values = std::decay_t<decltype(values)>;
            const Values defaults;
            if (keep6581) {
                values.preset8580 = defaults.preset8580;
                values.mos8580 = defaults.mos8580;
            } else {
                values.preset6581 = defaults.preset6581;
                values.mos6581 = defaults.mos6581;
                if constexpr (std::is_same_v<Values, ReSidFpSettings>) {
                    values.experimental.offset6581 = defaults.experimental.offset6581;
                }
            }
        },
        sound.values);
}

std::string_view presetName(const SidSound& sound, ChipModel model)
{
    const bool is8580 = model == ChipModel::Mos8580;
    return std::visit(
        [is8580](const auto& values) -> std::string_view {
            if constexpr (std::is_same_v<std::decay_t<decltype(values)>, LankilaSettings>) {
                return is8580 ? lankilaPresetName(ChipModel::Mos8580, values.preset8580)
                              : lankilaPresetName(ChipModel::Mos6581, values.preset6581);
            } else if constexpr (std::is_same_v<std::decay_t<decltype(values)>, GrueSettings>) {
                return is8580 ? gruePresetName(ChipModel::Mos8580, values.preset8580)
                              : gruePresetName(ChipModel::Mos6581, values.preset6581);
            } else {
                return is8580 ? presetName(values.preset8580) : presetName(values.preset6581);
            }
        },
        sound.values);
}

std::string_view presetKey(const SidSound& sound, ChipModel model)
{
    const bool is8580 = model == ChipModel::Mos8580;
    return std::visit(
        [is8580](const auto& values) -> std::string_view {
            if constexpr (std::is_same_v<std::decay_t<decltype(values)>, LankilaSettings>) {
                return is8580 ? lankilaPresetKey(ChipModel::Mos8580, values.preset8580)
                              : lankilaPresetKey(ChipModel::Mos6581, values.preset6581);
            } else if constexpr (std::is_same_v<std::decay_t<decltype(values)>, GrueSettings>) {
                return is8580 ? gruePresetKey(ChipModel::Mos8580, values.preset8580)
                              : gruePresetKey(ChipModel::Mos6581, values.preset6581);
            } else {
                const ChipPreset* p =
                    is8580 ? chipPreset(values.preset8580) : chipPreset(values.preset6581);
                return p != nullptr ? p->key : std::string_view("custom");
            }
        },
        sound.values);
}

bool isValid(const SidSound& sound, std::string* why)
{
    if (sound.sampling != Sampling::Interpolate && sound.sampling != Sampling::Resample) {
        return fail(why, "unknown sampling method");
    }
    return std::visit([why](const auto& values) { return isValid(values, why); }, sound.values);
}

bool isValid(const EngineSettings& settings, std::string* why)
{
    if (settings.sampleRate < minSampleRate || settings.sampleRate > maxSampleRate) {
        return fail(why, "sample rate " + std::to_string(settings.sampleRate) +
                             " Hz is outside " + std::to_string(minSampleRate) + ".." +
                             std::to_string(maxSampleRate) + " Hz");
    }
    return isValid(settings.sound, why);
}

CombinedWaveforms combinedWaveformsFor(const ReSidFpSettings& settings,
                                       std::span<const ChipModel> chips)
{
    const bool all8580 = !chips.empty() && std::ranges::all_of(chips, [](ChipModel chip) {
        return chip == ChipModel::Mos8580;
    });
    return all8580 ? settings.mos8580.combinedWaveforms : settings.mos6581.combinedWaveforms;
}

} // namespace flipsid
