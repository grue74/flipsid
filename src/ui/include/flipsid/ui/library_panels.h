// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The library's panels (DESIGN §5): the Browser, HVSC's folder tree with a filter box, and
// Tune info, everything known about the selected tune (§5.3). Like the player's panels
// they're pure ImGui: they draw what the app hands them in a LibraryView (library_view.h)
// and ask for things through Commands (main_window.h). The models they draw are
// browser_tree.h and tune_details.h, which are tested without ImGui.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/library_service.h>
#include <flipsid/library/tree_filter.h>
#include <flipsid/player/player.h>
#include <flipsid/ui/browser_tree.h>
#include <flipsid/ui/library_view.h>
#include <flipsid/ui/selection.h>
#include <flipsid/ui/tune_details.h>

#include <array>
#include <functional>
#include <vector>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace flipsid::ui {

struct Commands;

// What STIL calls a subtune: its NAME, else the TITLE of the tune it covers with that
// tune's ARTIST; a tune with one subtune: its file's. A copy outside HVSC's path gets
// HVSC's entry. Empty when STIL doesn't say. Several TITLEs (a medley) name it only at a
// position: the one whose time "(1:09)" or "(0:15-1:01)" covers positionMs. Without one, a
// single TITLE names it as it is, time and all.
struct SubtuneName {
    std::string title;  // "Overture [from The Barber of Seville]"
    std::string artist; // "Rossini"; none for a NAME
    bool cover = false; // from a TITLE: the subtune covers another tune
    bool empty() const { return title.empty(); }
    // "Overture [from The Barber of Seville] by Rossini": the display's, and the tooltips'.
    std::string full() const;
    // "Overture": the title without what's in brackets, for lists and menus with little
    // room (user decision 2026-10-25, #376).
    std::string brief() const;
};
SubtuneName subtuneNameOf(const library::LibraryIndex* index, const library::Md5& md5,
                          std::string_view hvscPath, std::uint32_t subtune,
                          std::optional<std::uint64_t> positionMs = std::nullopt);
// Its full() text; empty when STIL doesn't name it.
std::string subtuneName(const library::LibraryIndex* index, const library::Md5& md5,
                        std::string_view hvscPath, std::uint32_t subtune,
                        std::optional<std::uint64_t> positionMs = std::nullopt);
// STIL's AUTHOR for the subtune (its own block; a one-subtune tune's file block): in a
// file by several composers, who wrote that one, e.g. Last_Ninja_Remix.sid's #1 is Anthony
// Lees's though the header says Reyn Ouwehand. Empty when STIL doesn't say.
std::string subtuneAuthor(const library::LibraryIndex* index, const library::Md5& md5,
                          std::string_view hvscPath, std::uint32_t subtune);
// The subtune's author where a row or the display names one: subtuneAuthor(), else
// tuneAuthor (the header's).
std::string authorOf(const library::LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath,
                     std::uint32_t subtune, std::string_view tuneAuthor);
// "Overture [from X] (1:09)" without "[from X]", its spaces tidied; the text itself when
// it's nothing but brackets.
std::string withoutBrackets(std::string_view text);

// A subtune in a list: "#3 Overture", then "by Rossini", dim after it; "#3" when STIL
// doesn't name it. `full` is the whole of it for a tooltip: "#3 Overture [from The Barber
// of Seville] by Rossini".
struct SubtuneLabel {
    std::string text;
    std::string by;
    std::string full;
    bool cover = false; // SubtuneName::cover
    std::string line() const; // "#3 Overture by Rossini"
    // For a row's tooltip: `full` when the row was cut or shortened, else "".
    std::string tip(bool cut) const;
};
SubtuneLabel subtuneLabelOf(const library::LibraryIndex* index, const library::Md5& md5,
                            std::string_view hvscPath, std::uint32_t subtune);
