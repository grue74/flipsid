// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/settings: the settings document and the settings file; core/common's atomic file
// replacement.

#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/settings/json.h>
#include <flipsid/settings/settings.h>

#include <doctest/doctest.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

std::string readText(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeText(const fs::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    out << text;
}

bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

bool anyNoteMentions(const std::vector<std::string>& notes, const std::string& part)
{
    return std::ranges::any_of(notes, [&](const std::string& note) { return contains(note, part); });
}

std::vector<std::string> filesIn(const fs::path& dir)
{
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        names.push_back(fileio::utf8FromPath(entry.path().filename()));
    }
    std::ranges::sort(names);
    return names;
}

// Every field away from its default, with non-ASCII paths.
Settings unusualSettings()
{
    Settings s;
    s.hvscPath = "/Users/Jyrki Mäkinen/Musiikki/C64Music";
    s.songlengthsPath = "C:\\Users\\Søren\\HVSC\\Songlengths.md5";
    s.stilPath = "/home/なまえ/STIL.txt";
    s.romDirectory = "/opt/vice/data";
    s.outputDevice = "{0.0.0.00000000}.{a1b2c3d4-e5f6-7890-abcd-ef0123456789}";
    s.volume = 0.25f;
    s.muted = true;
    s.defaultSongLengthMs = 5 * 60 * 1000 + 30 * 1000;
    s.silenceSeconds = 0;
    s.fadeOutMs = 1500;
    s.playForever = true;
    s.playModes = {.shuffle = true, .repeat = RepeatMode::One, .stopAfterCurrent = true,
                   .allSubtunes = false};
    s.playDropped = false;
    s.lastDirectory = "/Volumes/Ünïcödé/tunes";
    s.panels = {{"Now Playing", true}, {"Engine", false}, {"Output", false}};
    s.window = {.width = 1234, .height = 777, .hasPosition = true, .x = -1500, .y = 40, .maximized = true};
    return s;
}

// Every engine setting away from its default.
EngineSettings unusualEngine()
{
    EngineSettings e;
    e.engine = Engine::ReSid;
    e.sampling = Sampling::Interpolate;
    e.fastSampling = true;
    e.dither = true;
    e.filter = false;
    e.chip = ChipModel::Mos8580;
    e.clock = ClockMode::Ntsc;
    e.digiBoost = true;
    applyPreset(e, Preset6581::R3Soasc);
    ChipValues custom = chipValues(e, ChipModel::Mos8580);
    custom.filterCurve = 0.8125;
    custom.residBias = -1234.5;
    custom.combinedWaveforms = CombinedWaveforms::Weak;
    editChipValues(e, ChipModel::Mos8580, custom);
    applyLankilaPreset(e, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    editLankila8580(e, {.k = 6.125, .b = 12.5});
    e.stereo = false;
    return e;
}

// The engine settings' members (readEngineSettings()), as profiles hold them.
struct EngineRead {
    EngineSettings settings;
    std::vector<std::string> notes;
};

EngineRead readEngine(const std::string& text)
{
    EngineRead read;
    std::string error;
    const json::Doc doc = json::parse(text, error);
    REQUIRE_MESSAGE(doc, error);
    readEngineSettings(json::Reader(yyjson_doc_get_root(doc.get()), "engine", &read.notes),
                       read.settings);
    return read;
}

std::string writeEngine(const EngineSettings& settings)
{
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);
    json::Writer writer(doc.get(), root);
    writeEngineSettings(writer, settings);
    return json::write(doc.get());
}

SettingsRead parse(const std::string& text)
{
    SettingsRead read;
    const bool ok = parseSettings(text, read);
    REQUIRE_MESSAGE(ok, (read.notes.empty() ? std::string() : read.notes.front()));
    return read;
}

TEST_CASE("settings: the defaults and every field survive a round trip")
{
    for (const Settings& settings : {Settings{}, unusualSettings()}) {
        const std::string text = serializeSettings(settings);
        REQUIRE(!text.empty());
        CHECK(contains(text, "\"schema\": 1"));
        const SettingsRead read = parse(text);
        CHECK(read.schema == Settings::schemaVersion);
        CHECK(read.notes.empty());
        CHECK(read.settings == settings);
    }
    // Written as UTF-8, not escaped, so the file stays readable.
    CHECK(contains(serializeSettings(unusualSettings()), "Mäkinen"));
}

