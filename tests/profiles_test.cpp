// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/profiles: the profile model (one complete sound, schema 2), its hash and JSON, the
// ready-made profiles, and reading schema-1 profiles. The set, drafts and profiles.json:
// profiles_store_test.cpp.

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/ready_made.h>
#include <flipsid/settings/json.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace flipsid {
namespace {

bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

bool anyNoteMentions(const std::vector<std::string>& notes, const std::string& part)
{
    return std::ranges::any_of(notes, [&](const std::string& note) { return contains(note, part); });
}

bool isUuid(std::string_view id)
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

struct ProfileRead {
    Profile profile;
    LegacyProfileMembers legacy;
    std::vector<std::string> notes;
};

// Reads one profile object, as the file's `fileSchema` would have it.
ProfileRead read(const std::string& text, int fileSchema = Profile::schemaVersion)
{
    ProfileRead result;
    std::string error;
    const json::Doc doc = json::parse(text, error);
    REQUIRE_MESSAGE(doc, error);
    const json::Reader reader(yyjson_doc_get_root(doc.get()), "p", &result.notes);
    REQUIRE(readProfile(reader, result.profile, fileSchema, &result.legacy));
    return result;
}

// A schema-2 profile object with this engine object and model.
ProfileRead readEngine(const std::string& engine, std::string_view model = "6581")
{
    return read(R"({"id": "x", "name": "X", "schema": 2, "model": ")" + std::string(model) +
                R"(", "engine": )" + engine + "}");
}

std::string write(const Profile& profile)
{
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);
    json::Writer writer(doc.get(), root);
    writeProfile(writer, profile);
    return json::writeCompact(root);
}

// The engine object of a written profile, compact, braces included.
std::string engineJson(const Profile& profile)
{
    const std::string text = write(profile);
    const auto start = text.find("\"engine\":{");
    REQUIRE(start != std::string::npos);
    return text.substr(start + 9, text.find('}', start) - start - 8);
}

// A reSID 8580 profile with nothing at its default.
Profile unusualProfile()
{
    Profile profile;
    profile.id = "0f2c8e6a-1b3d-4c5e-8f70-9a1b2c3d4e5f";
    profile.name = "My 8580 \xc3\xa4";
    profile.model = ChipModel::Mos8580;
    profile.gainDb = -3.5;
    profile.sound = defaultSound(Engine::ReSid);
    profile.sound.sampling = Sampling::Interpolate;
    profile.sound.filter = false;
    profile.sound.digiBoost = true;
    auto& resid = std::get<ReSidSettings>(profile.sound.values);
    resid.fastSampling = true;
    resid.dither = true;
    editChip(resid, ChipModel::Mos8580, ReSidChip{.bias = -2100.0});
    return profile;
}

Profile readyMadeWithKey(Engine engine, ChipModel model, std::string_view key)
{
    for (const ReadyMade& entry : readyMadeList()) {
        if (entry.engine == engine && entry.model == model && entry.preset == key) {
            return readyMadeProfile(entry);
        }
    }
    FAIL("no ready-made profile " << key);
    return {};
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

TEST_CASE("ready-made profiles: one per engine and chip and more, with fixed ids")
{
    const std::vector<Profile> profiles = readyMadeProfiles();
    REQUIRE(profiles.size() == 63);
    REQUIRE(readyMadeList().size() == profiles.size());
    std::set<std::string> ids;
    std::set<std::string> names;
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const Profile& p = profiles[i];
        const ReadyMade& entry = readyMadeList()[i];
        CAPTURE(p.name);
        CHECK(isUuid(p.id));
        CHECK(ids.insert(p.id).second);
        CHECK(names.insert(p.name).second);
        CHECK(p.id == entry.id);
        CHECK(readyMade(p.id) == &entry);
        CHECK(p.sound.engine() == entry.engine);
        CHECK(p.model == entry.model);
        CHECK(presetKey(p.sound, p.model) == entry.preset);
        CHECK(p.name.starts_with(std::string(engineName(entry.engine)) + " \xC2\xB7 "));
        CHECK(p.gainDb == 0.0);
        CHECK(p.sound.filter);
        CHECK(p.sound.sampling == Sampling::Resample);
        CHECK(isValid(p.sound));
        Profile normalized = p;
        normalize(normalized);
        CHECK(normalized == p);
    }
    CHECK(readyMade("nope") == nullptr);

    // The built-in profiles' ids from before (#241): defaults and playlists name them.
    CHECK(profiles[0].id == defaultProfile6581Id);
    CHECK(profiles[0].name == "reSIDfp \xC2\xB7 Default 6581");
    CHECK(profiles[0].sound == defaultSound(Engine::ReSidFp));
    CHECK(profiles[1].id == defaultProfile8580Id);
    CHECK(profiles[1].model == ChipModel::Mos8580);

    // Every engine has a Default for both chips.
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila, Engine::Grue}) {
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            CHECK(readyMadeWithKey(engine, model, "default").sound == defaultSound(engine));
        }
    }
    CHECK(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "r3").name ==
          "reSIDfp \xC2\xB7 SOASC 6581R3");
    CHECK(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "r5").name ==
          "reSIDfp \xC2\xB7 SOASC 8580R5");
    CHECK(readyMadeWithKey(Engine::Lankila, ChipModel::Mos6581, "grue-6581r4ar-3488").name ==
          "Lankila \xC2\xB7 6581R4AR 3488 (Grue)");
    CHECK(readyMadeWithKey(Engine::ReSid, ChipModel::Mos6581, "default").name ==
          "reSID \xC2\xB7 Default 6581");
    CHECK(readyMadeWithKey(Engine::Grue, ChipModel::Mos6581, "grue-6581r4ar-3488").name ==
          "reSIDfp-grue \xC2\xB7 6581R4AR 3488 (Grue)");
    CHECK(readyMadeWithKey(Engine::Grue, ChipModel::Mos8580, "default").name ==
          "reSIDfp-grue \xC2\xB7 Default 8580");
}

