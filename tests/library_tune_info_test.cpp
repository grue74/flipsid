// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's PSID/RSID header parser on hand-made headers: every field, the fix-ups
// libsidplayfp also makes, broken and truncated files, fuzzed ones (it must never read
// past the data or crash; the asan preset checks the first), and the same fields as
// libsidplayfp reads them. The real collection is in library_hvsc_test.cpp.

#include "fixtures/tune_info_check.h"

#include <flipsid/library/tune_info.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

using library::SidModel;
using library::SongSpeed;
using library::TuneFormat;
using library::TuneHeaderError;
using library::TuneInfo;
using library::VideoStandard;

// A PSID/RSID file, field by field (SID_file_format.txt). Strings are raw header bytes.
struct Header {
    std::string magic = "PSID";
    std::uint16_t version = 2;
    std::optional<std::uint16_t> dataOffset; // default: the version's header size
    std::uint16_t load = 0;
    std::uint16_t init = 0x1000;
    std::uint16_t play = 0x1003;
    std::uint16_t songs = 1;
    std::uint16_t startSong = 1;
    std::uint32_t speed = 0;
    std::string name = "Title";
    std::string author = "Author";
    std::string released = "1987 Released";
    std::uint16_t flags = 0x0014; // PAL, 6581
    std::uint8_t relocStartPage = 0;
    std::uint8_t relocPages = 0;
    std::uint8_t secondSid = 0;
    std::uint8_t thirdSid = 0;
    // After the header: here a load address ($1000) and init: jmp $1004, play: rts, rts.
    std::vector<std::uint8_t> data = {0x00, 0x10, 0x4C, 0x04, 0x10, 0x60, 0x60};
};

std::vector<std::uint8_t> build(const Header& header)
{
    const std::size_t headerSize = header.version == 1 ? 0x76 : 0x7C;
    std::vector<std::uint8_t> file(headerSize, 0);
    const auto put16 = [&file](std::size_t offset, unsigned value) {
        file[offset] = static_cast<std::uint8_t>(value >> 8);
        file[offset + 1] = static_cast<std::uint8_t>(value & 0xFF);
    };
    const auto putText = [&file](std::size_t offset, std::string_view text) {
        std::memcpy(file.data() + offset, text.data(), std::min<std::size_t>(text.size(), 32));
    };
    putText(0x00, header.magic.substr(0, 4));
    put16(0x04, header.version);
    put16(0x06, header.dataOffset.value_or(static_cast<std::uint16_t>(headerSize)));
    put16(0x08, header.load);
    put16(0x0A, header.init);
    put16(0x0C, header.play);
    put16(0x0E, header.songs);
    put16(0x10, header.startSong);
    put16(0x12, header.speed >> 16);
    put16(0x14, header.speed & 0xFFFF);
    putText(0x16, header.name);
    putText(0x36, header.author);
    putText(0x56, header.released);
    if (header.version >= 2) {
        put16(0x76, header.flags);
        file[0x78] = header.relocStartPage;
        file[0x79] = header.relocPages;
        file[0x7A] = header.secondSid;
        file[0x7B] = header.thirdSid;
    }
    file.insert(file.end(), header.data.begin(), header.data.end());
    return file;
}

TuneInfo parse(const Header& header)
{
    TuneHeaderError error = TuneHeaderError::NotSid;
    const std::optional<TuneInfo> info = library::parseTuneHeader(build(header), &error);
    REQUIRE_MESSAGE(info, library::describe(error));
    CHECK(error == TuneHeaderError::None);
    return *info;
}

TuneHeaderError errorFor(const std::vector<std::uint8_t>& file)
{
    TuneHeaderError error = TuneHeaderError::None;
    CHECK_FALSE(library::parseTuneHeader(file, &error));
    return error;
}

