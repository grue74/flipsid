// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's search (DESIGN §5.4) on a small hand-made collection: folding, words and
// phrases, ranking, every filter, narrowing while typing, and cancelling.

#include "fixtures/fake_collection.h"

#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/search.h>
#include <flipsid/library/text_fold.h>

#include <doctest/doctest.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using library::Category;
using library::LibraryIndex;
using library::SearchFilters;
using library::SearchQuery;
using library::SearchResults;
using library::SidModel;
using library::SongSpeed;
using library::TuneFormat;
using library::VideoStandard;
using test::FakeCollection;

std::uint8_t bit(auto value)
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(value));
}

std::shared_ptr<const LibraryIndex> buildIndex(const FakeCollection& collection,
                                               bool withCollection = true)
{
    const fs::path docs = collection.root() / "DOCUMENTS";
    library::IndexSources sources;
    sources.songLengths = library::loadSongLengths(docs / "Songlengths.md5").database;
    std::string error;
    auto stil = library::StilDatabase::load(docs / "STIL.txt", error);
    REQUIRE(stil);
    sources.stil = std::make_shared<const library::StilDatabase>(std::move(*stil));
    auto bugs = library::BugList::load(docs / "BUGlist.txt", error);
    REQUIRE(bugs);
    sources.bugList = std::make_shared<const library::BugList>(std::move(*bugs));
    if (withCollection) {
        sources.catalog = library::scanCollection(collection.root(), nullptr).catalog;
        REQUIRE(sources.catalog);
    }
    auto index = LibraryIndex::build(std::move(sources));
    REQUIRE(index);
    return index;
}

// The file names found, best first.
std::vector<std::string> names(const SearchResults& results)
{
    std::vector<std::string> out;
    for (const library::SearchHit& hit : results.hits) {
        out.emplace_back(results.index->tune(hit.tune).fileName());
    }
    return out;
}

std::vector<std::string> find(const std::shared_ptr<const LibraryIndex>& index, std::string text,
                              SearchFilters filters = {})
{
    return names(library::search(index, {std::move(text), std::move(filters)}));
}

TEST_CASE("search: folding")
{
    using library::foldForSearch;
    CHECK(foldForSearch("Rob HUBBARD") == "rob hubbard");
    CHECK(foldForSearch("M\xC3\xB6rk") == "mork");                 // Mörk
    CHECK(foldForSearch("Hru\xC5\xA1ke") == "hruske");             // Hruške
    CHECK(foldForSearch("\xC3\x86on Stra\xC3\x9F" "e") == "aeon strasse"); // Æon Straße
    CHECK(foldForSearch("\xC5\x92uvre \xC4\xB2s") == "oeuvre ijs");  // Œuvre Ĳs
    CHECK(foldForSearch("S\xC3\xB8ren \xC5\x81\xC3\xB3" "d\xC5\xBA") == "soren lodz");
    CHECK(foldForSearch("a\r\n  b\tc\xC2\xA0" "d") == "a b c d");
    CHECK(foldForSearch("2 \xC3\x97 3") == "2 \xC3\x97 3"); // × stays
    // Decomposed (NFD), as file names made on HFS+ are: the combining accents go.
    CHECK(foldForSearch("Mo\xCC\x88rk_Tune") == "mork_tune");       // Mörk
    CHECK(foldForSearch("Ka\xCC\x88rlek") == foldForSearch("K\xC3\xA4rlek"));
    CHECK(foldForSearch("E\xCC\x81lan \xCD\xAF") == "elan ");
    // Cyrillic as it is.
    CHECK(foldForSearch("\xD0\x96\xD1\x83\xD0\xBA") == "\xD0\x96\xD1\x83\xD0\xBA");
    CHECK(foldForSearch("bad \xFF byte") == "bad \xFF byte");
    CHECK(foldForSearch("") == "");
    const std::string folded = foldForSearch("x\x01y\x1Fz");
    CHECK(folded == "x y z");
}

