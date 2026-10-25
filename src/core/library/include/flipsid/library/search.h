// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Search over the library index (DESIGN §5.4): words in any of a tune's title, author,
// released, path, STIL entry and BUGlist entry, plus filters on what the header and the
// song lengths say.
//
// Text: the query is split into words at spaces ("double quotes" keep a phrase
// together) and folded as the index's text is (text_fold.h), so case and accents don't
// matter. A tune matches when every word is somewhere in its text, each on its own; the
// words can be in different fields and in any order.
//
// Ranking: each word scores for the best place it's found, weighted by field and by how
// it matches, and a tune's score is the sum over its words:
//
//   | Field              | Weight |   | Match                                | Factor |
//   |--------------------|--------|   |--------------------------------------|--------|
//   | title              | 10     |   | the whole field (a file name without | 4      |
//   | author             | 8      |   |   its extension, a whole folder name) |        |
//   | file name          | 6      |   | the start of a word                  | 2      |
//   | released           | 4      |   | inside a word                        | 1      |
//   | folders            | 3      |
//   | STIL entry         | 2      |   STIL and BUGlist count only for a word found in
//   | BUGlist entry      | 1      |   none of the other fields.
//
// A tune with every word in its author field goes before all the others, whatever their
// sums (score + 2^20): "matt gray" lists Matt Gray's tunes, then a tune called "Tribute
// to Matt Gray", then the covers whose STIL entry names him.
//
// Ties keep browser order. So "hubbard" puts tunes by Rob Hubbard (author, word start:
// 16) above tunes that only mention him in STIL (STIL, word start: 4).
//
// Speed: the index is searched for the query's longest word, by its rarest byte first;
// the tunes found are then checked for the other words and the filters. Over HVSC #85's
// 61k tunes and 12 MB of text a keystroke's query takes a few milliseconds (hvsc test).
// IncrementalSearch makes typing cheaper still: a query that only adds to the previous
// one searches just the previous results.

#pragma once

#include <flipsid/library/library_index.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::library {

// Every filter is off at its default. The bit sets take a bit for each enum value, e.g.
// chips = 1 << SidModel::Mos8580; a tune matches when one of its bits is in the set.
// Filters on the header (chips, clocks, formats, speeds, SIDs, years) leave out tunes
// that have no header (Songlengths.md5 only); their subtunes are Songlengths.md5's.
struct SearchFilters {
    std::uint8_t chips = 0;      // SidModel of any of its SIDs (LibraryTune::sidModels)
    std::uint8_t clocks = 0;     // VideoStandard
    std::uint8_t formats = 0;    // TuneFormat
    std::uint8_t speeds = 0;     // SongSpeed of any of its songs
    std::uint8_t categories = 0; // Category
    std::uint8_t minSids = 0;    // 0: no limit
    std::uint8_t maxSids = 0;
    std::uint16_t minSubtunes = 0;
    std::uint16_t maxSubtunes = 0;
    // One of its subtunes' lengths is in the range (inclusive); a tune without known
    // lengths doesn't match while either is set.
    std::uint32_t minLengthMs = 0;
    std::uint32_t maxLengthMs = 0;
    // releaseYear() in the range (inclusive); a tune without a year doesn't match while
    // either is set.
    std::uint16_t minYear = 0;
    std::uint16_t maxYear = 0;
    std::optional<bool> hasStil;
    std::optional<bool> hasBug;
    // Only tunes in this folder and below, as LibraryIndex::findFolder() takes it:
    // "/MUSICIANS/H/Hubbard_Rob". A folder the index doesn't have matches nothing.
    std::string folder;
    // Only tunes whose header names this author: the text is somewhere in the author
    // field, folded as the search's words are, so "Matt Gray" finds "Matt Gray & Rob
    // Hubbard" too but not a tune whose STIL entry mentions him.
    std::string author;
    // The same for the header's released field (the copyright: "1988 System 3"), so
    // "System 3" finds what that publisher released and "1988 System 3" that year's.
    std::string released;

    bool any() const { return *this != SearchFilters{}; }
    bool operator==(const SearchFilters&) const = default;
};

