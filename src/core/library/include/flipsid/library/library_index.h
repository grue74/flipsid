// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The library index (DESIGN §3 core/library): a tune per entry with what the browser, the
// search and the tune info panel show, a folder tree, lookups by MD5 (§4.1) and by HVSC
// path, and the folded text the search runs over (search.h). It's built from whichever
// sources there are (DESIGN §1 goal 6):
//
//  - a scanned collection (catalog.h): its tunes with their headers, plus each tune's
//    song lengths, STIL entry and BUGlist entry when those files are loaded;
//  - Songlengths.md5 alone: a tune for each entry with a path comment, which is every
//    entry in HVSC's. There's no header, so no title or author (the file name and folders
//    stand in), and no file to play; a file the user opens is found by its MD5.
//  - nothing: an empty index, and the app plays files as it always did.
//
// Tunes and folders are in browser order: folder by folder, a folder's own tunes before
// its subfolders', names in ASCII order ignoring case (as HVSC's own tools sort). So a
// folder's tunes, and all the tunes below it, are each a contiguous range.
//
// Building the index for HVSC #85 takes about 0.1 s (hvsc test), so it's done on a
// background thread (library_service.h). Once built it never changes: share it as a
// std::shared_ptr<const LibraryIndex>, from which any number of threads may read. The
// string_views in it point into the index and the sources it keeps alive.

#pragma once

#include <flipsid/library/buglist.h>
#include <flipsid/library/catalog.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/stil.h>
#include <flipsid/library/tune_info.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::library {

// HVSC's top folders; anything else in the collection (a user's own folder) is Other.
enum class Category : std::uint8_t { Musicians, Games, Demos, Other };

// "MUSICIANS", "GAMES", "DEMOS" or "Other".
std::string_view categoryName(Category category);
// From an HVSC path's first folder, ignoring case: "/MUSICIANS/..." is Musicians.
Category categoryOf(std::string_view hvscPath);

// The year a tune came out, from its header's "released" field: "1987 Firebird" is 1987,
// "1994-95 Direct Designs" 1994. 0 when it doesn't start with a year from 1900 to 2099,
// e.g. "198? Softgold" or "19?? Camey" (HVSC #85: 57377 plus 1369 ranges with a year,
// 2417 without).
std::uint16_t releaseYear(std::string_view released);

struct LibraryTune {
    static constexpr std::uint32_t noFile = std::numeric_limits<std::uint32_t>::max();

    // From the collection's root with '/', as HVSC's documents write them:
    // "/MUSICIANS/H/Hubbard_Rob/Commando.sid".
    std::string_view path;
    // UTF-8, as the header has them; "" for a tune without a header (Songlengths only).
    std::string_view title;
    std::string_view author;
    std::string_view released;
    Md5 md5;
    std::uint32_t folder = 0; // LibraryIndex::folders()
    std::uint32_t file = noFile; // its Catalog file; noFile without a collection
    std::uint32_t bytes = 0; // the file's size (#389); 0 without a file
    std::uint32_t firstLength = 0; // LibraryIndex::lengthsMs() has them
    std::uint16_t lengthCount = 0; // subtunes with an entry in Songlengths.md5
    // The header's; without one, as many as Songlengths.md5 has lengths for.
    std::uint16_t songs = 0;
    std::uint16_t startSong = 1;
    std::uint16_t year = 0; // releaseYear(released)
    TuneFormat format = TuneFormat::Psid;
    std::uint8_t version = 0;  // the header's, 0 without one
    std::uint8_t sidCount = 0; // 1-3; 0 without a header
    SidModel sidModel = SidModel::Unknown; // SID 1's, as the header says
    // A bit (1 << SidModel) for each SID's model, an extra SID of unknown model counting as
    // SID 1's (the format's rule); 0 without a header.
    std::uint8_t sidModels = 0;
    VideoStandard clock = VideoStandard::Unknown;
    std::uint8_t speeds = 0; // a bit (1 << SongSpeed) for each speed a song uses
    Category category = Category::Other;
    bool hasHeader = false;
    bool hasStil = false; // STIL.txt has an entry for its path
    bool hasBug = false;  // BUGlist.txt lists it

    // "Commando.sid".
    std::string_view fileName() const;
};

struct LibraryFolder {
    std::string_view name; // "Hubbard_Rob"; "" for the root
    // "/MUSICIANS/H/Hubbard_Rob/", ending in '/'; "/" for the root.
    std::string_view path;
    std::uint32_t parent = 0; // the root's is itself
    std::uint32_t depth = 0;  // 0 for the root
    // Folders below it: (this, subtreeEnd) in folders(); its children: childFolders().
    std::uint32_t subtreeEnd = 0;
    // Its own tunes are [firstTune, ownTuneEnd), all tunes below it [firstTune, tuneEnd).
    std::uint32_t firstTune = 0;
    std::uint32_t ownTuneEnd = 0;
    std::uint32_t tuneEnd = 0;
};

enum class IndexMode : std::uint8_t {
    Empty,           // no collection and no Songlengths.md5
    SongLengthsOnly, // tunes from Songlengths.md5's path comments, without headers or files
    Collection,      // a scanned collection
};

// What an index is built from; each may be null.
struct IndexSources {
    std::shared_ptr<const Catalog> catalog;
    std::shared_ptr<const SongLengths> songLengths;
    std::shared_ptr<const StilDatabase> stil;
    std::shared_ptr<const BugList> bugList;
};

