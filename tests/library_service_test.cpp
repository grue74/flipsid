// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's service, as the app uses it, on a small hand-made collection: the first
// start scans and saves the cache, the next one starts from the cache and reads nothing,
// a refresh finds changes, Songlengths.md5 alone and nothing at all still give an index,
// and searches come back through it.

#include "fixtures/fake_collection.h"
#include "fixtures/temp_dir.h"

#include <flipsid/library/library_service.h>
#include <flipsid/log/log.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using library::IndexMode;
using library::LibraryService;
using library::LibrarySources;
using test::FakeCollection;

constexpr auto timeout = std::chrono::seconds(20);

struct QuietLog {
    QuietLog() { log::setStderrEcho(false); }
    ~QuietLog() { log::setStderrEcho(true); }
};

TEST_CASE("library service: first start, cached start, refresh")
{
    QuietLog quiet;
    FakeCollection collection;
    test::TempDir prefs("flipsid-prefs");
    LibrarySources sources;
    sources.hvscRoot = collection.root();
    sources.cacheFile = prefs.path() / "cache" / "library.index";

    std::atomic<int> changes{0};
    {
        LibraryService service([&] { ++changes; });
        CHECK(service.index() == nullptr);
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        const auto index = service.index();
        REQUIRE(index);
        CHECK(index->mode() == IndexMode::Collection);
        CHECK(index->size() == 6);
        CHECK(index->hvscVersion() == 85);
        CHECK(index->sources().stil != nullptr);
        CHECK(index->sources().bugList != nullptr);
        const auto commando = index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
        REQUIRE(commando);
        CHECK(index->lengthMs(index->tune(*commando), 1) == 235594u);

        const library::LibraryStatus status = service.status();
        CHECK(status.activity == library::LibraryActivity::Idle);
        CHECK(status.generation == 1); // no cache: one index, after the scan
        REQUIRE(status.lastScan);
        CHECK(status.lastScan->filesRead == 7);
        CHECK(status.problems.empty());
        CHECK(status.firstIndexSeconds > 0.0);
        CHECK(changes.load() > 0);
        CHECK(fs::is_regular_file(sources.cacheFile));

        // The same sources again change nothing.
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 1);
    }

    // The next start: the index comes from the cache, and the check reads nothing.
    {
        LibraryService service;
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        const auto index = service.index();
        REQUIRE(index);
        CHECK(index->size() == 6);
        const library::LibraryStatus status = service.status();
        CHECK(status.generation == 1);
        REQUIRE(status.lastScan);
        CHECK(status.lastScan->filesRead == 0);
        CHECK(status.lastScan->foldersListed == 0);

        // A new tune in a new folder; a refresh finds it and saves a new cache.
        test::TuneSpec added;
        added.path = "MUSICIANS/T/Tel_Jeroen/Cybernoid.sid";
        added.title = "Cybernoid";
        added.author = "Jeroen Tel";
        added.dataByte = 30;
        test::writeBytes(collection.root() / added.path, test::makeTuneFile(added));
        FakeCollection::setTime(collection.root() / "MUSICIANS", 100);
        service.refresh();
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 2);
        CHECK(service.index()->size() == 7);
        CHECK(service.index()->findPath("/MUSICIANS/T/Tel_Jeroen/Cybernoid.sid"));
        CHECK(service.status().lastScan->filesRead == 1);
        // The new cache has it. (Not its file time, which under wine stayed as it was.)
        std::string error;
        const auto cached = library::loadCatalog(sources.cacheFile, error);
        REQUIRE_MESSAGE(cached, error);
        CHECK(cached->tuneCount() == 7);

        // A changed STIL.txt alone gives a new index too.
        test::writeText(collection.root() / "DOCUMENTS" / "STIL.txt",
                        "/MUSICIANS/T/Tel_Jeroen/Cybernoid.sid\r\nCOMMENT: Tel's own.\r\n");
        FakeCollection::setTime(collection.root() / "DOCUMENTS" / "STIL.txt", 200);
        service.refresh();
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 3);
        const auto cybernoid = service.index()->findPath("/MUSICIANS/T/Tel_Jeroen/Cybernoid.sid");
        REQUIRE(cybernoid);
        CHECK(service.index()->tune(*cybernoid).hasStil);

        // Nothing changed: no new index.
        service.refresh();
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 3);
    }
}

