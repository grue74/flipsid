// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: resid-fp's community filter presets (sidplay2.ini) and how they map onto
// LankilaSettings.

#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <numbers>
#include <ostream>
#include <set>
#include <string_view>

namespace flipsid {
namespace {

bool inRange(double value, const ValueRange& range)
{
    return value >= range.min && value <= range.max;
}

LankilaPreset presetAt(std::size_t index)
{
    return static_cast<LankilaPreset>(index);
}

TEST_CASE("lankila presets: all of sidplay2.ini's, Default first")
{
    // 22 6581 sections and 2 8580 ones, plus Default each.
    REQUIRE(lankilaPresets6581().size() == 1 + 22);
    REQUIRE(lankilaPresets8580().size() == 1 + 2);

    const LankilaSettings defaults;
    CHECK(defaults.preset6581 == LankilaPreset::Default);
    CHECK(defaults.preset8580 == LankilaPreset::Default);
    CHECK(lankilaPresets6581().front().info.key == "default");
    CHECK(lankilaPresets8580().front().info.key == "default");
    CHECK(lankilaPresets6581().front().values == defaults.mos6581);
    CHECK(lankilaPresets8580().front().values == defaults.mos8580);
    CHECK(lankilaPreset6581(LankilaPreset::Default) == &lankilaPresets6581().front());
    CHECK(lankilaPreset8580(LankilaPreset::Default) == &lankilaPresets8580().front());
}

TEST_CASE("lankila presets: the builder's defaults are libsidplayfp 0.1.1's")
{
    // builders/residfp-builder/residfp.cpp at tag 0.1.1, ReSIDfp::filter().
    const Lankila6581 v6581;
    CHECK(v6581.attenuation == 0.5);
    CHECK(v6581.distortionNonlinearity == 3.3e6);
    CHECK(v6581.voiceNonlinearity == 1.0);
    CHECK(v6581.baseResistance == 1.37e6);
    CHECK(v6581.offset == 1.70e8);
    CHECK(v6581.steepness == 1.006);
    CHECK(v6581.minimumFetResistance == 1.55e4);
    const Lankila8580 v8580;
    CHECK(v8580.k == 5.5);
    CHECK(v8580.b == 20.0);
}

TEST_CASE("lankila presets: unique names, keys and sections, all filled in and in range")
{
    std::set<std::string_view> names;
    std::set<std::string_view> keys;
    std::set<std::string_view> sections;
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        CAPTURE(preset.info.key);
        names.insert(preset.info.name);
        keys.insert(preset.info.key);
        sections.insert(preset.info.section);
        CHECK_FALSE(preset.info.name.empty());
        CHECK_FALSE(preset.info.about.empty());
        if (preset.info.key != "default") {
            CHECK(preset.info.name.find("6581") != std::string_view::npos);
            CHECK(preset.info.section.starts_with("Filter"));
        }
        const Lankila6581& v = preset.values;
        const LankilaRanges6581& r = lankilaRanges6581;
        CHECK(inRange(v.attenuation, r.attenuation));
        CHECK(inRange(v.distortionNonlinearity, r.distortionNonlinearity));
        CHECK(inRange(v.voiceNonlinearity, r.voiceNonlinearity));
        CHECK(inRange(v.baseResistance, r.baseResistance));
        CHECK(inRange(v.offset, r.offset));
        CHECK(inRange(v.steepness, r.steepness));
        CHECK(inRange(v.minimumFetResistance, r.minimumFetResistance));

        SidSound settings = defaultSound(Engine::Lankila);
        std::get<LankilaSettings>(settings.values).mos6581 = v;
        std::string why;
        CHECK_MESSAGE(isValid(settings, &why), why);
    }
    CHECK(names.size() == lankilaPresets6581().size());
    CHECK(keys.size() == lankilaPresets6581().size());
    CHECK(sections.size() == lankilaPresets6581().size());

    names.clear();
    keys.clear();
    sections.clear();
    for (const LankilaPreset8580Info& preset : lankilaPresets8580()) {
        CAPTURE(preset.info.key);
        names.insert(preset.info.name);
        keys.insert(preset.info.key);
        sections.insert(preset.info.section);
        CHECK_FALSE(preset.info.about.empty());
        const bool named = preset.info.name.find("8580") != std::string_view::npos ||
                           preset.info.key == "default";
        CHECK(named);
        CHECK(inRange(preset.values.k, lankilaRanges8580.k));
        CHECK(inRange(preset.values.b, lankilaRanges8580.b));
    }
    CHECK(names.size() == lankilaPresets8580().size());
    CHECK(keys.size() == lankilaPresets8580().size());
    CHECK(sections.size() == lankilaPresets8580().size());

