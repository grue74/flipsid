// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Playlists to and from .m3u files (DESIGN §4.4, #155, #317): between core/playlist's
// m3u.h, which knows the text, and the library's index, which knows the tunes. No ImGui:
// the app calls these for File > Import Playlist, dropped files and Export Playlist.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/playlist/m3u.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/ui/library_view.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ui {

// A tune file as a playlist entry (subtune 0): from the index when it's in the collection
// (`index` may be null), else read for its MD5 and names. nullopt when it can't be read or
// isn't a SID tune.
std::optional<WholeTune> wholeTuneFromFile(const library::LibraryIndex* index,
                                           const std::filesystem::path& file);

struct M3uImport {
    std::vector<PlaylistEntry> entries;
    std::vector<std::string> notFound; // the paths, as the file has them
    struct BadSubtune {
        std::string path;
        std::uint32_t subtune = 0;
    };
    std::vector<BadSubtune> badSubtunes; // named but not the tune's: its start subtune instead
};

// The entries for a playlist file's lines. A tune is found, in this order: by its path in
// the collection (as Phosphor writes them); as a file, from `folder` (the playlist
// file's) when the path is relative; by the path from HVSC's own folders on
// ("D:/C64Music/MUSICIANS/..."), for a playlist from another computer. Tunes not found
// are left out. The subtune is the line's, else the file name's ("Tune.3.sid", #208),
// else the tune's start subtune.
M3uImport entriesFromM3u(const M3u& m3u, const library::LibraryIndex* index,
                         const std::filesystem::path& folder);

struct M3uExport {
    std::vector<M3uTrack> tracks;
    std::size_t pathless = 0; // entries left out: nothing says where their tune is
};

// A playlist's entries as an .m3u file's tracks. Each tune is looked up as it is for
// playing (by MD5 in the index, else the entry's own hints). fullPaths: its file as it is
// on this computer; else its path in the collection without the '/' in front, and the
// whole path only for a tune outside it. A subtune is written for every tune but those
// with only one, subtune 1 too: players differ in what they play without it.
M3uExport tracksForM3u(const Playlist& playlist, const library::LibraryIndex* index, bool fullPaths);

} // namespace flipsid::ui
