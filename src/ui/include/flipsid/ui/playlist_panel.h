// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Playlist panel (DESIGN §4.4, §5): the playlist as a table, the entry that plays
// marked as the lists mark it (▶ and the playing colour, only when it was played from
// here). Tunes come in from the Browser's, Search's and Liked Songs' menus, by dragging
// rows from them, or by dropping files and folders from the file manager anywhere on the
// window (the app adds those). Rows are selected as in a file manager (click, Cmd/Ctrl,
// Shift; the arrows, Page Up/Down, Home and End, with Shift to extend), moved by dragging
// or with Alt and those keys (the selection follows them),
// played with Enter or a double click, and removed with Delete. A filter box shows only
// the matching entries; it changes what's shown, never what plays next.

#pragma once

#include <flipsid/player/player.h>
#include <flipsid/ui/library_view.h>
#include <flipsid/ui/selection.h>

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct ImVec2;

namespace flipsid::ui {

struct Commands;

// Whether an entry has every filter term (library::searchTerms(), folded) in its title,
// subtune name, author, HVSC path or file. No terms: true.
bool playlistFilterMatches(const library::LibraryIndex* index, const PlaylistEntry& entry,
                           const std::vector<std::string>& terms);

// The collection's tune an entry is for: the one at its HVSC path, else the first with its
// MD5; nullopt for a tune the collection doesn't have.
std::optional<std::uint32_t> tuneOfEntry(const library::LibraryIndex& index, const PlaylistEntry& entry);

// How long playing the entries takes (#348), for the status row.
struct PlaylistLength {
    std::uint64_t ms = 0;     // the entries with a known length
    std::size_t unknown = 0;  // entries that have a subtune of no known length (not in ms)
};
// Each subtune entry by its own length (`entryOverrides`: not in Liked Songs) > the
// collection's override > Songlengths.md5. A whole tune as it plays: all its subtunes, less
// the short ones under Just Songs, or only its start one (PlayModes). Duplicates count each
// time, as playing them does. `rows`: the ones counted; null for every entry.
PlaylistLength playlistLength(const Playlist& playlist, const std::vector<std::size_t>* rows,
                              const LibraryView& library, bool entryOverrides);

// A tab in the playlists' tab strip: where it starts in the strip and how wide it is.
struct TabExtent {
    float offset = 0.0f;
    float width = 0.0f;
};

// The strip's scroll position after one click on its left (dir < 0) or right arrow: the
// next tab that isn't wholly shown on that side lines up with that edge. `tabs` are in
// strip order, `visible` is how much of the strip shows. Not clamped at the right end.
float tabStripStep(std::span<const TabExtent> tabs, float scroll, float visible, int dir);

class PlaylistPanel {
public:
    // Tabs (DESIGN §4.4): the open playlists by id, in tab order, and the one in front.
    // Saved with the settings.
    const std::vector<std::string>& openPlaylists() const { return open_; }
    const std::string& activePlaylist() const { return active_; }
    // Rows just added to playlist `id` (#409): in the tab in front, they're selected once
    // the changed playlist arrives, and the list scrolls just enough to show `newest`, the
    // latest one (a playlist's last, at the bottom; Liked Songs' first, at the top). Another
    // tab's are left alone.
    void showAdded(const std::string& id, std::vector<std::size_t> rows, std::size_t newest)
    {
        if (id != active_ || rows.empty()) {
            return;
        }
        selectAfterChange_ = PendingSelection{std::move(rows), newest};
    }
    // The playlist in front with that entry selected and scrolled to (the SID chips
    // window's song list, #315).
    void revealEntry(std::string_view id, std::size_t row)
    {
        openPlaylist(id);
        reveal_ = std::pair(std::string(id), row);
    }
    void setOpenPlaylists(std::vector<std::string> open, std::string active);
    // A tab for the playlist (when it hasn't one), brought to the front.
    void openPlaylist(std::string_view id);
    void closePlaylist(std::string_view id);
    // Asks for a new name, or whether to delete it (popups over the panel).
    void askRename(std::string_view id);
    void askDelete(std::string_view id);
    // New Playlist: asks for its name (a free one offered, selected), then makes it with
    // `entries` and opens it.
    void askNewPlaylist(std::vector<PlaylistEntry> entries);
    // "Enter…" for a subtune's length everywhere (#143): asks for it, starting with
    // length.ms (a little field at the mouse).
    void askTuneLength(const TuneLength& length);
    // The same for one entry's length in its playlist, starting with startMs.
    void askEntryLength(const std::string& playlist, std::size_t row, std::uint32_t startMs);

    // A panel like the others (#471): closed by `open`. Alone in a dock node it shows no
    // dock tab row; its own tab bar has a grip that drags the window and an X then.
    void draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
              SelectionModel& selection, Commands& commands);

    // Tab's stops (MainWindow): the keys go to the filter box (when there is one: the
    // playlist isn't empty), or to the list, next frame, which selects the row it had last
    // (or its first shown row).
    void focusFilter() { focusFilter_ = true; }
    void focusList() { focusList_ = true; }
    bool hasFilter() const { return playlist_ && !playlist_->entries.empty(); }

