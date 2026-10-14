// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Finds a C64 ROM set (VICE's layout) for the tests that need the real ROMs: since
// 2026-10-06 the repository has flipSID's own in assets/roms (DESIGN §4.6).
//
// The ROMs are looked up in $FLIPSID_ROM_DIR, else in assets/roms, else as roms/ in the
// source tree or any directory above it.

#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#ifndef FLIPSID_SOURCE_DIR
#error "FLIPSID_SOURCE_DIR must name the source tree (set in tests/CMakeLists.txt)"
#endif

namespace flipsid::test {

inline bool isRomDirectory(const std::filesystem::path& dir)
{
    std::error_code error;
    return std::filesystem::is_regular_file(dir / "C64" / "kernal-901227-03.bin", error) ||
           std::filesystem::is_regular_file(dir / "C64" / "kernal", error);
}

// The ROM folder, or an empty path with the reason in whyNot.
inline std::filesystem::path findRomDirectory(std::string& whyNot)
{
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* fromEnvironment = std::getenv("FLIPSID_ROM_DIR");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    if (fromEnvironment != nullptr && *fromEnvironment != '\0') {
        if (isRomDirectory(fromEnvironment)) {
            return fromEnvironment;
        }
        whyNot = std::string("FLIPSID_ROM_DIR=") + fromEnvironment + " has no C64/ ROMs";
        return {};
    }
    if (const std::filesystem::path own = std::filesystem::path(FLIPSID_SOURCE_DIR) / "assets" / "roms";
        isRomDirectory(own)) {
        return own;
    }
    for (std::filesystem::path dir = FLIPSID_SOURCE_DIR;; dir = dir.parent_path()) {
        if (isRomDirectory(dir / "roms")) {
            return dir / "roms";
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    whyNot = "no roms/ with C64 ROMs in or above " FLIPSID_SOURCE_DIR
             ", and FLIPSID_ROM_DIR is unset";
    return {};
}

} // namespace flipsid::test
