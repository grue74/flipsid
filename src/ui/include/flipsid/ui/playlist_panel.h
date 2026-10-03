// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Playlist panel (DESIGN §4.4, §5): the playlist as a table, the entry that plays
// marked as the lists mark it (▶ and the playing colour, only when it was played from
// here). Tunes come in from the Browser's, Search's and Liked Songs' menus, by dragging
// rows from them, or by dropping files and folders from the file manager (the app adds
// those, droppedOnPlaylist()). Rows are selected as in a file manager (click, Cmd/Ctrl,
// Shift), dragged to reorder, played with Enter or a double click, and removed with Delete.

#pragma once

#include <flipsid/player/player.h>
#include <flipsid/ui/library_view.h>
#include <flipsid/ui/selection.h>

#include <cstddef>
#include <optional>
#include <set>
#include <vector>

struct ImVec2;

namespace flipsid::ui {

struct Commands;

class PlaylistPanel {
public:
    void draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
              SelectionModel& selection, Commands& commands);

    // Whether a point (in ImGui's screen coordinates, as SDL's drop events give them) is on
    // the panel as last drawn: files dropped there are added, not played.
    bool contains(float x, float y) const;

    // The selected entries, in playlist order.
    std::vector<std::size_t> selectedRows() const;

private:
    void clickRow(std::size_t row, SelectionModel& selection);
    void selectRow(std::size_t row, SelectionModel& selection);
    void handleKeys(SelectionModel& selection, Commands& commands);
    void drawMenu(std::size_t row, Commands& commands);
    // The index's tune an entry is (the one at its HVSC path when there are two).
    std::optional<std::uint32_t> tuneOf(const PlaylistEntry& entry) const;
    // Where it plays from: the collection's file, else the one it was added from.
    std::string fileOf(const PlaylistEntry& entry) const;

    const LibraryView* library_ = nullptr; // this frame's
    std::shared_ptr<const Playlist> playlist_;
    std::set<std::size_t> selected_;
    std::optional<std::size_t> anchor_; // where a Shift-click's range starts
    std::optional<std::size_t> cursor_; // the row the keys move from
    bool scrollToCursor_ = false;
    std::uint64_t selectionGeneration_ = 0; // the SelectionModel's, when we selected
    std::optional<library::Md5> playingMd5_;
    float minX_ = 0.0f, minY_ = 0.0f, maxX_ = 0.0f, maxY_ = 0.0f; // the panel, last frame
};

inline constexpr const char* playlistPanelName = "Playlist";

} // namespace flipsid::ui
