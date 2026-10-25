// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the Tune info panel shows (DESIGN §5.3), as formatted text: the header's fields,
// where the tune is in HVSC, its song lengths and where they come from, its STIL entry
// and its BUGlist reports. Built once when the selection or the index changes, so the
// panel's frames only draw strings. Plain logic without ImGui, so it's unit-tested.
//
// A tune comes from the library index (the browser's selection), or from the player when
// it's playing a file the index doesn't have; then the song lengths and STIL are still
// looked up, by MD5 in Songlengths.md5 and by the path Songlengths.md5 gives for it.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/tune_info.h>
#include <flipsid/library/user_song_lengths.h>
#include <flipsid/player/player.h>
#include <flipsid/playlist/liked_songs.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/playlist/tune_overrides.h>
#include <flipsid/profiles/profile_store.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

struct DetailRow {
    std::string label;
    std::string value;
    bool mono = false;     // addresses and MD5s: JetBrains Mono (DESIGN §5.5)
    bool copyable = false; // a click copies the value
    bool dim = false;      // secondary: a file path, a "none"
    bool file = false;     // a file on disk: a click offers its folder and Copy Path
};

// One row of the Tune Info's lengths grid (the player's flipsid::SubtuneLength is the
// length itself).
struct SubtuneLengthRow {
    std::uint32_t subtune = 0; // 1-based
    std::string length;        // "3:55.594"; the default's when not known
    bool known = false;        // from Songlengths.md5; false: the default applies
    std::uint32_t ms = 0;      // the known length
    bool start = false;        // the start subtune
    std::string speed;         // "VBI", "CIA"; "" without a header
};

struct StilLine {
    std::string label; // "Title", "Artist", "Comment", "Name", "Author"
    std::string text;  // reflowed into paragraphs (reflowStilText())
};

struct StilSection {
    std::string heading; // "" for what's about the whole tune, "Subtune 3" for one
    std::vector<StilLine> lines;
    bool cover = false; // it has a TITLE: the lists' cover star goes after its heading (#376)
};

struct TuneDetails {
    bool empty = true;  // nothing to show
    bool folder = false; // a folder's details, not a tune's
    std::string title;  // the header's, or tuneTitle()'s from the file name, or the folder's
    std::string author;
    std::string released;
    std::vector<DetailRow> header;  // format, addresses, subtunes, speed, clock, chips...
    std::vector<DetailRow> library; // HVSC path, MD5, file
    std::vector<SubtuneLengthRow> lengths;
    std::string lengthsNote; // where the lengths come from
    std::vector<StilSection> stil;
    std::string stilFrom; // whose entry, when it's another copy's
    std::string folderStilPath; // the folder's STIL entry: "/MUSICIANS/H/Hubbard_Rob/"
    std::vector<StilSection> folderStil;
    std::vector<std::string> bugs; // "Subtune 5: Falls out of sync (reported by Wilfred)"
    // Where the tune is in the index, for "show in browser"; noTune when it isn't there.
    static constexpr std::uint32_t noTune = library::LibraryTune::noFile;
    std::uint32_t tune = noTune;
};

// A tune from the index. defaultLengthMs is what plays when Songlengths.md5 doesn't know
// a subtune (Settings::defaultSongLengthMs). playing, when it's this tune as the player
// loaded it, stands in for the header an index from Songlengths.md5 alone doesn't have.
TuneDetails tuneDetails(const library::LibraryIndex& index, std::uint32_t tune,
                        std::uint32_t defaultLengthMs, const TuneInfo* playing = nullptr);
// A folder from the index: its path, how many tunes it has, and its STIL entry (usually
// about the composer).
TuneDetails folderDetails(const library::LibraryIndex& index, std::uint32_t folder);
// The Liked Songs folder's summary, as a folder's: how many songs and tunes, their
// length, how many the collection doesn't have, and when the first and last were liked.
TuneDetails likedSongsDetails(const library::LibraryIndex* index, const LikedSongs& liked);
// The tune the player has loaded, when the index doesn't have it (index may be null).
TuneDetails playingDetails(const TuneInfo& tune, const library::LibraryIndex* index,
                           std::uint32_t defaultLengthMs);
