// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Checks libsidplayfp's HVSC MD5 for a few tunes against DOCUMENTS/Songlengths.md5 in a
// local HVSC copy. Optional (CLAUDE.md): without HVSC, or with a copy that lacks those
// tunes, it skips itself (fixtures/skip.h), and CTest's flipsid_hvsc_tests entry reports
// that as skipped.
//
// HVSC is looked up in $FLIPSID_HVSC_DIR, else as C64Music/ in the source tree or any
// directory above it.

#include "fixtures/skip.h"

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>

#ifndef FLIPSID_SOURCE_DIR
#error "FLIPSID_SOURCE_DIR must name the source tree (set in tests/CMakeLists.txt)"
#endif

namespace flipsid {
namespace {

namespace fs = std::filesystem;

// Songlengths.md5 is the one file every HVSC setup we support has (CLAUDE.md).
bool isHvsc(const fs::path& dir)
{
    std::error_code error;
    return fs::is_regular_file(dir / "DOCUMENTS" / "Songlengths.md5", error);
}

std::string hvscDirFromEnvironment()
{
    // MSVC deprecates getenv (C4996) for thread safety, which a test's startup doesn't need.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* value = std::getenv("FLIPSID_HVSC_DIR");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    return value ? value : "";
}

// Returns the HVSC root, or an empty path with the reason in whyNot.
fs::path findHvsc(std::string& whyNot)
{
    if (const std::string fromEnvironment = hvscDirFromEnvironment(); !fromEnvironment.empty()) {
        if (isHvsc(fromEnvironment)) {
            return fromEnvironment;
        }
        whyNot = "FLIPSID_HVSC_DIR=" + fromEnvironment + " has no DOCUMENTS/Songlengths.md5";
        return {};
    }
    for (fs::path dir = FLIPSID_SOURCE_DIR;; dir = dir.parent_path()) {
        if (isHvsc(dir / "C64Music")) {
            return dir / "C64Music";
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    whyNot = "no C64Music/ in or above " FLIPSID_SOURCE_DIR ", and FLIPSID_HVSC_DIR is unset";
    return {};
}

// Just enough of Songlengths.md5 for this test (the real parser is core/library's
// SongLengths, tested in library_song_lengths_test.cpp and library_hvsc_test.cpp).
// Entries are a "; /HVSC/path.sid" comment line followed by "<md5>=<lengths>"; lines
// end in CRLF.
std::map<std::string, std::string> readMd5s(const fs::path& songlengths)
{
    std::map<std::string, std::string> md5ByPath;
    std::ifstream in(songlengths, std::ios::binary);
    std::string line;
    std::string path;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("; /")) {
            path = line.substr(2);
        } else if (!path.empty() && line.size() > SidTune::MD5_LENGTH &&
                   line[SidTune::MD5_LENGTH] == '=') {
            md5ByPath.emplace(path, line.substr(0, SidTune::MD5_LENGTH));
            path.clear();
        }
    }
    return md5ByPath;
}

TEST_CASE("HVSC MD5s match Songlengths.md5" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path hvsc = findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }

    // Two PSIDs and an RSID, whose header the loader treats differently. std::string
    // because doctest prints a const char* in messages as a pointer.
    const std::string tunes[] = {
        "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
        "/MUSICIANS/T/Tel_Jeroen/Cybernoid_II.sid",
        "/MUSICIANS/L/Laxity/Digidag.sid",
    };
    // A setup with only Songlengths.md5, or a partial copy, is supported but can't run
    // this test.
    for (const std::string& path : tunes) {
        std::error_code error;
        if (!fs::is_regular_file(hvsc / fs::path(path).relative_path(), error)) {
            MESSAGE("HVSC not found (" << hvsc.string() << " lacks " << path << "), skipping");
            test::markSkipped();
            return;
        }
    }
    MESSAGE("HVSC: " << hvsc.string());

    const std::map<std::string, std::string> md5ByPath =
        readMd5s(hvsc / "DOCUMENTS" / "Songlengths.md5");
    REQUIRE(!md5ByPath.empty());

    for (const std::string& path : tunes) {
        CAPTURE(path);
        const auto expected = md5ByPath.find(path);
        REQUIRE(expected != md5ByPath.end());

        const fs::path file = hvsc / fs::path(path).relative_path();
        // separatorIsSlash: libsidplayfp would otherwise take ':' as the separator on
        // macOS, a classic Mac OS leftover.
        SidTune tune(file.string().c_str(), nullptr, true);
        REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));

        char md5[SidTune::MD5_LENGTH + 1] = {};
        REQUIRE(tune.createMD5New(md5) != nullptr);
        CHECK(std::string(md5) == expected->second);
    }
}

} // namespace
} // namespace flipsid
