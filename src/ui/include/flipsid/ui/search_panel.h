// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Search panel (DESIGN §5.4): a field that searches the library as you type, filters,
// and a table of the results that sorts by any column. Enter or a double-click plays the
// selected tune; selecting one sets the SelectionModel, which the tune info panel follows.
//
// The panel never searches itself. It hands its query to the app (SearchCommands::search),
// which gives it to the LibraryService's search thread, and shows the results that come
// back for the query it sent last: results for an older query are dropped, and until the
// new ones arrive the table keeps the previous ones. Sorting is part of the query, so a
// click on a column header sorts on that thread too (61k tunes in a few milliseconds).
//
// Keys: Cmd/Ctrl+F focuses the field (MainWindow). In the field, Up/Down move the selection
// in the results and Enter plays it (the first result when nothing is selected); Esc clears
// the field. In the table, Up/Down, Page Up/Down, Home/End move the selection and Enter
// plays it.
//
// Pure ImGui like the other panels: the tests draw it with a hand-made index.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/search.h>
#include <flipsid/player/player.h>
#include <flipsid/ui/library_view.h>
#include <flipsid/ui/selection.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace flipsid::ui {

// Paces the queries while the user types. A change after a quiet spell goes out at once;
// changes within `interval` of the last query sent wait until the interval is up and go
// out together as one query. So a single keystroke gets its results as fast as the search
// can make them, and fast typing asks for at most ten searches a second, the last one
// always among them. Time is in seconds, from any fixed point (ImGui::GetTime()).
class SearchThrottle {
public:
    static constexpr double defaultInterval = 0.1;

    explicit SearchThrottle(double interval = defaultInterval) : interval_(interval) {}

    // The query as it is at `now`: returns it when it should be sent now.
    std::optional<library::SearchQuery> update(const library::SearchQuery& query, double now);
    // Seconds until a query that's being held back is due; nullopt when none is.
    std::optional<double> dueIn(double now) const;
    // The last query sent; an empty query before the first, which needs no search.
    const library::SearchQuery& sent() const { return sent_; }

private:
    double interval_;
    library::SearchQuery sent_;
    std::optional<double> sentAt_;
    bool held_ = false;
};

struct SearchCommands {
    std::optional<library::SearchQuery> search; // LibraryService::search()
    std::optional<PlayRequest> play;
    std::optional<LikeRequest> like; // Liked Songs, from a row's menu
    std::optional<TuneMarkerRequest> setTuneMarker; // a row's Marker menu (#369)
    std::vector<TrashFile> askTrash;    // a custom tune's Move to Trash (Commands::askTrash)
    std::vector<std::string> trashFiles; // the same Shift-clicked
    std::optional<PlaylistAdd> addToPlaylist;
    TuneChanges tunes; // a row's Override Everywhere (#158, #143)
    ShowRequests show; // a row's Show menu
    ListOptions options; // the gear menu (#407)
    bool openSettings = false;
    // Draw again after this many seconds even without input (a query held back).
    std::optional<double> redrawIn;

    // The results for a new query, shown for the first time in this frame, for the log:
    // how long from the change (a keystroke, a filter, a sort) to seeing them.
    struct Shown {
        std::string text;
        std::size_t tunes = 0;
        double querySeconds = 0.0;   // the search itself, on its thread
        double latencySeconds = 0.0; // from the frame that changed the query to this one
    };
    std::optional<Shown> shown;
};

class SearchPanel {
public:
    // Draws the panel as a window named searchPanelName; `open` is its close button.
    SearchCommands draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
                        SelectionModel& selection);

    // Brings the panel to the front and puts the keyboard focus in its field, its text
    // selected (Cmd/Ctrl+F).
    void focus();

    // What the user would otherwise type, pick or click (debug actions, tests).
    void setText(std::string_view text);
    void setFilters(library::SearchFilters filters);
    void setSort(library::SearchSort sort);
    // A result's subtunes shown under it, or hidden (#374, a debug action).
    void toggleSubtunesOf(std::size_t row) { toggleSubtunes(row); }
    // Every copy of a tune, or one per MD5 (#370); the Show Duplicates checkbox.
    void setDuplicates(bool duplicates) { query_.duplicates = duplicates; }
    void selectRow(std::size_t row);
    // To the front, with the tune of this MD5 selected when the results have it
    // (Cmd/Ctrl+B from the Browser, #407); the text field doesn't take the keys.
    void showTune(const library::Md5& md5)
    {
        frontRequested_ = true;
        tuneRequested_ = md5;
    }
    void playSelected(); // as Enter does
    void openFilters();  // the Filters popup

    // The query as the panel has it now, sent or not.
    const library::SearchQuery& query() const { return query_; }
    // The results in the table.
    const std::shared_ptr<const library::SearchResults>& shownResults() const { return shown_; }
    std::optional<std::size_t> selectedRow() const { return selectedRow_; }

