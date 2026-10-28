// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/library_service.h>

#include <flipsid/common/file_io.h>
#include <flipsid/common/timed_wait.h>
#include <flipsid/log/log.h>

#include <algorithm>
#include <exception>
#include <future>
#include <system_error>
#include <utility>

namespace flipsid::library {
namespace {

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

double megabytes(std::size_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

std::string utf8(const fs::path& path)
{
    try {
        return fileio::utf8FromPath(path);
    } catch (const std::exception&) {
        // Not path.string(): with MSVC that's the ANSI code page, which can throw too.
        return "(a path that isn't valid Unicode)";
    }
}

// "MUSICIANS/X", "MUSICIANS/X and 2 more", for a problem about scanned folders.
std::string someFolders(const std::vector<std::string>& named, std::uint32_t count,
                        const std::string& root)
{
    std::string out;
    for (std::size_t i = 0; i < named.size() && i < 3; ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += named[i].empty() ? root : named[i];
    }
    const std::uint32_t shown = static_cast<std::uint32_t>(std::min<std::size_t>(named.size(), 3));
    if (count > shown) {
        out += " and " + std::to_string(count - shown) + " more";
    }
    return out;
}

// Where a DOCUMENTS file comes from: its own setting, else the collection's copy.
fs::path documentPath(const fs::path& own, const fs::path& hvscRoot, const char* name)
{
    if (!own.empty()) {
        return own;
    }
    if (hvscRoot.empty()) {
        return {};
    }
    return hvscRoot / "DOCUMENTS" / name;
}

template <typename T>
struct Loaded {
    std::shared_ptr<const T> value;
    std::string error;
    double seconds = 0.0;
};

} // namespace

const char* describe(LibraryActivity activity)
{
    switch (activity) {
    case LibraryActivity::Idle:
        return "Idle";
    case LibraryActivity::Loading:
        return "Loading";
    case LibraryActivity::Checking:
        return "Checking";
    case LibraryActivity::Reading:
        return "Reading";
    case LibraryActivity::Indexing:
        return "Indexing";
    case LibraryActivity::Saving:
        return "Saving";
    }
    return "?";
}

LibraryService::LibraryService(std::function<void()> onChange) : onChange_(std::move(onChange))
{
    loader_ = std::thread([this] { loaderMain(); });
    searcher_ = std::thread([this] { searchMain(); });
}

LibraryService::~LibraryService()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        cancel_ = true;
        searchCancel_ = true;
    }
    loaderWake_.notify_all();
    searchWake_.notify_all();
    loader_.join();
    searcher_.join();
}

void LibraryService::setSources(LibrarySources sources)
{
    {
        std::lock_guard lock(mutex_);
        if (requestedSources_ == sources) {
            return;
        }
        requestedSources_ = sources;
        pendingSources_ = std::move(sources);
        cancel_ = true;
    }
    loaderWake_.notify_one();
}

void LibraryService::refresh(bool rereadEverything)
{
    {
        std::lock_guard lock(mutex_);
        pendingRefresh_ = true;
        pendingReread_ = pendingReread_ || rereadEverything;
    }
    loaderWake_.notify_one();
}

void LibraryService::forget(std::vector<std::filesystem::path> files)
{
    if (files.empty()) {
        return;
    }
    {
        std::lock_guard lock(mutex_);
        pendingForget_.insert(pendingForget_.end(), std::make_move_iterator(files.begin()),
                              std::make_move_iterator(files.end()));
    }
    loaderWake_.notify_one();
}

std::shared_ptr<const LibraryIndex> LibraryService::index() const
{
    std::lock_guard lock(mutex_);
    return index_;
}

LibraryStatus LibraryService::status() const
{
    std::lock_guard lock(mutex_);
    LibraryStatus status = status_;
    if (progress_ != nullptr) {
        status.foldersChecked = progress_->foldersChecked.load(std::memory_order_relaxed);
        status.filesFound = progress_->filesFound.load(std::memory_order_relaxed);
        status.filesToRead = progress_->filesToRead.load(std::memory_order_relaxed);
        status.filesRead = progress_->filesRead.load(std::memory_order_relaxed);
        if (status.activity == LibraryActivity::Checking &&
            progress_->reading.load(std::memory_order_relaxed)) {
            status.activity = LibraryActivity::Reading;
        }
    }
    return status;
}

