// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/engines: EngineSettings validation and how the factory maps them onto libsidplayfp.

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/resid_builder.h>

#include <doctest/doctest.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <array>
#include <limits>
#include <memory>
#include <string>

namespace flipsid {
namespace {

TEST_CASE("engines have names and say what they support")
{
    CHECK(engineName(Engine::ReSidFp) == "reSIDfp");
    CHECK(engineName(Engine::ReSid) == "reSID");

    constexpr EngineCaps fp = engineCaps(Engine::ReSidFp);
    CHECK(fp.filterCurves);
    CHECK(fp.combinedWaveforms);
    CHECK_FALSE(fp.dither);
    CHECK_FALSE(fp.fastSampling);
    CHECK_FALSE(fp.bias);

    constexpr EngineCaps classic = engineCaps(Engine::ReSid);
    CHECK(classic.dither);
    CHECK(classic.fastSampling);
    CHECK(classic.bias);
    CHECK_FALSE(classic.filterCurves);
    CHECK_FALSE(classic.combinedWaveforms);
}

TEST_CASE("EngineSettings compare by value")
{
    EngineSettings a;
    EngineSettings b;
    CHECK(a == b);
    b.dither = true;
    CHECK_FALSE(a == b);
}

TEST_CASE("sameSound ignores only the sample rate")
{
    EngineSettings a;
    EngineSettings b;
    b.sampleRate = 44100;
    CHECK(sameSound(a, b));
    b.stereo = false; // mixes multi-SID tunes differently
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.engine = Engine::ReSid;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.filter6581Curve = 0.25;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.residBias8580 = -500.0;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.combinedWaveforms6581 = CombinedWaveforms::Strong;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.combinedWaveforms8580 = CombinedWaveforms::Weak;
    CHECK_FALSE(sameSound(a, b));
    // A preset's name alone changes nothing audible, but the UI shows what the playing
    // session was made with, so it counts.
    b = a;
    b.preset6581 = Preset6581::Custom;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.preset8580 = Preset8580::Custom;
    CHECK_FALSE(sameSound(a, b));
}

TEST_CASE("isValid checks the numeric ranges")
{
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    std::string why;
    EngineSettings settings;
    CHECK(isValid(settings, &why));

    SUBCASE("sample rate")
    {
        settings.sampleRate = minSampleRate;
        CHECK(isValid(settings));
        settings.sampleRate = maxSampleRate;
        CHECK(isValid(settings));
        settings.sampleRate = minSampleRate - 1;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("sample rate") != std::string::npos);
        settings.sampleRate = maxSampleRate + 1;
        CHECK_FALSE(isValid(settings));
    }
    SUBCASE("filter curves")
    {
        settings.filter6581Curve = 1.0;
        settings.filter8580Curve = 0.0;
        CHECK(isValid(settings));
        settings.filter6581Curve = 1.01;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581") != std::string::npos);
        settings.filter6581Curve = 0.5;
        settings.filter8580Curve = nan;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580") != std::string::npos);
    }
    SUBCASE("6581 bias")
    {
        settings.residBias6581 = -maxResidBias6581;
        CHECK(isValid(settings));
        settings.residBias6581 = maxResidBias6581 + 1.0;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581 filter bias") != std::string::npos);
        settings.residBias6581 = nan;
        CHECK_FALSE(isValid(settings));
    }
    SUBCASE("8580 bias")
    {
        // VICE's range for SidResid8580FilterBias.
        CHECK(maxResidBias8580 == 5000.0);
        settings.residBias8580 = maxResidBias8580;
        CHECK(isValid(settings));
        settings.residBias8580 = -maxResidBias8580 - 1.0;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580 filter bias") != std::string::npos);
        settings.residBias8580 = nan;
        CHECK_FALSE(isValid(settings));
    }
    SUBCASE("enums")
    {
        settings.combinedWaveforms6581 = CombinedWaveforms::Strong;
        settings.combinedWaveforms8580 = CombinedWaveforms::Weak;
        settings.preset6581 = Preset6581::Custom;
        settings.preset8580 = Preset8580::R5Soasc;
        CHECK(isValid(settings));
        settings.combinedWaveforms8580 = static_cast<CombinedWaveforms>(3);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("combined waveforms") != std::string::npos);
        settings.combinedWaveforms8580 = CombinedWaveforms::Average;
        settings.preset6581 = static_cast<Preset6581>(5);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581 preset") != std::string::npos);
        settings.preset6581 = Preset6581::Default;
        settings.preset8580 = static_cast<Preset8580>(3);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580 preset") != std::string::npos);
    }
}