class LibraryIndex {
public:
    // The fields of a tune's search text, in the order they're stored.
    enum class TextField : std::uint8_t { Title, Author, Released, Path, Stil, Bug };
    static constexpr std::size_t textFieldCount = 6;

    // Builds an index. With a catalog that has tunes it's a Collection; otherwise it's
    // made from Songlengths.md5 if there is one. Returns null only when cancelled.
    static std::shared_ptr<const LibraryIndex> build(IndexSources sources,
                                                     const std::atomic<bool>* cancel = nullptr);

    LibraryIndex(const LibraryIndex&) = delete;
    LibraryIndex& operator=(const LibraryIndex&) = delete;

    IndexMode mode() const { return mode_; }
    const IndexSources& sources() const { return sources_; }
    // The collection's folder (Catalog::root), UTF-8; "" without a collection.
    std::string_view root() const;
    // The HVSC release (readHvscVersion()), or STIL.txt's without a collection; 0 unknown.
    unsigned hvscVersion() const { return hvscVersion_; }

    bool empty() const { return tunes_.empty(); }
    std::size_t size() const { return tunes_.size(); }
    std::span<const LibraryTune> tunes() const { return tunes_; }
    const LibraryTune& tune(std::uint32_t i) const { return tunes_[i]; }

    // folders()[0] is the root, then the rest in browser order (depth first).
    std::span<const LibraryFolder> folders() const { return folders_; }
    std::span<const std::uint32_t> childFolders(std::uint32_t folder) const;
    // A folder by path, "/MUSICIANS/H/" or "MUSICIANS/H" alike, ignoring ASCII case, with
    // '\' as '/'. "" and "/" are the root.
    std::optional<std::uint32_t> findFolder(std::string_view path) const;

    // A tune by HVSC path, as findFolder() compares them.
    std::optional<std::uint32_t> findPath(std::string_view hvscPath) const;
    // The tunes with an MD5, those in HVSC's own folders first. Usually one; a user's
    // copy of an HVSC tune elsewhere in the collection adds another.
    std::span<const std::uint32_t> findMd5(const Md5& md5) const;

    // A tune's song lengths in milliseconds, subtune 1 first; SongLengths::unknownLength
    // for one that couldn't be read. Empty when Songlengths.md5 doesn't have the tune.
    std::span<const std::uint32_t> lengthsMs(const LibraryTune& tune) const;
    std::optional<std::uint32_t> lengthMs(const LibraryTune& tune, std::uint32_t subtune) const;

    // The tune's whole header; nullopt without one.
    std::optional<TuneInfo> tuneInfo(const LibraryTune& tune) const;
    // Where the tune's file is; empty without a collection.
    std::filesystem::path filePath(const LibraryTune& tune) const;
    std::optional<StilEntry> stilEntry(const LibraryTune& tune) const;
    // Its own entry, else that of another copy of it (the same MD5), HVSC's first: a copy
    // kept elsewhere in the collection has none of its own. StilEntry::path() says whose.
    std::optional<StilEntry> stilEntryOfAnyCopy(const LibraryTune& tune) const;
    std::vector<BugList::Report> bugReports(const LibraryTune& tune, unsigned subtune = 0) const;

    // Heap bytes held by the index itself, and by its sources.
    std::size_t memoryBytes() const;
    std::size_t sourceMemoryBytes() const;
    double buildSeconds() const { return buildSeconds_; }

    // The search text (search.cpp): every tune's fields folded (text_fold.h), each field
    // followed by '\x01', tunes one after another in index order. A tune's fields start
    // at textBounds(i)[field] and its text ends at textBounds(i)[textFieldCount].
    std::string_view searchText() const { return text_; }
    const std::array<std::uint32_t, textFieldCount + 1>& textBounds(std::uint32_t tune) const
    {
        return textBounds_[tune];
    }
    // How often each byte occurs in searchText(), so a search can look for a term's
    // rarest byte first.
    const std::array<std::uint32_t, 256>& byteCounts() const { return byteCounts_; }

private:
    friend class IndexBuilder;
    LibraryIndex() = default;

    IndexSources sources_;
    IndexMode mode_ = IndexMode::Empty;
    unsigned hvscVersion_ = 0;
    std::string paths_; // every tune's path, which LibraryTune::path points into
    std::vector<LibraryTune> tunes_;
    std::vector<LibraryFolder> folders_;
    std::vector<std::uint32_t> children_; // each folder's children, contiguous
    std::vector<std::uint32_t> childBegin_; // children_[childBegin_[f], childBegin_[f + 1])
    std::vector<std::uint32_t> lengths_;
    std::vector<std::uint32_t> byPath_; // tune numbers in path order, ignoring case
    std::vector<std::uint32_t> byMd5_;  // tune numbers in MD5 order
    std::string text_;
    std::vector<std::array<std::uint32_t, textFieldCount + 1>> textBounds_;
    std::array<std::uint32_t, 256> byteCounts_{};
    double buildSeconds_ = 0.0;
};

// Browser order of two HVSC paths (LibraryIndex): negative when a comes first. Folder
// names, then file names, compared as search folds them (text_fold.h: case and Latin
// accents ignored, so "Öhman" sorts with "ohman"), ties broken by the bytes; a folder's
// own files come before its subfolders.
int compareBrowserOrder(std::string_view a, std::string_view b);

} // namespace flipsid::library