void LibraryService::search(SearchQuery query)
{
    {
        std::lock_guard lock(mutex_);
        lastQuery_ = query;
        pendingQuery_ = std::move(query);
        searchCancel_ = true;
    }
    searchWake_.notify_one();
}

std::shared_ptr<const SearchResults> LibraryService::searchResults() const
{
    std::lock_guard lock(mutex_);
    return searchResults_;
}

bool LibraryService::waitUntilIdle(std::chrono::milliseconds timeout) const
{
    std::unique_lock lock(mutex_);
    return waitFor(idle_, lock, timeout, [this] {
        return !loaderBusy_ && !pendingSources_ && !pendingRefresh_ && pendingForget_.empty() &&
               !searchBusy_ && !pendingQuery_;
    });
}

void LibraryService::notify()
{
    if (onChange_) {
        onChange_();
    }
}

void LibraryService::setActivity(LibraryActivity activity)
{
    {
        std::lock_guard lock(mutex_);
        status_.activity = activity;
    }
    notify();
}

void LibraryService::addProblem(std::string problem)
{
    logWarn("library: " + problem);
    std::lock_guard lock(mutex_);
    status_.problems.push_back(std::move(problem));
}

void LibraryService::loaderMain()
{
    for (;;) {
        std::unique_lock lock(mutex_);
        loaderWake_.wait(lock, [this] {
            return stopping_ || pendingSources_ || pendingRefresh_ || !pendingForget_.empty();
        });
        if (stopping_) {
            return;
        }
        const bool full = pendingSources_.has_value();
        const LibrarySources sources = full ? *pendingSources_ : sources_;
        const bool deep = pendingRefresh_;
        const bool reread = pendingReread_;
        // A load or refresh scans, which finds them gone anyway.
        const std::vector<fs::path> forget = std::exchange(pendingForget_, {});
        const bool justForget = !full && !deep && !forget.empty();
        pendingSources_.reset();
        pendingRefresh_ = false;
        pendingReread_ = false;
        cancel_ = false;
        loaderBusy_ = true;
        // Each load finds its problems anew; forgetting files keeps them.
        if (!justForget) {
            status_.problems.clear();
        }
        if (full) {
            status_.lastScan.reset();
        }
        lock.unlock();

        try {
            if (full) {
                sources_ = sources;
                catalog_ = nullptr;
                songLengths_ = nullptr;
                stil_ = nullptr;
                bugList_ = nullptr;
                songLengthsFile_ = {};
                stilFile_ = {};
                bugListFile_ = {};
                loadStart_ = Clock::now();
                firstIndexTimed_ = false;
            }
            if (justForget) {
                forgetFiles(forget);
            } else {
                load(sources, !full, deep, reread);
            }
        } catch (const std::exception& e) {
            // Out of memory, in practice; the index stays as it was.
            addProblem(std::string("loading failed: ") + e.what());
        }

        lock.lock();
        loaderBusy_ = false;
        status_.activity = LibraryActivity::Idle;
        progress_.reset();
        lock.unlock();
        idle_.notify_all();
        notify();
    }
}