// The cover icon (#376) at x, y (a line's top left, screen) when it fits before maxX, dim;
// on a tune's row, `tip` is the covered tune for its tooltip ("A cover: …").
void coverMark(float x, float y, float maxX, const std::string& tip);

// The Browser's and Search's gear button and its menu (#407, ListOptions).
ListOptions listOptionsButton(const LibraryView& library, bool busy);

// The same in one string: "#3 Overture by Rossini".
std::string subtuneLabel(const library::LibraryIndex* index, const library::Md5& md5,
                         std::string_view hvscPath, std::uint32_t subtune);


// Every subtune of a tune, in order: what adding a whole tune to the playlist adds.
std::vector<PlaylistEntry> allSubtunes(const PlaylistEntry& tune, std::uint32_t songs);
// The same without its sound effects and jingles (DESIGN §4.3 "Short subtunes"): the
// subtunes known to be shorter than LibraryView::skipShorterMs, by the length each plays
// for everywhere. All of them when that's off, when the collection doesn't have the tune,
// or when it would leave none. What "add" does unless all are asked for.
std::vector<PlaylistEntry> songSubtunes(const LibraryView& library, const PlaylistEntry& tune, std::uint32_t songs);
// "0:15 and longer": what such an item leaves in, for its hint. Empty when it's off.
std::string skipHint(const LibraryView& library);
// What "Just songs" (the subtunes mode) passes over as too short; 0 when that mode isn't
// on. The lists show those subtunes dim.
std::uint32_t justSongsShorterMs(const LibraryView& library);
// The subtunes of a tune "Just songs" passes over ([s - 1]), by the length each plays for
// everywhere; empty when the mode is off or none are.
std::vector<bool> passedOverSubtunes(const LibraryView& library, const library::LibraryTune& tune);
// Such a subtune's row: dim (push, pop), and its tooltip: "Just songs passes over it:
// shorter than 0:15".
void pushPassedOver();
void popPassedOver();
std::string passedOverTip(const LibraryView& library);

// A playlist entry for a tune of the index (subtune 0: the whole tune, which is how drags
// carry it until the playlist decides), with its paths and names as hints; and one for a
// liked song.
PlaylistEntry playlistEntry(const library::LibraryIndex& index, std::uint32_t tune,
                            std::uint32_t subtune);
PlaylistEntry playlistEntry(const LikedSong& song, const library::LibraryIndex* index);

// What a playlist is called in tabs and the Browser: "Liked Songs", its name, or
// "Playlist" when it has none.
std::string playlistName(const PlaylistItem& item);

// Rows dragged out of a playlist tab: which playlist and which of its entries. Dropped in
// the same playlist they move; on another one (its tab or its Browser row) they're copied,
// or moved with Shift.
inline constexpr const char* rowsPayload = "FLIPSID_PLAYLIST_ROWS";
struct DraggedRows {
    std::string playlist;
    std::vector<std::size_t> rows;
};
DraggedRows& draggedRows();

// Dragging tunes between the panels (ImGui's payloads are plain bytes): the source puts
// what it drags here and sends dragPayload; the playlist takes them when dropped.
inline constexpr const char* dragPayload = "FLIPSID_TUNES";
std::vector<PlaylistEntry>& draggedTunes();
// Starts a drag of `entries` from the item just drawn, with a label for the tooltip. Call
// after the item; does nothing when it isn't being dragged. `entries` is called only then
// (a folder's thousands of tunes are made once, at the start of a drag).
void dragTunes(const std::function<std::vector<PlaylistEntry>()>& entries, const char* label);
// The song that plays (a tune is loaded) as a playlist entry, for a drag from the display
// (#380): the collection's tune when it has it, else the file.
PlaylistEntry playingEntry(const PlayerSnapshot& player, const LibraryView& library);

