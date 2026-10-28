// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The mixer messages (src/mixer/protocol.h): OSC encoding and parsing, the X Air fader
// law, Yamaha's level unit and RCP lines, and the fade curve.

#include <flipsid/mixer/protocol.h>

#include <doctest/doctest.h>

#include <cmath>
#include <string>

namespace flipsid::mixer {
namespace {

std::string bytes(std::initializer_list<int> values)
{
    std::string out;
    for (const int v : values) {
        out += static_cast<char>(v);
    }
    return out;
}

TEST_CASE("mixer: OSC messages are padded to 4 bytes, arguments big-endian")
{
    // "/ch/01/mix/fader" is 16 characters, so its NUL takes 4 more bytes.
    const std::string fader = oscMessage("/ch/01/mix/fader", 0.75f);
    CHECK(fader == std::string("/ch/01/mix/fader\0\0\0\0,f\0\0", 24) + bytes({0x3f, 0x40, 0x00, 0x00}));
    const std::string query = oscMessage("/ch/01/mix/fader");
    CHECK(query == std::string("/ch/01/mix/fader\0\0\0\0,\0\0\0", 24));
    const std::string level = oscMessage("/a", std::int32_t{-1000});
    CHECK(level == std::string("/a\0\0,i\0\0", 8) + bytes({0xff, 0xff, 0xfc, 0x18}));

    const auto parsed = parseOsc(fader);
    REQUIRE(parsed);
    CHECK(parsed->address == "/ch/01/mix/fader");
    REQUIRE(parsed->f);
    CHECK(*parsed->f == 0.75f);
    CHECK(!parsed->i);
    const auto parsedInt = parseOsc(level);
    REQUIRE(parsedInt);
    CHECK(parsedInt->i == -1000);
    const auto parsedQuery = parseOsc(query);
    REQUIRE(parsedQuery);
    CHECK(!parsedQuery->f);

    CHECK(!parseOsc(""));
    CHECK(!parseOsc(std::string_view("#bundle\0", 8)));
    CHECK(!parseOsc(fader.substr(0, 10))); // not a multiple of 4
    CHECK(!parseOsc(std::string("/abc", 4))); // no NUL
}

TEST_CASE("mixer: the X Air fader law, both ways")
{
    CHECK(xairFaderToDb(1.0f) == doctest::Approx(10.0f));
    CHECK(xairFaderToDb(0.75f) == doctest::Approx(0.0f));
    CHECK(xairFaderToDb(0.5f) == doctest::Approx(-10.0f));
    CHECK(xairFaderToDb(0.25f) == doctest::Approx(-30.0f));
    CHECK(xairFaderToDb(0.0625f) == doctest::Approx(-60.0f));
    CHECK(std::isinf(xairFaderToDb(0.0f)));
    CHECK(xairDbToFader(minusInfinityDb) == 0.0f);
    CHECK(xairDbToFader(-120.0f) == 0.0f);
    CHECK(xairDbToFader(20.0f) == 1.0f);
    for (float f = 0.01f; f <= 1.0f; f += 0.01f) {
        CHECK(xairDbToFader(xairFaderToDb(f)) == doctest::Approx(f).epsilon(1e-4));
    }
}

TEST_CASE("mixer: Yamaha levels and RCP lines")
{
    CHECK(yamahaLevelFromDb(-10.0f) == -1000);
    CHECK(yamahaLevelFromDb(0.0f) == 0);
    CHECK(yamahaLevelFromDb(15.0f) == 1000);
    CHECK(yamahaLevelFromDb(-138.0f) == -13800);
    CHECK(yamahaLevelFromDb(-139.0f) == -32768);
    CHECK(yamahaLevelFromDb(minusInfinityDb) == -32768);
    CHECK(dbFromYamahaLevel(-1000) == doctest::Approx(-10.0f));
    CHECK(std::isinf(dbFromYamahaLevel(-32768)));

    CHECK(rcpSetFader(3, -1000) == "set MIXER:Current/InCh/Fader/Level 2 0 -1000\n");
    CHECK(rcpGetFader(1) == "get MIXER:Current/InCh/Fader/Level 0 0\n");
    CHECK(parseRcpFader("OK get MIXER:Current/InCh/Fader/Level 2 0 -1000", 3) == -1000);
    CHECK(parseRcpFader("OK get MIXER:Current/InCh/Fader/Level 2 0 -32768\r\n", 3) == -32768);
    CHECK(parseRcpFader("OK get MIXER:Current/InCh/Fader/Level 2 0 -1000 \"-10.00\"", 3) == -1000);
    CHECK(!parseRcpFader("OK get MIXER:Current/InCh/Fader/Level 1 0 -1000", 3)); // channel 2
    CHECK(!parseRcpFader("NOTIFY set MIXER:Current/InCh/Fader/Level 2 0 -1000", 3));
    CHECK(!parseRcpFader("ERROR get UnknownAddress", 3));

    CHECK(xairFaderAddress(3) == "/ch/03/mix/fader");
    CHECK(xairFaderAddress(16) == "/ch/16/mix/fader");
    CHECK(yamahaOscFaderAddress(true, 3) == "/yosc:req/set/MIXER:Current/InCh/Fader/Level/3/1");
    CHECK(yamahaOscFaderAddress(false, 3) == "/yosc:req/get/MIXER:Current/InCh/Fader/Level/3/1");
}

TEST_CASE("mixer: kinds, names and ports")
{
    for (const MixerKind kind : {MixerKind::XAir, MixerKind::YamahaQl, MixerKind::YamahaOsc}) {
        CHECK(kindFromName(kindName(kind)) == kind);
    }
    CHECK(!kindFromName("x32"));
    CHECK(defaultPort(MixerKind::XAir) == 10024);
    CHECK(defaultPort(MixerKind::YamahaQl) == 49280);
    MixerConfig config;
    config.kind = MixerKind::YamahaQl;
    CHECK(config.effectivePort() == 49280);
    config.port = 5000;
    CHECK(config.effectivePort() == 5000);
}

TEST_CASE("mixer: the fade falls as the player's does")
{
    CHECK(fadeLevelDb(-5.0f, 1000.0, 1000.0) == -5.0f);
    // Half the time left: a quarter of the amplitude, -12 dB.
    CHECK(fadeLevelDb(-5.0f, 500.0, 1000.0) == doctest::Approx(-5.0f - 12.04f).epsilon(1e-3));
    CHECK(std::isinf(fadeLevelDb(-5.0f, 0.0, 1000.0)));
    CHECK(std::isinf(fadeLevelDb(0.0f, 10.0, 0.0)));
}

} // namespace
} // namespace flipsid::mixer
