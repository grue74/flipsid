// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/playlist: the playlist, playlist.json, and the order entries play in.

#include "fixtures/temp_dir.h"

#include <flipsid/playlist/playlist.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace flipsid {
namespace {

PlaylistEntry entry(char digit, std::uint32_t subtune = 0)
{
    PlaylistEntry e;
    e.md5 = *library::Md5::fromHex(std::string(32, digit));
    e.subtune = subtune;
    e.title = std::string(1, digit);
    return e;
}

Playlist playlistOf(std::string_view digits)
{
    Playlist p;
    for (const char d : digits) {
        p.entries.push_back(entry(d));
    }
    return p;
}

std::string titles(const Playlist& p)
{
    std::string text;
    for (const PlaylistEntry& e : p.entries) {
        text += e.title;
    }
    return text;
}

bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

TEST_CASE("playlists: an export drops the local files of tunes with an HVSC path")
{
    Playlist p = playlistOf("abc");
    p.entries[0].hvscPath = "/MUSICIANS/G/Gray_Matt/Tusker.sid";
    p.entries[0].file = "C:\\Users\\grue\\C64Music\\MUSICIANS\\G\\Gray_Matt\\Tusker.sid";
    p.entries[1].file = "/Users/me/Downloads/new.sid"; // outside the collection
    p.entries[2].hvscPath = "/DEMOS/A-F/Demo.sid";
    CHECK(dropCollectionFiles(p) == 1);
    CHECK(p.entries[0].file.empty());
    CHECK(p.entries[0].hvscPath == "/MUSICIANS/G/Gray_Matt/Tusker.sid");
    CHECK(p.entries[1].file == "/Users/me/Downloads/new.sid");
    CHECK(serializePlaylist(p).find("grue") == std::string::npos);
}

TEST_CASE("playlists: where the collection was, from a file and its HVSC path (#416)")
{
    const std::string tusker = "/MUSICIANS/G/Gray_Matt/Tusker.sid";
    CHECK(collectionRootOf(tusker, "/Users/me/C64Music/MUSICIANS/G/Gray_Matt/Tusker.sid") == "/Users/me/C64Music");
    CHECK(collectionRootOf(tusker, "C:\\HVSC\\MUSICIANS\\G\\Gray_Matt\\Tusker.sid") == "C:\\HVSC");
    CHECK(collectionRootOf(tusker, "E:\\HardSID\\C64Music\\MUSICIANS/G/Gray_Matt/Tusker.sid") ==
          "E:\\HardSID\\C64Music");
    CHECK_FALSE(collectionRootOf(tusker, "/Users/me/Downloads/Tusker.sid"));
    CHECK_FALSE(collectionRootOf(tusker, tusker)); // nothing of a folder
    CHECK_FALSE(collectionRootOf("", "/Users/me/Downloads/Tusker.sid"));
    // Only a whole name matches: "XTusker.sid" isn't in Gray_Matt's folder.
    CHECK_FALSE(collectionRootOf("/Tusker.sid", "/Users/me/XTusker.sid"));
}

TEST_CASE("playlists: files follow the collection to its new folder (#416)")
{
    const std::vector<std::string> former{"/Users/someone/C64Music", "E:\\HardSID\\C64Music\\"};
    Playlist p = playlistOf("abcdef");
    p.entries[0].hvscPath = "/MUSICIANS/G/Gray_Matt/Tusker.sid";
    p.entries[0].file = "/Users/someone/C64Music/MUSICIANS/G/Gray_Matt/Tusker.sid";
    p.entries[1].file = "/Users/someone/C64Music/custom/good/Mine.sid"; // the user's own, no HVSC path
    p.entries[2].file = "/Users/someone/Downloads/new.sid";              // outside the collection
    p.entries[3].hvscPath = "/DEMOS/A-F/Demo.sid";
    p.entries[3].file = "E:\\HardSID\\C64Music\\DEMOS/A-F/Demo.sid";
    p.entries[4].file = "/home/me/Music/GAMES/A-F/Game.sid"; // in the new folder already
    p.entries[5].hvscPath = "/MUSICIANS/H/Hubbard_Rob/Commando.sid"; // no file

    CHECK(rebaseCollectionFiles(p, former, "/home/me/Music/") == 4);
    CHECK(p.entries[0].file == "/home/me/Music/MUSICIANS/G/Gray_Matt/Tusker.sid");
    CHECK(p.entries[0].hvscPath == "/MUSICIANS/G/Gray_Matt/Tusker.sid");
    CHECK(p.entries[1].file == "/home/me/Music/custom/good/Mine.sid");
    CHECK(p.entries[1].hvscPath == "/custom/good/Mine.sid");
    CHECK(p.entries[2].file == "/Users/someone/Downloads/new.sid");
    CHECK(p.entries[2].hvscPath.empty());
    CHECK(p.entries[3].file == "/home/me/Music/DEMOS/A-F/Demo.sid");
    CHECK(p.entries[4].file == "/home/me/Music/GAMES/A-F/Game.sid");
    CHECK(p.entries[4].hvscPath == "/GAMES/A-F/Game.sid");
    CHECK(p.entries[5].file.empty());
    // Done once: nothing more to do.
    CHECK(rebaseCollectionFiles(p, former, "/home/me/Music") == 0);
}

TEST_CASE("playlists: a collection moved into a Windows folder, or inside its old one (#416)")
{
    std::string hvscPath;
    std::string file = "/Users/someone/C64Music/MUSICIANS/G/Gray_Matt/Tusker.sid";
    const std::vector<std::string> mac{"/Users/someone/C64Music"};
    CHECK(rebaseCollectionFile(hvscPath, file, mac, "D:\\C64\\HVSC\\"));
    CHECK(file == "D:\\C64\\HVSC\\MUSICIANS\\G\\Gray_Matt\\Tusker.sid");
    CHECK(hvscPath == "/MUSICIANS/G/Gray_Matt/Tusker.sid");

    // The new folder inside the old one: a file in the new one stays where it is.
    std::string inside;
    file = "/data/C64Music/HVSC/MUSICIANS/A/Tune.sid";
    const std::vector<std::string> outer{"/data/C64Music"};
    CHECK(rebaseCollectionFile(inside, file, outer, "/data/C64Music/HVSC"));
    CHECK(file == "/data/C64Music/HVSC/MUSICIANS/A/Tune.sid");
    CHECK(inside == "/MUSICIANS/A/Tune.sid");

    // No folder now: nothing to move to.
    std::string none;
    file = "/Users/someone/C64Music/MUSICIANS/G/Gray_Matt/Tusker.sid";
    CHECK_FALSE(rebaseCollectionFile(none, file, mac, ""));
}

TEST_CASE("playlists: ids, the folder's files and names that don't clash")
{
    const std::string id = newPlaylistId();
    CHECK(id.size() == 8);
    CHECK(isGeneratedPlaylistId(id));
    CHECK(isPlaylistId(id));
    const std::vector<std::string> taken{id};
    CHECK(newPlaylistId(taken) != id);
    CHECK_FALSE(isGeneratedPlaylistId("Party"));
    CHECK_FALSE(isGeneratedPlaylistId("3F09A1C2"));
    // Any file name is one (#363), but a hidden one.
    CHECK(isPlaylistId("liked-songs_2"));
    CHECK(isPlaylistId("Upper and Spaces, Commas"));
    CHECK(isPlaylistId("M\xC3\xB6rk\xC3\xB6"));
    CHECK_FALSE(isPlaylistId(""));
    CHECK_FALSE(isPlaylistId(".hidden"));

    test::TempDir dir;
    CHECK(playlistIdsIn(dir / "missing").empty());
    std::filesystem::create_directories(dir / "playlists");
    for (const char* name : {"b2.json", "a1.json", "notes.txt", "Bad Name.json", "Loud.JSON", ".tmp.json"}) {
        std::ofstream(dir / "playlists" / name) << "{}";
    }
    CHECK(playlistIdsIn(dir / "playlists") == std::vector<std::string>{"Bad Name", "Loud", "a1", "b2"});

    const std::vector<std::string> names{"Playlist", "party", "Party 2"};
    CHECK(uniquePlaylistName("Chill", names) == "Chill");
    CHECK(uniquePlaylistName("", names) == "Playlist 2");
    CHECK(uniquePlaylistName("Party", names) == "Party 3");
    CHECK(uniquePlaylistName("  Chill  ", names) == "Chill"); // no spaces at the ends
    CHECK(uniquePlaylistName("   ", names) == "Playlist 2");
}

TEST_CASE("playlists: a file named after its playlist, numbered on a clash (#363)")
{
    std::set<std::string> taken{"party", "party-002", "liked", "m\xC3\xB6rk\xC3\xB6"};
    const auto isTaken = [&](const std::string& folded) { return taken.contains(folded); };
    CHECK(uniquePlaylistFileStem("Chill", isTaken) == "Chill");
    CHECK(uniquePlaylistFileStem("Party", isTaken) == "Party-003"); // case doesn't matter
    CHECK(uniquePlaylistFileStem("Liked", isTaken) == "Liked-002"); // Liked Songs' file
    CHECK(uniquePlaylistFileStem("M\xC3\xB6rk\xC3\xB6", isTaken) == "M\xC3\xB6rk\xC3\xB6-002");
    CHECK(uniquePlaylistFileStem("AC/DC: best?", isTaken) == "AC_DC_ best_");
    CHECK(foldPlaylistId("Party \xC3\x96") == "party \xC3\x96"); // ASCII only
}

TEST_CASE("playlists: a store renames its file, also when only the case changes (#363)")
{
    test::TempDir dir;
    PlaylistStore store(dir / "Party.json");
    std::string error;
    // Not saved yet: only the path.
    CHECK(store.rename(dir / "Chill.json", error));
    CHECK(store.path() == dir / "Chill.json");
    CHECK_FALSE(std::filesystem::exists(dir / "Chill.json"));

    Playlist playlist;
    playlist.name = "Chill";
    REQUIRE(store.save(playlist, error));
    CHECK(store.rename(dir / "chill.json", error));
    CHECK(store.path() == dir / "chill.json");
    CHECK(playlistIdsIn(dir.path()) == std::vector<std::string>{"chill"});

    std::ofstream(dir / "Taken.json") << "{}";
    CHECK_FALSE(store.rename(dir / "Taken.json", error));
    CHECK_FALSE(error.empty());
    CHECK(store.path() == dir / "chill.json");

    CHECK(store.rename(dir / "M\xC3\xB6rk\xC3\xB6.json", error));
    CHECK(store.load().playlist.name == "Chill");
}

TEST_CASE("playlist: duplicates are the entries that repeat an earlier one")
{
    Playlist playlist;
    const auto entry = [](char digit, std::uint32_t subtune) {
        PlaylistEntry e;
        e.md5 = *library::Md5::fromHex(std::string(32, digit));
        e.subtune = subtune;
        return e;
    };
    CHECK(duplicateRows(playlist).empty());
    playlist.entries = {entry('a', 1), entry('b', 1), entry('a', 2), entry('a', 1), entry('b', 1), entry('a', 1)};
    CHECK(duplicateRows(playlist) == std::vector<std::size_t>{3, 4, 5});

    // What adding would bring in (#402): not what's there, nor a repeat in what's added.
    Playlist two;
    two.entries = {entry('a', 1), entry('b', 2)};
    const std::vector<PlaylistEntry> adding = {entry('a', 1), entry('a', 2), entry('b', 1), entry('a', 2),
                                               entry('b', 2)};
    CHECK(newEntries(two, adding) == std::vector<bool>{false, true, true, false, false});
    CHECK(newEntries(Playlist{}, adding) == std::vector<bool>{true, true, true, false, true});
    CHECK(newEntries(two, {}).empty());
}

} // namespace