// In a drop target over a playlist (a tab, its Browser row): dragged tunes are added to
// it, whole ones as their subtunes without the short ones (songSubtunes(); the index says
// how many there are; without it, one); rows of another playlist are copied, or moved
// with Shift.
void acceptPlaylistDrop(const std::string& id, const LibraryView& library, Commands& commands);

// The "Add to" submenu (`label`: "Add 9 Subtunes to" where it's several): Liked Songs
// first (liking them), every other playlist but `except`, then New Playlist, each taking
// what `entries` gives. Returns what was picked.
std::optional<PlaylistAdd> addToPlaylistsMenu(const LibraryView& library,
                                              const std::function<std::vector<PlaylistEntry>()>& entries,
                                              std::string_view except = {}, const char* label = "Add to");

// A whole playlist's menu items, for its tab and its Browser row: "Add to" another playlist
// (all its entries) and Remove Duplicates (but Liked Songs has none).
void playlistMenuItems(const LibraryView& library, const PlaylistItem& item, Commands& commands);
// The "Export Playlist" submenu for the playlist `id` (empty: the one in front), with the
// two ways an .m3u file can name its tunes.
void exportPlaylistMenu(std::string_view id, bool enabled, Commands& commands);

// Overrides in the tunes' menus (DESIGN §4.4 "Overrides", #158).
// The Chip and Profile submenus of an Override menu, with what's chosen now ticked (chip:
// 6581, 8580 or 0; profile: an id or empty). What was picked: a chip takes the profile
// away and a profile the chip, since one of them plays; "As the Tune Says" and "None"
// take just their own.
struct SoundPick {
    std::optional<std::uint16_t> chip;
    std::optional<std::string> profile;
};
// baseChip (6581, 8580 or 0) is what plays without a chip chosen here: that item is off,
// since picking it would change nothing (headerChipOf(), entryBaseChipOf()).
std::optional<SoundPick> soundMenus(const LibraryView& library, std::uint16_t chip, std::string_view profile,
                                    std::uint16_t baseChip = 0);
// "SID" (#315): which named SIDs of the collection it plays on, for a tune everywhere or
// for a playlist entry. `current` is its choice (ids, in the tune's SID order), `chips` its
// SID count (1-3). A further SID is picked among the SIDs on the first one's unit: two
// units run on clocks of their own. Returns the new choice, empty for Automatic; nullopt
// when nothing was picked. Not shown without named SIDs.
std::optional<std::vector<std::string>> sidChoiceMenu(const LibraryView& library,
                                                      std::span<const std::string> current, unsigned chips);
// The tune's SID count by the index (1-3), 1 when it isn't known.
unsigned sidCountOf(const LibraryView& library, const library::Md5& md5);
// What a chip chosen for the tune everywhere, or for an entry of it, is measured against
// (tune_overrides.h); 0 for a tune the collection doesn't have.
std::uint16_t headerChipOf(const LibraryView& library, const library::Md5& md5);
std::uint16_t entryBaseChipOf(const LibraryView& library, const library::Md5& md5);
// A tune for "Override Everywhere".
struct TuneRef {
    library::Md5 md5;
    std::string hvscPath;
    // The subtune whose length the menus are about (#143): a playlist entry's, or a whole
    // tune's start subtune. 0: none.
    std::uint32_t subtune = 0;
    // A whole tune (Browser, Search): how many subtunes it has, each with its own length
    // in the menus. 0 for a playlist entry, which is the one subtune.
    std::uint32_t songs = 0;
};
// Where the player is in that subtune of that tune, when it's what plays or is paused: a
// length to set. player may be null.
std::optional<std::uint32_t> playingPositionMs(const PlayerSnapshot* player, const library::Md5& md5,
                                               std::uint32_t subtune);
// The "Override Everywhere" submenu for these tunes: their chip or profile wherever they
// play (overrides.json, the whole tune's), and for one tune its subtunes' lengths
// (songlengths.user.md5): from the player's position, or typed (TuneChanges::askLength).
void overrideEverywhereMenu(const LibraryView& library, const PlayerSnapshot* player,
                            std::span<const TuneRef> tunes, TuneChanges& changes);
