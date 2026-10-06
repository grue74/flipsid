// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/profiles: the profile model, the built-ins and defaults, and profiles.json.

#include "fixtures/temp_dir.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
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

ProfilesRead parse(const std::string& text)
{
    ProfilesRead read;
    CHECK(parseProfiles(text, read));
    return read;
}

// A profile with nothing at its default.
Profile unusualProfile()
{
    Profile profile;
    profile.id = "0f2c8e6a-1b3d-4c5e-8f70-9a1b2c3d4e5f";
    profile.name = "My 8580 \xc3\xa4";
    profile.model = ChipModel::Mos8580;
    profile.gainDb = -3.5;
    profile.engine.engine = Engine::ReSid;
    profile.engine.sampling = Sampling::Interpolate;
    profile.engine.fastSampling = true;
    profile.engine.dither = true;
    profile.engine.filter = false;
    profile.engine.clock = ClockMode::Ntsc;
    profile.engine.digiBoost = true;
    applyPreset(profile.engine, Preset6581::R4Soasc);
    profile.engine.residBias8580 = -2200.0;
    profile.engine.preset8580 = Preset8580::Custom;
    profile.engine.stereo = false;
    return profile;
}

bool isUuid(const std::string& id)
{
    if (id.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        const char c = id[i];
        if (dash != (c == '-') || (!dash && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))) {
            return false;
        }
    }
    return id[14] == '4' && std::string_view("89ab").find(id[19]) != std::string_view::npos;
}

} // namespace

TEST_CASE("profiles: new ids are version 4 UUIDs and differ")
{
    std::set<std::string> ids;
    for (int i = 0; i < 100; ++i) {
        const std::string id = newProfileId();
        CHECK_MESSAGE(isUuid(id), id);
        ids.insert(id);
    }
    CHECK(ids.size() == 100);
}

TEST_CASE("profiles: the built-ins")
{
    const Profile p6581 = builtInProfile(ChipModel::Mos6581);
    const Profile p8580 = builtInProfile(ChipModel::Mos8580);
    CHECK(p6581.id == builtIn6581Id);
    CHECK(p8580.id == builtIn8580Id);
    CHECK(p6581.name == "Default 6581");
    CHECK(p8580.name == "Default 8580");
    CHECK(p6581.model == ChipModel::Mos6581);
    CHECK(p8580.model == ChipModel::Mos8580);
    // The app's defaults, with the profile's chip.
    EngineSettings expected;
    expected.chip = ChipModel::Mos6581;
    CHECK(p6581.engine == expected);
    expected.chip = ChipModel::Mos8580;
    CHECK(p8580.engine == expected);
    CHECK(builtInProfile(ChipModel::Auto) == p6581);
    CHECK(isBuiltIn(builtIn6581Id));
    CHECK(isBuiltIn(builtIn8580Id));
    CHECK_FALSE(isBuiltIn(newProfileId()));
    CHECK(isUuid(std::string(builtIn6581Id)));
    CHECK(isUuid(std::string(builtIn8580Id)));
}

TEST_CASE("profiles: normalize")
{
    Profile profile;
    profile.engine.sampleRate = 96000;
    profile.model = ChipModel::Mos8580;
    profile.engine.chip = ChipModel::Auto;
    profile.gainDb = 100.0;
    normalize(profile);
    CHECK(profile.engine.sampleRate == EngineSettings{}.sampleRate);
    CHECK(profile.engine.chip == ChipModel::Mos8580); // the profile decides the chip
    CHECK(profile.gainDb == maxGainDb);

    profile.model = ChipModel::Auto;
    profile.engine.chip = ChipModel::Mos8580;
    profile.gainDb = std::numeric_limits<double>::quiet_NaN();
    normalize(profile);
    CHECK(profile.model == ChipModel::Mos6581);
    CHECK(profile.engine.chip == ChipModel::Mos6581);
    CHECK(profile.gainDb == 0.0);
}

