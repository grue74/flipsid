// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library: the user's own song lengths (user_song_lengths.h, #143).

#include <flipsid/library/user_song_lengths.h>

#include <doctest/doctest.h>

#include <string>

namespace flipsid::library {
namespace {

Md5 md5(char digit)
{
    return *Md5::fromHex(std::string(32, digit));
}

TEST_CASE("user song lengths: set, take back, and a tune with none is gone")
{
    UserSongLengths lengths;
    CHECK_FALSE(lengths.lengthMs(md5('a'), 1).has_value());
    lengths.set(md5('a'), 3, 120'000, "/A.sid");
    CHECK(lengths.lengthMs(md5('a'), 3) == 120'000);
    CHECK_FALSE(lengths.lengthMs(md5('a'), 1).has_value()); // before it: not set
    CHECK_FALSE(lengths.lengthMs(md5('a'), 4).has_value());
    CHECK_FALSE(lengths.lengthMs(md5('a'), 0).has_value());
    lengths.set(md5('a'), 1, 5'500);
    lengths.set(md5('a'), 3, std::nullopt);
    CHECK(lengths.tunes().at(md5('a')).ms.size() == 1); // trimmed to the last one set
    CHECK(lengths.tunes().at(md5('a')).path == "/A.sid");
    lengths.set(md5('a'), 1, std::nullopt);
    CHECK(lengths.tunes().empty());
    // Taking back what isn't there, and subtunes no tune has.
    lengths.set(md5('b'), 2, std::nullopt);
    lengths.set(md5('b'), 0, 1000);
    lengths.set(md5('b'), 257, 1000);
    CHECK(lengths.tunes().empty());
}

TEST_CASE("songlengths.user.md5: a Songlengths.md5 that says which lengths are the user's")
{
    const SongLengths hvsc = SongLengths::parse("[Database]\n" + std::string(32, 'a') + "=3:12 1:05 0:30\n");
    UserSongLengths lengths;
    lengths.set(md5('a'), 2, 65'500, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    lengths.set(md5('a'), 5, 120'000);
    lengths.set(md5('b'), 1, 1);
    const std::string text = serializeUserSongLengths(lengths, &hvsc, 180'000);
    // The subtunes not set are HVSC's, or the default where it has none.
    CHECK(text == "[Database]\n"
                  "; /MUSICIANS/H/Hubbard_Rob/Commando.sid\n"
                  "; user aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa=2 5\n"
                  "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa=3:12 1:05.5 0:30 3:00 2:00\n"
                  "; user bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb=1\n"
                  "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb=0:00.001\n");
    CHECK(parseUserSongLengths(text) == lengths);
    // Without a database: the default everywhere. The same lengths come back.
    CHECK(parseUserSongLengths(serializeUserSongLengths(lengths, nullptr, 180'000)) == lengths);
    // Any player's database reads it.
    const SongLengths asDatabase = SongLengths::parse(text);
    CHECK(asDatabase.lengthMs(md5('a'), 2) == 65'500);
    CHECK(asDatabase.lengthMs(md5('a'), 1) == 192'000);

    SUBCASE("an entry without our comment is the user's in every length")
    {
        const UserSongLengths byHand =
            parseUserSongLengths("; /Mine.sid\r\n" + std::string(32, 'c') + "=1:00 2:00\r\n");
        CHECK(byHand.lengthMs(md5('c'), 1) == 60'000);
        CHECK(byHand.lengthMs(md5('c'), 2) == 120'000);
        CHECK(byHand.tunes().at(md5('c')).path == "/Mine.sid");
    }
    SUBCASE("what can't be read is left out")
    {
        CHECK(parseUserSongLengths("").tunes().empty());
        CHECK(parseUserSongLengths("; user nonsense=1\nnot an entry\n").tunes().empty());
        // A comment naming subtunes the entry doesn't have: none are the user's.
        CHECK(parseUserSongLengths("; user " + std::string(32, 'd') + "=7\n" + std::string(32, 'd') + "=1:00\n")
                  .tunes()
                  .empty());
    }
}

} // namespace
} // namespace flipsid::library