// For a "Reset Override" menu: how many of the tunes have a chip and a profile, and how
// many of their subtunes a length, chosen everywhere, and the items that take them back (none for a
// count of 0).
struct EverywhereCounts {
    std::size_t chips = 0;
    std::size_t profiles = 0;
    std::size_t lengths = 0;
    std::size_t sids = 0; // tunes with a SID chosen, for the whole or a subtune (#315)
    std::size_t kinds() const { return (chips != 0) + (profiles != 0) + (lengths != 0) + (sids != 0); }
};
EverywhereCounts everywhereCounts(const LibraryView& library, std::span<const TuneRef> tunes);
void resetEverywhereItems(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes);
// A whole "Reset Override" menu of just those, for lists without overrides of their own.
void resetEverywhereMenu(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes);
// Takes back everything the tunes have everywhere ("All").
void resetEverywhere(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes);

// The "Show" submenu of a tune's menu: In Browser (every file of the collection with that
// MD5 when there are several, HVSC's own first; never a playlist's row), All by Author and
// All in Same Folder (Search). hvscPath says which of several copies a row is.
void showMenu(const LibraryView& library, const library::Md5& md5, std::string_view hvscPath,
              ShowRequests& show);

// The "Add" items of a tune's menu (Browser, Search). One subtune: "Add to Active
// Playlist" and "Add to >". More: first its subtunes without the short ones ("Add 9
// Subtunes to Active Playlist", when some are left out), then all of them, its start one,
// one picked from a submenu, and the same choice for another playlist ("Add 9 Subtunes to
// >", "Add All 11 Subtunes to >"). Returns what was picked; PlaylistAdd::playlist is
// empty for the playlist in front.
std::optional<PlaylistAdd> addToPlaylistMenu(const LibraryView& library, std::uint32_t tune);
// Colour markers in the library (#369): a tune's Marker ▸ menu, and its marker's colour.
std::optional<TuneMarkerRequest> tuneMarkerMenu(const LibraryView& library, const library::LibraryTune& tune);
std::optional<std::uint32_t> libraryMarkerColor(const LibraryView& library, const library::Md5& md5,
                                                std::uint32_t subtune = 0); // an ImU32

// A custom tune's file that a menu can move to the Trash (user request 2026-10-28).
struct TrashFile {
    std::string file; // UTF-8
    std::string name; // the tune's title, for the question
};
// The file of index tune `tune`, when it's a custom tune: one outside HVSC's own folders
// (category Other), whose file is there. None for HVSC's: an update would bring them back,
// and their MD5s are what the user's data refers to.
std::optional<TrashFile> trashableTune(const library::LibraryIndex& index, std::uint32_t tune);
// The item that moves them to the Trash, `label` and "…": greyed out, saying why, when
// `files` is empty. Picked, they go to askTrash, to be asked about (Commands::askTrash), or
// with Shift held to trashFiles.
void trashMenuItem(const char* label, std::vector<TrashFile> files, std::vector<TrashFile>& askTrash,
                   std::vector<std::string>& trashFiles);

// The "Like" item of a tune's context menu (Liked Songs, DESIGN §4.4): a toggle for a tune
// with one subtune, else a submenu with one per subtune. `file` is where it plays from
// (empty: unknown). Returns what was picked. For the Browser and Search. The submenu starts
// with Like All N Subtunes, and Like N Subtunes without the short ones as songSubtunes()
// leaves them, given in `all` as an add to Liked Songs, which keeps their order.
std::optional<LikeRequest> likeMenu(const LikedSongs* liked, const LibraryView& library,
                                    const library::LibraryTune& tune, std::string_view file,
                                    std::optional<PlaylistAdd>& all);