TEST_CASE("settings: the file uses the documented names")
{
    Settings settings;
    settings.hvscPath = "/music/C64Music";
    settings.volume = 0.1f;
    const std::string text = serializeSettings(settings);
    CHECK(contains(text, "\"volume\": 0.1,")); // not 0.10000000149011612
    CHECK(contains(text, "\"hvsc\": \"/music/C64Music\""));
    CHECK(contains(text, "\"songlengths\": null")); // unset paths are null
    CHECK(contains(text, "\"defaultSongLengthMs\": 180000"));
    CHECK(contains(text, "\"fadeOutMs\": 0"));
    CHECK(text.back() == '\n');
    // The engine settings are profiles' now.
    CHECK_FALSE(contains(text, "\"engine\""));
}

TEST_CASE("engine settings: every member survives a round trip, with the documented names")
{
    for (const EngineSettings& settings : {EngineSettings{}, unusualEngine()}) {
        const EngineRead read = readEngine(writeEngine(settings));
        CHECK(read.notes.empty());
        CHECK(read.settings == settings);
    }
    EngineSettings settings;
    settings.chip = ChipModel::Mos6581;
    applyPreset(settings, Preset6581::R4Soasc);
    const std::string text = writeEngine(settings);
    CHECK(contains(text, "\"engine\": \"residfp\""));
    CHECK(contains(text, "\"chip\": \"6581\""));
    CHECK(contains(text, "\"clock\": \"auto\""));
    CHECK(contains(text, "\"preset6581\": \"r4\""));
    CHECK(contains(text, "\"combinedWaveforms6581\": \"strong\""));
}

