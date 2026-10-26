// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Playlists (DESIGN §4.4): each in its own file in the settings directory's playlists/
// folder. Any "<name>.json" there is one, and its file's name is its id when it's read.
// Files are named after their playlists ("Party.json", "Party-002.json" on a clash), and
// a rename renames the file too (#363); the app keeps the id it read for the session, so
// tabs and the playing playlist don't chase the file. Until 2026-10-24 the files were
// "<8 hex digits>.json"; until 2026-10-06 there was one, playlist.json. The app renames
// and moves them.
//
// An entry is a tune or one subtune of it. A whole tune plays its subtunes in turn (or only
// its start subtune, PlayModes::allSubtunes), then the playlist moves on; a subtune entry
// (from Liked Songs, a tune's "Add Subtune" menu) plays just that one. Like Liked Songs,
// an entry is known by its tune's HVSC MD5, and its paths are hints: the HVSC path finds
// it in the index, the file is where it was added from.
//
// The file:
//   { "schema": 1, "name": "Playlist",
//     "entries": [ { "md5": "<32 hex digits>", "subtune": 3,      (absent: the whole tune)
//                    "path": "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
//                    "file": "/Users/me/C64Music/MUSICIANS/H/...",
//                    "title": "Commando", "author": "Rob Hubbard",
//                    "lengthMs": 83500,                           (absent: the tune's own)
//                    "chip": "8580", "profile": "<id>",         (absent: the tune's own)
//                    "marker": "yellow" } ] }                    (absent: none)
// "chip" and "profile" are the entry's own too (#158): the chip it's played as (that
// chip's default profile), or one profile.
// "lengthMs" is the entry's own length (#320): how long it plays in this playlist,
// whatever Songlengths says.
// Title and author are kept so a tune the collection doesn't have still shows by name.
// Profile overrides (DESIGN §4.2, #158) and the embedded "profiles" table (#159) come
// later; members this version doesn't know are kept, with their entry or at the top.
//
// Thread-safety: none. Loaded and saved on the UI thread.

#pragma once

#include <flipsid/library/md5.h>
#include <flipsid/settings/json_file.h>
#include <flipsid/settings/play_modes.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct PlaylistEntry {
    library::Md5 md5;
    std::uint32_t subtune = 0; // 1-based; 0: the whole tune
    std::string hvscPath;      // "/MUSICIANS/..."; empty when the tune wasn't in the library
    std::string file;          // the local file, UTF-8; empty when unknown
    std::string title;         // as shown when the tune was added
    std::string author;
    // Its length in this playlist (#320), in front of every other length; nullopt: the
    // tune's own. For a subtune entry only: a whole tune has a length per subtune.
    std::optional<std::uint32_t> lengthMs;
    // What it plays with in this playlist (#158): as a 6581 or an 8580 tune (the number;
    // 0: as its header says), or with one profile (its id; empty: none). A profile wins.
    std::uint16_t chip = 0;
    std::string profile;
    // The named SIDs it plays on in this playlist (#315), by id in the tune's SID order;
    // empty: the library's choice. Kept whether this computer knows them or not.
    std::vector<std::string> sids;
    // Its colour marker (#368): one of markerColors' names; empty for none.
    std::string marker;
    // Members this version doesn't know, as compact JSON with sorted keys; empty for none.
    std::string extra;

    bool operator==(const PlaylistEntry&) const = default;
};

struct Playlist {
    std::string name = "Playlist";
    std::vector<PlaylistEntry> entries;

    bool operator==(const Playlist&) const = default;
};

// Moves the entries at `rows` (any order, no duplicates) so that they come, in their
// order, before what was entry `before` (entries.size(): to the end). Returns where the
// first of them is now.
std::size_t moveEntries(Playlist& playlist, std::span<const std::size_t> rows, std::size_t before);

// The same move on numbers: for each new place, the entry's old one. So whoever keeps an
// entry's number (the playing one) can find it again after a move.
std::vector<std::size_t> movedOrder(std::size_t size, std::span<const std::size_t> rows,
                                    std::size_t before);
// Where entry `row` is after removing `rows`; nullopt when it was one of them.
std::optional<std::size_t> rowAfterRemoving(std::size_t row, std::span<const std::size_t> rows);

// The entries that repeat an earlier one (the same tune and subtune), in order: what
// "Remove Duplicates" takes out, the first of each staying.
std::vector<std::size_t> duplicateRows(const Playlist& playlist);
// Of `entries` to add to `playlist`, whether each would be new: not the same tune and
// subtune as one already in it, nor as an earlier one of `entries` (#402).
std::vector<bool> newEntries(const Playlist& playlist, std::span<const PlaylistEntry> entries);

