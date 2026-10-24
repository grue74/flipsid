// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Browser panel's model (ui/browser_tree.h) on a small hand-made collection: the order
// of the rows, opening and closing folders, finding a tune's row, the filter, a new
// index, and the text of a tune's row.

#include "fixtures/fake_library.h"

#include <flipsid/library/tree_filter.h>
#include <flipsid/ui/browser_tree.h>
#include <flipsid/ui/selection.h>

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

using library::LibraryIndex;
using test::FakeCollection;
using Kind = BrowserRow::Kind;

// The default tunes plus one directly in DEMOS/, next to its subfolder.
std::vector<test::TuneSpec> tunesWithIntro()
{
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    test::TuneSpec intro;
    intro.path = "DEMOS/Intro.sid";
    intro.title = "Intro";
    intro.dataByte = 8;
    tunes.push_back(intro);
    return tunes;
}

// Each row as "<depth>:<name>", a folder's name ending in '/'.
std::vector<std::string> rowNames(BrowserTree& tree)
{
    const LibraryIndex& index = *tree.index();
    std::vector<std::string> names;
    for (const BrowserRow& row : tree.rows()) {
        std::string name = std::to_string(row.depth) + ":";
        if (row.kind == Kind::Folder) {
            name += std::string(index.folders()[row.item].name) + "/";
        } else {
            name += std::string(index.tune(row.item).fileName());
        }
        names.push_back(std::move(name));
    }
    return names;
}

TEST_CASE("browser tree: HVSC's folders first, subfolders before tunes")
{
    const FakeCollection collection(tunesWithIntro());
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);

    CHECK(rowNames(tree) ==
          std::vector<std::string>{"0:MUSICIANS/", "0:GAMES/", "0:DEMOS/", "0:my tunes/"});

    tree.setOpen(test::folderAt(*index, "/DEMOS/"), true);
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "0:GAMES/", "0:DEMOS/",
                                                     "1:0-9/", "1:Intro.sid", "0:my tunes/"});

    tree.setOpen(test::folderAt(*index, "/MUSICIANS/"), true);
    tree.setOpen(test::folderAt(*index, "/MUSICIANS/H/"), true);
    tree.setOpen(test::folderAt(*index, "/MUSICIANS/H/Hubbard_Rob/"), true);
    tree.setOpen(test::folderAt(*index, "/DEMOS/"), false);
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "1:G/", "1:H/",
                                                     "2:Hubbard_Rob/", "3:Commando.sid",
                                                     "3:Delta.sid", "0:GAMES/", "0:DEMOS/",
                                                     "0:my tunes/"});
    CHECK(tree.isOpen(test::folderAt(*index, "/MUSICIANS/H/")));
    CHECK_FALSE(tree.isOpen(test::folderAt(*index, "/MUSICIANS/G/")));

    // Counts: everything below a folder.
    CHECK(tree.tuneCount(test::folderAt(*index, "/MUSICIANS/")) == 3);
    CHECK(tree.tuneCount(test::folderAt(*index, "/DEMOS/")) == 2);
}

TEST_CASE("browser tree: rows, parents and revealing a tune")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);

    const std::uint32_t wizball = test::tuneAt(*index, "/MUSICIANS/G/Galway_Martin/Wizball.sid");
    CHECK_FALSE(tree.findTuneRow(wizball));
    const auto row = tree.revealTune(wizball);
    REQUIRE(row);
    CHECK(tree.rows()[*row] == BrowserRow{Kind::Tune, 3, wizball});
    CHECK(tree.findTuneRow(wizball) == row);

    // Up the tree: its folder, then the letter, then MUSICIANS, then nothing.
    const auto folder = tree.parentRow(*row);
    REQUIRE(folder);
    CHECK(tree.rows()[*folder].item == test::folderAt(*index, "/MUSICIANS/G/Galway_Martin/"));
    const auto letter = tree.parentRow(*folder);
    REQUIRE(letter);
    const auto top = tree.parentRow(*letter);
    REQUIRE(top);
    CHECK(tree.rows()[*top].item == test::folderAt(*index, "/MUSICIANS/"));
    CHECK_FALSE(tree.parentRow(*top));

    // A folder: its parents open, it stays closed.
    const std::uint32_t hubbard = test::folderAt(*index, "/MUSICIANS/H/Hubbard_Rob/");
    const auto hubbardRow = tree.revealFolder(hubbard);
    REQUIRE(hubbardRow);
    CHECK(tree.rows()[*hubbardRow] == BrowserRow{Kind::Folder, 2, hubbard});
    CHECK_FALSE(tree.isOpen(hubbard));
    CHECK_FALSE(tree.revealTune(static_cast<std::uint32_t>(index->size())));
}