TEST_CASE("engine settings: Lankila's presets and values, with the documented names")
{
    EngineSettings settings;
    settings.engine = Engine::Lankila;
    applyLankilaPreset(settings, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    const std::string text = writeEngine(settings);
    CHECK(contains(text, "\"engine\": \"lankila\""));
    CHECK(contains(text, "\"lankilaPreset6581\": \"grue-6581r4ar-3488\""));
    CHECK(contains(text, "\"lankilaPreset8580\": \"default\""));
    CHECK(contains(text, "\"lankila6581\": {"));
    CHECK(contains(text, "\"voiceNonlinearity\": 0.96"));
    CHECK(contains(text, "\"baseResistance\": 1450000"));
    CHECK(contains(text, "\"minimumFetResistance\": 10000"));
    CHECK(contains(text, "\"lankila8580\": {"));
    CHECK(contains(text, "\"k\": 5.5"));
    const EngineRead read = readEngine(text);
    CHECK(read.notes.empty());
    CHECK(read.settings == settings);

    // Custom values with a Custom name survive as they are.
    editLankila6581(settings, {.attenuation = 0.25,
                               .distortionNonlinearity = 2.0e6,
                               .voiceNonlinearity = 0.9,
                               .baseResistance = 1.2e6,
                               .offset = 3.0e8,
                               .steepness = 1.007,
                               .minimumFetResistance = 1.3e4});
    REQUIRE(settings.lankilaPreset6581 == LankilaPreset::Custom);
    const EngineRead custom = readEngine(writeEngine(settings));
    CHECK(custom.notes.empty());
    CHECK(custom.settings == settings);
}

TEST_CASE("engine settings: a Lankila preset named alone brings its values; changed values make "
          "it Custom")
{
    const EngineRead named = readEngine(
        R"({"lankilaPreset6581": "Grue-6581R4AR-3488", "lankilaPreset8580": "trurl-8580r5-1489"})");
    CHECK(named.notes.empty());
    CHECK(lankilaPresetKey(ChipModel::Mos6581, named.settings.lankilaPreset6581) ==
          "grue-6581r4ar-3488");
    CHECK(lankilaPresetKey(ChipModel::Mos8580, named.settings.lankilaPreset8580) ==
          "trurl-8580r5-1489");
    CHECK(named.settings.lankila6581.baseResistance == 1.45e6);
    CHECK(named.settings.lankila6581.offset == 1.75e8);
    CHECK(named.settings.lankila8580.k == 5.7);

    // A value given next to the preset overrides it, the rest stays the preset's.
    const EngineRead edited = readEngine(
        R"({"lankilaPreset6581": "grue-6581r4ar-3488", "lankila6581": {"steepness": 1.006}})");
    CHECK(edited.settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(edited.settings.lankila6581.steepness == 1.006);
    CHECK(edited.settings.lankila6581.baseResistance == 1.45e6);
    CHECK(anyNoteMentions(edited.notes, "engine.lankilaPreset6581"));

    // The preset's own values next to its name: still the preset, nothing noted.
    const EngineRead same = readEngine(
        R"({"lankilaPreset8580": "trurl-8580r5-3691", "lankila8580": {"k": 6.55, "b": 20}})");
    CHECK(same.notes.empty());
    CHECK(lankilaPresetKey(ChipModel::Mos8580, same.settings.lankilaPreset8580) ==
          "trurl-8580r5-3691");

    // Values alone, with no preset named: the Default preset's name doesn't fit them.
    const EngineRead valuesOnly = readEngine(R"({"lankila8580": {"k": 7}})");
    CHECK(valuesOnly.settings.lankilaPreset8580 == LankilaPreset::Custom);
    CHECK(valuesOnly.settings.lankila8580.k == 7.0);
    CHECK(valuesOnly.settings.lankila8580.b == 20.0);

    const EngineRead customNamed = readEngine(R"({"lankilaPreset6581": "custom"})");
    CHECK(customNamed.notes.empty());
    CHECK(customNamed.settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(customNamed.settings.lankila6581 == Lankila6581{});
    // Ignoring case, like every preset key.
    const EngineRead customCased =
        readEngine(R"({"lankilaPreset6581": "Custom", "preset8580": "CUSTOM"})");
    CHECK(customCased.notes.empty());
    CHECK(customCased.settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(customCased.settings.preset8580 == Preset8580::Custom);

    // An 8580 preset's key isn't a 6581 preset.
    const EngineRead unknown = readEngine(
        R"({"lankilaPreset6581": "trurl-8580r5-1489", "lankilaPreset8580": "nobody"})");
    CHECK(unknown.settings.lankilaPreset6581 == LankilaPreset::Default);
    CHECK(unknown.settings.lankilaPreset8580 == LankilaPreset::Default);
    CHECK(unknown.settings.lankila6581 == Lankila6581{});
    CHECK(anyNoteMentions(unknown.notes, "engine.lankilaPreset6581: unknown preset"));
    CHECK(anyNoteMentions(unknown.notes, "engine.lankilaPreset8580: unknown preset"));
}

TEST_CASE("engine settings: Lankila values out of range keep the preset's and are noted")
{
    const EngineRead read = readEngine(R"({"lankilaPreset6581": "grue-6581r4ar-3488",
        "lankila6581": {"attenuation": 1.5, "voiceNonlinearity": 0.2, "offset": -1,
                        "steepness": 1.0, "minimumFetResistance": "big",
                        "baseResistance": 1.3e6},
        "lankila8580": {"k": 100, "b": -5000}, "engine": "lankila"})");
    const LankilaPreset6581Info* grue =
        lankilaPreset6581(*lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    REQUIRE(grue != nullptr);
    const Lankila6581& v = read.settings.lankila6581;
    CHECK(read.settings.engine == Engine::Lankila);
    CHECK(v.attenuation == grue->values.attenuation);
    CHECK(v.voiceNonlinearity == grue->values.voiceNonlinearity);
    CHECK(v.offset == grue->values.offset);
    CHECK(v.steepness == grue->values.steepness);
    CHECK(v.minimumFetResistance == grue->values.minimumFetResistance);
    CHECK(v.baseResistance == 1.3e6); // the one good value is read
    CHECK(read.settings.lankila8580 == Lankila8580{});
    for (const char* key :
         {"engine.lankila6581.attenuation:", "engine.lankila6581.voiceNonlinearity:",
          "engine.lankila6581.offset:", "engine.lankila6581.steepness:",
          "engine.lankila6581.minimumFetResistance:", "engine.lankila8580.k:",
          "engine.lankila8580.b:"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, key));
    }
    CHECK(read.settings.lankilaPreset6581 == LankilaPreset::Custom);
    CHECK(read.settings.lankilaPreset8580 == LankilaPreset::Default);

    const EngineRead wrongType = readEngine(R"({"lankila6581": 3})");
    CHECK(wrongType.settings.lankila6581 == Lankila6581{});
    CHECK(anyNoteMentions(wrongType.notes, "engine.lankila6581:"));
}

TEST_CASE("engine settings: a file from before Lankila's engine reads it as the defaults")
{
    const EngineRead read = readEngine(R"({"engine": "resid", "preset6581": "r3"})");
    CHECK(read.notes.empty());
    CHECK(read.settings.lankilaPreset6581 == LankilaPreset::Default);
    CHECK(read.settings.lankilaPreset8580 == LankilaPreset::Default);
    CHECK(read.settings.lankila6581 == Lankila6581{});
    CHECK(read.settings.lankila8580 == Lankila8580{});
}

TEST_CASE("engine settings: a bad member keeps its default and is noted")
{
    const EngineRead read = readEngine(R"({"engine": "resid", "chip": "6582",
        "filter6581Curve": 2.0, "residBias8580": -9000, "dither": "yes",
        "combinedWaveforms8580": "WEAK"})");
    const EngineSettings& e = read.settings;
    const EngineSettings defaults;
    CHECK(e.engine == Engine::ReSid);
    CHECK(e.chip == defaults.chip);
    CHECK(e.filter6581Curve == defaults.filter6581Curve);
    CHECK(e.residBias8580 == defaults.residBias8580);
    CHECK(e.dither == defaults.dither);
    // Names are matched ignoring case; a changed strength makes the 8580 Custom.
    CHECK(e.combinedWaveforms8580 == CombinedWaveforms::Weak);
    CHECK(e.preset8580 == Preset8580::Custom);
    for (const char* key : {"engine.chip", "engine.filter6581Curve", "engine.residBias8580",
                            "engine.dither"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, std::string(key) + ":"));
    }
}

TEST_CASE("settings: missing members keep their defaults")
{
    const SettingsRead read = parse(R"({"schema": 1, "output": {"volume": 0.5}})");
    Settings expected;
    expected.volume = 0.5f;
    CHECK(read.settings == expected);
    CHECK(read.notes.empty());

    const SettingsRead empty = parse("{}");
    CHECK(empty.settings == Settings{});
    CHECK(empty.schema == 0);
    CHECK(anyNoteMentions(empty.notes, "schema: missing"));
}

TEST_CASE("settings: a bad member keeps its default and is noted, the rest is read")
{
    const SettingsRead read = parse(R"({
        "schema": 1,
        "paths": {"hvsc": 42, "roms": "/roms"},
        "engine": {"engine": "resid", "chip": "6582", "filter6581Curve": 2.0,
                   "residBias8580": -9000, "dither": "yes", "combinedWaveforms8580": "WEAK"},
        "output": {"volume": "loud", "muted": true},
        "playback": {"silenceSeconds": -1, "defaultSongLengthMs": 1.5, "fadeOutMs": 99999},
        "ui": {"panels": {"Engine": false, "Output": "no"}, "window": {"width": 800}},
        "engine2": []
    })");
    const Settings& s = read.settings;
    const Settings defaults;
    CHECK(s.hvscPath.empty());
    CHECK(s.romDirectory == "/roms");
    CHECK(s.volume == defaults.volume);
    CHECK(s.muted);
    CHECK(s.silenceSeconds == defaults.silenceSeconds);
    CHECK(s.defaultSongLengthMs == defaults.defaultSongLengthMs);
    CHECK(s.fadeOutMs == defaults.fadeOutMs);
    CHECK(s.panels == std::map<std::string, bool>{{"Engine", false}});
    CHECK(s.window == WindowPlacement{}); // a width without a height is no size

    for (const char* key : {"paths.hvsc", "output.volume",
                            "playback.silenceSeconds", "playback.defaultSongLengthMs",
                            "playback.fadeOutMs", "ui.panels.Output"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, std::string(key) + ":"));
    }
}