TEST_CASE("search: words and phrases")
{
    using library::searchTerms;
    CHECK(searchTerms("") == std::vector<std::string>{});
    CHECK(searchTerms("   ") == std::vector<std::string>{});
    CHECK(searchTerms("Rob  Hubbard") == std::vector<std::string>{"rob", "hubbard"});
    CHECK(searchTerms("\"Last  Ninja\" 3") == std::vector<std::string>{"last ninja", "3"});
    CHECK(searchTerms("\"unclosed phrase") == std::vector<std::string>{"unclosed phrase"});
    CHECK(searchTerms("rob rob ROB") == std::vector<std::string>{"rob"});
    CHECK(searchTerms("\" \"") == std::vector<std::string>{});
}

TEST_CASE("search: text")
{
    FakeCollection collection;
    const auto index = buildIndex(collection);

    // Nothing to search for finds nothing.
    CHECK(find(index, "").empty());
    CHECK(find(index, "   ").empty());
    // Every field.
    CHECK(find(index, "commando") == std::vector<std::string>{"Commando.sid"});
    CHECK(find(index, "HUBBARD") == std::vector<std::string>{"Commando.sid", "Delta.sid"});
    CHECK(find(index, "thalamus") == std::vector<std::string>{"Delta.sid"});
    CHECK(find(index, "a-f") == std::vector<std::string>{"Ace.sid"});          // folder
    CHECK(find(index, "liszt") == std::vector<std::string>{"Wizball.sid"});    // STIL
    CHECK(find(index, "sync falls") == std::vector<std::string>{"Wizball.sid"}); // BUGlist
    CHECK(find(index, "\"out of sync\"") == std::vector<std::string>{"Wizball.sid"});
    CHECK(find(index, "\"sync falls\"").empty());
    CHECK(find(index, "tester") == std::vector<std::string>{"Wizball.sid"});   // its credit
    CHECK(find(index, "mork") == std::vector<std::string>{"2SID_Demo.sid"});   // accents
    CHECK(find(index, "M\xC3\x96RK") == std::vector<std::string>{"2SID_Demo.sid"});
    CHECK(find(index, "filter copy") == std::vector<std::string>{"Filter Copy.sid"});
    // Every word, anywhere, in any order; words in different fields.
    // Delta has both in its header; Wizball has "Rob's radio" in STIL and 1987.
    CHECK(find(index, "rob 1987") == std::vector<std::string>{"Delta.sid", "Wizball.sid"});
    CHECK(find(index, "1987 rob") == std::vector<std::string>{"Delta.sid", "Wizball.sid"});
    CHECK(find(index, "rob 1986").empty());
    // A word doesn't match across two fields.
    CHECK(find(index, "\"commando rob\"").empty());
    CHECK(find(index, "zzz").empty());
}

