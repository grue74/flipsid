// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Browser's tree and filter and the Tune info details over the local HVSC copy
// (optional: skipped without it): every folder opened at once, every tune's row and
// details made, and how long the filter takes per keystroke. Timings mean something only
// in a Release build on an idle machine; the 16 ms a keystroke target only warns.

#include "fixtures/hvsc_fixture.h"
#include "fixtures/skip.h"

#include <flipsid/library/buglist.h>
#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/stil.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/log/log.h>
#include <flipsid/ui/browser_tree.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/tune_details.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

namespace flipsid::ui {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

library::IndexSources documents(const fs::path& hvsc)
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

// Every tune's row and details, and every folder's: nothing throws, and what's there
// adds up.
void checkEveryTune(const library::LibraryIndex& index, const char* what)
{
    auto start = Clock::now();
    std::size_t withStil = 0;
    std::size_t withBugs = 0;
    std::size_t withoutLengths = 0;
    for (std::uint32_t t = 0; t < index.size(); ++t) {
        const TuneRowText row = tuneRowText(index, index.tune(t));
        CHECK_FALSE(row.name.empty());
        const TuneDetails details = tuneDetails(index, t, 180'000);
        CHECK_FALSE(details.empty);
        CHECK(details.lengths.size() >= 1);
        withStil += details.stil.empty() ? 0 : 1;
        withBugs += details.bugs.empty() ? 0 : 1;
        withoutLengths += details.lengthsNote.starts_with("From") ? 0 : 1;
    }
    const double tunesMs = msSince(start);
    start = Clock::now();
    for (std::uint32_t f = 0; f < index.folders().size(); ++f) {
        CHECK_FALSE(folderDetails(index, f).empty);
    }
    MESSAGE(std::string(what) << ": rows and details of " << index.size() << " tunes in " << tunesMs
                 << " ms (" << tunesMs * 1000.0 / static_cast<double>(index.size())
                 << " us each), " << withStil << " with STIL, " << withBugs << " with bugs, "
                 << withoutLengths << " without all their lengths; " << index.folders().size()
                 << " folders in " << msSince(start) << " ms");
}

TEST_CASE("browser and tune info over HVSC" * doctest::test_suite("hvsc"))
{
    std::string whyNot;
    const fs::path hvsc = test::findHvsc(whyNot);
    if (hvsc.empty()) {
        MESSAGE("HVSC not found (" << whyNot << "), skipping");
        test::markSkipped();
        return;
    }
    log::setStderrEcho(false);

    // Songlengths.md5 alone: HVSC's whole tree, without the files.
    const library::IndexSources docs = documents(hvsc);
    REQUIRE(docs.songLengths);
    const auto lengthsOnly = library::LibraryIndex::build(docs);
    REQUIRE(lengthsOnly);
    CHECK(lengthsOnly->mode() == library::IndexMode::SongLengthsOnly);
    checkEveryTune(*lengthsOnly, "Songlengths.md5 only");

    // A subtune's STIL name, for the playlist and Liked Songs.
    if (const auto tune = lengthsOnly->findPath("/GAMES/A-F/Attack_of_the_PETSCII_Robots.sid")) {
        const library::LibraryTune& t = lengthsOnly->tune(*tune);
        CHECK(subtuneLabel(lengthsOnly.get(), t.md5, t.path, 1) == "#1 Metal Heads");
        CHECK(subtuneLabel(lengthsOnly.get(), t.md5, t.path, 3) == "#3 Rushin' In");
    }
    // A cover: the artist after the title, its brackets only in full (#376).
    if (const auto tune = lengthsOnly->findPath("/MUSICIANS/B/Brandt_Georg/Tom_and_Jerry.sid")) {
        const library::LibraryTune& t = lengthsOnly->tune(*tune);
        const SubtuneLabel label = subtuneLabelOf(lengthsOnly.get(), t.md5, t.path, 3);
        CHECK(label.text == "#3 Overture");
        CHECK(label.by == "by Gioacchino Antonio Rossini");
        CHECK(label.full == "#3 Overture [from The Barber of Seville] by Gioacchino Antonio Rossini");
        CHECK(label.cover);
        CHECK(!subtuneLabelOf(lengthsOnly.get(), t.md5, t.path, 1).cover);
        CHECK(coverCount(*lengthsOnly, t) == 2);
        // No AUTHOR of its own: the header's.
        CHECK(subtuneAuthor(lengthsOnly.get(), t.md5, t.path, 3).empty());
        CHECK(authorOf(lengthsOnly.get(), t.md5, t.path, 3, "Georg Brandt") == "Georg Brandt");
    }
    // A subtune by another composer than the file's: STIL's AUTHOR, for the playlist's
    // Author column and the display.
    if (const auto tune = lengthsOnly->findPath("/MUSICIANS/O/Ouwehand_Reyn/Last_Ninja_Remix.sid")) {
        const library::LibraryTune& t = lengthsOnly->tune(*tune);
        CHECK(authorOf(lengthsOnly.get(), t.md5, t.path, 1, "Reyn Ouwehand") == "Anthony Lees");
        CHECK(authorOf(lengthsOnly.get(), t.md5, t.path, 2, "Reyn Ouwehand") == "Reyn Ouwehand");
        CHECK(subtuneAuthor(lengthsOnly.get(), t.md5, t.path, 0).empty());
    }

    library::IndexSources sources = docs;
    sources.catalog = library::scanCollection(hvsc, nullptr).catalog;
    if (sources.catalog == nullptr || sources.catalog->files.empty()) {
        MESSAGE("HVSC has no tunes (only Songlengths.md5?); the rest is skipped");
        return;
    }
    const auto index = library::LibraryIndex::build(sources);
    REQUIRE(index);
    checkEveryTune(*index, "collection");
    if (const auto tune = index->findPath("/GAMES/A-F/Attack_of_the_PETSCII_Robots.sid")) {
        const library::LibraryTune& t = index->tune(*tune);
        CHECK(t.hasStil);
        CHECK(subtuneLabel(index.get(), t.md5, t.path, 1) == "#1 Metal Heads");
        MESSAGE("md5 " << t.md5.hex() << " copies " << index->findMd5(t.md5).size());
        CHECK(subtuneLabel(index.get(), *library::Md5::fromHex("cfa8a19d1a45dd22f639c60f89332442"),
                           "/GAMES/A-F/Attack_of_the_PETSCII_Robots.sid", 1) == "#1 Metal Heads");
    }

    // Every folder open: a row for each tune and each folder but the root.
    BrowserTree tree;
    tree.setIndex(index);
    auto start = Clock::now();
    const library::LibraryFolder& root = index->folders()[0];
    CHECK(tree.rows().size() == index->childFolders(0).size() + (root.ownTuneEnd - root.firstTune));
    const double closedMs = msSince(start);
    for (std::uint32_t f = 1; f < index->folders().size(); ++f) {
        tree.setOpen(f, true);
    }
    start = Clock::now();
    CHECK(tree.rows().size() == index->size() + index->folders().size() - 1);
    const double openMs = msSince(start);
    MESSAGE("browser rows: top folders in " << closedMs << " ms, all " << tree.rows().size()
                                           << " rows in " << openMs << " ms");
    // HVSC's three folders come first.
    const auto folderName = [&](std::size_t row) {
        return std::string(index->folders()[tree.rows()[row].item].name);
    };
    tree.setIndex(nullptr);
    tree.setIndex(index);
    REQUIRE(tree.rows().size() >= 3);
    CHECK(folderName(0) == "MUSICIANS");
    CHECK(folderName(1) == "GAMES");
    CHECK(folderName(2) == "DEMOS");

    // The filter, a keystroke at a time.
    std::shared_ptr<const library::TreeFilterResult> last;
    double worstMs = 0.0;
    std::string typed;
    std::string timings;
    for (const char c : std::string("hubbard")) {
        typed += c;
        start = Clock::now();
        auto result = std::make_shared<const library::TreeFilterResult>(
            library::filterTree(index, typed, last.get()));
        const double ms = msSince(start);
        worstMs = std::max(worstMs, ms);
        timings += " " + typed + " " + std::to_string(ms) + " ms (" +
                   std::to_string(result->tunes.size()) + (result->narrowed ? ", narrowed)" : ")");
        last = std::move(result);
    }
    MESSAGE("filter keystrokes:" << timings);
    CHECK(last->tunes.size() > 100); // Rob Hubbard's folder at least
    const auto rob = index->findFolder("/MUSICIANS/H/Hubbard_Rob/");
    REQUIRE(rob);
    const library::LibraryFolder& folder = index->folders()[*rob];
    CHECK(last->countIn(folder.firstTune, folder.tuneEnd) == folder.tuneEnd - folder.firstTune);
    for (const char* text : {"a", "e", "the"}) {
        start = Clock::now();
        const library::TreeFilterResult result = library::filterTree(index, text);
        const double ms = msSince(start);
        worstMs = std::max(worstMs, ms);
        MESSAGE("filter \"" << std::string(text) << "\": " << result.tunes.size() << " tunes in " << ms << " ms");
    }
    if (worstMs > 16.0) {
        MESSAGE("WARNING: a filter keystroke took " << worstMs
                << " ms, over the 16 ms target (a Debug build, or a busy machine?)");
    }
}

} // namespace
} // namespace flipsid::ui