TEST_CASE("settings: a whole group of the wrong type is noted and skipped")
{
    const SettingsRead read = parse(R"({"schema": 1, "playback": "fast", "output": {"muted": true}})");
    CHECK(read.settings.defaultSongLengthMs == Settings{}.defaultSongLengthMs);
    CHECK(read.settings.muted);
    CHECK(anyNoteMentions(read.notes, "playback: expected an object"));
}

TEST_CASE("settings: text that isn't a JSON object isn't settings")
{
    for (const char* text : {"", "not json", "{\"schema\": 1,", "[1, 2]", "\"settings\"", "null"}) {
        CAPTURE(text);
        SettingsRead read;
        CHECK_FALSE(parseSettings(text, read));
        CHECK(read.settings == Settings{});
        CHECK_FALSE(read.notes.empty());
    }
    SettingsRead read;
    CHECK_FALSE(parseSettings("{\n  \"schema\": 1,\n  oops\n}", read));
    CHECK(anyNoteMentions(read.notes, "line 3"));
}

TEST_CASE("settings: hand edits with comments, trailing commas and a BOM are read")
{
    const SettingsRead read = parse("\xEF\xBB\xBF{\n"
                                    "  // my settings\n"
                                    "  \"schema\": 1,\n"
                                    "  \"output\": {\"muted\": true, /* for now */ },\n"
                                    "}\n");
    CHECK(read.settings.muted);
    CHECK(read.notes.empty());
}

