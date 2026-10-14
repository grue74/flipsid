// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/scanner.h>

#include <flipsid/common/file_io.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <exception>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <stdio.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <pthread.h>
#include <sys/qos.h>
#endif

namespace flipsid::library {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// The player refuses tune files over 4 MB (a PSID holds at most 64 KB of C64 data), so
// nothing bigger is worth hashing.
constexpr std::uint64_t maxTuneBytes = 4 * 1024 * 1024;
// HVSC is 4 folders deep. Loops through folder links are caught by FolderId; this is a
// backstop for a chain of links that isn't a loop but goes on and on.
constexpr int maxDepth = 32;
// A folder's time as recorded for one the scan couldn't list: no real time equals it, so
// the next scan lists it again rather than keeping what it had.
constexpr std::int64_t unlistedTime = std::numeric_limits<std::int64_t>::min();
// How many of the unreadable and skipped folders a result names; the stats count them all.
constexpr std::size_t maxNamedFolders = 20;

double secondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

bool cancelled(const std::atomic<bool>* cancel)
{
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

char lowerAscii(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool endsWithIgnoringCase(std::string_view text, std::string_view suffix)
{
    if (text.size() < suffix.size()) {
        return false;
    }
    text.remove_prefix(text.size() - suffix.size());
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        if (lowerAscii(text[i]) != suffix[i]) {
            return false;
        }
    }
    return true;
}

// Scan threads yield to the UI and, above all, to the player's render thread. On macOS the
// utility class also lets the system use the efficiency cores and throttle the I/O a
// little, which suits a job that runs while music plays; it made a full scan about 10 %
// slower (2.0 s against 2.2 s with 16 threads).
void lowerThisThreadsPriority()
{
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
}

// Which folder a path is, whatever links lead to it: a folder link that leads back to a
// folder above it would otherwise be scanned again and again, down to maxDepth.
struct FolderId {
    std::uint64_t device = 0;
    std::uint64_t file = 0;
    bool known = false;

    bool same(const FolderId& other) const
    {
        return known && other.known && device == other.device && file == other.file;
    }
};

// What a listed entry turned out to be.
enum class EntryKind {
    Folder,
    File,       // a regular file
    Other,      // anything else, left alone
    Unresolved, // it can't be looked at: a link to nothing, or no permission
};

#ifdef _WIN32
// One more open per folder: the listing doesn't carry the file ID. The folder's time comes
// from here too, not from the listing: NTFS updates a folder's entry in its parent lazily,
// so after a file is added the parent's listing can still give the folder's old time
// (seen on Windows 11, 2026-10). A scan that kept that one would find the folder changed
// the next time, when keep() asks the folder itself. The unit is std::filesystem's with
// MSVC, as in fileStamp(): 100 ns since 1601.
bool folderInfo(const fs::path& path, std::int64_t& modified, FolderId& id)
{
    const HANDLE handle =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info {};
    const bool ok = GetFileInformationByHandle(handle, &info) != 0;
    if (ok) {
        modified = static_cast<std::int64_t>(
            (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
            info.ftLastWriteTime.dwLowDateTime);
        id.device = info.dwVolumeSerialNumber;
        id.file = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        id.known = true;
    }
    CloseHandle(handle);
    return ok;
}
#else
EntryKind statEntry(const char* path, std::uint64_t& size, std::int64_t& modified, FolderId* id)
{
    struct stat info {};
    if (::stat(path, &info) != 0) {
        return EntryKind::Unresolved;
    }
    size = static_cast<std::uint64_t>(info.st_size);
#ifdef __APPLE__
    modified = static_cast<std::int64_t>(info.st_mtimespec.tv_sec) * 1000000000 +
               info.st_mtimespec.tv_nsec;
#else
    modified = static_cast<std::int64_t>(info.st_mtim.tv_sec) * 1000000000 + info.st_mtim.tv_nsec;
#endif
    if (S_ISDIR(info.st_mode)) {
        if (id != nullptr) {
            id->device = static_cast<std::uint64_t>(info.st_dev);
            id->file = static_cast<std::uint64_t>(info.st_ino);
            id->known = true;
        }
        return EntryKind::Folder;
    }
    return S_ISREG(info.st_mode) ? EntryKind::File : EntryKind::Other;
}
#endif

// fileStamp() plus the FolderId, for a folder; false when it can't be read.
bool folderStamp(const fs::path& path, std::int64_t& modified, FolderId& id)
{
#ifdef _WIN32
    if (folderInfo(path, modified, id)) {
        return true;
    }
    std::uint64_t size = 0;
    return fileStamp(path, size, modified);
#else
    std::uint64_t size = 0;
    return statEntry(path.c_str(), size, modified, &id) == EntryKind::Folder;
#endif
}

// A directory entry's kind and stamp (fileStamp()), following links. On Windows the
// listing has the stamp already (with MSVC's standard library); on POSIX systems it's one
// stat().
EntryKind examineEntry(const fs::directory_entry& entry, std::uint64_t& size,
                       std::int64_t& modified, FolderId& id)
{
#ifdef _WIN32
    std::error_code ec;
    const fs::file_status status = entry.status(ec);
    if (ec || !fs::status_known(status) || status.type() == fs::file_type::not_found) {
        return EntryKind::Unresolved;
    }
    const bool folder = fs::is_directory(status);
    if (!folder && !fs::is_regular_file(status)) {
        return EntryKind::Other;
    }
    const auto time = entry.last_write_time(ec);
    if (ec) {
        return EntryKind::Unresolved;
    }
    modified = static_cast<std::int64_t>(time.time_since_epoch().count());
    if (folder) {
        size = 0;
        // When it can't be opened, the listing's time is the best there is.
        folderInfo(entry.path(), modified, id);
        return EntryKind::Folder;
    }
    size = static_cast<std::uint64_t>(entry.file_size(ec));
    return ec ? EntryKind::Unresolved : EntryKind::File;
#else
    return statEntry(entry.path().c_str(), size, modified, &id);
#endif
}

enum class ReadStatus { Ok, TooLarge, Failed };

// Reads a whole file into buffer, reusing its memory.
ReadStatus readFile(const fs::path& path, std::uint64_t expectedSize,
                    std::vector<std::uint8_t>& buffer)
{
    buffer.resize(static_cast<std::size_t>(std::min(expectedSize, maxTuneBytes)) + 1);
    std::size_t used = 0;
#ifdef _WIN32
    std::FILE* file = _wfopen(path.c_str(), L"rb");
    if (file == nullptr) {
        return ReadStatus::Failed;
    }
    bool failed = false;
    for (;;) {
        if (used == buffer.size()) {
            if (buffer.size() > maxTuneBytes) {
                std::fclose(file);
                return ReadStatus::TooLarge;
            }
            buffer.resize(std::min<std::size_t>(buffer.size() * 2, maxTuneBytes + 1));
        }
        const std::size_t got = std::fread(buffer.data() + used, 1, buffer.size() - used, file);
        used += got;
        if (got == 0) {
            failed = std::ferror(file) != 0;
            break;
        }
    }
    std::fclose(file);
    if (failed) {
        return ReadStatus::Failed;
    }
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return ReadStatus::Failed;
    }
    for (;;) {
        if (used == buffer.size()) {
            if (buffer.size() > maxTuneBytes) {
                ::close(fd);
                return ReadStatus::TooLarge;
            }
            buffer.resize(std::min<std::size_t>(buffer.size() * 2, maxTuneBytes + 1));
        }
        const ssize_t got = ::read(fd, buffer.data() + used, buffer.size() - used);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return ReadStatus::Failed;
        }
        if (got == 0) {
            break;
        }
        used += static_cast<std::size_t>(got);
    }
    ::close(fd);
#endif
    if (used > maxTuneBytes) {
        return ReadStatus::TooLarge;
    }
    buffer.resize(used);
    return ReadStatus::Ok;
}

// A file in the new catalog: kept from the previous one, or read in this scan.
struct PendingFile {
    std::string name;
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    const CatalogFile* previous = nullptr; // kept as it was
    std::uint32_t job = 0;                 // otherwise: its read job
};

struct PendingFolder {
    std::string path; // as CatalogFolder::path
    fs::path fsPath;
    std::int64_t modified = 0;
    FolderId id;
    std::uint32_t parent = 0;
    std::vector<PendingFile> files;
};

struct ReadJob {
    fs::path path;
    std::uint64_t expectedSize = 0;
    // The result.
    CatalogFileStatus status = CatalogFileStatus::Unreadable;
    TuneHeaderError headerError = TuneHeaderError::None;
    Md5 md5;
    std::uint64_t size = 0;
    std::optional<TuneInfo> info;
};

// The previous catalog, looked up by folder path and then by file name.
class PreviousCatalog {
public:
    explicit PreviousCatalog(const Catalog* catalog) : catalog_(catalog)
    {
        if (catalog_ == nullptr) {
            return;
        }
        folders_.reserve(catalog_->folders.size());
        children_.resize(catalog_->folders.size());
        for (std::uint32_t i = 0; i < catalog_->folders.size(); ++i) {
            folders_.emplace(catalog_->view(catalog_->folders[i].path), i);
            if (i > 0) {
                children_[catalog_->folders[i].parent].push_back(i);
            }
        }
    }

