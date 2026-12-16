// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/profiles: the profile set (drafts, deleting, Restore default profiles, defaults) and
// profiles.json (schema 2, seeding the ready-made profiles, converting schema 1).

#include "fixtures/temp_dir.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/profiles/ready_made.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <variant>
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

std::size_t count(const std::string& text, const std::string& part)
{
    std::size_t n = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++n;
    }
    return n;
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

constexpr std::string_view r3Id = "3a3403c9-1a2a-47dc-a7a5-c9ded24f207f";       // reSIDfp · SOASC 6581R3
constexpr std::string_view resid6581Id = "246cb3d4-6a40-4792-8ce3-8ea3f62c36b3"; // reSID · Default 6581

// A user's own reSID 8580 profile.
Profile mine(std::string id = "mine")
{
    Profile profile;
    profile.id = std::move(id);
    profile.name = "Mine";
    profile.model = ChipModel::Mos8580;
    profile.sound = defaultSound(Engine::ReSid);
    editChip(std::get<ReSidSettings>(profile.sound.values), ChipModel::Mos8580,
             ReSidChip{.bias = -1000.0});
    return profile;
}

// A set with only the given profiles (and no ready-made ones).
ProfileSet setOf(std::initializer_list<Profile> profiles)
{
    ProfileSet set = ProfileSet::empty();
    for (const Profile& profile : profiles) {
        set.add(profile);
    }
    return set;
}

Profile simple(std::string id, ChipModel model, std::string name = {})
{
    Profile profile;
    profile.id = std::move(id);
    profile.name = name.empty() ? profile.id : std::move(name);
    profile.model = model;
    return profile;
}

// Shaped like the user's file on 2026-10-07: schema 1, two profiles, their defaults.
const std::string schema1File = R"({
  "schema": 1,
  "defaults": {"6581": "u-6581", "8580": "u-8580", "unknown": "6581", "clock": "pal"},
  "profiles": [
    {"id": "u-6581", "name": "6581 codise", "schema": 1, "hash": "fnv1a64:851a45da10be0f6e",
     "model": "8580", "gainDb": 0.0,
     "engine": {"engine": "resid", "sampling": "interpolate", "fastSampling": true,
       "dither": false, "filter": true, "chip": "8580", "clock": "auto", "digiBoost": false,
       "preset6581": "r2", "preset8580": "default", "filter6581Curve": 0.37,
       "filter8580Curve": 0.5, "combinedWaveforms6581": "average",
       "combinedWaveforms8580": "average", "residBias6581": 250.0, "residBias8580": 0.0,
       "lankilaPreset6581": "grue-6581r4ar-3488", "lankilaPreset8580": "default",
       "lankila6581": {"attenuation": 0.5, "distortionNonlinearity": 3300000.0,
         "voiceNonlinearity": 0.96, "baseResistance": 1450000.0, "offset": 175000000.0,
         "steepness": 1.0055, "minimumFetResistance": 10000.0},
       "lankila8580": {"k": 5.5, "b": 20.0}, "stereo": true}},
    {"id": "u-8580", "name": "Codise's 8580", "schema": 1, "hash": "fnv1a64:7fdc2551da94ba53",
     "model": "8580", "gainDb": 0.0,
     "engine": {"engine": "residfp", "sampling": "resample", "fastSampling": false,
       "dither": false, "filter": true, "chip": "8580", "clock": "auto", "digiBoost": false,
       "preset6581": "default", "preset8580": "custom", "filter6581Curve": 0.5,
       "filter8580Curve": 0.6899999976158142, "combinedWaveforms6581": "average",
       "combinedWaveforms8580": "strong", "residBias6581": 0.0, "residBias8580": 0.0,
       "lankilaPreset6581": "default", "lankilaPreset8580": "default",
       "lankila6581": {"attenuation": 0.5, "distortionNonlinearity": 3300000.0,
         "voiceNonlinearity": 1.0, "baseResistance": 1370000.0, "offset": 170000000.0,
         "steepness": 1.006, "minimumFetResistance": 15500.0},
       "lankila8580": {"k": 5.5, "b": 20.0}, "stereo": true}}
  ]
})";

// The members of one profile object in a written file (its "engine" object's keys
// included), by id: the text from its "id" up to the next profile.
std::string objectOf(const std::string& text, std::string_view id)
{
    const auto start = text.find("\"id\": \"" + std::string(id) + "\"");
    REQUIRE(start != std::string::npos);
    const auto end = text.find("\"id\": ", start + 1);
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

} // namespace