    for (const std::string_view key : keys) {
        CHECK(key != "custom");
        // Lowercase and hyphenated, so a command line can spell them.
        for (const char c : key) {
            const bool plain = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            CHECK(plain);
        }
    }
}

TEST_CASE("lankila presets: copied from sidplay2.ini exactly")
{
    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    REQUIRE(grue);
    const LankilaPreset6581Info* g = lankilaPreset6581(*grue);
    REQUIRE(g != nullptr);
    CHECK(g->info.name == "6581R4AR 3488 (Grue)");
    CHECK(g->info.section == "FilterGrue6581R4AR_3488");
    CHECK(g->values.attenuation == 0.50);
    CHECK(g->values.distortionNonlinearity == 3.3e6);
    CHECK(g->values.voiceNonlinearity == 0.96);
    CHECK(g->values.baseResistance == 1.45e6);
    CHECK(g->values.offset == 1.75e8);
    CHECK(g->values.steepness == 1.0055);
    CHECK(g->values.minimumFetResistance == 1e4);

    // The one section with its own voice nonlinearity, and long fitted numbers.
    const LankilaPreset6581Info* alankila =
        lankilaPreset6581(*lankilaPresetFromKey(ChipModel::Mos6581, "alankila-6581r4ar-3789"));
    REQUIRE(alankila != nullptr);
    CHECK(alankila->values.voiceNonlinearity == 0.9613160610660189);
    CHECK(alankila->values.baseResistance == 1147036.4394268463);
    CHECK(alankila->values.offset == 274228796.97550374);
    CHECK(alankila->values.steepness == 1.0066634233403395);
    CHECK(alankila->values.minimumFetResistance == 16125.154840564108);

    // The extremes of the table.
    const LankilaPreset6581Info* zrx =
        lankilaPreset6581(*lankilaPresetFromKey(ChipModel::Mos6581, "zrx-6581r3-3684"));
    REQUIRE(zrx != nullptr);
    CHECK(zrx->values.offset == 1.2e10);
    const LankilaPreset6581Info* enigma =
        lankilaPreset6581(*lankilaPresetFromKey(ChipModel::Mos6581, "enigma-6581r3-4885"));
    REQUIRE(enigma != nullptr);
    CHECK(enigma->values.steepness == 1.0145069244334666);

    const LankilaPreset6581Info* krullo =
        lankilaPreset6581(*lankilaPresetFromKey(ChipModel::Mos6581, "krullo-6581"));
    REQUIRE(krullo != nullptr);
    CHECK(krullo->info.name == "6581 (KruLLo)");
    CHECK(krullo->info.section == "FilterKruLLo");

    const LankilaPreset8580Info* trurl =
        lankilaPreset8580(*lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-1489"));
    REQUIRE(trurl != nullptr);
    CHECK(trurl->info.name == "8580R5 1489 (Trurl)");
    CHECK(trurl->values.k == 5.7);
    CHECK(trurl->values.b == 20.0);
    const LankilaPreset8580Info* trurl3691 =
        lankilaPreset8580(*lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-3691"));
    REQUIRE(trurl3691 != nullptr);
    CHECK(trurl3691->values.k == 6.55);

    // The ini spells ZrX two ways; it's one person, so one spelling here.
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        if (preset.info.section.starts_with("FilterZr")) {
            CAPTURE(preset.info.section);
            CHECK(preset.info.key.starts_with("zrx-"));
            CHECK(preset.info.name.ends_with("(ZrX)"));
        }
    }
}

TEST_CASE("lankila presets: keys, names and lookups")
{
    CHECK(lankilaPresetFromKey(ChipModel::Mos6581, "GRUE-6581R4AR-3488") ==
          lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    CHECK(lankilaPresetFromKey(ChipModel::Mos6581, "default") == LankilaPreset::Default);
    CHECK(lankilaPresetFromKey(ChipModel::Mos8580, "Default") == LankilaPreset::Default);
    CHECK_FALSE(lankilaPresetFromKey(ChipModel::Mos6581, "custom"));
    CHECK_FALSE(lankilaPresetFromKey(ChipModel::Mos6581, "grue"));
    CHECK_FALSE(lankilaPresetFromKey(ChipModel::Mos6581, ""));
    // Each model has its own table.
    CHECK_FALSE(lankilaPresetFromKey(ChipModel::Mos6581, "trurl-8580r5-1489"));
    CHECK_FALSE(lankilaPresetFromKey(ChipModel::Mos8580, "grue-6581r4ar-3488"));

    for (std::size_t i = 0; i < lankilaPresets6581().size(); ++i) {
        const auto& preset = lankilaPresets6581()[i];
        CHECK(lankilaPresetFromKey(ChipModel::Mos6581, preset.info.key) == presetAt(i));
        CHECK(lankilaPresetName(ChipModel::Mos6581, presetAt(i)) == preset.info.name);
        CHECK(lankilaPresetKey(ChipModel::Mos6581, presetAt(i)) == preset.info.key);
    }
    for (std::size_t i = 0; i < lankilaPresets8580().size(); ++i) {
        const auto& preset = lankilaPresets8580()[i];
        CHECK(lankilaPresetFromKey(ChipModel::Mos8580, preset.info.key) == presetAt(i));
        CHECK(lankilaPresetName(ChipModel::Mos8580, presetAt(i)) == preset.info.name);
    }

    CHECK(lankilaPresetName(ChipModel::Mos6581, LankilaPreset::Custom) == "Custom");
    CHECK(lankilaPresetKey(ChipModel::Mos8580, LankilaPreset::Custom) == "custom");
    CHECK(lankilaPreset6581(LankilaPreset::Custom) == nullptr);
    CHECK(lankilaPreset8580(LankilaPreset::Custom) == nullptr);
    CHECK(lankilaPreset6581(presetAt(lankilaPresets6581().size())) == nullptr);
    CHECK(lankilaPreset8580(presetAt(lankilaPresets8580().size())) == nullptr);
    CHECK(lankilaPresetName(ChipModel::Mos8580, presetAt(lankilaPresets8580().size())) ==
          "Custom");
}

TEST_CASE("lankila presets: picking one sets its values; a hand edit makes it Custom")
{
    const LankilaPreset grue = *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    const LankilaPreset trurl = *lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-3691");

    LankilaSettings settings;
    applyLankilaPreset(settings, ChipModel::Mos6581, grue);
    CHECK(settings.preset6581 == grue);
    CHECK(settings.mos6581 == lankilaPreset6581(grue)->values);
    // The other model stays as it was.
    CHECK(settings.preset8580 == LankilaPreset::Default);
    CHECK(settings.mos8580 == Lankila8580{});
    LankilaSettings expected;
    expected.preset6581 = grue;
    expected.mos6581 = lankilaPreset6581(grue)->values;
    CHECK(settings == expected);

    applyLankilaPreset(settings, ChipModel::Mos8580, trurl);
    CHECK(settings.preset8580 == trurl);
    CHECK(settings.mos8580.k == 6.55);

    SUBCASE("an edit to the same values changes nothing")
    {
        editLankila6581(settings, settings.mos6581);
        editLankila8580(settings, settings.mos8580);
        CHECK(settings.preset6581 == grue);
        CHECK(settings.preset8580 == trurl);
    }
    SUBCASE("a changed value makes that model Custom, and only that model")
    {
        Lankila6581 values = settings.mos6581;
        values.offset = 1.8e8;
        editLankila6581(settings, values);
        CHECK(settings.preset6581 == LankilaPreset::Custom);
        CHECK(settings.mos6581 == values);
        CHECK(settings.preset8580 == trurl);

        editLankila8580(settings, {.k = 6.0, .b = 20.0});
        CHECK(settings.preset8580 == LankilaPreset::Custom);
        CHECK(settings.mos8580.k == 6.0);
    }
    SUBCASE("Custom only renames")
    {
        applyLankilaPreset(settings, ChipModel::Mos6581, LankilaPreset::Custom);
        CHECK(settings.preset6581 == LankilaPreset::Custom);
        CHECK(settings.mos6581 == lankilaPreset6581(grue)->values);
    }
    SUBCASE("picking a preset again brings its values back")
    {
        editLankila6581(settings, Lankila6581{});
        applyLankilaPreset(settings, ChipModel::Mos6581, grue);
        CHECK(settings.preset6581 == grue);
        CHECK(settings.mos6581 == lankilaPreset6581(grue)->values);
    }
    SUBCASE("Auto names no model and changes nothing")
    {
        const LankilaSettings before = settings;
        applyLankilaPreset(settings, ChipModel::Auto, LankilaPreset::Default);
        CHECK(settings == before);
    }
}

TEST_CASE("lankila presets: the filter's cutoff from its values")
{
    // FC 0: the FET at the offset, in series with the minimum, in parallel with the base;
    // 1 / (2 pi R 470 pF), times sqrt(attenuation): the attenuated high-pass scales the
    // loop gain (filter.h, FilterFP::clock()).
    const Lankila6581 defaults;
    const auto parallel = [](double a, double b) { return a * b / (a + b); };
    const double r0 = parallel(defaults.baseResistance,
                               defaults.minimumFetResistance + defaults.offset);
    const double att = std::sqrt(defaults.attenuation);
    CHECK(lankilaCutoffHz(defaults, 0) ==
          doctest::Approx(att / (2.0 * std::numbers::pi * r0 * 470e-12)));
    CHECK(lankilaCutoffHz(defaults, 0) == doctest::Approx(249.165 * att).epsilon(1e-5));
    // A linear DAC (voice nonlinearity 1): FC 2047 divides the offset by steepness^2047.
    const double r2047 = parallel(defaults.baseResistance,
                                  defaults.minimumFetResistance +
                                      defaults.offset / std::pow(defaults.steepness, 2047.0));
    CHECK(lankilaCutoffHz(defaults, 2047) ==
          doctest::Approx(att / (2.0 * std::numbers::pi * r2047 * 470e-12)));
    CHECK(lankilaCutoffHz(defaults, 2047) == doctest::Approx(20999.8 * att).epsilon(1e-5));
    CHECK(lankilaCutoffHz(defaults, 5000) == lankilaCutoffHz(defaults, 2047)); // 11 bits
    double last = 0.0;
    for (unsigned fc = 0; fc < 2048; ++fc) {
        const double hz = lankilaCutoffHz(defaults, fc);
        CHECK(hz > last); // linear: rises with every step
        last = hz;
    }

    // Grue's: the 6581's kinked DAC (0.96) makes FC 1023 cut higher than 1024, as resid-fp
    // computes it (SIDFP::kinked_dac()). Numbers from a separate script, 2026-10-06.
    const auto grue = lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    REQUIRE(grue);
    const Lankila6581& values = lankilaPreset6581(*grue)->values;
    const double grueAtt = std::sqrt(values.attenuation);
    CHECK(lankilaCutoffHz(values, 0) == doctest::Approx(235.471 * grueAtt).epsilon(1e-5));
    CHECK(lankilaCutoffHz(values, 1023) == doctest::Approx(893.763 * grueAtt).epsilon(1e-5));
    CHECK(lankilaCutoffHz(values, 1024) == doctest::Approx(653.240 * grueAtt).epsilon(1e-5));
    CHECK(lankilaCutoffHz(values, 2047) == doctest::Approx(27787.0 * grueAtt).epsilon(1e-5));
    // The attenuation moves it by its square root (0.5 is every preset's).
    Lankila6581 full = defaults;
    full.attenuation = 1.0;
    CHECK(lankilaCutoffHz(full, 1024) ==
          doctest::Approx(lankilaCutoffHz(defaults, 1024) * std::sqrt(2.0)));

    // Every preset: finite, positive, and higher at 2047 than at 0.
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        CAPTURE(preset.info.name);
        CHECK(std::isfinite(lankilaCutoffHz(preset.values, 2047)));
        CHECK(lankilaCutoffHz(preset.values, 0) > 0.0);
        CHECK(lankilaCutoffHz(preset.values, 2047) > lankilaCutoffHz(preset.values, 0));
    }

    // The 8580: a line, k x FC + b.
    CHECK(lankilaCutoffHz(Lankila8580{}, 0) == 20.0);
    CHECK(lankilaCutoffHz(Lankila8580{}, 1024) == 5.5 * 1024 + 20.0);
    CHECK(lankilaCutoffHz(Lankila8580{.k = 6.55, .b = 20.0}, 2047) == doctest::Approx(13427.85));
    CHECK(lankilaCutoffHz(Lankila8580{}, 9999) == lankilaCutoffHz(Lankila8580{}, 2047));
}

} // namespace
} // namespace flipsid
