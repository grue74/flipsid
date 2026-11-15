// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/tune_info.h>

#include <algorithm>

namespace flipsid::library {
namespace {

// Offsets from SID_file_format.txt. Every field is big-endian.
constexpr std::size_t versionOffset = 0x04;
constexpr std::size_t dataOffsetOffset = 0x06;
constexpr std::size_t loadOffset = 0x08;
constexpr std::size_t initOffset = 0x0A;
constexpr std::size_t playOffset = 0x0C;
constexpr std::size_t songsOffset = 0x0E;
constexpr std::size_t startSongOffset = 0x10;
constexpr std::size_t speedOffset = 0x12;
constexpr std::size_t nameOffset = 0x16;
constexpr std::size_t authorOffset = 0x36;
constexpr std::size_t releasedOffset = 0x56;
constexpr std::size_t flagsOffset = 0x76;
constexpr std::size_t relocStartOffset = 0x78;
constexpr std::size_t relocPagesOffset = 0x79;
constexpr std::size_t secondSidOffset = 0x7A;
constexpr std::size_t thirdSidOffset = 0x7B;
constexpr std::size_t stringSize = 32;
constexpr std::size_t v1HeaderSize = 0x76;
constexpr std::size_t v2HeaderSize = 0x7C;

std::uint16_t be16(std::span<const std::uint8_t> file, std::size_t offset)
{
    return static_cast<std::uint16_t>((file[offset] << 8) | file[offset + 1]);
}

std::uint32_t be32(std::span<const std::uint8_t> file, std::size_t offset)
{
    return (static_cast<std::uint32_t>(be16(file, offset)) << 16) | be16(file, offset + 2);
}

std::string headerString(std::span<const std::uint8_t> file, std::size_t offset)
{
    const auto* begin = reinterpret_cast<const char*>(file.data() + offset);
    // All 32 bytes are text when there's no terminator (the format allows that).
    const auto* end = std::find(begin, begin + stringSize, '\0');
    std::string_view text(begin, static_cast<std::size_t>(end - begin));
    // A few files pad the field to its end with spaces ("YOU HAVE MY ARP      ",
    // 2026-11-16): not part of the name. Leading spaces stay (user decision): an author
    // may have centred the title for a 40-column screen.
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return windows1252ToUtf8(text);
}

// Extra SIDs: even middle bytes in $42-$7F ($D420-$D7F0) or $E0-$FE ($DE00-$DFE0).
bool validSidByte(std::uint8_t value)
{
    return (value & 1) == 0 && value > 0x41 && (value < 0x80 || value > 0xDF);
}

// 0x80-0x9F, where Windows-1252 has its own characters; 0 where it has none.
constexpr char16_t windows1252High[32] = {
    0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0,      0x017D, 0,      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178,
};

void appendUtf8(std::string& out, char32_t c)
{
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

} // namespace

std::uint32_t TuneInfo::sidCount() const
{
    std::uint32_t count = 1;
    while (count < 3 && sidAddress(count) != 0) {
        ++count;
    }
    return count;
}

std::uint16_t TuneInfo::sidAddress(std::uint32_t index) const
{
    // Which header field each extra SID comes from, as libsidplayfp reads them: the 3rd
    // counts only if it isn't the 2nd's byte, even when the 2nd is invalid.
    const bool second = validSidByte(secondSidByte);
    const bool third = thirdSidByte != secondSidByte && validSidByte(thirdSidByte);
    const auto address = [](std::uint8_t byte) {
        return static_cast<std::uint16_t>(0xD000 | (byte << 4));
    };
    switch (index) {
    case 0:
        return 0xD400;
    case 1:
        if (second) {
            return address(secondSidByte);
        }
        return third ? address(thirdSidByte) : 0;
    case 2:
        return second && third ? address(thirdSidByte) : 0;
    default:
        return 0;
    }
}

SidModel TuneInfo::sidModel(std::uint32_t index) const
{
    if (index >= 3 || sidAddress(index) == 0) {
        return SidModel::Unknown;
    }
    // Bits 4-5 for SID 1, 6-7 for the 2nd SID field, 8-9 for the 3rd.
    int shift = 4;
    if (index == 1) {
        shift = validSidByte(secondSidByte) ? 6 : 8;
    } else if (index == 2) {
        shift = 8;
    }
    return static_cast<SidModel>((flags >> shift) & 3);
}

SongSpeed TuneInfo::songSpeed(std::uint32_t song) const
{
    if (isRsid()) {
        return SongSpeed::Cia;
    }
    const std::uint32_t index = song == 0 ? 0 : song - 1;
    // Version 1 and PlaySID-specific tunes follow PlaySID, which wraps; the rest follow
    // PSID v2NG, which gives every song past 32 the 32nd bit.
    const bool wraps = version == 1 || psidSpecific();
    const std::uint32_t bit = wraps ? index % 32 : std::min<std::uint32_t>(index, 31);
    return ((speed >> bit) & 1) != 0 ? SongSpeed::Cia : SongSpeed::Vbi;
}

const char* describe(TuneHeaderError error)
{
    switch (error) {
    case TuneHeaderError::None:
        return "no error";
    case TuneHeaderError::NotSid:
        return "not a PSID or RSID file";
    case TuneHeaderError::UnsupportedVersion:
        return "unsupported PSID/RSID version";
    case TuneHeaderError::Truncated:
        return "the file ends inside the header";
    case TuneHeaderError::BadDataOffset:
        return "the header's data offset is outside the file";
    case TuneHeaderError::NoData:
        return "the file has no C64 data";
    }
    return "unknown error";
}

std::optional<TuneInfo> parseTuneHeader(std::span<const std::uint8_t> file, TuneHeaderError* error)
{
    const auto fail = [error](TuneHeaderError why) -> std::optional<TuneInfo> {
        if (error != nullptr) {
            *error = why;
        }
        return std::nullopt;
    };
    if (error != nullptr) {
        *error = TuneHeaderError::None;
    }

    if (file.size() < 4 || file[1] != 'S' || file[2] != 'I' || file[3] != 'D' ||
        (file[0] != 'P' && file[0] != 'R')) {
        return fail(TuneHeaderError::NotSid);
    }
    TuneInfo info;
    info.format = file[0] == 'R' ? TuneFormat::Rsid : TuneFormat::Psid;

    if (file.size() < versionOffset + 2) {
        return fail(TuneHeaderError::Truncated);
    }
    const std::uint16_t version = be16(file, versionOffset);
    const std::uint16_t lowestVersion = info.isRsid() ? 2 : 1;
    if (version < lowestVersion || version > 4) {
        return fail(TuneHeaderError::UnsupportedVersion);
    }
    info.version = static_cast<std::uint8_t>(version);
    const std::size_t headerSize = version == 1 ? v1HeaderSize : v2HeaderSize;
    if (file.size() < headerSize) {
        return fail(TuneHeaderError::Truncated);
    }

    info.dataOffset = be16(file, dataOffsetOffset);
    if (info.dataOffset < headerSize || info.dataOffset > file.size()) {
        return fail(TuneHeaderError::BadDataOffset);
    }

    const std::uint16_t load = be16(file, loadOffset);
    const std::uint16_t init = be16(file, initOffset);
    const std::uint16_t play = be16(file, playOffset);
    const std::uint16_t songs = be16(file, songsOffset);
    const std::uint16_t startSong = be16(file, startSongOffset);
    info.speed = be32(file, speedOffset);
    info.title = headerString(file, nameOffset);
    info.author = headerString(file, authorOffset);
    info.released = headerString(file, releasedOffset);

    if (version >= 2) {
        info.flags = be16(file, flagsOffset);
        info.relocStartPage = file[relocStartOffset];
        info.relocPages = file[relocPagesOffset];
        if (version >= 3) {
            info.secondSidByte = file[secondSidOffset];
        }
        if (version >= 4) {
            info.thirdSidByte = file[thirdSidOffset];
        }
    }

    std::size_t dataSize = file.size() - info.dataOffset;
    info.loadAddressInData = load == 0;
    if (info.loadAddressInData) {
        if (dataSize < 2) {
            return fail(TuneHeaderError::NoData);
        }
        info.loadAddress = static_cast<std::uint16_t>(file[info.dataOffset] |
                                                      (file[info.dataOffset + 1] << 8));
        dataSize -= 2;
    } else {
        info.loadAddress = load;
    }
    if (dataSize == 0) {
        return fail(TuneHeaderError::NoData);
    }
    info.dataSize = static_cast<std::uint32_t>(std::min<std::size_t>(dataSize, UINT32_MAX));

    info.initAddress = (init == 0 && !info.basic()) ? info.loadAddress : init;
    info.playAddress = play == 0xFFFF ? 0 : play;
    info.songs = std::clamp<std::uint16_t>(songs, 1, maxSongs);
    info.startSong = (startSong == 0 || startSong > info.songs) ? 1 : startSong;
    return info;
}

std::string windows1252ToUtf8(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (const char byte : text) {
        const auto c = static_cast<unsigned char>(byte);
        if (c >= 0x80 && c < 0xA0 && windows1252High[c - 0x80] != 0) {
            appendUtf8(out, windows1252High[c - 0x80]);
        } else {
            appendUtf8(out, c);
        }
    }
    return out;
}

} // namespace flipsid::library