TEST_CASE("playlist: moving and removing entries")
{
    Playlist p = playlistOf("abcdef");
    const std::vector<std::size_t> be{4, 1};
    CHECK(moveEntries(p, be, 0) == 0);
    CHECK(titles(p) == "beacdf");

    p = playlistOf("abcdef");
    const std::vector<std::size_t> a{0};
    CHECK(moveEntries(p, a, 6) == 5); // to the end
    CHECK(titles(p) == "bcdefa");

    p = playlistOf("abcdef");
    const std::vector<std::size_t> bc{1, 2};
    CHECK(moveEntries(p, bc, 5) == 3); // before f
    CHECK(titles(p) == "adebcf");
    CHECK(moveEntries(p, bc, 99) == 4); // d and e, to the end
    CHECK(titles(p) == "abcfde");

    p = playlistOf("abcdef");
    const std::vector<std::size_t> gone{5, 0, 2, 2, 9};
    removeEntries(p, gone);
    CHECK(titles(p) == "bde");
}

TEST_CASE("playlist: following an entry through a move and a removal")
{
    const std::vector<std::size_t> bc{1, 2};
    const std::vector<std::size_t> order = movedOrder(6, bc, 5); // abcdef -> adebcf
    CHECK(order == std::vector<std::size_t>{0, 3, 4, 1, 2, 5});
    const std::vector<std::size_t> gone{0, 3};
    CHECK(rowAfterRemoving(4, gone) == std::size_t{2});
    CHECK(rowAfterRemoving(3, gone) == std::nullopt);
    CHECK(rowAfterRemoving(1, gone) == std::size_t{0});
}