TEST_CASE("profiles: the hash is the sound's")
{
    const Profile base = unusualProfile();
    const std::string hash = profileHash(base);
    CHECK(hash.starts_with("fnv1a64:"));
    CHECK(hash.size() == 8 + 16);
    CHECK(profileHash(base) == hash);

    SUBCASE("id, name, preset names and the sample rate don't count")
    {
        Profile other = base;
        other.id = newProfileId();
        other.name = "Something else";
        other.engine.preset6581 = Preset6581::Custom;
        other.engine.sampleRate = 44100;
        CHECK(profileHash(other) == hash);
    }
    SUBCASE("every setting that makes the sound does")
    {
        Profile other = base;
        other.gainDb = -3.0;
        CHECK(profileHash(other) != hash);
        other = base;
        other.model = ChipModel::Mos6581;
        CHECK(profileHash(other) != hash);
        other = base;
        other.engine.residBias8580 = -2100.0;
        CHECK(profileHash(other) != hash);
        other = base;
        other.engine.stereo = true;
        CHECK(profileHash(other) != hash);
        other = base;
        other.engine.filter6581Curve = 0.51;
        CHECK(profileHash(other) != hash);
    }
    CHECK(profileHash(builtInProfile(ChipModel::Mos6581)) !=
          profileHash(builtInProfile(ChipModel::Mos8580)));
}

TEST_CASE("profiles: members this version doesn't know travel with the profile")
{
    const std::string text = R"({ "profiles": [
        { "id": "a", "name": "A", "zeta": [2, 1], "ciaModel": "8521",
          "engine": { "newKnob": 0.25, "chip": "8580", "aNested": { "y": 1, "x": 2 } } }
    ] })";
    const ProfilesRead read = parse(text);
    REQUIRE(read.profiles.userProfiles().size() == 1);
    const Profile& profile = read.profiles.userProfiles()[0];
    // Sorted at every level; arrays as they were.
    CHECK(profile.extra ==
          R"({"ciaModel":"8521","engine":{"aNested":{"x":2,"y":1},"newKnob":0.25},"zeta":[2,1]})");
    CHECK(profile.model == ChipModel::Mos8580); // no model: the engine's chip

    // They count in the hash...
    Profile without = profile;
    without.extra.clear();
    CHECK(profileHash(without) != profileHash(profile));
    // ...and are written back after the known members, into playlists too.
    const std::string saved = serializeProfiles(read.profiles);
    CHECK(contains(saved, "\"ciaModel\": \"8521\""));
    CHECK(contains(saved, "\"newKnob\": 0.25"));
    CHECK(saved.find("\"engine\"") < saved.find("\"ciaModel\""));
    CHECK(parse(saved).profiles == read.profiles);
}

TEST_CASE("profiles: the hash doesn't depend on the order of the members")
{
    const ProfilesRead first = parse(R"({ "profiles": [
        { "id": "a", "name": "A", "model": "8580", "gainDb": -2, "extra1": 1,
          "extra2": {"p": 1, "q": 2},
          "engine": { "engine": "resid", "residBias8580": -2200, "newKnob": true } } ] })");
    const ProfilesRead second = parse(R"({ "profiles": [
        { "engine": { "newKnob": true, "residBias8580": -2200, "engine": "resid" },
          "extra2": {"q": 2, "p": 1}, "extra1": 1, "gainDb": -2, "model": "8580",
          "name": "B", "id": "b" } ] })");
    REQUIRE(first.profiles.userProfiles().size() == 1);
    REQUIRE(second.profiles.userProfiles().size() == 1);
    CHECK(profileHash(first.profiles.userProfiles()[0]) ==
          profileHash(second.profiles.userProfiles()[0]));
}

