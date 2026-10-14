// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A library index made from the fake collection (fake_collection.h): scanned, with its
// Songlengths.md5, STIL.txt and BUGlist.txt, or from its Songlengths.md5 alone. For the
// tests of what's built on the index (the browser's tree and filter, the tune details).

#pragma once

#include "fake_collection.h"

#include <flipsid/library/buglist.h>
#include <flipsid/library/library_index.h>
#include <flipsid/library/scanner.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/stil.h>

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace flipsid::test {

struct FakeLibraryOptions {
    bool scan = true; // false: Songlengths.md5 (and STIL, BUGlist) only
    // STIL.txt's text instead of the collection's own, e.g. with a folder's entry.
    std::optional<std::string> stil;

    // (g++ 10 warns about the members designated initializers leave out.)
    static FakeLibraryOptions songLengthsOnly()
    {
        FakeLibraryOptions options;
        options.scan = false;
        return options;
    }
    static FakeLibraryOptions withStil(std::string text)
    {
        FakeLibraryOptions options;
        options.stil = std::move(text);
        return options;
    }
};

inline std::shared_ptr<const library::LibraryIndex> buildFakeIndex(const FakeCollection& collection,
                                                                   FakeLibraryOptions options = {})
{
    const std::filesystem::path docs = collection.root() / "DOCUMENTS";
    library::IndexSources sources;
    sources.songLengths = library::loadSongLengths(docs / "Songlengths.md5").database;
    REQUIRE(sources.songLengths);
    std::string error;
    if (options.stil) {
        sources.stil = std::make_shared<const library::StilDatabase>(
            library::StilDatabase::parse(*options.stil));
    } else {
        auto stil = library::StilDatabase::load(docs / "STIL.txt", error);
        REQUIRE_MESSAGE(stil, error);
        sources.stil = std::make_shared<const library::StilDatabase>(std::move(*stil));
    }
    auto bugs = library::BugList::load(docs / "BUGlist.txt", error);
    REQUIRE_MESSAGE(bugs, error);
    sources.bugList = std::make_shared<const library::BugList>(std::move(*bugs));
    if (options.scan) {
        const library::ScanResult scan = library::scanCollection(collection.root(), nullptr);
        REQUIRE_MESSAGE(scan.catalog, scan.error);
        sources.catalog = scan.catalog;
    }
    auto index = library::LibraryIndex::build(std::move(sources));
    REQUIRE(index);
    return index;
}

inline std::uint32_t tuneAt(const library::LibraryIndex& index, std::string_view hvscPath)
{
    const auto tune = index.findPath(hvscPath);
    REQUIRE_MESSAGE(tune, hvscPath);
    return *tune;
}

inline std::uint32_t folderAt(const library::LibraryIndex& index, std::string_view hvscPath)
{
    const auto folder = index.findFolder(hvscPath);
    REQUIRE_MESSAGE(folder, hvscPath);
    return *folder;
}

} // namespace flipsid::test
