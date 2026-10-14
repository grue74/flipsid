// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Scans a tune collection (HVSC's C64Music/, or any folder of .sid files) into a Catalog
// (catalog.h): every tune's HVSC MD5 and header. Reading 61k files is what takes the time,
// so it runs on a pool of threads, and with the previous scan's catalog it reads only what
// changed:
//
//  - Each folder's modification time is compared with the previous catalog's. A folder
//    whose time is the same keeps its files as they were, unread and without a stat of
//    each file; its subfolders are still checked. Adding, removing or renaming a file or
//    folder changes its folder's time on every platform flipSID runs on.
//  - A folder whose time changed is listed again. Its files that kept their size and
//    modification time keep their records; new and changed files are read.
//  - Changing a file's contents in place doesn't change its folder's time, so a scan
//    with checkEveryFile (a user's "refresh", or a new HVSC version) lists every folder.
//  - A folder that can't be listed or reached (no permission, a link to a drive that isn't
//    mounted) keeps what the previous scan had in it, and is listed again next time. A
//    folder link that leads back to a folder above it is left out.
//
// Blocking: call it from a background thread. It never touches the files it scans other
// than reading them.

#pragma once

#include <flipsid/library/catalog.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::library {

// Progress, for a UI to poll from another thread.
struct ScanProgress {
    std::atomic<bool> reading{false}; // done checking folders; reading files now
    std::atomic<std::uint32_t> foldersChecked{0};
    std::atomic<std::uint32_t> filesFound{0}; // tune files, so far
    std::atomic<std::uint32_t> filesToRead{0}; // of those, new or changed, so far
    std::atomic<std::uint32_t> filesRead{0};
    std::atomic<std::uint64_t> bytesRead{0};
};

struct ScanOptions {
    // Reading threads; 0 picks twice the number of cores, at most 16. Opening files is
    // most of the work and threads mostly wait for it: on a Mac mini M2 (8 cores) with
    // HVSC #85 in the file cache, 1 thread took 10.4 s, 4 took 3.5 s, 8 took 2.7-3.0 s
    // and 16 took 2.0-2.4 s.
    unsigned threads = 0;
    // List every folder and compare every file's size and time, not just the folders
    // whose time changed.
    bool checkEveryFile = false;
    // Read every file again, as if there were no previous catalog.
    bool rereadEverything = false;
};

struct ScanStats {
    std::uint32_t folders = 0;
    std::uint32_t files = 0;      // tune files found (by extension)
    std::uint32_t tunes = 0;      // of those, readable PSID/RSID files
    std::uint32_t notTunes = 0;   // read, but not a PSID/RSID file we can read
    std::uint32_t unreadable = 0; // couldn't be read (tried again next time)
    std::uint32_t filesRead = 0;  // read in this scan: new, changed or unreadable before
    std::uint32_t foldersListed = 0; // listed again (new, or their time changed)
    std::uint32_t unreadableFolders = 0; // couldn't be listed or reached
    std::uint32_t skippedFolders = 0;    // links back to a folder above them, or too deep
    std::uint64_t bytesRead = 0;
    double listSeconds = 0.0; // checking folders and listing them
    double readSeconds = 0.0; // reading, hashing and parsing files
    double seconds = 0.0;     // all of it
};

struct ScanResult {
    // The new catalog, or the previous one itself when nothing changed (not even a
    // folder's time); null when the scan failed or was cancelled.
    std::shared_ptr<const Catalog> catalog;
    // Whether catalog differs from the previous one: the cache needs saving. When only
    // folder times changed, the tunes are the same and contentChanged is false.
    bool changed = false;
    bool contentChanged = false;
    bool cancelled = false;
    ScanStats stats;
    std::string error; // why there's no catalog, e.g. the root doesn't exist
    // The first few folders (from the root, "" being the root itself) that couldn't be
    // listed or reached; what the previous catalog had in them was kept.
    std::vector<std::string> unreadableFolders;
    // The first few folders left out: links back to a folder above them, or deeper than
    // the scan goes.
    std::vector<std::string> skippedFolders;
};

// Scans root, reusing what it can from previous (which may be null, or from another
// root, in which case it's ignored). cancel, when set, stops the scan within a few
// milliseconds; progress is updated as it goes. Both may be null.
ScanResult scanCollection(const std::filesystem::path& root,
                          std::shared_ptr<const Catalog> previous, const ScanOptions& options = {},
                          ScanProgress* progress = nullptr,
                          const std::atomic<bool>* cancel = nullptr);

// The root as scanCollection() stores it in Catalog::root (after fileio::utf8FromPath()):
// absolute, without "." or ".." and without a trailing separator, so a cached catalog can
// be matched with the collection it's for.
std::filesystem::path normalCollectionRoot(const std::filesystem::path& root);

// The HVSC release a collection is, from DOCUMENTS/hv_sids.txt ("Release 85"), which HVSC
// keeps for its update tool, or else the newest DOCUMENTS/UpdateNN.hvs's "Resulting
// Version: 85"; 0 when neither says (not HVSC, or a partial copy).
unsigned readHvscVersion(const std::filesystem::path& root);

// Whether a file name is one the scan reads: .sid, as all of HVSC, plus .psid and .rsid,
// in any case.
bool isTuneFileName(std::string_view name);

// A file's or folder's size and modification time as the scan compares them. The time is
// in the platform's own units (nanoseconds since 1970 on POSIX systems, 100 ns ticks since
// 1601 on Windows), which is fine because a catalog is only compared on the machine that
// made it. Returns false when it can't be read.
bool fileStamp(const std::filesystem::path& path, std::uint64_t& size, std::int64_t& modified);

} // namespace flipsid::library