TEST_CASE("ready-made profiles: every Lankila preset is one, exactly once")
{
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::size_t count = model == ChipModel::Mos6581 ? lankilaPresets6581().size()
                                                              : lankilaPresets8580().size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto preset = static_cast<LankilaPreset>(i);
            const std::string_view key = lankilaPresetKey(model, preset);
            CAPTURE(key);
            const auto matches = std::ranges::count_if(readyMadeList(), [&](const ReadyMade& e) {
                return e.engine == Engine::Lankila && e.model == model && e.preset == key;
            });
            CHECK(matches == 1);
            const Profile profile = readyMadeWithKey(Engine::Lankila, model, key);
            const auto& lankila = std::get<LankilaSettings>(profile.sound.values);
            CHECK((model == ChipModel::Mos6581 ? lankila.preset6581 : lankila.preset8580) == preset);
        }
    }
}

TEST_CASE("ready-made profiles: every reSIDfp-grue chip profile is one, exactly once")
{
    for (std::size_t i = 0; i < gruePresets6581().size(); ++i) {
        const auto preset = static_cast<GruePreset>(i);
        const std::string_view key = gruePresetKey(ChipModel::Mos6581, preset);
        CAPTURE(key);
        const auto matches = std::ranges::count_if(readyMadeList(), [&](const ReadyMade& e) {
            return e.engine == Engine::Grue && e.model == ChipModel::Mos6581 && e.preset == key;
        });
        CHECK(matches == 1);
        const Profile profile = readyMadeWithKey(Engine::Grue, ChipModel::Mos6581, key);
        const auto& grue = std::get<GrueSettings>(profile.sound.values);
        CHECK(grue.preset6581 == preset);
        CHECK(grue.mos6581 == gruePresets6581()[i].values);
    }
}

TEST_CASE("ready-made profiles: every reSIDfp-grue 8580 chip profile is one, exactly once")
{
    for (std::size_t i = 0; i < gruePresets8580().size(); ++i) {
        const auto preset = static_cast<GruePreset>(i);
        const std::string_view key = gruePresetKey(ChipModel::Mos8580, preset);
        CAPTURE(key);
        const auto matches = std::ranges::count_if(readyMadeList(), [&](const ReadyMade& e) {
            return e.engine == Engine::Grue && e.model == ChipModel::Mos8580 && e.preset == key;
        });
        CHECK(matches == 1);
        const Profile profile = readyMadeWithKey(Engine::Grue, ChipModel::Mos8580, key);
        const auto& grue = std::get<GrueSettings>(profile.sound.values);
        CHECK(grue.preset8580 == preset);
        CHECK(grue.mos8580 == gruePresets8580()[i].values8580);
    }
}

TEST_CASE("profiles: normalize keeps only what the profile can play")
{
    Profile profile;
    profile.model = ChipModel::Mos6581;
    profile.sound = defaultSound(Engine::ReSid);
    profile.sound.digiBoost = true; // no effect on a 6581
    auto& resid = std::get<ReSidSettings>(profile.sound.values);
    applyPreset(resid, Preset6581::R3Soasc);
    applyPreset(resid, Preset8580::R5Soasc); // the other model's half
    profile.gainDb = 100.0;
    normalize(profile);
    const auto& after = std::get<ReSidSettings>(profile.sound.values);
    CHECK(after.preset6581 == Preset6581::R3Soasc);
    CHECK(after.preset8580 == Preset8580::Default);
    CHECK(after.mos8580 == ReSidChip{});
    CHECK_FALSE(profile.sound.digiBoost);
    CHECK(profile.gainDb == maxGainDb);

    profile.model = ChipModel::Auto;
    profile.gainDb = std::numeric_limits<double>::quiet_NaN();
    normalize(profile);
    CHECK(profile.model == ChipModel::Mos6581);
    CHECK(profile.gainDb == 0.0);
}

TEST_CASE("profiles: the settings a session plays one with")
{
    const Profile profile = unusualProfile();
    const EngineSettings settings = engineSettings(profile, ClockMode::Ntsc, false);
    CHECK(settings.sound == profile.sound);
    CHECK(settings.chip == ChipModel::Mos8580);
    CHECK(settings.clock == ClockMode::Ntsc);
    CHECK_FALSE(settings.stereo);
    CHECK(settings.sampleRate == EngineSettings{}.sampleRate);
    CHECK(engineSettings(profile).clock == ClockMode::Auto);
    CHECK(engineSettings(profile).stereo);
}

