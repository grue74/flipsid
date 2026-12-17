// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the reSIDfp-grue engine (the VICE fork's libresidfp, grue_builder.h) and its
// chip profiles (grue_presets.h) render the hand-made PSIDs in tests/fixtures/psid_fixture.h:
// in tune, at about reSIDfp's level, the same every time, each profile changing its own
// model's sound only, and chips with different profiles on several threads at once (every
// 6581 has its own filter model) as they sound alone.

#include "fixtures/engine_fixture.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/grue_presets.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/sidplayfp.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

constexpr unsigned sampleRate = 48000;
constexpr std::size_t halfSecond = sampleRate / 2;

std::span<const short> steady(const std::vector<short>& samples)
{
    return std::span<const short>(samples).subspan(sampleRate / 10);
}

EngineSettings grueSettings(ChipModel chip, Sampling sampling = Sampling::Resample)
{
    EngineSettings settings = monoSettings(Engine::Grue, sampling);
    settings.chip = chip;
    return settings;
}

GrueSettings& grueOf(EngineSettings& settings)
{
    return std::get<GrueSettings>(settings.sound.values);
}

GruePreset presetFor(std::string_view key)
{
    const std::optional<GruePreset> preset = gruePresetFromKey(ChipModel::Mos6581, key);
    REQUIRE(preset.has_value());
    return *preset;
}

std::string modelName(ChipModel chip)
{
    return chip == ChipModel::Mos8580 ? "8580" : "6581";
}

std::vector<std::uint8_t> filteredSawTone(std::uint16_t flags = palMos6581)
{
    PsidOptions options;
    options.init = filteredSawToneInit;
    options.flags = flags;
    return makePsid(options);
}

TEST_CASE("reSIDfp-grue plays the saw tone on both models with both sampling methods")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Sampling sampling : {Sampling::Resample, Sampling::Interpolate}) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = modelName(chip) +
                                     (sampling == Sampling::Resample ? " resample" : " interpolate");
            CAPTURE(name);
            const RenderResult result = renderPsid(file, grueSettings(chip, sampling), halfSecond);
            CHECK(result.sids == 1);
            const double rms = acRms(steady(result.samples));
            MESSAGE(name << ": RMS " << rms << ", set up in " << result.setupSeconds << " s");
            CHECK(rms > 1000.0);
            CHECK(estimateFrequency(steady(result.samples), sampleRate) ==
                  doctest::Approx(sawToneFrequency).epsilon(0.01));
        }
    }
}

TEST_CASE("reSIDfp-grue plays at about reSIDfp's level on both models")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        CAPTURE(modelName(chip));
        EngineSettings settings = grueSettings(chip);
        const double grue = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        settings.sound = defaultSound(Engine::ReSidFp);
        const double residfp = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        const double db = 20.0 * std::log10(grue / residfp);
        MESSAGE(modelName(chip) << ": reSIDfp-grue is " << db << " dB against reSIDfp");
        CHECK(std::abs(db) < 2.0);
    }
}

TEST_CASE("reSIDfp-grue renders the same every time")
{
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        CAPTURE(modelName(chip));
        const std::vector<std::uint8_t> file =
            filteredSawTone(chip == ChipModel::Mos8580 ? palMos8580 : palMos6581);
        EngineSettings settings = grueSettings(chip);
        if (chip == ChipModel::Mos6581) {
            applyGruePreset(grueOf(settings), chip, presetFor("grue-6581r4ar-3488"));
        }
        const RenderResult first = renderPsid(file, settings, halfSecond);
        const RenderResult second = renderPsid(file, settings, halfSecond);
        CHECK(first.samples == second.samples);
    }
}

TEST_CASE("every reSIDfp-grue chip profile changes the 6581's filtered sound")
{
    const std::vector<std::uint8_t> file = filteredSawTone();
    const std::vector<short> stock =
        renderPsid(file, grueSettings(ChipModel::Mos6581), halfSecond).samples;
    std::set<std::vector<short>> seen{stock};
    for (std::size_t i = 1; i < gruePresets6581().size(); ++i) {
        const GruePresetInfo& preset = gruePresets6581()[i];
        CAPTURE(preset.key);
        EngineSettings settings = grueSettings(ChipModel::Mos6581);
        applyGruePreset(grueOf(settings), ChipModel::Mos6581, static_cast<GruePreset>(i));
        const std::vector<short> samples = renderPsid(file, settings, halfSecond).samples;
        CHECK(acRms(steady(samples)) > 300.0);
        // Each chip is a sound of its own.
        CHECK(seen.insert(samples).second);
    }
}