TEST_CASE("engine settings: a preset named alone brings its values; changed values make it Custom")
{
    const EngineRead named = readEngine(R"({"preset6581": "R3", "preset8580": "r5"})");
    EngineSettings expected;
    applyPreset(expected, Preset6581::R3Soasc);
    applyPreset(expected, Preset8580::R5Soasc);
    CHECK(named.settings == expected);
    CHECK(named.notes.empty());

    const EngineRead edited = readEngine(R"({"preset6581": "r3", "filter6581Curve": 0.61})");
    CHECK(edited.settings.preset6581 == Preset6581::Custom);
    CHECK(edited.settings.filter6581Curve == doctest::Approx(0.61));
    CHECK(edited.settings.residBias6581 == doctest::Approx(700.0)); // the rest of R3
    CHECK(anyNoteMentions(edited.notes, "engine.preset6581"));

    const EngineRead unknown = readEngine(R"({"preset6581": "r9"})");
    CHECK(unknown.settings.preset6581 == Preset6581::Default);
    CHECK(anyNoteMentions(unknown.notes, "unknown preset"));
}

TEST_CASE("settings: an old file's engine group is kept, unused")
{
    const std::string file = R"({"schema": 1, "engine": {"engine": "resid", "dither": true}})";
    const SettingsRead read = parse(file);
    CHECK(read.notes.empty());
    CHECK(read.settings == Settings{});
    CHECK(contains(serializeSettings(read.settings, file), "\"dither\": true"));
}

TEST_CASE("settings: members this version doesn't know are kept when saving")
{
    const std::string file = R"({
        "schema": 1,
        "fromTheFuture": {"list": [1, 2, 3], "flag": true},
        "engine": {"engine": "resid", "someNewKnob": 0.25},
        "ui": {"panels": {"Browser": false, "Engine": true}, "theme": "light"}
    })";
    SettingsRead read = parse(file);
    read.settings.panels["Engine"] = false;

    const std::string saved = serializeSettings(read.settings, file);
    const SettingsRead again = parse(saved);
    CHECK(again.settings == read.settings);
    CHECK(contains(saved, "\"fromTheFuture\""));
    CHECK(contains(saved, "\"someNewKnob\": 0.25"));
    CHECK(contains(saved, "\"theme\": \"light\""));
    CHECK(again.settings.panels.at("Browser") == false);
    CHECK(again.settings.panels.at("Engine") == false);
    // The old engine group is no longer ours: kept as it was.
    CHECK(contains(saved, "\"engine\": \"resid\""));

    std::string error;
    const json::Doc doc = json::parse(saved, error);
    REQUIRE(doc);
    yyjson_val* future = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "fromTheFuture");
    CHECK(yyjson_arr_size(yyjson_obj_get(future, "list")) == 3);
}

TEST_CASE("settings: a newer schema is read as far as it's known, and kept")
{
    const std::string file = R"({"schema": 7, "output": {"muted": true}, "newGroup": {}})";
    const SettingsRead read = parse(file);
    CHECK(read.schema == 7);
    CHECK(read.settings.muted);
    CHECK(anyNoteMentions(read.notes, "newer flipSID"));
    const std::string saved = serializeSettings(read.settings, file);
    CHECK(contains(saved, "\"schema\": 7"));
    CHECK(contains(saved, "\"newGroup\""));
    // Without a file to keep, it's ours.
    CHECK(contains(serializeSettings(read.settings), "\"schema\": 1"));
}

TEST_CASE("settings: values the file can't hold are made safe when writing")
{
    Settings settings;
    settings.volume = std::numeric_limits<float>::quiet_NaN();
    settings.silenceSeconds = 100000;
    settings.fadeOutMs = 100000;
    settings.defaultSongLengthMs = 0;
    const SettingsRead read = parse(serializeSettings(settings));
    CHECK(read.settings.volume == 1.0f);
    CHECK(read.settings.silenceSeconds == maxSilenceSeconds);
    CHECK(read.settings.fadeOutMs == maxFadeOutMs);
    CHECK(read.settings.defaultSongLengthMs == minSongLengthMs);
    CHECK(read.notes.empty());
}