TEST_CASE("library service: forgetting files the app deleted")
{
    QuietLog quiet;
    FakeCollection collection;
    test::TempDir prefs("flipsid-prefs");
    LibrarySources sources;
    sources.hvscRoot = collection.root();
    sources.cacheFile = prefs.path() / "cache" / "library.index";
    const fs::path own = collection.root() / "my tunes" / "Filter Copy.sid";
    {
        LibraryService service;
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        REQUIRE(service.index()->findPath("/my tunes/Filter Copy.sid"));
        const std::uint32_t scansRead = service.status().lastScan->filesRead;

        // Moved to the Trash: dropped without a scan, and the cache saved without it.
        fs::remove(own);
        service.forget({own});
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 2);
        CHECK(service.index()->size() == 5);
        CHECK(!service.index()->findPath("/my tunes/Filter Copy.sid"));
        CHECK(service.index()->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
        CHECK(service.status().lastScan->filesRead == scansRead); // still the first scan's
        std::string error;
        const auto cached = library::loadCatalog(sources.cacheFile, error);
        REQUIRE_MESSAGE(cached, error);
        CHECK(cached->tuneCount() == 5);

        // A file it doesn't have, or one outside the collection: nothing new.
        service.forget({own, prefs.path() / "Elsewhere.sid"});
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.status().generation == 2);
    }
    // The next start's check finds nothing to list: the folder's time was taken afresh.
    {
        LibraryService service;
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.index()->size() == 5);
        REQUIRE(service.status().lastScan);
        CHECK(service.status().lastScan->foldersListed == 0);
    }
}

TEST_CASE("library service: a damaged cache is scanned over")
{
    QuietLog quiet;
    FakeCollection collection;
    test::TempDir prefs("flipsid-prefs");
    LibrarySources sources;
    sources.hvscRoot = collection.root();
    sources.cacheFile = prefs.path() / "library.index";
    test::writeText(sources.cacheFile, "garbage");

    LibraryService service;
    service.setSources(sources);
    REQUIRE(service.waitUntilIdle(timeout));
    REQUIRE(service.index());
    CHECK(service.index()->size() == 6);
    CHECK(service.status().lastScan->filesRead == 7);
    std::string error;
    CHECK(library::loadCatalog(sources.cacheFile, error));
}

TEST_CASE("library service: a collection folder found empty keeps the last scan")
{
    QuietLog quiet;
    FakeCollection collection;
    test::TempDir prefs("flipsid-prefs");
    LibrarySources sources;
    sources.hvscRoot = collection.root();
    sources.cacheFile = prefs.path() / "library.index";
    {
        LibraryService service;
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        REQUIRE(service.index());
        REQUIRE(service.index()->size() == 6);
    }

    // As an unmounted drive's mount point looks: the folder is there, with nothing in it.
    const fs::path away = collection.base() / "away";
    fs::rename(collection.root(), away);
    fs::create_directory(collection.root());
    {
        LibraryService service;
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        REQUIRE(service.index());
        CHECK(service.index()->size() == 6);
        const auto problems = service.status().problems;
        REQUIRE(problems.size() == 1);
        CHECK(problems[0].find("looks empty") != std::string::npos);
        std::string error;
        const auto cached = library::loadCatalog(sources.cacheFile, error);
        REQUIRE(cached);
        CHECK(cached->tuneCount() == 6);

        // The user's Refresh takes it as it is.
        service.refresh();
        REQUIRE(service.waitUntilIdle(timeout));
        CHECK(service.index()->size() == 0);
        CHECK(library::loadCatalog(sources.cacheFile, error)->tuneCount() == 0);
    }
}