TEST_CASE("playlist.json: round trip, whole tunes and subtunes")
{
    Playlist p;
    p.name = "Galway favourites";
    PlaylistEntry whole = entry('a');
    whole.hvscPath = "/MUSICIANS/G/Galway_Martin/Wizball.sid";
    whole.file = "/Users/m\xC3\xA4k/C64Music/MUSICIANS/G/Galway_Martin/Wizball.sid";
    whole.title = "Wizball";
    whole.author = "Martin Galway";
    p.entries.push_back(whole);
    p.entries.push_back(entry('b', 3));

    const std::string text = serializePlaylist(p);
    CHECK(contains(text, "\"schema\": 1"));
    CHECK(contains(text, "\"name\": \"Galway favourites\""));
    CHECK(contains(text, "\"path\": \"/MUSICIANS/G/Galway_Martin/Wizball.sid\""));
    CHECK(contains(text, "\"subtune\": 3"));
    // Only the subtune entry has one: a whole tune has none.
    CHECK(text.find("\"subtune\"") == text.rfind("\"subtune\""));
    PlaylistRead read;
    REQUIRE(parsePlaylist(text, read));
    CHECK(read.notes.empty());
    CHECK(read.playlist == p);
}

TEST_CASE("playlist.json: the SIDs an entry plays on (#315)")
{
    Playlist p;
    p.entries.push_back(entry('a', 2));
    p.entries.push_back(entry('b'));
    p.entries[1].sids = {"51d00001", "unknown-here"};
    const std::string text = serializePlaylist(p);
    CHECK(text.find("\"sids\"") == text.rfind("\"sids\""));
    PlaylistRead read;
    REQUIRE(parsePlaylist(text, read));
    CHECK(read.notes.empty());
    CHECK(read.playlist == p);
    CHECK(read.playlist.entries[1].extra.empty());
}