TEST_CASE("reSIDfp-grue's SX-64 caps lower the 6581's lowpass")
{
    // 2200 pF instead of 470 pF: the same cutoff register cuts about 4.7 times lower, so
    // less of the saw's harmonics get through the lowpass.
    const std::vector<std::uint8_t> file = filteredSawTone();
    EngineSettings settings = grueSettings(ChipModel::Mos6581);
    applyGruePreset(grueOf(settings), ChipModel::Mos6581, presetFor("trurl-6581-4383-sx64"));
    REQUIRE(grueOf(settings).mos6581.oldCaps == 1);
    const std::vector<short> sx64 = renderPsid(file, settings, halfSecond).samples;
    grueOf(settings).mos6581.oldCaps = 0;
    const std::vector<short> c64 = renderPsid(file, settings, halfSecond).samples;
    const double sx64Rms = acRms(steady(sx64));
    const double c64Rms = acRms(steady(c64));
    MESSAGE("2200 pF: RMS " << sx64Rms << ", 470 pF: RMS " << c64Rms);
    CHECK(sx64 != c64);
    CHECK(sx64Rms < c64Rms);
}

TEST_CASE("every reSIDfp-grue 8580 chip profile is VICE's, and a sound of its own")
{
    // The VICE fork's 8580 chip profiles (sidfilterpresets.c): cutoff curve, resonance,
    // filter-switch DC and sample level.
    struct Expected {
        std::string_view key;
        int filterCurve, resonance, switchDc, sampleLevel;
    };
    constexpr Expected expected[] = {
        {"default", 500, 1000, -205, 0},           {"average-8580", 514, 974, -137, 34},
        {"grue-8580r5-5092", 500, 1000, -205, 40}, {"grue-8580r5-3488", 516, 1000, 0, 31},
        {"rixa-8580r5-0689", 552, 770, -205, 33},  {"trurl-8580r5-1489", 500, 1100, -205, 25},
    };
    REQUIRE(gruePresets8580().size() == std::size(expected));
    CHECK(gruePresets8580()[0].values8580 == Grue8580{});

    const std::vector<std::uint8_t> file = filteredSawTone(palMos8580);
    std::set<std::vector<short>> seen;
    for (std::size_t i = 0; i < std::size(expected); ++i) {
        const GruePresetInfo& p = gruePresets8580()[i];
        CAPTURE(p.key);
        CHECK(p.key == expected[i].key);
        CHECK(gruePresetFromKey(ChipModel::Mos8580, p.key) == static_cast<GruePreset>(i));
        CHECK(p.values8580.filterCurve == expected[i].filterCurve);
        CHECK(p.values8580.resonance == expected[i].resonance);
        CHECK(p.values8580.switchDc == expected[i].switchDc);
        CHECK(p.values8580.sampleLevel == expected[i].sampleLevel);
        CHECK(p.values8580.combinedStrength == 1);

        EngineSettings settings = grueSettings(ChipModel::Mos8580);
        applyGruePreset(grueOf(settings), ChipModel::Mos8580, static_cast<GruePreset>(i));
        CHECK(grueOf(settings).preset8580 == static_cast<GruePreset>(i));
        CHECK(grueOf(settings).mos8580 == p.values8580);
        std::string why;
        CHECK_MESSAGE(isValid(settings.sound, &why), why);
        const std::vector<short> samples = renderPsid(file, settings, halfSecond).samples;
        CHECK(acRms(steady(samples)) > 300.0);
        CHECK(seen.insert(samples).second);
    }
    // The 6581's keys aren't the 8580's.
    CHECK_FALSE(gruePresetFromKey(ChipModel::Mos8580, "grue-6581r4ar-3488").has_value());
    CHECK_FALSE(gruePresetFromKey(ChipModel::Mos6581, "grue-8580r5-5092").has_value());
}

TEST_CASE("reSIDfp-grue 6581 profiles leave the 8580 alone")
{
    // A 6581 profile on a sound that plays an 8580 tune (chip Auto): the 8580 doesn't use it.
    const std::vector<std::uint8_t> file = filteredSawTone(palMos8580);
    EngineSettings settings = monoSettings(Engine::Grue);
    const std::vector<short> plain = renderPsid(file, settings, halfSecond).samples;
    applyGruePreset(grueOf(settings), ChipModel::Mos6581, presetFor("grue-6581r4ar-3488"));
    CHECK(renderPsid(file, settings, halfSecond).samples == plain);
}

// Every input routed into the filter ($D417 = $0F) and no filter mode ($D418 = $0F): the
// mixer has no inputs at all, and its table for that has one entry.
constexpr PokeWrite allRoutedNoModeInit[] = {
    {0xD418, 0x0F}, {0xD417, 0x0F}, {0xD415, 0x00}, {0xD416, 0x10}, {0xD400, 0x45},
    {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
};

TEST_CASE("reSIDfp-grue plays a chip with every input routed and no filter mode")
{
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string name = modelName(chip);
        CAPTURE(name);
        PsidOptions options;
        options.init = allRoutedNoModeInit;
        options.flags = chip == ChipModel::Mos8580 ? palMos8580 : palMos6581;
        const RenderResult result = renderPsid(makePsid(options), grueSettings(chip), halfSecond);
        CHECK(result.sids == 1);
        CHECK(result.samples.size() == halfSecond);
    }
}

