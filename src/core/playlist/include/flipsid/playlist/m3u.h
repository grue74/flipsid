// SPDX-License-Identifier: GPL-2.0-or-later
//
// Reading .m3u and .m3u8 playlists (DESIGN §4.4, #155): what other SID players write.
// Only the text is read here; whoever imports finds the tunes (an entry needs its tune's
// MD5, which a path alone doesn't give).
//
// A line is a path, a comment ('#') or blank. Lines end in LF or CRLF, and a UTF-8 byte
// order mark is skipped. Understood:
//   #PLAYLIST:<name>            the playlist's name
//   #PHOSPHOR:song=<N>          Phosphor: the subtune of the next path (1-based)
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

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct M3uEntry {
    std::string path;          // UTF-8, with '/' between folders
    std::uint32_t subtune = 0; // 1-based; 0: the file doesn't say

    bool operator==(const M3uEntry&) const = default;
};

struct M3u {
    std::string name; // from #PLAYLIST; empty without one
    std::vector<M3uEntry> entries;
};

M3u parseM3u(std::string_view text);

// A playlist's name from its file's name, without the folders and the extension:
// "HVSC_Favorite_Top_100.m3u" is "HVSC Favorite Top 100". Underscores are spaces when the
// name has none of its own (Phosphor's "Zyron___Opera_Omnia_1__1993_"), and runs of
// spaces are one. Empty when nothing is left.
std::string playlistNameFromFile(std::string_view path);

} // namespace flipsid
