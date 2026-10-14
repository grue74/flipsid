// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/library's tree filter (the browser's filter box) on a small hand-made collection:
// which names it looks at, words and folding as search.h has them, narrowing while
// typing, cancelling, and the worker thread.

#include "fixtures/fake_library.h"

#include <flipsid/common/timed_wait.h>
#include <flipsid/library/search.h>
#include <flipsid/library/tree_filter.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using library::LibraryIndex;
using library::TreeFilterResult;
using test::FakeCollection;

std::vector<std::string> paths(const TreeFilterResult& result)
{
    std::vector<std::string> out;
    for (const std::uint32_t tune : result.tunes) {
        out.emplace_back(result.index->tune(tune).path);
    }
    return out;
}

// The default tunes plus one whose STIL mentions Hubbard although its names don't.
std::vector<test::TuneSpec> tunesWithCover()
{
    std::vector<test::TuneSpec> tunes = test::defaultTunes();
    test::TuneSpec cover;
    cover.path = "MUSICIANS/B/Blues_Muz/Remix.sid";
    cover.title = "Remix";
    cover.author = "Blues Muz";
    cover.released = "2020 Blues Muz";
    cover.stil = "COMMENT: A cover of Rob Hubbard's Commando.\n";
    cover.dataByte = 7;
    tunes.push_back(cover);
    return tunes;
}

TEST_CASE("tree filter: names only, every word, folded")
{
    const FakeCollection collection(tunesWithCover());
    const auto index = test::buildFakeIndex(collection);

    // Author and path, not the cover's STIL comment (search() finds that one too).
    CHECK(paths(library::filterTree(index, "hubbard")) ==
          std::vector<std::string>{"/MUSICIANS/H/Hubbard_Rob/Commando.sid",
                                   "/MUSICIANS/H/Hubbard_Rob/Delta.sid"});
    CHECK(library::search(index, {"hubbard", {}}).hits.size() == 3);

    // A folder name finds everything in it; a file name, a title and released too.
    CHECK(paths(library::filterTree(index, "galway_martin")) ==
          std::vector<std::string>{"/MUSICIANS/G/Galway_Martin/Wizball.sid"});
    CHECK(paths(library::filterTree(index, "Filter Copy")).size() == 1);
    CHECK(paths(library::filterTree(index, "thalamus")) ==
          std::vector<std::string>{"/MUSICIANS/H/Hubbard_Rob/Delta.sid"});

    // Every word, anywhere in the names, in any order; case and accents don't matter.
    CHECK(paths(library::filterTree(index, "1987 ROB")) ==
          std::vector<std::string>{"/MUSICIANS/H/Hubbard_Rob/Delta.sid"});
    CHECK(paths(library::filterTree(index, "mork")) ==
          std::vector<std::string>{"/DEMOS/0-9/2SID_Demo.sid"});
    CHECK(library::filterTree(index, "\"rob hubbard\"").tunes.size() == 2);
    CHECK(library::filterTree(index, "\"hubbard rob\"").tunes.empty());
    // A word doesn't reach from one field into the next.
    CHECK(library::filterTree(index, "commandorob").tunes.empty());

    // Nothing typed: nothing matches (the browser shows the whole tree instead).
    const TreeFilterResult none = library::filterTree(index, "   ");
    CHECK(none.terms.empty());
    CHECK(none.tunes.empty());
    CHECK(library::filterTree(nullptr, "rob").tunes.empty());
}

TEST_CASE("tree filter: tunes in index order, counted by range")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    const TreeFilterResult result = library::filterTree(index, "a"); // most tunes
    REQUIRE(result.tunes.size() >= 4);
    CHECK(std::is_sorted(result.tunes.begin(), result.tunes.end()));

    const library::LibraryFolder& musicians = index->folders()[test::folderAt(*index, "/MUSICIANS/")];
    const TreeFilterResult rob = library::filterTree(index, "rob");
    CHECK(rob.countIn(musicians.firstTune, musicians.tuneEnd) == 2);
    CHECK(rob.countIn(0, static_cast<std::uint32_t>(index->size())) == 2);
    CHECK(rob.contains(test::tuneAt(*index, "/MUSICIANS/H/Hubbard_Rob/Delta.sid")));
    CHECK_FALSE(rob.contains(test::tuneAt(*index, "/MUSICIANS/G/Galway_Martin/Wizball.sid")));
    CHECK(rob.countIn(5, 5) == 0);
}