TEST_CASE("profiles: changing the model keeps the engine, from its Default")
{
    Profile profile = readyMadeWithKey(Engine::ReSid, ChipModel::Mos6581, "default");
    applyPreset(std::get<ReSidSettings>(profile.sound.values), Preset6581::R2Soasc);
    profile.sound.filter = false;
    changeModel(profile, ChipModel::Mos8580);
    CHECK(profile.model == ChipModel::Mos8580);
    CHECK(profile.sound.engine() == Engine::ReSid);
    CHECK_FALSE(profile.sound.filter);
    CHECK(std::get<ReSidSettings>(profile.sound.values) == ReSidSettings{});

    // A new half the Profile somehow had already is the Default too.
    std::get<ReSidSettings>(profile.sound.values).mos6581.bias = 900.0;
    changeModel(profile, ChipModel::Mos6581);
    CHECK(std::get<ReSidSettings>(profile.sound.values).mos6581.bias == 0.0);
    const Profile before = profile;
    changeModel(profile, ChipModel::Auto);
    CHECK(profile == before);
}

TEST_CASE("profiles: the hash is the sound's")
{
    const Profile base = unusualProfile();
    const std::string hash = profileHash(base);
    CHECK(hash.starts_with("fnv1a64:"));
    CHECK(hash.size() == 8 + 16);
    CHECK(profileHash(base) == hash);

    SUBCASE("id, name and preset names don't count")
    {
        Profile other = base;
        other.id = newProfileId();
        other.name = "Something else";
        std::get<ReSidSettings>(other.sound.values).preset8580 = Preset8580::R5Soasc;
        CHECK(profileHash(other) == hash);
    }
    SUBCASE("nor what the profile can't play: the other model's half, a 6581's digi boost")
    {
        Profile other = base;
        std::get<ReSidSettings>(other.sound.values).mos6581.bias = 800.0;
        CHECK(profileHash(other) == hash);
        Profile p6581 = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "default");
        const std::string h6581 = profileHash(p6581);
        p6581.sound.digiBoost = true;
        CHECK(profileHash(p6581) == h6581);
    }
    SUBCASE("everything that makes the sound does")
    {
        Profile other = base;
        other.gainDb = -3.0;
        CHECK(profileHash(other) != hash);
        other = base;
        other.model = ChipModel::Mos6581;
        CHECK(profileHash(other) != hash);
        other = base;
        std::get<ReSidSettings>(other.sound.values).mos8580.bias = -2000.0;
        CHECK(profileHash(other) != hash);
        other = base;
        std::get<ReSidSettings>(other.sound.values).dither = false;
        CHECK(profileHash(other) != hash);
        other = base;
        other.sound.sampling = Sampling::Resample;
        CHECK(profileHash(other) != hash);
        other = base;
        other.sound.filter = true;
        CHECK(profileHash(other) != hash);
        other = base;
        other.sound.digiBoost = false;
        CHECK(profileHash(other) != hash);
        other = base;
        switchEngine(other.sound, Engine::ReSidFp);
        CHECK(profileHash(other) != hash);
        other = base;
        other.extra = R"({"newKnob":1})";
        CHECK(profileHash(other) != hash);
    }
    SUBCASE("Lankila's values count at their defaults too: no special case")
    {
        const Profile lankila = readyMadeWithKey(Engine::Lankila, ChipModel::Mos6581, "default");
        CHECK(contains(write(lankila), "\"lankila6581\":{"));
        Profile edited = lankila;
        editLankila6581(std::get<LankilaSettings>(edited.sound.values),
                        {.attenuation = 0.6});
        CHECK(profileHash(edited) != profileHash(lankila));
        Profile extra = lankila;
        extra.extra = R"({"engine":{"lankila6581":{"newKnob":1}}})";
        CHECK(profileHash(extra) != profileHash(lankila));
    }
    SUBCASE("reSIDfp-grue's values count, its preset's name doesn't")
    {
        const Profile r4ar =
            readyMadeWithKey(Engine::Grue, ChipModel::Mos6581, "grue-6581r4ar-3488");
        CHECK(contains(write(r4ar), "\"grue6581\":{"));
        // The same values as Custom: the same sound, the same hash.
        Profile custom = r4ar;
        std::get<GrueSettings>(custom.sound.values).preset6581 = GruePreset::Custom;
        CHECK(profileHash(custom) == profileHash(r4ar));
        Profile edited = r4ar;
        std::get<GrueSettings>(edited.sound.values).mos6581.dacRatio += 1;
        CHECK(profileHash(edited) != profileHash(r4ar));
        CHECK(profileHash(r4ar) !=
              profileHash(readyMadeWithKey(Engine::Grue, ChipModel::Mos6581, "default")));
    }
}

TEST_CASE("profiles: the hashes are pinned")
{
    // Changed once, by decision, with #241 (2026-10-07): profiles lost their chip, clock and
    // stereo and the other engines' members. Changed again for reSIDfp and reSID with #247
    // (2026-10-07): reSID's passband and gain and reSIDfp's experimental values joined them,
    // written at their defaults too (nothing was keyed on the hashes yet). Changed for reSID
    // once more by reSID's external filter switch (2026-10-07), and for reSIDfp-grue's
    // 6581 by its SX-64 caps value (2026-12-16, before the engine reached main). A change here
    // changes the hash of every profile a user has, and the loudness cache keyed by it.
    CHECK(profileHash(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "default")) ==
          "fnv1a64:f48cff631b38a510");
    CHECK(profileHash(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "default")) ==
          "fnv1a64:e147b7172b9d2f58");
    CHECK(profileHash(readyMadeWithKey(Engine::ReSid, ChipModel::Mos6581, "default")) ==
          "fnv1a64:ce4dc05e39e10754");
    CHECK(profileHash(readyMadeWithKey(Engine::Lankila, ChipModel::Mos6581, "grue-6581r4ar-3488")) ==
          "fnv1a64:da3b9b145f1b0666");
    CHECK(profileHash(readyMadeWithKey(Engine::Grue, ChipModel::Mos6581, "grue-6581r4ar-3488")) ==
          "fnv1a64:1e81f230d59ccc9a");
    CHECK(profileHash(unusualProfile()) == "fnv1a64:b95da5c5bf98a642");
}