TEST_CASE("tune header: a PSID v2")
{
    Header header;
    header.songs = 3;
    header.startSong = 2;
    header.speed = 0b010;
    header.relocStartPage = 0x20;
    header.relocPages = 0x10;
    const TuneInfo info = parse(header);

    CHECK(info.format == TuneFormat::Psid);
    CHECK_FALSE(info.isRsid());
    CHECK(info.version == 2);
    CHECK(info.dataOffset == 0x7C);
    CHECK(info.title == "Title");
    CHECK(info.author == "Author");
    CHECK(info.released == "1987 Released");
    CHECK(info.loadAddressInData);
    CHECK(info.loadAddress == 0x1000);
    CHECK(info.initAddress == 0x1000);
    CHECK(info.playAddress == 0x1003);
    CHECK(info.dataSize == 5);
    CHECK(info.songs == 3);
    CHECK(info.startSong == 2);
    CHECK(info.songSpeed(1) == SongSpeed::Vbi);
    CHECK(info.songSpeed(2) == SongSpeed::Cia);
    CHECK(info.songSpeed(3) == SongSpeed::Vbi);
    CHECK(info.flags == 0x0014);
    CHECK(info.videoStandard() == VideoStandard::Pal);
    CHECK_FALSE(info.musData());
    CHECK_FALSE(info.psidSpecific());
    CHECK_FALSE(info.basic());
    CHECK(info.relocStartPage == 0x20);
    CHECK(info.relocPages == 0x10);
    CHECK(info.sidCount() == 1);
    CHECK(info.sidAddress(0) == 0xD400);
    CHECK(info.sidAddress(1) == 0);
    CHECK(info.sidModel(0) == SidModel::Mos6581);
    CHECK(info.sidModel(1) == SidModel::Unknown);
}

TEST_CASE("tune header: flags")
{
    Header header;
    SUBCASE("video standard and model")
    {
        header.flags = 0b10'1000; // NTSC, 8580
        TuneInfo info = parse(header);
        CHECK(info.videoStandard() == VideoStandard::Ntsc);
        CHECK(info.sidModel(0) == SidModel::Mos8580);

        header.flags = 0b11'1100;
        info = parse(header);
        CHECK(info.videoStandard() == VideoStandard::Both);
        CHECK(info.sidModel(0) == SidModel::Both);

        header.flags = 0;
        info = parse(header);
        CHECK(info.videoStandard() == VideoStandard::Unknown);
        CHECK(info.sidModel(0) == SidModel::Unknown);
    }
    SUBCASE("MUS and PlaySID specific")
    {
        header.flags = 0x0017;
        const TuneInfo info = parse(header);
        CHECK(info.musData());
        CHECK(info.psidSpecific());
        CHECK_FALSE(info.basic());
    }
}

TEST_CASE("tune header: an RSID")
{
    Header header;
    header.magic = "RSID";
    header.play = 0;
    header.songs = 2;
    header.data = {0x01, 0x08, 0x60};
    header.init = 0x0801;
    TuneInfo info = parse(header);
    CHECK(info.isRsid());
    CHECK(info.format == TuneFormat::Rsid);
    CHECK(info.loadAddress == 0x0801);
    CHECK(info.initAddress == 0x0801);
    CHECK(info.playAddress == 0);
    // RSIDs have no speed bits: their tunes set up their own interrupts.
    CHECK(info.songSpeed(1) == SongSpeed::Cia);
    CHECK(info.songSpeed(2) == SongSpeed::Cia);
    CHECK_FALSE(info.basic());

    SUBCASE("BASIC")
    {
        header.flags = 0x0016;
        header.init = 0;
        info = parse(header);
        CHECK(info.basic());
        CHECK_FALSE(info.psidSpecific());
        CHECK(info.initAddress == 0); // BASIC tunes run from RUN, not an init address
    }
    SUBCASE("an init address of 0 means the load address")
    {
        header.init = 0;
        CHECK(parse(header).initAddress == 0x0801);
    }
}

TEST_CASE("tune header: PSID v1")
{
    Header header;
    header.version = 1;
    header.songs = 34;
    header.speed = 0x8000'0001; // songs 1 and 32
    header.flags = 0x0024;      // not in a v1 header: these bytes are data
    const TuneInfo info = parse(header);
    CHECK(info.version == 1);
    CHECK(info.dataOffset == 0x76);
    CHECK(info.flags == 0);
    CHECK(info.videoStandard() == VideoStandard::Unknown);
    CHECK(info.sidModel(0) == SidModel::Unknown);
    CHECK(info.loadAddress == 0x1000);
    CHECK(info.dataSize == 5);
    // PlaySID's rule: past 32, the bits wrap around.
    CHECK(info.songSpeed(1) == SongSpeed::Cia);
    CHECK(info.songSpeed(2) == SongSpeed::Vbi);
    CHECK(info.songSpeed(32) == SongSpeed::Cia);
    CHECK(info.songSpeed(33) == SongSpeed::Cia);
    CHECK(info.songSpeed(34) == SongSpeed::Vbi);
}