// Removes the entries at `rows` (any order).
void removeEntries(Playlist& playlist, std::span<const std::size_t> rows);

// The entry with this tune and subtune nearest to row `hint` (the earlier of two as near):
// where listening stopped, found again after the playlist changed (#371). nullopt when
// there's none.
std::optional<std::size_t> findEntryNear(const Playlist& playlist, const library::Md5& md5,
                                         std::uint32_t subtune, std::size_t hint);

// For each entry of `now`, the entry of `was` it is (the first not taken yet with the same
// tune and subtune); nullopt for one that `was` doesn't have.
std::vector<std::optional<std::size_t>> matchEntries(const Playlist& was, const Playlist& now);

// A playlist file changed outside flipSID while this session changed it too (#367): both
// sets of changes, from `base`, what both last agreed on (what was last read or written).
// The file's (`theirs`) entries in its order, without those this session removed, an
// entry this session changed in its form (a length, a chip); then this session's added
// entries. The name is this session's when it renamed it, else the file's.
Playlist mergePlaylists(const Playlist& base, const Playlist& ours, const Playlist& theirs);

// A playlist id of before 2026-10-24, and the one used without a settings directory: 8
// random lowercase hex digits ("3f09a1c2"), not among `taken`.
std::string newPlaylistId(std::span<const std::string> taken = {});
// Whether `id` is 8 lowercase hex digits, as newPlaylistId() makes: a file the app named
// before files were named after their playlists.
bool isGeneratedPlaylistId(std::string_view id);
// Whether a file's name without ".json" can be a playlist's: anything but empty and a name
// starting with a dot (hidden, or a temporary file).
bool isPlaylistId(std::string_view id);
// The ids of the playlists in `folder`: the names of its *.json files (any case of the
// extension) without the extension, as the file system spells them, sorted. Empty when it
// isn't there.
std::vector<std::string> playlistIdsIn(const std::filesystem::path& folder);
// The file name (without ".json") for a playlist called `name`: playlistFileName() of it,
// or with "-002", "-003"... when `taken` says the name is taken. `taken` gets a name
// folded to lowercase ASCII, so "Party" and "party" clash, as they do on macOS and Windows.
std::string uniquePlaylistFileStem(std::string_view name,
                                   const std::function<bool(const std::string& folded)>& taken);
// `text` with ASCII letters in lowercase: how file names are compared for clashes.
std::string foldPlaylistId(std::string_view text);
// `wanted` without spaces at its ends, or "wanted 2", "wanted 3"... the first that isn't
// among `taken` (ignoring case). An empty `wanted` is "Playlist".
std::string uniquePlaylistName(std::string_view wanted, std::span<const std::string> taken);

// A chip override as files spell it, "6581" or "8580" (a profile's "model" spellings);
// empty for 0. And back: 0 for anything else.
std::string_view chipOverrideName(std::uint16_t chip);
std::uint16_t chipOverrideFromName(std::string_view name);

// The colours an entry can be marked with (#368), by the names files keep. One marker per
// entry; the UI picks the colours from the theme.
inline constexpr const char* markerColors[] = {"red", "orange", "yellow", "green", "blue", "purple"};

inline constexpr int playlistSchemaVersion = 1;
// An entry's own length: 1 ms to 24 h (the default length's limit).
inline constexpr std::uint32_t maxEntryLengthMs = 24 * 60 * 60 * 1000;

struct PlaylistRead {
    Playlist playlist;
    int schema = 0;
    std::vector<std::string> notes; // what couldn't be used ("entries[3].md5: ...")
};

// Reads a playlist document. Returns false, with an empty playlist, when the text isn't a
// JSON object at all.
bool parsePlaylist(std::string_view json, PlaylistRead& read);

// The playlist as a document; with `preserve`, top-level members this version doesn't know
// are carried over, as is a newer schema number. Empty only if yyjson runs out of memory.
std::string serializePlaylist(const Playlist& playlist, std::string_view preserve = {});

// For an export to share: the entries' local files dropped where they have an HVSC path,
// as the MD5 and that path find them in anyone's collection and the sender's file (a
// folder of theirs, e.g. "C:\Users\...") is no use elsewhere. A tune from outside the
// collection keeps its file, the only way to find it. Returns how many were dropped.
std::size_t dropCollectionFiles(Playlist& playlist);