void LibraryService::load(const LibrarySources& sources, bool refresh, bool checkEveryFile,
                          bool rereadEverything)
{
    setActivity(LibraryActivity::Loading);
    const bool haveCollection = !sources.hvscRoot.empty();

    // The cache and the documents load at the same time.
    std::string cacheError; // before cacheLoad, whose destructor waits for the load
    double cacheSeconds = 0.0;
    std::future<std::optional<Catalog>> cacheLoad;
    if (!refresh && haveCollection && !sources.cacheFile.empty()) {
        cacheLoad = std::async(std::launch::async, [&] {
            const auto start = Clock::now();
            auto catalog = loadCatalog(sources.cacheFile, cacheError);
            cacheSeconds = secondsSince(start);
            return catalog;
        });
    }
    bool documentsChanged = false;
    loadDocuments(sources, refresh, documentsChanged);
    // A first load builds its index from the documents anyway; only a refresh's changes
    // need a new one.
    documentsChanged = documentsChanged && refresh;
    if (cacheLoad.valid()) {
        std::optional<Catalog> cached = cacheLoad.get();
        const std::string root = utf8(normalCollectionRoot(sources.hvscRoot));
        if (cached && cached->root == root) {
            catalog_ = std::make_shared<const Catalog>(std::move(*cached));
            logInfo("library: loaded the index cache in %.0f ms: %zu tunes, %.1f MB",
                    cacheSeconds * 1000.0, catalog_->tuneCount(),
                    megabytes(catalog_->memoryBytes()));
        } else if (cached) {
            logInfo("library: the index cache is for %s, not %s", cached->root.c_str(),
                    root.c_str());
        } else {
            std::error_code ec;
            if (fs::exists(sources.cacheFile, ec)) {
                logWarn("library: can't use the index cache %s: %s",
                        utf8(sources.cacheFile).c_str(), cacheError.c_str());
            }
        }
    }
    if (loaderCancelled()) {
        return;
    }

    const auto buildAndPublish = [&]() -> bool {
        setActivity(LibraryActivity::Indexing);
        auto index = LibraryIndex::build({catalog_, songLengths_, stil_, bugList_}, &cancel_);
        if (index == nullptr || loaderCancelled()) {
            return false;
        }
        publish(std::move(index));
        return true;
    };

    // Without a collection, or with a cached one, there's an index to show right away. A
    // refresh has one already, unless the first load failed.
    bool published = refresh && index() != nullptr;
    if (!refresh && (!haveCollection || catalog_ != nullptr)) {
        if (!buildAndPublish()) {
            return;
        }
        published = true;
    }
    if (!haveCollection) {
        if (documentsChanged) {
            buildAndPublish();
        }
        return;
    }

    setActivity(LibraryActivity::Checking);
    ScanProgress* progress = nullptr;
    {
        std::lock_guard lock(mutex_);
        progress_ = std::make_unique<ScanProgress>();
        progress = progress_.get();
    }
    ScanOptions options;
    options.checkEveryFile = checkEveryFile;
    options.rereadEverything = rereadEverything;
    const ScanResult scan = scanCollection(sources.hvscRoot, catalog_, options, progress, &cancel_);
    {
        std::lock_guard lock(mutex_);
        if (scan.catalog != nullptr) {
            status_.lastScan = scan.stats;
        }
    }
    if (scan.cancelled || loaderCancelled()) {
        return;
    }
    if (scan.catalog == nullptr) {
        addProblem(scan.error);
        // The documents still make an index (Songlengths.md5 alone), or a cached one does.
        if (!published || documentsChanged) {
            buildAndPublish();
        }
        return;
    }
    const ScanStats& stats = scan.stats;
    logInfo("library: scanned %s in %.2f s (folders %.2f s, reading %.2f s): %u folders "
            "(%u listed), %u files, %u read (%.1f MB), %u tunes, %u not tunes, %u unreadable",
            utf8(sources.hvscRoot).c_str(), stats.seconds, stats.listSeconds, stats.readSeconds,
            stats.folders, stats.foldersListed, stats.files, stats.filesRead,
            megabytes(static_cast<std::size_t>(stats.bytesRead)), stats.tunes, stats.notTunes,
            stats.unreadable);
    const std::string rootName = utf8(sources.hvscRoot);
    if (stats.unreadable > 0) {
        addProblem(std::to_string(stats.unreadable) + " tune files couldn't be read");
    }
    if (stats.unreadableFolders > 0) {
        addProblem("couldn't read " +
                   someFolders(scan.unreadableFolders, stats.unreadableFolders, rootName) +
                   "; what was in them is from an earlier scan");
    }
    if (stats.skippedFolders > 0) {
        addProblem("left out " + someFolders(scan.skippedFolders, stats.skippedFolders, rootName) +
                   ": a folder link back to a folder above it, or too deep");
    }
    // A collection that had tunes and now has none is more likely a drive that isn't
    // mounted, or an empty folder left where it was, than one the user emptied. Keep the
    // last index and cache; a Refresh takes the empty one.
    if (!checkEveryFile && catalog_ != nullptr && catalog_->tuneCount() > 0 &&
        scan.catalog->files.empty()) {
        addProblem(rootName + " looks empty (not mounted?); the library is from the last scan. "
                              "Refresh to take it as it is.");
        if (!published || documentsChanged) {
            buildAndPublish();
        }
        return;
    }

    const bool changed = scan.changed;
    if (changed) {
        catalog_ = scan.catalog;
    }
    if (!published || scan.contentChanged || documentsChanged) {
        if (!buildAndPublish()) {
            return;
        }
    }
    if (changed && !sources.cacheFile.empty()) {
        setActivity(LibraryActivity::Saving);
        const auto start = Clock::now();
        std::string error;
        if (saveCatalog(sources.cacheFile, *catalog_, error)) {
            logInfo("library: saved the index cache in %.0f ms", secondsSince(start) * 1000.0);
        } else {
            addProblem("can't save the index cache: " + error);
        }
    }
}