TEST_CASE("profile set: the ready-made profiles, and the defaults")
{
    const ProfileSet set;
    CHECK(set.profiles() == readyMadeProfiles());
    CHECK(set.drafts().empty());
    CHECK(set.seeded().size() == readyMadeList().size());
    CHECK(set.defaultFor(ChipModel::Mos6581).id == defaultProfile6581Id);
    CHECK(set.defaultFor(ChipModel::Mos8580).id == defaultProfile8580Id);
    CHECK(set.defaultFor(ChipModel::Auto).id == defaultProfile6581Id);
    CHECK(set.find("nope") == nullptr);
    CHECK(set.playable("nope") == nullptr);

    const ProfileSet empty = ProfileSet::empty();
    CHECK(empty.profiles().empty());
    CHECK(empty.seeded().empty());
    // Nothing to fall back on but the reSIDfp Defaults themselves.
    CHECK(empty.defaultFor(ChipModel::Mos8580).id == defaultProfile8580Id);
}

TEST_CASE("profile set: adding, defaults and the default's fallback")
{
    ProfileSet set = setOf({simple("a", ChipModel::Mos6581), simple("b", ChipModel::Mos8580)});
    CHECK(set.profiles().size() == 2);
    // The defaults name the ready-made ids, which aren't there: the first of each model.
    CHECK(set.defaultFor(ChipModel::Mos6581).id == "a");
    CHECK(set.defaultFor(ChipModel::Mos8580).id == "b");
    CHECK(set.setUnknownDefault(ChipModel::Mos8580));
    CHECK(set.defaultFor(ChipModel::Auto).id == "b");
    CHECK_FALSE(set.setUnknownDefault(ChipModel::Auto));

    // A taken or empty id gets a new one.
    CHECK(set.add(simple("a", ChipModel::Mos6581)) != "a");
    CHECK(set.add(simple("", ChipModel::Mos6581)).size() == 36);
    // Defaults may name a profile of either model.
    CHECK(set.setDefault(ChipModel::Mos6581, "b"));
    CHECK(set.defaultFor(ChipModel::Mos6581).id == "b");
    CHECK_FALSE(set.setDefault(ChipModel::Mos6581, "nope"));
    CHECK_FALSE(set.setDefault(ChipModel::Auto, "a"));
}

TEST_CASE("profile set: every change is a draft, which plays until Save or Revert")
{
    ProfileSet set;
    const Profile saved = *set.find(r3Id);
    Profile draft = saved;
    std::get<ReSidFpSettings>(draft.sound.values).mos6581.filterCurve = 0.7;
    CHECK(set.setDraft(draft));
    CHECK(set.modified(r3Id));
    CHECK(set.find(r3Id)->sound == saved.sound); // nothing written to the profile itself
    CHECK(set.playable(r3Id)->sound == draft.sound);
    CHECK(set.draftOf(r3Id) != nullptr);
    CHECK(set.drafts().size() == 1);

    // One draft per profile: the next change replaces it.
    draft.name = "Brighter R3";
    CHECK(set.setDraft(draft));
    CHECK(set.drafts().size() == 1);
    CHECK(set.playable(r3Id)->name == "Brighter R3");

    // Editing it back to the saved profile clears Modified.
    CHECK(set.setDraft(saved));
    CHECK_FALSE(set.modified(r3Id));
    // By hand too, though a hand edit makes the preset Custom.
    {
        Profile byHand = saved;
        auto& values = std::get<ReSidFpSettings>(byHand.sound.values);
        const ReSidFpChip original = values.mos6581;
        editChip(values, ChipModel::Mos6581, ReSidFpChip{.filterCurve = 0.1,
                                                         .combinedWaveforms =
                                                             original.combinedWaveforms});
        REQUIRE(values.preset6581 == Preset6581::Custom);
        CHECK(set.setDraft(byHand));
        CHECK(set.modified(r3Id));
        editChip(values, ChipModel::Mos6581, original);
        CHECK(values.preset6581 == Preset6581::Custom);
        CHECK(set.setDraft(byHand));
        CHECK_FALSE(set.modified(r3Id));
        // Another engine is never a match.
        Profile otherEngine = saved;
        switchEngine(otherEngine.sound, Engine::ReSid);
        CHECK(set.setDraft(otherEngine));
        CHECK(set.modified(r3Id));
        CHECK(set.revert(r3Id));
    }

    CHECK_FALSE(set.setDraft(simple("nope", ChipModel::Mos6581)));

    SUBCASE("Save")
    {
        CHECK(set.setDraft(draft));
        CHECK(set.saveDraft(r3Id));
        CHECK_FALSE(set.modified(r3Id));
        CHECK(set.find(r3Id)->name == "Brighter R3");
        CHECK_FALSE(set.saveDraft(r3Id)); // nothing to save
    }
    SUBCASE("Revert")
    {
        CHECK(set.setDraft(draft));
        CHECK(set.revert(r3Id));
        CHECK(*set.playable(r3Id) == saved);
        CHECK_FALSE(set.revert(r3Id));
    }
    SUBCASE("the defaults play the draft")
    {
        CHECK(set.setDefault(ChipModel::Mos6581, r3Id));
        CHECK(set.setDraft(draft));
        CHECK(set.defaultFor(ChipModel::Mos6581).name == "Brighter R3");
    }
    SUBCASE("drafts are normalized on the way in")
    {
        Profile handMade = saved;
        std::get<ReSidFpSettings>(handMade.sound.values).mos8580.filterCurve = 0.1; // hidden half
        handMade.sound.digiBoost = true;                                           // a 6581's
        CHECK(set.setDraft(handMade));
        CHECK_FALSE(set.modified(r3Id));
    }
}

