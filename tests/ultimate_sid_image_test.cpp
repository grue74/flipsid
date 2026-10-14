// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The PSID/RSID header as far as the Ultimate output needs it, on hand-made files, and
// which end addresses the firmware's SID player can't take without the last-page fix.

#include <flipsid/ultimate/sid_image.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using ultimate::SidImage;
using ultimate::TuneFit;

void put16(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint16_t value)
{
    bytes[at] = static_cast<std::uint8_t>(value >> 8);
    bytes[at + 1] = static_cast<std::uint8_t>(value & 0xFF);
}

// A version 2 header and `length` bytes of data loaded at `load`; with loadInData the
// header's load address is 0 and the data starts with the address.
std::vector<std::uint8_t> sidFile(std::uint16_t load, std::size_t length, bool rsid = false,
                                  bool loadInData = false)
{
    std::vector<std::uint8_t> bytes(0x7C, 0);
    const char* magic = rsid ? "RSID" : "PSID";
    for (int i = 0; i < 4; ++i) {
        bytes[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(magic[i]);
    }
    put16(bytes, 4, 2);
    put16(bytes, 6, 0x7C);
    put16(bytes, 8, loadInData ? 0 : load);
    put16(bytes, 10, 0x1000);
    put16(bytes, 12, 0x1003);
    put16(bytes, 14, 3);
    put16(bytes, 16, 2);
    if (loadInData) {
        bytes.push_back(static_cast<std::uint8_t>(load & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>(load >> 8));
    }
    bytes.resize(bytes.size() + length, 0xEA);
    return bytes;
}

TEST_CASE("ultimate: SID header")
{
    std::string error;
    auto image = ultimate::parseSidImage(sidFile(0x1000, 0x100), error);
    REQUIRE(image);
    CHECK_FALSE(image->rsid);
    CHECK(image->version == 2);
    CHECK(image->loadAddress == 0x1000);
    CHECK(image->endAddress == 0x10FF);
    CHECK(image->initAddress == 0x1000);
    CHECK(image->playAddress == 0x1003);
    CHECK(image->songs == 3);
    CHECK(image->startSong == 2);

    // The load address from the data: its two bytes aren't loaded.
    image = ultimate::parseSidImage(sidFile(0x0801, 0x10, true, true), error);
    REQUIRE(image);
    CHECK(image->rsid);
    CHECK(image->loadAddress == 0x0801);
    CHECK(image->endAddress == 0x0810);

    // Version 1: a 0x76-byte header.
    std::vector<std::uint8_t> v1 = sidFile(0xC000, 0x20);
    v1.erase(v1.begin() + 0x76, v1.begin() + 0x7C);
    put16(v1, 4, 1);
    put16(v1, 6, 0x76);
    image = ultimate::parseSidImage(v1, error);
    REQUIRE(image);
    CHECK(image->version == 1);
    CHECK(image->endAddress == 0xC01F);
}

TEST_CASE("ultimate: files that aren't SID tunes")
{
    std::string error;
    CHECK_FALSE(ultimate::parseSidImage({}, error));
    CHECK(error == "too short for a SID file");

    std::vector<std::uint8_t> bytes = sidFile(0x1000, 0x10);
    bytes[0] = 'X';
    CHECK_FALSE(ultimate::parseSidImage(bytes, error));
    CHECK(error == "not a PSID or RSID file");

    bytes = sidFile(0x1000, 0x10);
    put16(bytes, 4, 5);
    CHECK_FALSE(ultimate::parseSidImage(bytes, error));
    CHECK(error.find("version 5") != std::string::npos);

    bytes = sidFile(0x1000, 0x10);
    put16(bytes, 6, 0x2000);
    CHECK_FALSE(ultimate::parseSidImage(bytes, error));
    CHECK(error.find("data offset") != std::string::npos);

    CHECK_FALSE(ultimate::parseSidImage(sidFile(0x1000, 0), error));
    CHECK(error == "no data after the header");

    bytes = sidFile(0x1000, 0, false, true);
    bytes.pop_back();
    CHECK_FALSE(ultimate::parseSidImage(bytes, error));
    CHECK(error == "no load address in the data");
}

TEST_CASE("ultimate: tunes that reach the last page")
{
    const auto endingAt = [](std::uint32_t end) {
        SidImage image;
        image.loadAddress = 0x0801;
        image.endAddress = end;
        return image;
    };
    CHECK(ultimate::checkFit(endingAt(0xFEFF), false) == TuneFit::Ok);
    CHECK(ultimate::checkFit(endingAt(0xFF00), false) == TuneFit::LastPage);
    // This is Spedecore, $0801-$FFBF.
    CHECK(ultimate::checkFit(endingAt(0xFFBF), false) == TuneFit::LastPage);
    CHECK(ultimate::checkFit(endingAt(0xFFFE), false) == TuneFit::LastPage);
    CHECK(ultimate::checkFit(endingAt(0xFFFF), false) == TuneFit::LastByte);
    CHECK(ultimate::checkFit(endingAt(0x10000), false) == TuneFit::TooBig);

    CHECK(ultimate::checkFit(endingAt(0xFF00), true) == TuneFit::Ok);
    CHECK(ultimate::checkFit(endingAt(0xFFFF), true) == TuneFit::Ok);
    CHECK(ultimate::checkFit(endingAt(0x10000), true) == TuneFit::TooBig);

    // From a file: $FF00 with $100 bytes ends at $FFFF; one more byte is too big.
    std::string error;
    auto image = ultimate::parseSidImage(sidFile(0xFF00, 0x100), error);
    REQUIRE(image);
    CHECK(ultimate::checkFit(*image, false) == TuneFit::LastByte);
    image = ultimate::parseSidImage(sidFile(0xFF00, 0x101), error);
    REQUIRE(image);
    CHECK(image->endAddress == 0x10000);
    CHECK(ultimate::checkFit(*image, true) == TuneFit::TooBig);

    CHECK(std::string(ultimate::describe(TuneFit::LastPage)).find("$FF00") != std::string::npos);
}

} // namespace
} // namespace flipsid
