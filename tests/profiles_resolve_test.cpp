// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/profiles: which profile and clock a tune plays with (DESIGN §4.2).

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>
#include <flipsid/profiles/resolve.h>

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace flipsid {
namespace {

// Two user profiles, the 8580 one the default for 8580 tunes.
struct Fixture {
    ProfileSet set;
    std::string mine6581;
    std::string mine8580;

    Fixture()
    {
        Profile p6581;
        p6581.name = "Mine 6581";
        p6581.engine.engine = Engine::ReSid;
        mine6581 = set.add(p6581);
        Profile p8580;
        p8580.name = "Mine 8580";
        p8580.model = ChipModel::Mos8580;
        p8580.engine.filter8580Curve = 0.7;
        mine8580 = set.add(p8580);
        set.setDefault(ChipModel::Mos8580, mine8580);
    }
};

ResolvedProfile resolve(const ProfileSet& set, ChipModel chip, ClockMode clock = ClockMode::Auto)
{
    ResolveRequest request;
    request.header = {chip, clock};
    return resolveProfile(set, request);
}

} // namespace

TEST_CASE("resolve: the header's chip picks that chip's default, which decides the chip")
{
    Fixture f;
    const ResolvedProfile r6581 = resolve(f.set, ChipModel::Mos6581);
    CHECK(r6581.profile.id == builtIn6581Id);
    CHECK(r6581.source == ProfileSource::TuneChip);
    CHECK(r6581.engine.chip == ChipModel::Mos6581);

    const ResolvedProfile r8580 = resolve(f.set, ChipModel::Mos8580);
    CHECK(r8580.profile.id == f.mine8580);
    CHECK(r8580.source == ProfileSource::TuneChip);
    CHECK(r8580.engine.chip == ChipModel::Mos8580);
    CHECK(r8580.engine.filter8580Curve == 0.7);
    CHECK_FALSE(r8580.overridden);
}

TEST_CASE("resolve: an unknown or either chip gets the global default")
{
    Fixture f;
    ResolvedProfile r = resolve(f.set, ChipModel::Auto);
    CHECK(r.profile.id == builtIn6581Id);
    CHECK(r.source == ProfileSource::UnknownChip);
    f.set.setUnknownDefault(ChipModel::Mos8580);
    r = resolve(f.set, ChipModel::Auto);
    CHECK(r.profile.id == f.mine8580);
    CHECK(r.engine.chip == ChipModel::Mos8580);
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
    SUBCASE("the profile's, when it forces one")
    {
        Profile ntsc = *f.set.find(f.mine6581);
        ntsc.engine.clock = ClockMode::Ntsc;
        f.set.update(ntsc);
        const ResolvedProfile r = resolve(f.set, ChipModel::Mos6581, ClockMode::Pal);
        CHECK(r.profile.id == builtIn6581Id); // not the default: still the built-in
        ResolveRequest request;
        request.header = {ChipModel::Mos6581, ClockMode::Pal};
        const ProfileChoice choice{f.mine6581, ""};
        request.tune = &choice;
        const ResolvedProfile forced = resolveProfile(f.set, request);
        CHECK(forced.clock == ClockMode::Ntsc);
        CHECK(forced.clockSource == ClockSource::Profile);
        CHECK(forced.engine.clock == ClockMode::Ntsc);
    }
}

TEST_CASE("resolve: the more specific choice wins, and a missing profile is passed over")
{
    Fixture f;
    const ProfileChoice entry{f.mine8580, ""};
    const ProfileChoice subtune{f.mine6581, ""};
    const ProfileChoice tune{std::string(builtIn8580Id), ""};
    const ProfileChoice missing{"gone", ""};

    ResolveRequest request;
    request.header.chip = ChipModel::Mos6581;
    request.tune = &tune;
    CHECK(resolveProfile(f.set, request).profile.id == builtIn8580Id);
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
    CHECK(resolveProfile(f.set, request).profile.id == builtIn8580Id);
    request.tune = &missing;
    CHECK(resolveProfile(f.set, request).source == ProfileSource::TuneChip);
}

TEST_CASE("resolve: overrides on top of a profile")
{
    Fixture f;
    // "Default 6581, but NTSC and on an 8580": a PAL tune played wrong on purpose.
    const ProfileChoice entry{std::string(builtIn6581Id),
                              R"({"model": "8580", "engine": {"clock": "ntsc"}, "gainDb": -3})"};
    ResolveRequest request;
    request.header = {ChipModel::Mos6581, ClockMode::Pal};
    request.playlistEntry = &entry;
    const ResolvedProfile r = resolveProfile(f.set, request);
    CHECK(r.overridden);
    CHECK(r.profile.id == builtIn6581Id);
    CHECK(r.profile.name == "Default 6581");
    CHECK(r.profile.model == ChipModel::Mos8580);
    CHECK(r.engine.chip == ChipModel::Mos8580);
    CHECK(r.clock == ClockMode::Ntsc);
    CHECK(r.clockSource == ClockSource::Profile);
    CHECK(r.profile.gainDb == -3.0);
    CHECK(r.notes.empty());
    // The rest is the profile's.
    CHECK(r.engine.engine == Engine::ReSidFp);
    CHECK(r.engine.filter6581Curve == EngineSettings{}.filter6581Curve);
}

TEST_CASE("resolve: overrides that can't be used are noted and skipped")
{
    const Profile base = builtInProfile(ChipModel::Mos6581);
    std::vector<std::string> notes;
    CHECK(withOverrides(base, "not json", &notes) == base);
    CHECK_FALSE(notes.empty());

    notes.clear();
    const Profile changed =
        withOverrides(base, R"({"id": "other", "engine": {"clock": "secam", "filter": false}})",
                      &notes);
    CHECK(changed.id == base.id); // an override can't make it another profile
    CHECK(changed.engine.clock == ClockMode::Auto);
    CHECK_FALSE(changed.engine.filter);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].starts_with("overrides.engine.clock"));

    // Unknown members are kept, as a newer version's settings.
    const Profile extra = withOverrides(base, R"({"ciaModel": "8521"})");
    CHECK(extra.extra == R"({"ciaModel":"8521"})");
    CHECK(profileHash(extra) != profileHash(base));
}

