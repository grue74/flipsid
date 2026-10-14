// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A small HVSC-like collection written into a temporary folder for core/library's scan,
// index, search and service tests: hand-made PSID/RSID files in MUSICIANS/, GAMES/, DEMOS/
// and a user's own folder, plus DOCUMENTS/ with a Songlengths.md5, STIL.txt, BUGlist.txt
// and hv_sids.txt that describe them. No HVSC files are copied (CLAUDE.md); every byte is
// made here.

#pragma once

#include "temp_dir.h"

#include <flipsid/library/md5.h>

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace flipsid::test {

// A tune file's header fields (SID_file_format.txt); strings are Windows-1252 bytes.
struct TuneSpec {
    std::string path; // from the root: "MUSICIANS/H/Hubbard_Rob/Commando.sid"
    std::string title = "Title";
    std::string author = "Author";
    std::string released = "1987 Released";
    bool rsid = false;
    std::uint16_t songs = 1;
    std::uint16_t startSong = 1;
    std::uint32_t speed = 0;        // bit n set: song n+1 is CIA-timed
    std::uint16_t flags = 0x0014;   // PAL, 6581
    std::uint8_t secondSid = 0;     // $42 is $D420; makes it version 3
    // Songlengths.md5's lengths for it, as the file writes them ("3:12 0:05.5"); empty:
    // not in Songlengths.md5.
    std::string lengths = "3:00";
    std::string stil;               // STIL.txt's lines for it, without the path line
    std::string bug;                // BUGlist.txt's BUG text for it
    std::uint8_t dataByte = 0x60;   // varies the data, so the MD5s differ
};

inline std::vector<std::uint8_t> makeTuneFile(const TuneSpec& spec)
{
    constexpr std::size_t headerSize = 0x7C;
    std::vector<std::uint8_t> file(headerSize, 0);
    const auto put16 = [&file](std::size_t offset, unsigned value) {
        file[offset] = static_cast<std::uint8_t>(value >> 8);
        file[offset + 1] = static_cast<std::uint8_t>(value & 0xFF);
    };
    const auto putText = [&file](std::size_t offset, std::string_view text) {
        std::memcpy(file.data() + offset, text.data(), std::min<std::size_t>(text.size(), 32));
    };
    putText(0x00, spec.rsid ? "RSID" : "PSID");
    put16(0x04, spec.secondSid != 0 ? 3 : 2);
    put16(0x06, headerSize);
    put16(0x08, 0);
    put16(0x0A, 0x1000);
    put16(0x0C, spec.rsid ? 0 : 0x1003);
    put16(0x0E, spec.songs);
    put16(0x10, spec.startSong);
    put16(0x12, spec.speed >> 16);
    put16(0x14, spec.speed & 0xFFFF);
    putText(0x16, spec.title);
    putText(0x36, spec.author);
    putText(0x56, spec.released);
    put16(0x76, spec.flags);
    file[0x7A] = spec.secondSid;
    // Load address $1000, then init: rts, play: rts.
    for (const std::uint8_t byte : std::initializer_list<std::uint8_t>{0x00, 0x10, 0x60, 0x60, 0x60}) {
        file.push_back(byte);
    }
    file.push_back(spec.dataByte);
    return file;
}

inline void writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

inline void writeText(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(out.good());
}

// The tunes the fake collection has unless a test gives its own.
inline std::vector<TuneSpec> defaultTunes()
{
    std::vector<TuneSpec> tunes;
    TuneSpec commando;
    commando.path = "MUSICIANS/H/Hubbard_Rob/Commando.sid";
    commando.title = "Commando";
    commando.author = "Rob Hubbard";
    commando.released = "1985 Elite";
    commando.songs = 3;
    commando.lengths = "3:55.594 1:01.288 0:06";
    commando.stil = "COMMENT: The high score music is in subtune 3.\n";
    commando.dataByte = 1;
    tunes.push_back(commando);

    TuneSpec delta;
    delta.path = "MUSICIANS/H/Hubbard_Rob/Delta.sid";
    delta.title = "Delta";
    delta.author = "Rob Hubbard";
    delta.released = "1987 Thalamus";
    delta.songs = 2;
    delta.speed = 0b10; // song 2 is CIA-timed
    delta.flags = 0x0024; // PAL, 8580
    delta.lengths = "12:00 0:30";
    delta.dataByte = 2;
    tunes.push_back(delta);

    TuneSpec wizball;
    wizball.path = "MUSICIANS/G/Galway_Martin/Wizball.sid";
    wizball.title = "Wizball";
    wizball.author = "Martin Galway";
    wizball.released = "1987 Ocean";
    wizball.lengths = "5:30";
    wizball.stil = "  TITLE: Hungarian Rhapsody No. 2 [from Rob's radio] (0:10)\n"
                   " ARTIST: Franz Liszt\n";
    wizball.bug = "Falls out of sync after a while";
    wizball.dataByte = 3;
    tunes.push_back(wizball);

    TuneSpec ace;
    ace.path = "GAMES/A-F/Ace.sid";
    ace.title = "Ace";
    ace.author = "<?>";
    ace.released = "198? Cascade";
    ace.rsid = true;
    ace.flags = 0x0008 | 0x0010; // NTSC, 6581
    ace.lengths = "1:00";
    ace.dataByte = 4;
    tunes.push_back(ace);

    TuneSpec stereo;
    stereo.path = "DEMOS/0-9/2SID_Demo.sid";
    stereo.title = "Stereo Demo";
    stereo.author = "M\xF6rk"; // "Mörk" in Windows-1252
    stereo.released = "2021 Hruske";
    stereo.flags = 0x0024 | 0x0080; // PAL, 8580; 2nd SID 8580
    stereo.secondSid = 0x42;
    stereo.lengths = "2:00";
    stereo.dataByte = 5;
    tunes.push_back(stereo);

    TuneSpec own;
    own.path = "my tunes/Filter Copy.sid";
    own.title = "Filter";
    own.author = "4-Mat";
    own.released = "1994-95 Orange";
    own.lengths = "";
    own.dataByte = 6;
    tunes.push_back(own);
    return tunes;
}

// Writes the collection: the tunes, a readme and a broken .sid that aren't tunes, and the
// DOCUMENTS files.
class FakeCollection {
public:
    explicit FakeCollection(std::vector<TuneSpec> tunes = defaultTunes()) : tunes_(std::move(tunes))
    {
        for (const TuneSpec& tune : tunes_) {
            writeBytes(root() / tune.path, makeTuneFile(tune));
        }
        writeText(root() / "MUSICIANS" / "readme.txt", "not a tune\n");
        writeText(root() / "DEMOS" / "0-9" / "Broken.sid", "PSIDnot really");
        writeDocuments();
    }

    const std::filesystem::path& root() const { return root_; }
    const std::filesystem::path& base() const { return dir_.path(); }
    const std::vector<TuneSpec>& tunes() const { return tunes_; }

    static library::Md5 md5Of(const TuneSpec& tune)
    {
        return library::hvscMd5(makeTuneFile(tune));
    }

    void writeDocuments()
    {
        std::string songLengths = "[Database]\r\n";
        std::string stil = "#  STIL v85 - SID Tune Information List\r\n\r\n";
        std::string bugs = "#  The High Voltage SID Collection (HVSC) Bugged Tunes List\r\n\r\n";
        for (const TuneSpec& tune : tunes_) {
            if (!tune.lengths.empty()) {
                songLengths += "; /" + tune.path + "\r\n" + md5Of(tune).hex() + "=" + tune.lengths +
                               "\r\n";
            }
            if (!tune.stil.empty()) {
                stil += "/" + tune.path + "\r\n" + tune.stil + "\r\n";
            }
            if (!tune.bug.empty()) {
                bugs += "/" + tune.path + "\r\n    BUG: " + tune.bug + "\r\n(Tester)\r\n\r\n";
            }
        }
        writeText(root() / "DOCUMENTS" / "Songlengths.md5", songLengths);
        writeText(root() / "DOCUMENTS" / "STIL.txt", stil);
        writeText(root() / "DOCUMENTS" / "BUGlist.txt", bugs);
        writeText(root() / "DOCUMENTS" / "hv_sids.txt",
                  "# stub for old updaters\r\nRelease 85\r\n");
    }

    // Sets a file's or folder's modification time to a fixed point plus seconds, so tests
    // don't depend on the file system's time resolution.
    static void setTime(const std::filesystem::path& path, int seconds)
    {
#ifdef _WIN32
        // MinGW's libstdc++ can't set a folder's time ("Permission denied"): it doesn't
        // open folders with backup semantics, which SetFileTime() needs.
        constexpr std::int64_t ticksPerSecond = 10000000; // FILETIME's 100 ns
        static const std::int64_t base = [] {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            const std::uint64_t ticks =
                (static_cast<std::uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
            return static_cast<std::int64_t>(ticks) - 24 * 3600 * ticksPerSecond;
        }();
        const auto ticks = static_cast<std::uint64_t>(base + seconds * ticksPerSecond);
        FILETIME time{};
        time.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFu);
        time.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
        const HANDLE file =
            CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        REQUIRE_MESSAGE(file != INVALID_HANDLE_VALUE, "can't open " << path.string());
        const bool set = SetFileTime(file, nullptr, nullptr, &time) != 0;
        CloseHandle(file);
        REQUIRE_MESSAGE(set, "can't set the time of " << path.string());
#else
        static const auto base =
            std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
        std::filesystem::last_write_time(path, base + std::chrono::seconds(seconds));
#endif
    }

private:
    TempDir dir_{"flipsid-library"};
    std::filesystem::path root_ = dir_.path() / "C64Music";
    std::vector<TuneSpec> tunes_;
};

} // namespace flipsid::test