// The order of the results: the ranking above (Relevance), or one of the Search panel's
// columns. Text compares folded (text_fold.h), so case and accents don't matter; ties keep
// the ranking's order. Tunes without the value (no header, no known length, no year) come
// last whichever the direction, so sorting by length descending starts with the longest
// known length. Sorting is part of the search, on the search's thread: the 61k hits of a
// filter alone take a few milliseconds to sort (hvsc test).
enum class SortKey : std::uint8_t {
    Relevance,
    Title,    // a tune without a header by its file name
    Author,
    Released, // the year first, then the text
    Path,     // browser order
    Subtunes,
    Length,   // startSongLengthMs()
    Chip,     // 6581, 8580, either, mixed, unknown
    Sids,
    Format,   // PSID v1-v4, then RSID v2-v4
    Year,     // releaseYear() (#375)
    Size,     // the file's (#389); kept last, since the panels keep columns by it
};

struct SearchSort {
    SortKey key = SortKey::Relevance;
    bool descending = false; // not for Relevance, which is always best first

    bool operator==(const SearchSort&) const = default;
};

struct SearchQuery {
    std::string text;
    SearchFilters filters;
    // "= {}" lets {text, filters} leave it out without -Wmissing-field-initializers.
    SearchSort sort = {};
    // Every copy of a tune (#370). Without, one per MD5: of the copies that match, the one
    // findMd5() has first (HVSC's own), and the rest are SearchResults::hidden.
    bool duplicates = false;

    bool operator==(const SearchQuery&) const = default;
};

struct SearchHit {
    std::uint32_t tune = 0; // in the results' index
    std::uint32_t score = 0; // 0 when there are no words, only filters
};

struct SearchResults {
    // The index the tune numbers are for: the one searched, which may since have been
    // replaced by a newer one.
    std::shared_ptr<const LibraryIndex> index;
    SearchQuery query;
    // Best first, ties in browser order, unless query.sort says otherwise. An empty query
    // without filters finds nothing; filters alone find every tune that passes them, in
    // browser order.
    std::vector<SearchHit> hits;
    // Copies of a hit's tune that matched too, left out (SearchQuery::duplicates), in index
    // order.
    std::vector<std::uint32_t> hidden;
    bool cancelled = false; // stopped early; hits is incomplete
    bool narrowed = false;  // only the previous query's results were searched
    double seconds = 0.0;
};

// The query's words, folded: `rob  "last ninja" Hubbard` is {"rob", "last ninja",
// "hubbard"}. An unclosed quote runs to the end.
std::vector<std::string> searchTerms(std::string_view text);

// Whether a tune passes the filters. folder isn't checked here; search() does that by
// range.
bool passesFilters(const LibraryIndex& index, const LibraryTune& tune,
                   const SearchFilters& filters);

// The length the Search panel shows and sorts by: the start song's, as Songlengths.md5
// has it (subtune 1 without a header). nullopt when it isn't known.
std::optional<std::uint32_t> startSongLengthMs(const LibraryIndex& index, const LibraryTune& tune);

// Puts hits (in the ranking's order, as search() makes them) in sort's order. Stable: equal
// values keep their order. Relevance leaves them as they are.
void sortHits(const LibraryIndex& index, std::vector<SearchHit>& hits, SearchSort sort);

// Searches index; cancel, when set, stops it within a millisecond or so and marks the
// results cancelled. The hits come in query.sort's order.
SearchResults search(std::shared_ptr<const LibraryIndex> index, const SearchQuery& query,
                     const std::atomic<bool>* cancel = nullptr);

// search(), remembering the last query: when the next one has the same filters and index
// and each of the last query's words is part of one of its words (typing more of a word,
// adding a word), only the last results can match, and only they are searched, provided
// they're under an eighth of the index (more are quicker to search afresh).
class IncrementalSearch {
public:
    SearchResults run(std::shared_ptr<const LibraryIndex> index, const SearchQuery& query,
                      const std::atomic<bool>* cancel = nullptr);
    // Forgets the last query.
    void reset();

private:
    std::shared_ptr<const LibraryIndex> index_;
    std::vector<std::string> terms_;
    SearchFilters filters_;
    std::vector<std::uint32_t> matches_; // the last results' tunes, in index order
};

} // namespace flipsid::library