TEST_CASE("tune header: songs past 32")
{
    Header header;
    header.songs = 40;
    header.speed = 0x8000'0001;
    SUBCASE("PSID v2NG: the 32nd bit for the rest")
    {
        const TuneInfo info = parse(header);
        CHECK(info.songSpeed(1) == SongSpeed::Cia);
        CHECK(info.songSpeed(31) == SongSpeed::Vbi);
        CHECK(info.songSpeed(32) == SongSpeed::Cia);
        CHECK(info.songSpeed(33) == SongSpeed::Cia);
        CHECK(info.songSpeed(40) == SongSpeed::Cia);
    }
    SUBCASE("PlaySID specific: wraps, as in v1")
    {
        header.flags |= 0x02;
        header.speed = 0x0000'0001;
        const TuneInfo info = parse(header);
        CHECK(info.songSpeed(33) == SongSpeed::Cia);
        CHECK(info.songSpeed(34) == SongSpeed::Vbi);
    }
}

TEST_CASE("tune header: extra SIDs")
{
    Header header;
    header.version = 4;
    header.flags = 0b10'01'10'0100; // 3rd 8580, 2nd 6581, 1st 8580, PAL

    SUBCASE("three")
    {
        header.secondSid = 0x42;
        header.thirdSid = 0xE0;
        const TuneInfo info = parse(header);
        CHECK(info.sidCount() == 3);
        CHECK(info.sidAddress(0) == 0xD400);
        CHECK(info.sidAddress(1) == 0xD420);
        CHECK(info.sidAddress(2) == 0xDE00);
        CHECK(info.sidAddress(3) == 0);
        CHECK(info.sidModel(0) == SidModel::Mos8580);
        CHECK(info.sidModel(1) == SidModel::Mos6581);
        CHECK(info.sidModel(2) == SidModel::Mos8580);
    }
    SUBCASE("the 3rd at the 2nd's address doesn't count")
    {
        header.secondSid = 0x50;
        header.thirdSid = 0x50;
        const TuneInfo info = parse(header);
        CHECK(info.sidCount() == 2);
        CHECK(info.sidAddress(1) == 0xD500);
        CHECK(info.sidAddress(2) == 0);
    }
    SUBCASE("invalid addresses")
    {
        for (const std::uint8_t invalid : std::initializer_list<std::uint8_t>{0x00, 0x40, 0x41, 0x43, 0x80, 0xD0, 0xDF, 0xFF}) {
            CAPTURE(int(invalid));
            header.secondSid = invalid;
            header.thirdSid = 0;
            CHECK(parse(header).sidCount() == 1);
        }
        for (const std::uint8_t valid : std::initializer_list<std::uint8_t>{0x42, 0x7E, 0xE0, 0xFE}) {
            CAPTURE(int(valid));
            header.secondSid = valid;
            CHECK(parse(header).sidCount() == 2);
        }
    }
    SUBCASE("an invalid 2nd and a valid 3rd: the 3rd is SID 2")
    {
        header.secondSid = 0x01;
        header.thirdSid = 0x44;
        const TuneInfo info = parse(header);
        CHECK(info.sidCount() == 2);
        CHECK(info.sidAddress(1) == 0xD440);
        CHECK(info.sidModel(1) == SidModel::Mos8580); // the 3rd SID's bits
    }
    SUBCASE("versions without the fields")
    {
        header.secondSid = 0x42;
        header.thirdSid = 0x44;
        header.version = 3;
        TuneInfo info = parse(header);
        CHECK(info.sidCount() == 2);
        CHECK(info.thirdSidByte == 0);
        header.version = 2;
        info = parse(header);
        CHECK(info.sidCount() == 1);
        CHECK(info.secondSidByte == 0);
    }
}

