// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/profiles: which profile and clock a tune plays with (DESIGN §4.2).

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/profiles/ready_made.h>
#include <flipsid/profiles/resolve.h>

#include <doctest/doctest.h>

#include <string>
#include <variant>
#include <vector>

namespace flipsid {
namespace {

// The ready-made profiles and two of the user's, the 8580 one the default for 8580 tunes.
struct Fixture {
    ProfileSet set;
    std::string mine6581;
    std::string mine8580;

    Fixture()
    {
        Profile p6581;
        p6581.name = "Mine 6581";
        p6581.sound = defaultSound(Engine::ReSid);
        mine6581 = set.add(p6581);
        Profile p8580;
        p8580.name = "Mine 8580";
        p8580.model = ChipModel::Mos8580;
        editChip(std::get<ReSidFpSettings>(p8580.sound.values), ChipModel::Mos8580,
                 ReSidFpChip{.filterCurve = 0.7});
        mine8580 = set.add(p8580);
        set.setDefault(ChipModel::Mos8580, mine8580);
    }
};

ResolvedProfile resolve(const ProfileSet& set, ChipModel chip, ClockMode clock = ClockMode::Auto,
                        PlaybackOptions playback = {})
{
    ResolveRequest request;
    request.header = {chip, clock};
    request.playback = playback;
    return resolveProfile(set, request);
}

const Profile& readyMadeDefault(ChipModel model)
{
    static const Profile p6581 = readyMadeProfile(readyMadeList()[0]);
    static const Profile p8580 = readyMadeProfile(readyMadeList()[1]);
    return model == ChipModel::Mos8580 ? p8580 : p6581;
}

} // namespace

TEST_CASE("resolve: the header's chip picks that chip's default, which decides the chip")
{
    Fixture f;
    const ResolvedProfile r6581 = resolve(f.set, ChipModel::Mos6581);
    CHECK(r6581.profile.id == defaultProfile6581Id);
    CHECK(r6581.source == ProfileSource::TuneChip);
    CHECK(r6581.engine.chip == ChipModel::Mos6581);
    CHECK_FALSE(r6581.modified);

    const ResolvedProfile r8580 = resolve(f.set, ChipModel::Mos8580);
    CHECK(r8580.profile.id == f.mine8580);
    CHECK(r8580.source == ProfileSource::TuneChip);
    CHECK(r8580.engine.chip == ChipModel::Mos8580);
    CHECK(std::get<ReSidFpSettings>(r8580.engine.sound.values).mos8580.filterCurve == 0.7);
    CHECK_FALSE(r8580.overridden);
}

TEST_CASE("resolve: an unknown or either chip gets the global default")
{
    Fixture f;
    ResolvedProfile r = resolve(f.set, ChipModel::Auto);
    CHECK(r.profile.id == defaultProfile6581Id);
    CHECK(r.source == ProfileSource::UnknownChip);
    f.set.setUnknownDefault(ChipModel::Mos8580);
    r = resolve(f.set, ChipModel::Auto);
    CHECK(r.profile.id == f.mine8580);
    CHECK(r.engine.chip == ChipModel::Mos8580);
}

TEST_CASE("resolve: a profile's draft plays instead of it")
{
    Fixture f;
    Profile draft = *f.set.find(f.mine8580);
    draft.name = "Mine 8580, brighter";
    editChip(std::get<ReSidFpSettings>(draft.sound.values), ChipModel::Mos8580,
             ReSidFpChip{.filterCurve = 0.3});
    f.set.setDraft(draft);
    const ResolvedProfile r = resolve(f.set, ChipModel::Mos8580);
    CHECK(r.modified);
    CHECK(r.profile.name == "Mine 8580, brighter");
    CHECK(std::get<ReSidFpSettings>(r.engine.sound.values).mos8580.filterCurve == 0.3);

    // A choice of it plays the draft too.
    ResolveRequest request;
    request.header.chip = ChipModel::Mos6581;
    const ProfileChoice choice{f.mine8580, ""};
    request.tune = &choice;
    CHECK(resolveProfile(f.set, request).modified);
    CHECK(resolveProfile(f.set, request).profile.sound == draft.sound);
}

TEST_CASE("resolve: a choice of chip plays that chip's default profile (#158)")
{
    Fixture f;
    ResolveRequest request;
    request.header.chip = ChipModel::Mos6581;
    ProfileChoice tune;
    tune.chip = ChipModel::Mos8580;
    request.tune = &tune;
    ResolvedProfile r = resolveProfile(f.set, request);
    CHECK(r.profile.id == f.set.defaultFor(ChipModel::Mos8580).id);
    CHECK(r.source == ProfileSource::Tune);
    CHECK(r.engine.chip == ChipModel::Mos8580);

    // The playlist entry's goes first, a chip as well as a profile.
    ProfileChoice entry;
    entry.chip = ChipModel::Mos6581;
    request.playlistEntry = &entry;
    r = resolveProfile(f.set, request);
    CHECK(r.profile.id == f.set.defaultFor(ChipModel::Mos6581).id);
    CHECK(r.source == ProfileSource::PlaylistEntry);

    // A profile wins over the chip beside it; one that's gone leaves the chip.
    entry.profileId = f.mine8580;
    CHECK(resolveProfile(f.set, request).profile.id == f.mine8580);
    entry.profileId = "gone";
    CHECK(resolveProfile(f.set, request).profile.id == f.set.defaultFor(ChipModel::Mos6581).id);

    // Nothing chosen in a choice: the next one.
    const ProfileChoice nothing;
    request.playlistEntry = &nothing;
    CHECK(resolveProfile(f.set, request).source == ProfileSource::Tune);
}

TEST_CASE("resolve: dual SID's second chip")
{
    Fixture f;
    PlaybackOptions playback;
    SUBCASE("off: no second chip")
    {
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, playback);
        CHECK_FALSE(r.engine.dualSid);
        CHECK(r.engine.dualChip == ChipModel::Auto);
    }
    playback.dualSid = true;
    SUBCASE("automatic: the other model's default profile")
    {
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, playback);
        CHECK(r.engine.dualSid);
        CHECK(r.engine.dualChip == ChipModel::Mos8580);
        CHECK(r.engine.dualSound == f.set.playable(f.mine8580)->sound);
        const ResolvedProfile back = resolve(f.set, ChipModel::Mos8580, ClockMode::Auto, playback);
        CHECK(back.engine.dualChip == ChipModel::Mos6581);
        CHECK(back.engine.dualSound == f.set.defaultFor(ChipModel::Mos6581).sound);
    }
    SUBCASE("a profile of the same model as the first: two 6581s")
    {
        playback.dualSidProfile = f.mine6581;
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, playback);
        CHECK(r.engine.dualChip == ChipModel::Mos6581);
        CHECK(r.engine.dualSound.engine() == Engine::ReSid);
        CHECK(r.engine.chip == ChipModel::Mos6581);
    }
    SUBCASE("a profile that's gone: automatic")
    {
        playback.dualSidProfile = "no-such-profile";
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, playback);
        CHECK(r.engine.dualChip == ChipModel::Mos8580);
    }
}

