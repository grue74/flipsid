// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Checks core/library's header parser against libsidplayfp's reading of the same file,
// for the hand-made headers (library_tune_info_test.cpp) and the real collection
// (library_hvsc_test.cpp).

#pragma once

#include <flipsid/library/tune_info.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace flipsid::test {

// Our parser drops the trailing spaces a few files pad a header string with, and keeps
// leading ones (an author's centring, tune_info.cpp); libsidplayfp keeps both.
inline std::string withoutTrailingSpaces(std::string text)
{
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    return text;
}

// libsidplayfp reads what it plays: our parser should agree with it on every field
// both have, for any header it accepts. Returns whether libsidplayfp accepted it.
inline bool checkAgainstLibsidplayfp(std::span<const std::uint8_t> file)
{
    SidTune tune(file.data(), static_cast<std::uint_least32_t>(file.size()));
    library::TuneHeaderError error = library::TuneHeaderError::None;
    const std::optional<library::TuneInfo> info = library::parseTuneHeader(file, &error);
    if (!tune.getStatus()) {
        return false; // libsidplayfp is stricter (RSID fields, relocation, ROM init, MUS)
    }
    if (!info) {
        // The one header libsidplayfp takes and we don't: data starting inside the header.
        CHECK(error == library::TuneHeaderError::BadDataOffset);
        return true;
    }
    const SidTuneInfo& lib = *tune.getInfo();
    CHECK(info->loadAddress == lib.loadAddr());
    CHECK(info->initAddress == lib.initAddr());
    CHECK(info->playAddress == lib.playAddr());
    CHECK(info->songs == lib.songs());
    CHECK(info->startSong == lib.startSong());
    CHECK(info->dataSize == lib.c64dataLen());
    CHECK(static_cast<int>(info->sidCount()) == lib.sidChips());
    for (std::uint32_t sid = 0; sid < info->sidCount(); ++sid) {
        CAPTURE(sid);
        CHECK(info->sidAddress(sid) == lib.sidChipBase(sid));
        CHECK(static_cast<int>(info->sidModel(sid)) == static_cast<int>(lib.sidModel(sid)));
    }
    // libsidplayfp says "any clock" for MUS data, whatever the bits say; that's its
    // playback decision, not the header's.
    if (!info->musData()) {
        CHECK(static_cast<int>(info->videoStandard()) == static_cast<int>(lib.clockSpeed()));
    }
    SidTuneInfo::compatibility_t compatibility = SidTuneInfo::COMPATIBILITY_C64;
    if (info->basic()) {
        compatibility = SidTuneInfo::COMPATIBILITY_BASIC;
    } else if (info->isRsid()) {
        compatibility = SidTuneInfo::COMPATIBILITY_R64;
    } else if (info->version == 1 || info->psidSpecific()) {
        compatibility = SidTuneInfo::COMPATIBILITY_PSID;
    }
    CHECK(lib.compatibility() == compatibility);
    // libsidplayfp normalises the relocation range; we keep the header's bytes.
    if (info->relocStartPage != 0xFF && info->relocPages != 0) {
        CHECK(info->relocStartPage == lib.relocStartPage());
        CHECK(info->relocPages == lib.relocPages());
    }
    REQUIRE(lib.numberOfInfoStrings() == 3);
    CHECK(info->title == withoutTrailingSpaces(library::windows1252ToUtf8(lib.infoString(0))));
    CHECK(info->author == withoutTrailingSpaces(library::windows1252ToUtf8(lib.infoString(1))));
    CHECK(info->released == withoutTrailingSpaces(library::windows1252ToUtf8(lib.infoString(2))));
    // With 0 songs in the header, libsidplayfp fixes the count only after it has built
    // its speed table, which then stays at its defaults (VBI).
    const bool noSongs = file[0x0E] == 0 && file[0x0F] == 0;
    for (std::uint32_t song = 1; song <= info->songs && !noSongs; ++song) {
        CAPTURE(song);
        tune.selectSong(song);
        const bool cia = tune.getInfo()->songSpeed() == SidTuneInfo::SPEED_CIA_1A;
        CHECK((info->songSpeed(song) == library::SongSpeed::Cia) == cia);
    }
    return true;
}

} // namespace flipsid::test
