// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the chip presets and how they map onto reSIDfp's and reSID's settings.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>

#include <doctest/doctest.h>

#include <ostream>
#include <set>
#include <string>
#include <string_view>

namespace flipsid {
namespace {

TEST_CASE("chip presets: Default is the engines' defaults")
{
    const ReSidFpSettings residFp;
    const ReSidSettings resid;
    CHECK(residFp.preset6581 == Preset6581::Default);
    CHECK(residFp.preset8580 == Preset8580::Default);
    CHECK(resid.preset6581 == Preset6581::Default);
    REQUIRE(chipPreset(Preset6581::Default) != nullptr);
    REQUIRE(chipPreset(Preset8580::Default) != nullptr);
    CHECK(chipPreset(Preset6581::Default)->values.residFp == residFp.mos6581);
    CHECK(chipPreset(Preset8580::Default)->values.residFp == residFp.mos8580);
    CHECK(chipPreset(Preset6581::Default)->values.resid == resid.mos6581);
    CHECK(chipPreset(Preset8580::Default)->values.resid == resid.mos8580);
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
        CHECK(e.preset->values.residFp.filterCurve == e.curve);
        CHECK(e.preset->values.residFp.combinedWaveforms == e.waveforms);
        CHECK(e.preset->values.resid.bias == e.bias);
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
        SidSound residFp = defaultSound(Engine::ReSidFp);
        applyPreset(std::get<ReSidFpSettings>(residFp.values), preset);
        CHECK(isValid(residFp));
        SidSound resid = defaultSound(Engine::ReSid);
        applyPreset(std::get<ReSidSettings>(resid.values), preset);
        CHECK(isValid(resid));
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
        SidSound residFp = defaultSound(Engine::ReSidFp);
        applyPreset(std::get<ReSidFpSettings>(residFp.values), preset);
        CHECK(isValid(residFp));
        SidSound resid = defaultSound(Engine::ReSid);
        applyPreset(std::get<ReSidSettings>(resid.values), preset);
        CHECK(isValid(resid));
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

TEST_CASE("chip presets: picking one sets its model's values for the engine")
{
    ReSidFpSettings residFp;
    applyPreset(residFp, Preset6581::R4Soasc);
    CHECK(residFp.preset6581 == Preset6581::R4Soasc);
    CHECK(residFp.mos6581.filterCurve == 0.06);
    CHECK(residFp.mos6581.combinedWaveforms == CombinedWaveforms::Strong);
    // The other model stays as it was.
    CHECK(residFp.mos8580 == ReSidFpChip{});
    CHECK(residFp.preset8580 == Preset8580::Default);

    ReSidSettings resid;
    resid.fastSampling = true;
    applyPreset(resid, Preset6581::R4Soasc);
    applyPreset(resid, Preset8580::R5Soasc);
    CHECK(resid.mos6581.bias == -375.0);
    CHECK(resid.mos8580.bias == -2200.0);
    CHECK(resid.preset8580 == Preset8580::R5Soasc);
    CHECK(resid.fastSampling);

    // Back to Default: the defaults again.
    applyPreset(resid, Preset6581::Default);
    applyPreset(resid, Preset8580::Default);
    ReSidSettings expected;
    expected.fastSampling = true;
    CHECK(resid == expected);
}

TEST_CASE("chip presets: Custom keeps the values it's given")
{
    ReSidFpSettings settings;
    applyPreset(settings, Preset6581::R3Soasc);
    settings.mos6581.filterCurve = 0.62; // a hand edit, as the UI makes it
    applyPreset(settings, Preset6581::Custom);
    CHECK(settings.preset6581 == Preset6581::Custom);
    CHECK(settings.mos6581.filterCurve == 0.62);
    SidSound sound;
    sound.values = settings;
    CHECK(isValid(sound));
}

TEST_CASE("chip presets: a hand edit makes its own model Custom, if it changes anything")
{
    ReSidFpSettings settings;
    applyPreset(settings, Preset6581::R2Soasc);
    applyPreset(settings, Preset8580::R5Soasc);

    // The same values: nothing changes, the presets keep their names.
    editChip(settings, ChipModel::Mos6581, chipValues(settings, ChipModel::Mos6581));
    CHECK(settings.preset6581 == Preset6581::R2Soasc);

    ReSidFpChip values = chipValues(settings, ChipModel::Mos6581);
    values.filterCurve = 0.4;
    editChip(settings, ChipModel::Mos6581, values);
    CHECK(settings.preset6581 == Preset6581::Custom);
    CHECK(settings.mos6581.filterCurve == 0.4);
    CHECK(settings.preset8580 == Preset8580::R5Soasc);

    values = chipValues(settings, ChipModel::Mos8580);
    values.combinedWaveforms = CombinedWaveforms::Strong;
    editChip(settings, ChipModel::Mos8580, values);
    CHECK(settings.preset8580 == Preset8580::Custom);
    CHECK(settings.mos8580.combinedWaveforms == CombinedWaveforms::Strong);

    // Picking a preset again replaces the hand edits.
    applyPreset(settings, Preset6581::R2Soasc);
    CHECK(settings.mos6581.filterCurve == 0.37);
    CHECK(settings.preset6581 == Preset6581::R2Soasc);

    const ReSidFpSettings before = settings;
    editChip(settings, ChipModel::Auto, ReSidFpChip{.filterCurve = 0.9});
    CHECK(settings == before);

    ReSidSettings resid;
    applyPreset(resid, Preset6581::R3Soasc);
    editChip(resid, ChipModel::Mos6581, ReSidChip{.bias = 300.0});
    CHECK(resid.preset6581 == Preset6581::Custom);
    CHECK(resid.mos6581.bias == 300.0);
}

TEST_CASE("chip presets: a model's values are its own")
{
    ReSidSettings settings;
    settings.mos8580.bias = -1000.0;
    CHECK(chipValues(settings, ChipModel::Mos8580).bias == -1000.0);
    CHECK(chipValues(settings, ChipModel::Mos6581) == ReSidChip{});
    // Auto stands for the 6581.
    CHECK(&chipValues(settings, ChipModel::Auto) == &settings.mos6581);
}

TEST_CASE("chip presets: combined waveform names")
{
    CHECK(combinedWaveformsName(CombinedWaveforms::Average) == "average");
    CHECK(combinedWaveformsName(CombinedWaveforms::Weak) == "weak");
    CHECK(combinedWaveformsName(CombinedWaveforms::Strong) == "strong");
}

} // namespace
} // namespace flipsid
