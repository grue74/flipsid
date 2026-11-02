// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The playlists a new settings folder starts with (assets/playlists/, DESIGN §4.4): they
// must play on anyone's HVSC, so they hold HVSC tunes only and nothing of this computer's.

#include <flipsid/playlist/playlist.h>
#include <flipsid/profiles/ready_made.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#ifndef FLIPSID_SOURCE_DIR
#error "FLIPSID_SOURCE_DIR must name the source tree (set in tests/CMakeLists.txt)"
#endif

namespace flipsid {
namespace {

namespace fs = std::filesystem;

std::string read(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool inHvsc(const std::string& path)
{
    return path.starts_with("/MUSICIANS/") || path.starts_with("/GAMES/") || path.starts_with("/DEMOS/");
}

TEST_CASE("the bundled playlists hold HVSC tunes only, each once")
{
    const fs::path folder = fs::path(FLIPSID_SOURCE_DIR) / "assets" / "playlists";
    const std::string cmake = read(fs::path(FLIPSID_SOURCE_DIR) / "apps" / "flipsid" / "CMakeLists.txt");
    int files = 0;
    for (const auto& item : fs::directory_iterator(folder)) {
        if (item.path().extension() != ".json") {
            continue;
        }
        ++files;
        const std::string stem = item.path().stem().string();
        CAPTURE(stem);
        // A file the app doesn't embed would never reach anyone.
        CHECK(cmake.find("${playlistDir}/" + stem + ".json\"") != std::string::npos);

        PlaylistRead got;
        REQUIRE(parsePlaylist(read(item.path()), got));
        CHECK(got.schema == playlistSchemaVersion);
        CHECK(got.notes.empty());
        CHECK(got.playlist.name == stem);
        CHECK_FALSE(got.playlist.entries.empty());
        std::set<std::pair<std::string, std::uint32_t>> seen;
        for (const PlaylistEntry& e : got.playlist.entries) {
            CAPTURE(e.hvscPath);
            CHECK(inHvsc(e.hvscPath));
            CHECK(e.file.empty()); // a path on the computer it was made on
            CHECK(e.subtune > 0);
            CHECK_FALSE(e.title.empty());
            // A profile of the user's own isn't on anyone else's computer.
            CHECK((e.profile.empty() || readyMade(e.profile) != nullptr));
            CHECK(seen.emplace(e.md5.hex(), e.subtune).second);
        }
    }
    CHECK(files == 9);
}

} // namespace
} // namespace flipsid
