// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/engines/engine_factory.h>

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/grue_builder.h>
#include <flipsid/engines/lankila_builder.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/engines/mirror_chip.h>
#include <flipsid/engines/resid_builder.h>
#include <flipsid/engines/sid_write_sink.h>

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
#include <variant>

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

std::unique_ptr<sidbuilder> makeBuilder(const EngineSettings& settings, std::string& error)
{
    if (!isValid(settings, &error)) {
        return nullptr;
    }

    const char* name = engineName(settings.sound.engine()).data();
    if (const auto* v = std::get_if<ReSidFpSettings>(&settings.sound.values)) {
        auto builder = std::make_unique<ReSIDfpBuilder>(name);
        builder->filter6581Curve(v->mos6581.filterCurve);
        builder->filter8580Curve(v->mos8580.filterCurve);
        // Only when changed: a sound at libresidfp's defaults runs exactly as before. Both
        // rebuild the chip's DAC tables (SID::setChipModel()), from the chip's own members
        // and the waveform tables libresidfp builds once, under its lock: per chip, unlike
        // setFilter6581Range(). The DC blocker waits for applyAfterLoad().
        const ReSidFpExperimental defaults;
        if (v->experimental.dacLeakage != defaults.dacLeakage) {
            builder->dacLeakage(v->experimental.dacLeakage);
        }
        if (v->experimental.offset6581 != defaults.offset6581) {
            builder->offset6581(v->experimental.offset6581);
        }
        return builder;
    }
    if (const auto* v = std::get_if<ReSidSettings>(&settings.sound.values)) {
        auto builder = std::make_unique<ReSIDBuilder>(name);
        builder->bias6581(v->mos6581.bias);
        builder->bias8580(v->mos8580.bias);
        builder->fastSampling(v->fastSampling);
        builder->dither(v->dither);
        builder->passband(v->passband);
        builder->resamplerGain(v->resamplerGain);
        builder->externalFilter(v->externalFilter);
        return builder;
    }
    if (const auto* v = std::get_if<LankilaSettings>(&settings.sound.values)) {
        auto builder = std::make_unique<LankilaBuilder>(name);
        builder->filter6581(v->mos6581);
        builder->filter8580(v->mos8580);
        return builder;
    }
    if (const auto* v = std::get_if<GrueSettings>(&settings.sound.values)) {
        auto builder = std::make_unique<GrueBuilder>(name);
        builder->values6581(v->mos6581);
        builder->values8580(v->mos8580);
        return builder;
    }
    error = "unknown engine";
    return nullptr;
}

SidConfig makeSidConfig(const EngineSettings& settings, sidbuilder* builder)
{
    SidConfig config;
    config.frequency = settings.sampleRate;
    config.samplingMethod = settings.sound.sampling == Sampling::Interpolate
                                ? SidConfig::INTERPOLATE
                                : SidConfig::RESAMPLE_INTERPOLATE;
    config.sidEmulation = builder;
    config.digiBoost = settings.sound.digiBoost;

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
    switch (settings.sound.engine()) {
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
        // libresidfp's resamplers keep the step in 30 fraction bits, rounded (our patch in
        // lib/cmake/libresidfp, #440; 1.2.2's own 10 truncated bits made it 218 ppm short
        // at 48 kHz), for one pass (Interpolate) or two through an intermediate rate
        // (Resample): both within 0.001 ppm of the quotient, so the quotient it is. The
        // roundings of the two passes cancel in the sample count over any run longer than
        // a second.
        return cpu / rate;
    case Engine::Grue:
        // reSIDfp-grue's resamplers carry the step's fraction in a 32-bit accumulator
        // (SincResampler, ZeroOrderResampler), so their average step is the quotient too.
        return cpu / rate;
    }
    return cpu / rate;
}

namespace {
void applyResidfpAfterLoad(sidbuilder& builder, const SidSound& sound,
                           std::span<const ChipModel> chips);
} // namespace

void applyAfterLoad(sidplayfp& engine, sidbuilder& builder, const EngineSettings& settings)
{
    // No chips means no tune loaded (load() failed); libsidplayfp's mixer has no case for
    // zero chips and would hit std::unreachable().
    if (engine.installedSIDs() == 0) {
        return;
    }
    // The stereo mix is the app's (the Output panel's), not the profile's.
    engine.initMixer(settings.stereo);
    // Only now are the chips' models known.
    const SidInfo& info = engine.info();
    std::array<ChipModel, 3> chips{};
    const unsigned count = std::min(engine.installedSIDs(), static_cast<unsigned>(chips.size()));
    for (unsigned i = 0; i < count; ++i) {
        chips[i] = info.sidModel(i) == SidTuneInfo::SIDMODEL_8580 ? ChipModel::Mos8580
                                                                  : ChipModel::Mos6581;
    }
    // Behind a write tee or a dual SID mirror the reSIDfp builder is the wrapped one.
    applyResidfpAfterLoad(engineBuilder(builder), settings.sound,
                          std::span<const ChipModel>(chips.data(), count));
    // A dual SID mirror's second chip has a builder of its own, with its own sound.
    if (const sidbuilder* mirror = findMirror(builder)) {
        const ChipModel second = mirrorSecondModel(*mirror);
        applyResidfpAfterLoad(*mirrorSecondBuilder(*mirror),
                              settings.dualChip != ChipModel::Auto ? settings.dualSound
                                                                   : settings.sound,
                              std::span<const ChipModel>(&second, 1));
    }
    // The 3.x reSIDfp builder has no filter switch. This one keeps voices out of the
    // filter by masking the routing bits of register $17 as the tune writes it. reSID gets
    // it too, rather than its own enable_filter(false): that one also ignores the 3OFF
    // bit ($D418 bit 7), so a voice 3 a tune keeps silent as a modulation or noise source
    // became audible at full level.
    for (unsigned int chip = 0; chip < engine.installedSIDs(); ++chip) {
        engine.filter(chip, settings.sound.filter);
    }
}

namespace {

void applyResidfpAfterLoad(sidbuilder& builder, const SidSound& sound,
                           std::span<const ChipModel> chips)
{
    // The builder sets the strength on every chip it made (they rebuild their pulldown
    // tables, cached by libresidfp), and on any it makes later.
    const auto* values = std::get_if<ReSidFpSettings>(&sound.values);
    if (auto* residfp = dynamic_cast<ReSIDfpBuilder*>(&builder); residfp != nullptr && values) {
        residfp->combinedWaveformsStrength(
            sidCombinedWaveforms(combinedWaveformsFor(*values, chips)));
        // Only now, when the chips have their clock: libresidfp 1.2.2's ExternalFilter
        // works its coefficients out from a clock frequency it leaves uninitialised until
        // then (ExternalFilter.h), so the builder's create(), which runs before, would
        // compute from garbage (put right again by the clock, but undefined). The builder
        // keeps the value for chips a later load() creates, which would hit that; a session
        // loads once. Only when changed, like the DAC values in makeBuilder(). Per chip.
        if (values->experimental.dcbRes != ReSidFpExperimental{}.dcbRes) {
            residfp->dcbRes(values->experimental.dcbRes);
        }
    }
}

} // namespace

} // namespace flipsid