TEST_CASE("playlist.json: an entry's own length (#320)")
{
    Playlist p;
    p.entries.push_back(entry('a', 2));
    p.entries.push_back(entry('b', 3));
    p.entries[1].lengthMs = 83'500;
    const std::string text = serializePlaylist(p);
    CHECK(contains(text, "\"lengthMs\": 83500"));
    // Only the entry that has one.
    CHECK(text.find("\"lengthMs\"") == text.rfind("\"lengthMs\""));
    PlaylistRead read;
    REQUIRE(parsePlaylist(text, read));
    CHECK(read.notes.empty());
    CHECK(read.playlist == p);
    // Not an extra: this version knows it.
    CHECK(read.playlist.entries[1].extra.empty());

    SUBCASE("null is none; one that can't be a length is noted and left out")
    {
        const std::string file = R"({"schema": 1, "entries": [
            {"md5": "cccccccccccccccccccccccccccccccc", "subtune": 1, "lengthMs": null},
            {"md5": "dddddddddddddddddddddddddddddddd", "subtune": 1, "lengthMs": 0},
            {"md5": "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", "subtune": 1, "lengthMs": "1:23"},
            {"md5": "ffffffffffffffffffffffffffffffff", "subtune": 1, "lengthMs": 86400001}]})";
        PlaylistRead odd;
        REQUIRE(parsePlaylist(file, odd));
        REQUIRE(odd.playlist.entries.size() == 4);
        for (const PlaylistEntry& e : odd.playlist.entries) {
            CHECK_FALSE(e.lengthMs.has_value());
        }
        CHECK(odd.notes.size() >= 3); // not the null
    }
}