TEST_CASE("reSIDfp-grue chips with different profiles render the same on threads as alone")
{
    // Each 6581 has its own filter model (grue_emu.h): the VICE fork's shared one would let
    // one engine's profile change another's sound mid-render.
    const std::vector<std::uint8_t> file = filteredSawTone();
    const std::string_view keys[] = {"grue-6581r4ar-3488", "trurl-6581r4ar-3789",
                                     "grue-6581-1283", "default"};
    std::vector<EngineSettings> settings;
    std::vector<std::vector<short>> alone;
    for (const std::string_view key : keys) {
        EngineSettings s = grueSettings(ChipModel::Mos6581);
        applyGruePreset(grueOf(s), ChipModel::Mos6581, presetFor(key));
        settings.push_back(s);
        alone.push_back(renderPsid(file, s, halfSecond).samples);
    }
    std::vector<std::vector<short>> together(settings.size());
    {
        std::vector<std::jthread> threads;
        for (std::size_t i = 0; i < settings.size(); ++i) {
            threads.emplace_back([&, i] {
                together[i] = renderPsid(file, settings[i], halfSecond).samples;
            });
        }
    }
    for (std::size_t i = 0; i < settings.size(); ++i) {
        CAPTURE(keys[i]);
        CHECK(together[i] == alone[i]);
    }
}

TEST_CASE("reSIDfp-grue chip profiles: keys, names and values")
{
    const auto presets = gruePresets6581();
    REQUIRE(presets.size() == 26);
    CHECK(presets[0].key == "default");
    CHECK(presets[0].values == Grue6581{});
    std::set<std::string_view> keys;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        const GruePresetInfo& p = presets[i];
        CAPTURE(p.key);
        CHECK(keys.insert(p.key).second);
        CHECK(gruePresetFromKey(ChipModel::Mos6581, p.key) == static_cast<GruePreset>(i));
        CHECK(gruePresetName(ChipModel::Mos6581, static_cast<GruePreset>(i)) == p.name);
        GrueSettings settings;
        applyGruePreset(settings, ChipModel::Mos6581, static_cast<GruePreset>(i));
        SidSound sound;
        sound.values = settings;
        std::string why;
        CHECK_MESSAGE(isValid(sound, &why), why);
        if (i > 0) {
            CHECK(p.values != Grue6581{});
        }
    }
    CHECK(gruePresetFromKey(ChipModel::Mos6581, "GRUE-6581R4AR-3488").has_value());
    CHECK_FALSE(gruePresetFromKey(ChipModel::Mos6581, "custom").has_value());
    CHECK(gruePresetFromKey(ChipModel::Mos8580, "default") == GruePreset::Default);
    CHECK_FALSE(gruePresetFromKey(ChipModel::Mos8580, "grue-6581r4ar-3488").has_value());
    CHECK(gruePresetName(ChipModel::Mos6581, GruePreset::Custom) == "Custom");
    CHECK(gruePresetKey(ChipModel::Mos6581, GruePreset::Custom) == "custom");

    // The VICE fork's numbers, as its chip profile has them (sidfilterpresets.c).
    const GruePresetInfo& r4ar = presets[static_cast<std::size_t>(presetFor("grue-6581r4ar-3488"))];
    CHECK(r4ar.viceName == "6581R4AR 3488 grue");
    CHECK(r4ar.values.filterCurve == 0);
    CHECK(r4ar.values.dacSaturation == 0);
    CHECK(r4ar.values.oldCaps == 0);

    // Only the chip recorded in an SX-64 has its 2200 pF caps.
    for (const GruePresetInfo& p : presets) {
        CAPTURE(p.key);
        CHECK(p.values.oldCaps == (p.key == "trurl-6581-4383-sx64" ? 1 : 0));
    }
}

TEST_CASE("VICE's profile text: values by resource, clamped, the rest at defaults")
{
    const Grue6581 v = parseGrueProfile(
        "SidResid6581DacRatio=2300; SidResid6581Snake=99999;SidResid6581CurveK3=-12;"
        "SidResidUnknown=5;SidResid6581VthOffset=+40;garbage;");
    CHECK(v.dacRatio == 2300);
    CHECK(v.snake == 4000); // clamped to VICE's range
    CHECK(v.curveK3 == -12);
    CHECK(v.vthOffset == 40);
    Grue6581 expected;
    expected.dacRatio = 2300;
    expected.snake = 4000;
    expected.curveK3 = -12;
    expected.vthOffset = 40;
    CHECK(v == expected);
    CHECK(parseGrueProfile("") == Grue6581{});
}

TEST_CASE("reSIDfp-grue values out of range are refused")
{
    SidSound sound = defaultSound(Engine::Grue);
    std::get<GrueSettings>(sound.values).mos6581.dacRatio = 1000;
    std::string why;
    CHECK_FALSE(isValid(sound, &why));
    CHECK(why.find("dacRatio") != std::string::npos);
    sound = defaultSound(Engine::Grue);
    std::get<GrueSettings>(sound.values).mos8580.combinedStrength = 3;
    CHECK_FALSE(isValid(sound));
    sound = defaultSound(Engine::Grue);
    std::get<GrueSettings>(sound.values).preset6581 = static_cast<GruePreset>(200);
    CHECK_FALSE(isValid(sound));
}

} // namespace
} // namespace flipsid
