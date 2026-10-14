// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The browser's filter box (DESIGN §5 Browser): the tunes whose title, author, released or
// HVSC path contain every word of a text, so the folder tree can be narrowed to them.
// Unlike search.h it leaves out STIL and BUGlist text, which would make "hubbard" show
// every folder with a cover of a Hubbard tune, and it doesn't rank: the tree keeps its
// order. Words are split and folded as search.h does them (searchTerms()), so case,
// accents and "quoted phrases" work the same.
//
// A filter goes through every tune's names, about 6 MB for HVSC #85 (the hvsc test
// measures it), so the app runs it on TreeFilterWorker's thread. Typing more of a word
// only checks the last result's tunes.

#pragma once

#include <flipsid/library/library_index.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid::library {

struct TreeFilterResult {
    // The index the tune numbers are for.
    std::shared_ptr<const LibraryIndex> index;
    std::string text;
    std::vector<std::string> terms; // searchTerms(text)
    // The matching tunes in index order, which is the tree's order, so a folder's matches
    // are a range of it (countIn()).
    std::vector<std::uint32_t> tunes;
    bool cancelled = false; // stopped early; tunes is incomplete
    bool narrowed = false;  // only the previous result's tunes were checked
    double seconds = 0.0;

    // How many of the tunes [begin, end) match: a folder's own (firstTune, ownTuneEnd) or
    // all of its subtree's (firstTune, tuneEnd).
    std::uint32_t countIn(std::uint32_t begin, std::uint32_t end) const;
    bool contains(std::uint32_t tune) const { return countIn(tune, tune + 1) != 0; }
};

// Whether a tune's title, author, released or path has every term (folded, as
// searchTerms() gives them). No terms: true.
bool treeFilterMatches(const LibraryIndex& index, std::uint32_t tune,
                       const std::vector<std::string>& terms);

// Filters index by text. With previous (the last result, for the same index) and a text
// that only adds to its words, only its tunes are checked. An empty text matches nothing:
// the browser then shows the tree unfiltered. cancel, when set, stops it within a
// millisecond or so and marks the result cancelled.
TreeFilterResult filterTree(std::shared_ptr<const LibraryIndex> index, std::string_view text,
                            const TreeFilterResult* previous = nullptr,
                            const std::atomic<bool>* cancel = nullptr);

// Runs filterTree() on a thread of its own, so typing never waits for it. A newer text
// cancels an older one that's still running; onDone runs on the worker's thread after
// each finished result (e.g. to wake the UI) and must not call back into the worker. The
// thread starts with the first submit(). Call from one thread (the UI's).
class TreeFilterWorker {
public:
    explicit TreeFilterWorker(std::function<void()> onDone = {});
    ~TreeFilterWorker();
    TreeFilterWorker(const TreeFilterWorker&) = delete;
    TreeFilterWorker& operator=(const TreeFilterWorker&) = delete;

    void submit(std::shared_ptr<const LibraryIndex> index, std::string text);
    // The latest finished result, or null (none yet, or cleared).
    std::shared_ptr<const TreeFilterResult> result() const;
    // Forgets the result, and the index it was for, and cancels what's running.
    void clear();
    // Whether a submitted text hasn't finished yet.
    bool busy() const;

private:
    struct Job {
        std::shared_ptr<const LibraryIndex> index;
        std::string text;
    };
    void run();

    std::function<void()> onDone_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Job> pending_;
    bool running_ = false; // a job is being worked on
    bool stopping_ = false;
    // clear() asks the thread to let go of its last result, which holds an index (and its
    // sources, about 40 MB for HVSC) that the app may have replaced.
    bool forget_ = false;
    std::uint64_t submitted_ = 0; // jobs asked for, to drop results clear() overtook
    std::atomic<bool> cancel_{false};
    std::shared_ptr<const TreeFilterResult> result_;
    std::thread thread_;
};

} // namespace flipsid::library