TEST_CASE("profile set: getting back to the saved profile any way clears Modified")
{
    ProfileSet set;
    const Profile saved = *set.find(r3Id); // reSIDfp, 6581, curve 0.60

    SUBCASE("a slider back on the saved value, in float")
    {
        Profile draft = saved;
        auto& values = std::get<ReSidFpSettings>(draft.sound.values);
        values.mos6581.filterCurve = 0.7;
        CHECK(set.setDraft(draft));
        CHECK(set.modified(r3Id));
        // What applySliderValue() stores for the slider's 0.6f: not the saved 0.6.
        values.mos6581.filterCurve = static_cast<double>(0.6f);
        REQUIRE(values.mos6581.filterCurve != 0.6);
        CHECK(set.setDraft(draft));
        CHECK_FALSE(set.modified(r3Id));
        CHECK(std::get<ReSidFpSettings>(set.playable(r3Id)->sound.values).mos6581.filterCurve ==
              0.6); // the saved value, exactly
        // A real difference still counts.
        values.mos6581.filterCurve = 0.61;
        CHECK(set.setDraft(draft));
        CHECK(set.modified(r3Id));
    }
    SUBCASE("another engine and back")
    {
        Profile draft = saved;
        auto& values = std::get<ReSidFpSettings>(draft.sound.values);
        values.mos6581.filterCurve = 0.69; // not a preset's: a switch can't carry it
        set.setDraft(draft);
        REQUIRE(set.saveDraft(r3Id));
        const Profile custom = *set.find(r3Id);
        draft = custom;
        switchEngine(draft.sound, Engine::Lankila);
        restoreSavedValues(draft, custom);
        CHECK(set.setDraft(draft));
        CHECK(set.modified(r3Id));
        switchEngine(draft.sound, Engine::ReSidFp);
        restoreSavedValues(draft, custom);
        CHECK(set.setDraft(draft));
        CHECK_FALSE(set.modified(r3Id));
        CHECK(set.playable(r3Id)->sound == custom.sound);
    }
    SUBCASE("another model and back")
    {
        Profile draft = saved;
        changeModel(draft, ChipModel::Mos8580);
        restoreSavedValues(draft, saved);
        CHECK(set.setDraft(draft));
        CHECK(set.modified(r3Id));
        changeModel(draft, ChipModel::Mos6581);
        restoreSavedValues(draft, saved);
        CHECK(set.setDraft(draft));
        CHECK_FALSE(set.modified(r3Id));
    }
    SUBCASE("restoring needs the saved engine and model both")
    {
        Profile draft = saved;
        switchEngine(draft.sound, Engine::Lankila);
        const SidSound lankila = draft.sound;
        restoreSavedValues(draft, saved);
        CHECK(draft.sound == lankila);
    }
}

TEST_CASE("profile set: Save as new copies the draft, or the profile")
{
    ProfileSet set;
    Profile draft = *set.find(r3Id);
    std::get<ReSidFpSettings>(draft.sound.values).mos6581.filterCurve = 0.7;
    set.setDraft(draft);
    set.setDefault(ChipModel::Mos6581, r3Id);

    const std::string id = set.saveDraftAs(r3Id, "My R3", false);
    REQUIRE(id.size() == 36);
    const Profile* copy = set.find(id);
    REQUIRE(copy != nullptr);
    CHECK(copy->name == "My R3");
    CHECK(copy->sound == draft.sound);
    CHECK_FALSE(set.modified(r3Id)); // the original is as saved again
    CHECK(set.defaults().for6581 == r3Id);
    // Right after the original.
    const auto at = std::ranges::find(set.profiles(), r3Id, &Profile::id);
    CHECK((at + 1)->id == id);

    // Without a draft: a copy of the saved profile; taking its defaults with it.
    const std::string second = set.saveDraftAs(r3Id, "R3 copy", true);
    CHECK(set.find(second)->sound == set.find(r3Id)->sound);
    CHECK(set.defaults().for6581 == second);
    CHECK(set.saveDraftAs("nope", "x", false).empty());
}

