// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Liked Songs (DESIGN §4.4): the subtunes the user has liked, newest first, kept in
// playlists/liked.json in the settings directory (#363; before 2026-10-24 liked.json
// beside settings.json). A file of its own, so it's easy to copy to another installation:
// a song is known by its tune's HVSC MD5 and its subtune, and the paths it keeps are only
// hints, so moved folders don't lose it.
//
// The file is a playlist (playlist.h), so it can be imported as one, with when each was
// liked:
//   { "schema": 1, "name": "Liked Songs",
//     "entries": [ { "md5": "<32 hex digits>", "subtune": 3,
//                    "path": "/MUSICIANS/H/Hubbard_Rob/Commando.sid",   (HVSC's, or absent)
//                    "file": "/Users/me/C64Music/MUSICIANS/H/...",       (the local file)
//                    "liked": "2026-10-03T08:20:00Z",
//                    "marker": "yellow" } ] }                      (absent: none, #368)
// Before 2026-10-24 the list was "songs", which is still read. Read forgivingly, like
// settings.json; members this version doesn't know are kept with their song.
//
// Thread-safety: none. Loaded and saved on the UI thread.

#pragma once

#include <flipsid/library/md5.h>
#include <flipsid/settings/json_file.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct LikedSong {
    library::Md5 md5;
    std::uint32_t subtune = 1; // 1-based
    std::string hvscPath;      // "/MUSICIANS/..."; empty when the tune wasn't in the library
    std::string file;          // the local file, UTF-8; empty when unknown
    std::int64_t likedAt = 0;  // seconds since 1970-01-01 UTC
    std::string marker;        // its colour marker (#368, playlist.h's markerColors); empty: none
    // Members this version doesn't know, as compact JSON with sorted keys; empty for none.
    std::string extra;

    bool operator==(const LikedSong&) const = default;
};

class LikedSongs {
public:
    // Newest first.
    const std::vector<LikedSong>& songs() const { return songs_; }
    bool empty() const { return songs_.empty(); }

    bool contains(const library::Md5& md5, std::uint32_t subtune) const;
    // How many of a tune's subtunes are liked.
    std::size_t likedCount(const library::Md5& md5) const;

    // Likes a song, as the newest. Already liked: it keeps its place and time, and only
    // the path hints are brought up to date (where the new ones aren't empty). Returns
    // whether it's new.
    bool like(LikedSong song);
    // Likes several at once: the new ones go to the top in their order, not reversed (#372).
    // With `before` (a place in the list as it was, songs().size(): the end) all of them,
    // the ones liked already too, are moved there, as a drop on a row puts them (#381).
    // Returns how many are new.
    std::size_t likeAll(std::vector<LikedSong> songs, std::optional<std::size_t> before = std::nullopt);
    // Returns whether it was liked.
    bool unlike(const library::Md5& md5, std::uint32_t subtune);
    // Sets a song's colour marker (#368); empty clears it. Returns whether it changed.
    bool setMarker(const library::Md5& md5, std::uint32_t subtune, const std::string& marker);
    // Moves the songs at `rows` (any order, no duplicates) in front of song `before`
    // (songs().size(): to the end), as moveEntries() does a playlist's: the order is the
    // user's, and a new like still goes first.
    void move(std::span<const std::size_t> rows, std::size_t before);
    // As playlist.h's dropCollectionFiles(), for an export.
    std::size_t dropCollectionFiles();
    // As playlist.h's rebaseCollectionFiles(), for a collection that moved (#416).
    std::size_t rebaseCollectionFiles(std::span<const std::string> formerRoots, std::string_view root);

    bool operator==(const LikedSongs&) const = default;

private:
    friend LikedSongs mergeLikedSongs(const LikedSongs&, const LikedSongs&, const LikedSongs&);
    std::vector<LikedSong> songs_;
};

// liked.json changed outside flipSID while this session liked or unliked songs too
// (#367): both sets of changes, from `base` (what was last read or written). The file's
// songs in its order, without those unliked here, then those liked here on top.
LikedSongs mergeLikedSongs(const LikedSongs& base, const LikedSongs& ours, const LikedSongs& theirs);

inline constexpr int likedSongsSchemaVersion = 1;
inline constexpr const char* likedSongsName = "Liked Songs";

// "2026-10-03T08:20:00Z" for a time in seconds since 1970 UTC, and back (nullopt for
// anything else). Plain arithmetic, the same on every system.
std::string isoUtc(std::int64_t seconds);
std::optional<std::int64_t> parseIsoUtc(std::string_view text);

struct LikedSongsRead {
    LikedSongs liked;
    int schema = 0; // the file's; 0 when there's none
    std::vector<std::string> notes; // what couldn't be used ("songs[3].md5: ...")
};

// Reads a liked.json document. Returns false, with nothing liked, when the text isn't a
// JSON object at all.
bool parseLikedSongs(std::string_view json, LikedSongsRead& read);

// The songs as a document; with `preserve`, top-level members this version doesn't know
// are carried over, as is a newer schema number. Empty only if yyjson runs out of memory.
std::string serializeLikedSongs(const LikedSongs& liked, std::string_view preserve = {});

// liked.json: loads it once, then saves the songs when they change. A save writes the
// whole list: the last of two flipSIDs to save wins.
class LikedSongsStore {
public:
    using Status = json::FileStatus;

    explicit LikedSongsStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }

    // Never fails: without a usable file, nothing is liked.
    LikedSongsRead load(Status* status = nullptr);
    // Refused after an Unreadable load. On failure returns false with the reason in error.
    bool save(const LikedSongs& liked, std::string& error);

    std::filesystem::path badCopyPath() const { return json::badCopyPath(path_); }

private:
    std::filesystem::path path_;
    std::string preserved_;
    bool saveRefused_ = false;
};

} // namespace flipsid
