// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's index on a small hand-made collection (fixtures/fake_collection.h): the
// tunes in browser order and what each says, the folder tree, lookups by path and MD5,
// and the index made from Songlengths.md5 alone or from nothing (DESIGN §1 goal 6).

#include "fixtures/fake_collection.h"

#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using library::Category;
using library::IndexMode;
using library::LibraryIndex;
using library::LibraryTune;
using library::SidModel;
using library::SongSpeed;
using library::VideoStandard;
using test::FakeCollection;

std::uint8_t bit(auto value)
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(value));
}

library::IndexSources documents(const FakeCollection& collection)
{
    const fs::path docs = collection.root() / "DOCUMENTS";
    library::IndexSources sources;
    library::SongLengthsLoad songLengths = library::loadSongLengths(docs / "Songlengths.md5");
    REQUIRE_MESSAGE(songLengths.database, songLengths.error);
    sources.songLengths = songLengths.database;
    std::string error;
    auto stil = library::StilDatabase::load(docs / "STIL.txt", error);
    REQUIRE_MESSAGE(stil, error);
    sources.stil = std::make_shared<const library::StilDatabase>(std::move(*stil));
    auto bugs = library::BugList::load(docs / "BUGlist.txt", error);
    REQUIRE_MESSAGE(bugs, error);
    sources.bugList = std::make_shared<const library::BugList>(std::move(*bugs));
    return sources;
}

library::IndexSources everything(const FakeCollection& collection)
{
    library::IndexSources sources = documents(collection);
    const library::ScanResult scan = library::scanCollection(collection.root(), nullptr);
    REQUIRE_MESSAGE(scan.catalog, scan.error);
    sources.catalog = scan.catalog;
    return sources;
}

std::vector<std::string> paths(const LibraryIndex& index)
{
    std::vector<std::string> out;
    for (const LibraryTune& tune : index.tunes()) {
        out.emplace_back(tune.path);
    }
    return out;
}

const LibraryTune& tuneAt(const LibraryIndex& index, std::string_view path)
{
    const auto found = index.findPath(path);
    REQUIRE_MESSAGE(found, path);
    return index.tune(*found);
}

