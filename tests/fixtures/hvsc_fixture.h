// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Finds the optional local HVSC copy for the tests in the "hvsc" suite (CLAUDE.md). A test
// that can't find it prints "HVSC not found", calls test::markSkipped() and returns, which
// CTest's flipsid_hvsc_tests entry reports as skipped (fixtures/skip.h).
//
// HVSC is looked up in $FLIPSID_HVSC_DIR, else as C64Music/ in the source tree or any
// directory above it. (hvsc_songlengths_test.cpp has its own copy of this.)

#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#ifndef FLIPSID_SOURCE_DIR
#error "FLIPSID_SOURCE_DIR must name the source tree (set in tests/CMakeLists.txt)"
#endif

namespace flipsid::test {

// Songlengths.md5 is the one file every HVSC setup we support has (CLAUDE.md).
inline bool isHvsc(const std::filesystem::path& dir)
{
    std::error_code error;
    return std::filesystem::is_regular_file(dir / "DOCUMENTS" / "Songlengths.md5", error);
}

// Returns the HVSC root, or an empty path with the reason in whyNot.
inline std::filesystem::path findHvsc(std::string& whyNot)
{
    // MSVC deprecates getenv (C4996) for thread safety, which a test's startup doesn't need.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* fromEnvironment = std::getenv("FLIPSID_HVSC_DIR");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    if (fromEnvironment != nullptr && *fromEnvironment != '\0') {
        if (isHvsc(fromEnvironment)) {
            return fromEnvironment;
        }
        whyNot = std::string("FLIPSID_HVSC_DIR=") + fromEnvironment +
                 " has no DOCUMENTS/Songlengths.md5";
        return {};
    }
    for (std::filesystem::path dir = FLIPSID_SOURCE_DIR;; dir = dir.parent_path()) {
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

// The path of an HVSC tune given as "/MUSICIANS/...", or an empty path (with the reason
// in whyNot) when there's no HVSC or it lacks the tune: a partial copy, or only
// Songlengths.md5, is a supported setup.
inline std::filesystem::path findHvscTune(const std::string& hvscPath, std::string& whyNot)
{
    const std::filesystem::path hvsc = findHvsc(whyNot);
    if (hvsc.empty()) {
        return {};
    }
    std::filesystem::path tune = hvsc / std::filesystem::path(hvscPath).relative_path();
    std::error_code error;
    if (!std::filesystem::is_regular_file(tune, error)) {
        whyNot = hvsc.string() + " lacks " + hvscPath;
        return {};
    }
    return tune;
}

} // namespace flipsid::test
