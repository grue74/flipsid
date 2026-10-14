// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's scan, cache, index and search on the local HVSC copy (optional: skipped
// without it). Checks the scan against the files on disk and Songlengths.md5, and prints
// the numbers DESIGN quotes: scan, cache and index times, memory, and how long a search
// takes per keystroke. Timings mean something only in a Release build, and only on an
// otherwise idle machine; the targets (0.3 s warm start, 16 ms a keystroke) only warn.

#include "fixtures/hvsc_fixture.h"
#include "fixtures/skip.h"
#include "fixtures/temp_dir.h"

#include <flipsid/library/catalog.h>
#include <flipsid/library/library_index.h>
#include <flipsid/library/library_service.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/search.h>
#include <flipsid/log/log.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

namespace flipsid {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double mb(std::size_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

// Tune files as the scan counts them, found without it.
std::size_t countTuneFiles(const fs::path& root)
{
    std::size_t count = 0;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(root, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (!name.empty() && name.front() == '.') {
            if (it->is_directory(error)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (library::isTuneFileName(name) && it->is_regular_file(error)) {
            ++count;
        }
    }
    return count;
}

library::IndexSources loadDocuments(const fs::path& hvsc)
{
    library::IndexSources sources;
    sources.songLengths = library::loadSongLengths(library::songLengthsPath(hvsc)).database;
    std::string error;
    if (auto stil = library::StilDatabase::load(hvsc / "DOCUMENTS" / "STIL.txt", error)) {
        sources.stil = std::make_shared<const library::StilDatabase>(std::move(*stil));
    }
    if (auto bugs = library::BugList::load(hvsc / "DOCUMENTS" / "BUGlist.txt", error)) {
        sources.bugList = std::make_shared<const library::BugList>(std::move(*bugs));
    }
    return sources;
}

TEST_CASE("library: scan, cache, index and search HVSC" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path hvsc = test::findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    const std::size_t onDisk = countTuneFiles(hvsc);
    if (onDisk == 0) {
        MESSAGE("HVSC has no tunes (only Songlengths.md5?), skipping");
        test::markSkipped();
        return;
    }
    log::setStderrEcho(false);
    test::TempDir dir("flipsid-hvsc-index");

    // A full scan, as the first start does.
    auto start = Clock::now();
    const library::ScanResult scan = library::scanCollection(hvsc, nullptr);
    const double scanMs = msSince(start);
    REQUIRE_MESSAGE(scan.catalog, scan.error);
    const library::Catalog& catalog = *scan.catalog;
    const library::ScanStats& stats = scan.stats;
    MESSAGE("scan: " << stats.files << " files (" << stats.tunes << " tunes) in " << stats.folders
                     << " folders, " << mb(static_cast<std::size_t>(stats.bytesRead))
                     << " MB, in " << scanMs << " ms (folders " << stats.listSeconds * 1000.0
                     << " ms, reading " << stats.readSeconds * 1000.0 << " ms); catalog "
                     << mb(catalog.memoryBytes()) << " MB; HVSC #" << catalog.hvscVersion);
    CHECK(stats.files == onDisk);
    CHECK(stats.unreadable == 0);
    // Only HVSC's own folders have to be all tunes: a folder of the user's own
    // (C64Music/custom/) may hold anything.
    std::size_t notTunes = 0;
    for (const library::CatalogFile& file : catalog.files) {
        if (file.status != library::CatalogFileStatus::Tune &&
            library::categoryOf(catalog.hvscPath(file)) != library::Category::Other) {
            ++notTunes;
            MESSAGE(catalog.hvscPath(file) << " isn't a tune");
        }
    }
    CHECK(notTunes == 0);
    MESSAGE((stats.notTunes - notTunes) << " files outside HVSC's own folders aren't tunes");
    CHECK(catalog.hvscVersion > 0);

    // Every HVSC tune is in Songlengths.md5 under its MD5.
    const library::IndexSources documents = loadDocuments(hvsc);
    REQUIRE(documents.songLengths);
    std::size_t hvscTunes = 0;
    std::size_t missing = 0;
    for (const library::CatalogFile& file : catalog.files) {
        const std::string path = catalog.hvscPath(file);
        if (library::categoryOf(path) == library::Category::Other) {
            continue;
        }
        ++hvscTunes;
        if (!documents.songLengths->contains(file.md5) && ++missing <= 10) {
            MESSAGE(path << ": MD5 " << file.md5.hex() << " isn't in Songlengths.md5");
        }
    }
    CHECK(missing == 0);
    MESSAGE(hvscTunes << " tunes in HVSC's own folders, "
                      << documents.songLengths->size() << " in Songlengths.md5");

    // The cache.
    const fs::path cacheFile = dir.path() / "library.index";
    std::string error;
    start = Clock::now();
    REQUIRE_MESSAGE(library::saveCatalog(cacheFile, catalog, error), error);
    const double saveMs = msSince(start);
    start = Clock::now();
    const auto cached = library::loadCatalog(cacheFile, error);
    const double loadMs = msSince(start);
    REQUIRE_MESSAGE(cached, error);
    CHECK(cached->files.size() == catalog.files.size());
    MESSAGE("cache: " << mb(static_cast<std::size_t>(fs::file_size(cacheFile))) << " MB, saved in "
                      << saveMs << " ms, loaded in " << loadMs << " ms");

    // Checking the collection against the cache: folder times only, then every file.
    auto previous = std::make_shared<const library::Catalog>(*cached);
    start = Clock::now();
    const library::ScanResult check = library::scanCollection(hvsc, previous);
    const double checkMs = msSince(start);
    REQUIRE(check.catalog);
    CHECK_FALSE(check.changed);
    CHECK(check.stats.filesRead == 0);
    library::ScanOptions everyFile;
    everyFile.checkEveryFile = true;
    start = Clock::now();
    const library::ScanResult deep = library::scanCollection(hvsc, previous, everyFile);
    const double deepMs = msSince(start);
    REQUIRE(deep.catalog);
    CHECK_FALSE(deep.contentChanged);
    CHECK(deep.stats.filesRead == 0);
    MESSAGE("check against the cache: " << checkMs << " ms by folder times, " << deepMs
                                        << " ms comparing every file");

    // The index.
    library::IndexSources sources = documents;
    sources.catalog = previous;
    const auto index = library::LibraryIndex::build(sources);
    REQUIRE(index);
    CHECK(index->mode() == library::IndexMode::Collection);
    CHECK(index->size() == stats.tunes);
    MESSAGE("index: " << index->size() << " tunes, " << index->folders().size()
                      << " folders, built in " << index->buildSeconds() * 1000.0 << " ms; "
                      << mb(index->memoryBytes())
                      << " MB (search text " << mb(index->searchText().size())
                      << " MB), sources " << mb(index->sourceMemoryBytes()) << " MB");
    const auto commando = index->findPath("/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    REQUIRE(commando);
    CHECK(index->tune(*commando).title == "Commando");
    CHECK(index->lengthMs(index->tune(*commando), 1) == 235594u);
    CHECK(index->tune(*commando).hasStil);
    const auto musicians = index->findFolder("/MUSICIANS");
    REQUIRE(musicians);
    CHECK(index->folders()[*musicians].tuneEnd - index->folders()[*musicians].firstTune > 30000);

    // Warm start as the app does it: the service with the cache.
    {
        library::LibraryService service;
        library::LibrarySources serviceSources;
        serviceSources.hvscRoot = hvsc;
        serviceSources.cacheFile = cacheFile;
        start = Clock::now();
        service.setSources(serviceSources);
        REQUIRE(service.waitUntilIdle(std::chrono::seconds(60)));
        const double idleMs = msSince(start);
        const library::LibraryStatus status = service.status();
        REQUIRE(service.index());
        CHECK(service.index()->size() == index->size());
        CHECK(status.generation == 1);
        REQUIRE(status.lastScan);
        CHECK(status.lastScan->filesRead == 0);
        MESSAGE("warm start: first index after " << status.firstIndexSeconds * 1000.0
                                                 << " ms, idle after " << idleMs << " ms");
#ifdef NDEBUG
        // A warning, not a failure: other builds on the machine slow it down (a Linux
        // build in Docker at the same time did).
        WARN(status.firstIndexSeconds < 0.3);
#endif
    }

    // Searching, a keystroke at a time: each query in full, and narrowed as typed.
    const auto keystrokes = [&](const std::string& text, bool narrow) {
        library::IncrementalSearch incremental;
        double worst = 0.0;
        double worstAfterFirst = 0.0; // what narrowing can help with
        std::size_t hits = 0;
        std::string typed;
        for (const char c : text) {
            typed.push_back(c);
            // In full, the best of three, so other work on the machine doesn't count.
            double ms = 1e9;
            library::SearchResults results;
            for (int run = 0; run < (narrow ? 1 : 3); ++run) {
                const auto t = Clock::now();
                results = narrow ? incremental.run(index, {typed, {}})
                                 : library::search(index, {typed, {}});
                ms = std::min(ms, msSince(t));
            }
            worst = std::max(worst, ms);
            if (typed.size() > 1) {
                worstAfterFirst = std::max(worstAfterFirst, ms);
            }
            hits = results.hits.size();
        }
        const std::string how = narrow ? "narrowed" : "in full";
        MESSAGE("typing \"" << text << "\", " << how << ": worst key " << worst
                            << " ms, after the first " << worstAfterFirst << " ms; " << hits
                            << " hits at the end");
        return worst;
    };
    double worst = 0.0; // searching in full, the best of three per key
    for (const char* text : {"rob hubbard", "commando", "last ninja", "e", "1987", "galway"}) {
        worst = std::max(worst, keystrokes(text, false));
        keystrokes(text, true);
    }
    library::SearchFilters filters;
    filters.chips = 1u << static_cast<unsigned>(library::SidModel::Mos8580);
    filters.minYear = 1990;
    filters.maxYear = 1999;
    start = Clock::now();
    const auto filtered = library::search(index, {"", filters});
    const double filterMs = msSince(start);
    MESSAGE("filters only (8580, 1990-1999): " << filtered.hits.size() << " tunes in " << filterMs
                                               << " ms");
    worst = std::max(worst, filterMs);
    MESSAGE("worst keystroke over all queries: " << worst << " ms");

    // Sorting by a column, the worst case: every tune (a filter that passes them all).
    library::SearchFilters everything;
    everything.categories = 0x0F;
    const library::SearchResults all = library::search(index, {"", everything});
    for (const auto key : {library::SortKey::Title, library::SortKey::Author,
                           library::SortKey::Released, library::SortKey::Length,
                           library::SortKey::Chip}) {
        double best = 1e9;
        for (int run = 0; run < 3; ++run) {
            std::vector<library::SearchHit> hits = all.hits;
            start = Clock::now();
            library::sortHits(*index, hits, {key, run == 1});
            best = std::min(best, msSince(start));
        }
        MESSAGE("sorting " << all.hits.size() << " hits by column " << static_cast<int>(key)
                           << ": " << best << " ms");
        worst = std::max(worst, best);
    }
#ifdef NDEBUG
    WARN(worst < 16.0); // as the warm start above
#endif
    log::setStderrEcho(true);
}

} // namespace
} // namespace flipsid