TEST_CASE("profile set: a draft may change the model; Save refuses to empty a model")
{
    ProfileSet set = setOf({simple("a", ChipModel::Mos6581), simple("b", ChipModel::Mos8580),
                            simple("c", ChipModel::Mos8580)});
    CHECK(set.lastOfModel("a"));
    CHECK_FALSE(set.lastOfModel("b"));
    CHECK_FALSE(set.lastOfModel("nope"));

    Profile draft = *set.find("a");
    changeModel(draft, ChipModel::Mos8580);
    CHECK(set.setDraft(draft)); // a draft is harmless
    CHECK_FALSE(set.saveDraft("a"));
    CHECK(set.modified("a"));
    // Save as new is fine: "a" stays a 6581.
    const std::string id = set.saveDraftAs("a", "a as 8580", false);
    CHECK(set.find(id)->model == ChipModel::Mos8580);
    CHECK(set.find("a")->model == ChipModel::Mos6581);

    // With another 6581 profile, the model change can be saved.
    Profile b = *set.find("b");
    changeModel(b, ChipModel::Mos6581);
    CHECK(set.setDraft(b));
    CHECK(set.saveDraft("b"));
    CHECK(set.find("b")->model == ChipModel::Mos6581);
}

TEST_CASE("profile set: deleting")
{
    ProfileSet set = setOf({simple("a", ChipModel::Mos6581), simple("a2", ChipModel::Mos6581),
                            simple("b", ChipModel::Mos8580), simple("a3", ChipModel::Mos6581)});
    set.setDefault(ChipModel::Mos6581, "a2");
    set.setDefault(ChipModel::Mos8580, "a2"); // either model may be a default
    Profile draft = *set.find("a2");
    draft.gainDb = 3.0;
    set.setDraft(draft);

    CHECK_FALSE(set.remove("nope"));
    CHECK_FALSE(set.remove("b")); // the last 8580 profile
    CHECK(set.remove("a2"));
    CHECK(set.find("a2") == nullptr);
    CHECK(set.drafts().empty()); // its draft went with it
    // Its defaults moved to the first other profile of its model.
    CHECK(set.defaults().for6581 == "a");
    CHECK(set.defaults().for8580 == "a");
    CHECK(set.remove("a"));
    CHECK_FALSE(set.remove("a3"));
    CHECK(set.profiles().size() == 2);
}

TEST_CASE("profile set: Restore default profiles")
{
    ProfileSet set;
    CHECK(planRestore(set).empty());

    SUBCASE("missing ones come back, in no particular hurry")
    {
        REQUIRE(set.remove(r3Id));
        REQUIRE(set.remove(resid6581Id));
        const RestorePlan plan = planRestore(set);
        CHECK(plan.missing.size() == 2);
        CHECK(plan.clashes.empty());
        CHECK(restore(set, plan, false) == 2);
        CHECK(set.find(r3Id) != nullptr);
        CHECK(set.find(resid6581Id) != nullptr);
        CHECK(planRestore(set).empty());
    }
    SUBCASE("an edited ready-made profile isn't reset: it's there")
    {
        Profile edited = *set.find(r3Id);
        edited.gainDb = 2.0;
        set.setDraft(edited);
        set.saveDraft(r3Id);
        CHECK(planRestore(set).empty());
    }
    SUBCASE("a name clash is replaced, or skipped")
    {
        const Profile r3 = *set.find(r3Id);
        REQUIRE(set.remove(r3Id));
        Profile impostor = simple("mine", ChipModel::Mos6581, r3.name);
        set.add(impostor);
        set.setDefault(ChipModel::Mos6581, "mine");
        const RestorePlan plan = planRestore(set);
        REQUIRE(plan.clashes.size() == 1);
        CHECK(plan.clashes[0].readyMadeId == r3Id);
        CHECK(plan.clashes[0].existingId == "mine");

        ProfileSet kept = set;
        CHECK(restore(kept, plan, false) == 0);
        CHECK(kept.find(r3Id) == nullptr);
        CHECK(kept.find("mine") != nullptr);

        CHECK(restore(set, plan, true) == 1);
        CHECK(set.find(r3Id) != nullptr);
        CHECK(set.find("mine") == nullptr);
        CHECK(set.defaults().for6581 == r3Id); // the default follows
    }
    SUBCASE("a replacement that would leave a model without a profile keeps both")
    {
        ProfileSet small = setOf({simple("x", ChipModel::Mos6581),
                                  simple("y", ChipModel::Mos8580, "reSIDfp \xC2\xB7 SOASC 6581R3")});
        const RestorePlan plan = planRestore(small);
        CHECK(plan.missing.size() == readyMadeList().size());
        restore(small, plan, true);
        CHECK(small.find(r3Id) != nullptr);
        // "y" is an 8580 profile, and a ready-made 8580 one came first: it could go. The
        // order of the table decides, so check the rule itself on a set without others.
        ProfileSet only = setOf({simple("x", ChipModel::Mos6581),
                                 simple("y", ChipModel::Mos8580, "reSIDfp \xC2\xB7 SOASC 6581R3")});
        RestorePlan one;
        one.missing.push_back(readyMadeProfile(*readyMade(r3Id)));
        one.clashes.push_back({std::string(r3Id), "y"});
        CHECK(restore(only, one, true) == 1);
        CHECK(only.find("y") != nullptr); // the last 8580 profile stays
        CHECK(only.find(r3Id) != nullptr);
    }
}

