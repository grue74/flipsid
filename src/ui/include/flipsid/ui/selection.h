// SPDX-License-Identifier: GPL-2.0-or-later
//
// What the user has selected in the library, which the Tune info panel follows (DESIGN
// §5.3): a tune, known by its HVSC MD5 (§4.1) with its HVSC path as a hint, or a folder.
// The browser sets it, and later the search results and playlists. It outlives indexes: a
// rescan makes a new index, in which the selection is found again by path, then by MD5.
// Plain data, UI thread only.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/md5.h>

#include <cstdint>
#include <optional>
#include <string>

namespace flipsid::ui {

struct LibrarySelection {
    std::optional<library::Md5> md5; // a tune's; nullopt for a folder
    // HVSC path: "/MUSICIANS/H/Hubbard_Rob/Commando.sid", or a folder's ending in '/'.
    std::string path;

    bool isFolder() const { return !md5.has_value(); }
    bool operator==(const LibrarySelection&) const = default;
};

class SelectionModel {
public:
    void select(LibrarySelection selection)
    {
        if (selected_ != selection) {
            selected_ = std::move(selection);
            ++generation_;
        }
    }
    void clear()
    {
        if (selected_) {
            selected_.reset();
            ++generation_;
        }
    }
    const std::optional<LibrarySelection>& selected() const { return selected_; }
    // Goes up with every change, so views can cache what they show for it.
    std::uint64_t generation() const { return generation_; }

private:
    std::optional<LibrarySelection> selected_;
    std::uint64_t generation_ = 0;
};

// The selected tune in an index: by path when the MD5 there matches (a user's copy of an
// HVSC tune has the same MD5 elsewhere), else by MD5, HVSC's own copy first. nullopt for
// a folder or a tune the index doesn't have.
std::optional<std::uint32_t> findSelectedTune(const library::LibraryIndex& index,
                                              const LibrarySelection& selection);

} // namespace flipsid::ui