    const Catalog* catalog() const { return catalog_; }

    const CatalogFolder* folder(std::string_view path, std::uint32_t* index = nullptr) const
    {
        if (catalog_ == nullptr) {
            return nullptr;
        }
        const auto it = folders_.find(path);
        if (it == folders_.end()) {
            return nullptr;
        }
        if (index != nullptr) {
            *index = it->second;
        }
        return &catalog_->folders[it->second];
    }

    const std::vector<std::uint32_t>& children(std::uint32_t folder) const
    {
        return children_[folder];
    }

    std::span<const CatalogFile> files(const CatalogFolder& folder) const
    {
        return std::span(catalog_->files).subspan(folder.firstFile, folder.fileCount);
    }

private:
    const Catalog* catalog_;
    std::unordered_map<std::string_view, std::uint32_t> folders_;
    std::vector<std::vector<std::uint32_t>> children_;
};

class Scan {
public:
    Scan(const fs::path& root, const Catalog* previous, const ScanOptions& options,
         ScanProgress* progress, const std::atomic<bool>* cancel)
        : root_(root), previous_(previous), options_(options), progress_(progress),
          cancel_(cancel)
    {
    }

    // Walks the folders from the root; false when cancelled or the root can't be read.
    bool walk(std::string& error)
    {
        std::int64_t modified = 0;
        FolderId id;
        std::error_code ec;
        if (!fs::is_directory(root_, ec)) {
            error = "no folder at " + fileio::utf8FromPath(root_);
            return false;
        }
        if (!folderStamp(root_, modified, id)) {
            error = "can't read " + fileio::utf8FromPath(root_);
            return false;
        }
        visit(std::string(), root_, modified, id, 0, 0);
        return !cancelled(cancel_);
    }