TEST_CASE("browser tree: a filter shows its tunes in open folders")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);
    tree.setOpen(test::folderAt(*index, "/GAMES/"), true);
    const auto unfiltered = rowNames(tree);

    auto hubbard = std::make_shared<const library::TreeFilterResult>(library::filterTree(index, "hubbard"));
    tree.setFilter(hubbard);
    CHECK(tree.filtering());
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "1:H/", "2:Hubbard_Rob/",
                                                     "3:Commando.sid", "3:Delta.sid"});
    CHECK(tree.tuneCount(test::folderAt(*index, "/MUSICIANS/")) == 2);

    // Closing a folder while filtering is for this filter only.
    const std::uint32_t h = test::folderAt(*index, "/MUSICIANS/H/");
    tree.setOpen(h, false);
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "1:H/"});
    // Another text, typing more too, opens everything again.
    auto more = std::make_shared<const library::TreeFilterResult>(
        library::filterTree(index, "hubbard delta"));
    tree.setFilter(more);
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "1:H/", "2:Hubbard_Rob/",
                                                     "3:Delta.sid"});
    // A tune the filter hides can't be revealed.
    CHECK_FALSE(tree.revealTune(test::tuneAt(*index, "/GAMES/A-F/Ace.sid")));

    // Without the filter, the folders are as they were.
    tree.setFilter(nullptr);
    CHECK_FALSE(tree.filtering());
    CHECK(rowNames(tree) == unfiltered);

    // A result for another index doesn't apply.
    const auto other = test::buildFakeIndex(collection);
    tree.setFilter(std::make_shared<const library::TreeFilterResult>(library::filterTree(other, "rob")));
    CHECK_FALSE(tree.filtering());
}

TEST_CASE("browser tree: a new index keeps the open folders")
{
    const FakeCollection collection;
    BrowserTree tree;
    tree.setIndex(test::buildFakeIndex(collection));
    tree.revealTune(test::tuneAt(*tree.index(), "/MUSICIANS/H/Hubbard_Rob/Delta.sid"));
    const auto before = rowNames(tree);

    const auto rescanned = test::buildFakeIndex(collection);
    tree.setIndex(rescanned);
    CHECK(tree.index() == rescanned);
    CHECK(rowNames(tree) == before);

    tree.setIndex(nullptr);
    CHECK(tree.rows().empty());
}

TEST_CASE("browser tree: the text of a tune's row")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    const auto row = [&](std::string_view path) {
        return tuneRowText(*index, index->tune(test::tuneAt(*index, path)));
    };

    const TuneRowText commando = row("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(commando.name == "Commando");
    CHECK(commando.author == "Rob Hubbard");
    CHECK(commando.songs == "3");
    CHECK(commando.length == "3:55");
    CHECK(commando.chip == "6581");

    CHECK(row("/DEMOS/0-9/2SID_Demo.sid").chip == "2\xC3\x97 8580");
    CHECK(row("/MUSICIANS/H/Hubbard_Rob/Delta.sid").chip == "8580");
    // Not in Songlengths.md5: no length.
    CHECK(row("/my tunes/Filter Copy.sid").length.empty());

    // From Songlengths.md5 alone: the file name, and no header to tell the author or chip.
    const auto lengthsOnly = test::buildFakeIndex(collection, test::FakeLibraryOptions::songLengthsOnly());
    REQUIRE(lengthsOnly->mode() == library::IndexMode::SongLengthsOnly);
    const auto& tune = lengthsOnly->tune(test::tuneAt(*lengthsOnly, "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    const TuneRowText bare = tuneRowText(*lengthsOnly, tune);
    CHECK(bare.name == "Commando"); // as Search and Tune Info name it
    CHECK(bare.author.empty());
    CHECK(bare.songs == "3");
    CHECK(bare.length == "3:55");
    CHECK(bare.chip.empty());
}

TEST_CASE("browser tree: chips in a few characters")
{
    using library::SidModel;
    library::LibraryTune tune;
    CHECK(shortChipText(tune).empty()); // no header
    tune.hasHeader = true;
    tune.sidCount = 1;
    tune.sidModel = SidModel::Unknown;
    CHECK(shortChipText(tune) == "unknown");
    tune.sidModel = SidModel::Both;
    CHECK(shortChipText(tune) == "either");
    tune.sidCount = 3;
    tune.sidModel = SidModel::Mos6581;
    tune.sidModels = (1u << static_cast<unsigned>(SidModel::Mos6581)) |
                     (1u << static_cast<unsigned>(SidModel::Mos8580));
    CHECK(shortChipText(tune) == "3\xC3\x97 6581/8580");
}

TEST_CASE("selection: found again by path, then by MD5")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    const std::uint32_t delta = test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Delta.sid");
    const library::Md5 md5 = index->tune(delta).md5;

    CHECK(findSelectedTune(*index, {md5, "/MUSICIANS/H/Hubbard_Rob/Delta.sid"}) == delta);
    // Moved: the MD5 still finds it.
    CHECK(findSelectedTune(*index, {md5, "/MUSICIANS/H/Hubbard_Rob/Old_Name.sid"}) == delta);
    // Another tune's path with this MD5: the MD5 wins.
    CHECK(findSelectedTune(*index, {md5, "/MUSICIANS/H/Hubbard_Rob/Commando.sid"}) == delta);
    CHECK_FALSE(findSelectedTune(*index, {library::Md5{}, "/nowhere.sid"}));
    CHECK_FALSE(findSelectedTune(*index, {std::nullopt, "/MUSICIANS/"}));

    SelectionModel selection;
    const auto start = selection.generation();
    const LibrarySelection picked{md5, "/MUSICIANS/H/Hubbard_Rob/Delta.sid"};
    selection.select(picked, SelectionModel::Source::Browser);
    CHECK(selection.generation() == start + 1);
    selection.select(picked, SelectionModel::Source::Browser); // the same: no change
    CHECK(selection.generation() == start + 1);
    // The same tune picked in another panel: that panel's now, so it's a change.
    selection.select(picked, SelectionModel::Source::Search);
    CHECK(selection.generation() == start + 2);
    CHECK(selection.source() == SelectionModel::Source::Search);
    selection.clear();
    CHECK_FALSE(selection.selected());
    CHECK(selection.source() == SelectionModel::Source::None);
    CHECK(selection.generation() == start + 3);
}

} // namespace
} // namespace flipsid::ui

