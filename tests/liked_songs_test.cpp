// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/playlist: Liked Songs and liked.json.

#include "fixtures/temp_dir.h"

#include <flipsid/playlist/liked_songs.h>
#include <flipsid/playlist/playlist.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

library::Md5 md5Of(char digit)
{
    return *library::Md5::fromHex(std::string(32, digit));
}

LikedSong song(char digit, std::uint32_t subtune, std::int64_t at = 1790999703)
{
    LikedSong s;
    s.md5 = md5Of(digit);
    s.subtune = subtune;
    s.hvscPath = "/MUSICIANS/H/Hubbard_Rob/Commando.sid";
    s.file = "/Users/m\xC3\xA4k/C64Music/MUSICIANS/H/Hubbard_Rob/Commando.sid";
    s.likedAt = at;
    return s;
}

bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

bool anyNoteMentions(const std::vector<std::string>& notes, const std::string& part)
{
    return std::ranges::any_of(notes, [&](const std::string& note) { return contains(note, part); });
}

std::string readText(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("liked songs: times in ISO 8601, UTC")
{
    CHECK(isoUtc(0) == "1970-01-01T00:00:00Z");
    CHECK(isoUtc(1790999703) == "2026-10-03T03:55:03Z");
    CHECK(isoUtc(951782400) == "2000-02-29T00:00:00Z"); // a leap day
    CHECK(isoUtc(-1) == "1969-12-31T23:59:59Z");
    for (const std::int64_t t : {0LL, 1790999703LL, 951782400LL, -1LL, 4102444800LL}) {
        CHECK(parseIsoUtc(isoUtc(t)) == t);
    }
    CHECK_FALSE(parseIsoUtc("2026-10-03 03:55:03Z"));
    CHECK_FALSE(parseIsoUtc("2026-13-03T03:55:03Z"));
    CHECK_FALSE(parseIsoUtc("2026-10-03T03:55:03"));
    CHECK_FALSE(parseIsoUtc(""));
}

TEST_CASE("liked songs: like, unlike, newest first, one entry per subtune")
{
    LikedSongs liked;
    CHECK(liked.empty());
    CHECK(liked.like(song('a', 1, 100)));
    CHECK(liked.like(song('b', 3, 200)));
    CHECK(liked.like(song('a', 2, 300)));
    REQUIRE(liked.songs().size() == 3);
    CHECK(liked.songs()[0].subtune == 2); // the newest
    CHECK(liked.songs()[2].md5 == md5Of('a'));
    CHECK(liked.contains(md5Of('a'), 1));
    CHECK_FALSE(liked.contains(md5Of('a'), 3));
    CHECK(liked.likedCount(md5Of('a')) == 2);
    CHECK(liked.likedCount(md5Of('c')) == 0);

    // Liked again: same place and time, newer paths.
    LikedSong again = song('b', 3, 999);
    again.file = "/elsewhere/Commando.sid";
    again.hvscPath.clear();
    CHECK_FALSE(liked.like(again));
    CHECK(liked.songs()[1].file == "/elsewhere/Commando.sid");
    CHECK(liked.songs()[1].hvscPath == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(liked.songs()[1].likedAt == 200);

    CHECK(liked.unlike(md5Of('a'), 1));
    CHECK_FALSE(liked.unlike(md5Of('a'), 1));
    CHECK(liked.songs().size() == 2);
}

TEST_CASE("liked songs: an export drops the local files of tunes with an HVSC path")
{
    LikedSongs liked;
    liked.like(song('a', 1, 100));
    LikedSong loose = song('b', 1, 200);
    loose.hvscPath.clear();
    liked.like(loose);
    CHECK(liked.dropCollectionFiles() == 1);
    CHECK(liked.songs()[1].file.empty());       // 'a', with its HVSC path
    CHECK_FALSE(liked.songs()[0].file.empty()); // 'b', outside the collection
}

TEST_CASE("liked songs: files follow the collection to its new folder (#416)")
{
    LikedSongs liked;
    liked.like(song('a', 1, 100));
    LikedSong loose = song('b', 1, 200);
    loose.hvscPath.clear();
    loose.file = "/Users/m\xC3\xA4k/Downloads/Commando.sid";
    liked.like(loose);
    const std::vector<std::string> former{"/Users/m\xC3\xA4k/C64Music"};
    CHECK(liked.rebaseCollectionFiles(former, "/home/m\xC3\xA4k/HVSC") == 1);
    CHECK(liked.songs()[1].file == "/home/m\xC3\xA4k/HVSC/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(liked.songs()[0].file == "/Users/m\xC3\xA4k/Downloads/Commando.sid");
}

TEST_CASE("liked songs: reordered by hand, and a new like still goes first")
{
    LikedSongs liked;
    liked.like(song('a', 1, 100));
    liked.like(song('b', 1, 200));
    liked.like(song('c', 1, 300)); // c, b, a
    const std::vector<std::size_t> rows{0};
    liked.move(rows, 3); // b, a, c
    REQUIRE(liked.songs().size() == 3);
    CHECK(liked.songs()[0].md5 == md5Of('b'));
    CHECK(liked.songs()[2].md5 == md5Of('c'));
    liked.like(song('d', 1, 400));
    CHECK(liked.songs()[0].md5 == md5Of('d'));
    CHECK(liked.songs()[3].md5 == md5Of('c'));
}

TEST_CASE("liked.json: round trip, in the documented form")
{
    LikedSongs liked;
    liked.like(song('a', 1, 100));
    LikedSong outside = song('b', 2, 200);
    outside.hvscPath.clear(); // not in HVSC
    liked.like(outside);

    const std::string text = serializeLikedSongs(liked);
    CHECK(contains(text, "\"schema\": 1"));
    CHECK(contains(text, "\"md5\": \"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\""));
    CHECK(contains(text, "\"subtune\": 2"));
    CHECK(contains(text, "\"path\": \"/MUSICIANS/H/Hubbard_Rob/Commando.sid\""));
    CHECK(contains(text, "\"file\": \"/Users/m\xC3\xA4k/C64Music"));
    CHECK(contains(text, "\"liked\": \"1970-01-01T00:03:20Z\""));
    CHECK(text.find("bbbb") < text.find("aaaa")); // newest first
    // A playlist's document (#363), so it imports as one.
    CHECK(contains(text, "\"name\": \"Liked Songs\""));
    CHECK(contains(text, "\"entries\": ["));
    CHECK_FALSE(contains(text, "\"songs\""));

    LikedSongsRead read;
    REQUIRE(parseLikedSongs(text, read));
    CHECK(read.notes.empty());
    CHECK(read.schema == 1);
    CHECK(read.liked == liked);
}

TEST_CASE("liked.json: the form of before 2026-10-24 (\"songs\") is read, and written as a playlist")
{
    const std::string old = R"({"schema": 1, "songs": [
        {"md5": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "subtune": 2, "liked": "1970-01-01T00:03:20Z"},
        {"md5": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "subtune": 1, "liked": "1970-01-01T00:01:40Z"}]})";
    LikedSongsRead read;
    REQUIRE(parseLikedSongs(old, read));
    CHECK(read.notes.empty());
    REQUIRE(read.liked.songs().size() == 2);
    CHECK(read.liked.songs()[0].subtune == 2);

    const std::string text = serializeLikedSongs(read.liked, old);
    CHECK(contains(text, "\"entries\": ["));
    CHECK_FALSE(contains(text, "\"songs\"")); // not carried over as an unknown member
    LikedSongsRead again;
    REQUIRE(parseLikedSongs(text, again));
    CHECK(again.liked == read.liked);
}

