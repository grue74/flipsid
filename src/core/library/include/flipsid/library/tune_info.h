// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// PSID/RSID headers (HVSC's DOCUMENTS/SID_file_format.txt), read without libsidplayfp so
// the library can index 61k tunes quickly and on any thread. TuneInfo is the compact
// model the index keeps per tune; with the file's MD5 (md5.h) it's what the browser,
// search and tune info panel show without loading the tune.
//
// The parser checks only what it needs to read the header. libsidplayfp checks more when
// the tune is played (RSID's reserved fields, the relocation range, over 64 KB of data,
// an RSID init address under ROM), and a tune that fails those is still indexed, so it
// can be found and its error shown.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace flipsid::library {

enum class TuneFormat : std::uint8_t {
    Psid,
    Rsid, // needs a real C64 environment
};

// The header's two-bit fields, with their bit values.
enum class SidModel : std::uint8_t { Unknown = 0, Mos6581 = 1, Mos8580 = 2, Both = 3 };
enum class VideoStandard : std::uint8_t { Unknown = 0, Pal = 1, Ntsc = 2, Both = 3 };

// How the play routine is called: by the video interrupt (50 Hz PAL, 60 Hz NTSC) or by
// CIA 1 timer A (60 Hz by default; the tune may reprogram it).
enum class SongSpeed : std::uint8_t { Vbi, Cia };

inline constexpr std::uint16_t maxSongs = 256;

struct TuneInfo {
    // UTF-8, from the header's Windows-1252; up to 32 characters each, and not trimmed.
    std::string title;
    std::string author;
    std::string released; // e.g. "1987 Firebird"; once called "copyright"

    std::uint32_t speed = 0;    // the header's speed bits; see songSpeed()
    std::uint32_t dataSize = 0; // C64 data bytes, without a load address in front of them
    // Effective values: the load address comes from the data's first two bytes when the
    // header has 0 (as in all of HVSC), and an init address of 0 means the load address,
    // except for BASIC tunes, which keep 0. A play address of 0 (and $FFFF, which
    // libsidplayfp treats the same) means init installs its own interrupt handler.
    std::uint16_t loadAddress = 0;
    std::uint16_t initAddress = 0;
    std::uint16_t playAddress = 0;
    // Fixed up as libsidplayfp does: 0 songs is 1, more than 256 is 256, and a start
    // song outside 1..songs is 1.
    std::uint16_t songs = 1;
    std::uint16_t startSong = 1;
    std::uint16_t flags = 0;      // version 2 and up; 0 for version 1
    std::uint16_t dataOffset = 0; // where the C64 data (or its load address) starts
    TuneFormat format = TuneFormat::Psid;
    std::uint8_t version = 0;     // 1-4 (RSID: 2-4)
    bool loadAddressInData = true; // the header's load address was 0
    std::uint8_t relocStartPage = 0;
    std::uint8_t relocPages = 0;
    // The header's bytes for the 2nd and 3rd SID ($42 is $D420), as read: 0 when the
    // version doesn't have the field. Invalid values mean no such SID; see sidAddress().
    std::uint8_t secondSidByte = 0;
    std::uint8_t thirdSidByte = 0;

    bool isRsid() const { return format == TuneFormat::Rsid; }
    // Flags bit 0: Compute!'s Sidplayer data, which needs a player merged in.
    bool musData() const { return (flags & 0x01) != 0; }
    // Flags bit 1 means "PlaySID specific" (e.g. PlaySID samples) in a PSID, and "run
    // the BASIC part" in an RSID, whose init address is then 0.
    bool psidSpecific() const { return format == TuneFormat::Psid && (flags & 0x02) != 0; }
    bool basic() const { return format == TuneFormat::Rsid && (flags & 0x02) != 0; }
    VideoStandard videoStandard() const { return static_cast<VideoStandard>((flags >> 2) & 3); }

    // SIDs the tune uses: 1-3. The extra ones count only when their address is valid:
    // even, $D420-$D7F0 or $DE00-$DFE0, and the 3rd not the same as the 2nd. An invalid
    // 2nd SID with a valid 3rd makes the 3rd SID number 2, as in libsidplayfp.
    std::uint32_t sidCount() const;
    // The address of SID `index` (0-based; SID 1 is $D400), or 0 when there isn't one.
    std::uint16_t sidAddress(std::uint32_t index) const;
    // The header's model for SID `index` (0-based). Unknown for an extra SID means "the
    // same as SID 1" (the format's rule), which is left to the caller.
    SidModel sidModel(std::uint32_t index) const;
    // The speed of a song (1-based). RSIDs are always CIA. Songs past 32 reuse bit 31,
    // except in version 1 and PlaySID-specific tunes, where they wrap around (song 33 is
    // song 1's bit), as libsidplayfp plays them.
    SongSpeed songSpeed(std::uint32_t song) const;
};

enum class TuneHeaderError : std::uint8_t {
    None,
    NotSid,             // no 'PSID' or 'RSID' magic
    UnsupportedVersion, // PSID 1-4 and RSID 2-4 exist
    Truncated,          // the file ends inside the header
    BadDataOffset,      // the data would start inside the header or past the file's end
    NoData,             // no C64 data (after the load address)
};

// A short English description, e.g. "not a PSID or RSID file".
const char* describe(TuneHeaderError error);

// What parseTuneHeader() and windows1252ToUtf8() make, as a number: the index cache keeps
// their results (catalog.h), and a cache from another version is read again in full.
// Bump it whenever either one's output changes.
constexpr std::uint32_t tuneParserVersion = 2; // 2: header strings trimmed of spaces

// Reads the header of a PSID/RSID file (the whole file, or at least its header and the
// data's first two bytes; dataSize counts only what's passed). Never reads past the span.
std::optional<TuneInfo> parseTuneHeader(std::span<const std::uint8_t> file,
                                        TuneHeaderError* error = nullptr);

// Windows-1252 to UTF-8, the encoding the SID format specifies for its strings (it
// differs from Latin-1 only in 0x80-0x9F; HVSC #85's headers have none of those). The
// five bytes Windows-1252 leaves undefined map to the C1 controls, as in Latin-1.
std::string windows1252ToUtf8(std::string_view text);

} // namespace flipsid::library
