// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Renders a tune through an engine set up by core/engines' factory, the way the player
// will: makeBuilder(), makeSidConfig(), config(), load(), applyAfterLoad().

#pragma once

#include "psid_fixture.h"

#include <flipsid/engines/engine_factory.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/sidplayfp.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace flipsid::test {

inline double secondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

struct RenderResult {
    std::vector<short> samples; // interleaved when stereo
    unsigned sids = 0;
    double setupSeconds = 0.0; // wall-clock time of config() and load()
    double seconds = 0.0;      // wall-clock time of the render alone
};

// afterLoad, if given, runs on the builder after applyAfterLoad(), before the render: for
// tests that set libsidplayfp's builder directly.
inline RenderResult renderTune(SidTune& tune, const EngineSettings& settings, std::size_t frames,
                               const std::function<void(sidbuilder&)>& afterLoad = {})
{
    std::string error;
    const std::unique_ptr<sidbuilder> builder = makeBuilder(settings, error);
    REQUIRE_MESSAGE(builder != nullptr, error);

    SidConfig config = makeSidConfig(settings, builder.get());
    // The default is a random delay; a fixed one keeps renders comparable.
    config.powerOnDelay = 0;

    // Declared after the builder, so it goes first: its chips belong to the builder.
    sidplayfp engine;
    RenderResult result;
    const auto setupStart = std::chrono::steady_clock::now();
    REQUIRE_MESSAGE(engine.config(config), std::string(engine.error()));
    REQUIRE_MESSAGE(engine.load(&tune), std::string(engine.error()));
    applyAfterLoad(engine, *builder, settings);
    if (afterLoad) {
        afterLoad(*builder);
    }
    result.setupSeconds = secondsSince(setupStart);

    result.sids = engine.installedSIDs();
    const auto start = std::chrono::steady_clock::now();
    result.samples = render(engine, frames, settings.stereo ? 2 : 1);
    result.seconds = secondsSince(start);
    return result;
}

inline RenderResult renderPsid(const std::vector<std::uint8_t>& file,
                               const EngineSettings& settings, std::size_t frames,
                               const std::function<void(sidbuilder&)>& afterLoad = {})
{
    SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
    REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));
    tune.selectSong(0);
    return renderTune(tune, settings, frames, afterLoad);
}

// reSID's options, on a reSID sound; the other engines have none, and keep theirs.
inline void setFastSampling(EngineSettings& settings, bool fast)
{
    if (auto* resid = std::get_if<ReSidSettings>(&settings.sound.values)) {
        resid->fastSampling = fast;
    }
}

inline void setDither(EngineSettings& settings, bool dither)
{
    if (auto* resid = std::get_if<ReSidSettings>(&settings.sound.values)) {
        resid->dither = dither;
    }
}

// The Lankila values of a Lankila sound.
inline LankilaSettings& lankilaOf(EngineSettings& settings)
{
    return std::get<LankilaSettings>(settings.sound.values);
}

// Mono at 48 kHz, which the measurements in the tests assume.
inline EngineSettings monoSettings(Engine engine, Sampling sampling = Sampling::Resample)
{
    EngineSettings settings;
    settings.sound = defaultSound(engine);
    settings.sound.sampling = sampling;
    settings.sampleRate = 48000;
    settings.stereo = false;
    return settings;
}

} // namespace flipsid::test