TEST_CASE("reSIDfp's combined waveforms follow the tune's chips")
{
    // One strength for all of a tune's chips (the builder sets it on each): the 8580's only
    // when there's no 6581.
    EngineSettings settings;
    settings.combinedWaveforms6581 = CombinedWaveforms::Strong;
    settings.combinedWaveforms8580 = CombinedWaveforms::Weak;
    constexpr ChipModel sid6581 = ChipModel::Mos6581;
    constexpr ChipModel sid8580 = ChipModel::Mos8580;
    CHECK(combinedWaveformsFor(settings, std::array{sid6581}) == CombinedWaveforms::Strong);
    CHECK(combinedWaveformsFor(settings, std::array{sid8580}) == CombinedWaveforms::Weak);
    CHECK(combinedWaveformsFor(settings, std::array{sid8580, sid8580, sid8580}) ==
          CombinedWaveforms::Weak);
    CHECK(combinedWaveformsFor(settings, std::array{sid8580, sid6581}) ==
          CombinedWaveforms::Strong);
    // No chips: libsidplayfp's default model.
    CHECK(combinedWaveformsFor(settings, {}) == CombinedWaveforms::Strong);
}

TEST_CASE("makeSidConfig maps the settings")
{
    ReSIDfpBuilder builder("test");
    EngineSettings settings;

    SUBCASE("defaults follow the tune")
    {
        const SidConfig config = makeSidConfig(settings, &builder);
        CHECK(config.sidEmulation == &builder);
        CHECK(config.frequency == 48000);
        CHECK(config.samplingMethod == SidConfig::RESAMPLE_INTERPOLATE);
        CHECK(config.defaultSidModel == SidConfig::MOS6581);
        CHECK_FALSE(config.forceSidModel);
        CHECK(config.defaultC64Model == SidConfig::PAL);
        CHECK_FALSE(config.forceC64Model);
        CHECK_FALSE(config.digiBoost);
        // Untouched: libsidplayfp's random power-on delay. (A copy: SidConfig only
        // declares the constant, so binding it to CHECK's reference wouldn't link.)
        constexpr unsigned randomDelay = SidConfig::DEFAULT_POWER_ON_DELAY;
        CHECK(config.powerOnDelay == randomDelay);
    }
    SUBCASE("explicit choices are forced")
    {
        settings.chip = ChipModel::Mos8580;
        settings.clock = ClockMode::Ntsc;
        settings.sampling = Sampling::Interpolate;
        settings.sampleRate = 44100;
        settings.digiBoost = true;
        const SidConfig config = makeSidConfig(settings, &builder);
        CHECK(config.defaultSidModel == SidConfig::MOS8580);
        CHECK(config.forceSidModel);
        CHECK(config.defaultC64Model == SidConfig::NTSC);
        CHECK(config.forceC64Model);
        CHECK(config.samplingMethod == SidConfig::INTERPOLATE);
        CHECK(config.frequency == 44100);
        CHECK(config.digiBoost);
    }
    SUBCASE("forced 6581 and PAL")
    {
        settings.chip = ChipModel::Mos6581;
        settings.clock = ClockMode::Pal;
        const SidConfig config = makeSidConfig(settings, &builder);
        CHECK(config.defaultSidModel == SidConfig::MOS6581);
        CHECK(config.forceSidModel);
        CHECK(config.defaultC64Model == SidConfig::PAL);
        CHECK(config.forceC64Model);
    }
}

TEST_CASE("makeBuilder makes the engine's builder")
{
    std::string error;
    EngineSettings settings;

    SUBCASE("reSIDfp")
    {
        settings.engine = Engine::ReSidFp;
        const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
        REQUIRE(builder != nullptr);
        CHECK(dynamic_cast<ReSIDfpBuilder*>(builder.get()) != nullptr);
        CHECK(std::string(builder->name()) == "reSIDfp");
    }
    SUBCASE("reSID")
    {
        settings.engine = Engine::ReSid;
        const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
        REQUIRE(builder != nullptr);
        CHECK(dynamic_cast<ReSIDBuilder*>(builder.get()) != nullptr);
        CHECK(std::string(builder->name()) == "reSID");
        const std::string credits = builder->credits();
        CHECK(credits.find("Dag Lem") != std::string::npos);
        CHECK(credits.find("1.0-pre2") != std::string::npos);
        CHECK(builder->usedDevices() == 0); // chips come with the tune
    }
    SUBCASE("invalid settings")
    {
        settings.sampleRate = 1000;
        CHECK(makeBuilder(settings, error) == nullptr);
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("applyAfterLoad leaves an engine without a tune alone")
{
    // libsidplayfp's mixer has no case for zero chips (std::unreachable()), so this
    // would crash if applyAfterLoad() set it up after a failed load().
    ReSIDfpBuilder builder("test");
    sidplayfp engine;
    applyAfterLoad(engine, builder, EngineSettings{});
    CHECK(engine.installedSIDs() == 0);
}

} // namespace
} // namespace flipsid
