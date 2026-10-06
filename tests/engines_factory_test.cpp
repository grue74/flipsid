// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/engines: EngineSettings validation and how the factory maps them onto libsidplayfp.

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_builder.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/engines/resid_builder.h>

#include <doctest/doctest.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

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
    CHECK_FALSE(classic.lankilaFilter);

    CHECK(engineName(Engine::Lankila) == "Lankila");
    constexpr EngineCaps lankila = engineCaps(Engine::Lankila);
    CHECK(lankila.lankilaFilter);
    CHECK_FALSE(lankila.dither);
    CHECK_FALSE(lankila.fastSampling);
    CHECK_FALSE(lankila.bias);
    CHECK_FALSE(lankila.filterCurves);
    CHECK_FALSE(lankila.combinedWaveforms);
}

TEST_CASE("EngineSettings compare by value")
{
    EngineSettings a;
    EngineSettings b;
    CHECK(a == b);
    b.sound = defaultSound(Engine::ReSid);
    CHECK_FALSE(a == b);
    a.sound = defaultSound(Engine::ReSid);
    CHECK(a == b);
    std::get<ReSidSettings>(b.sound.values).dither = true;
    CHECK_FALSE(a == b);
}

TEST_CASE("sameSound ignores the sample rate only")
{
    EngineSettings a;
    EngineSettings b;
    b.sampleRate = 44100;
    CHECK(sameSound(a, b));
    b.stereo = false; // the app's setting: mixes multi-SID tunes differently
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.clock = ClockMode::Ntsc; // the app's forced clock
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.sound = defaultSound(Engine::ReSid);
    CHECK_FALSE(sameSound(a, b));
    b = a;
    std::get<ReSidFpSettings>(b.sound.values).mos6581.filterCurve = 0.25;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    std::get<ReSidFpSettings>(b.sound.values).mos8580.combinedWaveforms = CombinedWaveforms::Weak;
    CHECK_FALSE(sameSound(a, b));
    // A preset's name alone changes nothing audible, but the UI shows what the playing
    // session was made with, so it counts.
    b = a;
    std::get<ReSidFpSettings>(b.sound.values).preset6581 = Preset6581::Custom;
    CHECK_FALSE(sameSound(a, b));
    b = a;
    b.sound.digiBoost = true;
    CHECK_FALSE(sameSound(a, b));
}

TEST_CASE("isValid checks the numeric ranges of the sound's own engine")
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
        auto& v = std::get<ReSidFpSettings>(settings.sound.values);
        v.mos6581.filterCurve = 1.0;
        v.mos8580.filterCurve = 0.0;
        CHECK(isValid(settings));
        v.mos6581.filterCurve = 1.01;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581") != std::string::npos);
        v.mos6581.filterCurve = 0.5;
        v.mos8580.filterCurve = nan;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580") != std::string::npos);
    }
    SUBCASE("6581 bias")
    {
        settings.sound = defaultSound(Engine::ReSid);
        auto& v = std::get<ReSidSettings>(settings.sound.values);
        v.mos6581.bias = -maxResidBias6581;
        CHECK(isValid(settings));
        v.mos6581.bias = maxResidBias6581 + 1.0;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581 filter bias") != std::string::npos);
        v.mos6581.bias = nan;
        CHECK_FALSE(isValid(settings));
    }
    SUBCASE("8580 bias")
    {
        // VICE's range for SidResid8580FilterBias.
        CHECK(maxResidBias8580 == 5000.0);
        settings.sound = defaultSound(Engine::ReSid);
        auto& v = std::get<ReSidSettings>(settings.sound.values);
        v.mos8580.bias = maxResidBias8580;
        CHECK(isValid(settings));
        v.mos8580.bias = -maxResidBias8580 - 1.0;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580 filter bias") != std::string::npos);
        v.mos8580.bias = nan;
        CHECK_FALSE(isValid(settings));
    }
    SUBCASE("Lankila values")
    {
        settings.sound = defaultSound(Engine::Lankila);
        auto& lankila = std::get<LankilaSettings>(settings.sound.values);
        // Every value at both ends passes, and just outside them and NaN fail, naming it.
        struct Value6581 {
            double Lankila6581::*value;
            ValueRange range;
            std::string_view name;
        };
        const LankilaRanges6581& r = lankilaRanges6581;
        const Value6581 values6581[] = {
            {&Lankila6581::attenuation, r.attenuation, "attenuation"},
            {&Lankila6581::distortionNonlinearity, r.distortionNonlinearity, "distortion"},
            {&Lankila6581::voiceNonlinearity, r.voiceNonlinearity, "voice nonlinearity"},
            {&Lankila6581::baseResistance, r.baseResistance, "base resistance"},
            {&Lankila6581::offset, r.offset, "offset"},
            {&Lankila6581::steepness, r.steepness, "steepness"},
            {&Lankila6581::minimumFetResistance, r.minimumFetResistance, "FET"},
        };
        for (const Value6581& value : values6581) {
            CAPTURE(value.name);
            const Lankila6581 defaults;
            CHECK(defaults.*value.value >= value.range.min);
            CHECK(defaults.*value.value <= value.range.max);
            for (const double ok : {value.range.min, value.range.max}) {
                lankila.mos6581 = defaults;
                lankila.mos6581.*value.value = ok;
                CHECK(isValid(settings));
            }
            const double outside[] = {value.range.min - std::abs(value.range.min) * 0.01 - 1e-9,
                                      value.range.max + std::abs(value.range.max) * 0.01, nan};
            for (const double bad : outside) {
                lankila.mos6581 = defaults;
                lankila.mos6581.*value.value = bad;
                CHECK_FALSE(isValid(settings, &why));
                CHECK(why.find("Lankila 6581") != std::string::npos);
                CHECK(why.find(value.name) != std::string::npos);
            }
            lankila.mos6581 = defaults;
        }
        const LankilaRanges8580& r8580 = lankilaRanges8580;
        lankila.mos8580 = {.k = r8580.k.max, .b = r8580.b.min};
        CHECK(isValid(settings));
        lankila.mos8580 = {.k = r8580.k.min, .b = r8580.b.max};
        CHECK(isValid(settings));
        lankila.mos8580.b = -1.0; // a negative cutoff makes the 8580 filter unstable
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("Lankila 8580 b") != std::string::npos);
        lankila.mos8580 = {.k = nan, .b = 20.0};
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("Lankila 8580 k") != std::string::npos);
        // The range text is readable: "100000..1e+08", not 100000000.000000.
        lankila.mos8580 = {};
        lankila.mos6581.distortionNonlinearity = 0.0;
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("100000..1e+08") != std::string::npos);
    }
    SUBCASE("Lankila presets")
    {
        settings.sound = defaultSound(Engine::Lankila);
        auto& lankila = std::get<LankilaSettings>(settings.sound.values);
        lankila.preset6581 = LankilaPreset::Custom;
        lankila.preset8580 = LankilaPreset::Custom;
        CHECK(isValid(settings));
        lankila.preset6581 = static_cast<LankilaPreset>(lankilaPresets6581().size() - 1);
        lankila.preset8580 = static_cast<LankilaPreset>(lankilaPresets8580().size() - 1);
        CHECK(isValid(settings));
        lankila.preset6581 = static_cast<LankilaPreset>(lankilaPresets6581().size());
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("Lankila 6581 preset") != std::string::npos);
        lankila.preset6581 = LankilaPreset::Default;
        lankila.preset8580 = static_cast<LankilaPreset>(lankilaPresets8580().size());
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("Lankila 8580 preset") != std::string::npos);
    }
    SUBCASE("enums")
    {
        auto& v = std::get<ReSidFpSettings>(settings.sound.values);
        v.mos6581.combinedWaveforms = CombinedWaveforms::Strong;
        v.mos8580.combinedWaveforms = CombinedWaveforms::Weak;
        v.preset6581 = Preset6581::Custom;
        v.preset8580 = Preset8580::R5Soasc;
        CHECK(isValid(settings));
        v.mos8580.combinedWaveforms = static_cast<CombinedWaveforms>(3);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("combined waveforms") != std::string::npos);
        v.mos8580.combinedWaveforms = CombinedWaveforms::Average;
        v.preset6581 = static_cast<Preset6581>(5);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("6581 preset") != std::string::npos);
        v.preset6581 = Preset6581::Default;
        v.preset8580 = static_cast<Preset8580>(3);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580 preset") != std::string::npos);
        settings.sound = defaultSound(Engine::ReSid);
        std::get<ReSidSettings>(settings.sound.values).preset8580 = static_cast<Preset8580>(3);
        CHECK_FALSE(isValid(settings, &why));
        CHECK(why.find("8580 preset") != std::string::npos);
    }
}