// The per-subtune items of that submenu, checked when liked, each with its length.
// Those "Just songs" passes over are dim, as in Play Subtune.
std::optional<LikeRequest> likeSubtuneItems(const LikedSongs& liked, const LibraryView& library,
                                            const library::LibraryTune& tune, std::string_view file);

class BrowserPanel {
public:
    void draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
              SelectionModel& selection, Commands& commands);
    // Opens a tune's folders, selects it and scrolls to it (e.g. from Tune info).
    void reveal(std::uint32_t tune) { pendingReveal_ = tune; }
    // Its tab to the front, nothing else (a debug action, to see what following did).
    void toFront() { frontRequested_ = true; }
    // Lists a playlist's entries under its row, as its arrow does (place: among the
    // Playlists folder's playlists).
    void openPlaylistHere(std::uint32_t place) { tree_.setOpen({BrowserRow::Kind::Playlist, 1, place}, true); }
    // A tune's subtunes shown under it (#374, a debug action).
    void openTuneHere(std::uint32_t tune) { tree_.setOpen({BrowserRow::Kind::Tune, 0, tune}, true); }
    // A tune row's right-click menu, and one of its submenus by its label (a debug action).
    void openTuneMenu(std::uint32_t tune, std::string submenu)
    {
        menuTune_ = tune;
        menuSubmenu_ = std::move(submenu);
    }
    // What the filter box shows; the caller runs the filter.
    void setFilterText(std::string_view text);
    // Tab's stops (MainWindow): the keys go to the filter box, or to the list, next frame.
    // The list goes back to the row it last selected (another panel's selection may have
    // moved its cursor since), or selects its first row.
    void focusFilter() { focusFilter_ = true; }
    void focusList()
    {
        focusList_ = true;
        restoreOwnRow_ = true;
    }

private:
    void syncSelection(const SelectionModel& selection);
    // Opens a tune's folder and moves the cursor to it, as Search's selection or a new
    // tune playing asks (#407): not selecting it (the selection stays the other panel's)
    // nor coming to the front. Folders opened only for the last one close again.
    void follow(std::uint32_t tune);
    std::vector<std::uint32_t> followOpened_;
    void select(std::size_t row, SelectionModel& selection);
    void handleKeys(SelectionModel& selection, Commands& commands);
    void activate(std::size_t row, Commands& commands); // Enter or a double click
    void drawRows(SelectionModel& selection, Commands& commands);
    void drawTuneMenu(std::uint32_t tune, Commands& commands);
    void drawFolderMenu(std::uint32_t folder, Commands& commands);
    void drawLikedRow(std::size_t row, std::uint32_t song, bool selected, Commands& commands,
                      std::optional<std::size_t>& clicked, std::optional<std::size_t>& activated);
    void drawLikedMenu(std::uint32_t song, Commands& commands);
    // One of a tune's subtunes, under it (#374).
    void drawSubtuneRow(std::size_t row, const BrowserRow& subtune, bool selected, Commands& commands,
                        std::optional<std::size_t>& clicked, std::optional<std::size_t>& activated);
    void drawSubtuneMenu(std::uint32_t tune, std::uint32_t subtune, Commands& commands);
    void drawPlaylistsFolderRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                                std::optional<std::size_t>& clicked);
    void drawPlaylistRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                         std::optional<std::size_t>& clicked, std::optional<BrowserRow>& toggled);
    // A playlist's entry under its row, and the entry itself (null when it's gone).
    void drawPlaylistEntryRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                              std::optional<std::size_t>& clicked, std::optional<std::size_t>& activated);
    const PlaylistEntry* playlistEntryOf(const BrowserRow& row) const;
    // Every tune below a folder (with a filter, the matching ones), whole (subtune 0, for
    // the playlist to ask about), or as entries: all their subtunes, or each one's start
    // subtune; and every liked song shown.
    std::vector<PlaylistEntry> folderTunes(std::uint32_t folder) const;
    enum class FolderAdd : std::uint8_t { Songs, All, Starts }; // without the short ones, all, start ones
    std::vector<PlaylistEntry> folderEntries(std::uint32_t folder, FolderAdd which) const;
    std::vector<PlaylistEntry> likedEntries() const;
    // Where a liked song plays from: the collection's file, else the one it was liked from.
    std::string likedFile(std::uint32_t song) const;
    void drawStatus(const LibraryView& library, Commands& commands);
    const TuneRowText& rowText(std::uint32_t tune);

    BrowserTree tree_;
    const LibraryView* library_ = nullptr; // this frame's
    const PlayerSnapshot* player_ = nullptr; // this frame's
    std::array<char, 256> filterText_{};
    // The selected row, as the tree's rows have it (not a row number: rows move).
    std::optional<BrowserRow> cursor_;
    std::uint64_t selectionGeneration_ = ~std::uint64_t{0};
    std::optional<std::uint32_t> pendingReveal_;
    bool frontRequested_ = false; // toFront()
    bool appearing_ = false;      // this frame, its tab came to the front
    bool scrollToCursor_ = false;
    bool centreCursor_ = false;
    bool scrollToTop_ = false;
    std::string shownFilter_; // the text of the filter the rows are for
    bool focusList_ = false;
    bool focusFilter_ = false;
    bool playlistsToggled_ = false; // the Playlists folder's arrow, this frame
    bool restoreOwnRow_ = false;
    std::optional<BrowserRow> ownRow_; // the row the Browser itself selected last
    int pageRows_ = 10; // rows in view, for Page Up/Down
    // Formatted rows of the tree's index; cleared with a new one, or when it grows too big.
    std::unordered_map<std::uint32_t, TuneRowText> rowTexts_;
    std::optional<std::uint32_t> menuTune_; // openTuneMenu()'s
    std::string menuSubmenu_;
    // The playing tune's MD5, to mark its row.
    std::shared_ptr<const TuneInfo> playingTune_;
    std::optional<library::Md5> playingMd5_;
    std::uint32_t playingSubtune_ = 0;
    PlayList playingList_ = PlayList::Library;
    bool marking_ = false; // marksPlaying()
};

