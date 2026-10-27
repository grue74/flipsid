// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The HardSID 4U's wire format (DESIGN §7.3, "Protocol as we will implement it"), on
// hand-made byte vectors: delay words with the 4-cycle floor, the 6-cycle floor of a
// write's delay and their repayment, the package shapes, the two command blocks and the
// status block. No USB anywhere. The
// expected bytes follow the documented protocol, which wasn't tested on a device yet.

#include <flipsid/hardsid/protocol.h>
#include <flipsid/sidout/sequences.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <random>
#include <span>
#include <vector>

namespace flipsid {
namespace {

using hardsid::Package;
using hardsid::PackageEncoder;
using hardsid::PackageInfo;
using hardsid::PackageShape;
using sidout::delayOp;
using sidout::DeviceOp;
using sidout::writeOp;

// A package that starts with these bytes and is zero after them.
Package packageOf(std::initializer_list<std::uint8_t> head)
{
    Package package{};
    std::copy(head.begin(), head.end(), package.begin());
    return package;
}

Package packageOf(const std::vector<std::uint8_t>& head)
{
    Package package{};
    std::copy(head.begin(), head.end(), package.begin());
    return package;
}

// One op into a fresh shape A encoder, and the package that makes.
struct Single {
    std::optional<PackageInfo> info;
    Package package{};
    std::uint64_t debt = 0;
};

Single encodeOne(const DeviceOp& op)
{
    PackageEncoder encoder(PackageShape::A);
    Single single;
    REQUIRE(encoder.add(op));
    single.info = encoder.take(single.package);
    single.debt = encoder.debt();
    return single;
}

// --- A reference decoder: what a device would make of the packages ----------------------

struct TimedWrite {
    std::uint64_t at = 0;
    std::uint8_t socket = 0, reg = 0, value = 0;
    bool operator==(const TimedWrite&) const = default;
};

struct Timeline {
    std::uint64_t now = 0;
    std::vector<TimedWrite> writes;
};

struct Layout {
    std::size_t words = 0;      // before the end marker
    std::size_t writes = 0;
    std::uint64_t cycles = 0;
    bool endMarker = false;
    bool zeroAfterMarker = true;
    bool wellFormed = true;     // only words we may send, and no EE word under 4 cycles
};

Layout decode(const Package& package, Timeline& timeline)
{
    Layout layout;
    for (std::size_t word = 0; word < hardsid::wordsPerPackage; ++word) {
        const std::uint8_t data = package[2 * word];
        const std::uint8_t command = package[2 * word + 1];
        if (data == 0xFF && command == 0xFF) {
            layout.endMarker = true;
            for (std::size_t at = 2 * word + 2; at < package.size(); ++at) {
                layout.zeroAfterMarker = layout.zeroAfterMarker && package[at] == 0;
            }
            break;
        }
        if (command == 0xEE) {
            layout.wellFormed = layout.wellFormed && data >= 4;
            timeline.now += data;
            layout.cycles += data;
        } else if (command == 0xEF) {
            layout.wellFormed = layout.wellFormed && data >= 1;
            timeline.now += static_cast<std::uint64_t>(data) << 8;
            layout.cycles += static_cast<std::uint64_t>(data) << 8;
        } else if (command < 0x80 && (command & 0x1F) <= 0x18) {
            timeline.writes.push_back({timeline.now, static_cast<std::uint8_t>(command >> 5),
                                       static_cast<std::uint8_t>(command & 0x1F), data});
            ++layout.writes;
        } else {
            layout.wellFormed = false;
        }
        ++layout.words;
    }
    return layout;
}

// Everything the shape promises about one package.
bool shapeHolds(PackageShape shape, const Layout& layout)
{
    if (!layout.wellFormed || layout.words == 0) {
        return false;  // an empty package would start with FF FF
    }
    switch (shape) {
    case PackageShape::A:
        return layout.words <= hardsid::shapeAMaxWords && layout.endMarker && layout.zeroAfterMarker;
    case PackageShape::B:
        return layout.words == hardsid::wordsPerPackage && !layout.endMarker;
    case PackageShape::Stream:
        // The marker is never the last word: a zero word follows it, as in shape A.
        return layout.words == hardsid::wordsPerPackage
                   ? !layout.endMarker
                   : layout.words <= hardsid::shapeAMaxWords && layout.endMarker
                         && layout.zeroAfterMarker;
    }
    return false;
}

// --- Constants --------------------------------------------------------------------------

TEST_CASE("hardsid: identity, endpoints and ring geometry")
{
    CHECK(hardsid::vendorId == 0x6581);
    CHECK(hardsid::productId4U == 0x8580);
    CHECK(hardsid::productIdUPlay == 0x8581);
    CHECK(hardsid::productIdUno == 0x8582);
    CHECK(hardsid::endpointOut == 0x02);
    CHECK(hardsid::endpointIn == 0x81);
    CHECK(hardsid::usbPacketSize == 64);
    CHECK(hardsid::packageSize == 512);
    CHECK(hardsid::wordsPerPackage == 256);
    CHECK(hardsid::shapeAMaxWords == 254);
    CHECK(hardsid::vendorTransferSize == 2048);
    CHECK(hardsid::ringSize == 8192);
    CHECK(hardsid::ringPackages == 16);
    CHECK(hardsid::ringBase + hardsid::ringSize - hardsid::packageSize == 0x3E00);
    CHECK(hardsid::statusSize == 64);
    CHECK(hardsid::transferTimeoutMs == 250);
    CHECK(hardsid::pollTimeoutMs == 500);
    CHECK(sizeof(Package) == 512);
}

// --- Words ------------------------------------------------------------------------------

TEST_CASE("hardsid: a write is data, then (socket << 5) | register")
{
    CHECK(hardsid::writeCommand(0, 0x00) == 0x00);
    CHECK(hardsid::writeCommand(1, 0x04) == 0x24);
    CHECK(hardsid::writeCommand(3, 0x18) == 0x78);

    CHECK(encodeOne(writeOp(0, 3, 0x18, 0x0F)).package == packageOf({0x0F, 0x78, 0xFF, 0xFF}));
    CHECK(encodeOne(writeOp(0, 1, 0x04, 0x41)).package == packageOf({0x41, 0x24, 0xFF, 0xFF}));
    CHECK(encodeOne(writeOp(0, 0, 0x00, 0x00)).package == packageOf({0x00, 0x00, 0xFF, 0xFF}));
    // The delay comes first.
    CHECK(encodeOne(writeOp(8, 2, 0x12, 0xFF)).package == packageOf({0x08, 0xEE, 0xFF, 0x52, 0xFF, 0xFF}));

    // No write's command can be one of the three special ones.
    for (std::uint8_t socket = 0; socket < 4; ++socket) {
        for (std::uint8_t reg = 0; reg <= 0x18; ++reg) {
            const std::uint8_t command = hardsid::writeCommand(socket, reg);
            CHECK(command < 0x80);
            CHECK((command >> 5) == socket);
            CHECK((command & 0x1F) == reg);
        }
    }
}

TEST_CASE("hardsid: delay words")
{
    struct Case {
        std::uint32_t delay;
        std::vector<std::uint8_t> words;
        std::uint64_t debt;
    };
    const std::vector<Case> cases = {
        {4, {0x04, 0xEE}, 0},
        {5, {0x05, 0xEE}, 0},
        {255, {0xFF, 0xEE}, 0},
        {256, {0x01, 0xEF}, 0},
        {0x0104, {0x01, 0xEF, 0x04, 0xEE}, 0},
        {0x1234, {0x12, 0xEF, 0x34, 0xEE}, 0},
        {0x4C1E, {0x4C, 0xEF, 0x1E, 0xEE}, 0},
        {0x4C00, {0x4C, 0xEF}, 0},
        {0xFF00, {0xFF, 0xEF}, 0},
        {65'535, {0xFF, 0xEF, 0xFF, 0xEE}, 0},
        // Above one pair: FF EF words of 65,280 cycles, which always leave 256 or more.
        {65'536, {0xFF, 0xEF, 0x01, 0xEF}, 0},
        {65'540, {0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE}, 0},
        {0x1'FFFF, {0xFF, 0xEF, 0xFF, 0xEF, 0x01, 0xEF, 0xFF, 0xEE}, 0},
        {0x2'0000, {0xFF, 0xEF, 0xFF, 0xEF, 0x02, 0xEF}, 0},
        {200'000, {0xFF, 0xEF, 0xFF, 0xEF, 0xFF, 0xEF, 0x10, 0xEF, 0x40, 0xEE}, 0},
        // The floor: 1-3 cycles are sent as 4, also as the low word of a pair.
        {1, {0x04, 0xEE}, 3},
        {2, {0x04, 0xEE}, 2},
        {3, {0x04, 0xEE}, 1},
        {0x0101, {0x01, 0xEF, 0x04, 0xEE}, 3},
        {0x0102, {0x01, 0xEF, 0x04, 0xEE}, 2},
        {0x0103, {0x01, 0xEF, 0x04, 0xEE}, 1},
        {0xFF02, {0xFF, 0xEF, 0x04, 0xEE}, 2},
        {65'537, {0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE}, 3},
    };
    for (const Case& c : cases) {
        CAPTURE(c.delay);
        const Single single = encodeOne(delayOp(c.delay));
        std::vector<std::uint8_t> expected = c.words;
        expected.insert(expected.end(), {0xFF, 0xFF});
        CHECK(single.package == packageOf(expected));
        REQUIRE(single.info);
        CHECK(single.info->words == c.words.size() / 2);
        CHECK(single.info->writes == 0);
        // What the device waits is what was asked plus what the floor added.
        CHECK(single.info->cycles == c.delay + c.debt);
        CHECK(single.debt == c.debt);

        Timeline timeline;
        const Layout layout = decode(single.package, timeline);
        CHECK(shapeHolds(PackageShape::A, layout));
        CHECK(layout.cycles == c.delay + c.debt);
    }
}

TEST_CASE("hardsid: a write's delay is never under 6 cycles")
{
    // Measured: the unit takes 6 cycles for a delay of 4 or 5 and its write, so that is
    // what goes out, and the difference is on the books.
    REQUIRE(hardsid::minWriteDelay == 6);
    struct Case {
        std::uint32_t delay;
        std::vector<std::uint8_t> words;
        std::uint64_t debt;
    };
    const std::vector<Case> cases = {
        {1, {0x06, 0xEE}, 5},
        {2, {0x06, 0xEE}, 4},
        {3, {0x06, 0xEE}, 3},
        {4, {0x06, 0xEE}, 2},
        {5, {0x06, 0xEE}, 1},
        {6, {0x06, 0xEE}, 0},
        {7, {0x07, 0xEE}, 0},
        {255, {0xFF, 0xEE}, 0},
        {256, {0x01, 0xEF}, 0},
        // Only the whole delay counts: 04 EE after an EF word is exact on the unit.
        {0x0104, {0x01, 0xEF, 0x04, 0xEE}, 0},
        {0x0105, {0x01, 0xEF, 0x05, 0xEE}, 0},
        // The EE word's own floor is still 4.
        {0x0102, {0x01, 0xEF, 0x04, 0xEE}, 2},
        {65'540, {0xFF, 0xEF, 0x01, 0xEF, 0x04, 0xEE}, 0},
    };
    for (const Case& c : cases) {
        CAPTURE(c.delay);
        const Single single = encodeOne(writeOp(c.delay, 2, 0x18, 0x0F));
        std::vector<std::uint8_t> expected = c.words;
        expected.insert(expected.end(), {0x0F, 0x58, 0xFF, 0xFF});
        CHECK(single.package == packageOf(expected));
        REQUIRE(single.info);
        CHECK(single.info->words == c.words.size() / 2 + 1);
        CHECK(single.info->writes == 1);
        CHECK(single.info->cycles == c.delay + c.debt);
        CHECK(single.debt == c.debt);
    }

    // With no write after it a delay word is exact from 4: nothing is added.
    for (const std::uint32_t delay : {4u, 5u}) {
        CAPTURE(delay);
        const Single single = encodeOne(delayOp(delay));
        CHECK(single.package == packageOf({static_cast<std::uint8_t>(delay), 0xEE, 0xFF, 0xFF}));
        CHECK(single.debt == 0);
    }

    // A write the wire can't carry leaves its delay as it was sent: 6, and 3 owed.
    const Single dropped = encodeOne(writeOp(3, 4, 0x00, 0x01));
    CHECK(dropped.package == packageOf({0x06, 0xEE, 0xFF, 0xFF}));
    CHECK(dropped.debt == 3);
}

TEST_CASE("hardsid: a delay of 0 sends nothing")
{
    PackageEncoder encoder;
    Package package = packageOf({0xAB});
    CHECK(encoder.add(delayOp(0)));
    CHECK(encoder.empty());
    CHECK_FALSE(encoder.take(package));
    CHECK(package == packageOf({0xAB}));

    // Between two writes too.
    CHECK(encoder.add(writeOp(0, 2, 0x00, 0x11)));
    CHECK(encoder.add(writeOp(0, 2, 0x01, 0x22)));
    REQUIRE(encoder.take(package));
    CHECK(package == packageOf({0x11, 0x40, 0x22, 0x41, 0xFF, 0xFF}));
}

TEST_CASE("hardsid: the floor's padding is repaid from later delays")
{
    PackageEncoder encoder;
    Package package{};

    SUBCASE("at once, when the next delay has the room")
    {
        encoder.add(writeOp(2, 0, 0x00, 0xA1));   // sent as 6: 4 owed
        CHECK(encoder.debt() == 4);
        encoder.add(writeOp(10, 0, 0x01, 0xA2));  // 10 - 4
        CHECK(encoder.debt() == 0);
        encoder.add(writeOp(10, 0, 0x02, 0xA3));  // nothing owed any more
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(package == packageOf({0x06, 0xEE, 0xA1, 0x00, 0x06, 0xEE, 0xA2, 0x01, 0x0A, 0xEE,
                                    0xA3, 0x02, 0xFF, 0xFF}));
        CHECK(info->cycles == 22);
        CHECK(info->writes == 3);
    }

    SUBCASE("never below 6 cycles before a write: the gap between two writes stays legal")
    {
        encoder.add(writeOp(1, 0, 0x00, 0xA1));    // 5 owed
        encoder.add(writeOp(7, 0, 0x01, 0xA2));    // can give 1
        CHECK(encoder.debt() == 4);
        encoder.add(writeOp(6, 0, 0x02, 0xA3));    // can give nothing
        encoder.add(writeOp(0, 0, 0x03, 0xA4));    // nor can no delay at all
        CHECK(encoder.debt() == 4);
        encoder.add(writeOp(100, 0, 0x04, 0xA5));  // the rest
        CHECK(encoder.debt() == 0);
        REQUIRE(encoder.take(package));
        CHECK(package == packageOf({0x06, 0xEE, 0xA1, 0x00, 0x06, 0xEE, 0xA2, 0x01, 0x06, 0xEE,
                                    0xA3, 0x02, 0xA4, 0x03, 0x60, 0xEE, 0xA5, 0x04, 0xFF, 0xFF}));
    }

    SUBCASE("a delay with no write gives down to 4 cycles, a write's delay down to 6")
    {
        encoder.add(writeOp(1, 0, 0x00, 0xA1));  // 5 owed
        encoder.add(delayOp(7));                 // gives 3
        CHECK(encoder.debt() == 2);
        encoder.add(delayOp(4));                 // can give nothing
        CHECK(encoder.debt() == 2);
        encoder.add(writeOp(7, 0, 0x01, 0xA2));  // gives 1
        CHECK(encoder.debt() == 1);
        encoder.add(writeOp(5, 0, 0x02, 0xA3));  // under its floor itself: 1 more owed
        CHECK(encoder.debt() == 2);
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(package == packageOf({0x06, 0xEE, 0xA1, 0x00, 0x04, 0xEE, 0x04, 0xEE, 0x06, 0xEE,
                                    0xA2, 0x01, 0x06, 0xEE, 0xA3, 0x02, 0xFF, 0xFF}));
        CHECK(info->cycles == 1 + 7 + 4 + 7 + 5 + 2);
    }

    SUBCASE("debts add up, and a repaid delay is floored again if it must be")
    {
        encoder.add(delayOp(0x0102));  // 01 EF 04 EE: 2 owed
        encoder.add(delayOp(3));       // 04 EE: 3 owed
        CHECK(encoder.debt() == 3);
        encoder.add(delayOp(0x0305));  // less 3 is 0x0302: 03 EF 04 EE, 2 owed again
        CHECK(encoder.debt() == 2);
        encoder.add(delayOp(0x0306));  // less 2 is 0x0304: exact
        CHECK(encoder.debt() == 0);
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(package == packageOf({0x01, 0xEF, 0x04, 0xEE, 0x04, 0xEE, 0x03, 0xEF, 0x04, 0xEE,
                                    0x03, 0xEF, 0x04, 0xEE, 0xFF, 0xFF}));
        CHECK(info->cycles == 0x0102 + 3 + 0x0305 + 0x0306);
    }

    SUBCASE("across packages")
    {
        encoder.add(writeOp(3, 1, 0x00, 0x01));
        REQUIRE(encoder.take(package));
        CHECK(encoder.debt() == 3);
        encoder.add(writeOp(50, 1, 0x01, 0x02));
        REQUIRE(encoder.take(package));
        CHECK(package == packageOf({0x2F, 0xEE, 0x02, 0x21, 0xFF, 0xFF}));
        CHECK(encoder.debt() == 0);
    }
}

TEST_CASE("hardsid: a write the wire can't carry keeps its delay and is counted")
{
    PackageEncoder encoder;
    Package package{};
    CHECK_FALSE(sidout::isValid(writeOp(0, 4, 0x00, 0)));
    CHECK_FALSE(sidout::isValid(writeOp(0, 0, 0x19, 0)));
    // Socket 7, register $0E would read as a delay command; register $1F on socket 7 as
    // the end marker's command.
    CHECK(encoder.add(writeOp(16, 7, 0x0E, 0x99)));
    CHECK(encoder.add(writeOp(16, 7, 0x1F, 0xFF)));
    CHECK(encoder.add(writeOp(16, 0, 0x19, 0x99)));
    CHECK(encoder.add(writeOp(16, 3, 0x18, 0x0F)));
    CHECK(encoder.rejected() == 3);
    const auto info = encoder.take(package);
    REQUIRE(info);
    CHECK(package == packageOf({0x10, 0xEE, 0x10, 0xEE, 0x10, 0xEE, 0x10, 0xEE, 0x0F, 0x78, 0xFF, 0xFF}));
    CHECK(info->writes == 1);
    CHECK(info->cycles == 64);
}

// --- Shape A ----------------------------------------------------------------------------

// Zero-delay writes with a recognisable value in each.
DeviceOp numberedWrite(std::size_t index)
{
    return writeOp(0, static_cast<std::uint8_t>(index % 4), static_cast<std::uint8_t>(index % 25),
                   static_cast<std::uint8_t>(index * 7 + 1));
}

std::vector<std::uint8_t> numberedWriteBytes(std::size_t first, std::size_t count)
{
    std::vector<std::uint8_t> bytes;
    for (std::size_t index = first; index < first + count; ++index) {
        bytes.push_back(static_cast<std::uint8_t>(index * 7 + 1));
        bytes.push_back(static_cast<std::uint8_t>(((index % 4) << 5) | (index % 25)));
    }
    return bytes;
}

TEST_CASE("hardsid: shape A holds 254 words, then FF FF and zeros")
{
    PackageEncoder encoder(PackageShape::A);
    Package package{};
    for (std::size_t i = 0; i < 254; ++i) {
        REQUIRE(encoder.add(numberedWrite(i)));
    }
    CHECK(encoder.words() == 254);
    CHECK_FALSE(encoder.full());
    // One more is accepted and held for the next package; then it says full.
    CHECK(encoder.add(numberedWrite(254)));
    CHECK(encoder.full());
    CHECK_FALSE(encoder.add(numberedWrite(255)));
    CHECK(encoder.words() == 254);

    auto info = encoder.take(package);
    REQUIRE(info);
    CHECK(*info == PackageInfo{254, 254, 0});
    std::vector<std::uint8_t> expected = numberedWriteBytes(0, 254);
    expected.insert(expected.end(), {0xFF, 0xFF, 0x00, 0x00});
    REQUIRE(expected.size() == 512);
    CHECK(package == packageOf(expected));

    // The held write opened the next package.
    CHECK_FALSE(encoder.full());
    CHECK(encoder.words() == 1);
    CHECK(encoder.add(numberedWrite(255)));
    info = encoder.take(package);
    REQUIRE(info);
    CHECK(*info == PackageInfo{2, 2, 0});
    expected = numberedWriteBytes(254, 2);
    expected.insert(expected.end(), {0xFF, 0xFF});
    CHECK(package == packageOf(expected));
    CHECK_FALSE(encoder.take(package));
}

TEST_CASE("hardsid: add() of a span stops at a full package")
{
    std::vector<DeviceOp> ops;
    for (std::size_t i = 0; i < 300; ++i) {
        ops.push_back(numberedWrite(i));
    }
    PackageEncoder encoder(PackageShape::A);
    Package package{};
    CHECK(encoder.add(ops) == 255);  // 254 in the package and one held
    REQUIRE(encoder.take(package));
    CHECK(encoder.add(std::span<const DeviceOp>(ops).subspan(255)) == 45);
    const auto info = encoder.take(package);
    REQUIRE(info);
    CHECK(info->words == 46);
}

TEST_CASE("hardsid: a hi/lo delay pair never straddles two packages")
{
    Package first{};
    Package second{};

    // 253 words in, so one word of room, in shape A.
    const auto fillTo253 = [](PackageEncoder& encoder) {
        for (std::size_t i = 0; i < 253; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
    };
    const auto lastWord = [](const Package& package, std::size_t word) {
        return std::array<std::uint8_t, 2>{package[2 * word], package[2 * word + 1]};
    };
    using Word = std::array<std::uint8_t, 2>;

    SUBCASE("0x1234: one EE word here, the rest as its own pair in the next")
    {
        PackageEncoder encoder(PackageShape::A);
        fillTo253(encoder);
        CHECK(encoder.add(writeOp(0x1234, 3, 0x18, 0x0F)));
        CHECK(encoder.full());
        CHECK(encoder.heldCycles() == 0x1234 - 255);
        auto info = encoder.take(first);
        REQUIRE(info);
        CHECK(*info == PackageInfo{254, 253, 255});
        CHECK(lastWord(first, 253) == Word{0xFF, 0xEE});
        CHECK(lastWord(first, 254) == Word{0xFF, 0xFF});

        CHECK(encoder.heldCycles() == 0);
        info = encoder.take(second);
        REQUIRE(info);
        // 0x1234 - 255 = 0x1135.
        CHECK(second == packageOf({0x11, 0xEF, 0x35, 0xEE, 0x0F, 0x78, 0xFF, 0xFF}));
        CHECK(*info == PackageInfo{3, 1, 0x1135});
        CHECK(encoder.debt() == 0);
    }

    SUBCASE("257-259: both parts stay at 4 cycles or more, and nothing is owed")
    {
        for (const std::uint32_t delay : {257u, 258u, 259u, 260u}) {
            CAPTURE(delay);
            PackageEncoder encoder(PackageShape::A);
            fillTo253(encoder);
            CHECK(encoder.add(delayOp(delay)));
            REQUIRE(encoder.take(first));
            const Word expected{static_cast<std::uint8_t>(std::min(delay - 4, 255u)), 0xEE};
            CHECK(lastWord(first, 253) == expected);
            REQUIRE(encoder.take(second));
            CHECK(second == packageOf({static_cast<std::uint8_t>(delay - expected[0]), 0xEE, 0xFF, 0xFF}));
            CHECK(encoder.debt() == 0);
        }
    }

    SUBCASE("a delay of one word still goes into the last slot")
    {
        struct Case {
            std::uint32_t delay;
            Word word;
        };
        for (const Case& c : {Case{0x0200, {0x02, 0xEF}}, Case{100, {0x64, 0xEE}}, Case{2, {0x06, 0xEE}}}) {
            CAPTURE(c.delay);
            PackageEncoder encoder(PackageShape::A);
            fillTo253(encoder);
            CHECK(encoder.add(writeOp(c.delay, 3, 0x18, 0x0F)));
            CHECK(encoder.heldCycles() == 0);
            REQUIRE(encoder.take(first));
            CHECK(lastWord(first, 253) == c.word);
            // Its write opens the next package.
            REQUIRE(encoder.take(second));
            CHECK(second == packageOf({0x0F, 0x78, 0xFF, 0xFF}));
        }
    }

    SUBCASE("with two words of room the pair fits")
    {
        PackageEncoder encoder(PackageShape::A);
        for (std::size_t i = 0; i < 252; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
        CHECK(encoder.add(writeOp(0x1234, 3, 0x18, 0x0F)));
        REQUIRE(encoder.take(first));
        CHECK(lastWord(first, 252) == Word{0x12, 0xEF});
        CHECK(lastWord(first, 253) == Word{0x34, 0xEE});
        REQUIRE(encoder.take(second));
        CHECK(second == packageOf({0x0F, 0x78, 0xFF, 0xFF}));
    }

    SUBCASE("shape B: the same in its last slot, word 255")
    {
        PackageEncoder encoder(PackageShape::B);
        for (std::size_t i = 0; i < 255; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
        CHECK(encoder.add(writeOp(0x1234, 3, 0x18, 0x0F)));
        const auto info = encoder.take(first);
        REQUIRE(info);
        CHECK(*info == PackageInfo{256, 255, 255});
        CHECK(lastWord(first, 255) == Word{0xFF, 0xEE});
        CHECK(encoder.words() == 3);  // 11 EF 35 EE and the write
    }

    SUBCASE("a delay too long for a whole package carries on in the next")
    {
        // 254 FF EF words fill a shape A package: 16.6 s. Nothing real does this.
        const std::uint32_t delay = 254u * 0xFF00u + 0xFF00u + 0x0204u;
        PackageEncoder encoder(PackageShape::A);
        CHECK(encoder.add(writeOp(delay, 0, 0x00, 0x55)));
        CHECK(encoder.full());
        auto info = encoder.take(first);
        REQUIRE(info);
        CHECK(*info == PackageInfo{254, 0, 254u * 0xFF00u});
        info = encoder.take(second);
        REQUIRE(info);
        CHECK(second == packageOf({0xFF, 0xEF, 0x02, 0xEF, 0x04, 0xEE, 0x55, 0x00, 0xFF, 0xFF}));
    }
}

// --- Shape B ----------------------------------------------------------------------------

TEST_CASE("hardsid: shape B is always 256 words with no FF FF")
{
    PackageEncoder encoder(PackageShape::B);
    Package package{};

    SUBCASE("a full package is sent as it is")
    {
        for (std::size_t i = 0; i < 256; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(*info == PackageInfo{256, 256, 0});
        CHECK(package == packageOf(numberedWriteBytes(0, 256)));
        CHECK_FALSE(encoder.take(package));
    }

    SUBCASE("1,024 cycles are 256 words of 4")
    {
        encoder.add(delayOp(1024));
        const auto info = encoder.take(package);
        REQUIRE(info);
        std::vector<std::uint8_t> expected;
        for (int i = 0; i < 256; ++i) {
            expected.insert(expected.end(), {0x04, 0xEE});
        }
        CHECK(package == packageOf(expected));
        CHECK(*info == PackageInfo{256, 0, 1024});
        CHECK(encoder.debt() == 0);
    }

    SUBCASE("a 15 ms filler: split into words of 4 or more, the same 15,000 cycles")
    {
        encoder.add(delayOp(15'000));  // 3A EF 98 EE before the fill
        const auto info = encoder.take(package);
        REQUIRE(info);
        // 0x36 * 256 + 0xA0 + 254 * 4 = 15,000.
        std::vector<std::uint8_t> expected = {0x36, 0xEF, 0xA0, 0xEE};
        for (int i = 0; i < 254; ++i) {
            expected.insert(expected.end(), {0x04, 0xEE});
        }
        CHECK(package == packageOf(expected));
        CHECK(*info == PackageInfo{256, 0, 15'000});
        CHECK(encoder.debt() == 0);
    }

    SUBCASE("the fill comes from the last delays: the front stays as written")
    {
        encoder.add(delayOp(4));  // the throwaway first delay of an epoch
        encoder.add(writeOp(8, 2, 0x04, 0x41));
        encoder.add(writeOp(300, 2, 0x0B, 0x11));
        encoder.add(delayOp(5000));  // the filler: 13 EF 88 EE before the fill
        const auto info = encoder.take(package);
        REQUIRE(info);
        // 248 words to add: the 0x88 gives 33 (34 words of 4), the 13 EF the other 215
        // (0x0F * 256 + 0xA8 + 214 * 4 = 4,864).
        std::vector<std::uint8_t> expected = {0x04, 0xEE, 0x08, 0xEE, 0x41, 0x44, 0x01, 0xEF,
                                              0x2C, 0xEE, 0x11, 0x4B, 0x0F, 0xEF, 0xA8, 0xEE};
        for (int i = 0; i < 214 + 34; ++i) {
            expected.insert(expected.end(), {0x04, 0xEE});
        }
        REQUIRE(expected.size() == 512);
        CHECK(package == packageOf(expected));
        CHECK(*info == PackageInfo{256, 2, 4 + 8 + 300 + 5000});
        CHECK(encoder.debt() == 0);
    }

    SUBCASE("too little delay to split: 4-cycle words on credit, repaid later")
    {
        encoder.add(writeOp(0, 3, 0x18, 0x0F));
        auto info = encoder.take(package);
        REQUIRE(info);
        std::vector<std::uint8_t> expected = {0x0F, 0x78};
        for (int i = 0; i < 255; ++i) {
            expected.insert(expected.end(), {0x04, 0xEE});
        }
        CHECK(package == packageOf(expected));
        CHECK(*info == PackageInfo{256, 1, 1020});
        CHECK(encoder.debt() == 1020);

        // The next delay pays for it, down to a write's floor.
        encoder.add(writeOp(1000, 3, 0x18, 0x00));
        CHECK(encoder.debt() == 1020 - (1000 - hardsid::minWriteDelay));
        encoder.add(writeOp(2048, 3, 0x18, 0x0F));
        CHECK(encoder.debt() == 0);
        info = encoder.take(package);
        REQUIRE(info);
        // 06 EE, the write, then 2,022 and the write (07 EF E6 EE before the fill splits
        // it); 251 words to add.
        CHECK(package[0] == 0x06);
        CHECK(package[1] == 0xEE);
        CHECK(package[2] == 0x00);
        CHECK(package[3] == 0x78);
        CHECK(info->cycles == 6 + 2022);
        CHECK(encoder.debt() == 0);
    }
}

TEST_CASE("hardsid: shape B's fill is exact for any room and any delay")
{
    // `writes` words taken, then one delay: the fill has to make 256 - writes delay words
    // of it. Every whole 4 cycles of the delay can be a word; the words still missing
    // are lent.
    std::size_t packages = 0;
    std::size_t tooLong = 0;
    std::size_t bad = 0;
    const auto run = [&](std::size_t writes, std::uint32_t delay) {
        PackageEncoder encoder(PackageShape::B);
        for (std::size_t i = 0; i < writes; ++i) {
            encoder.add(numberedWrite(i));
        }
        encoder.add(delayOp(delay));
        if (encoder.full()) {
            ++tooLong;  // the delay didn't fit the room: not a fill
            return;
        }
        const std::uint64_t floorDebt = encoder.debt();
        Package package{};
        const auto info = encoder.take(package);
        Timeline timeline;
        const Layout layout = decode(package, timeline);
        const std::uint64_t sent = delay + floorDebt;
        const std::uint64_t delayWords = 256 - writes;
        const std::uint64_t lent = sent / 4 >= delayWords ? 0 : 4 * (delayWords - sent / 4);
        const bool ok = info && shapeHolds(PackageShape::B, layout) && layout.writes == writes
            && layout.cycles == sent + lent && info->cycles == layout.cycles
            && encoder.debt() == floorDebt + lent && encoder.heldCycles() == 0 && encoder.empty();
        ++packages;
        bad += ok ? 0 : 1;
        if (!ok && bad <= 10) {
            MESSAGE("writes " << writes << ", delay " << delay);
        }
    };
    for (std::size_t writes = 0; writes <= 254; writes += (writes < 16 || writes > 236) ? 1 : 9) {
        for (std::uint32_t delay = 1; delay <= 1100; ++delay) {
            run(writes, delay);
        }
        for (std::uint32_t high = 1; high <= 255; high += 2) {
            for (const std::uint32_t low : {0u, 1u, 3u, 4u, 5u, 0x80u, 0xFCu, 0xFFu}) {
                run(writes, (high << 8) | low);
            }
        }
        for (const std::uint32_t delay : {65'536u, 65'537u, 70'000u, 131'072u, 200'000u, 1'000'003u}) {
            run(writes, delay);
        }
    }
    CHECK(packages > 100'000);
    // Only the delays above one pair, in the last two or three words of room.
    CHECK(tooLong < 40);
    CHECK(bad == 0);
}

// --- The vendor's way -------------------------------------------------------------------

TEST_CASE("hardsid: full Stream packages make the vendor's 2,048-byte transfer")
{
    PackageEncoder encoder(PackageShape::Stream);
    std::vector<std::uint8_t> transfer;
    Package package{};
    // 1,030 writes, each after a 16-cycle delay: 2,060 words.
    std::vector<std::uint8_t> expected;
    for (std::size_t i = 0; i < 1030; ++i) {
        DeviceOp op = numberedWrite(i);
        op.delay = 16;
        while (!encoder.add(op)) {
            const auto info = encoder.take(package);
            REQUIRE(info);
            CHECK(*info == PackageInfo{256, 128, 128 * 16});
            transfer.insert(transfer.end(), package.begin(), package.end());
        }
        expected.insert(expected.end(), {0x10, 0xEE});
        const std::vector<std::uint8_t> write = numberedWriteBytes(i, 1);
        expected.insert(expected.end(), write.begin(), write.end());
    }
    // Eight full packages, two transfers, with no FF FF anywhere in them.
    REQUIRE(transfer.size() == 2 * hardsid::vendorTransferSize);
    CHECK(std::equal(transfer.begin(), transfer.end(), expected.begin()));

    // The flush: the part-filled rest ends with FF FF and zeros.
    const auto info = encoder.take(package);
    REQUIRE(info);
    CHECK(*info == PackageInfo{12, 6, 6 * 16});
    std::vector<std::uint8_t> tail(expected.begin() + 4096, expected.end());
    tail.insert(tail.end(), {0xFF, 0xFF});
    CHECK(package == packageOf(tail));

    // 254 words: the marker, and a zero word after it.
    for (std::size_t i = 0; i < 254; ++i) {
        REQUIRE(encoder.add(numberedWrite(i)));
    }
    REQUIRE(encoder.take(package));
    tail = numberedWriteBytes(0, 254);
    tail.insert(tail.end(), {0xFF, 0xFF});
    CHECK(package == packageOf(tail));
    CHECK(package[510] == 0x00);
    CHECK(package[511] == 0x00);
}

TEST_CASE("hardsid: a Stream flush at 255 words has no FF FF as its last word")
{
    // FF FF in bytes 510-511 would have nothing after it in its package: if it swallows the
    // next word (unverified), that is the first word of whatever is sent next.
    Package package{};

    SUBCASE("writes only: one 4-cycle word on credit, repaid from the next delay")
    {
        PackageEncoder encoder(PackageShape::Stream);
        for (std::size_t i = 0; i < 255; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(*info == PackageInfo{256, 255, 4});
        std::vector<std::uint8_t> expected = numberedWriteBytes(0, 255);
        expected.insert(expected.end(), {0x04, 0xEE});
        CHECK(package == packageOf(expected));
        CHECK(encoder.debt() == 4);

        REQUIRE(encoder.add(delayOp(100)));
        REQUIRE(encoder.take(package));
        CHECK(package == packageOf({0x60, 0xEE, 0xFF, 0xFF}));
        CHECK(encoder.debt() == 0);
    }
    SUBCASE("with a delay to split: the same cycles in one more word")
    {
        PackageEncoder encoder(PackageShape::Stream);
        REQUIRE(encoder.add(delayOp(100)));
        for (std::size_t i = 0; i < 254; ++i) {
            REQUIRE(encoder.add(numberedWrite(i)));
        }
        const auto info = encoder.take(package);
        REQUIRE(info);
        CHECK(info->words == 256);
        CHECK(info->writes == 254);
        CHECK(info->cycles == 100);
        CHECK(encoder.debt() == 0);
        Timeline timeline;
        const Layout layout = decode(package, timeline);
        CHECK(layout.wellFormed);
        CHECK(layout.words == 256);
        CHECK_FALSE(layout.endMarker);
        CHECK(layout.cycles == 100);
        REQUIRE(timeline.writes.size() == 254);
        CHECK(timeline.writes.front().at == 100);
    }
    SUBCASE("no package of any length ends with the marker")
    {
        for (std::size_t words = 1; words <= 256; ++words) {
            PackageEncoder encoder(PackageShape::Stream);
            for (std::size_t i = 0; i < words; ++i) {
                REQUIRE(encoder.add(numberedWrite(i)));
            }
            REQUIRE(encoder.take(package));
            CAPTURE(words);
            CHECK_FALSE((package[510] == 0xFF && package[511] == 0xFF));
        }
    }
}

// --- Invariants over many streams -------------------------------------------------------

TEST_CASE("hardsid: the first word of a package is never FF FF")
{
    Package package = packageOf({0x12, 0x34});
    for (const PackageShape shape : {PackageShape::A, PackageShape::B, PackageShape::Stream}) {
        // Nothing to send makes no package at all: FF FF up front would be "set mode".
        PackageEncoder encoder(shape);
        CHECK_FALSE(encoder.take(package));
        encoder.add(delayOp(0));
        encoder.add(delayOp(0));
        CHECK_FALSE(encoder.take(package));
        CHECK(package == packageOf({0x12, 0x34}));

        // A write of $FF to the highest command there is.
        encoder.add(writeOp(0, 3, 0x18, 0xFF));
        Package made{};
        REQUIRE(encoder.take(made));
        CHECK(made[0] == 0xFF);
        CHECK(made[1] == 0x78);
        CHECK_FALSE(encoder.take(package));
    }
}

TEST_CASE("hardsid: random streams decode to the ops, in every shape")
{
    for (const PackageShape shape : {PackageShape::A, PackageShape::B, PackageShape::Stream}) {
        CAPTURE(static_cast<int>(shape));
        std::mt19937 random(0x6581u + static_cast<unsigned>(shape));
        const auto pick = [&](std::uint32_t low, std::uint32_t high) {
            return std::uniform_int_distribution<std::uint32_t>(low, high)(random);
        };

        PackageEncoder encoder(shape);
        Timeline timeline;
        std::vector<TimedWrite> asked;
        std::vector<std::uint64_t> askedGap;  // the delay in front of each write
        std::uint64_t askedNow = 0;
        std::uint64_t infoCycles = 0;
        std::uint64_t infoWrites = 0;
        std::size_t packages = 0;
        std::size_t badShape = 0;
        std::size_t badInfo = 0;
        std::size_t firstWordMarker = 0;

        const auto takeOne = [&] {
            Package package{};
            const auto info = encoder.take(package);
            if (!info) {
                return false;
            }
            const std::uint64_t before = timeline.now;
            const std::size_t writesBefore = timeline.writes.size();
            const Layout layout = decode(package, timeline);
            ++packages;
            badShape += shapeHolds(shape, layout) ? 0 : 1;
            firstWordMarker += (package[0] == 0xFF && package[1] == 0xFF) ? 1 : 0;
            badInfo += (info->words == layout.words && info->cycles == timeline.now - before
                        && info->writes == timeline.writes.size() - writesBefore)
                ? 0
                : 1;
            infoCycles += info->cycles;
            infoWrites += info->writes;
            return true;
        };

        for (int i = 0; i < 60'000; ++i) {
            std::uint32_t delay = 0;
            switch (pick(0, 9)) {
            case 0: delay = 0; break;
            case 1: delay = pick(1, 3); break;
            case 2:
            case 3:
            case 4: delay = pick(4, 40); break;
            case 5:
            case 6: delay = pick(41, 600); break;
            case 7:
                delay = pick(1, 80) << 8;
                delay |= pick(0, 4);  // a low byte of 1-3 is floored
                break;
            case 8: delay = pick(601, 30'000); break;
            default: delay = pick(0, 99) == 0 ? pick(60'000, 300'000) : pick(4, 20'000); break;
            }
            DeviceOp op = delayOp(delay);
            if (pick(0, 4) != 0) {
                op = writeOp(delay, static_cast<std::uint8_t>(pick(0, 3)), static_cast<std::uint8_t>(pick(0, 0x18)),
                             static_cast<std::uint8_t>(pick(0, 255)));
            }
            while (!encoder.add(op)) {
                REQUIRE(takeOne());
            }
            askedNow += delay;
            if (op.write) {
                asked.push_back({askedNow, op.socket, op.reg, op.value});
                askedGap.push_back(delay);
            }
            // Flush now and then, as the scheduler does when a package's span is up.
            if (pick(0, 60) == 0) {
                takeOne();
            }
        }
        while (takeOne()) {
        }

        CHECK(packages > 100);
        CHECK(badShape == 0);
        CHECK(badInfo == 0);
        CHECK(firstWordMarker == 0);
        CHECK(encoder.rejected() == 0);
        CHECK(encoder.heldCycles() == 0);
        CHECK(infoWrites == asked.size());
        CHECK(infoCycles == timeline.now);

        // Every write arrives, in order, never early; what it is late by is the debt of
        // the moment, and the whole stream ends exactly that much behind.
        REQUIRE(timeline.writes.size() == asked.size());
        CHECK(timeline.now == askedNow + encoder.debt());
        std::size_t wrongWrite = 0;
        std::size_t early = 0;
        std::size_t gapTooShort = 0;
        std::uint64_t worstLate = 0;
        for (std::size_t i = 0; i < asked.size(); ++i) {
            const TimedWrite& got = timeline.writes[i];
            wrongWrite += (got.socket == asked[i].socket && got.reg == asked[i].reg && got.value == asked[i].value)
                ? 0
                : 1;
            early += got.at < asked[i].at ? 1 : 0;
            worstLate = std::max(worstLate, got.at - asked[i].at);
            // A write asked any time after the one before comes a write's floor after it
            // or later, whatever was repaid in between.
            if (i > 0 && askedGap[i] != 0 && got.at - timeline.writes[i - 1].at < hardsid::minWriteDelay) {
                ++gapTooShort;
            }
        }
        CHECK(wrongWrite == 0);
        CHECK(early == 0);
        CHECK(gapTooShort == 0);
        // The floors lend 5 cycles at most at a time; only shape B's fill lends more.
        if (shape != PackageShape::B) {
            CHECK(worstLate <= 64);
        }
    }
}

// --- With the sequences -----------------------------------------------------------------

TEST_CASE("hardsid: the silence for four sockets is one shape A package")
{
    const sidout::SocketState sockets[] = {{.socket = 0, .control = {0x41, 0x41, 0x41}},
                                           {.socket = 1},
                                           {.socket = 2, .control = {0x21, 0x11, 0x81}},
                                           {.socket = 3}};
    const sidout::OpSequence silence = sidout::silenceSequence(sockets, sidout::VolumeRegister::Zero);

    PackageEncoder encoder(PackageShape::A);
    CHECK(encoder.add(silence.span()) == silence.size);
    Package package{};
    const auto info = encoder.take(package);
    REQUIRE(info);
    // 76 writes, 76 delays, and one more word for the 40,000 (9C EF 40 EE).
    CHECK(*info == PackageInfo{153, 76, silence.cycles()});
    CHECK(encoder.debt() == 0);
    CHECK_FALSE(encoder.take(package));

    Timeline timeline;
    CHECK(shapeHolds(PackageShape::A, decode(package, timeline)));
    REQUIRE(timeline.writes.size() == silence.size);
    std::uint64_t now = 0;
    for (std::size_t i = 0; i < silence.size; ++i) {
        CAPTURE(i);
        now += silence[i].delay;
        CHECK(timeline.writes[i] == TimedWrite{now, silence[i].socket, silence[i].reg, silence[i].value});
    }

    // The settle wait, after the 36 release writes.
    CHECK(package[2 * 72] == 0x9C);
    CHECK(package[2 * 72 + 1] == 0xEF);
    CHECK(package[2 * 73] == 0x40);
    CHECK(package[2 * 73 + 1] == 0xEE);
}

TEST_CASE("hardsid: the largest reset takes two packages, in shape A and B")
{
    const sidout::SocketState sockets[] = {{.socket = 0}, {.socket = 1}, {.socket = 2}, {.socket = 3}};
    const sidout::OpSequence reset = sidout::resetSequence(sockets, sidout::VolumeRegister::Zero);
    for (const PackageShape shape : {PackageShape::A, PackageShape::B}) {
        CAPTURE(static_cast<int>(shape));
        PackageEncoder encoder(shape);
        Timeline timeline;
        std::size_t packages = 0;
        Package package{};
        for (const DeviceOp& op : reset) {
            while (!encoder.add(op)) {
                REQUIRE(encoder.take(package));
                CHECK(shapeHolds(shape, decode(package, timeline)));
                ++packages;
            }
        }
        while (encoder.take(package)) {
            CHECK(shapeHolds(shape, decode(package, timeline)));
            ++packages;
        }
        CHECK(packages == 2);
        REQUIRE(timeline.writes.size() == reset.size);
        // All writes are 8 cycles apart, so nothing is floored and every write is on
        // time. Shape B's first package is simply full; its second has only 8-cycle
        // delays to split, so it ends with words on credit, after the last write.
        CHECK(timeline.writes.back().at == reset.cycles());
        CHECK((encoder.debt() == 0) == (shape == PackageShape::A));
    }
}

// --- Encoder housekeeping ---------------------------------------------------------------

TEST_CASE("hardsid: the shape changes with the next package")
{
    PackageEncoder encoder(PackageShape::A);
    Package package{};
    CHECK(encoder.shape() == PackageShape::A);

    // Empty: at once.
    encoder.setShape(PackageShape::B);
    CHECK(encoder.shape() == PackageShape::B);
    encoder.setShape(PackageShape::A);

    encoder.add(writeOp(0, 0, 0x00, 0x01));
    encoder.setShape(PackageShape::B);
    CHECK(encoder.shape() == PackageShape::A);
    REQUIRE(encoder.take(package));
    CHECK(package == packageOf({0x01, 0x00, 0xFF, 0xFF}));
    CHECK(encoder.shape() == PackageShape::B);

    encoder.add(delayOp(1024));
    REQUIRE(encoder.take(package));
    CHECK(package[2] == 0x04);
    CHECK(package[511] == 0xEE);
}

TEST_CASE("hardsid: reset() forgets the open package, the held rest and the debt")
{
    PackageEncoder encoder(PackageShape::A);
    Package package = packageOf({0x77});
    for (std::size_t i = 0; i < 253; ++i) {
        encoder.add(numberedWrite(i));
    }
    encoder.add(delayOp(1));                 // 04 EE in the last slot: 3 owed
    // No room: its delay and its write are held. The delay is held as the 6 cycles it
    // will go out as, and the 3 that adds are owed from now on, on top of the 3 above.
    encoder.add(writeOp(3, 1, 0x00, 0x42));
    CHECK(encoder.full());
    CHECK(encoder.debt() == 3 + 3);
    CHECK(encoder.heldCycles() == hardsid::minWriteDelay);

    encoder.reset();
    CHECK(encoder.empty());
    CHECK_FALSE(encoder.full());
    CHECK(encoder.debt() == 0);
    CHECK(encoder.heldCycles() == 0);
    CHECK_FALSE(encoder.take(package));
    CHECK(package == packageOf({0x77}));

    encoder.add(writeOp(8, 1, 0x00, 0x42));
    REQUIRE(encoder.take(package));
    CHECK(package == packageOf({0x08, 0xEE, 0x42, 0x20, 0xFF, 0xFF}));
}

// --- Command blocks ---------------------------------------------------------------------

TEST_CASE("hardsid: the mode and abort blocks")
{
    CHECK(hardsid::modeBlock() == packageOf({0xFF, 0xFF, 0x01, 0x00}));
    CHECK(hardsid::abortBlock() == packageOf({0xFF, 0xFF, 0xFF, 0xFF}));
}

// --- Status -----------------------------------------------------------------------------

// A status block as the one USB capture shows it, by DESIGN's account of it (the capture
// itself isn't in the repository): 0x2000 at 0x12, 0x07D0 at 0x16, cursors that move in
// steps of 0x200 from 0x2000, mode 0x0081, and an echo of sent bytes from 0x20.
std::array<std::uint8_t, 64> captureLikeStatus()
{
    std::array<std::uint8_t, 64> bytes{};
    bytes[0x12] = 0x00;
    bytes[0x13] = 0x20;
    bytes[0x16] = 0xD0;
    bytes[0x17] = 0x07;
    bytes[0x18] = 0x03;  // pkgCount 3
    bytes[0x19] = 0x00;
    bytes[0x1A] = 0x00;  // playCursor 0x2400
    bytes[0x1B] = 0x24;
    bytes[0x1C] = 0x00;  // circBuffCursor 0x2A00
    bytes[0x1D] = 0x2A;
    bytes[0x1E] = 0x81;  // sysMode 0x0081
    bytes[0x1F] = 0x00;
    for (std::size_t at = 0x20; at < 0x40; ++at) {
        bytes[at] = static_cast<std::uint8_t>(at);
    }
    return bytes;
}

TEST_CASE("hardsid: the status block, little-endian")
{
    const std::array<std::uint8_t, 64> bytes = captureLikeStatus();
    const auto status = hardsid::parseStatus(bytes);
    REQUIRE(status);
    CHECK(status->pkgCount == 3);
    CHECK(status->playCursor == 0x2400);
    CHECK(status->circBuffCursor == 0x2A00);
    CHECK(status->sysMode == 0x0081);
    CHECK(status->sysMode == hardsid::sysModeReady);
    // Every byte is kept, the ones without a name too, for the probe to print.
    CHECK(status->raw == bytes);
    CHECK(status->word(0x12) == 0x2000);
    CHECK(status->word(0x16) == 0x07D0);
    CHECK(status->word(0x18) == status->pkgCount);
    CHECK(status->word(0x3E) == 0x3F3E);
    CHECK(status->word(0x3F) == 0);  // off the end
    CHECK(status->word(1000) == 0);
    // Three packages between the cursors: 13 slots free.
    CHECK(hardsid::packagesInUnit(status->playCursor, status->circBuffCursor) == 3);
    CHECK(hardsid::ringFreeBytes(*status) == 13 * 512);

    SUBCASE("the high bytes count")
    {
        std::array<std::uint8_t, 64> other{};
        other[0x18] = 0xFF;  // 0xFFFF shows briefly during an abort
        other[0x19] = 0xFF;
        other[0x1A] = 0x34;
        other[0x1B] = 0x12;
        other[0x1C] = 0x78;
        other[0x1D] = 0x56;
        other[0x1E] = 0xBC;
        other[0x1F] = 0x9A;
        const auto parsed = hardsid::parseStatus(other);
        REQUIRE(parsed);
        CHECK(parsed->pkgCount == 0xFFFF);
        CHECK(parsed->playCursor == 0x1234);
        CHECK(parsed->circBuffCursor == 0x5678);
        CHECK(parsed->sysMode == 0x9ABC);
    }

    SUBCASE("anything but 64 bytes isn't a status")
    {
        const std::vector<std::uint8_t> longer(65, 0);
        CHECK_FALSE(hardsid::parseStatus({}));
        CHECK_FALSE(hardsid::parseStatus(std::span<const std::uint8_t>(bytes).first(63)));
        CHECK_FALSE(hardsid::parseStatus(std::span<const std::uint8_t>(bytes).first(0x20)));
        CHECK_FALSE(hardsid::parseStatus(longer));
    }
}

// The 64 bytes a real 4U answered with (docs/hardsid-bringup-log.md, 2026-10-10), from
// the probe's hex dumps. 0x00-0x11 were 0 in every one of them.
std::array<std::uint8_t, 64> unitStatus(std::initializer_list<std::uint8_t> from0x10,
                                        std::initializer_list<std::uint8_t> from0x20,
                                        std::uint8_t rest)
{
    std::array<std::uint8_t, 64> bytes{};
    REQUIRE(from0x10.size() == 16);
    std::copy(from0x10.begin(), from0x10.end(), bytes.begin() + 0x10);
    std::fill(bytes.begin() + 0x20, bytes.end(), rest);
    std::copy(from0x20.begin(), from0x20.end(), bytes.begin() + 0x20);
    return bytes;
}

TEST_CASE("hardsid: the status blocks of the real unit")
{
    SUBCASE("run 3: cold, nothing ever sent")
    {
        const auto bytes = unitStatus({0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
                                       0x00, 0x20, 0x00, 0x20, 0x00, 0x00},
                                      {}, 0xFF);
        const auto status = hardsid::parseStatus(bytes);
        REQUIRE(status);
        CHECK(status->pkgCount == 0);
        CHECK(status->playCursor == 0x2000);
        CHECK(status->circBuffCursor == 0x2000);
        CHECK(status->sysMode == 0x0000);
        CHECK(status->word(0x12) == 0x2000);
        CHECK(status->word(0x16) == 0x07D0);
        CHECK(status->word(0x20) == 0xFFFF);
        CHECK(hardsid::modeNeedsSetting(status->sysMode));
        CHECK(hardsid::packagesInUnit(status->playCursor, status->circBuffCursor) == 0);
        CHECK(hardsid::ringFreeBytes(*status) == hardsid::ringSize);
        CHECK(hardsid::mayTakePackages(*status, 8));
        CHECK_FALSE(hardsid::mayTakePackages(*status, 9));
    }
    SUBCASE("run 5: after the mode block, the play cursor one slot behind")
    {
        const auto bytes = unitStatus({0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
                                       0x00, 0x3E, 0x00, 0x20, 0x81, 0x00},
                                      {0xFF, 0xFF, 0x01, 0x00}, 0x00);
        const auto status = hardsid::parseStatus(bytes);
        REQUIRE(status);
        CHECK(status->pkgCount == 0);
        CHECK(status->playCursor == 0x3E00);
        CHECK(status->circBuffCursor == 0x2000);
        CHECK(status->sysMode == hardsid::sysModeReady);
        CHECK_FALSE(hardsid::modeNeedsSetting(status->sysMode));
        // The head of the mode block, which landed in the ring's first slot.
        CHECK(std::equal(bytes.begin() + 0x20, bytes.begin() + 0x24,
                         hardsid::modeBlock().begin()));
        CHECK(hardsid::packagesInUnit(status->playCursor, status->circBuffCursor) == 1);
        CHECK(hardsid::ringFreeBytes(*status) == 15 * 512);
        CHECK(hardsid::mayTakePackages(*status, 7));
        CHECK_FALSE(hardsid::mayTakePackages(*status, 8));
    }
    SUBCASE("run 8: after the abort block to an idle unit (as dumped when run 9 began)")
    {
        const auto bytes = unitStatus({0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00,
                                       0x00, 0x38, 0x00, 0x3A, 0x81, 0x00},
                                      {}, 0xFF);
        const auto status = hardsid::parseStatus(bytes);
        REQUIRE(status);
        CHECK(status->pkgCount == 0);
        CHECK(status->playCursor == 0x3800);  // the abort block's own slot
        CHECK(status->circBuffCursor == 0x3A00);
        CHECK(status->sysMode == hardsid::sysModeReady);
        CHECK(status->word(0x20) == 0xFFFF);
        CHECK(hardsid::packagesInUnit(status->playCursor, status->circBuffCursor) == 1);
        CHECK(hardsid::mayTakePackages(*status));
    }
    SUBCASE("run 10: idle after 1,000 packages, pkgCount still at 1,000")
    {
        const auto bytes = unitStatus({0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0xD0, 0x07, 0xE8, 0x03,
                                       0x00, 0x28, 0x00, 0x2A, 0x81, 0x00},
                                      {0x13, 0xEF, 0x88, 0xEE, 0xFF, 0xFF}, 0x00);
        const auto status = hardsid::parseStatus(bytes);
        REQUIRE(status);
        CHECK(status->pkgCount == 1000);
        CHECK(status->playCursor == 0x2800);
        CHECK(status->circBuffCursor == 0x2A00);
        // A running count, not a queue length: one slot between the cursors, and room.
        CHECK(hardsid::packagesInUnit(status->playCursor, status->circBuffCursor) == 1);
        CHECK(hardsid::mayTakePackages(*status, 7));
        // A 5,000-cycle delay package of run 9: the one that landed at 0x2000 last.
        CHECK(status->word(0x20) == 0xEF13);
        CHECK(status->word(0x22) == 0xEE88);
    }
}

TEST_CASE("hardsid: packages in the unit, by the two cursors")
{
    // Cold: equal. Idle: the play cursor one slot behind, for good.
    CHECK(hardsid::packagesInUnit(0x2000, 0x2000) == 0);
    CHECK(hardsid::packagesInUnit(0x2E00, 0x3000) == 1);
    // Run 7: four packages of 250 ms sent to that idle unit, the first one executing.
    CHECK(hardsid::packagesInUnit(0x3000, 0x3200) == 1);
    CHECK(hardsid::packagesInUnit(0x3000, 0x3800) == 4);
    CHECK(hardsid::packagesInUnit(0x3600, 0x3800) == 1);
    // Run 10, with the ring wrapped between them: play 0x3A00, circ 0x2400.
    CHECK(hardsid::packagesInUnit(0x3A00, 0x2400) == 5);
    CHECK(hardsid::packagesInUnit(0x3E00, 0x2000) == 1);
    CHECK(hardsid::packagesInUnit(0x3C00, 0x2C00) == 8);

    // Every pair of slot positions: the distance round the ring, 0 to 15. Sixteen in the
    // unit would read as none, which the fill rule's limit of 8 keeps far away.
    for (unsigned play = 0x2000; play <= 0x3E00; play += 0x200) {
        for (unsigned slots = 0; slots < hardsid::ringPackages; ++slots) {
            const unsigned circ = 0x2000 + (play - 0x2000 + slots * 0x200) % 0x2000;
            CHECK(hardsid::packagesInUnit(static_cast<std::uint16_t>(play),
                                          static_cast<std::uint16_t>(circ))
                  == slots);
        }
    }
}

TEST_CASE("hardsid: when the mode block and a package may be sent")
{
    // Cold 0x0000 needs the mode block; warm 0x0081 doesn't: only the low nibble counts.
    CHECK(hardsid::modeNeedsSetting(0x0000));
    CHECK_FALSE(hardsid::modeNeedsSetting(0x0081));
    CHECK_FALSE(hardsid::modeNeedsSetting(0x0001));
    CHECK(hardsid::modeNeedsSetting(0x0080));
    CHECK(hardsid::modeNeedsSetting(0x0082));
    CHECK(hardsid::modeNeedsSetting(0x0010));

    // The fill rule goes by the cursors: a send with 7 in the unit, none with 8.
    hardsid::Status status;
    status.playCursor = 0x3C00;
    status.circBuffCursor = 0x2A00;  // 7, across the wrap
    CHECK(hardsid::mayTakePackages(status));
    CHECK_FALSE(hardsid::mayTakePackages(status, 2));
    status.circBuffCursor = 0x2C00;  // 8
    CHECK_FALSE(hardsid::mayTakePackages(status));
    // A transfer of four needs room for four.
    status.circBuffCursor = 0x2400;  // 4
    CHECK(hardsid::mayTakePackages(status, 4));
    status.circBuffCursor = 0x2600;  // 5
    CHECK_FALSE(hardsid::mayTakePackages(status, 4));
    // pkgCount is a running count and plays no part, however high it reads...
    status.circBuffCursor = 0x3E00;  // 1: idle
    status.pkgCount = 1000;
    CHECK(hardsid::mayTakePackages(status, 7));
    CHECK_FALSE(hardsid::mayTakePackages(status, 8));
    // ...0xFFFF included: the 65,535th package reads it too, and refusing then stopped
    // the unit for good (#423). The driver waits its own abort out before it sends.
    status.pkgCount = hardsid::pkgCountAborting;
    CHECK(hardsid::mayTakePackages(status));
}

TEST_CASE("hardsid: free space in the device's ring")
{
    // play < circ: the writer is ahead in the ring.
    CHECK(hardsid::ringFreeBytes(0x2000, 0x2200) == 0x1E00);
    CHECK(hardsid::ringFreeBytes(0x2000, 0x3E00) == 0x0200);
    CHECK(hardsid::ringFreeBytes(0x2400, 0x2A00) == 0x1A00);
    // play > circ: the writer has wrapped.
    CHECK(hardsid::ringFreeBytes(0x2200, 0x2000) == 0x0200);
    CHECK(hardsid::ringFreeBytes(0x3E00, 0x2000) == 0x1E00);
    CHECK(hardsid::ringFreeBytes(0x3000, 0x2E00) == 0x0200);
    // Equal: the whole ring, so a full ring would read as an empty one. This is why the
    // fill rule stops at half the ring.
    CHECK(hardsid::ringFreeBytes(0x2000, 0x2000) == 0x2000);
    CHECK(hardsid::ringFreeBytes(0x3E00, 0x3E00) == 0x2000);

    // Every pair of slot positions: never more than the ring, never 0, whole slots.
    for (unsigned play = 0x2000; play <= 0x3E00; play += 0x200) {
        for (unsigned circ = 0x2000; circ <= 0x3E00; circ += 0x200) {
            const unsigned free = hardsid::ringFreeBytes(static_cast<std::uint16_t>(play),
                                                         static_cast<std::uint16_t>(circ));
            const unsigned used = (circ - play) & 0x1FFF;
            CHECK(free == (used == 0 ? 0x2000 : 0x2000 - used));
        }
    }
}

// --- The UPlay and the Uno (#304) -------------------------------------------------------
//
// From the reference code (JSIDPlay2's hardsid.js) alone: nobody has run these on a unit.

std::vector<std::uint8_t> encodeAll(std::span<const DeviceOp> ops, hardsid::Model model)
{
    PackageEncoder encoder(PackageShape::A, model);
    Package package{};
    CHECK(encoder.add(ops) == ops.size());
    REQUIRE(encoder.take(package));
    CHECK(encoder.rejected() == 0);
    std::vector<std::uint8_t> bytes;
    for (std::size_t at = 0; at + 1 < package.size(); at += 2) {
        if (package[at] == 0xFF && package[at + 1] == 0xFF) {
            break;
        }
        bytes.push_back(package[at]);
        bytes.push_back(package[at + 1]);
    }
    return bytes;
}

TEST_CASE("hardsid: the three models")
{
    using hardsid::Model;
    CHECK(hardsid::modelOf(0x8580) == Model::FourU);
    CHECK(hardsid::modelOf(0x8581) == Model::UPlay);
    CHECK(hardsid::modelOf(0x8582) == Model::Uno);
    CHECK_FALSE(hardsid::modelOf(0x8583));
    CHECK(hardsid::socketCount(Model::FourU) == 4);
    CHECK(hardsid::socketCount(Model::UPlay) == 2);
    CHECK(hardsid::socketCount(Model::Uno) == 1);
    CHECK(hardsid::liveSocketCount(Model::FourU) == 4);
    CHECK(hardsid::liveSocketCount(Model::UPlay) == 1);
    CHECK(hardsid::liveSocketCount(Model::Uno) == 1);
}

TEST_CASE("hardsid: a UPlay's or a Uno's write is data, then $80 | register")
{
    using hardsid::Model;
    CHECK(hardsid::writeCommand(Model::FourU, 1, 0x04) == 0x24);
    CHECK(hardsid::writeCommand(Model::UPlay, 0, 0x04) == 0x84);
    CHECK(hardsid::writeCommand(Model::UPlay, 1, 0x18) == 0x98);
    CHECK(hardsid::writeCommand(Model::Uno, 0, 0x00) == 0x80);

    const std::array<DeviceOp, 2> uplay{writeOp(0, 1, 0x04, 0x41), writeOp(8, 0, 0x18, 0x0F)};
    CHECK(encodeAll(uplay, Model::UPlay) == std::vector<std::uint8_t>{0x41, 0x84, 0x08, 0xEE, 0x0F, 0x98});
    const std::array<DeviceOp, 1> uno{writeOp(0, 0, 0x12, 0x21)};
    CHECK(encodeAll(uno, Model::Uno) == std::vector<std::uint8_t>{0x21, 0x92});
}

TEST_CASE("hardsid: a socket the model hasn't, and a control word for a 4U, are dropped")
{
    using hardsid::Model;
    const auto rejected = [](const DeviceOp& op, Model model) {
        PackageEncoder encoder(PackageShape::A, model);
        CHECK(encoder.add(op));
        return encoder.rejected();
    };
    CHECK(rejected(writeOp(0, 2, 0x00, 0), Model::UPlay) == 1);
    CHECK(rejected(writeOp(0, 1, 0x00, 0), Model::UPlay) == 0);
    CHECK(rejected(writeOp(0, 1, 0x00, 0), Model::Uno) == 1);
    CHECK(rejected(writeOp(0, 3, 0x00, 0), Model::FourU) == 0);
    CHECK(rejected(sidout::controlOp(0, hardsid::commandPower, 2), Model::FourU) == 1);
    CHECK(rejected(sidout::controlOp(0, hardsid::commandPower, 2), Model::Uno) == 0);
    // Nothing takes a control word for a register.
    CHECK_FALSE(sidout::isValid(sidout::controlOp(0, hardsid::commandPower, 2)));
}

TEST_CASE("hardsid: a Uno's power on and off, word for word")
{
    using hardsid::Model;
    std::array<DeviceOp, hardsid::maxControlOps> ops{};
    std::size_t count = hardsid::powerOnOps(ops);
    // Wait 4; 5 ms, 5 V on with the reset held and muted; 60 ms, the reset let go and
    // unmuted; 10 cycles.
    CHECK(encodeAll(std::span<const DeviceOp>(ops.data(), count), Model::Uno)
          == std::vector<std::uint8_t>{0x04, 0xEE, 0x13, 0xEF, 0x88, 0xEE, 0x04, 0xF0, 0xEA, 0xEF,
                                       0x60, 0xEE, 0x02, 0xF0, 0x0A, 0xEE});
    count = hardsid::powerOffOps(ops);
    // 5 ms, muted; 60 ms, 5 V off.
    CHECK(encodeAll(std::span<const DeviceOp>(ops.data(), count), Model::Uno)
          == std::vector<std::uint8_t>{0x13, 0xEF, 0x88, 0xEE, 0x06, 0xF0, 0xEA, 0xEF, 0x60, 0xEE,
                                       0x07, 0xF0});
}

TEST_CASE("hardsid: a UPlay's relay switch, word for word, takes 250 ms")
{
    using hardsid::Model;
    std::array<DeviceOp, hardsid::maxControlOps> ops{};
    std::size_t count = hardsid::relayOps(1, ops);
    const std::span<const DeviceOp> switchTo2(ops.data(), count);
    CHECK(sidout::totalDelay(switchTo2) == hardsid::relayIntervalCycles);
    CHECK(encodeAll(switchTo2, Model::UPlay)
          == std::vector<std::uint8_t>{
              0x04, 0xEE,                    // wait 4
              0x06, 0xF0,                    // muted
              0xEA, 0xEF, 0x60, 0xEE, 0x07, 0xF0,  // 60 ms, 5 V off
              0x75, 0xEF, 0x30, 0xEE, 0x00, 0xC0,  // 30 ms, the relay to SID 2
              0x75, 0xEF, 0x30, 0xEE, 0x00, 0x80,  // 30 ms, the coil let go
              0x75, 0xEF, 0x30, 0xEE, 0x04, 0xF0,  // 30 ms, 5 V on, the reset held
              0xEA, 0xEF, 0x60, 0xEE, 0x02, 0xF0,  // 60 ms, the reset let go, unmuted
              0x0A, 0xEE,                    // 10 cycles
              0x9C, 0xEF, 0x32, 0xEE});      // the rest of the 250 ms
    count = hardsid::relayOps(0, ops);
    REQUIRE(count > 3);
    CHECK(ops[3] == sidout::controlOp(hardsid::relaySettleCycles, hardsid::commandRelaySid1, 0));
    CHECK(hardsid::relayOps(2, ops) == 0);
}

} // namespace
} // namespace flipsid
