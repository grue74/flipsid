// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// HVSC's song length database, DOCUMENTS/Songlengths.md5 (DESIGN §4.3). It works from a
// full HVSC or on its own: the file alone gives every HVSC tune's lengths by MD5, and its
// comment lines give each tune's HVSC path, which helps when there's no collection. The
// user overlay (songlengths.user.md5) has the same format and parses the same way.
//
// The format, as HVSC #85 has it (CRLF line ends, 61157 entries):
//
//   [Database]
//   ; /DEMOS/0-9/10_Orbyte.sid
//   5f08a730b280e54fd1e75a7046b93fdc=1:17
//   ; /MUSICIANS/H/Hubbard_Rob/Commando.sid
//   6d019ecba831a9f853675aac29a61c10=3:55.594 1:01.288 0:06 ...
//
// One m:ss[.mmm] per subtune, subtune 1 first. The fraction has 1-3 digits and is a
// decimal fraction of a second ("0:03.5" is 3500 ms), as libsidplayfp reads it. Older
// files marked lengths with letters in brackets ("3:12(G)"); those are ignored.
//
// Memory: one sorted array of fixed-size entries (the MD5, and where its lengths and path
// are) plus one array of lengths and one string of paths, about 4.5 MB for HVSC #85
// (hvsc test). Lookups are binary searches. A loaded database is immutable, so any
// number of threads may read it.

#pragma once

#include <flipsid/library/md5.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid::library {

class SongLengths {
public:
    // A subtune whose length couldn't be read. It keeps its place, so the subtunes after
    // it still get theirs.
    static constexpr std::uint32_t unknownLength = std::numeric_limits<std::uint32_t>::max();

    // What a parse found, for the log.
    struct Stats {
        std::size_t entries = 0;    // tunes (after dropping duplicates)
        std::size_t lengths = 0;    // subtune lengths, including unreadable ones
        std::size_t badLengths = 0; // lengths that couldn't be read (kept as unknownLength)
        std::size_t badLines = 0;   // not blank, a comment, a section or an entry
        std::size_t duplicates = 0; // entries for an MD5 seen before; the last one wins
    };

    SongLengths() = default;

    // Parses the text of a Songlengths.md5 (or the user overlay). Never fails: what it
    // can't read is skipped and counted in stats. Entries count only outside sections or
    // in [Database].
    static SongLengths parse(std::string_view text, Stats* stats = nullptr);

    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }
    bool contains(const Md5& md5) const { return find(md5) != nullptr; }

    // A subtune's length (1-based) in milliseconds; nullopt when the tune isn't in the
    // database, has fewer subtunes, or the length couldn't be read.
    std::optional<std::uint32_t> lengthMs(const Md5& md5, std::uint32_t subtune) const;
    // All of a tune's lengths in milliseconds, subtune 1 first (unknownLength for the ones
    // that couldn't be read); empty when the tune isn't in the database.
    std::span<const std::uint32_t> lengthsMs(const Md5& md5) const;
    // The path from the comment line before the entry, e.g. "/MUSICIANS/H/Hubbard_Rob/
    // Commando.sid": relative to the HVSC root, with '/'. Empty when there was none.
    std::string_view pathHint(const Md5& md5) const;

    // One entry, for going through the whole database (the library lists a tune for each
    // entry when there's no collection): i is 0..size()-1, in MD5 order.
    struct EntryView {
        Md5 md5;
        std::span<const std::uint32_t> lengthsMs; // as lengthsMs(md5)
        std::string_view pathHint;                // as pathHint(md5)
    };
    EntryView entry(std::size_t i) const;

    // Heap bytes held, for the log.
    std::size_t memoryBytes() const;

private:
    struct Entry {
        Md5 md5;
        std::uint32_t lengthsBegin = 0; // into lengths_
        std::uint32_t pathBegin = 0;    // into paths_
        std::uint16_t lengthCount = 0;
        std::uint16_t pathSize = 0;
    };

    const Entry* find(const Md5& md5) const;

    std::vector<Entry> entries_; // sorted by MD5, unique
    std::vector<std::uint32_t> lengths_;
    std::string paths_;
};

// Where HVSC keeps the database, relative to its root (C64Music/).
std::filesystem::path songLengthsPath(const std::filesystem::path& hvscRoot);

struct SongLengthsLoad {
    std::shared_ptr<const SongLengths> database; // null when the file couldn't be read
    SongLengths::Stats stats;
    std::string error; // why the file couldn't be read
    double seconds = 0.0; // reading and parsing
};

// Reads and parses a file: HVSC's DOCUMENTS/Songlengths.md5, or one on its own. A file
// over 64 MB is refused (HVSC #85's is 5.2 MB).
SongLengthsLoad loadSongLengths(const std::filesystem::path& file);

// Loads a database on a thread of its own, so the UI never waits for the disk. onDone
// runs on that thread once the result is ready(), e.g. to wake the UI's event loop; it
// must not destroy the loader. The destructor waits for the load to finish.
class SongLengthsLoader {
public:
    SongLengthsLoader(std::filesystem::path file, std::function<void()> onDone = {});
    ~SongLengthsLoader();
    SongLengthsLoader(const SongLengthsLoader&) = delete;
    SongLengthsLoader& operator=(const SongLengthsLoader&) = delete;

    bool ready() const { return ready_.load(std::memory_order_acquire); }
    // The result, once ready(); empty (null database, no error) before that. Only once:
    // it moves the result out.
    SongLengthsLoad take();

private:
    SongLengthsLoad result_;
    std::atomic<bool> ready_{false};
    std::thread thread_;
};

} // namespace flipsid::library
