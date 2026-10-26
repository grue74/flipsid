// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/playlist: what the user chose for tunes everywhere (tune_overrides.h, #158).

#include <flipsid/playlist/tune_overrides.h>

#include "fixtures/temp_dir.h"

#include <doctest/doctest.h>

#include <map>
#include <string>
#include <vector>

namespace flipsid {
namespace {

library::Md5 md5(char digit)
{
    return *library::Md5::fromHex(std::string(32, digit));
}

TEST_CASE("tune overrides: set, find, and nothing chosen is no override")
{
    TuneOverrides overrides;
    CHECK(overrides.find(md5('a')) == nullptr);
    overrides.set(md5('a'), TuneOverride{8580, "", "/A.sid", ""});
    overrides.set(md5('b'), TuneOverride{0, "9f1c", "", ""});
    REQUIRE(overrides.find(md5('a')) != nullptr);
    CHECK(overrides.find(md5('a'))->chip == 8580);
    CHECK(overrides.find(md5('b'))->profile == "9f1c");
    CHECK(overrides.tunes().size() == 2);
    // Both taken back: the tune is gone from the list.
    overrides.set(md5('a'), TuneOverride{0, "", "/A.sid", ""});
    CHECK(overrides.find(md5('a')) == nullptr);
    CHECK(overrides.tunes().size() == 1);
}

TEST_CASE("tune overrides: a choice that changes nothing isn't one")
{
    library::LibraryTune tune;
    tune.hasHeader = true;
    tune.sidModels = 1u << static_cast<unsigned>(library::SidModel::Mos6581);
    CHECK(headerChip(tune) == 6581);
    tune.sidModels = 1u << static_cast<unsigned>(library::SidModel::Mos8580);
    CHECK(headerChip(tune) == 8580);
    // Either, unknown, or SIDs that differ: any chip is a choice.
    tune.sidModels = 1u << static_cast<unsigned>(library::SidModel::Both);
    CHECK(headerChip(tune) == 0);
    tune.sidModels = (1u << static_cast<unsigned>(library::SidModel::Mos6581)) |
                     (1u << static_cast<unsigned>(library::SidModel::Mos8580));
    CHECK(headerChip(tune) == 0);
    tune.hasHeader = false;
    CHECK(headerChip(tune) == 0);

    CHECK(chipOverride(6581, 6581) == 0);
    CHECK(chipOverride(8580, 6581) == 8580);
    CHECK(chipOverride(8580, 0) == 8580);
    // An entry is measured against the tune's chip everywhere, then the header's.
    const TuneOverride as8580{8580, "", "", ""};
    const TuneOverride withProfile{0, "9f1c", "", ""};
    CHECK(entryBaseChip(6581, nullptr) == 6581);
    CHECK(entryBaseChip(6581, &as8580) == 8580);
    CHECK(entryBaseChip(6581, &withProfile) == 0);
}

TEST_CASE("overrides.json: round trip, read forgivingly")
{
    TuneOverrides overrides;
    overrides.set(md5('a'), TuneOverride{8580, "", "/MUSICIANS/H/Hubbard_Rob/Commando.sid", ""});
    overrides.set(md5('b'), TuneOverride{6581, "9f1c", "", ""});
    const std::string text = serializeTuneOverrides(overrides);
    CHECK(text.find("\"schema\": 1") != std::string::npos);
    CHECK(text.find("\"chip\": \"8580\"") != std::string::npos);
    TuneOverrides back;
    std::vector<std::string> notes;
    REQUIRE(parseTuneOverrides(text, back, notes));
    CHECK(notes.empty());
    CHECK(back == overrides);

    const std::string file = R"({"schema": 4, "note": "mine", "tunes": [
        {"md5": "cccccccccccccccccccccccccccccccc", "chip": "8580", "clock": "ntsc"},
        {"md5": "x", "chip": "8580"},
        {"md5": "dddddddddddddddddddddddddddddddd", "chip": "6582"},
        {"md5": "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", "profile": "9f1c"},
        7]})";
    TuneOverrides read;
    notes.clear();
    REQUIRE(parseTuneOverrides(file, read, notes));
    // The one without an MD5 and the one with no chip left aren't there.
    CHECK(read.tunes().size() == 2);
    REQUIRE(read.find(md5('c')) != nullptr);
    CHECK(read.find(md5('c'))->extra == R"({"clock":"ntsc"})");
    CHECK(read.find(md5('d')) == nullptr);
    CHECK(notes.size() >= 4); // the newer schema, the MD5, the chip, the 7
    // What this version doesn't know is written back.
    const std::string saved = serializeTuneOverrides(read, file);
    CHECK(saved.find("\"schema\": 4") != std::string::npos);
    CHECK(saved.find("\"note\": \"mine\"") != std::string::npos);
    CHECK(saved.find("\"clock\": \"ntsc\"") != std::string::npos);

    TuneOverrides none;
    CHECK_FALSE(parseTuneOverrides("[]", none, notes));
    CHECK_FALSE(parseTuneOverrides("not json", none, notes));
}

