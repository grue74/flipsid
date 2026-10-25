// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Browser panel's model (DESIGN §5 Browser): the library's folder tree flattened into
// the rows the panel draws, so a list clipper can show 61k tunes by drawing only the rows
// in view. Plain logic without ImGui, so it's unit-tested.
//
// Order: the Playlists folder first (DESIGN §4.4: Liked Songs, its songs inside, then the
// playlists, their entries inside; each opens in a tab too), then HVSC's top folders as
// its users know them (MUSICIANS, GAMES, DEMOS), then the collection's other folders; inside a folder, its subfolders before its tunes, each
// in the index's order (names ignoring case). With a filter (tree_filter.h) only the
// folders with matching tunes are shown, open unless the user closes them, and in them
// only the matching tunes.
//
// Rows are rebuilt only when something changes (a folder opened or closed, a new index or
// filter); rebuilding walks the open folders only.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/search.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/playlist/liked_songs.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

struct BrowserRow {
    // LikedFolder is Liked Songs' row, and Liked one of its songs; PlaylistsFolder is the
    // Playlists folder, Playlist one of the playlists in it, and PlaylistEntry one of a
    // playlist's entries. Subtune is one of a tune's subtunes, under it (#374).
    enum class Kind : std::uint8_t {
        Folder,
        Tune,
        LikedFolder,
        Liked,
        PlaylistsFolder,
        Playlist,
        PlaylistEntry,
        Subtune
    };
    Kind kind = Kind::Tune;
    std::uint16_t depth = 0; // 0 for the top folders
    // A folder or tune number in the index; for Liked, the song's place in Liked Songs; for
    // Playlist, its place in setPlaylists()'s list; for PlaylistEntry, the entry's place in
    // its playlist.
    std::uint32_t item = 0;
    // PlaylistEntry: its playlist's place in setPlaylists()'s list; Subtune: the subtune
    // (from 1), `item` being its tune.
    std::uint32_t list = 0;

    bool isFolder() const
    {
        return kind == Kind::Folder || kind == Kind::LikedFolder || kind == Kind::PlaylistsFolder ||
               kind == Kind::Playlist;
    }
    // The same thing, wherever it's drawn (the depth aside).
    bool same(const BrowserRow& other) const
    {
        return kind == other.kind && item == other.item && list == other.list;
    }

    bool operator==(const BrowserRow&) const = default;
};

class BrowserTree {
public:
    // A new index. Folders that were open stay open, found by path.
    void setIndex(std::shared_ptr<const library::LibraryIndex> index);
    const std::shared_ptr<const library::LibraryIndex>& index() const { return index_; }

    // Narrows the tree to a filter's tunes; null (or a result for another index) shows
    // everything. A new filter text opens every folder again.
    void setFilter(std::shared_ptr<const library::TreeFilterResult> filter);
    // The order of each folder's tunes (#375): a column's, as Search sorts by it, or the
    // collection's (Relevance). Folders stay first, by name.
    void setSort(library::SearchSort sort);
    library::SearchSort sort() const { return sort_; }
    bool filtering() const { return filter_ != nullptr; }
    const library::TreeFilterResult* filter() const { return filter_.get(); }

    bool isOpen(std::uint32_t folder) const;
    void setOpen(std::uint32_t folder, bool open);
    // A folder row's, Liked Songs' too.
    bool isOpen(const BrowserRow& row) const;
    void setOpen(const BrowserRow& row, bool open);
    // Whether a row opens and closes: a folder's, or a tune's with several subtunes (#374).
    bool opens(const BrowserRow& row) const;