    // The selected entries, in playlist order.
    std::vector<std::size_t> selectedRows() const;


    // Files dragged from the file manager (SDL's drop events, in ImGui's screen
    // coordinates): where they're over now, for the insertion line (nullopt: not dragging),
    // and where a drop at a point goes: nullopt when it isn't on the panel (the end of the
    // playlist, then), else in front of that entry, as rows dragged within the app go.
    void setExternalDrag(std::optional<std::pair<float, float>> at);
    std::optional<std::size_t> dropPlace(float x, float y) const;
    bool onPanel(float x, float y) const;

    // Tunes with several subtunes were dropped: ask which to add, at `at` (the drop's place
    // on the screen; nullopt: the mouse). One tune: its start subtune, one picked, or all;
    // several (a folder): all their subtunes, or each one's start subtune.
    void askHowToAdd(std::vector<WholeTune> tunes, std::optional<std::size_t> before, bool play,
                     std::optional<std::pair<float, float>> at);

    // The entry in this row of the open playlist selected, as a click selects it (a debug
    // action); nothing past the end.
    void selectEntry(std::size_t row, SelectionModel& selection);
    // That row's right-click menu opened at the next frame (a debug action).
    void openEntryMenu(std::size_t row) { menuRow_ = row; }
    // Every row shown selected, as Cmd/Ctrl+A selects them (a debug action).
    void selectAllEntries();

private:
    void clickRow(std::size_t row, SelectionModel& selection);
    void selectRow(std::size_t row, SelectionModel& selection);
    void handleKeys(SelectionModel& selection, Commands& commands);
    void drawTabBar(bool* open, Commands& commands);
    void drawTabMenu(const PlaylistItem& item, Commands& commands);
    void drawRenameAndDelete(Commands& commands);
    // Its file changed outside flipSID with changes here too (#367): which to keep.
    void drawOutsideBar(const PlaylistItem& item, Commands& commands);
    // Tunes or rows dropped on another playlist (its tab): added, or copied (moved with
    // Shift).
    void acceptOnPlaylist(const std::string& id, Commands& commands);
    bool showsLiked() const { return active_ == likedPlaylistId; }
    // The state below belongs to the tab in front; the others' wait here.
    void showTab(const std::string& id);
    void drawMenu(std::size_t row, Commands& commands);
    // The menu's overrides (DESIGN §4.4 "Overrides"): the entry's own length (#320), and
    // taking it back.
    void drawOverrideMenus(std::size_t row, const std::vector<std::size_t>& rows, Commands& commands);
    void drawLengthQuestion(Commands& commands);
    // Whether `row` is what plays or is paused, its own subtune: its position is a length.
    bool playsNow(std::size_t row) const;
    // What an entry plays without a length of its own: the user's for the tune everywhere,
    // else Songlengths', else nullopt. And those two apart.
    std::optional<std::uint32_t> ownLength(const PlaylistEntry& entry) const;
    std::optional<std::uint32_t> everywhereLength(const PlaylistEntry& entry) const;
    std::optional<std::uint32_t> hvscLength(const PlaylistEntry& entry) const;
    void drawHowToAdd(Commands& commands);
    // Asks to remove `rows`, and picks the row to select once they're gone: the one after
    // them, else the one before, else none (an empty playlist).
    void removeRows(std::vector<std::size_t> rows, Commands& commands);
    // Asks to move `rows` in front of `before`; the selection follows them.
    void moveRows(std::vector<std::size_t> rows, std::size_t before, Commands& commands);
    // Dragged tunes into entries: a whole tune becomes all its subtunes, except a single
    // one with several, which is asked about. Returns nullopt when it asks.
    std::optional<PlaylistAdd> resolveDrop(std::vector<PlaylistEntry> entries,
                                           std::optional<std::size_t> before);
    // A tune's subtune count and start subtune, from the index (1 and 1 when it doesn't
    // have the tune).
    std::pair<std::uint32_t, std::uint32_t> songsOf(const PlaylistEntry& entry) const;
    // The entries shown (all of them without a filter), in playlist order, made again when
    // the playlist, the index or the filter changes.
    void updateShown();
    bool filtering() const { return filterText_[0] != '\0'; }
    // Where a row is among the shown ones, or the next shown one's when it's hidden.
    std::size_t shownPosition(std::size_t row) const;
    // The index's tune an entry is (the one at its HVSC path when there are two).
    std::optional<std::uint32_t> tuneOf(const PlaylistEntry& entry) const;
    // Where it plays from: the collection's file, else the one it was added from.
    std::string fileOf(const PlaylistEntry& entry) const;