// A file the index doesn't have, from its own header (#351): a playlist entry or a liked
// song from outside the collection, selected and not playing. index may be null.
TuneDetails fileDetails(const library::TuneInfo& header, const library::Md5& md5,
                        std::string_view file, const library::LibraryIndex* index,
                        std::uint32_t defaultLengthMs);
// The same, read from `file` (UTF-8). A file that is gone, changed (another MD5) or isn't
// a SID tune still gets a few rows: the title and author an entry knows, the MD5, the file
// and why its header can't be shown.
TuneDetails fileDetails(std::string_view file, const library::Md5& md5,
                        const library::LibraryIndex* index, std::uint32_t defaultLengthMs,
                        std::string_view title = {}, std::string_view author = {});

// A song length as Songlengths.md5 writes it: "3:55.594", "0:03.5", "1:05" (no fraction
// when it's whole seconds). Minutes don't roll over into hours.
std::string formatSongLength(std::uint32_t ms);

// What a list's tooltip says of a length the user chose (DESIGN §4.4 "Overrides", #320,
// #143), a line a level: "This playlist: 1:23\nEverywhere: 2:00\nSonglengths: 3:05", or
// "...\nSonglengths: unknown (the default is 3:00)". entryMs or everywhereMs, or both,
// are set.
std::string lengthOverrideNote(std::optional<std::uint32_t> entryMs, std::optional<std::uint32_t> everywhereMs,
                               std::optional<std::uint32_t> hvscMs, std::uint32_t defaultLengthMs);

// What a tune plays with when the user chose it (#158): the playlist entry's choice, else
// the tune's everywhere; in each a profile before a chip, as the player resolves them
// (resolveProfile()), a profile that's gone being passed over. `chip` is what a Chip
// column shows ("8580"), `note` is the tooltip, a line a level: "This playlist:
// 6581\nEverywhere: 8580\nThe tune: 6581", a profile as "\"Warm\" (8580)". nullopt when
// nothing is chosen. entry, tune and profiles may be null; tuneChip is the header's as
// the lists show it, empty when unknown.
struct SoundOverrideText {
    std::string chip;
    std::string note;
};
std::optional<SoundOverrideText> soundOverrideText(const PlaylistEntry* entry, const TuneOverride* tune,
                                                   const ProfileSet* profiles, std::string_view tuneChip);

// Tune Info's override rows (DESIGN §5.3, #321), a section each: what the user chose for
// the tune everywhere ("Global overrides"), and what the playlist entry it was picked in
// or plays from has of its own ("Playlist "<name>" overrides"; entry null without one). Each says what it replaces:
// tuneChip as the lists show it, hvscLengths the tune's from Songlengths (subtune 1
// first, SongLengths::unknownLength for the ones it doesn't know; empty for none).
// userLengths: the user's own for the tune everywhere (null for none), a row a subtune.
// Empty when nothing is chosen. A profile is named; one that's gone is said to be.
struct OverrideRows {
    std::vector<DetailRow> global;
    std::vector<DetailRow> playlist;
};
OverrideRows overrideRows(const TuneOverride* everywhere, const PlaylistEntry* entry, const ProfileSet* profiles,
                                    std::string_view tuneChip,
                                    const library::UserSongLengths::Tune* userLengths,
                                    std::span<const std::uint32_t> hvscLengths,
                                    std::uint32_t defaultLengthMs);

// The subtunes' speeds in runs: "VBI" when all are, "1–3 VBI · 4 CIA · 5–12 VBI".
std::string speedRuns(const library::TuneInfo& info);

// "$1000"
std::string hexAddress(std::uint16_t address);

// The names in an author field (#378), for Tune Info's Search items: "Rob Hubbard & Ben
// Daglish" and "K.Hatlelid, M.Sokyrka" are two, split at "&" and ","; each trimmed, with
// its handle in brackets kept ("Jori Olkkonen (Yip)"). HVSC's "<?>" is none.
std::vector<std::string> authorNames(std::string_view author);

} // namespace flipsid::ui