    std::vector<PendingFolder>& folders() { return folders_; }
    std::vector<ReadJob>& jobs() { return jobs_; }
    std::uint32_t foldersListed() const { return foldersListed_; }
    std::uint32_t unreadableCount() const { return unreadableCount_; }
    std::uint32_t skippedCount() const { return skippedCount_; }
    std::vector<std::string>& unreadable() { return unreadable_; }
    std::vector<std::string>& skipped() { return skipped_; }

private:
    void visit(std::string path, fs::path fsPath, std::int64_t modified, FolderId id,
               std::uint32_t parent, int depth)
    {
        if (cancelled(cancel_)) {
            return;
        }
        if (depth > maxDepth || leadsBack(id, parent, depth)) {
            // Left out: its tunes are all reachable without the link.
            note(skipped_, skippedCount_, path);
            return;
        }
        const auto index = static_cast<std::uint32_t>(folders_.size());
        folders_.push_back({});
        {
            PendingFolder& folder = folders_.back();
            folder.path = path;
            folder.fsPath = fsPath;
            folder.modified = modified;
            folder.id = id;
            folder.parent = parent;
        }
        if (progress_ != nullptr) {
            progress_->foldersChecked.fetch_add(1, std::memory_order_relaxed);
        }

        std::uint32_t previousIndex = 0;
        const CatalogFolder* previous = previous_.folder(path, &previousIndex);
        const bool unchanged = previous != nullptr && previous->modified == modified &&
                               !options_.checkEveryFile && !options_.rereadEverything &&
                               !hasUnreadable(*previous);
        if (unchanged) {
            keep(index, *previous, previousIndex, depth);
        } else {
            list(index, previous, previousIndex, depth);
        }
    }