TEST_CASE("resolve: a preset named in the overrides brings its values")
{
    Profile base = builtInProfile(ChipModel::Mos6581);
    applyLankilaPreset(base.engine, ChipModel::Mos6581,
                       *lankilaPresetFromKey(ChipModel::Mos6581, "trurl-6581r4ar-3789"));
    editChipValues(base.engine, ChipModel::Mos6581,
                   {.filterCurve = 0.9,
                    .combinedWaveforms = CombinedWaveforms::Weak,
                    .residBias = 300.0});
    const LankilaPreset grue = *lankilaPresetFromKey(ChipModel::Mos6581, "grue-6581r4ar-3488");
    const Lankila6581& grueValues = lankilaPreset6581(grue)->values;
    std::vector<std::string> notes;

    SUBCASE("Lankila's")
    {
        const Profile p = withOverrides(
            base, R"({"engine": {"lankilaPreset6581": "grue-6581r4ar-3488"}})", &notes);
        CHECK(notes.empty());
        CHECK(p.engine.lankilaPreset6581 == grue);
        CHECK(p.engine.lankila6581 == grueValues);
        CHECK(p.engine.filter6581Curve == 0.9); // another engine's values stay
    }
    SUBCASE("Lankila's, with a value beside it")
    {
        const Profile p = withOverrides(
            base,
            R"({"engine": {"lankilaPreset6581": "grue-6581r4ar-3488", "lankila6581": {"offset": 2e8}}})",
            &notes);
        Lankila6581 expected = grueValues;
        expected.offset = 2e8;
        CHECK(p.engine.lankila6581 == expected);
        CHECK(p.engine.lankilaPreset6581 == LankilaPreset::Custom);
    }
    SUBCASE("reSIDfp's and reSID's")
    {
        const Profile p = withOverrides(base, R"({"engine": {"preset6581": "r4"}})", &notes);
        CHECK(notes.empty());
        CHECK(p.engine.preset6581 == Preset6581::R4Soasc);
        CHECK(chipValues(p.engine, ChipModel::Mos6581) == chipPreset(Preset6581::R4Soasc)->values);
        CHECK(p.engine.lankila6581 == base.engine.lankila6581);
    }
}

TEST_CASE("profiles file: the preferred clock")
{
    ProfileSet set;
    set.setPreferredClock(ClockMode::Ntsc);
    ProfilesRead read;
    REQUIRE(parseProfiles(serializeProfiles(set), read));
    CHECK(read.profiles.defaults().clock == ClockMode::Ntsc);
    REQUIRE(parseProfiles(R"({"schema": 1, "defaults": {"clock": "drean"}})", read));
    CHECK(read.profiles.defaults().clock == ClockMode::Pal);
    CHECK_FALSE(read.notes.empty());
}

} // namespace flipsid