TEST_CASE("profiles: the hash doesn't depend on the order of the members")
{
    const ProfileRead first = read(R"({"id": "a", "name": "A", "model": "8580", "gainDb": -2,
        "extra1": 1, "extra2": {"p": 1, "q": 2},
        "engine": {"engine": "resid", "residBias8580": -2200, "newKnob": true}})");
    const ProfileRead second = read(R"({"engine": {"newKnob": true, "residBias8580": -2200,
        "engine": "resid"}, "extra2": {"q": 2, "p": 1}, "extra1": 1, "gainDb": -2,
        "model": "8580", "name": "B", "id": "b"})");
    CHECK(profileHash(first.profile) == profileHash(second.profile));
}

TEST_CASE("profiles: a profile writes its own engine's and model's members only")
{
    Profile fp = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "r4");
    CHECK(engineJson(fp) ==
          R"({"engine":"residfp","sampling":"resample","filter":true,"preset6581":"r4",)"
          R"("filter6581Curve":0.06,"combinedWaveforms6581":"strong","dacLeakage":1.0,)"
          R"("offset6581":1.0,"dcbRes":0.0})");
    CHECK(engineJson(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "r5")) ==
          R"({"engine":"residfp","sampling":"resample","filter":true,"digiBoost":false,)"
          R"("preset8580":"r5","filter8580Curve":0.55,"combinedWaveforms8580":"average",)"
          R"("dacLeakage":1.0,"dcbRes":0.0})");
    CHECK(engineJson(unusualProfile()) ==
          R"({"engine":"resid","sampling":"interpolate","fastSampling":true,"dither":true,)"
          R"("residPassband":20000.0,"residGain":97.0,"residExternalFilter":true,)"
          R"("filter":false,"digiBoost":true,"preset8580":"custom","residBias8580":-2100.0})");
    const Profile trurl = readyMadeWithKey(Engine::Lankila, ChipModel::Mos8580, "trurl-8580r5-3691");
    CHECK(contains(write(trurl), R"("engine":{"engine":"lankila","sampling":"resample",)"
                                 R"("filter":true,"digiBoost":false,)"
                                 R"("lankilaPreset8580":"trurl-8580r5-3691",)"
                                 R"("lankila8580":{"k":6.55,"b":20.0}})"));

    // The members of a profile, always in this order.
    const std::string text = write(unusualProfile());
    std::size_t at = 0;
    for (const std::string key : {"\"id\"", "\"name\"", "\"schema\":2", "\"hash\"", "\"model\"",
                                  "\"gainDb\"", "\"engine\""}) {
        const std::size_t found = text.find(key, at);
        CHECK_MESSAGE(found != std::string::npos, key);
        at = found;
    }
    for (const std::string gone : {"\"chip\"", "\"clock\"", "\"stereo\"", "filter6581Curve",
                                   "lankila", "preset6581"}) {
        CHECK_MESSAGE(!contains(text, gone), gone);
    }
}

TEST_CASE("profiles: every engine's profile survives a round trip")
{
    Profile lankila = readyMadeWithKey(Engine::Lankila, ChipModel::Mos6581, "trurl-6581r4ar-3789");
    editLankila6581(std::get<LankilaSettings>(lankila.sound.values),
                    {.attenuation = 0.25, .distortionNonlinearity = 2.0e6,
                     .voiceNonlinearity = 0.9, .baseResistance = 1.2e6, .offset = 3.0e8,
                     .steepness = 1.007, .minimumFetResistance = 1.3e4});
    Profile fp = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "default");
    std::get<ReSidFpSettings>(fp.sound.values).mos8580 = {0.6899999976158142,
                                                          CombinedWaveforms::Strong};
    std::get<ReSidFpSettings>(fp.sound.values).preset8580 = Preset8580::Custom;
    fp.gainDb = 2.25;
    for (const Profile& profile : {unusualProfile(), lankila, fp,
                                   readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "r2")}) {
        CAPTURE(profile.name);
        const ProfileRead back = read(write(profile));
        CHECK(back.notes.empty());
        CHECK_FALSE(back.legacy.converted);
        CHECK(back.profile == profile);
    }
}

