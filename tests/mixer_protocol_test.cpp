// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The mixer messages (src/mixer/protocol.h): OSC encoding and parsing, the X Air fader
// law, and the fade curve.

#include <flipsid/mixer/protocol.h>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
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

TEST_CASE("mixer: X Air fader addresses")
{
    CHECK(xairFaderAddress(3) == "/ch/03/mix/fader");
    CHECK(xairFaderAddress(16) == "/ch/16/mix/fader");
}

TEST_CASE("mixer: kinds, names and ports")
{
    CHECK(kindFromName(kindName(MixerKind::XAir)) == MixerKind::XAir);
    CHECK(!kindFromName("x32"));
    CHECK(!kindFromName("yamaha-ql")); // dropped before it was tried
    CHECK(defaultPort(MixerKind::XAir) == 10024);
    MixerConfig config;
    CHECK(config.effectivePort() == 10024);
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

// A "/meters/0" packet as the XR18 sends it: the blob's count and values little-endian.
std::string channelMeters(std::initializer_list<std::int16_t> values)
{
    std::string blob;
    const auto count = static_cast<std::uint32_t>(values.size());
    for (int shift = 0; shift < 32; shift += 8) {
        blob += static_cast<char>(count >> shift);
    }
    for (const std::int16_t v : values) {
        blob += static_cast<char>(static_cast<std::uint16_t>(v) & 0xff);
        blob += static_cast<char>(static_cast<std::uint16_t>(v) >> 8);
    }
    const auto size = static_cast<std::uint32_t>(blob.size());
    std::string packet = std::string("/meters/0\0\0\0,b\0\0", 16) +
                         bytes({int(size >> 24), int(size >> 16 & 0xff), int(size >> 8 & 0xff), int(size & 0xff)});
    packet += blob;
    while (packet.size() % 4 != 0) {
        packet += '\0';
    }
    return packet;
}

TEST_CASE("mixer: X Air channel meters, asked for and read")
{
    CHECK(xairMeterRequest(1) == std::string("/meters\0,si\0/meters/0\0\0\0", 24) + bytes({0, 0, 0, 0}));
    CHECK(xairMeterRequest(16).substr(24) == bytes({0, 0, 0, 15}));

    // -18.7 dB in, -25.3 dB after a fader at -6.6 dB, as read on 2026-10-30.
    const auto reply = parseOsc(channelMeters({-4787, -4787, 0, 0, -6477, -6477, -4864, -4864}));
    REQUIRE(reply);
    CHECK(reply->blob.size() == 20);
    const auto meters = parseXairChannelMeters(*reply);
    REQUIRE(meters);
    CHECK(meters->inDb == doctest::Approx(-18.7).epsilon(0.001));
    CHECK(meters->outDb == doctest::Approx(-25.3).epsilon(0.001));

    // Nothing there (-128 dB) and the noise floor (about -100) both read as -inf.
    const auto quiet = parseXairChannelMeters(*parseOsc(channelMeters({-25600, 0, 0, 0, -25856, 0, 0, 0})));
    REQUIRE(quiet);
    CHECK(std::isinf(quiet->inDb));
    CHECK(std::isinf(quiet->outDb));

    // Too short, or another meter set: not a channel's.
    CHECK_FALSE(parseXairChannelMeters(*parseOsc(channelMeters({-4787, -4787}))));
    auto other = *reply;
    other.address = "/meters/1";
    CHECK_FALSE(parseXairChannelMeters(other));
}

} // namespace
} // namespace flipsid::mixer