    // Whether the folder is one of those it's in (the root included): a link back up.
    bool leadsBack(const FolderId& id, std::uint32_t parent, int depth) const
    {
        if (depth == 0 || !id.known) {
            return false;
        }
        for (std::uint32_t at = parent;; at = folders_[at].parent) {
            if (folders_[at].id.same(id)) {
                return true;
            }
            if (at == 0) {
                return false;
            }
        }
    }

    static void note(std::vector<std::string>& list, std::uint32_t& count, const std::string& path)
    {
        ++count;
        if (list.size() < maxNamedFolders) {
            list.push_back(path);
        }
    }

    bool hasUnreadable(const CatalogFolder& folder) const
    {
        const auto files = previous_.files(folder);
        return std::any_of(files.begin(), files.end(), [](const CatalogFile& file) {
            return file.status == CatalogFileStatus::Unreadable;
        });
    }

    void found(bool read)
    {
        if (progress_ != nullptr) {
            progress_->filesFound.fetch_add(1, std::memory_order_relaxed);
            if (read) {
                progress_->filesToRead.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void keepFiles(std::uint32_t index, const CatalogFolder& previous)
    {
        const Catalog& catalog = *previous_.catalog();
        for (const CatalogFile& file : previous_.files(previous)) {
            PendingFile pending;
            pending.name = catalog.view(file.name);
            pending.size = file.size;
            pending.modified = file.modified;
            pending.previous = &file;
            found(false);
            folders_[index].files.push_back(std::move(pending));
        }
    }

    // The folder is as the previous scan left it: keep its files, check its subfolders.
    void keep(std::uint32_t index, const CatalogFolder& previous, std::uint32_t previousIndex,
              int depth)
    {
        keepFiles(index, previous);
        const Catalog& catalog = *previous_.catalog();
        const fs::path fsPath = folders_[index].fsPath;
        for (const std::uint32_t child : previous_.children(previousIndex)) {
            const std::string_view childPath = catalog.view(catalog.folders[child].path);
            const std::string_view name = childPath.substr(childPath.rfind('/') + 1);
            fs::path childFsPath;
            try {
                childFsPath = fsPath / fileio::pathFromUtf8(name);
            } catch (const std::exception&) {
                continue;
            }
            std::int64_t modified = 0;
            FolderId id;
            // A subfolder that's gone would have changed this folder's time. One that
            // can't be read now (a link to a drive that isn't there, a permission taken
            // away) keeps what it had until it can be.
            if (folderStamp(childFsPath, modified, id)) {
                visit(std::string(childPath), childFsPath, modified, id, index, depth + 1);
            } else {
                keepUnreadable(child, index, depth + 1);
            }
        }
    }

    // A folder the scan can't read, which the previous scan had: it and everything in it
    // stay as they were, and it's listed again next time.
    void keepUnreadable(std::uint32_t previousIndex, std::uint32_t parent, int depth)
    {
        const Catalog& catalog = *previous_.catalog();
        const std::string path(catalog.view(catalog.folders[previousIndex].path));
        note(unreadable_, unreadableCount_, path);
        const auto index = static_cast<std::uint32_t>(folders_.size());
        folders_.push_back({});
        folders_.back().path = path;
        folders_.back().modified = unlistedTime;
        folders_.back().parent = parent;
        keepTree(index, previousIndex, depth);
    }

    // Copies a previous folder's files and subfolders as they were, without looking at
    // the disk.
    void keepTree(std::uint32_t index, std::uint32_t previousIndex, int depth)
    {
        const Catalog& catalog = *previous_.catalog();
        keepFiles(index, catalog.folders[previousIndex]);
        if (depth >= maxDepth) {
            return;
        }
        for (const std::uint32_t child : previous_.children(previousIndex)) {
            const CatalogFolder& previous = catalog.folders[child];
            const auto childIndex = static_cast<std::uint32_t>(folders_.size());
            folders_.push_back({});
            folders_.back().path = catalog.view(previous.path);
            folders_.back().modified = previous.modified;
            folders_.back().parent = index;
            keepTree(childIndex, child, depth + 1);
        }
    }

    // The folder is new or changed: list it.
    void list(std::uint32_t index, const CatalogFolder* previous, std::uint32_t previousIndex,
              int depth)
    {
        ++foldersListed_;
        const fs::path fsPath = folders_[index].fsPath;
        const std::string path = folders_[index].path;

        struct Listed {
            std::string name;
            fs::path fsPath;
            std::uint64_t size = 0;
            std::int64_t modified = 0;
            FolderId id;
            bool unresolved = false;
        };
        std::vector<Listed> files;
        std::vector<Listed> subfolders;
        // Something in it couldn't be looked at: list it again next time, when it may.
        bool incomplete = false;
        std::error_code ec;
        auto it = fs::directory_iterator(fsPath, ec);
        for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::string name;
            try {
                name = fileio::utf8FromPath(it->path().filename());
            } catch (const std::exception&) {
                continue; // a name that isn't valid Unicode on Windows
            }
            // Hidden files and folders: .DS_Store, .git and the like.
            if (name.empty() || name.front() == '.') {
                continue;
            }
            Listed listed;
            const EntryKind kind = examineEntry(*it, listed.size, listed.modified, listed.id);
            const bool tuneName = isTuneFileName(name);
            if (kind == EntryKind::Unresolved) {
                incomplete = true;
                listed.unresolved = true;
            } else if (kind == EntryKind::Other || (kind == EntryKind::File && !tuneName)) {
                continue;
            }
            listed.name = std::move(name);
            listed.fsPath = it->path();
            if (kind == EntryKind::Folder || (listed.unresolved && !tuneName)) {
                subfolders.push_back(std::move(listed));
            } else {
                files.push_back(std::move(listed));
            }
        }
        if (ec) {
            // It can't be listed, or not to the end: keep what it had rather than record
            // it empty or half, which a later scan would take as it is.
            note(unreadable_, unreadableCount_, path);
            folders_[index].modified = unlistedTime;
            if (previous != nullptr) {
                keepTree(index, previousIndex, depth);
            }
            return;
        }
        if (incomplete) {
            folders_[index].modified = unlistedTime;
        }
        const auto byName = [](const Listed& a, const Listed& b) { return a.name < b.name; };
        std::sort(files.begin(), files.end(), byName);
        std::sort(subfolders.begin(), subfolders.end(), byName);

        // The previous records by name, when the folder was there before.
        std::unordered_map<std::string_view, const CatalogFile*> before;
        if (previous != nullptr) {
            const Catalog& catalog = *previous_.catalog();
            for (const CatalogFile& file : previous_.files(*previous)) {
                before.emplace(catalog.view(file.name), &file);
            }
        }
        for (Listed& listed : files) {
            PendingFile pending;
            pending.size = listed.size;
            pending.modified = listed.modified;
            const auto record = before.find(listed.name);
            if (!listed.unresolved && record != before.end() &&
                record->second->size == listed.size &&
                record->second->modified == listed.modified &&
                record->second->status != CatalogFileStatus::Unreadable &&
                !options_.rereadEverything) {
                pending.previous = record->second;
            } else {
                // A tune file that can't be looked at is read anyway, which fails, so it's
                // counted as unreadable and tried again next time.
                pending.job = static_cast<std::uint32_t>(jobs_.size());
                ReadJob job;
                job.path = std::move(listed.fsPath);
                job.expectedSize = listed.size;
                jobs_.push_back(std::move(job));
            }
            pending.name = std::move(listed.name);
            found(pending.previous == nullptr);
            folders_[index].files.push_back(std::move(pending));
        }
        for (Listed& listed : subfolders) {
            std::string childPath = path.empty() ? listed.name : path + "/" + listed.name;
            if (listed.unresolved) {
                // A link to nothing may be a folder that was there: keep what it had. One
                // the previous scan didn't have can't be told from a link to a file.
                std::uint32_t childIndex = 0;
                if (previous_.folder(childPath, &childIndex) != nullptr) {
                    keepUnreadable(childIndex, index, depth + 1);
                }
                continue;
            }
            visit(std::move(childPath), std::move(listed.fsPath), listed.modified, listed.id,
                  index, depth + 1);
        }
    }

    fs::path root_;
    PreviousCatalog previous_;
    ScanOptions options_;
    ScanProgress* progress_;
    const std::atomic<bool>* cancel_;
    std::vector<PendingFolder> folders_;
    std::vector<ReadJob> jobs_;
    std::uint32_t foldersListed_ = 0;
    std::vector<std::string> unreadable_;
    std::uint32_t unreadableCount_ = 0;
    std::vector<std::string> skipped_;
    std::uint32_t skippedCount_ = 0;
};

void readJobs(std::vector<ReadJob>& jobs, unsigned threadCount, ScanProgress* progress,
              const std::atomic<bool>* cancel)
{
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        lowerThisThreadsPriority();
        std::vector<std::uint8_t> buffer;
        for (;;) {
            const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= jobs.size() || cancelled(cancel)) {
                return;
            }
            ReadJob& job = jobs[i];
            switch (readFile(job.path, job.expectedSize, buffer)) {
            case ReadStatus::Failed:
                job.status = CatalogFileStatus::Unreadable;
                break;
            case ReadStatus::TooLarge:
                job.status = CatalogFileStatus::NotTune;
                job.size = job.expectedSize;
                break;
            case ReadStatus::Ok:
                job.size = buffer.size();
                job.md5 = hvscMd5(buffer);
                job.info = parseTuneHeader(buffer, &job.headerError);
                job.status = job.info ? CatalogFileStatus::Tune : CatalogFileStatus::NotTune;
                break;
            }
            if (progress != nullptr) {
                progress->filesRead.fetch_add(1, std::memory_order_relaxed);
                progress->bytesRead.fetch_add(job.size, std::memory_order_relaxed);
            }
        }
    };
    if (jobs.empty()) {
        return;
    }
    // Threads of their own even when there's one, so only they run at a lower priority
    // and not the caller.
    const unsigned count = static_cast<unsigned>(
        std::clamp<std::size_t>(jobs.size() / 64 + 1, 1, threadCount));
    std::vector<std::thread> threads;
    threads.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
        threads.emplace_back(work);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
}

bool sameTunes(const Catalog& a, const Catalog& b)
{
    if (a.files.size() != b.files.size() || a.hvscVersion != b.hvscVersion) {
        return false;
    }
    for (std::size_t i = 0; i < a.files.size(); ++i) {
        const CatalogFile& x = a.files[i];
        const CatalogFile& y = b.files[i];
        if (x.md5 != y.md5 || x.status != y.status || a.view(x.name) != b.view(y.name) ||
            a.view(a.folders[x.folder].path) != b.view(b.folders[y.folder].path)) {
            return false;
        }
    }
    return true;
}

bool sameStamps(const Catalog& a, const Catalog& b)
{
    if (a.folders.size() != b.folders.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.folders.size(); ++i) {
        const CatalogFolder& x = a.folders[i];
        const CatalogFolder& y = b.folders[i];
        if (x.modified != y.modified || x.parent != y.parent || x.fileCount != y.fileCount ||
            a.view(x.path) != b.view(y.path)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.files.size(); ++i) {
        if (a.files[i].size != b.files[i].size || a.files[i].modified != b.files[i].modified) {
            return false;
        }
    }
    return true;
}

} // namespace

fs::path normalCollectionRoot(const fs::path& root)
{
    std::error_code ec;
    fs::path out = fs::absolute(root, ec);
    if (ec) {
        out = root;
    }
    out = out.lexically_normal();
    // "C64Music/" and "C64Music" are the same collection.
    if (!out.has_filename() && out.has_relative_path()) {
        out = out.parent_path();
    }
    return out;
}

namespace {

// Reads a small text file whole; "" when it can't.
std::string readSmallText(const fs::path& path)
{
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(path, text, error, 1024 * 1024)) {
        return {};
    }
    return text;
}

// The number after `label` in text, skipping spaces and a '#'; 0 when there's none, or
// when it's followed by '.' (old HVSC versions were "5.8").
unsigned numberAfter(std::string_view text, std::string_view label)
{
    const std::size_t at = text.find(label);
    if (at == std::string_view::npos) {
        return 0;
    }
    std::size_t i = at + label.size();
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '#')) {
        ++i;
    }
    unsigned value = 0;
    std::size_t digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 6) {
        value = value * 10 + static_cast<unsigned>(text[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0 || (i < text.size() && text[i] == '.')) {
        return 0;
    }
    return value;
}

} // namespace