TEST_CASE("liked.json: read forgivingly, keeping what this version doesn't know")
{
    const std::string file = R"({
        "schema": 2, "sortBy": "liked",
        "songs": [
            {"md5": "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC", "subtune": 1, "liked": "yesterday",
             "rating": 5},
            {"md5": "nope", "subtune": 1},
            {"md5": "dddddddddddddddddddddddddddddddd"},
            {"md5": "cccccccccccccccccccccccccccccccc", "subtune": 1},
            42
        ]})";
    LikedSongsRead read;
    REQUIRE(parseLikedSongs(file, read));
    REQUIRE(read.liked.songs().size() == 1);
    const LikedSong& kept = read.liked.songs()[0];
    CHECK(kept.md5 == md5Of('c')); // hex in either case
    CHECK(kept.likedAt == 0);
    CHECK(kept.extra == R"({"rating":5})");
    CHECK(anyNoteMentions(read.notes, "newer flipSID"));
    CHECK(anyNoteMentions(read.notes, "songs[0].liked"));
    CHECK(anyNoteMentions(read.notes, "songs[1].md5"));
    CHECK(anyNoteMentions(read.notes, "songs[2].subtune"));
    CHECK(anyNoteMentions(read.notes, "songs[3].md5: liked twice"));
    CHECK(anyNoteMentions(read.notes, "songs[4]: expected an object"));

    const std::string saved = serializeLikedSongs(read.liked, file);
    CHECK(contains(saved, "\"schema\": 2"));
    CHECK(contains(saved, "\"sortBy\": \"liked\""));
    CHECK(contains(saved, "\"rating\": 5"));

    LikedSongsRead bad;
    CHECK_FALSE(parseLikedSongs("[]", bad));
    CHECK_FALSE(parseLikedSongs("{", bad));
}