TEST_CASE("playlist.json: an entry's own chip and profile (#158)")
{
    Playlist p;
    p.entries.push_back(entry('a', 2));
    p.entries.push_back(entry('b', 3));
    p.entries.push_back(entry('c', 1));
    p.entries[1].chip = 8580;
    p.entries[2].profile = "9f1c";
    const std::string text = serializePlaylist(p);
    CHECK(contains(text, "\"chip\": \"8580\""));
    CHECK(contains(text, "\"profile\": \"9f1c\""));
    CHECK(text.find("\"chip\"") == text.rfind("\"chip\""));
    PlaylistRead read;
    REQUIRE(parsePlaylist(text, read));
    CHECK(read.notes.empty());
    CHECK(read.playlist == p);

    // A chip that isn't one is noted, and the tune's own plays.
    PlaylistRead odd;
    REQUIRE(parsePlaylist(R"({"entries": [
        {"md5": "cccccccccccccccccccccccccccccccc", "subtune": 1, "chip": "6582"},
        {"md5": "dddddddddddddddddddddddddddddddd", "subtune": 1, "chip": null, "profile": null}]})", odd));
    REQUIRE(odd.playlist.entries.size() == 2);
    CHECK(odd.playlist.entries[0].chip == 0);
    CHECK(odd.playlist.entries[1].chip == 0);
    CHECK(odd.playlist.entries[1].profile.empty());
    CHECK(odd.notes.size() == 1);

    CHECK(chipOverrideName(6581) == "6581");
    CHECK(chipOverrideName(0).empty());
    CHECK(chipOverrideFromName("8580") == 8580);
    CHECK(chipOverrideFromName("auto") == 0);
}

TEST_CASE("an entry as an .m3u file's #FLIPSID line (#322)")
{
    PlaylistEntry e = entry('b', 3);
    e.hvscPath = "/MUSICIANS/G/Galway_Martin/Wizball.sid";
    e.file = "/Users/me/Wizball.sid";
    e.title = "Wizball";
    e.author = "Martin Galway";
    // Only what the file's own lines don't say.
    CHECK(m3uEntryJson(e) == R"({"md5":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"})");
    e.lengthMs = 83'500;
    e.chip = 8580;
    e.profile = "9f1c";
    e.extra = R"({"rating":5})";
    const std::string line = m3uEntryJson(e);
    CHECK(line == R"({"md5":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","lengthMs":83500,"chip":"8580","profile":"9f1c","rating":5})");
    CHECK(line.find('\n') == std::string::npos);

    const auto back = parseM3uEntryJson(line);
    REQUIRE(back);
    CHECK(back->md5 == e.md5);
    CHECK(back->lengthMs == 83'500);
    CHECK(back->chip == 8580);
    CHECK(back->profile == "9f1c");
    CHECK(back->extra == e.extra);
    CHECK(back->subtune == 0);

    CHECK_FALSE(parseM3uEntryJson("").has_value());
    CHECK_FALSE(parseM3uEntryJson("[]").has_value());
    CHECK_FALSE(parseM3uEntryJson(R"({"lengthMs":1})").has_value()); // no MD5
}

