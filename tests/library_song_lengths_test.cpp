// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's Songlengths.md5 parser and loader on small hand-made databases: the
// format as HVSC has it, the edge cases a hand-edited file has, and loading from disk on
// a thread of its own. The real HVSC file is in library_hvsc_test.cpp.

#include "fixtures/temp_dir.h"

#include <flipsid/library/song_lengths.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using library::Md5;
using library::SongLengths;

Md5 md5(std::string_view hex)
{
    const std::optional<Md5> value = Md5::fromHex(hex);
    REQUIRE(value);
    return *value;
}

std::vector<std::uint32_t> lengths(const SongLengths& db, std::string_view hex)
{
    const std::span<const std::uint32_t> span = db.lengthsMs(md5(hex));
    return {span.begin(), span.end()};
}

using Lengths = std::vector<std::uint32_t>;
constexpr std::uint32_t unknown = SongLengths::unknownLength;

// As HVSC writes it: CRLF, a path comment before each entry.
constexpr std::string_view hvscStyle =
    "[Database]\r\n"
    "; /DEMOS/0-9/10_Orbyte.sid\r\n"
    "5f08a730b280e54fd1e75a7046b93fdc=1:17\r\n"
    "; /MUSICIANS/H/Hubbard_Rob/Commando.sid\r\n"
    "6d019ecba831a9f853675aac29a61c10=3:55.594 1:01.288 0:06 0:01.124 0:03.5 0:02.27\r\n"
    "; /MUSICIANS/Z/ZZR/ZZR_01.sid\r\n"
    "48c497c669ea4cd7122e073b35393d01=75:03 0:00.001\r\n";

