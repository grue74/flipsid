// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Reading and writing .m3u and .m3u8 playlists (DESIGN §4.4, #155, #317): what other SID
// players write and read. Only the text is handled here; whoever imports finds the tunes
// (an entry needs its tune's MD5, which a path alone doesn't give), and whoever exports
// knows their paths.
//
// A line is a path, a comment ('#') or blank. Lines end in LF or CRLF, and a UTF-8 byte
// order mark is skipped. Understood:
//   #PLAYLIST:<name>            the playlist's name
//   #PHOSPHOR:song=<N>          Phosphor: the subtune of the next path (1-based)
//   #FLIPSID:<JSON object>      ours (#322): what the next path's entry has that M3U has no
//                               line for (its MD5, its own length; m3uEntryJson()), kept as
//                               text for the importer
//   <path>                      as written: relative (to the collection or the file's
//                               folder, the importer tries both) or absolute
//   file:///<path>              a URL, its %XX escapes decoded
//   <path>.sid?<N>, ?#<N>, #<N>, ?subtune=<N>, ?song=<N>
//                               a subtune after the tune's extension, as players that
//                               keep one line per subtune write it (not verified against
//                               each player: Audacious and ZXTune are the ones known of)
// #EXTM3U, #EXTINF and every other comment are passed over: a tune's title and length
// come from the tune and Songlengths. "Tune.3.sid" (#208) is left in the path for the
// importer, which knows whether such a file exists.
//
// Written (serializeM3u()): UTF-8 without a byte order mark, LF line ends, and per tune
//   #EXTINF:<seconds>,<title>   what every player shows before it has read the tune
//   #FLIPSID:<JSON object>      when the track has one
//   #PHOSPHOR:song=<N>          right before the path, where Phosphor has it
//   <path>
// The subtune is a comment so that a player that doesn't know it still finds the file: a
// suffix on the path ("Tune.sid?3") is a file that isn't there to every other player.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct M3uEntry {
    std::string path;          // UTF-8, with '/' between folders
    std::uint32_t subtune = 0; // 1-based; 0: the file doesn't say
    std::string flipsid{};     // its #FLIPSID line's JSON, as written; empty without one

    bool operator==(const M3uEntry&) const = default;
};

struct M3u {
    std::string name; // from #PLAYLIST; empty without one
    std::vector<M3uEntry> entries;
};

M3u parseM3u(std::string_view text);

// A tune to write.
struct M3uTrack {
    std::string path;          // as the file shall have it
    std::uint32_t subtune = 0; // 1-based; 0: no #PHOSPHOR line
    std::string title;         // for #EXTINF; with no title and no length, no #EXTINF line
    std::optional<std::uint32_t> seconds; // its length; unknown is -1 in the file
    std::string flipsid{};     // one line of JSON for #FLIPSID; empty: no such line
};

// The playlist as a file's text: "#EXTM3U", "#PLAYLIST:<name>" when there's a name, then
// the tracks. Line ends inside a name or a title become spaces.
std::string serializeM3u(std::string_view name, std::span<const M3uTrack> tracks);

// `name` as a file's name on every platform (DESIGN §4.4 "Playlist file names"): the
// characters Windows refuses (\ / : * ? " < > |) and control characters are '_', dots and
// spaces at its ends are dropped, it's cut to maxPlaylistFileNameBytes on a UTF-8
// character's boundary, and Windows' device names get a '_' ("CON" is "CON_").
// "playlist" when nothing is left. Without the extension.
std::string playlistFileName(std::string_view name);
inline constexpr std::size_t maxPlaylistFileNameBytes = 100;

// A playlist's name from its file's name, without the folders and the extension:
// "HVSC_Favorite_Top_100.m3u" is "HVSC Favorite Top 100". Underscores are spaces when the
// name has none of its own (Phosphor's "Zyron___Opera_Omnia_1__1993_"), and runs of
// spaces are one. Empty when nothing is left.
std::string playlistNameFromFile(std::string_view path);

} // namespace flipsid
