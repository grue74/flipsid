// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What a scan of a tune collection found (scanner.h): every folder with its modification
// time, and every tune file with its size, modification time, HVSC MD5 (§4.1) and header.
// It's the part of the library that is slow to build, because every file has to be read
// (61k files and 336 MB for HVSC #85), so it's what the index cache holds. Everything else
// in the library index (library_index.h) comes from it plus Songlengths.md5, STIL.txt and
// BUGlist.txt, which are quick to load and are loaded afresh each time.
//
// The cache is one binary file (saveCatalog(), loadCatalog()): a fixed header with a
// schema number and the MD5 of what follows, then the catalog's records and its text.
// A file that is truncated, corrupt, from another schema or from another collection's
// root is refused, and the caller scans again.
//
// A Catalog doesn't change once built, so any number of threads may read one; share it as
// a std::shared_ptr<const Catalog>.

#pragma once

#include <flipsid/library/md5.h>
#include <flipsid/library/tune_info.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::library {

// A string in Catalog::text.
struct TextRef {
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

struct CatalogFolder {
    // From the root, '/'-separated, without a leading or trailing '/': "" is the root,
    // "MUSICIANS/H/Hubbard_Rob" a composer's folder.
    TextRef path;
    // The folder's modification time (fileStamp()), which changes when a file or folder
    // in it is added, removed or renamed; that's how a later scan knows what to re-list.
    std::int64_t modified = 0;
    std::uint32_t parent = 0; // the root's parent is itself (0)
    // Its files are files[firstFile, firstFile + fileCount).
    std::uint32_t firstFile = 0;
    std::uint32_t fileCount = 0;
};

enum class CatalogFileStatus : std::uint8_t {
    Tune,       // the header was read: title, author, released and header are set
    NotTune,    // read, but parseTuneHeader() refused it (headerError says why)
    Unreadable, // couldn't be read; the next scan tries again
};

// A TuneInfo without its strings, which the catalog keeps in its text.
struct TuneHeaderFields {
    std::uint32_t speed = 0;
    std::uint32_t dataSize = 0;
    std::uint16_t loadAddress = 0;
    std::uint16_t initAddress = 0;
    std::uint16_t playAddress = 0;
    std::uint16_t songs = 1;
    std::uint16_t startSong = 1;
    std::uint16_t flags = 0;
    std::uint16_t dataOffset = 0;
    TuneFormat format = TuneFormat::Psid;
    std::uint8_t version = 0;
    bool loadAddressInData = true;
    std::uint8_t relocStartPage = 0;
    std::uint8_t relocPages = 0;
    std::uint8_t secondSidByte = 0;
    std::uint8_t thirdSidByte = 0;
};

struct CatalogFile {
    std::uint32_t folder = 0;
    TextRef name; // "Commando.sid"
    std::uint64_t size = 0;
    std::int64_t modified = 0; // fileStamp()
    Md5 md5;                   // the whole file's (hvscMd5())
    CatalogFileStatus status = CatalogFileStatus::Tune;
    TuneHeaderError headerError = TuneHeaderError::None;
    TextRef title; // UTF-8, as TuneInfo has them
    TextRef author;
    TextRef released;
    TuneHeaderFields header;
};

struct Catalog {
    // 2: parserVersion.
    static constexpr std::uint32_t cacheSchema = 2;

    std::string root;          // the collection's folder, UTF-8 (fileio::utf8FromPath())
    unsigned hvscVersion = 0;  // readHvscVersion(), 0 when it isn't HVSC or doesn't say
    // The tuneParserVersion its headers were read with. A cache from another one is still
    // shown while the scan reads every file again.
    std::uint32_t parserVersion = tuneParserVersion;
    // folders[0] is the root; a folder comes after its parent, and each folder's files are
    // contiguous in files, in the folders' order.
    std::vector<CatalogFolder> folders;
    std::vector<CatalogFile> files;
    std::string text;

    std::string_view view(TextRef ref) const
    {
        return std::string_view(text).substr(ref.offset, ref.size);
    }
    // Appends to text. Throws std::length_error past 4 GB, which no collection reaches.
    TextRef addText(std::string_view value);

    // "/MUSICIANS/H/Hubbard_Rob/Commando.sid": from the root, with a leading '/', as HVSC's
    // documents write paths.
    std::string hvscPath(const CatalogFile& file) const;
    // The file's full header; nullopt unless it's a Tune.
    std::optional<TuneInfo> tuneInfo(const CatalogFile& file) const;
    // How many files are tunes.
    std::size_t tuneCount() const;
    // Heap bytes held, for the log.
    std::size_t memoryBytes() const;
};

// The catalog without the files at these HVSC paths ("/custom/Mine.sid"), for files the app
// deleted itself: what a scan would find then, without one. Paths it doesn't have are
// ignored; `removed` says how many it had. The folders' times stay, so the next scan lists
// those folders again (cheap) unless the caller sets them.
Catalog withoutFiles(const Catalog& catalog, std::span<const std::string> hvscPaths, std::size_t& removed);

TuneHeaderFields headerFields(const TuneInfo& info);
// A TuneInfo with these fields and empty strings, for its accessors (sidCount() and so on).
TuneInfo tuneInfoFromFields(const TuneHeaderFields& fields);

// The index cache. Writes atomically (fileio::writeFileAtomically()), so a crash leaves
// the old cache or the new one. On failure returns false with the reason in error.
bool saveCatalog(const std::filesystem::path& file, const Catalog& catalog, std::string& error);
// Reads a cache that saveCatalog() wrote; nullopt with the reason in error when there's
// none or it can't be used (another schema, corrupt, truncated). Checks every index and
// text reference, so a damaged file can't make the index read out of bounds, and that the
// folders make a tree as a scan writes one (each path its parent's plus one name, none
// twice), so a later scan can't be led around in it.
std::optional<Catalog> loadCatalog(const std::filesystem::path& file, std::string& error);

// The catalog as the cache holds it, and back; saveCatalog() and loadCatalog() without the
// file, for tests.
std::string serializeCatalog(const Catalog& catalog);
std::optional<Catalog> deserializeCatalog(std::string_view data, std::string& error);

} // namespace flipsid::library