TEST_CASE("index: a collection, in browser order")
{
    FakeCollection collection;
    const auto index = LibraryIndex::build(everything(collection));
    REQUIRE(index);
    CHECK(index->mode() == IndexMode::Collection);
    CHECK(index->hvscVersion() == 85);
    CHECK(index->root() == index->sources().catalog->root);
    CHECK(paths(*index) == std::vector<std::string>{
                               "/DEMOS/0-9/2SID_Demo.sid",
                               "/GAMES/A-F/Ace.sid",
                               "/MUSICIANS/G/Galway_Martin/Wizball.sid",
                               "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
                               "/MUSICIANS/H/Hubbard_Rob/Delta.sid",
                               "/my tunes/Filter Copy.sid",
                           });

    SUBCASE("folders")
    {
        const auto folders = index->folders();
        REQUIRE(folders.size() == 11);
        CHECK(folders[0].path == "/");
        CHECK(folders[0].name.empty());
        CHECK(folders[0].firstTune == 0);
        CHECK(folders[0].tuneEnd == 6);
        CHECK(folders[0].subtreeEnd == 11);
        std::vector<std::string> top;
        for (const std::uint32_t child : index->childFolders(0)) {
            top.emplace_back(folders[child].name);
            CHECK(folders[child].parent == 0);
            CHECK(folders[child].depth == 1);
        }
        CHECK(top == std::vector<std::string>{"DEMOS", "GAMES", "MUSICIANS", "my tunes"});

        const auto musicians = index->findFolder("/MUSICIANS/");
        REQUIRE(musicians);
        const library::LibraryFolder& m = folders[*musicians];
        CHECK(m.path == "/MUSICIANS/");
        CHECK(m.firstTune == 2);
        CHECK(m.ownTuneEnd == 2); // readme.txt isn't a tune
        CHECK(m.tuneEnd == 5);
        CHECK(index->childFolders(*musicians).size() == 2);

        const auto hubbard = index->findFolder("musicians\\h\\HUBBARD_ROB");
        REQUIRE(hubbard);
        CHECK(folders[*hubbard].path == "/MUSICIANS/H/Hubbard_Rob/");
        CHECK(folders[*hubbard].name == "Hubbard_Rob");
        CHECK(folders[*hubbard].depth == 3);
        CHECK(folders[*hubbard].firstTune == 3);
        CHECK(folders[*hubbard].ownTuneEnd == 5);
        CHECK(folders[*hubbard].subtreeEnd == *hubbard + 1);
        CHECK(index->childFolders(*hubbard).empty());
        CHECK(index->tune(3).folder == *hubbard);
        CHECK(index->findFolder("") == 0u);
        CHECK(index->findFolder("/") == 0u);
        CHECK_FALSE(index->findFolder("/MUSICIANS/X"));
        CHECK_FALSE(index->findFolder("/DOCUMENTS")); // no tunes
    }

    SUBCASE("lookups")
    {
        CHECK(index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid") == 3u);
        CHECK(index->findPath("musicians\\h\\hubbard_rob\\COMMANDO.SID") == 3u);
        CHECK_FALSE(index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando"));
        CHECK_FALSE(index->findPath(""));
        const auto found = index->findMd5(FakeCollection::md5Of(collection.tunes()[0]));
        REQUIRE(found.size() == 1);
        CHECK(found[0] == 3u);
        CHECK(index->findMd5(library::Md5{}).empty());
    }

    SUBCASE("what each tune says")
    {
        const LibraryTune& commando = tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
        CHECK(commando.fileName() == "Commando.sid");
        CHECK(commando.title == "Commando");
        CHECK(commando.author == "Rob Hubbard");
        CHECK(commando.released == "1985 Elite");
        CHECK(commando.year == 1985);
        CHECK(commando.hasHeader);
        CHECK(commando.file != LibraryTune::noFile);
        CHECK(commando.category == Category::Musicians);
        CHECK(commando.songs == 3);
        CHECK(commando.sidCount == 1);
        CHECK(commando.sidModel == SidModel::Mos6581);
        CHECK(commando.sidModels == bit(SidModel::Mos6581));
        CHECK(commando.clock == VideoStandard::Pal);
        CHECK(commando.speeds == bit(SongSpeed::Vbi));
        CHECK(commando.hasStil);
        CHECK_FALSE(commando.hasBug);
        const auto lengths = index->lengthsMs(commando);
        CHECK(std::vector<std::uint32_t>(lengths.begin(), lengths.end()) ==
              std::vector<std::uint32_t>{235594, 61288, 6000});
        CHECK(index->lengthMs(commando, 2) == 61288u);
        CHECK_FALSE(index->lengthMs(commando, 4));
        CHECK_FALSE(index->lengthMs(commando, 0));
        const auto info = index->tuneInfo(commando);
        REQUIRE(info);
        CHECK(info->title == "Commando");
        CHECK(info->songs == 3);
        const fs::path file = index->filePath(commando);
        CHECK(fs::is_regular_file(file));
        CHECK(fs::equivalent(file, collection.root() / "MUSICIANS/H/Hubbard_Rob/Commando.sid"));
        const auto stil = index->stilEntry(commando);
        REQUIRE(stil);
        CHECK(stil->searchText().find("high score") != std::string_view::npos);

        const LibraryTune& delta = tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Delta.sid");
        CHECK(delta.sidModels == bit(SidModel::Mos8580));
        CHECK(delta.speeds == (bit(SongSpeed::Vbi) | bit(SongSpeed::Cia)));
        CHECK_FALSE(delta.hasStil);
        CHECK_FALSE(index->stilEntry(delta));

        const LibraryTune& wizball = tuneAt(*index, "/MUSICIANS/G/Galway_Martin/Wizball.sid");
        CHECK(wizball.hasStil);
        CHECK(wizball.hasBug);
        const auto bugs = index->bugReports(wizball);
        REQUIRE(bugs.size() == 1);
        CHECK(bugs[0].text == "Falls out of sync after a while");
        CHECK(bugs[0].credit == "Tester");

        const LibraryTune& ace = tuneAt(*index, "/GAMES/A-F/Ace.sid");
        CHECK(ace.format == library::TuneFormat::Rsid);
        CHECK(ace.category == Category::Games);
        CHECK(ace.clock == VideoStandard::Ntsc);
        CHECK(ace.speeds == bit(SongSpeed::Cia));
        CHECK(ace.year == 0); // "198?"

        const LibraryTune& stereo = tuneAt(*index, "/DEMOS/0-9/2SID_Demo.sid");
        CHECK(stereo.category == Category::Demos);
        CHECK(stereo.sidCount == 2);
        CHECK(stereo.sidModels == bit(SidModel::Mos8580));
        CHECK(stereo.author == "M\xC3\xB6rk"); // UTF-8
        CHECK(stereo.year == 2021);

        const LibraryTune& own = tuneAt(*index, "/my tunes/Filter Copy.sid");
        CHECK(own.category == Category::Other);
        CHECK(own.lengthCount == 0);
        CHECK(index->lengthsMs(own).empty());
        CHECK(own.year == 1994);
        CHECK(own.songs == 1);
    }

    CHECK(index->memoryBytes() > 0);
    CHECK(index->sourceMemoryBytes() > 0);
}

TEST_CASE("index: Songlengths.md5 alone")
{
    FakeCollection collection;
    library::IndexSources sources = documents(collection);
    const auto index = LibraryIndex::build(sources);
    REQUIRE(index);
    CHECK(index->mode() == IndexMode::SongLengthsOnly);
    CHECK(index->root().empty());
    CHECK(index->hvscVersion() == 85); // STIL's
    // Filter Copy.sid has no entry.
    CHECK(paths(*index) == std::vector<std::string>{
                               "/DEMOS/0-9/2SID_Demo.sid",
                               "/GAMES/A-F/Ace.sid",
                               "/MUSICIANS/G/Galway_Martin/Wizball.sid",
                               "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
                               "/MUSICIANS/H/Hubbard_Rob/Delta.sid",
                           });
    const LibraryTune& commando = tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK_FALSE(commando.hasHeader);
    CHECK(commando.file == LibraryTune::noFile);
    CHECK(commando.title.empty());
    CHECK(commando.songs == 3);
    CHECK(commando.lengthCount == 3);
    CHECK(commando.sidCount == 0);
    CHECK(commando.sidModels == 0);
    CHECK(commando.year == 0);
    CHECK(commando.hasStil);
    CHECK(commando.category == Category::Musicians);
    CHECK(index->lengthMs(commando, 1) == 235594u);
    CHECK_FALSE(index->tuneInfo(commando));
    CHECK(index->filePath(commando).empty());
    CHECK(index->findMd5(FakeCollection::md5Of(collection.tunes()[0])).size() == 1);

    // A collection folder with no tunes in it counts as none.
    test::TempDir empty("flipsid-empty");
    sources.catalog = library::scanCollection(empty.path(), nullptr).catalog;
    REQUIRE(sources.catalog);
    const auto fallback = LibraryIndex::build(sources);
    REQUIRE(fallback);
    CHECK(fallback->mode() == IndexMode::SongLengthsOnly);
    CHECK(fallback->size() == 5);
}

TEST_CASE("index: nothing at all")
{
    const auto index = LibraryIndex::build({});
    REQUIRE(index);
    CHECK(index->mode() == IndexMode::Empty);
    CHECK(index->empty());
    REQUIRE(index->folders().size() == 1);
    CHECK(index->folders()[0].path == "/");
    CHECK(index->childFolders(0).empty());
    CHECK_FALSE(index->findPath("/a.sid"));
    CHECK(index->findMd5(library::Md5{}).empty());
    CHECK(index->searchText().empty());
}

TEST_CASE("index: a copy of a tune elsewhere shares its MD5; HVSC's own comes first")
{
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    test::TuneSpec copy = tunes[0];
    copy.path = "AAA/Commando copy.sid";
    tunes.push_back(copy);
    FakeCollection collection(tunes);
    const auto index = LibraryIndex::build(everything(collection));
    REQUIRE(index);
    const auto found = index->findMd5(FakeCollection::md5Of(tunes[0]));
    REQUIRE(found.size() == 2);
    CHECK(index->tune(found[0]).path == "/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(index->tune(found[1]).path == "/AAA/Commando copy.sid");
    // Both get the song lengths.
    CHECK(index->tune(found[1]).lengthCount == 3);
}

TEST_CASE("index: cancelled")
{
    FakeCollection collection;
    std::atomic<bool> cancel{true};
    CHECK_FALSE(LibraryIndex::build(everything(collection), &cancel));
}

TEST_CASE("index: browser order")
{
    using library::compareBrowserOrder;
    // Names ignore case, then the bytes decide.
    CHECK(compareBrowserOrder("/a/x.sid", "/B/x.sid") < 0);
    CHECK(compareBrowserOrder("/B/x.sid", "/a/x.sid") > 0);
    CHECK(compareBrowserOrder("/A/x.sid", "/a/x.sid") < 0);
    CHECK(compareBrowserOrder("/a/x.sid", "/a/x.sid") == 0);
    // A folder's own files before its subfolders, whatever the names.
    CHECK(compareBrowserOrder("/a/z.sid", "/a/b/x.sid") < 0);
    CHECK(compareBrowserOrder("/a/b/x.sid", "/a/z.sid") > 0);
    // Folder by folder, not character by character: "a b" is before "a/" would be in
    // plain text order, and "a_b" after it.
    CHECK(compareBrowserOrder("/a/x.sid", "/a b/x.sid") < 0);
    CHECK(compareBrowserOrder("/a/x.sid", "/a_b/x.sid") < 0);
    CHECK(compareBrowserOrder("x.sid", "/x.sid") == 0);
    // Accents and case outside ASCII are ignored too, for the user's own folders.
    {
        // Äänitteet, äijo, Élan, Öhman, and Mörk decomposed.
        std::vector<std::string> names = {
            "abba",  "Zak",           "\xC3\x84\xC3\xA4nitteet", "\xC3\xA4ijo",   "Beta",
            "ohman", "\xC3\x89lan", "\xC3\x96hman",             "Mo\xCC\x88rk"};
        std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
            return compareBrowserOrder("/" + a + "/x.sid", "/" + b + "/x.sid") < 0;
        });
        const std::vector<std::string> expected = {
            "\xC3\x84\xC3\xA4nitteet", "abba", "\xC3\xA4ijo", "Beta",   "\xC3\x89lan",
            "Mo\xCC\x88rk",          "ohman", "\xC3\x96hman", "Zak"};
        CHECK(names == expected);
    }

    // Folders differing only in case stay apart, each whole.
    std::vector<test::TuneSpec> tunes;
    for (const char* path : {"B/one.sid", "a/two.sid", "A/three.sid", "a/four.sid", "A/five.sid"}) {
        test::TuneSpec spec;
        spec.path = path;
        spec.dataByte = static_cast<std::uint8_t>(tunes.size() + 10);
        tunes.push_back(spec);
    }
    FakeCollection collection(tunes);
    const library::ScanResult scan = library::scanCollection(collection.root(), nullptr);
    REQUIRE(scan.catalog);
    const auto index = LibraryIndex::build({scan.catalog, nullptr, nullptr, nullptr});
    REQUIRE(index);
    // On a file system that ignores case, a/ and A/ are one folder.
    const bool caseSensitive = !fs::equivalent(collection.root() / "a", collection.root() / "A");
    if (caseSensitive) {
        CHECK(paths(*index) == std::vector<std::string>{"/A/five.sid", "/A/three.sid",
                                                        "/a/four.sid", "/a/two.sid", "/B/one.sid"});
        CHECK(index->folders().size() == 4);
    } else {
        CHECK(index->size() == 5);
        CHECK(index->folders().size() == 3);
        CHECK(index->tune(4).path == "/B/one.sid");
    }
}

TEST_CASE("index: release years and categories")
{
    using library::releaseYear;
    CHECK(releaseYear("1987 Firebird") == 1987);
    CHECK(releaseYear("1994-95 Direct Designs") == 1994);
    CHECK(releaseYear("2021") == 2021);
    CHECK(releaseYear("198? Softgold") == 0);
    CHECK(releaseYear("19?? Camey") == 0);
    CHECK(releaseYear("<?>") == 0);
    CHECK(releaseYear("") == 0);
    CHECK(releaseYear("12345 Group") == 0);
    CHECK(releaseYear("1850 Old") == 0);
    CHECK(releaseYear("Firebird 1987") == 0);

    using library::categoryOf;
    CHECK(categoryOf("/MUSICIANS/H/Hubbard_Rob/Commando.sid") == Category::Musicians);
    CHECK(categoryOf("GAMES/A-F/Ace.sid") == Category::Games);
    CHECK(categoryOf("/demos/x.sid") == Category::Demos);
    CHECK(categoryOf("\\DEMOS\\x.sid") == Category::Demos);
    CHECK(categoryOf("/MUSICIANS.sid") == Category::Other);
    CHECK(categoryOf("/tests/x.sid") == Category::Other);
    CHECK(library::categoryName(Category::Games) == "GAMES");
}

} // namespace
} // namespace flipsid