TEST_CASE("tune header: fix-ups")
{
    Header header;
    SUBCASE("songs and start song")
    {
        header.songs = 0;
        header.startSong = 0;
        TuneInfo info = parse(header);
        CHECK(info.songs == 1);
        CHECK(info.startSong == 1);

        header.songs = 1000;
        header.startSong = 300;
        info = parse(header);
        CHECK(info.songs == 256);
        CHECK(info.startSong == 1);

        header.songs = 10;
        header.startSong = 11;
        CHECK(parse(header).startSong == 1);
    }
    SUBCASE("a load address in the header")
    {
        header.load = 0x2000;
        const TuneInfo info = parse(header);
        CHECK_FALSE(info.loadAddressInData);
        CHECK(info.loadAddress == 0x2000);
        CHECK(info.initAddress == 0x1000);
        CHECK(info.dataSize == 7);
    }
    SUBCASE("init 0 and play $FFFF")
    {
        header.init = 0;
        header.play = 0xFFFF;
        const TuneInfo info = parse(header);
        CHECK(info.initAddress == 0x1000);
        CHECK(info.playAddress == 0);
    }
    SUBCASE("a larger data offset")
    {
        header.dataOffset = 0x7E;
        header.data.insert(header.data.begin(), {0xAA, 0xBB});
        const TuneInfo info = parse(header);
        CHECK(info.loadAddress == 0x1000);
        CHECK(info.dataSize == 5);
    }
}

TEST_CASE("tune header: strings")
{
    Header header;
    SUBCASE("Windows-1252 to UTF-8")
    {
        header.name = "J\xF6rg \x96 \x80 \x81";
        header.author = std::string("\xC4\xE9\xFF", 3);
        const TuneInfo info = parse(header);
        CHECK(info.title == "J\xC3\xB6rg \xE2\x80\x93 \xE2\x82\xAC \xC2\x81");
        CHECK(info.author == "\xC3\x84\xC3\xA9\xC3\xBF");
    }
    SUBCASE("32 characters with no terminator")
    {
        header.name = std::string(32, 'N');
        header.author = std::string(32, 'A');
        header.released = std::string(32, 'R');
        const TuneInfo info = parse(header);
        CHECK(info.title == std::string(32, 'N'));
        CHECK(info.author == std::string(32, 'A'));
        CHECK(info.released == std::string(32, 'R'));
    }
    SUBCASE("stops at the first zero; trailing padding is trimmed, leading and inner spaces kept")
    {
        // "YOU HAVE MY ARP" padded to the field's end with spaces (seen 2026-11-16); a
        // leading space may be the author's centring (user decision).
        header.name = std::string("Two  \0junk", 10);
        header.author = " Deetsay ";
        header.released = std::string(32, ' ');
        const TuneInfo info = parse(header);
        CHECK(info.title == "Two");
        CHECK(info.author == " Deetsay");
        CHECK(info.released.empty());
        header.name = "Rob  Hubbard";
        CHECK(parse(header).title == "Rob  Hubbard");
    }
}

TEST_CASE("tune header: errors")
{
    const std::vector<std::uint8_t> valid = build(Header{});

    CHECK(errorFor({}) == TuneHeaderError::NotSid);
    CHECK(errorFor({'P', 'S', 'I'}) == TuneHeaderError::NotSid);
    CHECK(errorFor({'X', 'S', 'I', 'D', 0, 2}) == TuneHeaderError::NotSid);
    CHECK(errorFor({'p', 's', 'i', 'd', 0, 2}) == TuneHeaderError::NotSid);
    CHECK(errorFor({'P', 'S', 'I', 'D'}) == TuneHeaderError::Truncated);

    Header header;
    for (const std::uint16_t version : std::initializer_list<std::uint16_t>{0, 5, 0x0200, 0xFFFF}) {
        CAPTURE(version);
        header.version = version;
        CHECK(errorFor(build(header)) == TuneHeaderError::UnsupportedVersion);
    }
    header = {};
    header.magic = "RSID";
    header.version = 1;
    CHECK(errorFor(build(header)) == TuneHeaderError::UnsupportedVersion);

    header = {};
    header.dataOffset = 0x76; // inside a v2 header
    CHECK(errorFor(build(header)) == TuneHeaderError::BadDataOffset);
    header.dataOffset = static_cast<std::uint16_t>(valid.size() + 1);
    CHECK(errorFor(build(header)) == TuneHeaderError::BadDataOffset);

    header = {};
    header.data = {0x00};
    CHECK(errorFor(build(header)) == TuneHeaderError::NoData);
    header.data = {0x00, 0x10};
    CHECK(errorFor(build(header)) == TuneHeaderError::NoData);
    header.data = {};
    CHECK(errorFor(build(header)) == TuneHeaderError::NoData);
    header.load = 0x1000;
    CHECK(errorFor(build(header)) == TuneHeaderError::NoData);
    header.data = {0x60};
    CHECK(library::parseTuneHeader(build(header)));

    for (const TuneHeaderError error :
         {TuneHeaderError::None, TuneHeaderError::NotSid, TuneHeaderError::UnsupportedVersion,
          TuneHeaderError::Truncated, TuneHeaderError::BadDataOffset, TuneHeaderError::NoData}) {
        CHECK(std::strlen(library::describe(error)) > 0);
    }
}