bool isTuneFileName(std::string_view name)
{
    return endsWithIgnoringCase(name, ".sid") || endsWithIgnoringCase(name, ".psid") ||
           endsWithIgnoringCase(name, ".rsid");
}

bool fileStamp(const fs::path& path, std::uint64_t& size, std::int64_t& modified)
{
#ifdef _WIN32
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    if (ec) {
        return false;
    }
    modified = static_cast<std::int64_t>(time.time_since_epoch().count());
    const bool folder = fs::is_directory(path, ec);
    size = folder ? 0 : static_cast<std::uint64_t>(fs::file_size(path, ec));
    return !ec;
#else
    return statEntry(path.c_str(), size, modified, nullptr) != EntryKind::Unresolved;
#endif
}

unsigned readHvscVersion(const fs::path& root)
{
    const fs::path documents = root / "DOCUMENTS";
    if (const unsigned release = numberAfter(readSmallText(documents / "hv_sids.txt"), "Release");
        release != 0) {
        return release;
    }
    // The newest update script says what it made: "# Resulting Version: 85".
    unsigned newest = 0;
    fs::path newestPath;
    std::error_code ec;
    for (auto it = fs::directory_iterator(documents, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        std::string name;
        try {
            // Not path::string(): with MSVC that's the ANSI code page, which can throw.
            name = fileio::utf8FromPath(it->path().filename());
        } catch (const std::exception&) {
            continue;
        }
        constexpr std::string_view prefix = "update";
        constexpr std::string_view suffix = ".hvs";
        if (name.size() <= prefix.size() + suffix.size() || !endsWithIgnoringCase(name, suffix) ||
            !endsWithIgnoringCase(name.substr(0, prefix.size()), prefix)) {
            continue;
        }
        const std::string_view digits = std::string_view(name).substr(
            prefix.size(), name.size() - prefix.size() - suffix.size());
        if (digits.size() > 4 || !std::all_of(digits.begin(), digits.end(), [](char c) {
                return c >= '0' && c <= '9';
            })) {
            continue;
        }
        const auto number = static_cast<unsigned>(std::stoul(std::string(digits)));
        if (newestPath.empty() || number > newest) {
            newest = number;
            newestPath = it->path();
        }
    }
    if (newestPath.empty()) {
        return 0;
    }
    return numberAfter(readSmallText(newestPath), "Resulting Version:");
}

ScanResult scanCollection(const fs::path& rootPath, std::shared_ptr<const Catalog> previous,
                          const ScanOptions& options, ScanProgress* progress,
                          const std::atomic<bool>* cancel)
{
    const auto start = Clock::now();
    ScanResult result;
    const fs::path root = normalCollectionRoot(rootPath);
    const std::string rootUtf8 = fileio::utf8FromPath(root);
    const unsigned version = readHvscVersion(root);
    if (previous != nullptr && previous->root != rootUtf8) {
        previous = nullptr;
    }
    // A new HVSC release rewrites files in place, which folder times don't show.
    ScanOptions scanOptions = options;
    if (previous != nullptr && previous->hvscVersion != version) {
        scanOptions.checkEveryFile = true;
    }
    // Headers read by another version of the parser may read differently now.
    if (previous != nullptr && previous->parserVersion != tuneParserVersion) {
        scanOptions.rereadEverything = true;
    }

    Scan scan(root, scanOptions.rereadEverything ? nullptr : previous.get(), scanOptions,
              progress, cancel);
    if (!scan.walk(result.error)) {
        result.cancelled = cancelled(cancel);
        result.stats.seconds = secondsSince(start);
        return result;
    }
    result.stats.listSeconds = secondsSince(start);

    const auto readStart = Clock::now();
    if (progress != nullptr) {
        progress->reading.store(true, std::memory_order_relaxed);
    }
    unsigned threads = options.threads;
    if (threads == 0) {
        threads = std::clamp(2 * std::thread::hardware_concurrency(), 2u, 16u);
    }
    readJobs(scan.jobs(), threads, progress, cancel);
    if (cancelled(cancel)) {
        result.cancelled = true;
        result.stats.seconds = secondsSince(start);
        return result;
    }
    result.stats.readSeconds = secondsSince(readStart);

    auto catalog = std::make_shared<Catalog>();
    catalog->root = rootUtf8;
    catalog->hvscVersion = version;
    std::size_t fileCount = 0;
    for (const PendingFolder& folder : scan.folders()) {
        fileCount += folder.files.size();
    }
    catalog->folders.reserve(scan.folders().size());
    catalog->files.reserve(fileCount);
    catalog->text.reserve(previous != nullptr ? previous->text.size() + 4096 : fileCount * 64);
    ScanStats& stats = result.stats;
    for (const PendingFolder& pending : scan.folders()) {
        CatalogFolder folder;
        folder.path = catalog->addText(pending.path);
        folder.modified = pending.modified;
        folder.parent = pending.parent;
        folder.firstFile = static_cast<std::uint32_t>(catalog->files.size());
        folder.fileCount = static_cast<std::uint32_t>(pending.files.size());
        const auto folderIndex = static_cast<std::uint32_t>(catalog->folders.size());
        catalog->folders.push_back(folder);
        for (const PendingFile& pendingFile : pending.files) {
            CatalogFile file;
            if (pendingFile.previous != nullptr) {
                file = *pendingFile.previous;
                file.title = catalog->addText(previous->view(file.title));
                file.author = catalog->addText(previous->view(file.author));
                file.released = catalog->addText(previous->view(file.released));
            } else {
                const ReadJob& job = scan.jobs()[pendingFile.job];
                file.size = pendingFile.size;
                file.modified = pendingFile.modified;
                file.md5 = job.md5;
                file.status = job.status;
                file.headerError = job.headerError;
                if (job.info) {
                    file.title = catalog->addText(job.info->title);
                    file.author = catalog->addText(job.info->author);
                    file.released = catalog->addText(job.info->released);
                    file.header = headerFields(*job.info);
                }
                ++stats.filesRead;
                stats.bytesRead += job.size;
            }
            file.folder = folderIndex;
            file.name = catalog->addText(pendingFile.name);
            switch (file.status) {
            case CatalogFileStatus::Tune:
                ++stats.tunes;
                break;
            case CatalogFileStatus::NotTune:
                ++stats.notTunes;
                break;
            case CatalogFileStatus::Unreadable:
                ++stats.unreadable;
                break;
            }
            catalog->files.push_back(file);
        }
    }
    stats.folders = static_cast<std::uint32_t>(catalog->folders.size());
    stats.files = static_cast<std::uint32_t>(catalog->files.size());
    stats.foldersListed = scan.foldersListed();
    stats.unreadableFolders = scan.unreadableCount();
    stats.skippedFolders = scan.skippedCount();
    result.unreadableFolders = std::move(scan.unreadable());
    result.skippedFolders = std::move(scan.skipped());

    // A file read again because its time changed may still be the same tune. Headers from
    // another parser version may read differently, whatever the files.
    if (previous != nullptr && previous->parserVersion == catalog->parserVersion &&
        sameTunes(*catalog, *previous)) {
        result.contentChanged = false;
        result.changed = !sameStamps(*catalog, *previous);
    } else {
        result.contentChanged = true;
        result.changed = true;
    }
    result.catalog = result.changed ? std::shared_ptr<const Catalog>(std::move(catalog))
                                    : std::move(previous);
    stats.seconds = secondsSince(start);
    return result;
}

} // namespace flipsid::library