class TuneInfoPanel {
public:
    // Shows the selection (the Browser's, Search's or the playlist's); with Follow
    // playback, also each tune that starts playing, until the next selection.
    void draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
              const SelectionModel& selection, Commands& commands);

    bool followPlayback() const { return followPlayback_; }
    void setFollowPlayback(bool follow) { followPlayback_ = follow; }
    // A value's menu opened at the next frame (#378, a debug action): "author", "released"
    // or "stil" (the first STIL line that has one).
    void openValueMenu(std::string which) { openMenu_ = std::move(which); }

private:
    void update(const LibraryView& library, const PlayerSnapshot& player,
                const SelectionModel& selection);
    // The heart after the title: the liked state of what plays or what's selected.
    void drawHeart(const LibraryView& library, const PlayerSnapshot& player,
                   const SelectionModel& selection, Commands& commands);

    TuneDetails details_;
    // What details_ was made from.
    std::shared_ptr<const library::LibraryIndex> index_;
    std::uint64_t selectionGeneration_ = ~std::uint64_t{0};
    std::shared_ptr<const TuneInfo> playing_;
    std::uint32_t defaultLengthMs_ = 0;
    bool showsSelection_ = false;
    bool showsPlaying_ = false;
    std::shared_ptr<const LikedSongs> liked_;
    std::string openMenu_; // openValueMenu()'s
    bool followPlayback_ = false;   // the toggle
    bool followingPlayback_ = false; // showing what plays, until the next selection
    bool shownFollowing_ = false;    // what details_ was made for
};

// The panel names, which also key their docking state in the ini file.
inline constexpr const char* browserPanelName = "Browser";
inline constexpr const char* tuneInfoPanelName = "Tune Info";

} // namespace flipsid::ui
