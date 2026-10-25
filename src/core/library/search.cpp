// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/search.h>

#include <flipsid/library/text_fold.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace flipsid::library {
namespace {

using Clock = std::chrono::steady_clock;
using TextField = LibraryIndex::TextField;

// The ranking (search.h).
constexpr std::uint32_t weightTitle = 10;
constexpr std::uint32_t weightAuthor = 8;
constexpr std::uint32_t weightFileName = 6;
constexpr std::uint32_t weightReleased = 4;
constexpr std::uint32_t weightFolder = 3;
constexpr std::uint32_t weightStil = 2;
constexpr std::uint32_t weightBug = 1;
// On top of the sum when every word is in the author field: more than any sum of the
// weights, so a search for an author lists their tunes first (user request 2026-10-11).
constexpr std::uint32_t authorBonus = 1u << 20;
constexpr std::uint32_t factorWhole = 4;
constexpr std::uint32_t factorWordStart = 2;
constexpr std::uint32_t factorInside = 1;

// Checking the cancel flag this often keeps a stale query's cost under a millisecond.
constexpr std::uint32_t cancelCheckInterval = 256;

bool cancelled(const std::atomic<bool>* cancel)
{
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

// Folded text: letters, digits and anything non-ASCII (UTF-8 letters) make up words.
bool isWordByte(char c)
{
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u >= 0x80;
}

bool hasBit(std::uint8_t set, unsigned bit)
{
    return ((set >> bit) & 1u) != 0;
}

struct Term {
    std::string text;
    std::size_t pivot = 0; // its rarest byte in the index's text, looked for first
};

std::vector<Term> makeTerms(const LibraryIndex& index, const std::vector<std::string>& words)
{
    std::vector<Term> terms;
    terms.reserve(words.size());
    const auto& counts = index.byteCounts();
    for (const std::string& word : words) {
        Term term;
        term.text = word;
        for (std::size_t i = 1; i < word.size(); ++i) {
            if (counts[static_cast<unsigned char>(word[i])] <
                counts[static_cast<unsigned char>(word[term.pivot])]) {
                term.pivot = i;
            }
        }
        terms.push_back(std::move(term));
    }
    return terms;
}

// The first place term starts in [begin, end), or nullptr.
const char* findTerm(const char* begin, const char* end, const Term& term)
{
    const std::size_t size = term.text.size();
    if (static_cast<std::size_t>(end - begin) < size) {
        return nullptr;
    }
    const char pivot = term.text[term.pivot];
    const char* p = begin + term.pivot;
    const char* last = end - (size - term.pivot); // the last place the pivot byte can be
    while (p <= last) {
        p = static_cast<const char*>(std::memchr(p, pivot, static_cast<std::size_t>(last - p) + 1));
        if (p == nullptr) {
            return nullptr;
        }
        const char* start = p - term.pivot;
        if (std::memcmp(start, term.text.data(), size) == 0) {
            return start;
        }
        ++p;
    }
    return nullptr;
}

// How a hit in [begin, end) matches: the whole of it, the start of a word, or inside one.
std::uint32_t factorOf(const char* begin, const char* end, const char* hit, std::size_t size)
{
    if (hit == begin && hit + size == end) {
        return factorWhole;
    }
    return (hit == begin || !isWordByte(hit[-1])) ? factorWordStart : factorInside;
}

// A term's score in one tune: the best place it's found, or 0. One pass over the header
// fields and the path, which are next to each other in the text; STIL and BUGlist only
// when those don't have it. (Scoring is most of a search's time when a single letter
// matches all 61k tunes, and this is half the cost of searching each field apart.)
std::uint32_t termScore(const LibraryIndex& index, std::uint32_t tune, const Term& term)
{
    constexpr auto at = [](TextField f) { return static_cast<std::size_t>(f); };
    const auto& bounds = index.textBounds(tune);
    const char* text = index.searchText().data();
    const std::size_t size = term.text.size();
    // Each field ends one byte before the next begins, at its '\x01'.
    const auto fieldEnd = [&](TextField f) { return text + bounds[at(f) + 1] - 1; };

    std::uint32_t best = 0;
    const char* nameBegin = nullptr; // the path's file name and its stem, when needed
    const char* stemEnd = nullptr;
    const char* end = fieldEnd(TextField::Path);
    for (const char* hit = findTerm(text + bounds[at(TextField::Title)], end, term);
         hit != nullptr; hit = findTerm(hit + 1, end, term)) {
        const auto offset = static_cast<std::uint32_t>(hit - text);
        std::uint32_t score = 0;
        if (offset < bounds[at(TextField::Author)]) {
            score = weightTitle * factorOf(text + bounds[at(TextField::Title)],
                                           fieldEnd(TextField::Title), hit, size);
        } else if (offset < bounds[at(TextField::Released)]) {
            score = weightAuthor * factorOf(text + bounds[at(TextField::Author)],
                                            fieldEnd(TextField::Author), hit, size);
        } else if (offset < bounds[at(TextField::Path)]) {
            score = weightReleased * factorOf(text + bounds[at(TextField::Released)],
                                              fieldEnd(TextField::Released), hit, size);
        } else {
            const char* path = text + bounds[at(TextField::Path)];
            if (nameBegin == nullptr) {
                const std::string_view view(path, static_cast<std::size_t>(end - path));
                const std::size_t slash = view.rfind('/');
                nameBegin = path + (slash == std::string_view::npos ? 0 : slash + 1);
                const std::size_t dot = view.rfind('.');
                const bool hasDot = dot != std::string_view::npos && path + dot > nameBegin;
                stemEnd = hasDot ? path + dot : end;
            }
            if (hit >= nameBegin) {
                // The file name, whole with or without its extension.
                const bool whole = hit == nameBegin && (hit + size == stemEnd || hit + size == end);
                score = weightFileName *
                        (whole ? factorWhole : factorOf(nameBegin, end, hit, size));
            } else {
                // A folder, whole between two '/'.
                const bool whole =
                    hit > path && hit[-1] == '/' && hit + size < end && hit[size] == '/';
                score = weightFolder * (whole ? factorWhole : factorOf(path, end, hit, size));
            }
        }
        best = std::max(best, score);
        if (best == weightTitle * factorWhole) {
            break;
        }
    }
    if (best != 0) {
        return best;
    }
    for (const auto& [field, weight] : {std::pair{TextField::Stil, weightStil},
                                        std::pair{TextField::Bug, weightBug}}) {
        const char* begin = text + bounds[at(field)];
        const char* stop = fieldEnd(field);
        for (const char* hit = findTerm(begin, stop, term); hit != nullptr;
             hit = findTerm(hit + 1, stop, term)) {
            best = std::max(best, weight * factorOf(begin, stop, hit, size));
            if (best >= weight * factorWordStart) {
                break; // a whole STIL entry is one word only in theory
            }
        }
        if (best != 0) {
            return best;
        }
    }
    return 0;
}

// The tune's score for all the terms, or 0 when one of them isn't in its text.
std::uint32_t scoreTune(const LibraryIndex& index, std::uint32_t tune,
                        const std::vector<Term>& terms)
{
    std::uint32_t total = 0;
    for (const Term& term : terms) {
        const std::uint32_t score = termScore(index, tune, term);
        if (score == 0) {
            return 0;
        }
        total += score;
    }
    // By that author: before the tunes that have the words in a title or mention them.
    const auto& bounds = index.textBounds(tune);
    const char* text = index.searchText().data();
    const char* author = text + bounds[static_cast<std::size_t>(TextField::Author)];
    const char* authorEnd = text + bounds[static_cast<std::size_t>(TextField::Author) + 1] - 1;
    const bool byAuthor = !terms.empty() && std::all_of(terms.begin(), terms.end(), [&](const Term& term) {
        return findTerm(author, authorEnd, term) != nullptr;
    });
    return total + (byAuthor ? authorBonus : 0);
}

void addUnique(std::vector<std::string>& terms, std::string term)
{
    while (!term.empty() && term.back() == ' ') {
        term.pop_back();
    }
    const std::size_t start = term.find_first_not_of(' ');
    if (start == std::string::npos) {
        return;
    }
    term.erase(0, start);
    if (std::find(terms.begin(), terms.end(), term) == terms.end()) {
        terms.push_back(std::move(term));
    }
}

// Whether every tune that matches `terms` also matches `previous`: each previous term is
// part of one of the new ones.
bool refines(const std::vector<std::string>& terms, const std::vector<std::string>& previous)
{
    return std::all_of(previous.begin(), previous.end(), [&](const std::string& old) {
        return std::any_of(terms.begin(), terms.end(), [&](const std::string& term) {
            return term.find(old) != std::string::npos;
        });
    });
}

// Best first, keeping index order among equal scores. Scores are small (at most 40 a
// word), so a counting sort does it in linear time: a single letter matches nearly every
// tune, and sorting those 60k hits by comparison took a third of the query's time.
void sortByScore(std::vector<SearchHit>& hits)
{
    std::uint32_t top = 0;
    for (const SearchHit& hit : hits) {
        top = std::max(top, hit.score);
    }
    if (top == 0 || hits.size() < 2) {
        return;
    }
    if (top > 4096) {
        std::stable_sort(hits.begin(), hits.end(),
                         [](const SearchHit& a, const SearchHit& b) { return a.score > b.score; });
        return;
    }
    // starts[s] is where score s begins in the output, highest scores first.
    std::vector<std::uint32_t> starts(top + 2, 0);
    for (const SearchHit& hit : hits) {
        ++starts[top - hit.score + 1];
    }
    for (std::size_t i = 1; i < starts.size(); ++i) {
        starts[i] += starts[i - 1];
    }
    std::vector<SearchHit> sorted(hits.size());
    for (const SearchHit& hit : hits) {
        sorted[starts[top - hit.score]++] = hit;
    }
    hits = std::move(sorted);
}

// A tune's field in the search text: folded, without the '\x01' after it.
std::string_view foldedField(const LibraryIndex& index, std::uint32_t tune, TextField field)
{
    const auto& bounds = index.textBounds(tune);
    const auto f = static_cast<std::size_t>(field);
    return index.searchText().substr(bounds[f], bounds[f + 1] - bounds[f] - 1);
}

// What a hit sorts by (sortHits()).
struct SortItem {
    // The value; for text, its first 8 bytes big-endian, which settles most comparisons
    // without touching the text (61k random reads into 12 MB of it are the slow part).
    std::uint64_t key = 0;
    std::string_view text; // text keys only
    std::uint32_t order = 0; // the hit's place before sorting, for ties
    // 0 for a value; higher tiers come after it whichever the direction: 1 for a partial
    // one (a release without a year), 2 for none.
    std::uint8_t tier = 0;
    SearchHit hit;
};

std::uint64_t textPrefix(std::string_view text)
{
    std::uint64_t key = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        // Folded text has no zero bytes, so padding with them sorts "ab" before "abc".
        key = (key << 8) | (i < text.size() ? static_cast<unsigned char>(text[i]) : 0u);
    }
    return key;
}

// 6581, 8580, either, a mix of models, unknown; nullopt without a header.
std::optional<std::uint64_t> chipRank(const LibraryTune& tune)
{
    if (!tune.hasHeader) {
        return std::nullopt;
    }
    const auto only = [&](SidModel model) {
        return tune.sidModels == (1u << static_cast<unsigned>(model));
    };
    if (only(SidModel::Mos6581)) {
        return 0;
    }
    if (only(SidModel::Mos8580)) {
        return 1;
    }
    if (only(SidModel::Both)) {
        return 2;
    }
    return only(SidModel::Unknown) ? 4 : 3;
}

SortItem sortItem(const LibraryIndex& index, const SearchHit& hit, SortKey key)
{
    const LibraryTune& tune = index.tune(hit.tune);
    SortItem item;
    item.hit = hit;
    const auto number = [&item](std::optional<std::uint64_t> value) {
        item.key = value.value_or(0);
        item.tier = value ? 0 : 2;
    };
    const auto text = [&item](std::string_view value) {
        item.text = value;
        item.key = textPrefix(value);
        item.tier = value.empty() ? 2 : 0;
    };
    switch (key) {
    case SortKey::Relevance:
        break;
    case SortKey::Title:
        if (tune.hasHeader) {
            text(foldedField(index, hit.tune, TextField::Title));
        } else {
            // The file name stands in for the title, as the panel shows it.
            const std::string_view path = foldedField(index, hit.tune, TextField::Path);
            const std::size_t slash = path.rfind('/');
            text(slash == std::string_view::npos ? path : path.substr(slash + 1));
        }
        break;
    case SortKey::Author:
        text(foldedField(index, hit.tune, TextField::Author));
        break;
    case SortKey::Released:
        item.text = foldedField(index, hit.tune, TextField::Released);
        item.key = tune.year;
        item.tier = tune.year != 0 ? 0 : item.text.empty() ? 2 : 1;
        break;
    case SortKey::Path:
        item.key = hit.tune; // the index is in browser order
        break;
    case SortKey::Subtunes:
        number(tune.songs != 0 ? std::optional<std::uint64_t>(tune.songs) : std::nullopt);
        break;
    case SortKey::Length: {
        const auto length = startSongLengthMs(index, tune);
        number(length ? std::optional<std::uint64_t>(*length) : std::nullopt);
        break;
    }
    case SortKey::Chip:
        number(chipRank(tune));
        break;
    case SortKey::Sids:
        number(tune.sidCount != 0 ? std::optional<std::uint64_t>(tune.sidCount) : std::nullopt);
        break;
    case SortKey::Format:
        number(tune.hasHeader ? std::optional<std::uint64_t>(
                                    static_cast<unsigned>(tune.format) * 8u + tune.version)
                              : std::nullopt);
        break;
    case SortKey::Year:
        number(tune.year != 0 ? std::optional<std::uint64_t>(tune.year) : std::nullopt);
        break;
    case SortKey::Size:
        number(tune.bytes != 0 ? std::optional<std::uint64_t>(tune.bytes) : std::nullopt);
        break;
    }
    return item;
}

// One hit per MD5 (#370): of the copies found, the one findMd5() puts first (HVSC's own),
// with the best score of them.
void hideDuplicates(const LibraryIndex& index, SearchResults& results)
{
    std::unordered_map<std::uint32_t, std::size_t> kept; // first copy's tune -> hit
    std::vector<SearchHit> hits;
    hits.reserve(results.hits.size());
    for (const SearchHit& hit : results.hits) {
        const auto copies = index.findMd5(index.tune(hit.tune).md5);
        if (copies.size() < 2) {
            hits.push_back(hit);
            continue;
        }
        const auto [it, added] = kept.emplace(copies.front(), hits.size());
        if (added) {
            hits.push_back(hit);
            continue;
        }
        SearchHit& other = hits[it->second];
        const auto rank = [&](std::uint32_t tune) { return std::ranges::find(copies, tune) - copies.begin(); };
        if (rank(hit.tune) < rank(other.tune)) {
            results.hidden.push_back(other.tune);
            other.tune = hit.tune;
        } else {
            results.hidden.push_back(hit.tune);
        }
        other.score = std::max(other.score, hit.score);
    }
    results.hits = std::move(hits);
    std::ranges::sort(results.hidden);
}

SearchResults runSearch(std::shared_ptr<const LibraryIndex> indexPointer, const SearchQuery& query,
                        const std::atomic<bool>* cancel,
                        const std::vector<std::uint32_t>* within)
{
    const auto start = Clock::now();
    SearchResults results;
    results.index = std::move(indexPointer);
    results.query = query;
    results.narrowed = within != nullptr;
    const std::vector<std::string> words = searchTerms(query.text);
    if (results.index == nullptr || results.index->empty() ||
        (words.empty() && !query.filters.any())) {
        return results;
    }
    const LibraryIndex& index = *results.index;
    const SearchFilters& filters = query.filters;

    std::uint32_t first = 0;
    auto last = static_cast<std::uint32_t>(index.size());
    if (!filters.folder.empty()) {
        const auto folder = index.findFolder(filters.folder);
        if (!folder) {
            return results;
        }
        first = index.folders()[*folder].firstTune;
        last = index.folders()[*folder].tuneEnd;
    }
    const std::vector<Term> terms = makeTerms(index, words);

    std::uint32_t checked = 0;
    const auto stop = [&] {
        if ((++checked % cancelCheckInterval) == 0 && cancelled(cancel)) {
            results.cancelled = true;
        }
        return results.cancelled;
    };
    const std::string author = foldForSearch(filters.author);
    const std::string released = foldForSearch(filters.released);
    const auto consider = [&](std::uint32_t tune) {
        if (!passesFilters(index, index.tune(tune), filters)) {
            return;
        }
        if (!author.empty() &&
            foldedField(index, tune, TextField::Author).find(author) == std::string_view::npos) {
            return;
        }
        if (!released.empty() &&
            foldedField(index, tune, TextField::Released).find(released) == std::string_view::npos) {
            return;
        }
        const std::uint32_t score = terms.empty() ? 0 : scoreTune(index, tune, terms);
        if (terms.empty() || score > 0) {
            results.hits.push_back({tune, score});
        }
    };

    if (within != nullptr) {
        for (const std::uint32_t tune : *within) {
            if (tune >= first && tune < last) {
                consider(tune);
            }
            if (stop()) {
                break;
            }
        }
    } else if (terms.empty() || first == last) {
        for (std::uint32_t tune = first; tune < last && !stop(); ++tune) {
            consider(tune);
        }
    } else {
        // The longest word finds the fewest tunes; the rest are checked tune by tune.
        const Term& anchor = *std::max_element(terms.begin(), terms.end(),
                                               [](const Term& a, const Term& b) {
                                                   return a.text.size() < b.text.size();
                                               });
        const char* base = index.searchText().data();
        const char* p = base + index.textBounds(first)[0];
        const char* end = base + index.textBounds(last - 1)[LibraryIndex::textFieldCount];
        std::uint32_t tune = first;
        while (p < end) {
            const char* hit = findTerm(p, end, anchor);
            if (hit == nullptr) {
                break;
            }
            const auto offset = static_cast<std::uint32_t>(hit - base);
            while (index.textBounds(tune)[LibraryIndex::textFieldCount] <= offset) {
                ++tune;
            }
            consider(tune);
            p = base + index.textBounds(tune)[LibraryIndex::textFieldCount];
            if (stop()) {
                break;
            }
        }
    }

    if (!query.duplicates) {
        hideDuplicates(index, results);
    }
    sortByScore(results.hits);
    if (!results.cancelled) {
        sortHits(index, results.hits, query.sort);
    }
    results.seconds = std::chrono::duration<double>(Clock::now() - start).count();
    return results;
}

} // namespace