    // Liked Songs: shown at the top, closed until opened. With a filter, only the songs
    // whose tune matches it (and the folder only when there are any).
    void setLiked(std::shared_ptr<const LikedSongs> liked);
    const std::shared_ptr<const LikedSongs>& liked() const { return liked_; }
    // The index's tune a liked song is, preferring the one at its HVSC path; nullopt when
    // the collection doesn't have it.
    std::optional<std::uint32_t> likedTune(std::uint32_t song) const;
    // How many liked songs the folder row stands for (with a filter, the matching ones).
    std::uint32_t likedCount() const;
    // The playlists, by id, as the Playlists folder lists them (Liked Songs aside), with how
    // many entries each has (none given: empty ones). A playlist is closed until opened,
    // and stays as it was by its id. With a filter they aren't listed.
    void setPlaylists(std::vector<std::string> ids, std::vector<std::uint32_t> sizes = {});
    const std::vector<std::string>& playlists() const { return playlists_; }

    // The rows, rebuilt first if they're stale.
    std::span<const BrowserRow> rows();
    std::optional<std::size_t> findRow(const BrowserRow& row);
    std::optional<std::size_t> findTuneRow(std::uint32_t tune);
    std::optional<std::size_t> findFolderRow(std::uint32_t folder);
    // The row of the folder a row is in; nullopt for a top folder.
    std::optional<std::size_t> parentRow(std::size_t row);

    // Opens the folders a tune (or folder) is in, and returns its row: nullopt when the
    // filter hides it. The folder itself stays as it was.
    std::optional<std::size_t> revealTune(std::uint32_t tune);
    std::optional<std::size_t> revealFolder(std::uint32_t folder);

    // How many tunes a folder row stands for: all below it, or with a filter the matching
    // ones.
    std::uint32_t tuneCount(std::uint32_t folder) const;

private:
    void rebuild();
    void addChildren(std::uint32_t folder, std::uint16_t depth);
    std::vector<std::uint32_t> orderedChildren(std::uint32_t folder) const;
    bool shown(std::uint32_t folder) const; // with the filter: it has matching tunes
    bool likedShown(std::uint32_t song) const;
    void addPlaylists();
    void addLiked(std::uint16_t depth);

    std::shared_ptr<const library::LibraryIndex> index_;
    std::shared_ptr<const library::TreeFilterResult> filter_;
    // Per folder: open without a filter, and closed by the user with the filter.
    std::vector<std::uint8_t> open_;
    std::vector<std::uint8_t> closedWhileFiltering_;
    std::shared_ptr<const LikedSongs> liked_;
    bool likedOpen_ = false;
    bool likedClosedWhileFiltering_ = false;
    std::vector<std::string> playlists_;
    std::vector<std::uint32_t> playlistSizes_;
    std::vector<std::string> openPlaylists_; // ids
    bool playlistsOpen_ = true;
    bool playlistsClosedWhileFiltering_ = false;
    std::vector<BrowserRow> rows_;
    bool stale_ = true;
    library::SearchSort sort_;
    // The tunes open to show their subtunes (#374), by HVSC path: the same after a rescan.
    std::set<std::string, std::less<>> openTunes_;
};

// What a tune's row shows, formatted once and cached by the panel.
struct TuneRowText {
    std::string name;   // tuneTitle(): the title, or one made from the file name
    std::string author; // "" without a header
    std::string songs;  // "3"
    std::string length; // the start subtune's, "3:55"; "" when unknown
    std::string chip;   // "6581", "8580", "2× 8580", "6581/8580"; "" without a header
    std::string covers; // coverTag(): "cover", "3 covers"; "" for none
};
TuneRowText tuneRowText(const library::LibraryIndex& index, const library::LibraryTune& tune);

// How many of a tune's subtunes cover another tune (STIL has a TITLE for them), the file's
// block counting for one when none of them do; and the tag after a tune's name in the
// lists (#376): "", "cover" or "3 covers".
std::uint32_t coverCount(const library::LibraryIndex& index, const library::LibraryTune& tune);
std::string coverTag(std::uint32_t covers);

// A tune's chips in a few characters, from what the index keeps: "6581", "8580",
// "either", "unknown", and "2× 8580" or "3× 6581/8580" for several SIDs. "" without a
// header.
std::string shortChipText(const library::LibraryTune& tune);

} // namespace flipsid::ui