TEST_CASE("playlist.json: read forgivingly, keeping what this version doesn't know")
{
    const std::string file = R"({"schema": 3, "name": "", "sort": "title",
        "entries": [
            {"md5": "cccccccccccccccccccccccccccccccc", "subtune": 0, "rating": 5},
            {"md5": "x"},
            {"md5": "dddddddddddddddddddddddddddddddd", "subtune": null},
            7]})";
    PlaylistRead read;
    REQUIRE(parsePlaylist(file, read));
    REQUIRE(read.playlist.entries.size() == 2);
    CHECK(read.playlist.name == "Playlist");
    CHECK(read.playlist.entries[0].subtune == 0); // out of range: the whole tune
    CHECK(read.playlist.entries[0].extra == R"({"rating":5})");
    CHECK(read.playlist.entries[1].subtune == 0);
    const std::string saved = serializePlaylist(read.playlist, file);
    CHECK(contains(saved, "\"schema\": 3"));
    CHECK(contains(saved, "\"sort\": \"title\""));
    CHECK(contains(saved, "\"rating\": 5"));

    PlaylistRead bad;
    CHECK_FALSE(parsePlaylist("[]", bad));
}

TEST_CASE("playlist.json: the store")
{
    test::TempDir dir;
    PlaylistStore store(dir / "prefs" / "playlist.json");
    PlaylistStore::Status status{};
    CHECK(store.load(&status).playlist == Playlist{});
    CHECK(status == PlaylistStore::Status::Missing);
    const Playlist p = playlistOf("ab");
    std::string error;
    REQUIRE_MESSAGE(store.save(p, error), error);
    CHECK(PlaylistStore(dir / "prefs" / "playlist.json").load(&status).playlist == p);
    CHECK(status == PlaylistStore::Status::Loaded);
}

TEST_CASE("play order: in order, with and without repeat")
{
    PlayOrder order;
    order.reset(3, 0, false);
    CHECK(order.next(0, RepeatMode::Off) == std::size_t{1});
    CHECK(order.next(2, RepeatMode::Off) == std::nullopt);
    CHECK(order.next(2, RepeatMode::All) == std::size_t{0});
    CHECK(order.next(1, RepeatMode::One) == std::size_t{1}); // an entry that ends plays again
    CHECK(order.skip(1, 1, RepeatMode::One) == std::size_t{2}); // a button moves on
    CHECK(order.skip(0, -1, RepeatMode::Off) == std::nullopt);
    CHECK(order.skip(0, -1, RepeatMode::All) == std::size_t{2});
    // Not in the order any more (the playlist changed): from the start.
    CHECK(order.next(7, RepeatMode::Off) == std::size_t{0});
    order.reset(0, std::nullopt, false);
    CHECK(order.next(0, RepeatMode::All) == std::nullopt);
}

TEST_CASE("play order: shuffled, each entry once a round, from the one playing")
{
    PlayOrder order;
    order.reset(10, 4, true, 12345);
    REQUIRE(order.order().size() == 10);
    CHECK(order.order().front() == 4);
    std::set<std::size_t> played{4};
    std::size_t current = 4;
    for (int i = 0; i < 9; ++i) {
        const auto next = order.next(current, RepeatMode::Off);
        REQUIRE(next);
        played.insert(*next);
        current = *next;
    }
    CHECK(played.size() == 10);
    CHECK(order.next(current, RepeatMode::Off) == std::nullopt);
    // Repeat All: a new round, not starting with the one that just played.
    const auto again = order.next(current, RepeatMode::All);
    REQUIRE(again);
    CHECK(*again != current);
    CHECK(order.order().front() == *again);
    // The same seed, the same order.
    PlayOrder other;
    other.reset(10, 4, true, 12345);
    PlayOrder third;
    third.reset(10, 4, true, 12345);
    CHECK(std::ranges::equal(other.order(), third.order()));
}