TEST_CASE("profiles: reSID's resampler and reSIDfp's experimental values")
{
    SUBCASE("a file without them reads as the defaults, which is today's sound")
    {
        const ProfileRead fp = readEngine(R"({"engine": "residfp", "preset6581": "r3"})");
        CHECK(fp.notes.empty());
        CHECK(std::get<ReSidFpSettings>(fp.profile.sound.values).experimental ==
              ReSidFpExperimental{});
        const ProfileRead resid = readEngine(R"({"engine": "resid"})", "8580");
        CHECK(resid.notes.empty());
        CHECK(resid.profile.sound == defaultSound(Engine::ReSid));
    }
    SUBCASE("they survive a round trip, and they count in the hash")
    {
        Profile fp = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "r3");
        const std::string fpHash = profileHash(fp);
        std::get<ReSidFpSettings>(fp.sound.values).experimental = {
            .dacLeakage = 0.25, .offset6581 = 0.5, .dcbRes = 0.75};
        Profile resid = readyMadeWithKey(Engine::ReSid, ChipModel::Mos8580, "default");
        const std::string residHash = profileHash(resid);
        std::get<ReSidSettings>(resid.sound.values).passband = 15000.0;
        std::get<ReSidSettings>(resid.sound.values).resamplerGain = 92.0;
        for (const Profile& profile : {fp, resid}) {
            CAPTURE(profile.name);
            const ProfileRead back = read(write(profile));
            CHECK(back.notes.empty());
            CHECK(back.profile == profile);
        }
        // No preset names them, so the preset stays.
        CHECK(presetKey(fp.sound, ChipModel::Mos6581) == "r3");
        CHECK(profileHash(fp) != fpHash);
        CHECK(profileHash(resid) != residHash);
        for (const auto& [member, value] :
             {std::pair{&ReSidFpExperimental::dacLeakage, 0.5},
              std::pair{&ReSidFpExperimental::offset6581, 0.0},
              std::pair{&ReSidFpExperimental::dcbRes, 1.0}}) {
            Profile one = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos6581, "r3");
            std::get<ReSidFpSettings>(one.sound.values).experimental.*member = value;
            CHECK(profileHash(one) != fpHash);
        }
    }
    SUBCASE("an 8580 profile has no 6581 offset")
    {
        Profile fp = readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "default");
        std::get<ReSidFpSettings>(fp.sound.values).experimental.offset6581 = 0.5;
        CHECK_FALSE(contains(write(fp), "offset6581"));
        CHECK(profileHash(fp) ==
              profileHash(readyMadeWithKey(Engine::ReSidFp, ChipModel::Mos8580, "default")));
        const ProfileRead r = readEngine(R"({"engine": "residfp", "offset6581": 0.5,
            "dacLeakage": 0.5})", "8580");
        const auto& x = std::get<ReSidFpSettings>(r.profile.sound.values).experimental;
        CHECK(x.offset6581 == 1.0);
        CHECK(x.dacLeakage == 0.5);
        CHECK(anyNoteMentions(r.notes, "p.engine.offset6581: not used by reSIDfp 8580 profiles"));
    }
    SUBCASE("out of range keeps the default, noted; another engine's are dropped")
    {
        const ProfileRead fp = readEngine(R"({"engine": "residfp", "dacLeakage": 1.5,
            "offset6581": -0.1, "dcbRes": 0.3, "residPassband": 10000})");
        const auto& x = std::get<ReSidFpSettings>(fp.profile.sound.values).experimental;
        CHECK(x == ReSidFpExperimental{.dacLeakage = 1.0, .offset6581 = 1.0, .dcbRes = 0.3});
        CHECK(anyNoteMentions(fp.notes, "p.engine.dacLeakage:"));
        CHECK(anyNoteMentions(fp.notes, "p.engine.offset6581:"));
        CHECK(anyNoteMentions(fp.notes, "p.engine.residPassband: not used"));
        const ProfileRead resid = readEngine(R"({"engine": "resid", "residPassband": 25000,
            "residGain": 89, "dcbRes": 0.5})");
        CHECK(resid.profile.sound == defaultSound(Engine::ReSid));
        CHECK(anyNoteMentions(resid.notes, "p.engine.residPassband:"));
        CHECK(anyNoteMentions(resid.notes, "p.engine.residGain:"));
        CHECK(anyNoteMentions(resid.notes, "p.engine.dcbRes: not used"));
    }
}

TEST_CASE("profiles: reSID's external filter switch")
{
    SUBCASE("a file without it reads as on, reSID's own default")
    {
        const ProfileRead resid = readEngine(R"({"engine": "resid", "dither": true})");
        CHECK(resid.notes.empty());
        CHECK(std::get<ReSidSettings>(resid.profile.sound.values).externalFilter);
    }
    SUBCASE("off survives a round trip, counts in the hash and in sameSound")
    {
        for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            CAPTURE(modelKey(model));
            Profile resid = readyMadeWithKey(Engine::ReSid, model, "default");
            const std::string hash = profileHash(resid);
            CHECK(contains(write(resid), R"("residExternalFilter":true)"));
            std::get<ReSidSettings>(resid.sound.values).externalFilter = false;
            CHECK(contains(write(resid), R"("residExternalFilter":false)"));
            const ProfileRead back = read(write(resid));
            CHECK(back.notes.empty());
            CHECK(back.profile == resid);
            CHECK(profileHash(resid) != hash);
            // No preset names it, so the preset stays.
            CHECK(presetKey(resid.sound, model) == "default");
        }
    }
    SUBCASE("another engine's profile notes and drops it; a wrong type keeps the default")
    {
        const ProfileRead fp = readEngine(R"({"engine": "residfp", "residExternalFilter": false})");
        CHECK(fp.profile.sound == defaultSound(Engine::ReSidFp));
        CHECK(anyNoteMentions(fp.notes, "p.engine.residExternalFilter: not used"));
        const ProfileRead resid = readEngine(R"({"engine": "resid", "residExternalFilter": 0})");
        CHECK(std::get<ReSidSettings>(resid.profile.sound.values).externalFilter);
        CHECK(anyNoteMentions(resid.notes, "p.engine.residExternalFilter: expected true or false"));
    }
}