TEST_CASE("settings store: missing file, save, load again")
{
    test::TempDir dir;
    // A directory that doesn't exist yet: the first save makes it.
    SettingsStore store(dir / "prefs" / "settings.json");
    SettingsStore::Status status{};
    const SettingsRead first = store.load(&status);
    CHECK(status == SettingsStore::Status::Missing);
    CHECK(first.settings == Settings{});

    std::string error;
    const Settings settings = unusualSettings();
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(filesIn(dir / "prefs") == std::vector<std::string>{"settings.json"});

    SettingsStore reopened(dir / "prefs" / "settings.json");
    const SettingsRead second = reopened.load(&status);
    CHECK(status == SettingsStore::Status::Loaded);
    CHECK(second.notes.empty());
    CHECK(second.settings == settings);
}

TEST_CASE("settings store: a corrupt file is kept as .bad and the defaults are used")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    const std::string garbage = "{\"schema\": 1, \"output\": {\"volume\": 0.5";
    writeText(file, garbage);

    SettingsStore store(file);
    SettingsStore::Status status{};
    const SettingsRead read = store.load(&status);
    CHECK(status == SettingsStore::Status::Corrupt);
    CHECK(read.settings == Settings{});
    CHECK(anyNoteMentions(read.notes, "not valid JSON"));
    CHECK(anyNoteMentions(read.notes, "settings.json.bad"));
    CHECK(readText(store.badCopyPath()) == garbage);
    CHECK(readText(file) == garbage); // replaced only by the next save

    std::string error;
    Settings settings;
    settings.muted = true;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    SettingsStore reopened(file);
    CHECK(reopened.load(&status).settings == settings);
    CHECK(status == SettingsStore::Status::Loaded);
    CHECK(readText(store.badCopyPath()) == garbage);
}

TEST_CASE("settings store: a file that can't be read isn't replaced")
{
    test::TempDir dir;
    // A folder where the file should be: there, but not readable as a file.
    fs::create_directories(dir / "settings.json" / "inside");
    SettingsStore store(dir / "settings.json");
    SettingsStore::Status status{};
    const SettingsRead read = store.load(&status);
    CHECK(status == SettingsStore::Status::Unreadable);
    CHECK(read.settings == Settings{});
    CHECK_FALSE(read.notes.empty());
    std::string error;
    CHECK_FALSE(store.save(Settings{}, error));
    CHECK_FALSE(error.empty());
    CHECK(fs::is_directory(dir / "settings.json" / "inside"));
}

TEST_CASE("settings store: unknown members survive a load and save through the file")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 1, "library": {"cache": "big"}, "output": {"volume": 0.5}})");
    SettingsStore store(file);
    SettingsRead read = store.load();
    CHECK(read.settings.volume == 0.5f);
    read.settings.volume = 0.75f;
    std::string error;
    REQUIRE(store.save(read.settings, error));
    // And again: what was preserved stays preserved over several saves.
    read.settings.muted = true;
    REQUIRE(store.save(read.settings, error));
    const std::string text = readText(file);
    CHECK(contains(text, "\"cache\": \"big\""));
    CHECK(contains(text, "\"volume\": 0.75"));
    CHECK(contains(text, "\"muted\": true"));
}

TEST_CASE("settings store: values a newer version wrote, which this one can't use, survive")
{
    // A newer flipSID's engine and preset names, and a range this version doesn't allow.
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 2,
        "engine": {"engine": "websid", "preset6581": "r2-future"},
        "playback": {"silenceSeconds": 1200},
        "ui": {"window": {"width": 1200, "height": 760}}})");
    SettingsStore store(file);
    SettingsRead read = store.load();
    CHECK(read.settings.silenceSeconds == Settings{}.silenceSeconds);

    // The window moved: that is saved, and the rest stays the newer version's.
    read.settings.window.width = 1000;
    std::string error;
    REQUIRE_MESSAGE(store.save(read.settings, error), error);
    std::string text = readText(file);
    CHECK(contains(text, "\"schema\": 2"));
    CHECK(contains(text, "\"engine\": \"websid\""));
    CHECK(contains(text, "\"preset6581\": \"r2-future\""));
    CHECK(contains(text, "\"silenceSeconds\": 1200"));
    CHECK(contains(text, "\"width\": 1000"));

    // Once the user sets the silence here, it's theirs.
    read.settings.silenceSeconds = 5;
    REQUIRE_MESSAGE(store.save(read.settings, error), error);
    text = readText(file);
    CHECK(contains(text, "\"silenceSeconds\": 5"));
    CHECK(contains(text, "\"engine\": \"websid\""));
}

