// SPDX-License-Identifier: GPL-2.0-or-later
//
// tools/flipsid_render: the command line, chip presets in particular.

#include "render_options.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <sstream>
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

TEST_CASE("render options: the Lankila engine, its presets and its values")
{
    Result r = parse({"--engine", "lankila", "--lankila-preset6581", "Grue-6581R4AR-3488",
                      "--lankila-preset8580", "trurl-8580r5-1489", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.engine == Engine::Lankila);
    EngineSettings expected;
    expected.engine = Engine::Lankila;
    applyLankilaPreset(expected, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    applyLankilaPreset(expected, ChipModel::Mos8580,
                       *lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-1489"));
    CHECK(r.options.settings == expected);
    // sidplay2.ini's [FilterGrue6581R4AR_3488], as the spike rendered it.
    const Lankila6581& grue = r.options.settings.lankila6581;
    CHECK(grue.attenuation == 0.50);
    CHECK(grue.distortionNonlinearity == 3.3e6);
    CHECK(grue.voiceNonlinearity == 0.96);
    CHECK(grue.baseResistance == 1.45e6);
    CHECK(grue.offset == 1.75e8);
    CHECK(grue.steepness == 1.0055);
    CHECK(grue.minimumFetResistance == 1e4);
    // Lankila's presets leave the other engines' chip presets alone.
    CHECK(r.options.settings.preset6581 == Preset6581::Default);
    CHECK(r.options.settings.filter6581Curve == 0.5);

    // Every preset of both tables parses by its key.
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        const std::string key(preset.info.key);
        CAPTURE(key);
        r = parse({"--lankila-preset6581", key.c_str(), "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(r.options.settings.lankila6581 == preset.values);
        CHECK(lankilaPresetKey(ChipModel::Mos6581, r.options.settings.lankilaPreset6581) == key);
    }
    for (const LankilaPreset8580Info& preset : lankilaPresets8580()) {
        const std::string key(preset.info.key);
        CAPTURE(key);
        r = parse({"--lankila-preset8580", key.c_str(), "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(r.options.settings.lankila8580 == preset.values);
    }
}

TEST_CASE("render options: Lankila values given by name apply after the preset")
{
    // Before or after the preset on the line, and over several options: the same.
    for (const bool first : {true, false}) {
        CAPTURE(first);
        const Result r =
            first ? parse({"--lankila6581", "steepness=1.006,baseResistance=1.2e6", "--lankila6581",
                           "offset=2e8", "--lankila-preset6581", "grue-6581r4ar-3488", "in.sid",
                           "out.wav"})
                  : parse({"--lankila-preset6581", "grue-6581r4ar-3488", "--lankila6581",
                           "steepness=1.006,baseResistance=1.2e6", "--lankila6581", "offset=2e8",
                           "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        const Lankila6581& v = r.options.settings.lankila6581;
        CHECK(r.options.settings.lankilaPreset6581 == LankilaPreset::Custom);
        CHECK(v.steepness == 1.006);
        CHECK(v.baseResistance == 1.2e6);
        CHECK(v.offset == 2e8);
        CHECK(v.voiceNonlinearity == 0.96);       // still Grue's
        CHECK(v.minimumFetResistance == 1e4);     // still Grue's
        CHECK(r.options.settings.lankilaPreset8580 == LankilaPreset::Default);
    }

    // Every name reaches its own member, and a later one wins.
    Result r = parse({"--lankila6581",
                      "attenuation=0.4,distortionNonlinearity=2e6,voiceNonlinearity=0.95,"
                      "baseResistance=1e6,offset=3e8,steepness=1.01,minimumFetResistance=2e4,"
                      "attenuation=0.6",
                      "--lankila8580", "k=6,b=30", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.lankila6581 == Lankila6581{.attenuation = 0.6,
                                                         .distortionNonlinearity = 2e6,
                                                         .voiceNonlinearity = 0.95,
                                                         .baseResistance = 1e6,
                                                         .offset = 3e8,
                                                         .steepness = 1.01,
                                                         .minimumFetResistance = 2e4});
    CHECK(r.options.settings.lankila8580 == Lankila8580{.k = 6.0, .b = 30.0});
    CHECK(r.options.settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(r.options.settings.lankilaPreset8580 == LankilaPreset::Custom);

    // A value that is the preset's own changes nothing, so the preset keeps its name.
    r = parse({"--lankila-preset6581", "grue-6581r4ar-3488", "--lankila6581", "steepness=1.0055",
               "--lankila8580", "k=5.5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.lankilaPreset6581 ==
          *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    CHECK(r.options.settings.lankilaPreset8580 == LankilaPreset::Default);

    CHECK(parse({"--list-presets"}).parsed == Parsed::ListPresets);
}

TEST_CASE("render options: the values --list-presets prints read back as the presets")
{
    std::FILE* file = std::tmpfile();
    REQUIRE(file != nullptr);
    printPresets(file);
    std::rewind(file);
    std::string text;
    for (int c = std::fgetc(file); c != EOF; c = std::fgetc(file)) {
        text += static_cast<char>(c);
    }
    std::fclose(file);

    // Each Lankila preset is a line "  key  name" and then its values "    a=1 b=2".
    std::istringstream lines(text);
    std::string line;
    std::string key;
    const char* option = nullptr;
    int checked = 0;
    while (std::getline(lines, line)) {
        if (line.find("--lankila-preset6581") != std::string::npos) {
            option = "--lankila6581";
        } else if (line.find("--lankila-preset8580") != std::string::npos) {
            option = "--lankila8580";
        } else if (option != nullptr && line.starts_with("    ")) {
            std::string values = line.substr(4);
            std::replace(values.begin(), values.end(), ' ', ',');
            CAPTURE(key);
            CAPTURE(values);
            const bool is6581 = std::string_view(option) == "--lankila6581";
            const Result r = parse({option, values.c_str(), "in.sid", "out.wav"});
            REQUIRE(r.parsed == Parsed::Ok);
            const ChipModel model = is6581 ? ChipModel::Mos6581 : ChipModel::Mos8580;
            const LankilaPreset preset = *lankilaPresetFromKey(model, key);
            if (is6581) {
                CHECK(r.options.settings.lankila6581 == lankilaPreset6581(preset)->values);
            } else {
                CHECK(r.options.settings.lankila8580 == lankilaPreset8580(preset)->values);
            }
            ++checked;
        } else if (option != nullptr && line.starts_with("  ")) {
            key = line.substr(2, line.find(' ', 2) - 2);
        }
    }
    CHECK(checked == static_cast<int>(lankilaPresets6581().size() + lankilaPresets8580().size()));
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
        // A 6581 key is no 8580 preset, and "custom" is no preset at all.
        {{"--lankila-preset8580", "grue-6581r4ar-3488", "in.sid", "out.wav"},
         "unknown Lankila 8580 preset 'grue-6581r4ar-3488'"},
        {{"--lankila-preset6581", "custom", "in.sid", "out.wav"},
         "unknown Lankila 6581 preset 'custom'"},
        {{"--lankila6581", "steepness", "in.sid", "out.wav"}, "'steepness' isn't name=value"},
        {{"--lankila6581", "k=5", "in.sid", "out.wav"}, "unknown value 'k' (attenuation,"},
        {{"--lankila8580", "b=x", "in.sid", "out.wav"}, "b: 'x' isn't a number"},
        {{"--lankila8580", "k=6,", "in.sid", "out.wav"}, "'' isn't name=value"},
        {{"--lankila8580"}, "--lankila8580 needs a value"},
        {{"--lankila8580", "b=-12.5", "in.sid", "out.wav"}, "Lankila 8580 b must be 0..1000"},
        {{"--lankila6581", "voiceNonlinearity=0.5", "in.sid", "out.wav"},
         "Lankila 6581 voice nonlinearity must be"},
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