    const LibraryView* library_ = nullptr; // this frame's
    const PlayerSnapshot* player_ = nullptr; // this frame's
    std::shared_ptr<const Playlist> playlist_;
    std::set<std::size_t> selected_;
    std::optional<std::size_t> menuRow_; // openEntryMenu()'s
    std::optional<std::size_t> anchor_; // where a Shift-click's range starts
    // After a removal or a move: what to select when the changed playlist arrives (no rows:
    // nothing), and the cursor's row.
    struct PendingSelection {
        std::vector<std::size_t> rows;
        std::optional<std::size_t> cursor;
    };
    std::optional<PendingSelection> selectAfterChange_;
    std::optional<std::pair<std::string, std::size_t>> reveal_; // revealEntry()
    std::optional<std::size_t> cursor_; // the row the keys move from
    bool scrollToCursor_ = false;
    // Playlist Follows Playback (#467): when the playlist goes on to another entry on its
    // own, the list centres on it, unless the user has used the list in the last
    // followDelay seconds (they're busy with it); with Next or Previous it always does
    // (they asked for it). Not one the user picked here. A playlist behind its tab
    // centres when it comes to the front. The cursor moves along only when it sat on the
    // entry that played, alone.
    void followPlaying(const LibraryView& library, SelectionModel& selection);
    void noteInput(); // the list was used just now
    struct EntryRef {
        std::string playlist;
        std::size_t row = 0;
        bool operator==(const EntryRef&) const = default;
    };
    std::optional<EntryRef> lastPlaying_;  // last frame's playing entry
    std::optional<EntryRef> follow_;       // the entry to centre on, when the list is left alone
    std::optional<EntryRef> playedByUser_; // picked here: no follow when it starts
    std::optional<std::size_t> scrollToRow_; // centred, by followPlaying()
    std::uint32_t lastEntrySteps_ = 0;       // the view's, last frame
    double lastInput_ = -1.0e9;    // ImGui time of the last use of the list in front
    float lastScrollY_ = 0.0f;     // the list's scroll last frame: a change is the user's…
    int ownScrollFrames_ = 0;      // …unless it was ours, these frames
    std::size_t pageRows_ = 10; // rows in view last frame
    std::uint64_t selectionGeneration_ = 0; // the SelectionModel's, when we selected
    std::optional<library::Md5> playingMd5_;
    std::shared_ptr<const Playlist> duplicatesFor_;
    // The status row's length (#348), kept until any of what it is counted from changes.
    struct LengthKey {
        std::shared_ptr<const Playlist> playlist;
        std::shared_ptr<const library::LibraryIndex> index;
        std::shared_ptr<const library::UserSongLengths> userLengths;
        std::string filter;
        bool allSubtunes = false;
        bool justSongs = false;
        std::uint32_t skipShorterMs = 0;
        bool entryOverrides = false;
        bool operator==(const LengthKey&) const = default;
    };
    LengthKey lengthFor_;
    PlaylistLength length_;
    std::size_t duplicates_ = 0;
    PlayState playState_ = PlayState::Empty;

    std::array<char, 256> filterText_{};
    bool focusFilter_ = false;
    bool focusList_ = false;

    std::vector<std::string> open_;
    std::string active_;
    std::string front_;   // brought to the front next frame
    std::string shownId_; // whose state the members hold
    struct TabState {
        std::set<std::size_t> selected;
        std::optional<std::size_t> anchor;
        std::optional<std::size_t> cursor;
        std::array<char, 256> filterText{};
    };
    std::map<std::string, TabState> stash_;
    std::set<std::string> placed_; // tabs put at where listening stopped this session (#371)
    std::string renaming_;
    std::array<char, 128> renameText_{};
    bool openRename_ = false;
    std::string deleting_;
    bool openDelete_ = false;
    std::array<char, 128> newName_{};
    std::vector<PlaylistEntry> newEntries_;
    bool openNew_ = false;
    std::vector<std::size_t> shown_;
    std::shared_ptr<const Playlist> shownFor_;
    std::shared_ptr<const library::LibraryIndex> shownIndex_;
    std::string shownFilter_;

    struct HowToAdd {
        std::string playlist; // where they go
        std::vector<WholeTune> tunes;
        std::optional<std::size_t> before;
        bool play = false;
        std::optional<std::pair<float, float>> at;
    };
    std::optional<HowToAdd> howToAdd_;
    // "Enter…" for an entry's length: the entry asked about, known by its tune too, since
    // the playlist can change under the question.
    struct LengthQuestion {
        std::string playlist;
        std::size_t row = 0;
        library::Md5 md5;
        std::uint32_t subtune = 0;
        // For the tune everywhere instead (#143): no playlist or row then.
        bool everywhere = false;
        std::string hvscPath;
    };
    std::optional<LengthQuestion> lengthQuestion_;
    std::array<char, 32> lengthText_{};
    bool openLengthQuestion_ = false;
    bool openHowToAdd_ = false;
    // The rows drawn last frame (screen y) and the panel, for drops from the file manager.
    struct RowSpan {
        std::size_t row;
        float top;
        float bottom;
    };
    std::vector<RowSpan> rowSpans_;
    float left_ = 0.0f, top_ = 0.0f, right_ = 0.0f, bottom_ = 0.0f;
    std::optional<std::pair<float, float>> externalDrag_;
};

// Shown as "Playlists" (#471); the id stays "Playlist", or every saved layout would lose
// the panel's place (the ini file keys windows by the id's hash).
inline constexpr const char* playlistPanelName = "Playlists###Playlist";
inline constexpr const char* playlistPanelTitle = "Playlists"; // its label, the settings' key

} // namespace flipsid::ui