TEST_CASE("play order: an edit while shuffled keeps the round, and new entries play in it")
{
    PlayOrder order;
    order.reset(6, 2, true, 777);
    // Two played: 2 and the next.
    const std::size_t second = *order.next(2, RepeatMode::Off);
    const std::vector<std::size_t> before(order.order().begin(), order.order().end());

    // Two added at the end (new numbers 6 and 7), nothing else moves.
    std::vector<std::optional<std::size_t>> oldOf;
    for (std::size_t i = 0; i < 6; ++i) {
        oldOf.push_back(i);
    }
    oldOf.push_back(std::nullopt);
    oldOf.push_back(std::nullopt);
    order.update(oldOf, second);
    REQUIRE(order.order().size() == 8);
    // What has played stays where it was, at the start; the rest keep their sequence.
    CHECK(order.order()[0] == before[0]);
    CHECK(order.order()[1] == before[1]);
    std::vector<std::size_t> rest;
    for (const std::size_t e : order.order()) {
        if (e < 6) {
            rest.push_back(e);
        }
    }
    CHECK(rest == before);
    // Played out from here: every entry once, the new ones included, nothing twice.
    std::set<std::size_t> played{before[0], second};
    std::size_t current = second;
    while (const auto next = order.next(current, RepeatMode::Off)) {
        CHECK(played.insert(*next).second);
        current = *next;
    }
    CHECK(played.size() == 8);

    // One removed (old 3) and the rest renumbered.
    oldOf = {0, 1, 2, 4, 5, 6, 7};
    order.update(oldOf, std::nullopt);
    CHECK(order.order().size() == 7);
    // Not shuffled: the playlist's order.
    PlayOrder plain;
    plain.reset(3, 0, false);
    const std::vector<std::optional<std::size_t>> grown{0, std::nullopt, 1, 2};
    plain.update(grown, 0);
    CHECK(std::ranges::equal(plain.order(), std::vector<std::size_t>{0, 1, 2, 3}));
}

TEST_CASE("playlists: a file changed outside and here too is merged from what both had (#367)")
{
    Playlist base;
    base.name = "Party";
    base.entries = {entry('a', 1), entry('b', 1), entry('c', 1), entry('d', 1)};

    Playlist ours = base;
    ours.entries.erase(ours.entries.begin() + 1); // b removed here
    ours.entries[1].lengthMs = 60000;             // c changed here
    ours.entries.push_back(entry('e', 1));       // e added here
    ours.entries.push_back(entry('f', 1));       // f added on both sides

    Playlist theirs = base;
    theirs.name = "Party!";                        // renamed there
    theirs.entries.erase(theirs.entries.begin() + 3); // d removed there
    theirs.entries.insert(theirs.entries.begin(), entry('7', 1)); // 7 added there
    theirs.entries[3].chip = 8580;                 // c changed there too: ours wins
    theirs.entries.push_back(entry('f', 1));

    const Playlist merged = mergePlaylists(base, ours, theirs);
    CHECK(merged.name == "Party!");
    REQUIRE(merged.entries.size() == 5);
    CHECK(merged.entries[0].md5 == entry('7', 1).md5);
    CHECK(merged.entries[1].md5 == entry('a', 1).md5);
    CHECK(merged.entries[2].md5 == entry('c', 1).md5);
    CHECK(merged.entries[2].lengthMs == 60000u);
    CHECK(merged.entries[2].chip == 0);
    CHECK(merged.entries[3].md5 == entry('f', 1).md5);
    CHECK(merged.entries[4].md5 == entry('e', 1).md5);

    // Renamed here: this session's name.
    ours.name = "Mine";
    CHECK(mergePlaylists(base, ours, theirs).name == "Mine");
    // Nothing changed here: the file's.
    CHECK(mergePlaylists(base, base, theirs) == theirs);
}

