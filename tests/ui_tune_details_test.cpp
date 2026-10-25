// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the Tune info panel shows (ui/tune_details.h), made from a small hand-made
// collection: the header's fields, where the tune is, its song lengths and where they come
// from, STIL and BUGlist; for a folder; for a playing file the index doesn't have; and
// with Songlengths.md5 alone.

#include "fixtures/fake_library.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/ui/tune_details.h>

#include <flipsid/ui/search_format.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

using test::FakeCollection;

// "label" -> "value" for a group of rows.
std::map<std::string, std::string> rowMap(const std::vector<DetailRow>& rows)
{
    std::map<std::string, std::string> map;
    for (const DetailRow& row : rows) {
        map[row.label] = row.value;
    }
    return map;
}

const DetailRow& rowNamed(const std::vector<DetailRow>& rows, std::string_view label)
{
    for (const DetailRow& row : rows) {
        if (row.label == label) {
            return row;
        }
    }
    FAIL("no row " << label);
    return rows.front();
}

// A path as the File row writes it: with the system's separators.
std::string native(std::string path)
{
#ifdef _WIN32
    std::ranges::replace(path, '/', '\\');
#endif
    return path;
}

constexpr std::uint32_t defaultLength = 180'000;

// STIL.txt for the fake collection with a composer's folder entry and subtune blocks.
constexpr const char* stilWithFolder =
    "/MUSICIANS/H/Hubbard_Rob/\r\n"
    "COMMENT: (RH) marks Rob's own words.\r\n"
    "\r\n"
    "/MUSICIANS/H/Hubbard_Rob/Commando.sid\r\n"
    "COMMENT: The high score music is in subtune 3.\r\n"
    "\r\n"
    "/MUSICIANS/H/Hubbard_Rob/Delta.sid\r\n"
    "(#2)\r\n"
    "   NAME: In-game\r\n"
    "COMMENT: (RH) Written in a night,\r\n"
    "         and it shows.\r\n";