TEST_CASE("tune header: every truncation of a file fails cleanly")
{
    for (const std::uint16_t version : std::initializer_list<std::uint16_t>{1, 2, 3, 4}) {
        Header header;
        header.version = version;
        const std::vector<std::uint8_t> file = build(header);
        const std::size_t headerSize = version == 1 ? 0x76 : 0x7C;
        for (std::size_t size = 0; size < file.size(); ++size) {
            CAPTURE(version);
            CAPTURE(size);
            // Exactly sized, so a read past the end is a heap overflow under ASan.
            const std::vector<std::uint8_t> truncated(
                file.begin(), file.begin() + static_cast<std::ptrdiff_t>(size));
            TuneHeaderError error = TuneHeaderError::None;
            const std::optional<TuneInfo> info = library::parseTuneHeader(truncated, &error);
            if (size < headerSize + 3) {
                CHECK_FALSE(info);
                CHECK(error != TuneHeaderError::None);
            } else {
                REQUIRE(info);
                CHECK(info->dataSize == size - headerSize - 2);
            }
        }
    }
}

bool isValidUtf8(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 0;
        if (length == 0 || i + length > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += length;
    }
    return true;
}

void checkInvariants(const TuneInfo& info, std::size_t fileSize)
{
    CHECK(info.songs >= 1);
    CHECK(info.songs <= 256);
    CHECK(info.startSong >= 1);
    CHECK(info.startSong <= info.songs);
    CHECK(info.sidCount() >= 1);
    CHECK(info.sidCount() <= 3);
    CHECK(info.dataSize >= 1);
    CHECK(info.dataSize <= fileSize);
    CHECK(info.dataOffset <= fileSize);
    CHECK(info.version >= 1);
    CHECK(info.version <= 4);
    CHECK(isValidUtf8(info.title));
    CHECK(isValidUtf8(info.author));
    CHECK(isValidUtf8(info.released));
    for (std::uint32_t song = 0; song <= 300; song += 37) {
        (void)info.songSpeed(song);
    }
    for (std::uint32_t sid = 0; sid < 5; ++sid) {
        (void)info.sidModel(sid);
        (void)info.sidAddress(sid);
    }
}