TEST_CASE("profiles: another engine's or model's members are noted and dropped, not kept")
{
    const ProfileRead r = readEngine(R"({"engine": "resid", "preset6581": "r3",
        "filter6581Curve": 0.25, "residBias8580": 100, "lankilaPreset6581": "grue-6581r4ar-3488",
        "lankila6581": {"offset": 1e8}, "digiBoost": true, "clock": "ntsc", "stereo": false,
        "chip": "8580"})");
    const auto& resid = std::get<ReSidSettings>(r.profile.sound.values);
    CHECK(resid.preset6581 == Preset6581::R3Soasc);
    CHECK(resid.mos6581.bias == 700.0);
    CHECK(resid.mos8580 == ReSidChip{});
    CHECK(r.profile.extra.empty());
    for (const char* key : {"p.engine.filter6581Curve: not used by reSID 6581 profiles",
                            "p.engine.residBias8580: not used", "p.engine.lankilaPreset6581: not used",
                            "p.engine.lankila6581: not used", "p.engine.digiBoost: not used",
                            "p.engine.clock: the clock isn't a profile's",
                            "p.engine.stereo: stereo isn't a profile's",
                            "p.engine.chip: the profile's model decides"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(r.notes, key));
    }
}

TEST_CASE("profiles: members this version doesn't know travel with the profile")
{
    const ProfileRead r = read(R"({"id": "a", "name": "A", "model": "8580", "zeta": [2, 1],
        "ciaModel": "8521", "engine": {"newKnob": 0.25, "aNested": {"y": 1, "x": 2}}})");
    // Sorted at every level; arrays as they were.
    CHECK(r.profile.extra ==
          R"({"ciaModel":"8521","engine":{"aNested":{"x":2,"y":1},"newKnob":0.25},"zeta":[2,1]})");
    // They count in the hash, and are written back after the known members.
    Profile without = r.profile;
    without.extra.clear();
    CHECK(profileHash(without) != profileHash(r.profile));
    const std::string saved = write(r.profile);
    CHECK(contains(saved, "\"ciaModel\":\"8521\""));
    CHECK(contains(saved, "\"newKnob\":0.25"));
    CHECK(saved.find("\"engine\"") < saved.find("\"ciaModel\""));
    CHECK(read(saved).profile == r.profile);

    SUBCASE("an unknown member under another engine's object goes with it")
    {
        const ProfileRead fp = readEngine(R"({"engine": "residfp", "lankila6581": {"newKnob": 1}})");
        CHECK(fp.profile.extra.empty());
        CHECK(anyNoteMentions(fp.notes, "lankila6581: not used"));
        const ProfileRead lankila6581 =
            readEngine(R"({"engine": "lankila", "lankila6581": {"newKnob": 1}})");
        CHECK(lankila6581.profile.extra == R"({"engine":{"lankila6581":{"newKnob":1}}})");
        const ProfileRead lankila8580 =
            readEngine(R"({"engine": "lankila", "lankila6581": {"newKnob": 1}})", "8580");
        CHECK(lankila8580.profile.extra.empty());
    }
    SUBCASE("an engine or model change drops the old one's object, so the hash holds")
    {
        const std::string lankila = R"({"engine": "lankila", "lankila6581": {"x_inner": 5},
            "newKnob": 1})";
        Profile switched = readEngine(lankila).profile;
        REQUIRE(switched.extra == R"({"engine":{"lankila6581":{"x_inner":5},"newKnob":1}})");
        switchEngine(switched.sound, Engine::ReSidFp);
        normalize(switched);
        CHECK(switched.extra == R"({"engine":{"newKnob":1}})");
        CHECK(profileHash(read(write(switched)).profile) == profileHash(switched));

        Profile remodelled = readEngine(lankila).profile;
        changeModel(remodelled, ChipModel::Mos8580);
        CHECK(remodelled.extra == R"({"engine":{"newKnob":1}})");
        CHECK(profileHash(read(write(remodelled)).profile) == profileHash(remodelled));

        // Nothing left: no extra at all.
        Profile bare = readEngine(R"({"engine": "lankila", "lankila6581": {"x": 5}})").profile;
        switchEngine(bare.sound, Engine::ReSid);
        normalize(bare);
        CHECK(bare.extra.empty());
    }
    SUBCASE("a newer version's engine: noted, reSIDfp, its members kept")
    {
        const ProfileRead future = readEngine(R"({"engine": "resid3", "warmth": 0.5})");
        CHECK(future.profile.sound.engine() == Engine::ReSidFp);
        CHECK(anyNoteMentions(future.notes, "p.engine.engine: expected one of"));
        CHECK(future.profile.extra == R"({"engine":{"warmth":0.5}})");
    }
}