TEST_CASE("profiles: members are always written in the same order")
{
    ProfileSet set;
    set.add(unusualProfile());
    const std::string text = serializeProfiles(set);
    std::size_t at = 0;
    for (const std::string key : {"\"id\"", "\"name\"", "\"schema\"", "\"hash\"", "\"model\"",
                                  "\"gainDb\"", "\"engine\""}) {
        const std::size_t found = text.find(key, at);
        CHECK_MESSAGE(found != std::string::npos, key);
        at = found;
    }
    // Reading it back and writing it again gives the same text.
    CHECK(serializeProfiles(parse(text).profiles) == text);
}

TEST_CASE("profile set: defaults, adding, updating and removing")
{
    ProfileSet set;
    CHECK(set.userProfiles().empty());
    CHECK(set.find(builtIn6581Id) == &set.builtIns()[0]);
    CHECK(set.find(builtIn8580Id) == &set.builtIns()[1]);
    CHECK(set.find("nope") == nullptr);
    CHECK(set.defaultFor(ChipModel::Mos6581).id == builtIn6581Id);
    CHECK(set.defaultFor(ChipModel::Mos8580).id == builtIn8580Id);
    CHECK(set.defaultFor(ChipModel::Auto).id == builtIn6581Id);

    CHECK(set.setUnknownDefault(ChipModel::Mos8580));
    CHECK(set.defaultFor(ChipModel::Auto).id == builtIn8580Id);
    CHECK_FALSE(set.setUnknownDefault(ChipModel::Auto));

    Profile mine = unusualProfile();
    const std::string id = set.add(mine);
    CHECK(id == mine.id);
    REQUIRE(set.find(id) != nullptr);
    CHECK(set.find(id)->name == mine.name);

    // A taken, a built-in's or an empty id gets a new one.
    CHECK(set.add(mine) != id);
    mine.id = builtIn8580Id;
    CHECK(isUuid(set.add(mine)));
    mine.id.clear();
    CHECK(isUuid(set.add(mine)));
    CHECK(set.userProfiles().size() == 4);

    CHECK(set.setDefault(ChipModel::Mos8580, id));
    CHECK(set.defaultFor(ChipModel::Mos8580).id == id);
    CHECK(set.defaultFor(ChipModel::Auto).id == id);
    CHECK_FALSE(set.setDefault(ChipModel::Mos6581, "nope"));
    CHECK_FALSE(set.setDefault(ChipModel::Auto, id));

    Profile changed = *set.find(id);
    changed.name = "Renamed";
    CHECK(set.update(changed));
    CHECK(set.find(id)->name == "Renamed");
    Profile builtIn = builtInProfile(ChipModel::Mos6581);
    builtIn.gainDb = 6.0;
    CHECK_FALSE(set.update(builtIn));
    CHECK(set.find(builtIn6581Id)->gainDb == 0.0);

    CHECK_FALSE(set.remove(builtIn6581Id));
    CHECK_FALSE(set.remove("nope"));
    CHECK(set.remove(id));
    CHECK(set.find(id) == nullptr);
    CHECK(set.userProfiles().size() == 3);
    // The default that was it is the built-in again.
    CHECK(set.defaults().for8580 == builtIn8580Id);
    CHECK(set.defaultFor(ChipModel::Mos8580).id == builtIn8580Id);
}

TEST_CASE("profiles file: round trip")
{
    ProfileSet set;
    const std::string id = set.add(unusualProfile());
    Profile second;
    second.name = "Second";
    const std::string secondId = set.add(second);
    set.setDefault(ChipModel::Mos6581, secondId);
    set.setDefault(ChipModel::Mos8580, id);
    set.setUnknownDefault(ChipModel::Mos8580);

    const std::string text = serializeProfiles(set);
    CHECK(contains(text, "\"schema\": 1"));
    CHECK(contains(text, "\"hash\": \"fnv1a64:"));
    CHECK(contains(text, "\"unknown\": \"8580\""));
    const ProfilesRead read = parse(text);
    CHECK(read.schema == 1);
    CHECK(read.notes.empty());
    CHECK(read.profiles == set);
    // Built-ins aren't written: they come from the app.
    CHECK_FALSE(contains(text, std::string(builtIn6581Id)));
    CHECK_FALSE(contains(text, "Default 6581"));
}