TEST_CASE("play order: the playing entry removed, what plays goes on after its place (#373)")
{
    // oldOf for removing `rows` from `size` entries.
    const auto removing = [](std::size_t size, std::vector<std::size_t> rows) {
        std::vector<std::optional<std::size_t>> oldOf;
        for (std::size_t i = 0; i < size; ++i) {
            if (std::ranges::find(rows, i) == rows.end()) {
                oldOf.push_back(i);
            }
        }
        return oldOf;
    };
    PlayOrder order;
    order.reset(5, 2, false);
    order.update(removing(5, {2}), std::nullopt, 2);
    REQUIRE(order.hasGap());
    CHECK(order.fromGap(1, RepeatMode::Off) == 2u);  // what was entry 3
    CHECK(order.fromGap(-1, RepeatMode::Off) == 1u);

    // Several removed with it: the first left after the block.
    order.reset(6, 2, false);
    order.update(removing(6, {1, 2, 3}), std::nullopt, 2);
    CHECK(order.fromGap(1, RepeatMode::Off) == 1u); // what was entry 4
    CHECK(order.fromGap(-1, RepeatMode::Off) == 0u);

    // Another edit while it finishes: the gap moves with the entries.
    order.update(removing(3, {0}), std::nullopt);
    CHECK(order.fromGap(1, RepeatMode::Off) == 0u);
    CHECK_FALSE(order.fromGap(-1, RepeatMode::Off));

    // The last one: the end, or round again with Repeat All; Repeat One goes on as Off.
    order.reset(3, 2, false);
    order.update(removing(3, {2}), std::nullopt, 2);
    CHECK_FALSE(order.fromGap(1, RepeatMode::Off));
    CHECK_FALSE(order.fromGap(1, RepeatMode::One));
    CHECK(order.fromGap(1, RepeatMode::All) == 0u);

    // Shuffled: the next of the round.
    order.reset(6, 0, true, 7);
    const std::vector<std::size_t> round(order.order().begin(), order.order().end());
    const std::size_t playing = round[2];
    std::vector<std::optional<std::size_t>> oldOf = removing(6, {playing});
    order.update(oldOf, std::nullopt, playing);
    const auto newOf = [&](std::size_t old) {
        return static_cast<std::size_t>(std::ranges::find(oldOf, std::optional<std::size_t>(old)) - oldOf.begin());
    };
    CHECK(order.fromGap(1, RepeatMode::Off) == newOf(round[3]));
    CHECK(order.fromGap(-1, RepeatMode::Off) == newOf(round[1]));

    // Playing again: no gap.
    order.clearGap();
    CHECK_FALSE(order.fromGap(1, RepeatMode::All));
}

TEST_CASE("playlists: where listening stopped is found again after edits (#371)")
{
    Playlist playlist;
    playlist.entries = {entry('a', 1), entry('b', 1), entry('c', 2), entry('b', 1), entry('d', 1)};
    CHECK(findEntryNear(playlist, entry('c', 2).md5, 2, 2) == 2u);
    CHECK(findEntryNear(playlist, entry('c', 2).md5, 2, 0) == 2u); // moved: still found
    CHECK(findEntryNear(playlist, entry('b', 1).md5, 1, 4) == 3u); // the nearer copy
    CHECK(findEntryNear(playlist, entry('b', 1).md5, 1, 2) == 1u); // as near: the earlier
    CHECK_FALSE(findEntryNear(playlist, entry('c', 1).md5, 1, 2)); // another subtune
    CHECK_FALSE(findEntryNear(playlist, entry('e', 1).md5, 1, 0)); // removed
}

TEST_CASE("playlist: an entry's colour marker is kept, in the file and an .m3u's line (#368)")
{
    Playlist playlist;
    playlist.entries = {entry('a', 1), entry('b', 2)};
    playlist.entries[1].marker = "yellow";
    const std::string text = serializePlaylist(playlist);
    CHECK(contains(text, "\"marker\": \"yellow\""));
    PlaylistRead read;
    REQUIRE(parsePlaylist(text, read));
    CHECK(read.notes.empty());
    CHECK(read.playlist == playlist);
    CHECK(read.playlist.entries[0].marker.empty());

    // A colour a newer flipSID has stays as it is.
    PlaylistRead newer;
    REQUIRE(parsePlaylist(R"({"schema": 1, "entries": [{"md5": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "marker": "teal"}]})", newer));
    CHECK(newer.playlist.entries[0].marker == "teal");

    const auto again = parseM3uEntryJson(m3uEntryJson(playlist.entries[1]));
    REQUIRE(again);
    CHECK(again->marker == "yellow");
}

} // namespace flipsid
