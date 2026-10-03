// SPDX-License-Identifier: GPL-2.0-or-later
//
// The library as the panels show it: what the app's LibraryService (library_service.h)
// and the Browser's filter have at the start of the frame. The panels only read it; they
// ask for searches and filters through their commands.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/library_service.h>
#include <flipsid/library/search.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/playlist/liked_songs.h>

#include <cstdint>
#include <memory>
#include <string>

namespace flipsid::ui {

// The list a tune was played from, so only that list marks it as playing: a tune from
// Liked Songs (or later a playlist) is in the library too, but the user is playing the
// list. A file opened with File > Open, dropped or given on the command line counts as
// the library.
enum class PlayList : std::uint8_t { Library, LikedSongs, Playlist };

// A tune to play: a file from the library.
struct PlayRequest {
    std::string path;          // UTF-8
    std::uint32_t subtune = 0; // 1-based; 0: its start song
    PlayList list = PlayList::Library;
};

// Like or unlike a song (Liked Songs, DESIGN §4.4). The app adds the HVSC path from the
// index; `file` is where the panel knows it plays from, if anywhere.
struct LikeRequest {
    library::Md5 md5;
    std::uint32_t subtune = 1; // 1-based
    bool liked = true;
    std::string file; // UTF-8
};

struct LibraryView {
    // Null until the first index is built (a few seconds on the very first scan).
    std::shared_ptr<const library::LibraryIndex> index;
    // Null when there's no library service (the self-test, the unit tests).
    const library::LibraryStatus* status = nullptr;
    // An HVSC folder, a Songlengths.md5 or a STIL.txt is set in the settings.
    bool configured = false;
    // The latest finished search, which may be for an older query; null before any.
    std::shared_ptr<const library::SearchResults> searchResults;
    // The browser's filter as far as it's done: the result for Commands::browserFilter's
    // text, or an older one while the newest is still being worked on.
    std::shared_ptr<const library::TreeFilterResult> filter;
    bool filterBusy = false;
    // The list what plays was started from (PlayList).
    PlayList playingList = PlayList::Library;
    // Liked Songs; null when there are none to show (the unit tests).
    std::shared_ptr<const LikedSongs> liked;
    // What plays when Songlengths.md5 doesn't know a subtune (Settings).
    std::uint32_t defaultSongLengthMs = 3 * 60 * 1000;
};

} // namespace flipsid::ui