TEST_CASE("tune details: formatting")
{
    CHECK(formatSongLength(235'594) == "3:55.594");
    CHECK(formatSongLength(61'288) == "1:01.288");
    CHECK(formatSongLength(3'500) == "0:03.5");
    CHECK(formatSongLength(100) == "0:00.1");
    CHECK(formatSongLength(65'000) == "1:05");
    // A playlist entry's own length (#320), and what it replaces.
    CHECK(lengthOverrideNote(83'500, std::nullopt, 185'000, 180'000) ==
          "This playlist: 1:23.5\nSonglengths: 3:05");
    CHECK(lengthOverrideNote(83'000, std::nullopt, std::nullopt, 180'000) ==
          "This playlist: 1:23\nSonglengths: unknown (the default is 3:00)");
    // The user's for the tune everywhere (#143), alone and under an entry's.
    CHECK(lengthOverrideNote(std::nullopt, 120'000, 185'000, 180'000) == "Everywhere: 2:00\nSonglengths: 3:05");
    CHECK(lengthOverrideNote(83'000, 120'000, 185'000, 180'000) ==
          "This playlist: 1:23\nEverywhere: 2:00\nSonglengths: 3:05");

    // What the user chose a tune to play with (#158): the entry's before the tune's, a
    // profile before a chip.
    const ProfileSet profiles;
    const Profile& warm = profiles.defaultFor(ChipModel::Mos8580);
    PlaylistEntry entry;
    TuneOverride everywhere;
    CHECK_FALSE(soundOverrideText(&entry, &everywhere, &profiles, "6581").has_value());
    CHECK_FALSE(soundOverrideText(nullptr, nullptr, nullptr, "6581").has_value());
    everywhere.chip = 8580;
    auto text = soundOverrideText(&entry, &everywhere, &profiles, "6581");
    REQUIRE(text);
    CHECK(text->chip == "8580");
    CHECK(text->note == "Everywhere: 8580\nThe tune: 6581");
    entry.chip = 6581;
    text = soundOverrideText(&entry, &everywhere, &profiles, "");
    REQUIRE(text);
    CHECK(text->note == "This playlist: 6581\nEverywhere: 8580\nThe tune: doesn't say");
    entry.profile = warm.id;
    text = soundOverrideText(&entry, &everywhere, &profiles, "6581");
    REQUIRE(text);
    CHECK(text->chip == "8580");
    CHECK(text->note == "This playlist: \"" + warm.name + "\" (8580)\nEverywhere: 8580\nThe tune: 6581");
    // A profile that's gone is passed over: the chip beside it, as the player does.
    entry.profile = "gone";
    text = soundOverrideText(&entry, &everywhere, &profiles, "6581");
    REQUIRE(text);
    CHECK(text->note == "This playlist: 6581\nEverywhere: 8580\nThe tune: 6581");
    everywhere.chip = 0;
    text = soundOverrideText(&entry, &everywhere, &profiles, "6581");
    REQUIRE(text);
    CHECK(text->note == "This playlist: 6581\nThe tune: 6581");
    everywhere.chip = 8580;

    // Tune Info's rows (#321): everywhere first, then the playlist it plays from.
    CHECK(overrideRows(nullptr, nullptr, &profiles, "6581", nullptr, {}, 180'000).global.empty());
    CHECK(overrideRows(nullptr, nullptr, &profiles, "6581", nullptr, {}, 180'000).playlist.empty());
    const std::vector<std::uint32_t> hvscLengths = {60'000, 185'000, library::SongLengths::unknownLength};
    entry.profile = warm.id;
    entry.chip = 0;
    entry.subtune = 2;
    entry.lengthMs = 83'500;
    const OverrideRows rows = overrideRows(&everywhere, &entry, &profiles, "6581", nullptr, hvscLengths, 180'000);
    REQUIRE(rows.global.size() == 1);
    CHECK(rows.global[0].label == "Chip");
    CHECK(rows.global[0].value == "8580 everywhere; the tune says 6581");
    REQUIRE(rows.playlist.size() == 2);
    CHECK(rows.playlist[0].label == "Profile");
    CHECK(rows.playlist[0].value == "\"" + warm.name + "\" in this playlist");
    CHECK(rows.playlist[1].label == "Length");
    CHECK(rows.playlist[1].value == "1:23.5 in this playlist; 3:05 from Songlengths");
    entry.profile = "gone";
    CHECK(overrideRows(nullptr, &entry, &profiles, "", nullptr, {}, 180'000).playlist[0].value ==
          "one that's gone (gone) in this playlist: not used");

    // The user's lengths everywhere (#143): a row a subtune, and what the entry's replaces.
    const library::UserSongLengths::Tune mine{{0, 120'000, 45'000}, ""};
    entry.profile.clear();
    const OverrideRows lengths = overrideRows(nullptr, &entry, &profiles, "6581", &mine, hvscLengths, 180'000);
    REQUIRE(lengths.global.size() == 2);
    CHECK(lengths.global[0].value == "subtune 2: 2:00 everywhere; 3:05 from Songlengths");
    CHECK(lengths.global[1].value ==
          "subtune 3: 0:45 everywhere; Songlengths doesn't know it (the default is 3:00)");
    REQUIRE(lengths.playlist.size() == 1);
    CHECK(lengths.playlist[0].value == "1:23.5 in this playlist; 2:00 everywhere");
    CHECK(formatSongLength(4'503'000) == "75:03");
    CHECK(hexAddress(0xD400) == "$D400");
    CHECK(hexAddress(0x0801) == "$0801");

    library::TuneInfo info;
    info.version = 2;
    info.songs = 1;
    CHECK(speedRuns(info) == "VBI");
    info.songs = 3;
    info.speed = 0b111;
    CHECK(speedRuns(info) == "CIA");
    info.songs = 5;
    info.speed = 0b00100; // song 3
    CHECK(speedRuns(info) == "1\xE2\x80\x93" "2 VBI \xC2\xB7 3 CIA \xC2\xB7 4\xE2\x80\x93" "5 VBI");
}

TEST_CASE("tune details: a tune in the collection")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    const auto details = [&](std::string_view path) {
        return tuneDetails(*index, test::tuneAt(*index, path), defaultLength);
    };

    const TuneDetails commando = details("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK_FALSE(commando.empty);
    CHECK_FALSE(commando.folder);
    CHECK(commando.tune == test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    CHECK(commando.title == "Commando");
    CHECK(commando.author == "Rob Hubbard");
    CHECK(commando.released == "1985 Elite");
    const auto header = rowMap(commando.header);
    CHECK(header.at("Format") == "PSID v2");
    CHECK(header.at("Load") == "$1000\xE2\x80\x93$1003");
    CHECK(header.at("Init") == "$1000");
    CHECK(header.at("Play") == "$1003");
    CHECK(header.at("Data") == "4 bytes");
    CHECK(header.at("Subtunes") == "3, starting with 1");
    CHECK(header.at("Speed") == "VBI");
    CHECK(header.at("Clock") == "PAL");
    CHECK(header.at("Chip") == "6581");
    CHECK_FALSE(header.contains("SIDs at"));
    CHECK_FALSE(header.contains("BASIC"));
    CHECK(rowNamed(commando.header, "Load").mono);

    const auto library = rowMap(commando.library);
    CHECK(library.at("HVSC path") == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(library.at("MD5") == FakeCollection::md5Of(collection.tunes()[0]).hex());
    CHECK(library.at("File").ends_with("Commando.sid"));
    CHECK(rowNamed(commando.library, "MD5").copyable);
    // The file on disk: its folder and Copy Path; the HVSC path isn't one.
    CHECK(rowNamed(commando.library, "File").file);
    CHECK_FALSE(rowNamed(commando.library, "HVSC path").file);

    REQUIRE(commando.lengths.size() == 3);
    CHECK(commando.lengths[0].length == "3:55.594");
    CHECK(commando.lengths[0].known);
    CHECK(commando.lengths[0].start);
    CHECK(commando.lengths[0].speed == "VBI");
    CHECK(commando.lengths[2].length == "0:06");
    CHECK_FALSE(commando.lengths[2].start);
    CHECK(commando.lengthsNote == "From HVSC's Songlengths.md5.");

    REQUIRE(commando.stil.size() == 1);
    CHECK(commando.stil[0].heading.empty());
    REQUIRE(commando.stil[0].lines.size() == 1);
    CHECK(commando.stil[0].lines[0].label == "Comment");
    CHECK(commando.stil[0].lines[0].text == "The high score music is in subtune 3.");
    CHECK(commando.bugs.empty());

    // A cover in STIL, and a bug in BUGlist.
    const TuneDetails wizball = details("/MUSICIANS/G/Galway_Martin/Wizball.sid");
    REQUIRE(wizball.stil.size() == 1);
    REQUIRE(wizball.stil[0].lines.size() == 2);
    CHECK(wizball.stil[0].lines[0].label == "Title");
    CHECK(wizball.stil[0].lines[1].label == "Artist");
    CHECK(wizball.stil[0].lines[1].text == "Franz Liszt");
    CHECK(wizball.bugs == std::vector<std::string>{"Falls out of sync after a while (reported by Tester)"});

    // Speeds that differ, and an 8580.
    const auto delta = rowMap(details("/MUSICIANS/H/Hubbard_Rob/Delta.sid").header);
    CHECK(delta.at("Speed") == "1 VBI \xC2\xB7 2 CIA");
    CHECK(delta.at("Chip") == "8580");

    // An RSID: no play routine to call, and it times itself.
    const auto ace = rowMap(details("/GAMES/A-F/Ace.sid").header);
    CHECK(ace.at("Format") == "RSID v2");
    CHECK(ace.at("Play").starts_with("none"));
    CHECK(ace.at("Speed") == "set by the tune (RSID)");
    CHECK(ace.at("Clock") == "NTSC");

    // Two SIDs.
    const auto stereo = rowMap(details("/DEMOS/0-9/2SID_Demo.sid").header);
    CHECK(stereo.at("Format") == "PSID v3");
    CHECK(stereo.at("Chips") == "8580 + 8580");
    CHECK(stereo.at("SIDs at") == "$D400, $D420");

    // Not in Songlengths.md5: the default length, and the note says so.
    const TuneDetails own = details("/my tunes/Filter Copy.sid");
    REQUIRE(own.lengths.size() == 1);
    CHECK_FALSE(own.lengths[0].known);
    CHECK(own.lengths[0].length == "3:00");
    CHECK(own.lengthsNote.find("doesn't have this tune") != std::string::npos);

    CHECK(tuneDetails(*index, static_cast<std::uint32_t>(index->size()), defaultLength).empty);
}

TEST_CASE("tune details: STIL's subtune blocks and the composer's folder")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection, test::FakeLibraryOptions::withStil(stilWithFolder));

    const TuneDetails delta =
        tuneDetails(*index, test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Delta.sid"), defaultLength);
    REQUIRE(delta.stil.size() == 1);
    CHECK(delta.stil[0].heading == "Subtune 2");
    REQUIRE(delta.stil[0].lines.size() == 2);
    CHECK(delta.stil[0].lines[0].label == "Name");
    CHECK(delta.stil[0].lines[0].text == "In-game");
    CHECK(delta.stil[0].lines[1].text == "(RH) Written in a night, and it shows.");
    CHECK(delta.folderStilPath == "/MUSICIANS/H/Hubbard_Rob/");
    REQUIRE(delta.folderStil.size() == 1);
    CHECK(delta.folderStil[0].lines[0].text == "(RH) marks Rob's own words.");

    const TuneDetails folder =
        folderDetails(*index, test::folderAt(*index, "/MUSICIANS/H/Hubbard_Rob/"));
    CHECK(folder.folder);
    CHECK(folder.title == "Hubbard_Rob");
    CHECK(rowMap(folder.header).at("Tunes") == "2");
    CHECK(rowMap(folder.library).at("HVSC path") == "/MUSICIANS/H/Hubbard_Rob/");
    REQUIRE(folder.stil.size() == 1);
    CHECK(folder.stil[0].lines[0].text == "(RH) marks Rob's own words.");
    CHECK(folder.lengths.empty());

    const TuneDetails musicians = folderDetails(*index, test::folderAt(*index, "/MUSICIANS/"));
    CHECK(rowMap(musicians.header).at("Tunes") == "3");
    CHECK(rowMap(musicians.header).at("Folders") == "2");
    CHECK(musicians.stil.empty());
    CHECK(folderDetails(*index, 0).title == "The whole collection");
}

TEST_CASE("tune details: a playing file the index doesn't have")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);

    // A copy of Commando somewhere else: Songlengths.md5 knows it by its MD5.
    TuneInfo playing;
    playing.path = "/somewhere/else/Commando copy.sid";
    playing.title = "Commando";
    playing.author = "Rob Hubbard";
    playing.format = "PlaySID one-file format (PSID)";
    playing.formatVersion = 2;
    playing.md5 = FakeCollection::md5Of(collection.tunes()[0]).hex();
    playing.subtunes = 3;
    playing.startSubtune = 1;
    playing.sidCount = 1;
    playing.chips[0] = TuneInfo::Chip::Mos6581;
    playing.clock = TuneInfo::Clock::Pal;
    playing.loadAddress = 0x1000;
    playing.initAddress = 0x1000;
    playing.playAddress = 0x1003;
    playing.dataSize = 4;

    const TuneDetails details = playingDetails(playing, index.get(), defaultLength);
    CHECK(details.tune == TuneDetails::noTune);
    const auto header = rowMap(details.header);
    CHECK(header.at("Format") == "PSID v2");
    CHECK(header.at("Load") == "$1000\xE2\x80\x93$1003");
    CHECK(header.at("Chip") == "6581");
    const auto library = rowMap(details.library);
    CHECK(library.at("HVSC path") == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(library.at("File") == native("/somewhere/else/Commando copy.sid"));
    CHECK(rowNamed(details.library, "File").file);
    REQUIRE(details.lengths.size() == 3);
    CHECK(details.lengths[1].length == "1:01.288");
    CHECK(details.lengths[1].known);
    REQUIRE(details.stil.size() == 1);

    // Before the library is loaded: the header, and the default lengths.
    const TuneDetails alone = playingDetails(playing, nullptr, defaultLength);
    CHECK_FALSE(rowMap(alone.library).contains("HVSC path"));
    REQUIRE(alone.lengths.size() == 3);
    CHECK_FALSE(alone.lengths[0].known);
    CHECK(alone.lengthsNote.starts_with("No Songlengths.md5"));
    CHECK(alone.stil.empty());

    // No title: the file name.
    playing.title.clear();
    CHECK(playingDetails(playing, nullptr, defaultLength).title == "Commando copy.sid");
}

TEST_CASE("tune details: from Songlengths.md5 alone")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection, test::FakeLibraryOptions::songLengthsOnly());
    const std::uint32_t commando = test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    const TuneDetails details = tuneDetails(*index, commando, defaultLength);
    CHECK(details.title == "Commando"); // as Search and the Browser name it
    const auto header = rowMap(details.header);
    CHECK(header.at("Header").starts_with("not read"));
    CHECK(header.at("Subtunes") == "3, starting with 1");
    CHECK_FALSE(rowMap(details.library).contains("File"));
    REQUIRE(details.lengths.size() == 3);
    CHECK(details.lengths[0].speed.empty());
    CHECK(details.stil.size() == 1);

    // Playing a copy of it from elsewhere: the player's header fills in what the index
    // lacks, and the index still gives the HVSC path, lengths and STIL.
    TuneInfo playing;
    playing.path = "/elsewhere/Commando.sid";
    playing.title = "Commando";
    playing.author = "Rob Hubbard";
    playing.released = "1985 Elite";
    playing.format = "PlaySID one-file format (PSID)";
    playing.formatVersion = 2;
    playing.md5 = FakeCollection::md5Of(collection.tunes()[0]).hex();
    playing.subtunes = 3;
    playing.startSubtune = 1;
    playing.sidCount = 1;
    playing.chips[0] = TuneInfo::Chip::Mos6581;
    playing.clock = TuneInfo::Clock::Pal;
    playing.loadAddress = 0x1000;
    playing.dataSize = 4;
    const TuneDetails merged = tuneDetails(*index, commando, defaultLength, &playing);
    CHECK(merged.tune == commando);
    CHECK(merged.title == "Commando");
    CHECK(merged.author == "Rob Hubbard");
    CHECK(merged.released == "1985 Elite");
    const auto mergedHeader = rowMap(merged.header);
    CHECK_FALSE(mergedHeader.contains("Header"));
    CHECK(mergedHeader.at("Format") == "PSID v2");
    CHECK(mergedHeader.at("Chip") == "6581");
    const auto library = rowMap(merged.library);
    CHECK(library.at("HVSC path") == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(library.at("File") == native("/elsewhere/Commando.sid"));
    CHECK(rowNamed(merged.library, "File").file);
    REQUIRE(merged.lengths.size() == 3);
    CHECK(merged.lengths[0].known);
    CHECK(merged.stil.size() == 1);
}

TEST_CASE("tune details: the Liked Songs folder")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    LikedSongs liked;
    const TuneDetails empty = likedSongsDetails(index.get(), liked);
    CHECK(empty.folder);
    CHECK(empty.title == "Liked Songs");
    CHECK(rowMap(empty.header).at("Songs") == "0");
    CHECK(rowMap(empty.header).count("Length") == 0);

    const library::LibraryTune& commando =
        index->tune(test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    for (const std::uint32_t subtune : {1u, 2u}) {
        LikedSong song;
        song.md5 = commando.md5;
        song.subtune = subtune;
        song.likedAt = subtune == 1 ? 1'700'000'000 : 1'760'000'000;
        liked.like(song);
    }
    LikedSong gone;
    gone.md5 = *library::Md5::fromHex(std::string(32, 'e'));
    gone.likedAt = 1'770'000'000;
    liked.like(gone);
    const auto rows = rowMap(likedSongsDetails(index.get(), liked).header);
    CHECK(rows.at("Songs") == "3");
    CHECK(rows.at("Tunes") == "2");
    CHECK(rows.at("Not in the collection") == "1");
    CHECK(rows.at("Length").find("1 of unknown length") != std::string::npos);
    // Newest first in the list: the last liked is the one outside the collection.
    CHECK(rows.at("Last liked") == "2026-02-02");
    CHECK(rows.at("First liked") == "2023-11-14");
}

TEST_CASE("tune details: a file the index doesn't have, from its own header (#351)")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    test::TempDir elsewhere{"flipsid-details"};
    const std::filesystem::path file = elsewhere.path() / "Outside.sid";
    test::TuneSpec spec;
    spec.title = "Outside";
    spec.author = "Somebody";
    spec.released = "2026 Nobody";
    spec.songs = 4;
    spec.startSong = 3;
    spec.dataByte = 99;
    const std::vector<std::uint8_t> bytes = test::makeTuneFile(spec);
    test::writeBytes(file, bytes);
    const library::Md5 md5 = library::hvscMd5(bytes);
    const std::string utf8 = fileio::utf8FromPath(file);

    const TuneDetails details = fileDetails(utf8, md5, index.get(), defaultLength);
    CHECK_FALSE(details.empty);
    CHECK(details.title == "Outside");
    CHECK(details.author == "Somebody");
    CHECK(details.released == "2026 Nobody");
    const auto header = rowMap(details.header);
    CHECK(header.at("Format").starts_with("PSID"));
    CHECK(header.contains("Load"));
    const auto library = rowMap(details.library);
    CHECK(library.at("MD5") == md5.hex());
    CHECK(library.at("File") == native(utf8));
    CHECK(library.at("Collection") == "Not in the collection");
    CHECK_FALSE(library.contains("HVSC path"));
    CHECK(details.lengths.size() == 4); // the header's subtunes, at the default length
    CHECK(details.stil.empty());
    CHECK(details.tune == TuneDetails::noTune);

    // Without a collection (or before it has loaded): the same header, and no word on
    // whether the collection has it.
    const TuneDetails alone = fileDetails(utf8, md5, nullptr, defaultLength);
    CHECK(rowMap(alone.header).at("Format").starts_with("PSID"));
    CHECK_FALSE(rowMap(alone.library).contains("Collection"));

    // A copy of a tune Songlengths.md5 knows: its HVSC path, lengths and STIL by its MD5.
    const std::filesystem::path copy = elsewhere.path() / "Commando copy.sid";
    test::writeBytes(copy, test::makeTuneFile(collection.tunes()[0]));
    const TuneDetails known = fileDetails(fileio::utf8FromPath(copy),
                                          FakeCollection::md5Of(collection.tunes()[0]),
                                          index.get(), defaultLength);
    CHECK(rowMap(known.library).at("HVSC path") == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(known.stil.size() == 1);

    // Gone, changed since it was added, or no SID: a few rows, and why.
    std::filesystem::remove(file);
    const TuneDetails gone = fileDetails(utf8, md5, index.get(), defaultLength);
    CHECK(gone.title == "Outside.sid");
    CHECK(rowMap(gone.header).at("Header") == "The file can't be read");
    CHECK(rowMap(gone.library).at("MD5") == md5.hex());
    CHECK(gone.lengths.empty()); // no header to count subtunes, and no note on lengths
    CHECK(gone.lengthsNote.empty());
    // A playlist entry knows its title and author.
    const TuneDetails named = fileDetails(utf8, md5, index.get(), defaultLength, "Outside", "Somebody");
    CHECK(named.title == "Outside");
    CHECK(named.author == "Somebody");
    test::writeBytes(file, test::makeTuneFile(collection.tunes()[0]));
    CHECK(rowMap(fileDetails(utf8, md5, index.get(), defaultLength).header).at("Header") ==
          "The file has changed since it was added");
    test::writeText(file, "not a tune");
    const std::string text = "not a tune";
    CHECK(rowMap(fileDetails(utf8, library::hvscMd5(std::span(
                                         reinterpret_cast<const std::uint8_t*>(text.data()), text.size())),
                             index.get(), defaultLength)
                     .header)
              .at("Header") == "Not a SID tune");
}

} // namespace
TEST_CASE("tune details: an author field's names, for Tune Info's Search items (#378)")
{
    CHECK(authorNames("Rob Hubbard") == std::vector<std::string>{"Rob Hubbard"});
    CHECK(authorNames("Rob Hubbard & Ben Daglish") == std::vector<std::string>{"Rob Hubbard", "Ben Daglish"});
    CHECK(authorNames("K.Hatlelid, M.Sokyrka") == std::vector<std::string>{"K.Hatlelid", "M.Sokyrka"});
    CHECK(authorNames("Jori Olkkonen (Yip)") == std::vector<std::string>{"Jori Olkkonen (Yip)"});
    CHECK(authorNames("A (x, y) & B") == std::vector<std::string>{"A (x, y)", "B"});
    CHECK(authorNames("<?>").empty());
    CHECK(authorNames("").empty());
}

TEST_CASE("search format: the Year column's text, HVSC's guesses too (#375)")
{
    CHECK(yearText("1989 Magic Bytes") == "1989");
    CHECK(yearText("1987-88 Firebird") == "1987");
    CHECK(yearText("198? Unknown") == "198?");
    CHECK(yearText("19??") == "19??");
    CHECK(yearText("<?>").empty());
    CHECK(yearText("19871").empty());
    CHECK(yearText("").empty());
}

TEST_CASE("search format: the Size column's text (#389)")
{
    CHECK(sizeText(3840) == "3.8 KB");
    CHECK(sizeText(63604) == "62.1 KB");
    CHECK(sizeText(20) == "0.1 KB");
    CHECK(sizeText(0).empty());
}

} // namespace flipsid::ui