namespace flipsid::ui {
namespace {

std::shared_ptr<const LikedSongs> likedOf(const LibraryIndex& index,
                                          std::initializer_list<std::pair<std::string_view, std::uint32_t>> songs)
{
    LikedSongs liked;
    for (const auto& [path, subtune] : songs) {
        LikedSong song;
        song.subtune = subtune;
        song.hvscPath = std::string(path);
        if (!path.starts_with("/elsewhere/")) {
            song.md5 = index.tune(test::tuneAt(index, path)).md5;
        } else {
            song.md5 = *library::Md5::fromHex(std::string(32, 'f')); // not in the collection
            song.file = std::string(path);
            song.hvscPath.clear();
        }
        liked.like(song);
    }
    return std::make_shared<const LikedSongs>(std::move(liked));
}

} // namespace

TEST_CASE("browser tree: Liked Songs first in the Playlists folder, newest first, and filtered")
{
    const FakeCollection collection(tunesWithIntro());
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);

    // Without liked songs given (the unit tests' views), no folder.
    CHECK(tree.rows().front().kind == Kind::Folder);

    // Liked last is listed first. The Playlists folder is open; Liked Songs isn't.
    tree.setLiked(likedOf(*index, {{"/MUSICIANS/H/Hubbard_Rob/Commando.sid", 3},
                                   {"/DEMOS/Intro.sid", 1},
                                   {"/elsewhere/Gone.sid", 2}}));
    const BrowserRow playlists{Kind::PlaylistsFolder, 0, 0};
    const BrowserRow folder{Kind::LikedFolder, 1, 0};
    REQUIRE(tree.rows().size() == 6);
    CHECK(tree.rows()[0] == playlists);
    CHECK(tree.rows()[1] == folder);
    CHECK(tree.likedCount() == 3);
    CHECK_FALSE(tree.isOpen(folder));
    tree.setOpen(folder, true);
    REQUIRE(tree.rows().size() == 9);
    CHECK(tree.rows()[2] == BrowserRow{Kind::Liked, 2, 0});
    CHECK(tree.rows()[4] == BrowserRow{Kind::Liked, 2, 2});
    CHECK(tree.rows()[5].kind == Kind::Folder);
    CHECK(tree.parentRow(3) == std::size_t{1});
    CHECK(tree.parentRow(1) == std::size_t{0});

    // The playlists after Liked Songs, in the order given; a closed folder hides them all.
    tree.setPlaylists({"b2", "a1"});
    REQUIRE(tree.rows().size() == 11);
    CHECK(tree.rows()[5] == BrowserRow{Kind::Playlist, 1, 0});
    CHECK(tree.rows()[6] == BrowserRow{Kind::Playlist, 1, 1});
    // A playlist opens to its entries, and stays open by its id.
    tree.setPlaylists({"b2", "a1"}, {0, 2});
    CHECK(tree.rows().size() == 11);
    tree.setOpen(tree.rows()[6], true);
    REQUIRE(tree.rows().size() == 13);
    CHECK(tree.rows()[7] == BrowserRow{Kind::PlaylistEntry, 2, 0, 1});
    CHECK(tree.rows()[8] == BrowserRow{Kind::PlaylistEntry, 2, 1, 1});
    CHECK(tree.parentRow(8) == std::size_t{6});
    CHECK(tree.findRow({Kind::PlaylistEntry, 0, 1, 1}) == std::size_t{8});
    tree.setPlaylists({"a1", "b2"}, {3, 0});
    REQUIRE(tree.rows().size() == 14);
    CHECK(tree.rows()[6] == BrowserRow{Kind::PlaylistEntry, 2, 0, 0});
    tree.setOpen(tree.rows()[5], false);
    CHECK(tree.rows().size() == 11);
    tree.setPlaylists({"b2", "a1"});
    tree.setOpen(playlists, false);
    CHECK(tree.rows().size() == 5); // it and the collection's four top folders
    tree.setOpen(playlists, true);
    tree.setPlaylists({});

