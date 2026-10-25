// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Search panel (DESIGN §5.4): its text and range parsing, the filter tags, the query
// throttle, and whole frames of the panel over a small hand-made collection, with typed
// text and keys: stale results dropped, the selection, Enter playing, sorting.

#include "fixtures/fake_collection.h"
#include "fixtures/headless_imgui.h"

#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/search.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/search_format.h>
#include <flipsid/ui/search_panel.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h> // the results table's column order

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

namespace fs = std::filesystem;
using library::LibraryIndex;
using library::SearchFilters;
using library::SearchQuery;
using library::SearchResults;
using library::SortKey;
using test::FakeCollection;
using test::HeadlessImGui;

template <typename Enum>
std::uint8_t bit(Enum value)
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(value));
}

std::shared_ptr<const LibraryIndex> buildIndex(const FakeCollection& collection, bool withFiles = true)
{
    library::IndexSources sources;
    sources.songLengths =
        library::loadSongLengths(collection.root() / "DOCUMENTS" / "Songlengths.md5").database;
    if (withFiles) {
        sources.catalog = library::scanCollection(collection.root(), nullptr).catalog;
        REQUIRE(sources.catalog);
    }
    auto index = LibraryIndex::build(std::move(sources));
    REQUIRE(index);
    return index;
}

const library::LibraryTune& tuneAt(const LibraryIndex& index, std::string_view path)
{
    const auto tune = index.findPath(path);
    REQUIRE(tune);
    return index.tune(*tune);
}