TEST_CASE("search: ranking")
{
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    // "ocean" is Wizball's released field; here it's another tune's title, and only in a
    // third tune's STIL.
    test::TuneSpec title;
    title.path = "MUSICIANS/X/Xyz/Ocean_Loader.sid";
    title.title = "Ocean Loader";
    title.author = "Someone";
    title.released = "1988 Nobody";
    title.dataByte = 20;
    tunes.push_back(title);
    test::TuneSpec stil;
    stil.path = "MUSICIANS/A/Abc/Wave.sid";
    stil.title = "Wave";
    stil.author = "Someone Else";
    stil.released = "1990 Nobody";
    stil.stil = "COMMENT: Sounds like the ocean.\n";
    stil.dataByte = 21;
    tunes.push_back(stil);
    test::TuneSpec inside;
    inside.path = "MUSICIANS/B/Bcd/Oceanic.sid";
    inside.title = "Transoceanic";
    inside.author = "Nobody";
    inside.released = "1991 Nobody";
    inside.dataByte = 22;
    tunes.push_back(inside);
    test::TuneSpec whole;
    whole.path = "MUSICIANS/C/Cde/Sea.sid";
    whole.title = "Ocean";
    whole.author = "Nobody";
    whole.released = "1992 Nobody";
    whole.dataByte = 23;
    tunes.push_back(whole);
    FakeCollection collection(tunes);
    const auto index = buildIndex(collection);

    const SearchResults results = library::search(index, {"ocean", {}});
    // The whole title (10 x 4); the title's first word (10 x 2); the start of the file
    // name (6 x 2), which beats inside the title (10 x 1); released's word start (4 x 2);
    // STIL (2 x 2).
    CHECK(names(results) == std::vector<std::string>{"Sea.sid", "Ocean_Loader.sid", "Oceanic.sid",
                                                     "Wizball.sid", "Wave.sid"});
    REQUIRE(results.hits.size() == 5);
    CHECK(results.hits[0].score == 40);
    CHECK(results.hits[1].score == 20);
    CHECK(results.hits[2].score == 12);
    CHECK(results.hits[3].score == 8);
    CHECK(results.hits[4].score == 4);
    // Every word in the author field: before a whole title with them (40).
    test::TuneSpec tribute;
    tribute.path = "MUSICIANS/D/Def/Tribute.sid";
    tribute.title = "Someone Else";
    tribute.author = "Fan";
    tribute.released = "1993 Nobody";
    tribute.dataByte = 24;
    tunes.push_back(tribute);
    FakeCollection more(tunes);
    const SearchResults byAuthor = library::search(buildIndex(more), {"someone else", {}});
    CHECK(names(byAuthor) == std::vector<std::string>{"Wave.sid", "Tribute.sid"});
    // A file name's whole stem, a whole folder name.
    CHECK(library::search(index, {"oceanic", {}}).hits.at(0).score == 24);
    CHECK(library::search(index, {"cde", {}}).hits.at(0).score == 12);
}

