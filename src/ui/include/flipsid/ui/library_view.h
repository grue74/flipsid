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
#include <flipsid/playlist/playlist.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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

// Liked Songs as a playlist (DESIGN §4.4): its id. It's liked.json, not a file in
// playlists/; adding to it likes, removing unlikes, and its order is newest first.
inline constexpr std::string_view likedPlaylistId = "liked";

// A playlist as the panels see it.
struct PlaylistItem {
    std::string id;
    std::shared_ptr<const Playlist> playlist;
    bool liked() const { return id == likedPlaylistId; }
};

// Entries for a playlist, from the Browser, Search, Liked Songs or files, put in front
// of entry `before` (nullopt: at the end).
struct PlaylistAdd {
    std::vector<PlaylistEntry> entries;
    std::optional<std::size_t> before;
    bool play = false; // and play the first of them (dropped files, "Play dropped files at once")
    std::string playlist{}; // its id; empty: the Playlist panel's open one (a new one if none is)
    bool newPlaylist = false; // into a new playlist instead, opened in a tab
};

// A tune added whole: when it has several subtunes, the playlist asks which of them to add
// (its start one, one picked, or all), as a little menu where it was dropped.
struct WholeTune {
    PlaylistEntry entry; // subtune 0
    std::uint32_t songs = 1;
    std::uint32_t startSong = 1;
    // The subtune its file's name asks for ("Tune.10.sid", #208), within songs: that one
    // is added as it is, never asked about. 0: none.
    std::uint32_t named = 0;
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
    // Every playlist: Liked Songs first (when there's a LikedSongs), then the user's by
    // name. Empty in the unit tests that don't show any.
    std::vector<PlaylistItem> playlists;
    // The playlist and entry that plays when playingList is Playlist.
    std::string playingPlaylist;
    std::optional<std::size_t> playingEntry;
    // Whether what plays was started from the playlist `id`, and from its entry `row`.
    // playingEntry is a row of playingPlaylist only: another playlist has a row with that
    // number too, even the same tune in it (a copy, an imported one), and doesn't play.
    bool playsFrom(std::string_view id) const
    {
        return playingList == PlayList::Playlist && playingPlaylist == id;
    }
    bool playsEntry(std::string_view id, std::size_t row) const
    {
        return playsFrom(id) && playingEntry == row;
    }
    const PlaylistItem* findPlaylist(std::string_view id) const
    {
        for (const PlaylistItem& item : playlists) {
            if (item.id == id) {
                return &item;
            }
        }
        return nullptr;
    }
    PlayModes playModes; // how it plays (the top bar's mode buttons)
    // Liked Songs; null when there are none to show (the unit tests).
    std::shared_ptr<const LikedSongs> liked;
    // What plays when Songlengths.md5 doesn't know a subtune (Settings).
    std::uint32_t defaultSongLengthMs = 3 * 60 * 1000;
};

} // namespace flipsid::ui