void LibraryService::forgetFiles(const std::vector<fs::path>& files)
{
    if (catalog_ == nullptr || sources_.hvscRoot.empty()) {
        return;
    }
    const auto start = Clock::now();
    // The index made the files' paths from the catalog's root, so they're under it as it is.
    const fs::path root = fileio::pathFromUtf8(catalog_->root);
    std::vector<std::string> paths;
    for (const fs::path& file : files) {
        const fs::path relative = file.lexically_normal().lexically_relative(root);
        if (relative.empty() || *relative.begin() == "..") {
            continue; // not in the collection
        }
        const std::u8string path = relative.generic_u8string(); // '/' on Windows too
        paths.push_back("/" + std::string(path.begin(), path.end()));
    }
    std::size_t removed = 0;
    Catalog catalog = withoutFiles(*catalog_, paths, removed);
    if (removed == 0) {
        return;
    }
    // Their folders' new times, so the next start's check doesn't list them again.
    for (const std::string& path : paths) {
        const std::size_t slash = path.rfind('/');
        const std::string_view folder = std::string_view(path).substr(1, slash > 0 ? slash - 1 : 0); // "" the root
        for (CatalogFolder& f : catalog.folders) {
            if (catalog.view(f.path) == folder) {
                std::uint64_t size = 0;
                std::int64_t modified = 0;
                if (fileStamp(root / fileio::pathFromUtf8(folder), size, modified)) {
                    f.modified = modified;
                }
                break;
            }
        }
    }
    catalog_ = std::make_shared<const Catalog>(std::move(catalog));
    setActivity(LibraryActivity::Indexing);
    auto index = LibraryIndex::build({catalog_, songLengths_, stil_, bugList_}, &cancel_);
    if (index == nullptr || loaderCancelled()) {
        return;
    }
    publish(std::move(index));
    logInfo("library: dropped %zu deleted files from the index in %.0f ms", removed,
            secondsSince(start) * 1000.0);
    if (!sources_.cacheFile.empty()) {
        setActivity(LibraryActivity::Saving);
        std::string error;
        if (!saveCatalog(sources_.cacheFile, *catalog_, error)) {
            addProblem("can't save the index cache: " + error);
        }
    }
}