TEST_CASE("profiles file: round trip, with drafts and the seeded list")
{
    ProfileSet set;
    const std::string id = set.add(mine());
    set.setDefault(ChipModel::Mos8580, id);
    set.setUnknownDefault(ChipModel::Mos8580);
    set.setPreferredClock(ClockMode::Ntsc);
    Profile draft = *set.find(r3Id);
    draft.name = "R3 changed";
    draft.gainDb = 1.0;
    set.setDraft(draft);

    const std::string text = serializeProfiles(set);
    CHECK(contains(text, "\"schema\": 2"));
    CHECK(contains(text, "\"seeded\": ["));
    CHECK(contains(text, "\"drafts\": ["));
    CHECK(contains(text, "\"unknown\": \"8580\""));
    CHECK(contains(text, "\"clock\": \"ntsc\""));
    const ProfilesRead read = parse(text);
    CHECK(read.schema == 2);
    CHECK(read.notes.empty());
    CHECK_FALSE(read.converted);
    CHECK(read.profiles == set);
    // Reading it back and writing it again gives the same text.
    CHECK(serializeProfiles(read.profiles, text) == text);
}

TEST_CASE("profiles file: a schema-2 file with every ready-made profile reads as it is")
{
    const ProfileSet set;
    const ProfilesRead read = parse(serializeProfiles(set));
    CHECK(read.notes.empty());
    CHECK(read.profiles == set);
    CHECK(read.profiles.profiles().size() == 60); // no duplicates, no new ids
}

TEST_CASE("profiles file: drafts")
{
    ProfileSet set;
    Profile draft = *set.find(r3Id);
    draft.gainDb = 2.0;
    set.setDraft(draft);
    const std::string withDraft = serializeProfiles(set);
    CHECK(parse(withDraft).profiles.modified(r3Id));

    // Reverted and saved: the old file's drafts mustn't come back.
    set.revert(r3Id);
    const std::string reverted = serializeProfiles(set, withDraft);
    CHECK(contains(reverted, "\"drafts\": []"));
    CHECK_FALSE(parse(reverted).profiles.modified(r3Id));

    const ProfilesRead orphans = parse(R"({"schema": 2, "profiles": [
        {"id": "a", "name": "A"}],
        "drafts": [{"id": "gone", "name": "G"}, {"id": "a", "name": "A1"}, {"id": "a", "name": "A2"}]})");
    CHECK(anyNoteMentions(orphans.notes, "drafts[0].id: no profile \"gone\"; draft dropped"));
    CHECK(anyNoteMentions(orphans.notes, "drafts[2].id: a second draft"));
    CHECK(orphans.profiles.playable("a")->name == "A1");
}