TEST_CASE("resolve: the clock")
{
    Fixture f;
    SUBCASE("the header's, left to libsidplayfp to follow")
    {
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Ntsc);
        CHECK(r.clock == ClockMode::Ntsc);
        CHECK(r.clockSource == ClockSource::Tune);
        CHECK(r.engine.clock == ClockMode::Auto);
    }
    SUBCASE("the preferred one when the header doesn't say")
    {
        ResolvedProfile r = resolve(f.set, ChipModel::Mos6581);
        CHECK(r.clock == ClockMode::Pal);
        CHECK(r.clockSource == ClockSource::Preferred);
        CHECK(r.engine.clock == ClockMode::Auto); // libsidplayfp's own default is PAL
        f.set.setPreferredClock(ClockMode::Ntsc);
        r = resolve(f.set, ChipModel::Mos6581);
        CHECK(r.clock == ClockMode::Ntsc);
        CHECK(r.engine.clock == ClockMode::Ntsc);
        CHECK_FALSE(f.set.setPreferredClock(ClockMode::Auto));
    }
    SUBCASE("the app's forced clock, whatever the header and profile say")
    {
        const ResolvedProfile r =
            resolve(f.set, ChipModel::Mos6581, ClockMode::Pal, {ClockMode::Ntsc, true});
        CHECK(r.clock == ClockMode::Ntsc);
        CHECK(r.clockSource == ClockSource::Forced);
        CHECK(r.engine.clock == ClockMode::Ntsc);
        const ResolvedProfile pal =
            resolve(f.set, ChipModel::Auto, ClockMode::Auto, {ClockMode::Pal, true});
        CHECK(pal.engine.clock == ClockMode::Pal);
        CHECK(pal.clockSource == ClockSource::Forced);
    }
}

