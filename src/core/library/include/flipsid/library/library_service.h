// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The library as the app uses it (DESIGN §3 core/library): it loads the index cache and
// the DOCUMENTS files, checks the collection for changes, rebuilds the index when they
// matter and saves the cache, all on threads of its own, and it answers searches on
// another. Every call returns at once; the UI reads snapshots.
//
//   LibraryService library([] { wake the UI's event loop });
//   library.setSources({hvsc, "", "", "", prefDir / "cache" / "library.index"});
//   ...each frame, or when woken:
//   auto index = library.index();        // null until the first one is built
//   LibraryStatus status = library.status();
//   library.search({"hubbard", {}});     // results come later: searchResults()
//
// Startup with a cache: the cache and the documents load in parallel and the first index
// is published from them (about 0.1 s for HVSC #85, hvsc test); only then is the
// collection checked, and a changed collection gets a new index and a new cache while the
// old index stays in use. Without a cache the first index waits for the full scan (a few
// seconds). With no collection the index comes from Songlengths.md5 alone, and with
// nothing it's empty (IndexMode).
//
// onChange runs on the service's threads whenever the status, the index or the search
// results change, so the UI can wake up and draw; it must not call back into the service
// and should return quickly. Nothing here may be used from the audio thread.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/search.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace flipsid::library {

// Where the library comes from (Settings' paths). Each may be empty.
struct LibrarySources {
    // The collection: HVSC's C64Music/ or any folder of tunes.
    std::filesystem::path hvscRoot;
    // Song lengths, STIL and BUGlist on their own; empty means the collection's
    // DOCUMENTS/Songlengths.md5, STIL.txt and BUGlist.txt, if it has them.
    std::filesystem::path songLengths;
    std::filesystem::path stil;
    std::filesystem::path bugList;
    // Where the index cache is kept; empty: none, so every start scans the collection.
    std::filesystem::path cacheFile;

    bool operator==(const LibrarySources&) const = default;
};

enum class LibraryActivity : std::uint8_t {
    Idle,
    Loading,  // the cache and the DOCUMENTS files
    Checking, // the collection's folders, for changes (ScanProgress)
    Reading,  // new and changed tune files
    Indexing, // building an index
    Saving,   // the cache
};

// "Idle", "Loading", ...
const char* describe(LibraryActivity activity);

struct LibraryStatus {
    LibraryActivity activity = LibraryActivity::Idle;
    // How many indexes have been published; the UI compares it to know it has a new one.
    std::uint64_t generation = 0;
    // While Checking or Reading.
    std::uint32_t foldersChecked = 0;
    std::uint32_t filesFound = 0;
    std::uint32_t filesToRead = 0;
    std::uint32_t filesRead = 0;
    // What couldn't be loaded, for the UI and the log, e.g. "STIL.txt: nothing at ...".
    // Each setSources() and refresh() starts a new list.
    std::vector<std::string> problems;
    // The last scan of the collection, and the time from setSources() to its first index.
    std::optional<ScanStats> lastScan;
    double firstIndexSeconds = 0.0;
};

class LibraryService {
public:
    explicit LibraryService(std::function<void()> onChange = {});
    // Cancels what's running and waits for it (a few milliseconds).
    ~LibraryService();
    LibraryService(const LibraryService&) = delete;
    LibraryService& operator=(const LibraryService&) = delete;

    // Starts over with these sources, cancelling what's running. The same sources again
    // do nothing.
    void setSources(LibrarySources sources);
    // Checks everything again: reloads the DOCUMENTS files that changed and compares
    // every file's size and time in the collection (not just the folders'), reading what
    // changed; rereadEverything reads every tune again.
    void refresh(bool rereadEverything = false);
    // Files the app deleted itself (Move to Trash): drops them from the catalog and builds
    // the index again, without checking the collection, which a refresh would (a stat of
    // every file, ~0.2 s for HVSC with the files in the OS cache, far more without).
    // Folders' times are taken afresh, so the next start doesn't list them again.
    void forget(std::vector<std::filesystem::path> files);

    std::shared_ptr<const LibraryIndex> index() const;
    LibraryStatus status() const;

    // Searches the current index on the search thread. A newer query cancels an older
    // one that's still running, and a new index re-runs the last query.
    void search(SearchQuery query);
    // The latest finished search, or null.
    std::shared_ptr<const SearchResults> searchResults() const;

    // Waits until nothing is loading, scanning or searching; false on timeout. For tests
    // and tools, not the UI.
    bool waitUntilIdle(std::chrono::milliseconds timeout) const;

private:
    struct Document {
        std::filesystem::path path;
        std::uint64_t size = 0;
        std::int64_t modified = 0;
    };

    void loaderMain();
    void searchMain();
    void load(const LibrarySources& sources, bool refresh, bool checkEveryFile,
              bool rereadEverything);
    void loadDocuments(const LibrarySources& sources, bool onlyChanged, bool& changed);
    void forgetFiles(const std::vector<std::filesystem::path>& files);
    void publish(std::shared_ptr<const LibraryIndex> index);
    void setActivity(LibraryActivity activity);
    void addProblem(std::string problem);
    bool loaderCancelled() const { return cancel_.load(std::memory_order_relaxed); }
    void notify();

    std::function<void()> onChange_;

    mutable std::mutex mutex_;
    mutable std::condition_variable idle_;
    bool stopping_ = false;

    // The loader thread: its queue...
    std::condition_variable loaderWake_;
    std::optional<LibrarySources> pendingSources_;
    std::optional<LibrarySources> requestedSources_;
    bool pendingRefresh_ = false;
    bool pendingReread_ = false;
    std::vector<std::filesystem::path> pendingForget_;
    bool loaderBusy_ = false;
    std::atomic<bool> cancel_{false};
    // ...and what it owns (only the loader thread touches these).
    LibrarySources sources_;
    std::shared_ptr<const Catalog> catalog_;
    std::shared_ptr<const SongLengths> songLengths_;
    std::shared_ptr<const StilDatabase> stil_;
    std::shared_ptr<const BugList> bugList_;
    Document songLengthsFile_;
    Document stilFile_;
    Document bugListFile_;
    std::chrono::steady_clock::time_point loadStart_;
    bool firstIndexTimed_ = false;

    // Shared with the UI, under mutex_.
    std::shared_ptr<const LibraryIndex> index_;
    LibraryStatus status_;
    std::unique_ptr<ScanProgress> progress_; // while scanning

    // The search thread.
    std::condition_variable searchWake_;
    std::optional<SearchQuery> pendingQuery_;
    std::optional<SearchQuery> lastQuery_;
    bool searchBusy_ = false;
    std::atomic<bool> searchCancel_{false};
    std::shared_ptr<const SearchResults> searchResults_;
    IncrementalSearch incremental_; // search thread only

    std::thread loader_;
    std::thread searcher_;
};

} // namespace flipsid::library