TEST_CASE("settings store: two instances, and a hand edit, keep each other's changes")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 1, "output": {"volume": 1.0}})");
    SettingsStore first(file);
    SettingsStore second(file);
    Settings a = first.load().settings;
    Settings b = second.load().settings;
    std::string error;

    a.playForever = true;
    REQUIRE_MESSAGE(first.save(a, error), error);
    b.volume = 0.5f;
    REQUIRE_MESSAGE(second.save(b, error), error);
    SettingsRead both = SettingsStore(file).load();
    CHECK(both.settings.playForever);
    CHECK(both.settings.volume == 0.5f);

    // Edited by hand while the first one runs; its next save of something else keeps it.
    std::string text = readText(file);
    const std::string unmuted = "\"muted\": false";
    const std::size_t at = text.find(unmuted);
    REQUIRE(at != std::string::npos);
    text.replace(at, unmuted.size(), "\"muted\": true");
    writeText(file, text);
    a.fadeOutMs = 2000;
    REQUIRE_MESSAGE(first.save(a, error), error);
    const SettingsRead after = SettingsStore(file).load();
    CHECK(after.settings.muted);
    CHECK(after.settings.volume == 0.5f);
    CHECK(after.settings.fadeOutMs == 2000);
    CHECK(after.settings.playForever);

    // A setting both changed: the last save wins.
    a.volume = 0.25f;
    REQUIRE_MESSAGE(first.save(a, error), error);
    CHECK(SettingsStore(file).load().settings.volume == 0.25f);
}

TEST_CASE("settings: text that isn't UTF-8 is kept as its bytes, both ways")
{
    // A folder name in Latin-1 on Linux, as a dropped file or the command line gives it.
    Settings settings;
    settings.lastDirectory = "/tmp/M\xFCsik";
    settings.hvscPath = "/home/x/M\xFCsik/C64Music";
    const std::string text = serializeSettings(settings);
    REQUIRE_FALSE(text.empty());
    const SettingsRead read = parse(text);
    CHECK(read.settings == settings);

    // A hand edit saved in Latin-1: only that string is odd, the rest is read.
    const SettingsRead edited = parse("{\"schema\": 1, \"paths\": {\"hvsc\": "
                                      "\"/Users/x/M\xFCsik\"}, \"output\": {\"volume\": 0.3}}");
    CHECK(edited.settings.hvscPath == "/Users/x/M\xFCsik");
    CHECK(edited.settings.volume == 0.3f);

    test::TempDir dir;
    SettingsStore store(dir / "settings.json");
    std::string error;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    settings.volume = 0.5f; // saved again, still with the odd bytes
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(SettingsStore(dir / "settings.json").load().settings == settings);
}

TEST_CASE("settings: a document nested too deep isn't settings")
{
    // Written back pretty-printed, 10,000 levels would be 200 MB.
    std::string deep = "{\"schema\": 1, \"x\": ";
    for (int i = 0; i < 10000; ++i) {
        deep += "{\"a\": ";
    }
    deep += "1";
    deep += std::string(10000, '}');
    deep += "}";
    SettingsRead read;
    CHECK_FALSE(parseSettings(deep, read));
    CHECK(anyNoteMentions(read.notes, "nested"));

    // Settings' own depth, and some to spare, is fine.
    std::string fine = "{\"schema\": 1, \"x\": ";
    for (int i = 0; i < 20; ++i) {
        fine += "[";
    }
    fine += std::string(20, ']') + "}";
    SettingsRead ok;
    CHECK(parseSettings(fine, ok));
}

TEST_CASE("settings store: works in a directory with a non-ASCII name")
{
    test::TempDir dir;
    const fs::path prefs = dir.path() / fileio::pathFromUtf8("Käyttäjä ÅÖ 設定");
    SettingsStore store(prefs / "settings.json");
    Settings settings;
    settings.lastDirectory = fileio::utf8FromPath(prefs);
    std::string error;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(fs::is_regular_file(prefs / "settings.json"));
    SettingsStore reopened(prefs / "settings.json");
    CHECK(reopened.load().settings == settings);
}

TEST_CASE("file io: writeFileAtomically writes, replaces and leaves no temporary file")
{
    test::TempDir dir;
    const fs::path file = dir / "sub" / "data.json";
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "a longer first version\n", error), error);
    CHECK(readText(file) == "a longer first version\n");
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "short", error), error);
    CHECK(readText(file) == "short"); // nothing left over from the longer one
    REQUIRE(fileio::writeFileAtomically(file, "", error));
    CHECK(readText(file).empty());
    CHECK(filesIn(dir / "sub") == std::vector<std::string>{"data.json"});
    CHECK(fileio::temporaryPathFor(file).parent_path() == file.parent_path());
}