TEST_CASE("resolve: the stereo mix is the app's")
{
    Fixture f;
    CHECK(resolve(f.set, ChipModel::Mos6581).engine.stereo);
    CHECK_FALSE(resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, {ClockMode::Auto, false})
                    .engine.stereo);
    // Neither the mix nor the clock is in the profile, nor in its hash.
    const ResolvedProfile mono =
        resolve(f.set, ChipModel::Mos6581, ClockMode::Auto, {ClockMode::Ntsc, false});
    CHECK(profileHash(mono.profile) == profileHash(readyMadeDefault(ChipModel::Mos6581)));
}

TEST_CASE("resolve: the more specific choice wins, and a missing profile is passed over")
{
    Fixture f;
    const ProfileChoice entry{f.mine8580, ""};
    const ProfileChoice subtune{f.mine6581, ""};
    const ProfileChoice tune{std::string(defaultProfile8580Id), ""};
    const ProfileChoice missing{"gone", ""};

    ResolveRequest request;
    request.header.chip = ChipModel::Mos6581;
    request.tune = &tune;
    CHECK(resolveProfile(f.set, request).profile.id == defaultProfile8580Id);
    CHECK(resolveProfile(f.set, request).source == ProfileSource::Tune);
    request.subtune = &subtune;
    CHECK(resolveProfile(f.set, request).profile.id == f.mine6581);
    CHECK(resolveProfile(f.set, request).source == ProfileSource::Subtune);
    request.playlistEntry = &entry;
    CHECK(resolveProfile(f.set, request).profile.id == f.mine8580);
    CHECK(resolveProfile(f.set, request).source == ProfileSource::PlaylistEntry);
    // An 8580 profile on a 6581 tune plays it as an 8580.
    CHECK(resolveProfile(f.set, request).engine.chip == ChipModel::Mos8580);

    request.playlistEntry = &missing;
    request.subtune = &missing;
    CHECK(resolveProfile(f.set, request).profile.id == defaultProfile8580Id);
    request.tune = &missing;
    CHECK(resolveProfile(f.set, request).source == ProfileSource::TuneChip);
}

TEST_CASE("resolve: overrides on top of a profile")
{
    Fixture f;
    // "Default 6581, but on an 8580 and quieter".
    const ProfileChoice entry{std::string(defaultProfile6581Id),
                              R"({"model": "8580", "engine": {"filter": false}, "gainDb": -3})"};
    ResolveRequest request;
    request.header = {ChipModel::Mos6581, ClockMode::Pal};
    request.playlistEntry = &entry;
    const ResolvedProfile r = resolveProfile(f.set, request);
    CHECK(r.overridden);
    CHECK(r.profile.id == defaultProfile6581Id);
    CHECK(r.profile.name == "reSIDfp \xC2\xB7 Default 6581");
    CHECK(r.profile.model == ChipModel::Mos8580);
    CHECK(r.engine.chip == ChipModel::Mos8580);
    CHECK_FALSE(r.engine.sound.filter);
    CHECK(r.clock == ClockMode::Pal);
    CHECK(r.profile.gainDb == -3.0);
    CHECK(r.notes.empty());
    // The rest is the profile's.
    CHECK(r.engine.sound.engine() == Engine::ReSidFp);
    CHECK(std::get<ReSidFpSettings>(r.engine.sound.values) == ReSidFpSettings{});
}

TEST_CASE("resolve: an engine or model override follows the Engine panel's rules")
{
    const Profile r3 = readyMadeProfile(*readyMade("3a3403c9-1a2a-47dc-a7a5-c9ded24f207f"));
    std::vector<std::string> notes;
    // The SOASC preset carries over to reSID, with reSID's values.
    const Profile resid = withOverrides(r3, R"({"engine": {"engine": "resid"}})", &notes);
    CHECK(notes.empty());
    REQUIRE(resid.sound.engine() == Engine::ReSid);
    CHECK(std::get<ReSidSettings>(resid.sound.values).preset6581 == Preset6581::R3Soasc);
    CHECK(std::get<ReSidSettings>(resid.sound.values).mos6581.bias == 700.0);
    Profile switched = r3;
    switchEngine(switched.sound, Engine::ReSid);
    CHECK(resid.sound == switched.sound);

    // Another model starts from the engine's Default.
    const Profile on8580 = withOverrides(r3, R"({"model": "8580"})", &notes);
    CHECK(notes.empty());
    CHECK(on8580.model == ChipModel::Mos8580);
    CHECK(std::get<ReSidFpSettings>(on8580.sound.values) == ReSidFpSettings{});

    // Both, with a value of the new engine beside them.
    const Profile both = withOverrides(
        r3, R"({"model": "8580", "engine": {"engine": "resid", "residBias8580": -500}})", &notes);
    CHECK(both.model == ChipModel::Mos8580);
    CHECK(std::get<ReSidSettings>(both.sound.values).mos8580.bias == -500.0);
    // A value beside the base's preset makes it Custom, as in a file, and says so; nothing
    // is dropped as another engine's or model's.
    CHECK(std::get<ReSidSettings>(both.sound.values).preset8580 == Preset8580::Custom);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("it's Custom now") != std::string::npos);
}