TEST_CASE("profiles file: seeding the ready-made profiles")
{
    SUBCASE("a schema-2 file: deleted ones stay deleted, new ones are added")
    {
        ProfileSet set;
        set.add(mine());
        REQUIRE(set.remove(r3Id));
        std::string text = serializeProfiles(set);
        ProfilesRead read = parse(text);
        CHECK(read.profiles.find(r3Id) == nullptr);
        CHECK(read.notes.empty());

        // A later version's ready-made profile isn't in "seeded": it's added.
        const auto seededAt = text.find("\"" + std::string(resid6581Id) + "\"");
        REQUIRE(seededAt != std::string::npos);
        ProfileSet without = set;
        REQUIRE(without.remove(resid6581Id));
        text = serializeProfiles(without);
        const std::string listed = "\"" + std::string(resid6581Id) + "\",";
        REQUIRE(contains(text, listed));
        text.erase(text.find(listed), listed.size());
        read = parse(text);
        CHECK(read.profiles.find(resid6581Id) != nullptr);
        CHECK(anyNoteMentions(read.notes, "added the ready-made \"reSID \xC2\xB7 Default 6581\""));
        CHECK(read.profiles.find(r3Id) == nullptr);
    }
    SUBCASE("a deleted one stays deleted after the next restart's save, and the one after")
    {
        ProfileSet set;
        REQUIRE(set.remove(r3Id));
        ProfilesRead first = parse(serializeProfiles(set));
        REQUIRE(first.profiles.find(r3Id) == nullptr);
        CHECK(std::ranges::find(first.profiles.seeded(), r3Id) != first.profiles.seeded().end());
        // Any change, so the next save writes the file.
        CHECK(first.profiles.setUnknownDefault(ChipModel::Mos8580));
        const ProfilesRead second = parse(serializeProfiles(first.profiles));
        CHECK(second.profiles.find(r3Id) == nullptr);
        CHECK(std::ranges::find(second.profiles.seeded(), r3Id) != second.profiles.seeded().end());
        CHECK(second.notes.empty());

        // A later version's id in the list is kept too.
        const ProfilesRead later = parse(R"({"schema": 2, "seeded": ["from-a-later-version"],
            "profiles": [{"id": "a", "name": "A", "model": "6581"}]})");
        CHECK(std::ranges::find(later.profiles.seeded(), "from-a-later-version") !=
              later.profiles.seeded().end());
    }
    SUBCASE("an older flipSID dropped the two Defaults; the defaults still name them")
    {
        // A flipSID before #241 skips the built-ins' ids on reading and saves without them.
        ProfileSet set;
        REQUIRE(set.remove(defaultProfile6581Id));
        REQUIRE(set.remove(defaultProfile8580Id));
        std::string text = serializeProfiles(set);
        // Its save left the defaults as they were.
        const std::string moved6581 = "\"6581\": \"" + set.defaults().for6581 + "\"";
        const std::string moved8580 = "\"8580\": \"" + set.defaults().for8580 + "\"";
        text.replace(text.find(moved6581), moved6581.size(),
                     "\"6581\": \"" + std::string(defaultProfile6581Id) + "\"");
        text.replace(text.find(moved8580), moved8580.size(),
                     "\"8580\": \"" + std::string(defaultProfile8580Id) + "\"");
        const ProfilesRead read = parse(text);
        CHECK(read.profiles.find(defaultProfile6581Id) != nullptr);
        CHECK(read.profiles.find(defaultProfile8580Id) != nullptr);
        CHECK(read.profiles.defaults().for6581 == defaultProfile6581Id);
        CHECK(anyNoteMentions(read.notes, "was missing but is a default; it's back"));
    }
    SUBCASE("a model with no profile at all gets its reSIDfp Default")
    {
        const ProfilesRead read = parse(R"({"schema": 2, "seeded": [], "profiles": [
            {"id": "a", "name": "A", "model": "6581"}]})");
        // An empty "seeded" list: every ready-made profile is new to the file.
        CHECK(read.profiles.profiles().size() == 61);
        // Every ready-made one deleted, the 8580s with them.
        std::string seeded;
        for (const ReadyMade& entry : readyMadeList()) {
            seeded += (seeded.empty() ? "\"" : ", \"") + std::string(entry.id) + "\"";
        }
        const ProfilesRead none = parse(R"({"schema": 2, "seeded": [)" + seeded + R"(],
            "profiles": [{"id": "a", "name": "A", "model": "6581"}]})");
        CHECK(none.profiles.profiles().size() == 2);
        CHECK(none.profiles.find(defaultProfile8580Id) != nullptr);
        CHECK(anyNoteMentions(none.notes, "no 8580 profile; added"));
    }
}