TEST_CASE("profiles file: read forgivingly")
{
    const std::string text = R"({
        // comments are fine
        "schema": 1,
        "defaults": { "6581": "missing-id", "8580": "b", "unknown": "8580" },
        "profiles": [
            { "id": "a", "name": "A", "model": "8580", "gainDb": 99,
              "engine": { "engine": "resid", "chip": "sixtyfive" } },
            { "id": "b", "model": "6581", "engine": { "chip": "8580" } },
            { "name": "No id", "engine": { "chip": "8580" } },
            { "id": "a", "name": "A again" },
            { "id": "6bf9a649-0ee7-4561-a08f-94079cf2a893", "name": "Fake built-in" },
            42,
        ],
    })";
    const ProfilesRead read = parse(text);
    const ProfileSet& set = read.profiles;
    REQUIRE(set.userProfiles().size() == 4);

    const Profile& a = set.userProfiles()[0];
    CHECK(a.id == "a");
    CHECK(a.model == ChipModel::Mos8580);
    CHECK(a.gainDb == 0.0);
    CHECK(a.engine.engine == Engine::ReSid);
    CHECK(a.engine.chip == ChipModel::Mos8580);
    CHECK(anyNoteMentions(read.notes, "profiles[0].gainDb"));
    CHECK(anyNoteMentions(read.notes, "profiles[0].engine.chip"));

    const Profile& b = set.userProfiles()[1];
    CHECK(b.name == "Untitled");
    CHECK(b.model == ChipModel::Mos6581); // the model decides
    CHECK(b.engine.chip == ChipModel::Mos6581);
    CHECK(anyNoteMentions(read.notes, "profiles[1].engine.chip: not the profile's model"));

    // Without a model, the engine's chip is the one.
    CHECK(set.userProfiles()[2].model == ChipModel::Mos8580);
    CHECK(isUuid(set.userProfiles()[2].id));
    CHECK(anyNoteMentions(read.notes, "profiles[2].id"));
    CHECK(set.userProfiles()[3].name == "A again");
    CHECK(set.userProfiles()[3].id != "a");
    CHECK(anyNoteMentions(read.notes, "profiles[3].id: \"a\" is taken"));
    CHECK(anyNoteMentions(read.notes, "profiles[4].id: a built-in"));
    CHECK(anyNoteMentions(read.notes, "profiles[5]: expected an object"));

    CHECK(set.defaults().for6581 == builtIn6581Id);
    CHECK(anyNoteMentions(read.notes, "defaults.6581: no profile \"missing-id\""));
    CHECK(set.defaults().for8580 == "b");
    CHECK(set.defaultFor(ChipModel::Auto).id == "b");
}

TEST_CASE("profiles file: not JSON, or not an object")
{
    ProfilesRead read;
    CHECK_FALSE(parseProfiles("{\"profiles\": [", read));
    CHECK(anyNoteMentions(read.notes, "not valid JSON"));
    CHECK(read.profiles == ProfileSet{});
    CHECK_FALSE(parseProfiles("[1, 2]", read));
    CHECK(anyNoteMentions(read.notes, "not a JSON object"));
    // An empty object is only the built-ins, with a note about the schema.
    const ProfilesRead empty = parse("{}");
    CHECK(empty.profiles == ProfileSet{});
    CHECK(anyNoteMentions(empty.notes, "schema: missing"));
}