TEST_CASE("profiles: a preset named alone brings its values; changed values make it Custom")
{
    const ProfileRead named = readEngine(R"({"engine": "residfp", "preset6581": "R3"})");
    CHECK(named.notes.empty());
    CHECK(std::get<ReSidFpSettings>(named.profile.sound.values).mos6581.filterCurve == 0.60);
    CHECK(presetKey(named.profile.sound, ChipModel::Mos6581) == "r3");

    const ProfileRead edited =
        readEngine(R"({"engine": "residfp", "preset6581": "r3", "filter6581Curve": 0.61})");
    const auto& fp = std::get<ReSidFpSettings>(edited.profile.sound.values);
    CHECK(fp.preset6581 == Preset6581::Custom);
    CHECK(fp.mos6581.filterCurve == doctest::Approx(0.61));
    CHECK(anyNoteMentions(edited.notes, "p.engine.preset6581"));

    const ProfileRead unknown = readEngine(R"({"preset6581": "r9"})");
    CHECK(std::get<ReSidFpSettings>(unknown.profile.sound.values).preset6581 == Preset6581::Default);
    CHECK(anyNoteMentions(unknown.notes, "unknown preset"));

    const ProfileRead custom = readEngine(R"({"engine": "resid", "preset8580": "CUSTOM"})", "8580");
    CHECK(custom.notes.empty());
    CHECK(std::get<ReSidSettings>(custom.profile.sound.values).preset8580 == Preset8580::Custom);
}

TEST_CASE("profiles: Lankila's presets and values")
{
    const ProfileRead named = readEngine(
        R"({"engine": "lankila", "lankilaPreset6581": "Grue-6581R4AR-3488"})");
    CHECK(named.notes.empty());
    const auto& grue = std::get<LankilaSettings>(named.profile.sound.values);
    CHECK(lankilaPresetKey(ChipModel::Mos6581, grue.preset6581) == "grue-6581r4ar-3488");
    CHECK(grue.mos6581.baseResistance == 1.45e6);

    // A value given next to the preset overrides it, the rest stays the preset's.
    const ProfileRead edited = readEngine(R"({"engine": "lankila",
        "lankilaPreset6581": "grue-6581r4ar-3488", "lankila6581": {"steepness": 1.006}})");
    const auto& e = std::get<LankilaSettings>(edited.profile.sound.values);
    CHECK(e.preset6581 == LankilaPreset::Custom);
    CHECK(e.mos6581.steepness == 1.006);
    CHECK(e.mos6581.baseResistance == 1.45e6);
    CHECK(anyNoteMentions(edited.notes, "p.engine.lankilaPreset6581"));

    // Values alone: the Default preset's name doesn't fit them.
    const ProfileRead valuesOnly =
        readEngine(R"({"engine": "lankila", "lankila8580": {"k": 7}})", "8580");
    const auto& v = std::get<LankilaSettings>(valuesOnly.profile.sound.values);
    CHECK(v.preset8580 == LankilaPreset::Custom);
    CHECK(v.mos8580.k == 7.0);
    CHECK(v.mos8580.b == 20.0);

    // Out of range: the preset's value stays, noted.
    const ProfileRead bad = readEngine(R"({"engine": "lankila",
        "lankilaPreset6581": "grue-6581r4ar-3488",
        "lankila6581": {"attenuation": 1.5, "offset": -1, "baseResistance": 1.3e6}})");
    const auto& b = std::get<LankilaSettings>(bad.profile.sound.values);
    CHECK(b.mos6581.attenuation == 0.5);
    CHECK(b.mos6581.offset == 1.75e8);
    CHECK(b.mos6581.baseResistance == 1.3e6);
    CHECK(anyNoteMentions(bad.notes, "p.engine.lankila6581.attenuation:"));
    CHECK(anyNoteMentions(bad.notes, "p.engine.lankila6581.offset:"));

    // An 8580 preset's key isn't a 6581 preset.
    const ProfileRead unknown =
        readEngine(R"({"engine": "lankila", "lankilaPreset6581": "trurl-8580r5-1489"})");
    CHECK(std::get<LankilaSettings>(unknown.profile.sound.values).preset6581 ==
          LankilaPreset::Default);
    CHECK(anyNoteMentions(unknown.notes, "p.engine.lankilaPreset6581: unknown preset"));
}

TEST_CASE("profiles: read forgivingly")
{
    const ProfileRead r = read(R"({"model": "6582", "gainDb": 99,
        "engine": {"engine": "resid", "sampling": "fast", "residBias6581": 9000}})");
    CHECK(isUuid(r.profile.id));
    CHECK(r.profile.name == "Untitled");
    CHECK(r.profile.model == ChipModel::Mos6581);
    CHECK(r.profile.gainDb == 0.0);
    CHECK(r.profile.sound.sampling == Sampling::Resample);
    CHECK(std::get<ReSidSettings>(r.profile.sound.values).mos6581.bias == 0.0);
    for (const char* key : {"p.id:", "p.name:", "p.model:", "p.gainDb:", "p.engine.sampling:",
                            "p.engine.residBias6581:"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(r.notes, key));
    }
    // No engine object at all: reSIDfp's Default for the model.
    const ProfileRead bare = read(R"({"id": "b", "name": "B", "model": "8580"})");
    CHECK(bare.profile.sound == defaultSound(Engine::ReSidFp));
    CHECK(bare.profile.model == ChipModel::Mos8580);

    CHECK(read(R"({"id": "c", "name": "C", "schema": 9})").notes.size() == 1);
}