TEST_CASE("library service: Songlengths.md5 alone, a missing collection, and nothing")
{
    QuietLog quiet;
    FakeCollection collection;
    const fs::path docs = collection.root() / "DOCUMENTS";

    SUBCASE("Songlengths.md5 and STIL.txt on their own")
    {
        LibraryService service;
        LibrarySources sources;
        sources.songLengths = docs / "Songlengths.md5";
        sources.stil = docs / "STIL.txt";
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        const auto index = service.index();
        REQUIRE(index);
        CHECK(index->mode() == IndexMode::SongLengthsOnly);
        CHECK(index->size() == 5);
        CHECK(index->sources().stil != nullptr);
        CHECK(index->sources().bugList == nullptr);
        CHECK(service.status().problems.empty());
        CHECK_FALSE(service.status().lastScan);
    }
    SUBCASE("a collection folder that isn't there: its problem, and the documents set apart")
    {
        LibraryService service;
        LibrarySources sources;
        sources.hvscRoot = collection.base() / "gone";
        sources.songLengths = docs / "Songlengths.md5";
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        const auto index = service.index();
        REQUIRE(index);
        CHECK(index->mode() == IndexMode::SongLengthsOnly);
        const auto problems = service.status().problems;
        REQUIRE(problems.size() == 1);
        CHECK(problems[0].find("gone") != std::string::npos);
    }
    SUBCASE("a document set but missing")
    {
        LibraryService service;
        LibrarySources sources;
        sources.stil = docs / "nope.txt";
        service.setSources(sources);
        REQUIRE(service.waitUntilIdle(timeout));
        REQUIRE(service.index());
        CHECK(service.index()->mode() == IndexMode::Empty);
        REQUIRE(service.status().problems.size() == 1);
        CHECK(service.status().problems[0].find("STIL.txt") != std::string::npos);
    }
    SUBCASE("nothing")
    {
        LibraryService service;
        service.setSources({});
        REQUIRE(service.waitUntilIdle(timeout));
        REQUIRE(service.index());
        CHECK(service.index()->mode() == IndexMode::Empty);
        CHECK(service.status().problems.empty());
    }
}

TEST_CASE("library service: searches, re-run on a new index")
{
    QuietLog quiet;
    FakeCollection collection;
    LibraryService service;
    CHECK(service.searchResults() == nullptr);
    // A search before there's an index finds nothing, and runs again when there is one.
    service.search({"hubbard", {}});
    LibrarySources sources;
    sources.hvscRoot = collection.root();
    service.setSources(sources);
    REQUIRE(service.waitUntilIdle(timeout));
    auto results = service.searchResults();
    REQUIRE(results);
    CHECK(results->index == service.index());
    CHECK(results->hits.size() == 2);

    service.search({"hubbard delta", {}});
    REQUIRE(service.waitUntilIdle(timeout));
    results = service.searchResults();
    REQUIRE(results);
    CHECK(results->query.text == "hubbard delta");
    REQUIRE(results->hits.size() == 1);
    CHECK(results->index->tune(results->hits[0].tune).title == "Delta");

    // Many queries at once: the last one's results win.
    for (const char* text : {"a", "ab", "abc", "wiz", "wizb", "wizball"}) {
        service.search({text, {}});
    }
    REQUIRE(service.waitUntilIdle(timeout));
    results = service.searchResults();
    REQUIRE(results);
    CHECK(results->query.text == "wizball");
    CHECK(results->hits.size() == 1);
}

TEST_CASE("library service: replacing the sources while it works")
{
    QuietLog quiet;
    FakeCollection first;
    std::vector<test::TuneSpec> two = test::defaultTunes();
    two.resize(2);
    FakeCollection second(two);
    LibraryService service;
    for (int i = 0; i < 5; ++i) {
        service.setSources({first.root(), {}, {}, {}, {}});
        service.setSources({second.root(), {}, {}, {}, {}});
    }
    REQUIRE(service.waitUntilIdle(timeout));
    REQUIRE(service.index());
    CHECK(service.index()->size() == 2);
}

} // namespace
} // namespace flipsid
