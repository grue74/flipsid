// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Just enough of a PSID/RSID file to tell whether an Ultimate's SID player can play it
// (docs/ultimate-rest-api.md, "Firmware bug: tunes that reach the last page of memory"):
// firmware without PR #960 crashes on tunes ending in $FF00-$FFFE and refuses those ending
// at $FFFF. Read from the bytes about to be uploaded, so it needs no player or library.
//
//     std::string error;
//     const auto image = parseSidImage(bytes, error);
//     if (image && checkFit(*image, hasLastPageFix(info.firmware)) != TuneFit::Ok) skip();

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace flipsid::ultimate {

struct SidImage {
    bool rsid = false;
    std::uint16_t version = 0;
    std::uint16_t loadAddress = 0;  // the effective one (from the data when the header says 0)
    std::uint32_t endAddress = 0;   // the last byte loaded; above $FFFF it doesn't fit
    std::uint16_t initAddress = 0;
    std::uint16_t playAddress = 0;
    std::uint16_t songs = 0;
    std::uint16_t startSong = 0;
    bool operator==(const SidImage&) const = default;
};

// On failure returns nullopt and says why in error.
std::optional<SidImage> parseSidImage(std::span<const std::uint8_t> data, std::string& error);

enum class TuneFit : std::uint8_t {
    Ok,
    LastPage,  // ends in $FF00-$FFFE: the firmware's player crashes without the fix
    LastByte,  // ends at $FFFF: refused with 415 without the fix
    TooBig     // ends past $FFFF
};
// Why a tune doesn't fit, for the device's status ("fits" for Ok).
const char* describe(TuneFit fit);

TuneFit checkFit(const SidImage& image, bool lastPageFix);

} // namespace flipsid::ultimate
