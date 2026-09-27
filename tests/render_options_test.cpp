// SPDX-License-Identifier: GPL-2.0-or-later
//
// tools/flipsid_render: the command line, chip presets in particular.

#include "render_options.h"

#include <flipsid/engines/chip_presets.h>

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace flipsid::render {
namespace {

struct Result {
    Parsed parsed;
    Options options;
    std::string error;
};

Result parse(const std::vector<const char*>& args)
{
    Result result{};
    result.parsed = parseOptions(args, result.options, result.error);
    return result;
}

TEST_CASE("render options: the defaults and plain settings")
{
    Result r = parse({"in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings == EngineSettings{});
    CHECK(r.options.input == "in.sid");
    CHECK(r.options.output == "out.wav");

    r = parse({"--engine", "resid", "--sampling", "interpolate", "--chip", "8580", "--clock",
               "ntsc", "--seconds", "5", "--subtune", "3", "--lufs", "-21", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.engine == Engine::ReSid);
    CHECK(r.options.settings.sampling == Sampling::Interpolate);
    CHECK(r.options.settings.chip == ChipModel::Mos8580);
    CHECK(r.options.settings.clock == ClockMode::Ntsc);
    CHECK(r.options.seconds == 5.0);
    CHECK(r.options.subtune == 3);
    CHECK(r.options.targetLufs == -21.0);

    CHECK(parse({"--help"}).parsed == Parsed::Help);
}

TEST_CASE("render options: a chip preset sets both engines' values for its model")
{
    Result r = parse({"--preset6581", "r3", "--preset8580", "R5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    EngineSettings expected;
    applyPreset(expected, Preset6581::R3Soasc);
    applyPreset(expected, Preset8580::R5Soasc);
    CHECK(r.options.settings == expected);
    CHECK(r.options.settings.filter6581Curve == 0.60);
    CHECK(r.options.settings.residBias6581 == 700.0);
    CHECK(r.options.settings.residBias8580 == -2200.0);

    r = parse({"--preset6581", "r4", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.combinedWaveforms6581 == CombinedWaveforms::Strong);
    CHECK(r.options.settings.preset8580 == Preset8580::Default);
}

TEST_CASE("render options: settings given one by one apply after the preset and make it Custom")
{
    // Before or after the preset on the line: the same.
    for (const bool first : {true, false}) {
        CAPTURE(first);
        const Result r = first ? parse({"--curve6581", "0.4", "--preset6581", "r2", "in.sid", "out.wav"})
                               : parse({"--preset6581", "r2", "--curve6581", "0.4", "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(r.options.settings.preset6581 == Preset6581::Custom);
        CHECK(r.options.settings.filter6581Curve == 0.4);
        CHECK(r.options.settings.residBias6581 == 250.0); // still R2's
        CHECK(r.options.settings.preset8580 == Preset8580::Default);
    }

    // Each of a model's settings counts, and only for its own model.
    Result r = parse({"--waveforms8580", "weak", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.combinedWaveforms8580 == CombinedWaveforms::Weak);
    CHECK(r.options.settings.preset8580 == Preset8580::Custom);
    CHECK(r.options.settings.preset6581 == Preset6581::Default);

    r = parse({"--bias", "300", "in.sid", "out.wav"}); // the old name of --bias6581
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.residBias6581 == 300.0);
    CHECK(r.options.settings.preset6581 == Preset6581::Custom);

    // A value that is the preset's own changes nothing, so the preset keeps its name.
    r = parse({"--preset8580", "r5", "--bias8580", "-2200", "--curve6581", "0.5", "in.sid",
               "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.preset8580 == Preset8580::R5Soasc);
    CHECK(r.options.settings.preset6581 == Preset6581::Default);
}

TEST_CASE("render options: what doesn't parse says why")
{
    const struct {
        std::vector<const char*> args;
        const char* error;
    } cases[] = {
        {{"--preset6581", "r5", "in.sid", "out.wav"}, "unknown 6581 preset 'r5'"},
        {{"--preset8580", "custom", "in.sid", "out.wav"}, "unknown 8580 preset 'custom'"},
        {{"--waveforms6581", "medium", "in.sid", "out.wav"}, "isn't average, weak or strong"},
        {{"--curve6581", "1.5", "in.sid", "out.wav"}, "6581 filter curve must be 0..1"},
        {{"--bias8580", "x", "in.sid", "out.wav"}, "'x' isn't a number"},
        {{"--preset6581"}, "--preset6581 needs a value"},
        {{"--engine", "sidlite", "in.sid", "out.wav"}, "unknown engine 'sidlite'"},
        {{"--wobble", "in.sid", "out.wav"}, "unknown option '--wobble'"},
        {{"in.sid"}, "needs an input tune and an output file"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.error);
        const Result r = parse(c.args);
        CHECK(r.parsed == Parsed::Error);
        CHECK(r.error.find(c.error) != std::string::npos);
    }
}

} // namespace
} // namespace flipsid::render