TEST_CASE("song lengths: HVSC's format")
{
    SongLengths::Stats stats;
    const SongLengths db = SongLengths::parse(hvscStyle, &stats);
    CHECK(db.size() == 3);
    CHECK_FALSE(db.empty());
    CHECK(stats.entries == 3);
    CHECK(stats.lengths == 9);
    CHECK(stats.badLengths == 0);
    CHECK(stats.badLines == 0);
    CHECK(stats.duplicates == 0);

    CHECK(lengths(db, "5f08a730b280e54fd1e75a7046b93fdc") == Lengths{77000});
    // A fraction of one or two digits is tenths or hundredths, as libsidplayfp reads it.
    CHECK(lengths(db, "6d019ecba831a9f853675aac29a61c10") ==
          Lengths{235594, 61288, 6000, 1124, 3500, 2270});
    CHECK(lengths(db, "48c497c669ea4cd7122e073b35393d01") == Lengths{4503000, 1});

    const Md5 commando = md5("6d019ecba831a9f853675aac29a61c10");
    CHECK(db.contains(commando));
    CHECK(db.lengthMs(commando, 1) == 235594u);
    CHECK(db.lengthMs(commando, 6) == 2270u);
    CHECK_FALSE(db.lengthMs(commando, 0));
    CHECK_FALSE(db.lengthMs(commando, 7));
    CHECK(db.pathHint(commando) == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(db.pathHint(md5("5f08a730b280e54fd1e75a7046b93fdc")) == "/DEMOS/0-9/10_Orbyte.sid");

    const Md5 missing = md5("00000000000000000000000000000000");
    CHECK_FALSE(db.contains(missing));
    CHECK_FALSE(db.lengthMs(missing, 1));
    CHECK(db.lengthsMs(missing).empty());
    CHECK(db.pathHint(missing).empty());
    CHECK(db.memoryBytes() > 0);
}

TEST_CASE("song lengths: the same with LF line ends, a BOM and no final line end")
{
    std::string text = "\xEF\xBB\xBF";
    for (const char c : hvscStyle) {
        if (c != '\r') {
            text += c;
        }
    }
    text.pop_back(); // the last '\n'
    SongLengths::Stats stats;
    const SongLengths db = SongLengths::parse(text, &stats);
    CHECK(db.size() == 3);
    CHECK(stats.badLines == 0);
    CHECK(lengths(db, "48c497c669ea4cd7122e073b35393d01") == Lengths{4503000, 1});
    CHECK(db.pathHint(md5("5f08a730b280e54fd1e75a7046b93fdc")) == "/DEMOS/0-9/10_Orbyte.sid");
}

TEST_CASE("song lengths: hand-edited files")
{
    constexpr std::string_view text =
        "; flipSID user song lengths\n"                          // a comment, not a path
        "\n"
        "[Database]\n"
        "   ; /GAMES/A/Spaced.sid   \n"
        "  AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA =  1:00   2:00  \n" // spaces, upper case
        "; my_tune.SID\n"                                        // a file name
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb=3:12(G) 0:44(M)(Z) (G) 1:02\n" // old markers
        "cccccccccccccccccccccccccccccccc=1:02.1234 0:5 1:02.\n" // 4 digits, 1 digit, no digits
        "dddddddddddddddddddddddddddddddd=abc 1:60 :30 1: 1:2:3 12345:00 9999:59 -1:00 2:00\n"
        "; /E/Empty.sid\n"
        "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee=\n"                   // no lengths
        "ffffffffffffffffffffffffffffffff=1:00\n"
        "; a comment that isn't a path\n"
        "ffffffffffffffffffffffffffffffff=2:00\n"               // a duplicate: the last wins
        "not an entry\n"
        "0123=1:00\n"                                           // too short for an MD5
        "0123456789abcdef0123456789abcdeg=1:00\n"               // not hex
        "[Other]\n"
        "11111111111111111111111111111111=1:00\n"               // not in [Database]
        "some=thing\n"
        "[database]\n"
        "22222222222222222222222222222222=0:01\n"
        "[Database\n"                                           // broken: ends [Database]
        "33333333333333333333333333333333=0:01\n";

    SongLengths::Stats stats;
    const SongLengths db = SongLengths::parse(text, &stats);

    CHECK(lengths(db, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == Lengths{60000, 120000});
    CHECK(db.pathHint(md5("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")) == "/GAMES/A/Spaced.sid");

    CHECK(lengths(db, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb") == Lengths{192000, 44000, 62000});
    CHECK(db.pathHint(md5("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")) == "my_tune.SID");

    // Past milliseconds the digits are dropped; a single seconds digit is fine; a point
    // with no digits isn't a length.
    CHECK(lengths(db, "cccccccccccccccccccccccccccccccc") == Lengths{62123, 5000, unknown});
    CHECK(db.pathHint(md5("cccccccccccccccccccccccccccccccc")).empty());

    // Unreadable lengths keep their subtune's place.
    CHECK(lengths(db, "dddddddddddddddddddddddddddddddd") ==
          Lengths{unknown, unknown, unknown, unknown, unknown, unknown, 599999000, unknown,
                  120000});
    const Md5 d = md5("dddddddddddddddddddddddddddddddd");
    CHECK_FALSE(db.lengthMs(d, 1));
    CHECK(db.lengthMs(d, 9) == 120000u);

    CHECK(db.contains(md5("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee")));
    CHECK(lengths(db, "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee").empty());
    CHECK(db.pathHint(md5("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee")) == "/E/Empty.sid");

    CHECK(lengths(db, "ffffffffffffffffffffffffffffffff") == Lengths{120000});
    CHECK(db.pathHint(md5("ffffffffffffffffffffffffffffffff")).empty());

    CHECK_FALSE(db.contains(md5("11111111111111111111111111111111")));
    CHECK(db.contains(md5("22222222222222222222222222222222")));
    CHECK_FALSE(db.contains(md5("33333333333333333333333333333333")));

    CHECK(db.size() == 7);
    CHECK(stats.entries == 7);
    CHECK(stats.duplicates == 1);
    CHECK(stats.lengths == 2 + 3 + 3 + 9 + 0 + 1 + 1);
    CHECK(stats.badLengths == 1 + 7);
    CHECK(stats.badLines == 4); // "not an entry", 0123, the non-hex MD5, "[Database"
}

TEST_CASE("song lengths: at most 256 subtunes")
{
    std::string text = "[Database]\n0123456789abcdef0123456789abcdef=";
    for (int i = 0; i < 300; ++i) {
        text += "0:01 ";
    }
    SongLengths::Stats stats;
    const SongLengths db = SongLengths::parse(text, &stats);
    const Md5 key = md5("0123456789abcdef0123456789abcdef");
    CHECK(db.lengthsMs(key).size() == 256);
    CHECK(db.lengthMs(key, 256) == 1000u);
    CHECK_FALSE(db.lengthMs(key, 257));
    CHECK(stats.badLengths == 44);
}

TEST_CASE("song lengths: empty and garbage input")
{
    CHECK(SongLengths::parse("").empty());
    CHECK(SongLengths::parse("[Database]\r\n").empty());
    CHECK(SongLengths().lengthsMs(md5("0123456789abcdef0123456789abcdef")).empty());

    // Every byte value, including zeros and lone CRs: nothing to find, nothing to crash on.
    std::string garbage;
    for (int round = 0; round < 64; ++round) {
        for (int c = 0; c < 256; ++c) {
            garbage += static_cast<char>((c * 37 + round) & 0xFF);
        }
    }
    SongLengths::Stats stats;
    const SongLengths db = SongLengths::parse(garbage, &stats);
    CHECK(db.empty());
    CHECK(stats.badLines > 0);

    // Every prefix of a valid file parses, with at most the entries it had.
    const std::string_view full = hvscStyle;
    for (std::size_t size = 0; size <= full.size(); ++size) {
        const std::string prefix(full.substr(0, size)); // its own allocation, for ASan
        CHECK(SongLengths::parse(prefix).size() <= 3);
    }
}

TEST_CASE("song lengths: many entries stay sorted and findable")
{
    // Written in an order unrelated to the MD5s, as HVSC's file is sorted by path.
    std::string text = "[Database]\r\n";
    std::vector<Md5> keys;
    for (std::uint32_t i = 0; i < 2000; ++i) {
        Md5 key;
        const std::uint32_t mixed = i * 2654435761u;
        for (int b = 0; b < 16; ++b) {
            key.bytes[b] = static_cast<std::uint8_t>(mixed >> ((b % 4) * 8) ^ b);
        }
        keys.push_back(key);
        text += "; /T/" + std::to_string(i) + ".sid\r\n" + key.hex() + "=0:" +
                std::to_string(10 + i % 50) + " 1:00\r\n";
    }
    const SongLengths db = SongLengths::parse(text);
    REQUIRE(db.size() == keys.size());
    for (std::uint32_t i = 0; i < keys.size(); ++i) {
        CHECK(db.lengthMs(keys[i], 1) == (10 + i % 50) * 1000);
        CHECK(db.pathHint(keys[i]) == "/T/" + std::to_string(i) + ".sid");
    }
}

TEST_CASE("song lengths: loading a file")
{
    const test::TempDir dir("flipsid-songlengths");
    const std::filesystem::path file = dir / "Songlengths.md5";
    {
        std::ofstream out(file, std::ios::binary);
        out << hvscStyle;
    }

    SUBCASE("at once")
    {
        const library::SongLengthsLoad load = library::loadSongLengths(file);
        REQUIRE(load.database);
        CHECK(load.error.empty());
        CHECK(load.database->size() == 3);
        CHECK(load.stats.entries == 3);
        CHECK(load.seconds >= 0.0);
    }
    SUBCASE("a missing file")
    {
        const library::SongLengthsLoad load = library::loadSongLengths(dir / "missing.md5");
        CHECK_FALSE(load.database);
        CHECK_FALSE(load.error.empty());
    }
    SUBCASE("a folder")
    {
        const library::SongLengthsLoad load = library::loadSongLengths(dir.path());
        CHECK_FALSE(load.database);
        CHECK_FALSE(load.error.empty());
    }
    SUBCASE("on a thread of its own")
    {
        std::atomic<int> calls{0};
        library::SongLengthsLoader loader(file, [&calls] { ++calls; });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!loader.ready() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(loader.ready());
        library::SongLengthsLoad load = loader.take();
        REQUIRE(load.database);
        CHECK(load.database->size() == 3);
        // Taken once.
        CHECK_FALSE(loader.take().database);
        // onDone runs just after ready(); the destructor would wait for it anyway.
        while (calls.load() == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(calls.load() == 1);
    }
    SUBCASE("a loader destroyed before it's done waits for its thread")
    {
        for (int i = 0; i < 20; ++i) {
            library::SongLengthsLoader loader(file);
            (void)loader.take(); // nothing yet, or the result: either is fine
        }
    }

    CHECK(library::songLengthsPath("/hvsc") ==
          std::filesystem::path("/hvsc/DOCUMENTS/Songlengths.md5"));
}

} // namespace
} // namespace flipsid