std::optional<std::uint32_t> startSongLengthMs(const LibraryIndex& index, const LibraryTune& tune)
{
    return index.lengthMs(tune, tune.hasHeader ? tune.startSong : 1u);
}

void sortHits(const LibraryIndex& index, std::vector<SearchHit>& hits, SearchSort sort)
{
    if (sort.key == SortKey::Relevance || hits.size() < 2) {
        return;
    }
    std::vector<SortItem> items;
    items.reserve(hits.size());
    for (std::size_t i = 0; i < hits.size(); ++i) {
        items.push_back(sortItem(index, hits[i], sort.key));
        items.back().order = static_cast<std::uint32_t>(i);
    }
    const bool descending = sort.descending;
    std::sort(items.begin(), items.end(), [descending](const SortItem& a, const SortItem& b) {
        if (a.tier != b.tier) {
            return a.tier < b.tier;
        }
        if (a.key != b.key) {
            return descending ? a.key > b.key : a.key < b.key;
        }
        if (const int c = a.text.compare(b.text); c != 0) {
            return descending ? c > 0 : c < 0;
        }
        return a.order < b.order;
    });
    for (std::size_t i = 0; i < items.size(); ++i) {
        hits[i] = items[i].hit;
    }
}

std::vector<std::string> searchTerms(std::string_view text)
{
    const std::string folded = foldForSearch(text);
    std::vector<std::string> terms;
    std::string current;
    bool quoted = false;
    for (const char c : folded) {
        if (c == '"') {
            addUnique(terms, std::move(current));
            current.clear();
            quoted = !quoted;
        } else if (c == ' ' && !quoted) {
            addUnique(terms, std::move(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    addUnique(terms, std::move(current));
    return terms;
}

bool passesFilters(const LibraryIndex& index, const LibraryTune& tune, const SearchFilters& filters)
{
    if (filters.chips != 0 && (tune.sidModels & filters.chips) == 0) {
        return false;
    }
    if (filters.clocks != 0 &&
        (!tune.hasHeader || !hasBit(filters.clocks, static_cast<unsigned>(tune.clock)))) {
        return false;
    }
    if (filters.formats != 0 &&
        (!tune.hasHeader || !hasBit(filters.formats, static_cast<unsigned>(tune.format)))) {
        return false;
    }
    if (filters.speeds != 0 && (tune.speeds & filters.speeds) == 0) {
        return false;
    }
    if (filters.categories != 0 &&
        !hasBit(filters.categories, static_cast<unsigned>(tune.category))) {
        return false;
    }
    if ((filters.minSids != 0 || filters.maxSids != 0) &&
        (!tune.hasHeader || tune.sidCount < filters.minSids ||
         (filters.maxSids != 0 && tune.sidCount > filters.maxSids))) {
        return false;
    }
    if (tune.songs < filters.minSubtunes ||
        (filters.maxSubtunes != 0 && tune.songs > filters.maxSubtunes)) {
        return false;
    }
    if (filters.minLengthMs != 0 || filters.maxLengthMs != 0) {
        const std::uint32_t high =
            filters.maxLengthMs != 0 ? filters.maxLengthMs : SongLengths::unknownLength - 1;
        const auto lengths = index.lengthsMs(tune);
        if (std::none_of(lengths.begin(), lengths.end(), [&](std::uint32_t length) {
                return length != SongLengths::unknownLength && length >= filters.minLengthMs &&
                       length <= high;
            })) {
            return false;
        }
    }
    if (filters.minYear != 0 || filters.maxYear != 0) {
        if (tune.year == 0 || tune.year < filters.minYear ||
            (filters.maxYear != 0 && tune.year > filters.maxYear)) {
            return false;
        }
    }
    if (filters.hasStil && *filters.hasStil != tune.hasStil) {
        return false;
    }
    if (filters.hasBug && *filters.hasBug != tune.hasBug) {
        return false;
    }
    return true;
}

SearchResults search(std::shared_ptr<const LibraryIndex> index, const SearchQuery& query,
                     const std::atomic<bool>* cancel)
{
    return runSearch(std::move(index), query, cancel, nullptr);
}

SearchResults IncrementalSearch::run(std::shared_ptr<const LibraryIndex> index,
                                     const SearchQuery& query, const std::atomic<bool>* cancel)
{
    std::vector<std::string> terms = searchTerms(query.text);
    const bool searchedBefore = index_ != nullptr && (!terms_.empty() || filters_.any());
    // Narrowing checks each earlier match tune by tune, STIL text and all, which is slower
    // than one pass over the whole text when most tunes matched (after a single letter).
    const bool few = index != nullptr && matches_.size() * 8 < index->size();
    const bool narrow = searchedBefore && few && index == index_ &&
                        query.filters == filters_ && refines(terms, terms_);
    SearchResults results = runSearch(index, query, cancel, narrow ? &matches_ : nullptr);
    if (results.cancelled || (terms.empty() && !query.filters.any())) {
        reset();
        return results;
    }
    index_ = std::move(index);
    terms_ = std::move(terms);
    filters_ = query.filters;
    matches_.clear();
    matches_.reserve(results.hits.size() + results.hidden.size());
    for (const SearchHit& hit : results.hits) {
        matches_.push_back(hit.tune);
    }
    // A hidden copy may be the only one that matches more words.
    matches_.insert(matches_.end(), results.hidden.begin(), results.hidden.end());
    std::sort(matches_.begin(), matches_.end());
    return results;
}

void IncrementalSearch::reset()
{
    index_ = nullptr;
    terms_.clear();
    filters_ = {};
    matches_.clear();
}

} // namespace flipsid::library
