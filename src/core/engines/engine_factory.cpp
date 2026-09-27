// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/engines/engine_factory.h>

#include <flipsid/engines/resid_builder.h>

#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <memory>
#include <string>
#include <utility>

namespace flipsid {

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
    return true;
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
        builder->bias(settings.residBias6581);
        builder->fastSampling(settings.fastSampling);
        builder->dither(settings.dither);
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

void applyAfterLoad(sidplayfp& engine, const EngineSettings& settings)
{
    // No chips means no tune loaded (load() failed); libsidplayfp's mixer has no case for
    // zero chips and would hit std::unreachable().
    if (engine.installedSIDs() == 0) {
        return;
    }
    engine.initMixer(settings.stereo);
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
