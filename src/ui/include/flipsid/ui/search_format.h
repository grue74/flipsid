// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Text the Search panel shows (DESIGN §5.4), and parsing what's typed into its filters.
// Plain functions without ImGui, so they're unit-tested.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/search.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

// The results table's cells. A tune without a header (Songlengths.md5 only) has no chip,
// format or SID count: "".
// The title, or without a header the file name without its extension, with spaces for
// HVSC's underscores: "Rob Hubbard Remix". The Browser names tunes the same way.
std::string tuneTitle(const library::LibraryTune& tune);
// Whether a title, author or released is HVSC's "<?>" (not known), which the panels dim.
bool isUnknownText(std::string_view text);
// The Year column's text (#375): the release year ("1989"), or HVSC's guess at one as it
// writes it ("198?", "19??"); empty for none.
std::string yearText(std::string_view released);
// The Size column's text (#389): KB of 1024 bytes with one decimal ("3.7 KB"), as HVSC's
// files are 0.2-62 KB and a sample tune stands out by its tens; empty for 0 (no file).
std::string sizeText(std::uint32_t bytes);
// "6581", "8580", "either" (the header says both), "unknown"; with several SIDs their count
// and models: "2× 8580", "2× 6581 + 8580".
std::string tuneChipText(const library::LibraryTune& tune);
// A chip column's text: "unknown" as "?" ("?", "2× 6581/?"), so the column keeps the width
// of "6581" (user request 2026-10-25); the cell's tooltip has the word.
std::string chipColumnText(std::string_view chip);
// "PSID v2", "RSID v3".
std::string tuneFormatText(const library::LibraryTune& tune);
// The start song's length, "3:55"; "" when it isn't known (library::startSongLengthMs()).
std::string tuneLengthText(const library::LibraryIndex& index, const library::LibraryTune& tune);
// Every subtune's length for a tooltip, "1: 3:55, 2: 1:01, 3: 0:06" ("?" for one that
// isn't known); "" for a tune with one subtune.
std::string tuneLengthsText(const library::LibraryIndex& index, const library::LibraryTune& tune);

// "61,157".
std::string countText(std::uint64_t count);
// A query's time: "0.4 ms", "12 ms", "1.2 s".
std::string durationText(double seconds);
// The line above the results: "242 tunes in 3.1 ms", "1 tune in 0.8 ms".
std::string resultCountText(std::size_t tunes, double seconds);

// A range typed into a filter: "2-10", "5+" or "5-" (5 and up), "-3" (up to 3), "7" (just
// 7); spaces are allowed, and so are "–" and ".." for "-". Empty text is no filter. 0 is
// an open end, as in SearchFilters.
struct NumberRange {
    std::uint32_t min = 0;
    std::uint32_t max = 0;

    bool operator==(const NumberRange&) const = default;
};

// Whole numbers from 1 to limit (subtunes: 1-256).
std::optional<NumberRange> parseCountRange(std::string_view text, std::uint32_t limit);
// Years from 1900 to 2099, as library::releaseYear() reads them.
std::optional<NumberRange> parseYearRange(std::string_view text);
// Times as the "go to" field takes them (parseTime(): "1:30", "90", "1:30.5"), in
// milliseconds. An upper end typed in whole seconds takes in that whole second, so
// "1:00-3:00" includes a 3:00.500 tune and "3:00" alone is 3:00.000 to 3:00.999.
std::optional<NumberRange> parseLengthRange(std::string_view text);

// The ranges written back the way they're typed: "2-10", "5+", "-3", "7", "".
std::string countRangeText(std::uint32_t min, std::uint32_t max);
std::string lengthRangeText(std::uint32_t minMs, std::uint32_t maxMs);

// The active filters, one tag each, for the row under the search field; each can be
// cleared on its own.
enum class FilterKind : std::uint8_t {
    Chips,
    Clocks,
    Sids,
    Formats,
    Speeds,
    Subtunes,
    Length,
    Year,
    Categories,
    Stil,
    Bug,
    Folder,
    Author,
    Released,
};

struct FilterTag {
    FilterKind kind;
    std::string label; // "Chip 8580", "2+ SIDs", "Year 1985-1989", "Has STIL entry"

    bool operator==(const FilterTag&) const = default;
};

std::vector<FilterTag> filterTags(const library::SearchFilters& filters);
void clearFilter(library::SearchFilters& filters, FilterKind kind);

// A filter from text, "name=value", for scripted use (debug actions) and tests:
//   chip=6581|8580|either|unknown   clock=pal|ntsc|either|unknown   format=psid|rsid
//   speed=vbi|cia   category=musicians|games|demos|other   (several joined with '+')
//   sids=, subtunes=, year=, length= a range as above   stil=, bug= yes|no|any
//   folder=/MUSICIANS/H   author=Matt Gray   released=System 3   and "clear" for none at all.
// Returns false, changing nothing, for anything else.
bool applyFilterSpec(library::SearchFilters& filters, std::string_view spec);

} // namespace flipsid::ui