TEST_CASE("profiles file: a schema-1 file is converted, each profile keeping its sound")
{
    const ProfilesRead read = parse(schema1File);
    CHECK(read.schema == 1);
    CHECK(read.converted);
    CHECK_FALSE(read.clock); // nobody forced a clock or mixed in mono
    CHECK_FALSE(read.stereo);
    const ProfileSet& set = read.profiles;
    // The ready-made profiles first, then the user's.
    REQUIRE(set.profiles().size() == 60 + 2);
    CHECK(set.profiles()[0].id == defaultProfile6581Id);
    CHECK(set.profiles()[60].id == "u-6581");
    CHECK(set.seeded().size() == 60);

    const Profile& codise6581 = *set.find("u-6581");
    CHECK(codise6581.model == ChipModel::Mos8580);
    CHECK(codise6581.sound.engine() == Engine::ReSid);
    CHECK(codise6581.sound.sampling == Sampling::Interpolate);
    CHECK(codise6581.sound.filter);
    CHECK_FALSE(codise6581.sound.digiBoost);
    ReSidSettings resid;
    resid.fastSampling = true;
    CHECK(std::get<ReSidSettings>(codise6581.sound.values) == resid);
    CHECK(anyNoteMentions(read.notes, "profiles[0]: \"6581 codise\" is now a reSID profile for the 8580; "
                                      "its other settings were dropped (reSIDfp/reSID 6581: "
                                      "6581R2 (SOASC); Lankila 6581: 6581R4AR 3488 (Grue))"));

    const Profile& codise8580 = *set.find("u-8580");
    CHECK(codise8580.sound.engine() == Engine::ReSidFp);
    const auto& fp = std::get<ReSidFpSettings>(codise8580.sound.values);
    CHECK(fp.preset8580 == Preset8580::Custom);
    CHECK(fp.mos8580.filterCurve == 0.6899999976158142);
    CHECK(fp.mos8580.combinedWaveforms == CombinedWaveforms::Strong);
    CHECK(fp.mos6581 == ReSidFpChip{});

    CHECK(set.defaults().for6581 == "u-6581");
    CHECK(set.defaults().for8580 == "u-8580");
    CHECK(set.defaultFor(ChipModel::Mos6581).id == "u-6581");

    // Saved over the old file: exactly schema 2's members, nothing merged back.
    const std::string saved = serializeProfiles(set, schema1File);
    const std::string object = objectOf(saved, "u-6581");
    for (const std::string gone : {"\"chip\"", "\"clock\"", "\"stereo\"", "filter6581Curve",
                                   "residBias6581", "preset6581", "lankila", "\"schema\": 1"}) {
        CHECK_MESSAGE(!contains(object, gone), gone);
    }
    CHECK(contains(saved, "\"schema\": 2"));
    const ProfilesRead again = parse(saved);
    CHECK(again.notes.empty());
    CHECK_FALSE(again.converted);
    CHECK(again.profiles == set);
}

TEST_CASE("profiles file: saving after an engine change doesn't bring the old engine back")
{
    ProfileSet set;
    std::string file = serializeProfiles(set);
    Profile draft = *set.find(r3Id);
    switchEngine(draft.sound, Engine::Lankila);
    set.setDraft(draft);
    set.saveDraft(r3Id);
    file = serializeProfiles(set, file);
    file = serializeProfiles(set, file);
    const std::string object = objectOf(file, r3Id);
    CHECK(contains(object, "\"lankila6581\""));
    CHECK_FALSE(contains(object, "filter6581Curve"));
    CHECK_FALSE(contains(object, "\"preset6581\""));
    CHECK(parse(file).notes.empty());
}

TEST_CASE("profiles file: schema-1 profiles' clock and stereo become the global settings'")
{
    const std::string file = R"({"schema": 1,
        "defaults": {"6581": "a", "8580": "b"},
        "profiles": [
          {"id": "a", "name": "A", "model": "6581", "engine": {"clock": "ntsc", "stereo": true}},
          {"id": "b", "name": "B", "model": "8580", "engine": {"clock": "pal", "stereo": false}}]})";
    const ProfilesRead read = parse(file);
    CHECK(read.clock == ClockMode::Ntsc); // the default 6581 profile's
    CHECK(read.stereo == true);
    CHECK(anyNoteMentions(read.notes, "\"B\" forced PAL; the clock is a global setting now (NTSC)"));
    CHECK(anyNoteMentions(read.notes, "\"B\" mixed multi-SID tunes in mono"));

    // The default 6581 profile isn't one of them: Auto and stereo.
    const ProfilesRead other = parse(R"({"schema": 1, "profiles": [
          {"id": "b", "name": "B", "model": "8580", "engine": {"clock": "pal"}}]})");
    CHECK(other.clock == ClockMode::Auto);
    CHECK(other.stereo == true);
}