void LibraryService::loadDocuments(const LibrarySources& sources, bool onlyChanged, bool& changed)
{
    // Each file: whether it's set, whether it's the one already loaded, and loading it.
    struct Plan {
        const char* name = nullptr;
        fs::path path;
        bool explicitlySet = false;
        Document* loaded = nullptr;
        bool load = false;
        bool drop = false;
        Document next;
    };
    const auto plan = [&](const char* name, const fs::path& own, Document* loaded) {
        Plan out;
        out.name = name;
        out.path = documentPath(own, sources.hvscRoot, name);
        out.explicitlySet = !own.empty();
        out.loaded = loaded;
        return out;
    };
    Plan plans[] = {
        plan("Songlengths.md5", sources.songLengths, &songLengthsFile_),
        plan("STIL.txt", sources.stil, &stilFile_),
        plan("BUGlist.txt", sources.bugList, &bugListFile_),
    };
    for (Plan& p : plans) {
        p.next.path = p.path;
        const bool exists = !p.path.empty() && fileStamp(p.path, p.next.size, p.next.modified);
        if (!exists) {
            if (p.explicitlySet) {
                addProblem(std::string(p.name) + ": nothing at " + utf8(p.path));
            }
            p.drop = !p.loaded->path.empty();
            continue;
        }
        const Document& now = *p.loaded;
        p.load = !onlyChanged || now.path != p.next.path || now.size != p.next.size ||
                 now.modified != p.next.modified;
    }

    std::future<Loaded<SongLengths>> songLengths;
    std::future<Loaded<StilDatabase>> stil;
    std::future<Loaded<BugList>> bugList;
    if (plans[0].load) {
        songLengths = std::async(std::launch::async, [path = plans[0].path] {
            Loaded<SongLengths> out;
            SongLengthsLoad load = loadSongLengths(path);
            out.value = std::move(load.database);
            out.error = std::move(load.error);
            out.seconds = load.seconds;
            return out;
        });
    }
    if (plans[1].load) {
        stil = std::async(std::launch::async, [path = plans[1].path] {
            const auto start = Clock::now();
            Loaded<StilDatabase> out;
            if (auto db = StilDatabase::load(path, out.error)) {
                out.value = std::make_shared<const StilDatabase>(std::move(*db));
            }
            out.seconds = secondsSince(start);
            return out;
        });
    }
    if (plans[2].load) {
        bugList = std::async(std::launch::async, [path = plans[2].path] {
            const auto start = Clock::now();
            Loaded<BugList> out;
            if (auto db = BugList::load(path, out.error)) {
                out.value = std::make_shared<const BugList>(std::move(*db));
            }
            out.seconds = secondsSince(start);
            return out;
        });
    }

    const auto take = [&](auto& future, auto& target, Plan& p) {
        if (p.drop) {
            target = nullptr;
            *p.loaded = {};
            changed = true;
        }
        if (!future.valid()) {
            return;
        }
        auto result = future.get();
        changed = true;
        if (result.value == nullptr) {
            addProblem(std::string(p.name) + ": " + result.error);
            target = nullptr;
            *p.loaded = {};
            return;
        }
        logInfo("library: loaded %s in %.0f ms, %.1f MB", utf8(p.path).c_str(),
                result.seconds * 1000.0, megabytes(result.value->memoryBytes()));
        target = std::move(result.value);
        *p.loaded = p.next;
    };
    take(songLengths, songLengths_, plans[0]);
    take(stil, stil_, plans[1]);
    take(bugList, bugList_, plans[2]);
}

void LibraryService::publish(std::shared_ptr<const LibraryIndex> index)
{
    logInfo("library: index of %zu tunes in %zu folders (%s) built in %.0f ms, %.1f MB (sources "
            "%.1f MB)",
            index->size(), index->folders().size(),
            index->mode() == IndexMode::Collection        ? "collection"
            : index->mode() == IndexMode::SongLengthsOnly ? "Songlengths.md5 only"
                                                          : "empty",
            index->buildSeconds() * 1000.0, megabytes(index->memoryBytes()),
            megabytes(index->sourceMemoryBytes()));
    {
        std::lock_guard lock(mutex_);
        index_ = std::move(index);
        ++status_.generation;
        if (!firstIndexTimed_) {
            firstIndexTimed_ = true;
            status_.firstIndexSeconds = secondsSince(loadStart_);
        }
        // The last results are for the old index; search the new one.
        if (lastQuery_ && !pendingQuery_) {
            pendingQuery_ = lastQuery_;
            searchCancel_ = true;
        }
    }
    searchWake_.notify_one();
    notify();
}

void LibraryService::searchMain()
{
    for (;;) {
        std::unique_lock lock(mutex_);
        searchWake_.wait(lock, [this] { return stopping_ || pendingQuery_.has_value(); });
        if (stopping_) {
            return;
        }
        const SearchQuery query = std::move(*pendingQuery_);
        pendingQuery_.reset();
        searchCancel_ = false;
        searchBusy_ = true;
        std::shared_ptr<const LibraryIndex> index = index_;
        lock.unlock();

        SearchResults results = incremental_.run(std::move(index), query, &searchCancel_);

        lock.lock();
        searchBusy_ = false;
        const bool superseded = pendingQuery_.has_value();
        if (!results.cancelled && !superseded) {
            searchResults_ = std::make_shared<const SearchResults>(std::move(results));
        }
        lock.unlock();
        idle_.notify_all();
        if (!superseded) {
            notify();
        }
    }
}

} // namespace flipsid::library
