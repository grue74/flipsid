// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// tools/flipsid_render: the command line, which makes one sound as a profile has.

#include "render_options.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <string>
#include <variant>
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

const ReSidFpSettings& residFp(const Result& r)
{
    return std::get<ReSidFpSettings>(r.options.settings.sound.values);
}

const ReSidSettings& resid(const Result& r)
{
    return std::get<ReSidSettings>(r.options.settings.sound.values);
}

const LankilaSettings& lankila(const Result& r)
{
    return std::get<LankilaSettings>(r.options.settings.sound.values);
}

TEST_CASE("render options: the defaults and plain settings")
{
    Result r = parse({"in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings == EngineSettings{});
    CHECK(r.options.input == "in.sid");
    CHECK(r.options.output == "out.wav");
    CHECK(r.options.notes.empty());

    r = parse({"--engine", "resid", "--sampling", "interpolate", "--chip", "8580", "--clock",
               "ntsc", "--seconds", "5", "--subtune", "3", "--lufs", "-21", "--fast", "--dither",
               "--no-filter", "--digi-boost", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound.engine() == Engine::ReSid);
    CHECK(r.options.settings.sound.sampling == Sampling::Interpolate);
    CHECK_FALSE(r.options.settings.sound.filter);
    CHECK(r.options.settings.sound.digiBoost);
    CHECK(resid(r).fastSampling);
    CHECK(resid(r).dither);
    CHECK(r.options.settings.chip == ChipModel::Mos8580);
    CHECK(r.options.settings.clock == ClockMode::Ntsc);
    CHECK(r.options.seconds == 5.0);
    CHECK(r.options.subtune == 3);
    CHECK(r.options.targetLufs == -21.0);
    CHECK(r.options.notes.empty());

    CHECK(parse({"--help"}).parsed == Parsed::Help);
}

TEST_CASE("render options: a chip preset sets the engine's values for its model")
{
    Result r = parse({"--preset6581", "r3", "--preset8580", "R5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    ReSidFpSettings expected;
    applyPreset(expected, Preset6581::R3Soasc);
    applyPreset(expected, Preset8580::R5Soasc);
    CHECK(residFp(r) == expected);
    CHECK(residFp(r).mos6581.filterCurve == 0.60);

    r = parse({"--engine", "resid", "--preset6581", "r3", "--preset8580", "r5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).mos6581.bias == 700.0);
    CHECK(resid(r).mos8580.bias == -2200.0);
    CHECK(resid(r).preset6581 == Preset6581::R3Soasc);

    r = parse({"--preset6581", "r4", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(residFp(r).mos6581.combinedWaveforms == CombinedWaveforms::Strong);
    CHECK(residFp(r).preset8580 == Preset8580::Default);
}

TEST_CASE("render options: settings given one by one apply after the preset and make it Custom")
{
    // Before or after the preset on the line: the same.
    for (const bool first : {true, false}) {
        CAPTURE(first);
        const Result r = first ? parse({"--curve6581", "0.4", "--preset6581", "r2", "in.sid", "out.wav"})
                               : parse({"--preset6581", "r2", "--curve6581", "0.4", "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(residFp(r).preset6581 == Preset6581::Custom);
        CHECK(residFp(r).mos6581.filterCurve == 0.4);
        CHECK(residFp(r).preset8580 == Preset8580::Default);
    }

    // Each of a model's settings counts, and only for its own model.
    Result r = parse({"--waveforms8580", "weak", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(residFp(r).mos8580.combinedWaveforms == CombinedWaveforms::Weak);
    CHECK(residFp(r).preset8580 == Preset8580::Custom);
    CHECK(residFp(r).preset6581 == Preset6581::Default);

    r = parse({"--engine", "resid", "--bias", "300", "in.sid", "out.wav"}); // the old name of --bias6581
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).mos6581.bias == 300.0);
    CHECK(resid(r).preset6581 == Preset6581::Custom);

    // A value that is the preset's own changes nothing, so the preset keeps its name.
    r = parse({"--engine", "resid", "--preset8580", "r5", "--bias8580", "-2200", "in.sid",
               "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).preset8580 == Preset8580::R5Soasc);
    CHECK(resid(r).preset6581 == Preset6581::Default);
}

TEST_CASE("render options: another engine's options are ignored, with a note")
{
    // render_ab.sh passes the same options to every engine.
    Result r = parse({"--bias6581", "500", "--fast", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound == defaultSound(Engine::ReSidFp));
    CHECK(r.options.notes.size() == 2);
    CHECK(r.options.notes[0].find("--fast ignored: not reSIDfp's") != std::string::npos);

    r = parse({"--engine", "resid", "--curve6581", "0.2", "--lankila8580", "k=6", "in.sid",
               "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound == defaultSound(Engine::ReSid));
    CHECK(r.options.notes.size() == 2);

    r = parse({"--engine", "lankila", "--preset6581", "r3", "--dither", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound == defaultSound(Engine::Lankila));
    CHECK(r.options.notes.size() == 2);
}

TEST_CASE("render options: reSID's resampler and reSIDfp's experimental values")
{
    Result r = parse({"--engine", "resid", "--passband", "15000", "--resid-gain", "92",
                      "--preset6581", "r3", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).passband == 15000.0);
    CHECK(resid(r).resamplerGain == 92.0);
    CHECK(resid(r).preset6581 == Preset6581::R3Soasc); // no preset names them
    CHECK(r.options.notes.empty());

    r = parse({"--dac-leakage", "0.5", "--offset6581", "0", "--dcb-res", "1", "--preset6581",
               "r4", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(residFp(r).experimental ==
          ReSidFpExperimental{.dacLeakage = 0.5, .offset6581 = 0.0, .dcbRes = 1.0});
    CHECK(residFp(r).preset6581 == Preset6581::R4Soasc);
    CHECK(r.options.notes.empty());

    // Another engine's: ignored, noted, as the others are.
    r = parse({"--passband", "15000", "--resid-gain", "92", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound == defaultSound(Engine::ReSidFp));
    REQUIRE(r.options.notes.size() == 1);
    CHECK(r.options.notes[0].find("--passband and --resid-gain ignored") != std::string::npos);
    r = parse({"--engine", "lankila", "--dcb-res", "0.5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound == defaultSound(Engine::Lankila));
    REQUIRE(r.options.notes.size() == 1);
    CHECK(r.options.notes[0].find("--dcb-res ignored") != std::string::npos);
}

TEST_CASE("render options: reSID's external filter")
{
    Result r = parse({"--engine", "resid", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).externalFilter); // on unless asked: reSID's own default
    r = parse({"--engine", "resid", "--resid-ext-filter", "off", "--preset8580", "r5", "in.sid",
               "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK_FALSE(resid(r).externalFilter);
    CHECK(resid(r).preset8580 == Preset8580::R5Soasc); // no preset names it
    CHECK(r.options.notes.empty());
    r = parse({"--resid-ext-filter", "off", "--engine", "resid", "--resid-ext-filter", "on",
               "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(resid(r).externalFilter); // the last one counts, as with the other options

    // Another engine's: ignored, noted.
    for (const char* engine : {"residfp", "lankila"}) {
        CAPTURE(engine);
        r = parse({"--engine", engine, "--resid-ext-filter", "off", "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(r.options.settings.sound.engine() != Engine::ReSid);
        REQUIRE(r.options.notes.size() == 1);
        CHECK(r.options.notes[0].find("--resid-ext-filter ignored") != std::string::npos);
    }
}

TEST_CASE("render options: the Lankila engine, its presets and its values")
{
    Result r = parse({"--engine", "lankila", "--lankila-preset6581", "Grue-6581R4AR-3488",
                      "--lankila-preset8580", "trurl-8580r5-1489", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(r.options.settings.sound.engine() == Engine::Lankila);
    LankilaSettings expected;
    applyLankilaPreset(expected, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    applyLankilaPreset(expected, ChipModel::Mos8580,
                       *lankilaPresetFromKey(ChipModel::Mos8580, "trurl-8580r5-1489"));
    CHECK(lankila(r) == expected);
    // sidplay2.ini's [FilterGrue6581R4AR_3488], as the spike rendered it.
    const Lankila6581& grue = lankila(r).mos6581;
    CHECK(grue.attenuation == 0.50);
    CHECK(grue.distortionNonlinearity == 3.3e6);
    CHECK(grue.voiceNonlinearity == 0.96);
    CHECK(grue.baseResistance == 1.45e6);
    CHECK(grue.offset == 1.75e8);
    CHECK(grue.steepness == 1.0055);
    CHECK(grue.minimumFetResistance == 1e4);

    // Every preset of both tables parses by its key.
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        const std::string key(preset.info.key);
        CAPTURE(key);
        r = parse({"--engine", "lankila", "--lankila-preset6581", key.c_str(), "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(lankila(r).mos6581 == preset.values);
        CHECK(lankilaPresetKey(ChipModel::Mos6581, lankila(r).preset6581) == key);
    }
    for (const LankilaPreset8580Info& preset : lankilaPresets8580()) {
        const std::string key(preset.info.key);
        CAPTURE(key);
        r = parse({"--engine", "lankila", "--lankila-preset8580", key.c_str(), "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        CHECK(lankila(r).mos8580 == preset.values);
    }
}

TEST_CASE("render options: Lankila values given by name apply after the preset")
{
    // Before or after the preset on the line, and over several options: the same.
    for (const bool first : {true, false}) {
        CAPTURE(first);
        const Result r =
            first ? parse({"--engine", "lankila", "--lankila6581",
                           "steepness=1.006,baseResistance=1.2e6", "--lankila6581", "offset=2e8",
                           "--lankila-preset6581", "grue-6581r4ar-3488", "in.sid", "out.wav"})
                  : parse({"--engine", "lankila", "--lankila-preset6581", "grue-6581r4ar-3488",
                           "--lankila6581", "steepness=1.006,baseResistance=1.2e6",
                           "--lankila6581", "offset=2e8", "in.sid", "out.wav"});
        REQUIRE(r.parsed == Parsed::Ok);
        const Lankila6581& v = lankila(r).mos6581;
        CHECK(lankila(r).preset6581 == LankilaPreset::Custom);
        CHECK(v.steepness == 1.006);
        CHECK(v.baseResistance == 1.2e6);
        CHECK(v.offset == 2e8);
        CHECK(v.voiceNonlinearity == 0.96);       // still Grue's
        CHECK(v.minimumFetResistance == 1e4);     // still Grue's
        CHECK(lankila(r).preset8580 == LankilaPreset::Default);
    }

    // Every name reaches its own member, and a later one wins.
    Result r = parse({"--engine", "lankila", "--lankila6581",
                      "attenuation=0.4,distortionNonlinearity=2e6,voiceNonlinearity=0.95,"
                      "baseResistance=1e6,offset=3e8,steepness=1.01,minimumFetResistance=2e4,"
                      "attenuation=0.6",
                      "--lankila8580", "k=6,b=30", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(lankila(r).mos6581 == Lankila6581{.attenuation = 0.6,
                                            .distortionNonlinearity = 2e6,
                                            .voiceNonlinearity = 0.95,
                                            .baseResistance = 1e6,
                                            .offset = 3e8,
                                            .steepness = 1.01,
                                            .minimumFetResistance = 2e4});
    CHECK(lankila(r).mos8580 == Lankila8580{.k = 6.0, .b = 30.0});
    CHECK(lankila(r).preset6581 == LankilaPreset::Custom);
    CHECK(lankila(r).preset8580 == LankilaPreset::Custom);

    // A value that is the preset's own changes nothing, so the preset keeps its name.
    r = parse({"--engine", "lankila", "--lankila-preset6581", "grue-6581r4ar-3488",
               "--lankila6581", "steepness=1.0055", "--lankila8580", "k=5.5", "in.sid", "out.wav"});
    REQUIRE(r.parsed == Parsed::Ok);
    CHECK(lankila(r).preset6581 == *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    CHECK(lankila(r).preset8580 == LankilaPreset::Default);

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
        } else if (!line.empty() && !line.starts_with(" ")) {
            option = nullptr; // another section, such as reSIDfp-grue's
        } else if (option != nullptr && line.starts_with("    ")) {
            std::string values = line.substr(4);
            std::replace(values.begin(), values.end(), ' ', ',');
            CAPTURE(key);
            CAPTURE(values);
            const bool is6581 = std::string_view(option) == "--lankila6581";
            const Result r =
                parse({"--engine", "lankila", option, values.c_str(), "in.sid", "out.wav"});
            REQUIRE(r.parsed == Parsed::Ok);
            const ChipModel model = is6581 ? ChipModel::Mos6581 : ChipModel::Mos8580;
            const LankilaPreset preset = *lankilaPresetFromKey(model, key);
            if (is6581) {
                CHECK(lankila(r).mos6581 == lankilaPreset6581(preset)->values);
            } else {
                CHECK(lankila(r).mos8580 == lankilaPreset8580(preset)->values);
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
        {{"--engine", "lankila", "--lankila8580", "b=-12.5", "in.sid", "out.wav"},
         "Lankila 8580 b must be 0..1000"},
        {{"--engine", "lankila", "--lankila6581", "voiceNonlinearity=0.5", "in.sid", "out.wav"},
         "Lankila 6581 voice nonlinearity must be"},
        {{"--engine", "resid", "--passband", "21000", "in.sid", "out.wav"},
         "reSID passband (Hz) must be 0..20000"},
        {{"--engine", "resid", "--resid-gain", "101", "in.sid", "out.wav"},
         "reSID resampler gain (%) must be 90..100"},
        {{"--dac-leakage", "2", "in.sid", "out.wav"}, "reSIDfp DAC leakage must be 0..1"},
        {{"--offset6581", "-1", "in.sid", "out.wav"}, "reSIDfp 6581 offset must be 0..1"},
        {{"--dcb-res", "x", "in.sid", "out.wav"}, "'x' isn't a number"},
        {{"--resid-ext-filter", "no", "in.sid", "out.wav"},
         "--resid-ext-filter: 'no' isn't on or off"},
        {{"--resid-ext-filter"}, "--resid-ext-filter needs a value"},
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
