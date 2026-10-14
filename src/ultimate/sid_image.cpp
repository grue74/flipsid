// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ultimate/sid_image.h>

#include <cstring>

namespace flipsid::ultimate {

namespace {

// The version 1 header; versions 2-4 add six bytes (0x7C), which this doesn't need.
constexpr std::size_t minHeaderSize = 0x76;

std::uint16_t be16(std::span<const std::uint8_t> data, std::size_t at)
{
    return static_cast<std::uint16_t>((data[at] << 8) | data[at + 1]);
}

} // namespace

std::optional<SidImage> parseSidImage(std::span<const std::uint8_t> data, std::string& error)
{
    if (data.size() < minHeaderSize) {
        error = "too short for a SID file";
        return std::nullopt;
    }
    SidImage image;
    if (std::memcmp(data.data(), "PSID", 4) == 0) {
        image.rsid = false;
    } else if (std::memcmp(data.data(), "RSID", 4) == 0) {
        image.rsid = true;
    } else {
        error = "not a PSID or RSID file";
        return std::nullopt;
    }
    image.version = be16(data, 4);
    if (image.version < 1 || image.version > 4) {
        error = "unknown SID file version " + std::to_string(image.version);
        return std::nullopt;
    }
    const std::size_t dataOffset = be16(data, 6);
    if (dataOffset < minHeaderSize || dataOffset > data.size()) {
        error = "bad data offset " + std::to_string(dataOffset);
        return std::nullopt;
    }
    std::size_t start = dataOffset;
    image.loadAddress = be16(data, 8);
    if (image.loadAddress == 0) {
        // The load address is then the data's first two bytes, little-endian, which
        // aren't loaded themselves.
        if (data.size() < start + 2) {
            error = "no load address in the data";
            return std::nullopt;
        }
        image.loadAddress = static_cast<std::uint16_t>(data[start] | (data[start + 1] << 8));
        start += 2;
    }
    const std::size_t length = data.size() - start;
    if (length == 0) {
        error = "no data after the header";
        return std::nullopt;
    }
    image.endAddress = static_cast<std::uint32_t>(image.loadAddress + length - 1);
    image.initAddress = be16(data, 10);
    image.playAddress = be16(data, 12);
    image.songs = be16(data, 14);
    image.startSong = be16(data, 16);
    return image;
}

const char* describe(TuneFit fit)
{
    switch (fit) {
    case TuneFit::Ok:
        return "fits";
    case TuneFit::LastPage:
        return "it reaches $FF00-$FFFE, which crashes this firmware's SID player (an "
               "Ultimate bug, fixed by PR #960)";
    case TuneFit::LastByte:
        return "it ends at $FFFF, which this firmware refuses (an Ultimate bug, fixed by "
               "PR #960)";
    case TuneFit::TooBig:
        return "it doesn't fit in the C64's memory (it ends past $FFFF)";
    }
    return "?";
}

TuneFit checkFit(const SidImage& image, bool lastPageFix)
{
    if (image.endAddress > 0xFFFF) {
        return TuneFit::TooBig;
    }
    if (lastPageFix) {
        return TuneFit::Ok;
    }
    if (image.endAddress == 0xFFFF) {
        return TuneFit::LastByte;
    }
    if (image.endAddress >= 0xFF00) {
        return TuneFit::LastPage;
    }
    return TuneFit::Ok;
}

} // namespace flipsid::ultimate
