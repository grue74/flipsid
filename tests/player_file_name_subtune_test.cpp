// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A subtune in a tune's file name, "Commando.3.sid" (#208; file_name_subtune.h).

#include <flipsid/player/file_name_subtune.h>

#include <doctest/doctest.h>

namespace flipsid {
namespace {

TEST_CASE("subtuneFromFileName reads <name>.<N>.sid")
{
    CHECK(subtuneFromFileName("Commando.3.sid") == 3u);
    CHECK(subtuneFromFileName("Commando.19.sid") == 19u);
    CHECK(subtuneFromFileName("Commando.256.sid") == 256u);
    CHECK(subtuneFromFileName("Commando.03.SID") == 3u); // leading zeros, any case
    CHECK(subtuneFromFileName("Commando.003.Sid") == 3u);
    CHECK(subtuneFromFileName("a.3.sid") == 3u);
    CHECK(subtuneFromFileName("a.b.3.sid") == 3u);
    CHECK(subtuneFromFileName("a.2.3.sid") == 3u); // the last number
    CHECK(subtuneFromFileName("Mörkö ja Möhkö.7.sid") == 7u);
    CHECK(subtuneFromFileName("a b.3.sid") == 3u);
}

TEST_CASE("subtuneFromFileName passes on numbers no tune has, for the player to report")
{
    CHECK(subtuneFromFileName("a.0.sid") == 0u);
    CHECK(subtuneFromFileName("a.000.sid") == 0u);
    CHECK(subtuneFromFileName("a.999.sid") == 999u);
}

TEST_CASE("subtuneFromFileName takes the name from a path")
{
    CHECK(subtuneFromFileName("/Users/me/Music/Commando.3.sid") == 3u);
    CHECK(subtuneFromFileName("C:\\Music\\Commando.3.sid") == 3u);
    CHECK(subtuneFromFileName("C:/Music/Commando.3.sid") == 3u);
    CHECK(subtuneFromFileName("\\\\server\\share\\Commando.12.sid") == 12u);
    // A folder's number is no subtune.
    CHECK_FALSE(subtuneFromFileName("/music/Commando.3.sid/tune.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("C:\\a.3.sid\\b.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("/music/a.3.sid/").has_value());
    // The name before the number is from the file's name, not the folder's.
    CHECK_FALSE(subtuneFromFileName("/music/a/.3.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("C:\\a\\3.sid").has_value());
}

TEST_CASE("subtuneFromFileName ignores other names")
{
    CHECK_FALSE(subtuneFromFileName("").has_value());
    CHECK_FALSE(subtuneFromFileName("a.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("Commando.sid").has_value());
    CHECK_FALSE(subtuneFromFileName(".sid").has_value());
    CHECK_FALSE(subtuneFromFileName("sid").has_value());
    CHECK_FALSE(subtuneFromFileName("3.sid").has_value());  // a tune called 3
    CHECK_FALSE(subtuneFromFileName(".3.sid").has_value()); // no name before the number
    CHECK_FALSE(subtuneFromFileName("a..sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.-1.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.+1.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a. 3.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3 .sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3x.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.x3.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.0x3.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.5.x.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a 3.sid").has_value()); // Finder's "a 3.sid"
    // Only ASCII digits: Arabic-Indic three and a fullwidth three.
    CHECK_FALSE(subtuneFromFileName("a.\xD9\xA3.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.\xEF\xBC\x93.sid").has_value());
}

TEST_CASE("subtuneFromFileName needs the .sid extension, and nothing after it")
{
    CHECK_FALSE(subtuneFromFileName("a.3.psid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.rsid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.mus").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.prg").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.si").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.sidx").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.sid ").has_value());
    CHECK_FALSE(subtuneFromFileName("a.sid 2").has_value());   // a Finder duplicate
    CHECK_FALSE(subtuneFromFileName("a.3.sid 2").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.sid.bak").has_value());
    CHECK_FALSE(subtuneFromFileName("a.3.sid.sid").has_value()); // "sid" isn't a number
}

TEST_CASE("subtuneFromFileName takes 1 to 3 digits, so years and IDs aren't subtunes")
{
    CHECK(subtuneFromFileName("a.1.sid") == 1u);
    CHECK(subtuneFromFileName("a.12.sid") == 12u);
    CHECK(subtuneFromFileName("a.123.sid") == 123u);
    CHECK_FALSE(subtuneFromFileName("Tune.2024.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.0003.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.4294967296.sid").has_value());
    CHECK_FALSE(subtuneFromFileName("a.99999999999999999999999999.sid").has_value());
}

} // namespace
} // namespace flipsid