TEST_CASE("file io: a failed write leaves the old file as it was")
{
    test::TempDir dir;
    const fs::path file = dir / "data.json";
    writeText(file, "old");
    std::string error;

    // The temporary file can't be created.
    fs::create_directories(fileio::temporaryPathFor(file) / "blocker");
    CHECK_FALSE(fileio::writeFileAtomically(file, "new", error));
    CHECK_FALSE(error.empty());
    CHECK(readText(file) == "old");
    fs::remove_all(fileio::temporaryPathFor(file));

    // The target is a folder with something in it, which can't be replaced by a file.
    const fs::path folder = dir / "folder";
    fs::create_directories(folder / "inside");
    error.clear();
    CHECK_FALSE(fileio::writeFileAtomically(folder, "new", error));
    CHECK_FALSE(error.empty());
    CHECK(fs::is_directory(folder / "inside"));
    CHECK(filesIn(dir.path()) == std::vector<std::string>{"data.json", "folder"});
}

TEST_CASE("file io: non-ASCII names, and a leftover temporary file is overwritten")
{
    test::TempDir dir;
    const fs::path file = dir.path() / fileio::pathFromUtf8("Ärrä ñ 日本") / fileio::pathFromUtf8("sëttings.json");
    std::string error;
    fs::create_directories(file.parent_path());
    writeText(fileio::temporaryPathFor(file), "left over from a crash, and longer than the new data");
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "ü", error), error);
    CHECK(readText(file) == "ü");
    CHECK_FALSE(fs::exists(fileio::temporaryPathFor(file)));

    std::string data;
    REQUIRE(fileio::readWholeFile(file, data, error));
    CHECK(data == "ü");
    CHECK(fileio::utf8FromPath(file.filename()) == "sëttings.json");
}

TEST_CASE("file io: temporary files a crashed process left are removed when they're old")
{
    test::TempDir dir;
    const fs::path file = dir / "data.json";
    const auto old = fs::file_time_type::clock::now() - std::chrono::minutes(5);
    const auto leave = [&](const std::string& name, bool isOld) {
        writeText(dir / name, "left over");
        if (isOld) {
            fs::last_write_time(dir / name, old);
        }
    };
    leave("data.json.12345.tmp", true);  // a dead process's: removed
    leave("data.json.23456.tmp", false); // may be another instance writing now: kept
    leave("data.json.backup.tmp", true); // not ours
    leave("other.json.12345.tmp", true); // another file's
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "new", error), error);
    CHECK(filesIn(dir.path()) == std::vector<std::string>{"data.json", "data.json.23456.tmp",
                                                          "data.json.backup.tmp",
                                                          "other.json.12345.tmp"});
}

TEST_CASE("file io: readWholeFile refuses files over the limit and reports missing ones")
{
    test::TempDir dir;
    writeText(dir / "big", std::string(100, 'x'));
    std::string data;
    std::string error;
    CHECK_FALSE(fileio::readWholeFile(dir / "big", data, error, 99));
    CHECK(contains(error, "too large"));
    CHECK(fileio::readWholeFile(dir / "big", data, error, 100));
    CHECK(data.size() == 100);
    error.clear();
    CHECK_FALSE(fileio::readWholeFile(dir / "missing", data, error));
    CHECK_FALSE(error.empty());
}

#ifndef _WIN32
TEST_CASE("file io: a replaced file keeps its permissions")
{
    test::TempDir dir;
    const fs::path file = dir / "private.json";
    writeText(file, "old");
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    std::string error;
    REQUIRE(fileio::writeFileAtomically(file, "new", error));
    CHECK(fs::status(file).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
}

TEST_CASE("file io: a file behind a symbolic link is replaced where it is, and the link kept")
{
    // As dotfile managers (stow, chezmoi) link settings.json into a folder of their own.
    test::TempDir dir;
    const fs::path real = dir / "dotfiles" / "settings.json";
    const fs::path link = dir / "prefs" / "settings.json";
    writeText(real, "old");
    fs::create_directories(link.parent_path());
    fs::create_symlink(fs::path("..") / "dotfiles" / "settings.json", link);
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(link, "new", error), error);
    CHECK(fs::is_symlink(link));
    CHECK(readText(real) == "new");
    CHECK(filesIn(dir / "dotfiles") == std::vector<std::string>{"settings.json"});
    CHECK(filesIn(dir / "prefs") == std::vector<std::string>{"settings.json"});
}
#endif

} // namespace
} // namespace flipsid
