// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: a profile's sound (engine_settings.h): one engine's settings, the engine
// switch, a profile's model and the presets' names.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>

#include <ostream>
#include <type_traits>
#include <variant>

namespace flipsid {
namespace {

TEST_CASE("sound: each engine's defaults, and plain data for the render thread")
{
    static_assert(std::is_trivially_copyable_v<SidSound>);
    static_assert(std::is_trivially_copyable_v<EngineSettings>);
    CHECK(SidSound{}.engine() == Engine::ReSidFp);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        const SidSound sound = defaultSound(engine);
        CAPTURE(engineName(engine));
        CHECK(sound.engine() == engine);
        CHECK(sound.sampling == Sampling::Resample);
        CHECK(sound.filter);
        CHECK_FALSE(sound.digiBoost);
        CHECK(isValid(sound));
        CHECK(presetKey(sound, ChipModel::Mos6581) == "default");
        CHECK(presetKey(sound, ChipModel::Mos8580) == "default");
        CHECK(presetName(sound, ChipModel::Mos6581) == "Default");
    }
    CHECK(defaultSound(Engine::ReSid) != defaultSound(Engine::ReSidFp));
}

TEST_CASE("sound: switching the engine carries a SOASC preset between reSIDfp and reSID")
{
    SidSound sound = defaultSound(Engine::ReSidFp);
    sound.sampling = Sampling::Interpolate;
    sound.filter = false;
    sound.digiBoost = true;
    auto& residFp = std::get<ReSidFpSettings>(sound.values);
    applyPreset(residFp, Preset6581::R3Soasc);
    applyPreset(residFp, Preset8580::R5Soasc);

    switchEngine(sound, Engine::ReSid);
    REQUIRE(sound.engine() == Engine::ReSid);
    const auto& resid = std::get<ReSidSettings>(sound.values);
    CHECK(resid.preset6581 == Preset6581::R3Soasc);
    CHECK(resid.mos6581.bias == 700.0); // reSID's half of the preset
    CHECK(resid.preset8580 == Preset8580::R5Soasc);
    CHECK(resid.mos8580.bias == -2200.0);
    CHECK_FALSE(resid.fastSampling);
    CHECK_FALSE(resid.dither);
    // Kept: the sampling, the filter and the digi boost.
    CHECK(sound.sampling == Sampling::Interpolate);
    CHECK_FALSE(sound.filter);
    CHECK(sound.digiBoost);

    switchEngine(sound, Engine::ReSidFp);
    const auto& back = std::get<ReSidFpSettings>(sound.values);
    CHECK(back.preset6581 == Preset6581::R3Soasc);
    CHECK(back.mos6581.filterCurve == 0.60);

    // To the same engine: nothing.
    const SidSound before = sound;
    switchEngine(sound, Engine::ReSidFp);
    CHECK(sound == before);
}

TEST_CASE("sound: Custom and Lankila start from the new engine's Default")
{
    SidSound sound = defaultSound(Engine::ReSidFp);
    auto& residFp = std::get<ReSidFpSettings>(sound.values);
    editChip(residFp, ChipModel::Mos6581, ReSidFpChip{.filterCurve = 0.9});
    REQUIRE(residFp.preset6581 == Preset6581::Custom);
    switchEngine(sound, Engine::ReSid);
    CHECK(std::get<ReSidSettings>(sound.values) == ReSidSettings{});
    // Back again: the hand edit is gone (Revert brings it back, from the saved profile).
    switchEngine(sound, Engine::ReSidFp);
    CHECK(std::get<ReSidFpSettings>(sound.values) == ReSidFpSettings{});

    switchEngine(sound, Engine::Lankila);
    auto& lankila = std::get<LankilaSettings>(sound.values);
    CHECK(lankila == LankilaSettings{});
    applyLankilaPreset(lankila, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    switchEngine(sound, Engine::ReSid);
    CHECK(std::get<ReSidSettings>(sound.values) == ReSidSettings{});
}

TEST_CASE("sound: keepOnlyModel resets the other model's half and a 6581's digi boost")
{
    SidSound sound = defaultSound(Engine::ReSid);
    sound.digiBoost = true;
    auto& resid = std::get<ReSidSettings>(sound.values);
    resid.fastSampling = true;
    applyPreset(resid, Preset6581::R2Soasc);
    applyPreset(resid, Preset8580::R5Soasc);

    SidSound for8580 = sound;
    keepOnlyModel(for8580, ChipModel::Mos8580);
    const auto& r8580 = std::get<ReSidSettings>(for8580.values);
    CHECK(r8580.preset6581 == Preset6581::Default);
    CHECK(r8580.mos6581 == ReSidChip{});
    CHECK(r8580.preset8580 == Preset8580::R5Soasc);
    CHECK(r8580.fastSampling); // not a model's
    CHECK(for8580.digiBoost);

    SidSound for6581 = sound;
    keepOnlyModel(for6581, ChipModel::Mos6581);
    const auto& r6581 = std::get<ReSidSettings>(for6581.values);
    CHECK(r6581.preset6581 == Preset6581::R2Soasc);
    CHECK(r6581.preset8580 == Preset8580::Default);
    CHECK(r6581.mos8580 == ReSidChip{});
    CHECK_FALSE(for6581.digiBoost);

    SidSound any = sound;
    keepOnlyModel(any, ChipModel::Auto);
    CHECK(any == sound);
}

TEST_CASE("sound: the presets' names and keys by engine")
{
    SidSound sound = defaultSound(Engine::ReSid);
    applyPreset(std::get<ReSidSettings>(sound.values), Preset6581::R3Soasc);
    CHECK(presetName(sound, ChipModel::Mos6581) == "6581R3 (SOASC)");
    CHECK(presetKey(sound, ChipModel::Mos6581) == "r3");
    CHECK(presetKey(sound, ChipModel::Auto) == "r3"); // Auto reads the 6581's
    std::get<ReSidSettings>(sound.values).preset8580 = Preset8580::Custom;
    CHECK(presetName(sound, ChipModel::Mos8580) == "Custom");
    CHECK(presetKey(sound, ChipModel::Mos8580) == "custom");

    sound = defaultSound(Engine::Lankila);
    applyLankilaPreset(std::get<LankilaSettings>(sound.values), ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    CHECK(presetName(sound, ChipModel::Mos6581) == "6581R4AR 3488 (Grue)");
    CHECK(presetKey(sound, ChipModel::Mos6581) == "grue-6581r4ar-3488");
    CHECK(presetKey(sound, ChipModel::Mos8580) == "default");
}

TEST_CASE("sound: fast sampling is reSID's only")
{
    SidSound sound = defaultSound(Engine::ReSid);
    CHECK_FALSE(fastSampling(sound));
    std::get<ReSidSettings>(sound.values).fastSampling = true;
    CHECK(fastSampling(sound));
    CHECK_FALSE(fastSampling(defaultSound(Engine::ReSidFp)));
    CHECK_FALSE(fastSampling(defaultSound(Engine::Lankila)));
}

TEST_CASE("sound: an unknown sampling method isn't valid")
{
    SidSound sound;
    sound.sampling = static_cast<Sampling>(7);
    std::string why;
    CHECK_FALSE(isValid(sound, &why));
    CHECK(why.find("sampling") != std::string::npos);
}

} // namespace
} // namespace flipsid