TEST_CASE("search: filters")
{
    FakeCollection collection;
    const auto index = buildIndex(collection);
    const auto only = [&](auto setup) {
        SearchFilters filters;
        setup(filters);
        return find(index, "", filters);
    };
    using Names = std::vector<std::string>;

    // Filters alone find every tune that passes them, in browser order.
    CHECK(only([](SearchFilters& f) { f.chips = bit(SidModel::Mos8580); }) ==
          Names{"2SID_Demo.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.chips = bit(SidModel::Mos6581); }) ==
          Names{"Ace.sid", "Wizball.sid", "Commando.sid", "Filter Copy.sid"});
    CHECK(only([](SearchFilters& f) { f.clocks = bit(VideoStandard::Ntsc); }) == Names{"Ace.sid"});
    CHECK(only([](SearchFilters& f) { f.formats = bit(TuneFormat::Rsid); }) == Names{"Ace.sid"});
    CHECK(only([](SearchFilters& f) { f.speeds = bit(SongSpeed::Cia); }) ==
          Names{"Ace.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) {
              f.categories = bit(Category::Games) | bit(Category::Demos);
          }) == Names{"2SID_Demo.sid", "Ace.sid"});
    CHECK(only([](SearchFilters& f) { f.categories = bit(Category::Other); }) ==
          Names{"Filter Copy.sid"});
    CHECK(only([](SearchFilters& f) { f.minSids = 2; }) == Names{"2SID_Demo.sid"});
    CHECK(only([](SearchFilters& f) { f.maxSids = 1; }).size() == 5);
    CHECK(only([](SearchFilters& f) { f.minSubtunes = 2; }) == Names{"Commando.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.maxSubtunes = 2; }).size() == 5);
    // A subtune's length in range: Delta's 12:00, Commando's 0:06.
    CHECK(only([](SearchFilters& f) { f.minLengthMs = 10 * 60 * 1000; }) == Names{"Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.maxLengthMs = 10 * 1000; }) == Names{"Commando.sid"});
    CHECK(only([](SearchFilters& f) {
              f.minLengthMs = 60 * 1000;
              f.maxLengthMs = 60 * 1000;
          }) == Names{"Ace.sid"});
    CHECK(only([](SearchFilters& f) {
              f.minYear = 1985;
              f.maxYear = 1987;
          }) == Names{"Wizball.sid", "Commando.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.minYear = 2000; }) == Names{"2SID_Demo.sid"});
    CHECK(only([](SearchFilters& f) { f.hasStil = true; }) == Names{"Wizball.sid", "Commando.sid"});
    CHECK(only([](SearchFilters& f) { f.hasBug = true; }) == Names{"Wizball.sid"});
    CHECK(only([](SearchFilters& f) { f.hasBug = false; }).size() == 5);
    CHECK(only([](SearchFilters& f) { f.folder = "/musicians/h"; }) ==
          Names{"Commando.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.folder = "/nowhere"; }).empty());
    // The header's author, folded; not a mention elsewhere.
    CHECK(only([](SearchFilters& f) { f.author = "rob HUBBARD"; }) == Names{"Commando.sid", "Delta.sid"});
    CHECK(only([](SearchFilters& f) { f.author = "nobody at all"; }).empty());
    CHECK(only([](SearchFilters& f) { f.released = "OCEAN"; }) == Names{"Wizball.sid"});
    // Filters and words together.
    SearchFilters cia;
    cia.speeds = bit(SongSpeed::Cia);
    CHECK(find(index, "hubbard", cia) == Names{"Delta.sid"});

    // Header filters leave out tunes without a header.
    const auto lengthsOnly = buildIndex(collection, false);
    SearchFilters chips;
    chips.chips = bit(SidModel::Mos6581);
    CHECK(find(lengthsOnly, "", chips).empty());
    SearchFilters subtunes;
    subtunes.minSubtunes = 3;
    CHECK(find(lengthsOnly, "", subtunes) == Names{"Commando.sid"});
    CHECK(find(lengthsOnly, "hubbard_rob") == Names{"Commando.sid", "Delta.sid"});
}

TEST_CASE("search: narrowing while typing, and new indexes")
{
    // Narrowing needs results under an eighth of the index: 40 more tunes.
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    for (int i = 0; i < 40; ++i) {
        test::TuneSpec filler;
        filler.path = "MUSICIANS/F/Filler/Filler_" + std::to_string(i) + ".sid";
        filler.title = "Filler " + std::to_string(i);
        filler.released = "2000 Filler";
        filler.dataByte = static_cast<std::uint8_t>(100 + i);
        tunes.push_back(filler);
    }
    FakeCollection collection(tunes);
    const auto index = buildIndex(collection);
    library::IncrementalSearch incremental;

    // "h" is in every "Author": too many to narrow from.
    SearchResults r = incremental.run(index, {"h", {}});
    CHECK_FALSE(r.narrowed);
    CHECK(r.hits.size() > index->size() / 2);
    r = incremental.run(index, {"hu", {}});
    CHECK_FALSE(r.narrowed);
    CHECK(r.hits.size() == 3); // Wizball's STIL has "Hungarian"
    r = incremental.run(index, {"hub", {}});
    CHECK(r.narrowed);
    r = incremental.run(index, {"hubbard", {}});
    CHECK(r.narrowed);
    CHECK(names(r) == std::vector<std::string>{"Commando.sid", "Delta.sid"});
    r = incremental.run(index, {"hubbard delta", {}});
    CHECK(r.narrowed);
    CHECK(names(r) == std::vector<std::string>{"Delta.sid"});
    // Deleting a letter widens the search: not narrowed, and right.
    r = incremental.run(index, {"hubbard", {}});
    CHECK_FALSE(r.narrowed);
    CHECK(r.hits.size() == 2);
    // Other filters, or another index, start over.
    SearchFilters filters;
    filters.chips = bit(SidModel::Mos6581);
    r = incremental.run(index, {"hubbard c", filters});
    CHECK_FALSE(r.narrowed);
    CHECK(names(r) == std::vector<std::string>{"Commando.sid"});
    const auto other = buildIndex(collection);
    r = incremental.run(other, {"hubbard co", filters});
    CHECK_FALSE(r.narrowed);
    CHECK(r.index == other);
    // An empty query forgets.
    r = incremental.run(other, {"", {}});
    CHECK(r.hits.empty());
    r = incremental.run(other, {"hubbard", {}});
    CHECK_FALSE(r.narrowed);

    // Narrowing gives what a full search gives, query by query.
    library::IncrementalSearch typing;
    std::string typed;
    for (const char c : std::string("rob hubbard 198")) {
        typed.push_back(c);
        const SearchResults narrowed = typing.run(index, {typed, {}});
        const SearchResults full = library::search(index, {typed, {}});
        CAPTURE(typed);
        CHECK(names(narrowed) == names(full));
    }
}

TEST_CASE("search: sorting by a column")
{
    FakeCollection collection;
    const auto index = buildIndex(collection);
    using Names = std::vector<std::string>;
    using library::SortKey;
    // Every tune, in browser order: 2SID_Demo, Ace, Wizball, Commando, Delta, Filter Copy.
    SearchFilters all;
    all.categories = 0x0F;
    const auto sorted = [&](SortKey key, bool descending = false, std::string text = "") {
        SearchQuery query{std::move(text), all, {key, descending}};
        return names(library::search(index, query));
    };

    CHECK(sorted(SortKey::Relevance) ==
          Names{"2SID_Demo.sid", "Ace.sid", "Wizball.sid", "Commando.sid", "Delta.sid",
                "Filter Copy.sid"});
    CHECK(sorted(SortKey::Relevance, true) == sorted(SortKey::Relevance));
    CHECK(sorted(SortKey::Path, true) ==
          Names{"Filter Copy.sid", "Delta.sid", "Commando.sid", "Wizball.sid", "Ace.sid",
                "2SID_Demo.sid"});
    // Ace, Commando, Delta, Filter, Stereo Demo, Wizball.
    CHECK(sorted(SortKey::Title) == Names{"Ace.sid", "Commando.sid", "Delta.sid",
                                          "Filter Copy.sid", "2SID_Demo.sid", "Wizball.sid"});
    CHECK(sorted(SortKey::Title, true) ==
          Names{"Wizball.sid", "2SID_Demo.sid", "Filter Copy.sid", "Delta.sid", "Commando.sid",
                "Ace.sid"});
    // Folded: "4-mat", "<?>", "martin galway", "mork" (Mörk), "rob hubbard" twice, which
    // keep their order.
    CHECK(sorted(SortKey::Author) == Names{"Filter Copy.sid", "Ace.sid", "Wizball.sid",
                                           "2SID_Demo.sid", "Commando.sid", "Delta.sid"});
    // By year, then the text ("1987 ocean" before "1987 thalamus"); "198? Cascade" has no
    // year and comes last either way.
    CHECK(sorted(SortKey::Released) == Names{"Commando.sid", "Wizball.sid", "Delta.sid",
                                             "Filter Copy.sid", "2SID_Demo.sid", "Ace.sid"});
    CHECK(sorted(SortKey::Released, true) ==
          Names{"2SID_Demo.sid", "Filter Copy.sid", "Delta.sid", "Wizball.sid", "Commando.sid",
                "Ace.sid"});
    // The start song's length; Filter Copy has none and is last either way.
    CHECK(sorted(SortKey::Length) == Names{"Ace.sid", "2SID_Demo.sid", "Commando.sid",
                                           "Wizball.sid", "Delta.sid", "Filter Copy.sid"});
    CHECK(sorted(SortKey::Length, true) ==
          Names{"Delta.sid", "Wizball.sid", "Commando.sid", "2SID_Demo.sid", "Ace.sid",
                "Filter Copy.sid"});
    CHECK(sorted(SortKey::Subtunes, true) ==
          Names{"Commando.sid", "Delta.sid", "2SID_Demo.sid", "Ace.sid", "Wizball.sid",
                "Filter Copy.sid"});
    CHECK(sorted(SortKey::Chip) == Names{"Ace.sid", "Wizball.sid", "Commando.sid",
                                         "Filter Copy.sid", "2SID_Demo.sid", "Delta.sid"});
    CHECK(sorted(SortKey::Sids, true).front() == "2SID_Demo.sid");
    // PSID v2, PSID v3, RSID v2.
    CHECK(sorted(SortKey::Format) == Names{"Wizball.sid", "Commando.sid", "Delta.sid",
                                           "Filter Copy.sid", "2SID_Demo.sid", "Ace.sid"});
    // With words, ties keep the ranking's order.
    CHECK(sorted(SortKey::Title, true, "hubbard") == Names{"Delta.sid", "Commando.sid"});
    CHECK(sorted(SortKey::Author, false, "1987") == Names{"Wizball.sid", "Delta.sid"});

    // Without headers the file name stands in for the title, and the header's columns
    // keep the ranking's order.
    const auto lengthsOnly = buildIndex(collection, false);
    SearchQuery query{"", all, {SortKey::Title, false}};
    CHECK(names(library::search(lengthsOnly, query)) ==
          Names{"2SID_Demo.sid", "Ace.sid", "Commando.sid", "Delta.sid", "Wizball.sid"});
    query.sort = {SortKey::Chip, true};
    CHECK(names(library::search(lengthsOnly, query)) ==
          Names{"2SID_Demo.sid", "Ace.sid", "Wizball.sid", "Commando.sid", "Delta.sid"});

    // The panel's length is the start song's.
    const LibraryIndex& ix = *index;
    const auto commando = ix.findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    REQUIRE(commando);
    CHECK(library::startSongLengthMs(ix, ix.tune(*commando)) == 235594u);
    const auto own = ix.findPath("/my tunes/Filter Copy.sid");
    REQUIRE(own);
    CHECK_FALSE(library::startSongLengthMs(ix, ix.tune(*own)));

    // The file's size (#389), from the scan; the biggest first, and none without a file.
    CHECK(ix.tune(*commando).bytes ==
          fs::file_size(collection.root() / "MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    std::vector<std::pair<std::uint32_t, std::string>> bySize;
    for (std::uint32_t t = 0; t < ix.tunes().size(); ++t) {
        bySize.emplace_back(ix.tune(t).bytes, std::string(ix.tune(t).fileName()));
    }
    std::stable_sort(bySize.begin(), bySize.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Names biggest;
    for (const auto& [bytes, name] : bySize) {
        biggest.push_back(name);
    }
    CHECK(sorted(SortKey::Size, true) == biggest);
    CHECK(lengthsOnly->tune(0).bytes == 0);
}

TEST_CASE("search: cancelled, and no index")
{
    FakeCollection collection;
    const auto index = buildIndex(collection);
    std::atomic<bool> cancel{true};
    // Cancelling is checked every few hundred tunes; this index is smaller, so it runs.
    const SearchResults small = library::search(index, {"hubbard", {}}, &cancel);
    CHECK_FALSE(small.cancelled);

    CHECK(library::search(nullptr, {"x", {}}).hits.empty());
    CHECK(library::search(LibraryIndex::build({}), {"x", {}}).hits.empty());
}

} // namespace
TEST_CASE("search: copies of a tune show once, HVSC's own, unless duplicates are asked for (#370)")
{
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    test::TuneSpec copy = tunes[0];
    copy.path = "AAA/Commando copy.sid";
    tunes.push_back(copy);
    FakeCollection collection(tunes);
    const auto index = buildIndex(collection);

    SearchQuery query{"commando", {}};
    const SearchResults once = library::search(index, query);
    CHECK(names(once) == std::vector<std::string>{"Commando.sid"});
    REQUIRE(once.hidden.size() == 1);
    CHECK(index->tune(once.hidden[0]).path == "/AAA/Commando copy.sid");

    query.duplicates = true;
    const SearchResults all = library::search(index, query);
    CHECK(all.hits.size() == 2);
    CHECK(all.hidden.empty());

    // Only the copy matches: it shows.
    CHECK(find(index, "aaa") == std::vector<std::string>{"Commando copy.sid"});

    // Typing more narrows to the earlier results, hidden copies too.
    library::IncrementalSearch incremental;
    incremental.run(index, {"comm", {}});
    const SearchResults narrowed = incremental.run(index, {"comm aaa", {}});
    CHECK(names(narrowed) == std::vector<std::string>{"Commando copy.sid"});
}

} // namespace flipsid