TEST_CASE("resolve: overrides that can't be used are noted and skipped")
{
    const Profile base = readyMadeDefault(ChipModel::Mos6581);
    std::vector<std::string> notes;
    CHECK(withOverrides(base, "not json", &notes) == base);
    CHECK_FALSE(notes.empty());

    notes.clear();
    const Profile changed = withOverrides(
        base, R"({"id": "other", "engine": {"sampling": "fast", "filter": false}})", &notes);
    CHECK(changed.id == base.id); // an override can't make it another profile
    CHECK(changed.sound.sampling == Sampling::Resample);
    CHECK_FALSE(changed.sound.filter);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].starts_with("overrides.engine.sampling"));

    // The clock isn't a profile's any more: per-tune clocks come with #158.
    notes.clear();
    const Profile clock = withOverrides(base, R"({"engine": {"clock": "ntsc"}})", &notes);
    CHECK(clock == base);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].starts_with("overrides.engine.clock: the clock isn't a profile's"));

    notes.clear();
    CHECK(withOverrides(base, R"({"model": "6582", "engine": {"engine": "nope"}})", &notes) == base);
    CHECK(notes.size() == 2); // each once

    // Unknown members are kept, as a newer version's settings.
    const Profile extra = withOverrides(base, R"({"ciaModel": "8521"})");
    CHECK(extra.extra == R"({"ciaModel":"8521"})");
    CHECK(profileHash(extra) != profileHash(base));
}

TEST_CASE("resolve: a preset named in the overrides brings its values")
{
    std::vector<std::string> notes;
    SUBCASE("Lankila's")
    {
        Profile base = readyMadeDefault(ChipModel::Mos6581);
        base.sound = defaultSound(Engine::Lankila);
        applyLankilaPreset(std::get<LankilaSettings>(base.sound.values), ChipModel::Mos6581,
                           *lankilaPresetFromKey(ChipModel::Mos6581, "trurl-6581r4ar-3789"));
        const LankilaPreset grue = *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
        const Lankila6581& grueValues = lankilaPreset6581(grue)->values;
        const Profile p = withOverrides(
            base, R"({"engine": {"lankilaPreset6581": "grue-6581r4ar-3488"}})", &notes);
        CHECK(notes.empty());
        CHECK(std::get<LankilaSettings>(p.sound.values).preset6581 == grue);
        CHECK(std::get<LankilaSettings>(p.sound.values).mos6581 == grueValues);

        const Profile edited = withOverrides(
            base,
            R"({"engine": {"lankilaPreset6581": "grue-6581r4ar-3488", "lankila6581": {"offset": 2e8}}})",
            &notes);
        Lankila6581 expected = grueValues;
        expected.offset = 2e8;
        CHECK(std::get<LankilaSettings>(edited.sound.values).mos6581 == expected);
        CHECK(std::get<LankilaSettings>(edited.sound.values).preset6581 == LankilaPreset::Custom);
    }
    SUBCASE("reSIDfp's")
    {
        Profile base = readyMadeDefault(ChipModel::Mos6581);
        editChip(std::get<ReSidFpSettings>(base.sound.values), ChipModel::Mos6581,
                 ReSidFpChip{.filterCurve = 0.9, .combinedWaveforms = CombinedWaveforms::Weak});
        const Profile p = withOverrides(base, R"({"engine": {"preset6581": "r4"}})", &notes);
        CHECK(notes.empty());
        const auto& fp = std::get<ReSidFpSettings>(p.sound.values);
        CHECK(fp.preset6581 == Preset6581::R4Soasc);
        CHECK(fp.mos6581 == chipPreset(Preset6581::R4Soasc)->values.residFp);
    }
}

TEST_CASE("profiles file: the preferred clock")
{
    ProfileSet set;
    set.setPreferredClock(ClockMode::Ntsc);
    ProfilesRead read;
    REQUIRE(parseProfiles(serializeProfiles(set), read));
    CHECK(read.profiles.defaults().clock == ClockMode::Ntsc);
    REQUIRE(parseProfiles(R"({"schema": 2, "defaults": {"clock": "drean"}})", read));
    CHECK(read.profiles.defaults().clock == ClockMode::Pal);
    CHECK_FALSE(read.notes.empty());
}

} // namespace flipsid
