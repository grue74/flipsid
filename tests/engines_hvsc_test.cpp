// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines on a real tune from the local HVSC copy (optional: skipped without it).
// Also prints each engine's render speed, which is only meaningful in a Release build.

#include "fixtures/engine_fixture.h"
#include "fixtures/hvsc_fixture.h"
#include "fixtures/psid_fixture.h"
#include "fixtures/skip.h"

#include <flipsid/engines/engine_settings.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>

#include <filesystem>
#include <span>
#include <string>

namespace flipsid {
namespace {

TEST_CASE("both engines play Commando" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const std::filesystem::path path =
        test::findHvscTune("/MUSICIANS/H/Hubbard_Rob/Commando.sid", whyNot);
    if (path.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }

    struct Variant {
        const char* name;
        Engine engine;
        Sampling sampling;
        bool fast;
    };
    constexpr Variant variants[] = {
        {"reSIDfp resample", Engine::ReSidFp, Sampling::Resample, false},
        {"reSIDfp interpolate", Engine::ReSidFp, Sampling::Interpolate, false},
        {"reSID resample", Engine::ReSid, Sampling::Resample, false},
        {"reSID resample fast", Engine::ReSid, Sampling::Resample, true},
        {"reSID interpolate", Engine::ReSid, Sampling::Interpolate, false},
        {"reSID interpolate fast", Engine::ReSid, Sampling::Interpolate, true},
    };

    constexpr unsigned sampleRate = 48000;
    constexpr double seconds = 5.0;
    for (const Variant& variant : variants) {
        // doctest prints a const char* in messages as a pointer.
        const std::string name = variant.name;
        CAPTURE(name);
        // separatorIsSlash: libsidplayfp would otherwise take ':' as the separator on
        // macOS, a classic Mac OS leftover.
        SidTune tune(path.string().c_str(), nullptr, true);
        REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));
        tune.selectSong(0);

        EngineSettings settings = test::monoSettings(variant.engine, variant.sampling);
        test::setFastSampling(settings, variant.fast);
        const test::RenderResult result =
            test::renderTune(tune, settings, static_cast<std::size_t>(seconds * sampleRate));

        // Commando starts playing at once; skip the first 0.1 s anyway.
        const auto steady = std::span<const short>(result.samples).subspan(sampleRate / 10);
        const double rms = test::acRms(steady);
        MESSAGE(name << ": RMS " << rms << ", " << seconds / result.seconds
                     << "x real time, config + load " << result.setupSeconds * 1000.0 << " ms");
        CHECK(rms > 1000.0);
    }
}

} // namespace
} // namespace flipsid