    // By MD5: the song liked last is Gone.sid, which the collection doesn't have.
    CHECK_FALSE(tree.likedTune(0));
    CHECK(tree.likedTune(1) == test::tuneAt(*index, "/DEMOS/Intro.sid"));
    CHECK(tree.likedTune(2) == test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));

    // A filter shows the songs whose tunes match, open; none: no folder.
    tree.setFilter(std::make_shared<const library::TreeFilterResult>(library::filterTree(index, "intro")));
    CHECK(tree.likedCount() == 1);
    REQUIRE(tree.rows().size() >= 3);
    CHECK(tree.rows()[1] == folder);
    CHECK(tree.rows()[2] == BrowserRow{Kind::Liked, 2, 1});
    tree.setFilter(std::make_shared<const library::TreeFilterResult>(library::filterTree(index, "delta")));
    CHECK(tree.rows().front().kind == Kind::Folder);

    // Back without a filter: open as it was.
    tree.setFilter(nullptr);
    CHECK(tree.isOpen(folder));
    CHECK(tree.rows().size() == 9);
}

TEST_CASE("browser tree: a column's order for each folder's tunes, folders first (#375)")
{
    const FakeCollection collection(tunesWithIntro());
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);
    tree.setOpen(test::folderAt(*index, "/DEMOS/"), true);
    tree.setOpen(test::folderAt(*index, "/MUSICIANS/"), true);
    tree.setOpen(test::folderAt(*index, "/MUSICIANS/H/"), true);
    tree.setOpen(test::folderAt(*index, "/MUSICIANS/H/Hubbard_Rob/"), true);
    const std::vector<std::string> byFile{"0:MUSICIANS/", "1:G/", "1:H/", "2:Hubbard_Rob/", "3:Commando.sid",
                                          "3:Delta.sid", "0:GAMES/", "0:DEMOS/", "1:0-9/", "1:Intro.sid",
                                          "0:my tunes/"};
    CHECK(rowNames(tree) == byFile);

    tree.setSort({library::SortKey::Title, true});
    CHECK(rowNames(tree) == std::vector<std::string>{"0:MUSICIANS/", "1:G/", "1:H/", "2:Hubbard_Rob/",
                                                     "3:Delta.sid", "3:Commando.sid", "0:GAMES/", "0:DEMOS/",
                                                     "1:0-9/", "1:Intro.sid", "0:my tunes/"});
    // Back to the collection's order.
    tree.setSort({});
    CHECK(rowNames(tree) == byFile);
}

TEST_CASE("browser tree: a tune with several subtunes opens to show them (#374)")
{
    const FakeCollection collection(tunesWithIntro());
    const auto index = test::buildFakeIndex(collection);
    BrowserTree tree;
    tree.setIndex(index);
    const std::uint32_t commando = test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    const std::uint32_t songs = index->tune(commando).songs;
    REQUIRE(songs > 1);
    const auto row = tree.revealTune(commando);
    REQUIRE(row);
    const BrowserRow tuneRow = tree.rows()[*row];
    CHECK(tree.opens(tuneRow));
    CHECK_FALSE(tree.isOpen(tuneRow));
    const std::size_t before = tree.rows().size();

    tree.setOpen(tuneRow, true);
    CHECK(tree.isOpen(tuneRow));
    REQUIRE(tree.rows().size() == before + songs);
    const BrowserRow first = tree.rows()[*row + 1];
    CHECK(first.kind == Kind::Subtune);
    CHECK(first.item == commando);
    CHECK(first.list == 1);
    CHECK(first.depth == tuneRow.depth + 1);
    CHECK(tree.rows()[*row + songs].list == songs);
    // Up from a subtune: its tune.
    CHECK(tree.parentRow(*row + 2) == row);
    CHECK_FALSE(tree.opens(first));

    // Kept by path: a new index of the same collection has it open still.
    tree.setIndex(test::buildFakeIndex(collection));
    CHECK(tree.rows().size() == before + songs);

    tree.setOpen(tree.rows()[*row], false);
    CHECK(tree.rows().size() == before);
}

} // namespace flipsid::ui