// The collection's folder moved (#416, DESIGN §4.4): settings copied to another computer,
// or HVSC put somewhere else. Tunes in it still play, found by MD5, but their files point
// at the old folder, and a tune of the user's own without an HVSC path is lost.
//
// The folder the collection was in when an entry was recorded: its file ends with its
// HVSC path ("E:\HardSID\C64Music\MUSICIANS/H/..." and "/MUSICIANS/H/..." give
// "E:\HardSID\C64Music"). nullopt when it doesn't, or when nothing would be left of it.
std::optional<std::string> collectionRootOf(std::string_view hvscPath, std::string_view file);
// Moves a file under one of `formerRoots` to the same place under `root`, and gives an
// entry without an HVSC path the one that place is. A file under `root` already (it may
// be inside a former one) gets its HVSC path only. Returns whether either changed.
bool rebaseCollectionFile(std::string& hvscPath, std::string& file, std::span<const std::string> formerRoots,
                          std::string_view root);
// The above for every entry. Returns how many changed.
std::size_t rebaseCollectionFiles(Playlist& playlist, std::span<const std::string> formerRoots,
                                  std::string_view root);

// What an .m3u file carries of an entry beside its own lines, in a "#FLIPSID:" comment
// (m3u.h, DESIGN §4.4, #322): the entry's JSON object as above, on one line, without the
// subtune, the paths, the title and the author, which the file's lines say. So the MD5,
// the entry's own length and every member this version only carries.
std::string m3uEntryJson(const PlaylistEntry& entry);
// The entry such a line holds (whatever members it has); nullopt when it isn't a JSON
// object with an MD5.
std::optional<PlaylistEntry> parseM3uEntryJson(std::string_view json);

// playlist.json: loaded once, saved whole when it changes (the last of two flipSIDs to save
// wins).
class PlaylistStore {
public:
    using Status = json::FileStatus;

    explicit PlaylistStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }

    // Never fails: without a usable file, an empty playlist.
    PlaylistRead load(Status* status = nullptr);
    // Renames the file to `to` (only the path, when there's no file yet). A rename that
    // only changes letters' case goes through a temporary name, which case-insensitive
    // file systems need. On failure returns false with the reason in error, and the path
    // stays.
    bool rename(const std::filesystem::path& to, std::string& error);
    // Refused after an Unreadable load. On failure returns false with the reason in error.
    bool save(const Playlist& playlist, std::string& error);

    std::filesystem::path badCopyPath() const { return json::badCopyPath(path_); }

private:
    std::filesystem::path path_;
    std::string preserved_;
    bool saveRefused_ = false;
};

// The order entries play in: the playlist's, or shuffled. Shuffled, every entry plays once
// before any plays again (with Repeat All, a new order then, which doesn't start with the
// one that just played). The order is made when playing starts (or shuffle is turned on,
// or an entry is picked by hand), from that entry. Entries are numbers into the playlist;
// when it changes, update() keeps the order's place.
class PlayOrder {
public:
    // A new order for `count` entries, starting from `current` when given (shuffled, it's
    // the first of the order). `seed`: shuffles repeat for tests.
    void reset(std::size_t count, std::optional<std::size_t> current, bool shuffle,
               std::uint32_t seed = std::random_device{}());

    // The playlist changed: for each new entry its old number, nullopt for one just added.
    // What's left of the order keeps its sequence, without the entries removed; added ones
    // go into the part not played yet, after `current` (shuffled: at random places in it,
    // so they play this round; in order: where the playlist has them). `removedCurrent`:
    // the playing entry's old number when it was one of those removed (#373); the order
    // keeps a gap where it was, so what plays goes on from there (fromGap()).
    void update(std::span<const std::optional<std::size_t>> oldOf,
                std::optional<std::size_t> current,
                std::optional<std::size_t> removedCurrent = std::nullopt);

    // The playing entry was removed (#373): the entry after its place (step 1) or before
    // it (-1), by the order and the repeat mode (Repeat One as Off: the one it repeated is
    // gone); nullopt at either end without Repeat All, or without a gap.
    std::optional<std::size_t> fromGap(int step, RepeatMode repeat);
    bool hasGap() const { return gap_.has_value(); }
    // An entry plays again: no gap.
    void clearGap() { gap_.reset(); }

    // The entry after `current` (or before it), by the order and the repeat mode; nullopt
    // at either end without Repeat All. With Repeat One, next() is `current` itself:
    // that's what an entry that ends gets. The transport's buttons step with skip(),
    // which moves on even then.
    std::optional<std::size_t> next(std::size_t current, RepeatMode repeat);
    std::optional<std::size_t> skip(std::size_t current, int step, RepeatMode repeat);

    std::span<const std::size_t> order() const { return order_; }

private:
    void shuffleFrom(std::optional<std::size_t> first, std::optional<std::size_t> notFirst);

    std::vector<std::size_t> order_;
    // Where the removed playing entry stood: in front of order_[*gap_] (order_.size(): at
    // the end).
    std::optional<std::size_t> gap_;
    bool shuffle_ = false;
    std::mt19937 random_;
};

} // namespace flipsid
