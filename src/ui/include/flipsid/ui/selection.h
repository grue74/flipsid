// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the user has selected in the library, which the Tune info panel follows (DESIGN
// §5.3): a tune, known by its HVSC MD5 (§4.1) with its HVSC path as a hint, or a folder.
// The Browser and the Search results set it, and later playlists. It outlives indexes: a
// rescan makes a new index, in which the selection is found again by path, then by MD5.
// Plain data, UI thread only.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/md5.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace flipsid::ui {

struct LibrarySelection {
    std::optional<library::Md5> md5; // a tune's; nullopt for a folder
    // HVSC path: "/MUSICIANS/H/Hubbard_Rob/Commando.sid", or a folder's ending in '/'.
    std::string path;
    std::uint32_t subtune = 0; // a tune's, 1-based; 0: the tune as a whole (its start song)
    bool likedSongs = false;   // the Browser's Liked Songs folder (no md5, no path)
    // A playlist's entry (its tab's row, or its row under the playlist in the Browser):
    // the playlist's id and the entry's place, so Tune Info can show what the entry has of
    // its own. Empty for a tune picked anywhere else.
    std::string playlist{};
    std::size_t entry = 0;
    // The file a playlist entry or a liked song plays from (UTF-8), for one the collection
    // doesn't have: Tune Info reads its header (#351). Empty for the library's own.
    std::string file{};

    bool isFolder() const { return !md5.has_value(); }
    bool operator==(const LibrarySelection&) const = default;
};

class SelectionModel {
public:
    // Where the selection was made, so a panel can tell its own from another's.
    enum class Source : std::uint8_t { None, Browser, Search, Playlist };

    void select(LibrarySelection selection, Source source)
    {
        if (selected_ != selection || source_ != source) {
            selected_ = std::move(selection);
            source_ = source;
            ++generation_;
        }
    }
    void clear()
    {
        if (selected_) {
            selected_.reset();
            source_ = Source::None;
            ++generation_;
        }
    }
    const std::optional<LibrarySelection>& selected() const { return selected_; }
    Source source() const { return source_; }
    // Goes up with every change, so views can cache what they show for it.
    std::uint64_t generation() const { return generation_; }

private:
    std::optional<LibrarySelection> selected_;
    Source source_ = Source::None;
    std::uint64_t generation_ = 0;
};

// The selected tune in an index: by path when the MD5 there matches (a user's copy of an
// HVSC tune has the same MD5 elsewhere), else by MD5, HVSC's own copy first. nullopt for
// a folder or a tune the index doesn't have.
std::optional<std::uint32_t> findSelectedTune(const library::LibraryIndex& index,
                                              const LibrarySelection& selection);

} // namespace flipsid::ui