TEST_CASE("overrides.json: the SIDs a tune plays on, whole and per subtune (#315)")
{
    TuneOverrides overrides;
    TuneOverride commando;
    commando.sids = {"51d00001"};
    commando.subtuneSids[3] = {"51d00004", "51d00001"};
    CHECK(commando.any());
    overrides.set(md5('a'), commando);
    const std::string text = serializeTuneOverrides(overrides);
    CHECK(text.find("\"sids\"") != std::string::npos);
    CHECK(text.find("\"subtuneSids\"") != std::string::npos);
    TuneOverrides back;
    std::vector<std::string> notes;
    REQUIRE(parseTuneOverrides(text, back, notes));
    CHECK(notes.empty());
    CHECK(back == overrides);
    REQUIRE(back.find(md5('a')) != nullptr);
    CHECK(back.find(md5('a'))->extra.empty());

    const TuneOverride& read = *back.find(md5('a'));
    REQUIRE(read.sidsFor(3) != nullptr);
    CHECK(*read.sidsFor(3) == std::vector<std::string>{"51d00004", "51d00001"});
    REQUIRE(read.sidsFor(1) != nullptr);
    CHECK(*read.sidsFor(1) == std::vector<std::string>{"51d00001"});
    CHECK(TuneOverride{}.sidsFor(1) == nullptr);

    TuneOverrides bad;
    notes.clear();
    REQUIRE(parseTuneOverrides(R"({"schema": 1, "tunes": [{"md5": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        "sids": ["x", 7], "subtuneSids": {"0": ["y"], "two": ["y"], "2": ["z"]}}]})", bad, notes));
    REQUIRE(bad.find(md5('b')) != nullptr);
    CHECK(bad.find(md5('b'))->sids == std::vector<std::string>{"x"});
    CHECK(bad.find(md5('b'))->subtuneSids
          == std::map<std::uint32_t, std::vector<std::string>>{{2, {"z"}}});
    CHECK(notes.size() == 3);
}

TEST_CASE("overrides.json: the store saves and loads")
{
    const test::TempDir dir{"flipsid-overrides"};
    TuneOverridesStore store(dir.path() / "overrides.json");
    std::vector<std::string> notes;
    TuneOverridesStore::Status status{};
    CHECK(store.load(notes, &status).tunes().empty());
    CHECK(status == TuneOverridesStore::Status::Missing);

    TuneOverrides overrides;
    overrides.set(md5('a'), TuneOverride{8580, "", "/A.sid", ""});
    std::string error;
    REQUIRE(store.save(overrides, error));
    TuneOverridesStore again(dir.path() / "overrides.json");
    CHECK(again.load(notes, &status) == overrides);
    CHECK(status == TuneOverridesStore::Status::Loaded);
}

} // namespace
} // namespace flipsid