TEST_CASE("tree filter: typing more narrows the last result")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);

    const TreeFilterResult h = library::filterTree(index, "h");
    CHECK_FALSE(h.narrowed);
    const TreeFilterResult hub = library::filterTree(index, "hub", &h);
    CHECK(hub.narrowed);
    CHECK(hub.tunes == library::filterTree(index, "hub").tunes);
    // A word added narrows too.
    const TreeFilterResult delta = library::filterTree(index, "hub delta", &hub);
    CHECK(delta.narrowed);
    CHECK(paths(delta) == std::vector<std::string>{"/MUSICIANS/H/Hubbard_Rob/Delta.sid"});
    // Another word, or deleting, searches everything again.
    const TreeFilterResult galway = library::filterTree(index, "galway", &hub);
    CHECK_FALSE(galway.narrowed);
    CHECK(galway.tunes.size() == 1);
    const TreeFilterResult shorter = library::filterTree(index, "hu", &hub);
    CHECK_FALSE(shorter.narrowed);
    CHECK(shorter.tunes.size() >= hub.tunes.size());
    // Another index: never narrowed.
    const auto other = test::buildFakeIndex(collection);
    CHECK_FALSE(library::filterTree(other, "hubb", &hub).narrowed);
}

TEST_CASE("tree filter: a cancelled filter says so")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);
    std::atomic<bool> cancel{true};
    const TreeFilterResult result = library::filterTree(index, "rob", nullptr, &cancel);
    CHECK(result.cancelled);
    CHECK(result.tunes.empty());
}

TEST_CASE("tree filter: the worker runs the latest text and wakes its owner")
{
    const FakeCollection collection;
    const auto index = test::buildFakeIndex(collection);

    std::mutex mutex;
    std::condition_variable done;
    int wakes = 0;
    library::TreeFilterWorker worker([&] {
        std::lock_guard lock(mutex);
        ++wakes;
        done.notify_all();
    });
    CHECK(worker.result() == nullptr);
    CHECK_FALSE(worker.busy());

    worker.submit(index, "r");
    worker.submit(index, "ro");
    worker.submit(index, "rob");
    const auto finished = [&] {
        const auto result = worker.result();
        return result != nullptr && result->text == "rob" && !worker.busy();
    };
    {
        std::unique_lock lock(mutex);
        REQUIRE(waitFor(done, lock, std::chrono::seconds(10), [&] {
            lock.unlock();
            const bool ok = finished();
            lock.lock();
            return ok;
        }));
    }
    CHECK(worker.result()->tunes.size() == 2);
    CHECK(wakes >= 1);

    worker.clear();
    CHECK(worker.result() == nullptr);
}

} // namespace
TEST_CASE("tree filter: the worker lets go of an index once cleared")
{
    const FakeCollection collection;
    auto index = test::buildFakeIndex(collection);
    const std::weak_ptr<const library::LibraryIndex> watch = index;
    std::mutex mutex;
    std::condition_variable done;
    library::TreeFilterWorker worker([&] {
        std::lock_guard lock(mutex);
        done.notify_all();
    });
    worker.submit(index, "rob");
    {
        std::unique_lock lock(mutex);
        REQUIRE(waitFor(done, lock, std::chrono::seconds(10), [&] {
            lock.unlock();
            const bool finished = worker.result() != nullptr && !worker.busy();
            lock.lock();
            return finished;
        }));
    }

    // The app has replaced the index (a rescan) and the filter box is empty: nothing may
    // keep the old one, with its sources, alive.
    worker.clear();
    index.reset();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!watch.expired() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(watch.expired());
}

} // namespace flipsid