private:
    const LibraryView* library_ = nullptr; // this frame's
    const PlayerSnapshot* player_ = nullptr; // this frame's
    struct Selected {
        std::shared_ptr<const library::LibraryIndex> index;
        std::uint32_t tune = 0;
    };

    void accept(std::shared_ptr<const library::SearchResults> results, double now,
                SelectionModel& selection, SearchCommands& commands);
    void drawSearchRow(SelectionModel& selection, SearchCommands& commands);
    void drawFiltersPopup();
    void drawFilterTags();
    void drawStatusLine(const LibraryView& library, SearchCommands& commands);
    void drawTable(SelectionModel& selection, SearchCommands& commands);
    void handleTableKeys(SelectionModel& selection, SearchCommands& commands);
    void moveSelection(std::ptrdiff_t delta, SelectionModel& selection);
    void select(std::size_t row, SelectionModel& selection);
    void play(std::size_t row, SearchCommands& commands) const;
    void readSortSpecs();
    void syncRangeFields();

    library::SearchQuery query_;
    library::SearchQuery lastQuery_; // query_ at the end of the last frame
    SearchThrottle throttle_;
    double changedAt_ = 0.0;   // ImGui time of the last change to the query
    bool latencyShown_ = true; // the last change's results have been reported
    std::shared_ptr<const library::SearchResults> shown_;

    std::array<char, 256> text_{};
    bool textSet_ = false; // by setText(), over what the field may be editing
    bool focusRequested_ = false;
    // Enter came before the results for the words typed: play the first of them when
    // they come, rather than a row of the words before's.
    std::optional<library::SearchQuery> playFirstOf_;
    bool tableSettingsChecked_ = false;
    std::optional<library::SearchSort> sortRequested_;
    std::optional<std::size_t> rowRequested_;
    bool frontRequested_ = false;              // showTune()
    std::optional<library::Md5> tuneRequested_;
    bool playRequested_ = false;
    bool filtersRequested_ = false;

    std::optional<std::size_t> selectedRow_;
    std::optional<Selected> selected_;
    std::uint64_t selectionGeneration_ = 0; // the SelectionModel's, as this panel left it
    bool scrollToSelection_ = false;
    bool scrollToTop_ = false;
    std::size_t pageRows_ = 10;

    // The range filters' fields: the text being typed, and whether it reads as a range.
    std::array<char, 32> subtunesText_{};
    std::array<char, 32> lengthText_{};
    std::array<char, 32> yearText_{};
    std::array<bool, 3> rangeInvalid_{};
    std::array<bool, 3> rangeEditing_{};
    // The author and released filters' fields, and whether they're being typed in.
    std::array<char, 128> authorText_{};
    bool authorEditing_ = false;
    std::array<char, 128> releasedText_{};
    bool releasedEditing_ = false;

    // The playing tune's MD5, looked up once per tune.
    std::shared_ptr<const TuneInfo> playingTune_;
    std::optional<library::Md5> playingMd5_;
    std::shared_ptr<const LikedSongs> liked_; // the library view's, for the rows' menus
    PlayList playingList_ = PlayList::Library; // what plays was started from
    bool marking_ = false;                     // marksPlaying()
    std::uint32_t playingSubtune_ = 0;

    // Tunes open to show their subtunes (#374), by HVSC path, and the rows that makes: a
    // hit, or one of its subtunes under it.
    struct DisplayRow {
        std::size_t hit = 0;
        std::uint32_t subtune = 0; // 0: the tune's own row
    };
    const std::vector<DisplayRow>& displayRows();
    void toggleSubtunes(std::size_t hit);
    void drawSubtuneRow(const DisplayRow& row, SelectionModel& selection, SearchCommands& commands);
    std::set<std::string, std::less<>> openTunes_;
    std::uint64_t openGeneration_ = 0;
    std::vector<DisplayRow> displayRows_;
    // Held, not a raw pointer: while the query is empty the rows aren't rebuilt, and new
    // results at a freed one's address passed for the old ones, out of range (a crash).
    std::shared_ptr<const library::SearchResults> displayFor_;
    std::uint64_t displayGeneration_ = ~std::uint64_t{0};
    std::uint32_t selectedSubtune_ = 0; // a subtune row of selectedRow_'s tune; 0: the tune
};

inline constexpr const char* searchPanelName = "Search";

} // namespace flipsid::ui