TEST_CASE("liked.json: the store")
{
    test::TempDir dir;
    LikedSongsStore store(dir / "prefs" / "liked.json");
    LikedSongsStore::Status status{};
    CHECK(store.load(&status).liked.empty());
    CHECK(status == LikedSongsStore::Status::Missing);

    LikedSongs liked;
    liked.like(song('e', 4));
    std::string error;
    REQUIRE_MESSAGE(store.save(liked, error), error);
    LikedSongsStore again(dir / "prefs" / "liked.json");
    CHECK(again.load(&status).liked == liked);
    CHECK(status == LikedSongsStore::Status::Loaded);

    // Not JSON: kept as .bad, nothing liked.
    std::ofstream(dir / "prefs" / "liked.json") << "{oops";
    LikedSongsStore broken(dir / "prefs" / "liked.json");
    CHECK(broken.load(&status).liked.empty());
    CHECK(status == LikedSongsStore::Status::Corrupt);
    CHECK(readText(broken.badCopyPath()) == "{oops");
}

TEST_CASE("liked.json: changed outside and here too, merged from what both had (#367)")
{
    LikedSongs base;
    base.like(song('a', 1));
    base.like(song('b', 1));
    base.like(song('c', 1)); // c, b, a

    LikedSongs ours = base;
    ours.unlike(song('b', 1).md5, 1);
    ours.like(song('d', 1)); // d, c, a

    LikedSongs theirs = base;
    theirs.unlike(song('a', 1).md5, 1);
    theirs.like(song('e', 1)); // e, c, b

    const LikedSongs merged = mergeLikedSongs(base, ours, theirs);
    REQUIRE(merged.songs().size() == 3);
    CHECK(merged.songs()[0].md5 == song('d', 1).md5);
    CHECK(merged.songs()[1].md5 == song('e', 1).md5);
    CHECK(merged.songs()[2].md5 == song('c', 1).md5);
    CHECK(mergeLikedSongs(base, base, theirs) == theirs);
}

TEST_CASE("liked.json: reads as a playlist, so it can be imported as one (#365)")
{
    LikedSongs liked;
    liked.like(song('a', 1, 100));
    liked.like(song('b', 2, 200));
    PlaylistRead read;
    REQUIRE(parsePlaylist(serializeLikedSongs(liked), read));
    CHECK(read.notes.empty());
    CHECK(read.playlist.name == "Liked Songs");
    REQUIRE(read.playlist.entries.size() == 2);
    CHECK(read.playlist.entries[0].md5 == song('b', 2).md5);
    CHECK(read.playlist.entries[0].subtune == 2);
    CHECK(read.playlist.entries[0].hvscPath == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
}

TEST_CASE("liked songs: several liked at once keep their order (#372), at a place when dropped there (#381)")
{
    const auto order = [](const LikedSongs& liked) {
        std::string digits;
        for (const LikedSong& s : liked.songs()) {
            digits += s.md5.hex().front();
        }
        return digits;
    };
    LikedSongs liked;
    liked.like(song('a', 1));
    liked.like(song('b', 1)); // b a

    // On top, in their order.
    LikedSongs top = liked;
    CHECK(top.likeAll({song('c', 1), song('d', 1), song('e', 1)}) == 3);
    CHECK(order(top) == "cdeba");

    // Dropped in front of row 1 (a): there, in their order.
    LikedSongs placed = liked;
    CHECK(placed.likeAll({song('c', 1), song('d', 1)}, 1) == 2);
    CHECK(order(placed) == "bcda");
    // At the end.
    LikedSongs end = liked;
    end.likeAll({song('c', 1)}, 2);
    CHECK(order(end) == "bac");

    // One liked already: kept where it is without a place, moved with the rest to one.
    LikedSongs again = liked;
    CHECK(again.likeAll({song('c', 1), song('b', 1)}) == 1);
    CHECK(order(again) == "cba");
    LikedSongs moved = liked;
    CHECK(moved.likeAll({song('b', 1), song('c', 1)}, 2) == 1);
    CHECK(order(moved) == "abc");
}

TEST_CASE("liked songs: a colour marker, kept in the file (#368)")
{
    LikedSongs liked;
    liked.like(song('a', 1));
    CHECK(liked.setMarker(song('a', 1).md5, 1, "green"));
    CHECK_FALSE(liked.setMarker(song('a', 1).md5, 1, "green"));
    CHECK_FALSE(liked.setMarker(song('b', 1).md5, 1, "green")); // not liked
    LikedSongsRead read;
    REQUIRE(parseLikedSongs(serializeLikedSongs(liked), read));
    CHECK(read.liked.songs()[0].marker == "green");
    CHECK(liked.setMarker(song('a', 1).md5, 1, ""));
    CHECK_FALSE(contains(serializeLikedSongs(liked), "marker"));
}

} // namespace flipsid