TEST_CASE("reSIDfp's combined waveforms follow the tune's chips")
{
    // One strength for all of a tune's chips (the builder sets it on each): the 8580's only
    // when there's no 6581.
    ReSidFpSettings settings;
    settings.mos6581.combinedWaveforms = CombinedWaveforms::Strong;
    settings.mos8580.combinedWaveforms = CombinedWaveforms::Weak;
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
        settings.sound.sampling = Sampling::Interpolate;
        settings.sampleRate = 44100;
        settings.sound.digiBoost = true;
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
        settings.sound = defaultSound(Engine::ReSidFp);
        const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
        REQUIRE(builder != nullptr);
        CHECK(dynamic_cast<ReSIDfpBuilder*>(builder.get()) != nullptr);
        CHECK(std::string(builder->name()) == "reSIDfp");
    }
    SUBCASE("reSID")
    {
        settings.sound = defaultSound(Engine::ReSid);
        const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
        REQUIRE(builder != nullptr);
        CHECK(dynamic_cast<ReSIDBuilder*>(builder.get()) != nullptr);
        CHECK(std::string(builder->name()) == "reSID");
        const std::string credits = builder->credits();
        CHECK(credits.find("Dag Lem") != std::string::npos);
        CHECK(credits.find("1.0-pre2") != std::string::npos);
        CHECK(builder->usedDevices() == 0); // chips come with the tune
    }
    SUBCASE("Lankila")
    {
        settings.sound = defaultSound(Engine::Lankila);
        const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
        REQUIRE(builder != nullptr);
        CHECK(dynamic_cast<LankilaBuilder*>(builder.get()) != nullptr);
        CHECK(std::string(builder->name()) == "Lankila");
        const std::string credits = builder->credits();
        CHECK(credits.find("Lankila") != std::string::npos);
        CHECK(credits.find("0.16vice") != std::string::npos);
        CHECK(builder->usedDevices() == 0);
    }
    SUBCASE("invalid settings")
    {
        settings.sampleRate = 1000;
        CHECK(makeBuilder(settings, error) == nullptr);
        CHECK_FALSE(error.empty());
        settings.sampleRate = 48000;
        settings.sound = defaultSound(Engine::Lankila);
        std::get<LankilaSettings>(settings.sound.values).mos8580.b = -5.0;
        error.clear();
        CHECK(makeBuilder(settings, error) == nullptr);
        CHECK(error.find("Lankila 8580 b") != std::string::npos);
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