TEST_CASE("profiles file: what this version doesn't know is kept")
{
    const std::string file = R"({
        "schema": 3,
        "future": { "x": 1 },
        "defaults": { "6581": "a", "later": true },
        "profiles": [
            { "id": "a", "name": "A", "ciaModel": "8521", "engine": { "newKnob": 0.25 } },
            { "id": "b", "name": "B", "extra": [1, 2] }
        ]
    })";
    const ProfilesRead read = parse(file);
    CHECK(read.schema == 3);
    CHECK(anyNoteMentions(read.notes, "newer flipSID"));

    ProfileSet set = read.profiles;
    CHECK(set.remove("b"));
    const std::string saved = serializeProfiles(set, file);
    CHECK(contains(saved, "\"schema\": 3"));
    CHECK(contains(saved, "\"future\""));
    CHECK(contains(saved, "\"later\": true"));
    CHECK(contains(saved, "\"ciaModel\": \"8521\""));
    CHECK(contains(saved, "\"newKnob\": 0.25"));
    // A removed profile stays removed, its extra members with it.
    CHECK_FALSE(contains(saved, "\"extra\""));
    CHECK_FALSE(contains(saved, "\"B\""));
    CHECK(parse(saved).profiles == set);
}

TEST_CASE("profile store: missing file, save, load again")
{
    test::TempDir dir;
    ProfileStore store(dir / "prefs" / "profiles.json");
    ProfileStore::Status status{};
    const ProfilesRead first = store.load(&status);
    CHECK(status == ProfileStore::Status::Missing);
    CHECK(first.profiles == ProfileSet{});

    ProfileSet set;
    const std::string id = set.add(unusualProfile());
    set.setDefault(ChipModel::Mos8580, id);
    std::string error;
    REQUIRE_MESSAGE(store.save(set, error), error);

    ProfileStore reopened(dir / "prefs" / "profiles.json");
    const ProfilesRead second = reopened.load(&status);
    CHECK(status == ProfileStore::Status::Loaded);
    CHECK(second.notes.empty());
    CHECK(second.profiles == set);
}

TEST_CASE("profile store: a corrupt file is kept as .bad")
{
    test::TempDir dir;
    const fs::path file = dir / "profiles.json";
    const std::string garbage = "{\"profiles\": [ {\"id\": \"a\"";
    writeText(file, garbage);

    ProfileStore store(file);
    ProfileStore::Status status{};
    const ProfilesRead read = store.load(&status);
    CHECK(status == ProfileStore::Status::Corrupt);
    CHECK(read.profiles == ProfileSet{});
    CHECK(anyNoteMentions(read.notes, "profiles.json.bad"));
    CHECK(readText(store.badCopyPath()) == garbage);

    std::string error;
    ProfileSet set;
    set.add(unusualProfile());
    REQUIRE_MESSAGE(store.save(set, error), error);
    CHECK(ProfileStore(file).load(&status).profiles == set);
    CHECK(status == ProfileStore::Status::Loaded);
}

TEST_CASE("profile store: a file that can't be read isn't replaced")
{
    test::TempDir dir;
    fs::create_directories(dir / "profiles.json" / "inside");
    ProfileStore store(dir / "profiles.json");
    ProfileStore::Status status{};
    const ProfilesRead read = store.load(&status);
    CHECK(status == ProfileStore::Status::Unreadable);
    CHECK(anyNoteMentions(read.notes, "not saving profiles this session"));
    std::string error;
    CHECK_FALSE(store.save(ProfileSet{}, error));
    CHECK(contains(error, "profiles file"));
    CHECK(fs::is_directory(dir / "profiles.json" / "inside"));
}

TEST_CASE("profile store: a save keeps what another flipSID added to the file since")
{
    test::TempDir dir;
    const fs::path file = dir / "profiles.json";
    ProfileStore store(file);
    store.load();
    ProfileSet set;
    const std::string id = set.add(unusualProfile());
    std::string error;
    REQUIRE_MESSAGE(store.save(set, error), error);

    // A newer version adds a member to our profile meanwhile.
    std::string text = readText(file);
    const std::string anchor = "\"id\": \"" + id + "\",";
    REQUIRE(contains(text, anchor));
    text.replace(text.find(anchor), anchor.size(), anchor + " \"ciaModel\": \"8521\",");
    writeText(file, text);

    Profile changed = *set.find(id);
    changed.gainDb = 1.5;
    set.update(changed);
    REQUIRE_MESSAGE(store.save(set, error), error);
    const std::string saved = readText(file);
    CHECK(contains(saved, "\"ciaModel\": \"8521\""));
    CHECK(contains(saved, "\"gainDb\": 1.5"));
}