TEST_CASE("search format: cells")
{
    FakeCollection collection;
    const auto index = buildIndex(collection);
    const auto& commando = tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    const auto& stereo = tuneAt(*index, "/DEMOS/0-9/2SID_Demo.sid");
    const auto& ace = tuneAt(*index, "/GAMES/A-F/Ace.sid");
    const auto& own = tuneAt(*index, "/my tunes/Filter Copy.sid");

    CHECK(tuneTitle(commando) == "Commando");
    CHECK(tuneChipText(commando) == "6581");
    CHECK(tuneChipText(stereo) == "2\xC3\x97 8580");
    CHECK(tuneFormatText(commando) == "PSID v2");
    CHECK(tuneFormatText(stereo) == "PSID v3");
    CHECK(tuneFormatText(ace) == "RSID v2");
    CHECK(tuneLengthText(*index, commando) == "3:55");
    CHECK(tuneLengthText(*index, own).empty());
    CHECK(tuneLengthsText(*index, commando) == "1: 3:55, 2: 1:01, 3: 0:06");
    CHECK(tuneLengthsText(*index, ace).empty());

    // Songlengths.md5 alone: the file name stands in for the title, and there's no header.
    const auto lengthsOnly = buildIndex(collection, false);
    const auto& bare = tuneAt(*lengthsOnly, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(tuneTitle(bare) == "Commando");
    CHECK(tuneTitle(tuneAt(*lengthsOnly, "/DEMOS/0-9/2SID_Demo.sid")) == "2SID Demo");
    CHECK(tuneChipText(bare).empty());
    CHECK(chipColumnText("unknown") == "?");
    CHECK(chipColumnText("2\xC3\x97 6581 + unknown") == "2\xC3\x97 6581 + ?");
    CHECK(chipColumnText("8580") == "8580");
    CHECK(tuneFormatText(bare).empty());
    CHECK(tuneLengthText(*lengthsOnly, bare) == "3:55");

    CHECK(countText(0) == "0");
    CHECK(countText(999) == "999");
    CHECK(countText(1000) == "1,000");
    CHECK(countText(61157) == "61,157");
    CHECK(countText(1234567) == "1,234,567");
    CHECK(durationText(0.00001) == "<0.1 ms");
    CHECK(durationText(0.0031) == "3.1 ms");
    CHECK(durationText(0.0126) == "13 ms");
    CHECK(durationText(1.25) == "1.2 s");
    CHECK(resultCountText(1, 0.0008) == "1 tune in 0.8 ms");
    CHECK(resultCountText(242, 0.0031) == "242 tunes in 3.1 ms");
}

TEST_CASE("search format: ranges typed into the filters")
{
    using R = NumberRange;
    CHECK(parseCountRange("", 256) == R{0, 0});
    CHECK(parseCountRange("  ", 256) == R{0, 0});
    CHECK(parseCountRange("2-10", 256) == R{2, 10});
    CHECK(parseCountRange(" 2 - 10 ", 256) == R{2, 10});
    CHECK(parseCountRange("2..10", 256) == R{2, 10});
    CHECK(parseCountRange("2\xE2\x80\x93" "10", 256) == R{2, 10}); // en dash
    CHECK(parseCountRange("5+", 256) == R{5, 0});
    CHECK(parseCountRange("5-", 256) == R{5, 0});
    CHECK(parseCountRange("-3", 256) == R{0, 3});
    CHECK(parseCountRange("7", 256) == R{7, 7});
    CHECK_FALSE(parseCountRange("0", 256));
    CHECK_FALSE(parseCountRange("257", 256));
    CHECK_FALSE(parseCountRange("10-2", 256));
    CHECK_FALSE(parseCountRange("a", 256));
    CHECK_FALSE(parseCountRange("+", 256));
    CHECK_FALSE(parseCountRange("-", 256));
    CHECK_FALSE(parseCountRange("1-2-3", 256));

    CHECK(parseYearRange("1985-1989") == R{1985, 1989});
    CHECK(parseYearRange("1990+") == R{1990, 0});
    CHECK(parseYearRange("1987") == R{1987, 1987});
    CHECK_FALSE(parseYearRange("87"));
    CHECK_FALSE(parseYearRange("1899"));
    CHECK_FALSE(parseYearRange("2100"));

    // An upper end in whole seconds takes in that whole second.
    CHECK(parseLengthRange("1:00-3:00") == R{60'000, 180'999});
    CHECK(parseLengthRange("1:00-3:00.5") == R{60'000, 180'500});
    CHECK(parseLengthRange("5:00+") == R{300'000, 0});
    CHECK(parseLengthRange("-0:30") == R{0, 30'999});
    CHECK(parseLengthRange("3:00") == R{180'000, 180'999});
    CHECK(parseLengthRange("90") == R{90'000, 90'999});
    CHECK_FALSE(parseLengthRange("3:60"));
    CHECK_FALSE(parseLengthRange("3:00-1:00"));

    // Written back as they're typed.
    CHECK(countRangeText(0, 0).empty());
    CHECK(countRangeText(2, 10) == "2-10");
    CHECK(countRangeText(5, 0) == "5+");
    CHECK(countRangeText(0, 3) == "-3");
    CHECK(countRangeText(7, 7) == "7");
    CHECK(lengthRangeText(0, 0).empty());
    CHECK(lengthRangeText(60'000, 180'999) == "1:00-3:00");
    CHECK(lengthRangeText(60'000, 180'500) == "1:00-3:00.5");
    CHECK(lengthRangeText(300'000, 0) == "5:00+");
    CHECK(lengthRangeText(0, 30'999) == "-0:30");
    CHECK(lengthRangeText(180'000, 180'999) == "3:00");
    for (const char* text : {"1:00-3:00", "5:00+", "-0:30", "3:00", "1:00.25-2:00"}) {
        const auto range = parseLengthRange(text);
        REQUIRE(range);
        CAPTURE(text);
        CHECK(parseLengthRange(lengthRangeText(range->min, range->max)) == range);
    }
}

TEST_CASE("search format: filter tags")
{
    using library::Category;
    using library::SidModel;
    using library::SongSpeed;
    using library::TuneFormat;
    using library::VideoStandard;

    CHECK(filterTags({}).empty());
    SearchFilters f;
    f.chips = bit(SidModel::Mos8580);
    f.clocks = bit(VideoStandard::Pal) | bit(VideoStandard::Both);
    f.minSids = 2;
    f.formats = bit(TuneFormat::Rsid);
    f.speeds = bit(SongSpeed::Cia);
    f.minSubtunes = f.maxSubtunes = 1;
    f.minLengthMs = 60'000;
    f.maxLengthMs = 180'999;
    f.minYear = 1985;
    f.maxYear = 1989;
    f.categories = bit(Category::Musicians) | bit(Category::Games);
    f.hasStil = true;
    f.hasBug = false;
    f.folder = "/MUSICIANS/H/";
    const std::vector<FilterTag> expected = {
        {FilterKind::Chips, "Chip 8580"},
        {FilterKind::Clocks, "Clock PAL or PAL/NTSC"},
        {FilterKind::Sids, "2+ SIDs"},
        {FilterKind::Formats, "RSID"},
        {FilterKind::Speeds, "Speed CIA"},
        {FilterKind::Subtunes, "1 subtune"},
        {FilterKind::Length, "Length 1:00\xE2\x80\x93" "3:00"},
        {FilterKind::Year, "Year 1985\xE2\x80\x93" "1989"},
        {FilterKind::Categories, "MUSICIANS or GAMES"},
        {FilterKind::Stil, "Has STIL entry"},
        {FilterKind::Bug, "Not in BUGlist"},
        {FilterKind::Folder, "In /MUSICIANS/H/"},
    };
    CHECK(filterTags(f) == expected);

    // Other range shapes.
    SearchFilters g;
    g.maxSubtunes = 3;
    g.minYear = 1990;
    g.minLengthMs = 180'000;
    g.maxLengthMs = 180'999;
    g.minSids = g.maxSids = 1;
    const auto tags = filterTags(g);
    REQUIRE(tags.size() == 4);
    CHECK(tags[0].label == "1 SID");
    CHECK(tags[1].label == "Up to 3 subtunes");
    CHECK(tags[2].label == "Length 3:00");
    CHECK(tags[3].label == "Year 1990+");

    // Each clears on its own.
    for (const FilterTag& tag : expected) {
        SearchFilters cleared = f;
        clearFilter(cleared, tag.kind);
        CAPTURE(tag.label);
        CHECK(filterTags(cleared).size() == expected.size() - 1);
    }
}

TEST_CASE("search format: filter specs")
{
    using library::SidModel;
    SearchFilters f;
    CHECK(applyFilterSpec(f, "chip=8580"));
    CHECK(f.chips == bit(SidModel::Mos8580));
    CHECK(applyFilterSpec(f, "chip=6581+Either"));
    CHECK(f.chips == (bit(SidModel::Mos6581) | bit(SidModel::Both)));
    CHECK(applyFilterSpec(f, "clock=either"));
    CHECK(f.clocks == bit(library::VideoStandard::Both));
    CHECK(applyFilterSpec(f, "format=rsid"));
    CHECK(applyFilterSpec(f, "speed=vbi+cia"));
    CHECK(f.speeds == 0x03);
    CHECK(applyFilterSpec(f, "category=games"));
    CHECK(applyFilterSpec(f, "sids=2+"));
    CHECK(f.minSids == 2);
    CHECK(f.maxSids == 0);
    CHECK(applyFilterSpec(f, "subtunes=2-10"));
    CHECK(applyFilterSpec(f, "year = 1985-1989"));
    CHECK(f.minYear == 1985);
    CHECK(applyFilterSpec(f, "length=5:00+"));
    CHECK(f.minLengthMs == 300'000);
    CHECK(applyFilterSpec(f, "stil=yes"));
    CHECK(f.hasStil == true);
    CHECK(applyFilterSpec(f, "bug=no"));
    CHECK(f.hasBug == false);
    CHECK(applyFilterSpec(f, "folder=/MUSICIANS/G"));
    CHECK(f.folder == "/MUSICIANS/G");
    CHECK(applyFilterSpec(f, "author=Matt Gray"));
    CHECK(f.author == "Matt Gray");
    CHECK(filterTags(f).back() == FilterTag{FilterKind::Author, "By Matt Gray"});
    clearFilter(f, FilterKind::Author);
    CHECK(f.author.empty());
    CHECK(applyFilterSpec(f, "released=System 3"));
    CHECK(filterTags(f).back() == FilterTag{FilterKind::Released, "Released System 3"});
    clearFilter(f, FilterKind::Released);
    CHECK(f.released.empty());

    // Anything else changes nothing.
    const SearchFilters before = f;
    for (const char* bad : {"chip=6582", "chip=", "sids=4", "year=85", "stil=maybe", "color=red",
                            "8580", "length=3:00-1:00"}) {
        CAPTURE(bad);
        CHECK_FALSE(applyFilterSpec(f, bad));
        CHECK(f == before);
    }
    CHECK(applyFilterSpec(f, "stil=any"));
    CHECK_FALSE(f.hasStil);
    CHECK(applyFilterSpec(f, "clear"));
    CHECK_FALSE(f.any());
}

TEST_CASE("search panel: the throttle")
{
    SearchThrottle throttle(0.1);
    // Nothing typed yet is nothing to search for.
    CHECK_FALSE(throttle.update({}, 0.0));
    CHECK_FALSE(throttle.dueIn(0.0));

    // The first change goes at once.
    const SearchQuery a{"a", {}};
    CHECK(throttle.update(a, 5.0) == a);
    CHECK(throttle.sent() == a);
    // Changes within 100 ms wait, and go together when it's up.
    CHECK_FALSE(throttle.update({"ab", {}}, 5.04));
    REQUIRE(throttle.dueIn(5.04));
    CHECK(*throttle.dueIn(5.04) == doctest::Approx(0.06));
    CHECK_FALSE(throttle.update({"abc", {}}, 5.08));
    const SearchQuery abc{"abc", {}};
    CHECK(throttle.update(abc, 5.1) == abc);
    CHECK_FALSE(throttle.dueIn(5.1));
    // Typed and taken back before it went: nothing to send.
    CHECK_FALSE(throttle.update({"abcd", {}}, 5.12));
    CHECK(throttle.dueIn(5.12));
    CHECK_FALSE(throttle.update(abc, 5.13));
    CHECK_FALSE(throttle.dueIn(5.13));
    // A sort is a change like any other.
    SearchQuery sorted = abc;
    sorted.sort = {SortKey::Title, true};
    CHECK(throttle.update(sorted, 6.0) == sorted);
}

// The panel over an index, with the service's part played by the test.
struct PanelHarness {
    HeadlessImGui imgui;
    SearchPanel panel;
    SelectionModel selection;
    LibraryView view;
    PlayerSnapshot player;

    SearchCommands frame()
    {
        SearchCommands commands;
        imgui.frame([&] {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(1000.0f, 600.0f));
            commands = panel.draw(nullptr, view, player, selection);
        });
        return commands;
    }

    // Frames until the panel asks for a search (at most `frames` of them), collecting
    // what else it asked for.
    std::optional<SearchQuery> frameUntilSearch(int frames = 12)
    {
        for (int i = 0; i < frames; ++i) {
            SearchCommands commands = frame();
            if (commands.play) {
                played = commands.play;
            }
            if (commands.search) {
                return commands.search;
            }
        }
        return std::nullopt;
    }

    // The service's reply to a query.
    void answer(const SearchQuery& query)
    {
        view.searchResults = std::make_shared<const SearchResults>(library::search(view.index, query));
    }

    void frames(int count)
    {
        for (int i = 0; i < count; ++i) {
            SearchCommands commands = frame();
            if (commands.play) {
                played = commands.play;
            }
            if (commands.shown) {
                shown = commands.shown;
            }
        }
    }

    std::optional<PlayRequest> played;
    std::optional<SearchCommands::Shown> shown;
};

TEST_CASE("search panel: typing, results, keys")
{
    FakeCollection collection;
    PanelHarness h;
    h.view.index = buildIndex(collection);

    // Nothing typed: no search.
    CHECK_FALSE(h.frame().search);

    // Cmd+F's focus puts the keyboard in the field; typing searches at once.
    h.panel.focus();
    h.frames(4);
    CHECK(ImGui::GetIO().WantTextInput);
    HeadlessImGui::type("hubbard");
    const auto first = h.frameUntilSearch();
    REQUIRE(first);
    CHECK(first->text == "hubbard");
    h.answer(*first);
    const auto hubbard = h.view.searchResults;
    h.frames(1);
    CHECK(h.panel.shownResults() == hubbard);
    REQUIRE(h.shown);
    CHECK(h.shown->tunes == 2);
    CHECK(h.shown->latencySeconds > 0.0);

    // More typing right away waits for the throttle; results for a query that isn't the
    // last one sent are stale and dropped.
    HeadlessImGui::type(" delta");
    h.view.searchResults = std::make_shared<const SearchResults>(
        library::search(h.view.index, SearchQuery{"hubbard x", {}}));
    const auto second = h.frameUntilSearch();
    REQUIRE(second);
    CHECK(second->text == "hubbard delta");
    CHECK(h.panel.shownResults() == hubbard);
    h.answer(*second);
    h.frames(1);
    REQUIRE(h.panel.shownResults());
    REQUIRE(h.panel.shownResults()->hits.size() == 1);

    // Down selects the first result, and the selection model follows.
    HeadlessImGui::pressKey(ImGuiKey_DownArrow);
    h.frames(3);
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(0));
    REQUIRE(h.selection.selected());
    CHECK(h.selection.selected()->path == "/MUSICIANS/H/Hubbard_Rob/Delta.sid");
    CHECK(h.selection.source() == SelectionModel::Source::Search);
    CHECK(h.selection.selected()->md5 == FakeCollection::md5Of(collection.tunes()[1]));

    // Enter plays it.
    HeadlessImGui::pressKey(ImGuiKey_Enter);
    h.frames(3);
    REQUIRE(h.played);
    CHECK(h.played->path.ends_with("Delta.sid"));
    CHECK(fs::exists(fs::path(std::u8string(h.played->path.begin(), h.played->path.end()))));
    CHECK_FALSE(ImGui::GetIO().WantTextInput); // Enter leaves the field

    // In the table the arrows move the selection, and Enter plays.
    h.played.reset();
    h.panel.setText("rob");
    const auto rob = h.frameUntilSearch();
    REQUIRE(rob);
    h.answer(*rob);
    h.frames(1);
    REQUIRE(h.panel.shownResults()->hits.size() == 2);
    CHECK_FALSE(h.panel.selectedRow()); // new words, a new list
    // As a click would: the keys route to the panel from the frame after it has the focus.
    ImGui::SetWindowFocus(searchPanelName);
    h.frames(1);
    CHECK_FALSE(ImGui::GetIO().WantTextInput);
    HeadlessImGui::pressKey(ImGuiKey_End);
    h.frames(3);
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(1));
    HeadlessImGui::pressKey(ImGuiKey_UpArrow);
    h.frames(3);
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(0));
    HeadlessImGui::pressKey(ImGuiKey_Enter);
    h.frames(3);
    REQUIRE(h.played);
    CHECK(h.played->path.ends_with("Commando.sid"));
}

TEST_CASE("search panel: sorting, and the selection through it")
{
    FakeCollection collection;
    PanelHarness h;
    h.view.index = buildIndex(collection);
    h.panel.setText("rob");
    auto query = h.frameUntilSearch();
    REQUIRE(query);
    CHECK(query->sort == library::SearchSort{});
    h.answer(*query);
    h.frames(1);
    h.panel.selectRow(0); // Commando
    h.frames(1);
    REQUIRE(h.selection.selected());
    CHECK(h.selection.selected()->path.ends_with("Commando.sid"));

    // A header click (here asked for directly) sorts through a new query.
    h.panel.setSort({SortKey::Length, true});
    query = h.frameUntilSearch();
    REQUIRE(query);
    CHECK(query->sort == library::SearchSort{SortKey::Length, true});
    CHECK(h.panel.query().sort == query->sort);
    h.answer(*query);
    h.frames(1);
    // Delta (12:00) before Commando (3:55); the selected tune is still selected.
    REQUIRE(h.panel.shownResults()->hits.size() == 2);
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(1));

    // Sorting doesn't move the columns.
    ImGuiContext& g = *ImGui::GetCurrentContext();
    int tables = 0;
    for (int i = 0; i < g.Tables.GetMapSize(); ++i) {
        if (const ImGuiTable* table = g.Tables.TryGetMapData(i)) {
            ++tables;
            for (int c = 0; c < table->ColumnsCount; ++c) {
                CHECK(table->Columns[c].DisplayOrder == c);
            }
        }
    }
    CHECK(tables == 1);

    // Back to relevance.
    h.panel.setSort({});
    query = h.frameUntilSearch();
    REQUIRE(query);
    CHECK(query->sort == library::SearchSort{});
    h.answer(*query);
    h.frames(1);
    CHECK(h.panel.selectedRow());

    // Another panel selects a tune: the highlight here goes, so the two don't disagree.
    h.selection.select({FakeCollection::md5Of(collection.tunes()[1]), "/MUSICIANS/H/Hubbard_Rob/Delta.sid"},
                       SelectionModel::Source::Browser);
    h.frames(1);
    CHECK_FALSE(h.panel.selectedRow());
    CHECK(h.selection.source() == SelectionModel::Source::Browser);
    h.panel.selectRow(1);
    h.frames(1);
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(1));
    CHECK(h.selection.source() == SelectionModel::Source::Search);
}

// The results table's display order, "0 1 2 ...".
std::string columnOrder()
{
    ImGuiContext& g = *ImGui::GetCurrentContext();
    std::string out;
    for (int i = 0; i < g.Tables.GetMapSize(); ++i) {
        if (const ImGuiTable* table = g.Tables.TryGetMapData(i)) {
            for (int c = 0; c < table->ColumnsCount; ++c) {
                out += std::to_string(table->Columns[c].DisplayOrder) + " ";
            }
        }
    }
    return out;
}

TEST_CASE("search panel: a sorted column stays in its place after a restart")
{
    // ImGui saves only the sorted column's line then, and reads the rest back wrongly.
    FakeCollection collection;
    const auto index = buildIndex(collection);
    std::string ini;
    {
        PanelHarness h;
        h.view.index = index;
        h.panel.setText("rob");
        h.frames(3);
        h.panel.setSort({SortKey::Length, true});
        h.frames(3);
        REQUIRE(columnOrder() == "0 1 2 3 4 5 6 7 8 9 10 ");
        std::size_t size = 0;
        ini = ImGui::SaveIniSettingsToMemory(&size);
    }
    CHECK(ini.find("Sort=0^") != std::string::npos);
    PanelHarness h;
    ImGui::LoadIniSettingsFromMemory(ini.c_str(), ini.size());
    h.view.index = index;
    h.panel.setText("rob");
    h.frames(3);
    CHECK(columnOrder() == "0 1 2 3 4 5 6 7 8 9 10 ");
    CHECK(h.panel.query().sort == library::SearchSort{SortKey::Length, true});
}

TEST_CASE("search panel: Enter before the results for the words typed plays the first of them")
{
    FakeCollection collection;
    PanelHarness h;
    h.view.index = buildIndex(collection);
    h.panel.focus();
    h.frames(3);
    HeadlessImGui::type("rob");
    const auto rob = h.frameUntilSearch();
    REQUIRE(rob);
    h.answer(*rob);
    h.frames(2);
    REQUIRE(h.panel.shownResults()->hits.size() == 2); // Commando, then Delta

    // " delta" typed and Enter pressed before its results are in: nothing plays yet, and
    // not the Commando row the table still shows.
    HeadlessImGui::type(" delta");
    h.frame();
    HeadlessImGui::pressKey(ImGuiKey_Enter);
    const auto delta = h.frameUntilSearch();
    REQUIRE(delta);
    CHECK(delta->text == "rob delta");
    h.frames(2);
    CHECK_FALSE(h.played);
    h.answer(*delta);
    h.frames(2);
    REQUIRE(h.played);
    CHECK(h.played->path.ends_with("Delta.sid"));
    CHECK(h.panel.selectedRow() == std::optional<std::size_t>(0));
}

TEST_CASE("search panel: text set while the field is being edited replaces it")
{
    // The debug hook's search:<text>, one after another, with the field keeping focus.
    FakeCollection collection;
    PanelHarness h;
    h.view.index = buildIndex(collection);
    h.panel.focus();
    h.panel.setText("a");
    h.frames(3);
    REQUIRE(ImGui::GetIO().WantTextInput);
    h.panel.focus();
    h.panel.setText("rob");
    const auto query = h.frameUntilSearch();
    REQUIRE(query);
    CHECK(query->text == "rob");
    h.frames(3);
    CHECK(h.panel.query().text == "rob");
    CHECK(ImGui::GetIO().WantTextInput); // and the field has the keyboard again
}

TEST_CASE("search panel: filters, and a library without files or tunes")
{
    FakeCollection collection;
    PanelHarness h;
    h.view.index = buildIndex(collection);

    // Filters alone search too.
    SearchFilters filters;
    filters.chips = bit(library::SidModel::Mos8580);
    h.panel.setFilters(filters);
    auto query = h.frameUntilSearch();
    REQUIRE(query);
    CHECK(query->text.empty());
    CHECK(query->filters == filters);
    h.answer(*query);
    h.frames(1);
    CHECK(h.panel.shownResults()->hits.size() == 2);

    // Songlengths.md5 alone: tunes can be found and selected, not played.
    h.view.index = buildIndex(collection, false);
    h.panel.setFilters({});
    h.panel.setText("commando");
    query = h.frameUntilSearch();
    REQUIRE(query);
    h.answer(*query);
    h.frames(1);
    REQUIRE(h.panel.shownResults()->hits.size() == 1);
    h.panel.selectRow(0);
    h.panel.playSelected();
    h.frames(2);
    CHECK(h.selection.selected());
    CHECK_FALSE(h.played);

    // No index yet, an empty one, and no service at all draw without results.
    library::LibraryStatus status;
    status.activity = library::LibraryActivity::Reading;
    h.view = {};
    h.view.status = &status;
    h.frames(2);
    h.view.index = LibraryIndex::build({});
    status.activity = library::LibraryActivity::Idle;
    h.frames(2);
    h.view = {};
    h.frames(2);
}

TEST_CASE("search panel: part of the main window")
{
    HeadlessImGui imgui;
    MainWindow window;
    const auto panels = window.panelVisibility();
    REQUIRE(panels.count(searchPanelName) == 1);
    CHECK(panels.at(searchPanelName));
    window.setPanelVisibility({{searchPanelName, false}});
    CHECK_FALSE(window.panelVisibility().at(searchPanelName));
    window.setPanelVisibility({{searchPanelName, true}});

    // Drawn in the dockspace, with and without a library.
    FakeCollection collection;
    LibraryView view;
    view.index = buildIndex(collection);
    window.searchPanel().setText("wizball");
    std::optional<SearchQuery> sent;
    for (int i = 0; i < 4; ++i) {
        imgui.frame([&] {
            const Commands commands = window.draw({}, {}, {}, view);
            if (commands.search) {
                sent = commands.search;
            }
        });
    }
    REQUIRE(sent);
    CHECK(sent->text == "wizball");
    imgui.frame([&] { window.draw({}, {}); });
}

} // namespace
} // namespace flipsid::ui