TEST_CASE("profiles file: schema-1 profiles an older flipSID wrote into a schema-2 file")
{
    ProfileSet set;
    std::string text = serializeProfiles(set);
    // As a flipSID before #241 adds a profile: schema 1, every member.
    const std::string old = R"({"id": "old", "name": "Old", "schema": 1, "model": "6581",
        "engine": {"engine": "resid", "preset6581": "r4", "clock": "ntsc", "chip": "6581"}},)";
    text.insert(text.find("\"profiles\": [") + 13, old);
    const ProfilesRead read = parse(text);
    CHECK(read.converted);
    CHECK(read.clock == ClockMode::Auto); // "old" isn't the default 6581 profile
    const Profile* converted = read.profiles.find("old");
    REQUIRE(converted != nullptr);
    CHECK(std::get<ReSidSettings>(converted->sound.values).preset6581 == Preset6581::R4Soasc);
    CHECK(read.profiles.profiles().size() == 61);
}

TEST_CASE("profiles file: not JSON, or not an object")
{
    ProfilesRead read;
    CHECK_FALSE(parseProfiles("{\"profiles\": [", read));
    CHECK(anyNoteMentions(read.notes, "not valid JSON"));
    CHECK_FALSE(parseProfiles("[1, 2]", read));
    CHECK(anyNoteMentions(read.notes, "not a JSON object"));
    // An empty object is a schema-1 file without profiles: the ready-made ones.
    const ProfilesRead empty = parse("{}");
    CHECK(empty.profiles == ProfileSet{});
    CHECK(anyNoteMentions(empty.notes, "schema: missing"));
}

TEST_CASE("profiles file: read forgivingly")
{
    const ProfilesRead read = parse(R"({
        // comments are fine
        "schema": 2,
        "defaults": {"6581": "missing-id", "8580": "b", "unknown": "8580"},
        "profiles": [
            {"id": "a", "name": "A", "model": "8580"},
            {"id": "a", "name": "A again"},
            42,
        ],
        "seeded": "all",
    })");
    const ProfileSet& set = read.profiles;
    CHECK(set.find("a")->name == "A");
    CHECK(anyNoteMentions(read.notes, "profiles[1].id: \"a\" is taken"));
    CHECK(anyNoteMentions(read.notes, "profiles[2]: expected an object"));
    CHECK(anyNoteMentions(read.notes, "seeded: expected an array"));
    CHECK(set.defaults().for6581 == defaultProfile6581Id);
    CHECK(anyNoteMentions(read.notes, "defaults.6581: no profile \"missing-id\""));
    CHECK(anyNoteMentions(read.notes, "defaults.8580: no profile \"b\""));
}

TEST_CASE("profiles file: what this version doesn't know is kept")
{
    const std::string file = R"({
        "schema": 3,
        "future": {"x": 1},
        "defaults": {"6581": "a", "later": true},
        "seeded": [],
        "profiles": [
            {"id": "a", "name": "A", "ciaModel": "8521", "engine": {"newKnob": 0.25}},
            {"id": "b", "name": "B", "extra": [1, 2]}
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
    CHECK(count(saved, "\"newKnob\": 0.25") == 1);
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
    CHECK_FALSE(first.converted);

    ProfileSet set;
    const std::string id = set.add(mine());
    set.setDefault(ChipModel::Mos8580, id);
    std::string error;
    REQUIRE_MESSAGE(store.save(set, error), error);

    ProfileStore reopened(dir / "prefs" / "profiles.json");
    const ProfilesRead second = reopened.load(&status);
    CHECK(status == ProfileStore::Status::Loaded);
    CHECK(second.notes.empty());
    CHECK(second.profiles == set);
}

TEST_CASE("profile store: a converted file keeps a copy of itself, once")
{
    test::TempDir dir;
    const fs::path file = dir / "profiles.json";
    writeText(file, schema1File);
    ProfileStore store(file);
    const ProfilesRead read = store.load();
    REQUIRE(read.converted);
    std::string error;
    REQUIRE_MESSAGE(store.backupBeforeConvert(error), error);
    CHECK(store.backupPath() == dir / "profiles.json.schema1");
    CHECK(readText(store.backupPath()) == schema1File);
    REQUIRE_MESSAGE(store.save(read.profiles, error), error);
    // A second conversion doesn't replace the first copy.
    REQUIRE_MESSAGE(store.backupBeforeConvert(error), error);
    CHECK(readText(store.backupPath()) == schema1File);
    const ProfilesRead again = ProfileStore(file).load();
    CHECK_FALSE(again.converted);
    CHECK(again.profiles == read.profiles);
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
    set.add(mine());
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
    const std::string id = set.add(mine());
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
    set.setDraft(changed);
    set.saveDraft(id);
    REQUIRE_MESSAGE(store.save(set, error), error);
    const std::string saved = readText(file);
    CHECK(contains(saved, "\"ciaModel\": \"8521\""));
    CHECK(contains(saved, "\"gainDb\": 1.5"));
}

} // namespace flipsid