TEST_CASE("profiles: Lankila's engine leaves the hashes of profiles from before it alone")
{
    // Taken before Lankila's members were added (2026-10-06): a change here changes the
    // hash of every profile a user has, and everything keyed by it.
    CHECK(profileHash(builtInProfile(ChipModel::Mos6581)) == "fnv1a64:17113bac35303e7c");
    CHECK(profileHash(builtInProfile(ChipModel::Mos8580)) == "fnv1a64:445129c732f98862");
    CHECK(profileHash(unusualProfile()) == "fnv1a64:1d0de8489a9f5163");

    const Profile base = unusualProfile();
    const std::string hash = profileHash(base);
    SUBCASE("the preset names don't count")
    {
        Profile other = base;
        other.engine.lankilaPreset6581 = LankilaPreset::Custom;
        other.engine.lankilaPreset8580 = LankilaPreset::Custom;
        CHECK(profileHash(other) == hash);
    }
    SUBCASE("the values do, and so does the engine")
    {
        Profile other = base;
        applyLankilaPreset(other.engine, ChipModel::Mos6581,
                           *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488"));
        const std::string grue = profileHash(other);
        CHECK(grue != hash);
        other.engine.lankila6581.steepness = 1.0056;
        CHECK(profileHash(other) != grue);
        other = base;
        editLankila8580(other.engine, {.k = 5.7, .b = 20.0});
        CHECK(profileHash(other) != hash);
        other = base;
        other.engine.engine = Engine::Lankila;
        CHECK(profileHash(other) != hash);
    }
    SUBCASE("a newer version's member inside the default values counts")
    {
        const Profile builtIn = builtInProfile(ChipModel::Mos6581);
        Profile other = builtIn;
        other.extra = R"({"engine":{"lankila6581":{"newKnob":1}}})";
        CHECK(profileHash(other) != profileHash(builtIn));
        other.extra = R"({"engine":{"lankila8580":{"newKnob":1}}})";
        CHECK(profileHash(other) != profileHash(builtIn));
    }
}

TEST_CASE("profiles: Lankila's members round trip, and a file without them reads as defaults")
{
    Profile profile = unusualProfile();
    profile.engine.engine = Engine::Lankila;
    applyLankilaPreset(profile.engine, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "trurl-6581r4ar-3789"));
    editLankila8580(profile.engine, {.k = 6.0, .b = 30.0});
    ProfileSet set;
    set.add(profile);
    const std::string saved = serializeProfiles(set);
    CHECK(contains(saved, "\"lankilaPreset6581\": \"trurl-6581r4ar-3789\""));
    CHECK(contains(saved, "\"lankilaPreset8580\": \"custom\""));
    const ProfilesRead read = parse(saved);
    CHECK(read.notes.empty());
    REQUIRE(read.profiles.userProfiles().size() == 1);
    CHECK(read.profiles == set);
    CHECK(read.profiles.userProfiles()[0].extra.empty());

    // As a profile from before them was written: no Lankila members at all.
    const ProfilesRead old = parse(R"({ "schema": 1, "profiles": [
        { "id": "a", "name": "A", "schema": 1, "model": "6581", "gainDb": 0,
          "engine": { "engine": "resid", "preset6581": "r4" } }
    ] })");
    CHECK(old.notes.empty());
    REQUIRE(old.profiles.userProfiles().size() == 1);
    const Profile& oldProfile = old.profiles.userProfiles()[0];
    CHECK(oldProfile.engine.lankilaPreset6581 == LankilaPreset::Default);
    CHECK(oldProfile.engine.lankilaPreset8580 == LankilaPreset::Default);
    CHECK(oldProfile.engine.lankila6581 == Lankila6581{});
    CHECK(oldProfile.engine.lankila8580 == Lankila8580{});
    CHECK(oldProfile.extra.empty());
}

} // namespace flipsid
