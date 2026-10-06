// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/engines/engine_factory.h>

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_builder.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/engines/resid_builder.h>

#include <sidplayfp/SidInfo.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace flipsid {
namespace {

SidConfig::sid_cw_t sidCombinedWaveforms(CombinedWaveforms strength)
{
    switch (strength) {
    case CombinedWaveforms::Weak:
        return SidConfig::WEAK;
    case CombinedWaveforms::Strong:
        return SidConfig::STRONG;
    case CombinedWaveforms::Average:
        break;
    }
    return SidConfig::AVERAGE;
}

} // namespace

bool isValid(const EngineSettings& settings, std::string* why)
{
    const auto fail = [why](std::string reason) {
        if (why) {
            *why = std::move(reason);
        }
        return false;
    };
    // Written so that NaN fails too.
    const auto inRange = [](double value, double low, double high) {
        return value >= low && value <= high;
    };

    if (settings.sampleRate < minSampleRate || settings.sampleRate > maxSampleRate) {
        return fail("sample rate " + std::to_string(settings.sampleRate) + " Hz is outside " +
                    std::to_string(minSampleRate) + ".." + std::to_string(maxSampleRate) + " Hz");
    }
    if (!inRange(settings.filter6581Curve, 0.0, 1.0)) {
        return fail("6581 filter curve must be 0..1");
    }
    if (!inRange(settings.filter8580Curve, 0.0, 1.0)) {
        return fail("8580 filter curve must be 0..1");
    }
    if (!inRange(settings.residBias6581, -maxResidBias6581, maxResidBias6581)) {
        return fail("6581 filter bias must be within +-" +
                    std::to_string(static_cast<int>(maxResidBias6581)) + " mV");
    }
    if (!inRange(settings.residBias8580, -maxResidBias8580, maxResidBias8580)) {
        return fail("8580 filter bias must be within +-" +
                    std::to_string(static_cast<int>(maxResidBias8580)) + " mV");
    }
    // Enums too, since settings will come from files.
    const auto strength = [](CombinedWaveforms value) {
        return value == CombinedWaveforms::Average || value == CombinedWaveforms::Weak ||
               value == CombinedWaveforms::Strong;
    };
    if (!strength(settings.combinedWaveforms6581) || !strength(settings.combinedWaveforms8580)) {
        return fail("combined waveforms must be average, weak or strong");
    }
    if (chipPreset(settings.preset6581) == nullptr && settings.preset6581 != Preset6581::Custom) {
        return fail("unknown 6581 preset");
    }
    if (chipPreset(settings.preset8580) == nullptr && settings.preset8580 != Preset8580::Custom) {
        return fail("unknown 8580 preset");
    }
    if (lankilaPreset6581(settings.lankilaPreset6581) == nullptr &&
        settings.lankilaPreset6581 != LankilaPreset::Custom) {
        return fail("unknown Lankila 6581 preset");
    }
    if (lankilaPreset8580(settings.lankilaPreset8580) == nullptr &&
        settings.lankilaPreset8580 != LankilaPreset::Custom) {
        return fail("unknown Lankila 8580 preset");
    }
    // Every engine's settings are checked, not just the chosen engine's: they're all
    // stored, and switching engines must not bring out a bad value.
    const auto checkRange = [&](double value, const ValueRange& range, std::string_view name) {
        if (inRange(value, range.min, range.max)) {
            return true;
        }
        const auto number = [](double x) {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%g", x);
            return std::string(text.data());
        };
        return fail("Lankila " + std::string(name) + " must be " + number(range.min) + ".." +
                    number(range.max));
    };
    const Lankila6581& l6581 = settings.lankila6581;
    const LankilaRanges6581& r6581 = lankilaRanges6581;
    const Lankila8580& l8580 = settings.lankila8580;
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

CombinedWaveforms combinedWaveformsFor(const EngineSettings& settings,
                                       std::span<const ChipModel> chips)
{
    const bool all8580 = !chips.empty() && std::ranges::all_of(chips, [](ChipModel chip) {
        return chip == ChipModel::Mos8580;
    });
    return all8580 ? settings.combinedWaveforms8580 : settings.combinedWaveforms6581;
}

std::unique_ptr<sidbuilder> makeBuilder(const EngineSettings& settings, std::string& error)
{
    if (!isValid(settings, &error)) {
        return nullptr;
    }

    const char* name = engineName(settings.engine).data();
    switch (settings.engine) {
    case Engine::ReSidFp: {
        auto builder = std::make_unique<ReSIDfpBuilder>(name);
        builder->filter6581Curve(settings.filter6581Curve);
        builder->filter8580Curve(settings.filter8580Curve);
        return builder;
    }
    case Engine::ReSid: {
        auto builder = std::make_unique<ReSIDBuilder>(name);
        builder->bias6581(settings.residBias6581);
        builder->bias8580(settings.residBias8580);
        builder->fastSampling(settings.fastSampling);
        builder->dither(settings.dither);
        return builder;
    }
    case Engine::Lankila: {
        auto builder = std::make_unique<LankilaBuilder>(name);
        builder->filter6581(settings.lankila6581);
        builder->filter8580(settings.lankila8580);
        return builder;
    }
    }
    error = "unknown engine";
    return nullptr;
}

SidConfig makeSidConfig(const EngineSettings& settings, sidbuilder* builder)
{
    SidConfig config;
    config.frequency = settings.sampleRate;
    config.samplingMethod = settings.sampling == Sampling::Interpolate
                                ? SidConfig::INTERPOLATE
                                : SidConfig::RESAMPLE_INTERPOLATE;
    config.sidEmulation = builder;
    config.digiBoost = settings.digiBoost;

    // The default model is what libsidplayfp uses when the header says "unknown" (and,
    // for the second and third SID, the first SID's model); forcing overrides the header.
    config.defaultSidModel =
        settings.chip == ChipModel::Mos8580 ? SidConfig::MOS8580 : SidConfig::MOS6581;
    config.forceSidModel = settings.chip != ChipModel::Auto;
    config.defaultC64Model = settings.clock == ClockMode::Ntsc ? SidConfig::NTSC : SidConfig::PAL;
    config.forceC64Model = settings.clock != ClockMode::Auto;
    return config;
}

double cpuClockHz(ClockMode clock)
{
    // libsidplayfp's c64::getCpuFreq(): four times the colour burst, through the VIC-II's
    // divider (PAL-B and NTSC-M).
    return clock == ClockMode::Ntsc ? 3579545.455 * 4.0 / 14.0 : 4433618.75 * 4.0 / 18.0;
}

double cyclesPerSample(const EngineSettings& settings, ClockMode clock, std::uint32_t sampleRate)
{
    // libsidplayfp hands the chips both rates as floats (Player::sidParams()).
    const double cpu = static_cast<float>(cpuClockHz(clock));
    const double rate = static_cast<float>(sampleRate);
    switch (settings.engine) {
    case Engine::ReSid:
        // reSID's cycles_per_sample, rounded to 16 fraction bits: the same for every sampling
        // method, fast ones included (SID::set_sampling_parameters()).
        return std::floor(cpu / rate * 65536.0 + 0.5) / 65536.0;
    case Engine::Lankila:
        // resid-fp keeps cycles_per_sample in a float, for both sampling methods
        // (SIDFP::clock_interpolate() and clock_resample_interpolate()), and the sample
        // phase in a double (lib/cmake/residfp-2011 patches it), so every step is exact:
        // the average step is the float quotient itself.
        return static_cast<float>(static_cast<float>(cpu) / static_cast<float>(rate));
    case Engine::ReSidFp:
        break;
    }
    if (settings.sampling == Sampling::Interpolate) {
        // ZeroOrderResampler: 10 fraction bits, truncated.
        return std::floor(cpu / rate * 1024.0) / 1024.0;
    }
    // TwoPassSincResampler::create(): through an intermediate rate, each pass a
    // SincResampler with its own truncated 10-bit step.
    const double halfFreq = rate > 44000.0 ? 20000.0 : rate * 0.45;
    const double intermediate =
        2.0 * halfFreq + std::sqrt(2.0 * halfFreq * cpu * (rate - 2.0 * halfFreq) / rate);
    const double first = static_cast<int>(cpu / intermediate * 1024.0);
    const double second = static_cast<int>(intermediate / rate * 1024.0);
    return first * second / (1024.0 * 1024.0);
}

void applyAfterLoad(sidplayfp& engine, sidbuilder& builder, const EngineSettings& settings)
{
    // No chips means no tune loaded (load() failed); libsidplayfp's mixer has no case for
    // zero chips and would hit std::unreachable().
    if (engine.installedSIDs() == 0) {
        return;
    }
    engine.initMixer(settings.stereo);
    // Only now are the chips' models known. The builder sets the strength on every chip it
    // made (they rebuild their pulldown tables, cached by libresidfp), and on any it makes
    // later.
    if (auto* residfp = dynamic_cast<ReSIDfpBuilder*>(&builder)) {
        const SidInfo& info = engine.info();
        std::array<ChipModel, 3> chips{};
        const unsigned count = std::min<unsigned>(engine.installedSIDs(), chips.size());
        for (unsigned i = 0; i < count; ++i) {
            chips[i] = info.sidModel(i) == SidTuneInfo::SIDMODEL_8580 ? ChipModel::Mos8580
                                                                      : ChipModel::Mos6581;
        }
        residfp->combinedWaveformsStrength(sidCombinedWaveforms(
            combinedWaveformsFor(settings, std::span<const ChipModel>(chips.data(), count))));
    }
    // The 3.x reSIDfp builder has no filter switch. This one keeps voices out of the
    // filter by masking the routing bits of register $17 as the tune writes it. reSID gets
    // it too, rather than its own enable_filter(false): that one also ignores the 3OFF
    // bit ($D418 bit 7), so a voice 3 a tune keeps silent as a modulation or noise source
    // became audible at full level.
    for (unsigned int chip = 0; chip < engine.installedSIDs(); ++chip) {
        engine.filter(chip, settings.filter);
    }
}

} // namespace flipsid