TEST_CASE("tune header: fuzzed files never crash")
{
    std::mt19937 random(0x5eed);
    std::vector<std::vector<std::uint8_t>> seeds;
    for (const std::uint16_t version : std::initializer_list<std::uint16_t>{1, 2, 3, 4}) {
        Header header;
        header.version = version;
        header.secondSid = 0x42;
        header.thirdSid = 0x44;
        seeds.push_back(build(header));
        header.magic = "RSID";
        seeds.push_back(build(header));
    }

    int parsed = 0;
    constexpr int rounds = 20000;
    for (int round = 0; round < rounds; ++round) {
        std::vector<std::uint8_t> file = seeds[random() % seeds.size()];
        const int mutations = 1 + static_cast<int>(random() % 8);
        for (int m = 0; m < mutations; ++m) {
            switch (random() % 5) {
            case 0: // a random byte, mostly in the header
                if (!file.empty()) {
                    const std::size_t offset = random() % std::min<std::size_t>(file.size(), 0x80);
                    file[offset] = static_cast<std::uint8_t>(random());
                }
                break;
            case 1: // a bit flip anywhere
                if (!file.empty()) {
                    file[random() % file.size()] ^= static_cast<std::uint8_t>(1u << (random() % 8));
                }
                break;
            case 2: // cut short
                file.resize(random() % (file.size() + 1));
                break;
            case 3: // extended with garbage
                for (unsigned n = random() % 64; n > 0; --n) {
                    file.push_back(static_cast<std::uint8_t>(random()));
                }
                break;
            default: // an extreme 16-bit field
                if (file.size() >= 0x12) {
                    const std::size_t offset = 4 + 2 * (random() % 7);
                    file[offset] = random() % 2 ? 0xFF : 0x00;
                    file[offset + 1] = random() % 2 ? 0xFF : 0x00;
                }
                break;
            }
        }
        file.shrink_to_fit();
        TuneHeaderError error = TuneHeaderError::None;
        const std::optional<TuneInfo> info = library::parseTuneHeader(file, &error);
        if (info) {
            ++parsed;
            CHECK(error == TuneHeaderError::None);
            checkInvariants(*info, file.size());
        } else {
            CHECK(error != TuneHeaderError::None);
        }
    }
    // Both paths ran plenty.
    MESSAGE(parsed << " of " << rounds << " fuzzed files parsed");
    CHECK(parsed > rounds / 10);
    CHECK(parsed < rounds * 9 / 10);

    // Random bytes behind a valid magic.
    for (int round = 0; round < 5000; ++round) {
        std::vector<std::uint8_t> file(random() % 300);
        for (std::uint8_t& byte : file) {
            byte = static_cast<std::uint8_t>(random());
        }
        if (file.size() >= 4) {
            std::memcpy(file.data(), random() % 2 ? "PSID" : "RSID", 4);
        }
        if (const std::optional<TuneInfo> info = library::parseTuneHeader(file)) {
            checkInvariants(*info, file.size());
        }
    }
}

TEST_CASE("tune header: agrees with libsidplayfp")
{
    std::mt19937 random(0xC64);
    constexpr int rounds = 3000;
    int compared = 0;
    for (int round = 0; round < rounds; ++round) {
        Header header;
        header.magic = random() % 4 == 0 ? "RSID" : "PSID";
        header.version = static_cast<std::uint16_t>(1 + random() % 4);
        header.songs =
            static_cast<std::uint16_t>(random() % 3 == 0 ? random() % 300 : 1 + random() % 40);
        header.startSong = static_cast<std::uint16_t>(random() % (header.songs + 3));
        header.speed = static_cast<std::uint32_t>(random());
        header.flags = static_cast<std::uint16_t>(random() & 0x03FE);
        header.secondSid = static_cast<std::uint8_t>(random());
        header.thirdSid =
            random() % 3 == 0 ? header.secondSid : static_cast<std::uint8_t>(random());
        header.init = static_cast<std::uint16_t>(random() % 3 == 0 ? 0 : 0x1000 + random() % 8);
        header.play =
            static_cast<std::uint16_t>(random() % 4 == 0 ? 0xFFFF : random() % 2 ? 0 : 0x1003);
        header.name = std::string("N\xE4me\x93") + std::to_string(round);
        if (random() % 4 == 0) {
            header.load = 0x1000;
            header.data.erase(header.data.begin(), header.data.begin() + 2);
        }
        if (header.magic == "RSID") {
            // What libsidplayfp insists on, so most of them load.
            header.load = 0;
            header.play = 0;
            header.speed = 0;
            header.data = {0x00, 0x10, 0x60, 0x60};
            if (header.flags & 0x02) {
                header.init = 0;
            }
        }
        if (random() % 8 == 0) {
            header.relocStartPage = static_cast<std::uint8_t>(random());
            header.relocPages = static_cast<std::uint8_t>(random() % 16);
        }
        CAPTURE(round);
        if (test::checkAgainstLibsidplayfp(build(header))) {
            ++compared;
        }
    }
    // Enough of them that libsidplayfp accepts, for the comparison to mean something.
    MESSAGE(compared << " of " << rounds << " headers compared with libsidplayfp");
    CHECK(compared > rounds / 2);
}

} // namespace
} // namespace flipsid