TEST_CASE("profiles: a schema-1 profile keeps its own engine's sound for its model")
{
    SUBCASE("the other engines' and model's members are dropped, and described")
    {
        // As the user's "6581 codise" had it (2026-10-07): an 8580 profile with 6581 presets.
        const ProfileRead r = read(R"({"id": "a", "name": "6581 codise", "schema": 1,
            "model": "8580", "gainDb": 0.0,
            "engine": {"engine": "resid", "sampling": "interpolate", "fastSampling": true,
              "dither": false, "filter": true, "chip": "8580", "clock": "auto",
              "digiBoost": false, "preset6581": "r2", "preset8580": "default",
              "filter6581Curve": 0.37, "filter8580Curve": 0.5,
              "combinedWaveforms6581": "average", "combinedWaveforms8580": "average",
              "residBias6581": 250.0, "residBias8580": 0.0,
              "lankilaPreset6581": "grue-6581r4ar-3488", "lankilaPreset8580": "default",
              "lankila6581": {"attenuation": 0.5, "distortionNonlinearity": 3300000.0,
                "voiceNonlinearity": 0.96, "baseResistance": 1450000.0,
                "offset": 175000000.0, "steepness": 1.0055, "minimumFetResistance": 10000.0},
              "lankila8580": {"k": 5.5, "b": 20.0}, "stereo": true}})",
                                   1);
        CHECK(r.notes.empty()); // dropped silently: schema 1 had every member
        CHECK(r.legacy.converted);
        CHECK_FALSE(r.legacy.clock);
        CHECK_FALSE(r.legacy.stereo);
        CHECK(r.profile.model == ChipModel::Mos8580);
        CHECK(r.profile.sound.engine() == Engine::ReSid);
        CHECK(r.profile.sound.sampling == Sampling::Interpolate);
        CHECK(r.profile.sound.filter);
        CHECK_FALSE(r.profile.sound.digiBoost);
        ReSidSettings expected;
        expected.fastSampling = true;
        CHECK(std::get<ReSidSettings>(r.profile.sound.values) == expected);
        CHECK(r.profile.extra.empty());
        CHECK(r.legacy.dropped == std::vector<std::string>{
                                      "reSIDfp/reSID 6581: 6581R2 (SOASC)",
                                      "Lankila 6581: 6581R4AR 3488 (Grue)"});
    }
    SUBCASE("only the own engine's values decide whether its preset still fits")
    {
        // A reSID R3 profile whose reSIDfp curve was edited: schema 1 made it Custom.
        const ProfileRead r = read(R"({"id": "a", "name": "A", "model": "6581",
            "engine": {"engine": "resid", "preset6581": "r3", "filter6581Curve": 0.7,
                       "residBias6581": 700}})",
                                   1);
        CHECK(r.notes.empty());
        CHECK(std::get<ReSidSettings>(r.profile.sound.values).preset6581 == Preset6581::R3Soasc);
        CHECK(r.legacy.dropped == std::vector<std::string>{"reSIDfp 6581: Custom"});
    }
    SUBCASE("a Custom whose own values equal a preset stays Custom")
    {
        const ProfileRead r = read(R"({"id": "a", "name": "A", "model": "6581",
            "engine": {"engine": "resid", "preset6581": "custom", "residBias6581": 700}})",
                                   1);
        CHECK(std::get<ReSidSettings>(r.profile.sound.values).preset6581 == Preset6581::Custom);
    }
    SUBCASE("a forced clock and mono are reported, not kept")
    {
        const ProfileRead r = read(R"({"id": "a", "name": "A",
            "engine": {"chip": "8580", "clock": "ntsc", "stereo": false, "digiBoost": true}})",
                                   1);
        CHECK(r.profile.model == ChipModel::Mos8580); // no model: the engine's chip
        CHECK(r.profile.sound.digiBoost);
        CHECK(r.legacy.clock == ClockMode::Ntsc);
        CHECK(r.legacy.stereo == false);
        CHECK_FALSE(contains(write(r.profile), "clock"));
    }
    SUBCASE("partial files")
    {
        const ProfileRead resid = read(R"({"id": "a", "name": "A",
            "engine": {"engine": "resid", "preset6581": "r3"}})", 1);
        CHECK(resid.profile.model == ChipModel::Mos6581);
        CHECK(std::get<ReSidSettings>(resid.profile.sound.values).mos6581.bias == 700.0);
        const ProfileRead other = read(R"({"id": "a", "name": "A", "model": "8580",
            "engine": {"preset6581": "r3", "digiBoost": true}})", 1);
        CHECK(other.profile.sound.engine() == Engine::ReSidFp);
        CHECK(std::get<ReSidFpSettings>(other.profile.sound.values) == ReSidFpSettings{});
        CHECK(other.profile.sound.digiBoost);
        // A 6581's digi boost does nothing: dropped, not reported.
        const ProfileRead boost = read(R"({"id": "a", "name": "A", "model": "6581",
            "engine": {"digiBoost": true}})", 1);
        CHECK_FALSE(boost.profile.sound.digiBoost);
        CHECK(boost.legacy.dropped.empty());
    }
    SUBCASE("a profile's own schema wins over the file's")
    {
        const ProfileRead r = read(R"({"id": "a", "name": "A", "schema": 1,
            "engine": {"clock": "pal"}})", 2);
        CHECK(r.legacy.converted);
        CHECK(r.legacy.clock == ClockMode::Pal);
        CHECK(r.notes.empty());
    }
}

} // namespace flipsid
