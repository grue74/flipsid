// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/engines: the chip presets and how they map onto EngineSettings.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>

#include <doctest/doctest.h>

#include <set>
#include <string>
#include <string_view>

namespace flipsid {
namespace {

TEST_CASE("chip presets: Default is the settings' defaults")
{
    const EngineSettings defaults;
    CHECK(defaults.preset6581 == Preset6581::Default);
    CHECK(defaults.preset8580 == Preset8580::Default);
    REQUIRE(chipPreset(Preset6581::Default) != nullptr);
    REQUIRE(chipPreset(Preset8580::Default) != nullptr);
    CHECK(chipPreset(Preset6581::Default)->values == chipValues(defaults, ChipModel::Mos6581));
    CHECK(chipPreset(Preset8580::Default)->values == chipValues(defaults, ChipModel::Mos8580));
    CHECK(presets6581.front() == Preset6581::Default);
    CHECK(presets8580.front() == Preset8580::Default);
}

TEST_CASE("chip presets: the calibrated values")
{
    // DESIGN §2.4: fitted to SOASC's chips, 2026-09-27. A change here is a recalibration.
    struct Expected {
        const ChipPreset* preset;
        std::string_view name;
        double curve;
        CombinedWaveforms waveforms;
        double bias;
    };
    const Expected expected[] = {
        {chipPreset(Preset6581::R2Soasc), "6581R2 (SOASC)", 0.37, CombinedWaveforms::Average, 250.0},
        {chipPreset(Preset6581::R3Soasc), "6581R3 (SOASC)", 0.60, CombinedWaveforms::Average, 700.0},
        {chipPreset(Preset6581::R4Soasc), "6581R4 (SOASC)", 0.06, CombinedWaveforms::Strong, -375.0},
        {chipPreset(Preset8580::R5Soasc), "8580R5 (SOASC)", 0.55, CombinedWaveforms::Average, -2200.0},
    };
    for (const Expected& e : expected) {
        REQUIRE(e.preset != nullptr);
        CAPTURE(e.name);
        CHECK(e.preset->name == e.name);
        CHECK(e.preset->values.filterCurve == e.curve);
        CHECK(e.preset->values.combinedWaveforms == e.waveforms);
        CHECK(e.preset->values.residBias == e.bias);
        CHECK_FALSE(e.preset->about.empty());
    }
}

TEST_CASE("chip presets: every preset is valid in both engines, with its own name and key")
{
    std::set<std::string_view> names;
    std::set<std::string_view> keys;
    for (const Preset6581 preset : presets6581) {
        const ChipPreset* p = chipPreset(preset);
        REQUIRE(p != nullptr);
        CAPTURE(p->name);
        EngineSettings settings;
        applyPreset(settings, preset);
        CHECK(isValid(settings));
        CHECK(presetName(preset) == p->name);
        CHECK(preset6581FromKey(p->key) == preset);
        // "Default" is on both lists; the others must be told apart.
        if (preset != Preset6581::Default) {
            CHECK(names.insert(p->name).second);
            CHECK(keys.insert(p->key).second);
            CHECK(p->name.starts_with("6581"));
        }
    }
    for (const Preset8580 preset : presets8580) {
        const ChipPreset* p = chipPreset(preset);
        REQUIRE(p != nullptr);
        CAPTURE(p->name);
        EngineSettings settings;
        applyPreset(settings, preset);
        CHECK(isValid(settings));
        CHECK(presetName(preset) == p->name);
        CHECK(preset8580FromKey(p->key) == preset);
        if (preset != Preset8580::Default) {
            CHECK(names.insert(p->name).second);
            CHECK(keys.insert(p->key).second);
            CHECK(p->name.starts_with("8580"));
        }
    }
}

TEST_CASE("chip presets: Custom has no values, only a name")
{
    CHECK(chipPreset(Preset6581::Custom) == nullptr);
    CHECK(chipPreset(Preset8580::Custom) == nullptr);
    CHECK(presetName(Preset6581::Custom) == "Custom");
    CHECK(presetName(Preset8580::Custom) == "Custom");
    CHECK(chipPreset(static_cast<Preset6581>(9)) == nullptr);
}

TEST_CASE("chip presets: keys ignore case, and unknown ones aren't found")
{
    CHECK(preset6581FromKey("R3") == Preset6581::R3Soasc);
    CHECK(preset6581FromKey("Default") == Preset6581::Default);
    CHECK(preset8580FromKey("r5") == Preset8580::R5Soasc);
    CHECK_FALSE(preset6581FromKey("r5").has_value());
    CHECK_FALSE(preset8580FromKey("r3").has_value());
    CHECK_FALSE(preset6581FromKey("custom").has_value());
    CHECK_FALSE(preset6581FromKey("").has_value());
    CHECK_FALSE(preset6581FromKey("r33").has_value());
}

TEST_CASE("chip presets: picking one sets its model's settings for both engines")
{
    EngineSettings settings;
    settings.engine = Engine::ReSid; // the engine doesn't matter
    settings.digiBoost = true;

    applyPreset(settings, Preset6581::R4Soasc);
    CHECK(settings.preset6581 == Preset6581::R4Soasc);
    CHECK(settings.filter6581Curve == 0.06);
    CHECK(settings.combinedWaveforms6581 == CombinedWaveforms::Strong);
    CHECK(settings.residBias6581 == -375.0);

    // The other model and everything else stay as they were.
    EngineSettings expected;
    expected.engine = Engine::ReSid;
    expected.digiBoost = true;
    setChipValues(expected, ChipModel::Mos6581, chipPreset(Preset6581::R4Soasc)->values);
    expected.preset6581 = Preset6581::R4Soasc;
    CHECK(settings == expected);

    applyPreset(settings, Preset8580::R5Soasc);
    CHECK(settings.preset8580 == Preset8580::R5Soasc);
    CHECK(settings.filter8580Curve == 0.55);
    CHECK(settings.residBias8580 == -2200.0);
    CHECK(settings.preset6581 == Preset6581::R4Soasc);
    CHECK(settings.filter6581Curve == 0.06);

    // Back to Default: the settings' defaults again.
    applyPreset(settings, Preset6581::Default);
    applyPreset(settings, Preset8580::Default);
    expected = EngineSettings{};
    expected.engine = Engine::ReSid;
    expected.digiBoost = true;
    CHECK(settings == expected);
}

TEST_CASE("chip presets: Custom keeps the values it's given")
{
    EngineSettings settings;
    applyPreset(settings, Preset6581::R3Soasc);
    settings.filter6581Curve = 0.62; // a hand edit, as the UI makes it
    applyPreset(settings, Preset6581::Custom);
    CHECK(settings.preset6581 == Preset6581::Custom);
    CHECK(settings.filter6581Curve == 0.62);
    CHECK(settings.residBias6581 == 700.0);
    CHECK(isValid(settings));
}

TEST_CASE("chip presets: a hand edit makes its own model Custom, if it changes anything")
{
    EngineSettings settings;
    applyPreset(settings, Preset6581::R2Soasc);
    applyPreset(settings, Preset8580::R5Soasc);

    // The same values: nothing changes, the presets keep their names.
    editChipValues(settings, ChipModel::Mos6581, chipValues(settings, ChipModel::Mos6581));
    CHECK(settings.preset6581 == Preset6581::R2Soasc);

    // Any one setting of a model, in either engine.
    ChipValues values = chipValues(settings, ChipModel::Mos6581);
    values.residBias = 300.0; // reSID's, while reSIDfp may be the engine
    editChipValues(settings, ChipModel::Mos6581, values);
    CHECK(settings.preset6581 == Preset6581::Custom);
    CHECK(settings.residBias6581 == 300.0);
    CHECK(settings.filter6581Curve == 0.37);
    CHECK(settings.preset8580 == Preset8580::R5Soasc);

    values = chipValues(settings, ChipModel::Mos8580);
    values.combinedWaveforms = CombinedWaveforms::Strong;
    editChipValues(settings, ChipModel::Mos8580, values);
    CHECK(settings.preset8580 == Preset8580::Custom);
    CHECK(settings.combinedWaveforms8580 == CombinedWaveforms::Strong);

    // Picking a preset again replaces the hand edits.
    applyPreset(settings, Preset6581::R2Soasc);
    CHECK(settings.residBias6581 == 250.0);
    CHECK(settings.preset6581 == Preset6581::R2Soasc);

    const EngineSettings before = settings;
    editChipValues(settings, ChipModel::Auto, ChipValues{.filterCurve = 0.9});
    CHECK(settings == before);
}

TEST_CASE("chip presets: a model's values read and write its own settings only")
{
    EngineSettings settings;
    const ChipValues values{.filterCurve = 0.25, .combinedWaveforms = CombinedWaveforms::Weak,
                            .residBias = -1000.0};
    setChipValues(settings, ChipModel::Mos8580, values);
    CHECK(settings.filter8580Curve == 0.25);
    CHECK(settings.combinedWaveforms8580 == CombinedWaveforms::Weak);
    CHECK(settings.residBias8580 == -1000.0);
    CHECK(chipValues(settings, ChipModel::Mos8580) == values);
    CHECK(chipValues(settings, ChipModel::Mos6581) == ChipValues{});

    // Auto isn't a model: nothing to read or write.
    const EngineSettings before = settings;
    setChipValues(settings, ChipModel::Auto, ChipValues{.filterCurve = 0.9});
    CHECK(settings == before);
    CHECK(chipValues(settings, ChipModel::Auto) == ChipValues{});
}

TEST_CASE("chip presets: combined waveform names")
{
    CHECK(combinedWaveformsName(CombinedWaveforms::Average) == "average");
    CHECK(combinedWaveformsName(CombinedWaveforms::Weak) == "weak");
    CHECK(combinedWaveformsName(CombinedWaveforms::Strong) == "strong");
}

} // namespace
} // namespace flipsid
