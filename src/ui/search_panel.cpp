// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"

#include <flipsid/ui/format.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/search_format.h>
#include <flipsid/ui/search_panel.h>

#include <imgui.h>
#include <imgui_internal.h> // ScrollToItem(), TableSetColumnSortDirection()

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <span>
#include <utility>

namespace flipsid::ui {
namespace {

using library::IndexMode;
using library::LibraryActivity;
using library::LibraryIndex;
using library::LibraryTune;
using library::SearchFilters;
using library::SearchQuery;
using library::SearchResults;
using library::SearchSort;
using library::SortKey;
using widgets::rowLabel;
using widgets::textDim;

constexpr const char* filtersPopupName = "Filters";

// The results table's columns; ColumnUserID is the SortKey. Stretch columns share what the
// fixed ones leave by weight. Released, Path, SIDs and Format start hidden: in the default
// layout's 460 pt (a tab with the Browser) they'd leave Title and Author too narrow to
// read, and the table's context menu (a right-click on the header) shows them. Tune Info
// has the selected tune's path and release anyway.
struct Column {
    const char* name;
    SortKey key;
    float weight;       // stretch columns
    const char* widest; // fixed columns: the widest text they usually show
    ImGuiTableColumnFlags flags = ImGuiTableColumnFlags_None;
};

constexpr Column columns[] = {
    {"Title", SortKey::Title, 3.0f, nullptr, ImGuiTableColumnFlags_NoHide},
    {"Author", SortKey::Author, 2.2f, nullptr},
    {"Released", SortKey::Released, 2.2f, nullptr, ImGuiTableColumnFlags_DefaultHide},
    {"Path", SortKey::Path, 2.6f, nullptr, ImGuiTableColumnFlags_DefaultHide},
    // Big counts and long tunes are what one sorts these for. "Songs", as in the Browser:
    // "Subtunes" made the column twice as wide as its numbers.
    {"Songs", SortKey::Subtunes, 0.0f, "256", ImGuiTableColumnFlags_PreferSortDescending},
    {"Length", SortKey::Length, 0.0f, "00:00", ImGuiTableColumnFlags_PreferSortDescending},
    {"Chip", SortKey::Chip, 0.0f, "2\xC3\x97 8580"},
    {"SIDs", SortKey::Sids, 0.0f, "3",
     ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_DefaultHide},
    {"Format", SortKey::Format, 0.0f, "RSID v4", ImGuiTableColumnFlags_DefaultHide},
    // New columns go last: the table keeps its columns' widths and visibility by their
    // place (#375).
    {"Year", SortKey::Year, 0.0f, "1989", ImGuiTableColumnFlags_DefaultHide},
    {"Size", SortKey::Size, 0.0f, "63.9 KB",
     ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_DefaultHide},
};

int columnOf(SortKey key)
{
    for (int i = 0; i < static_cast<int>(std::size(columns)); ++i) {
        if (columns[i].key == key) {
            return i;
        }
    }
    return -1;
}

template <typename Enum>
constexpr std::uint8_t bit(Enum value)
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(value));
}

struct Toggle {
    const char* label;
    std::uint8_t mask;
    const char* tooltip = nullptr;
};

// Buttons across the row that switch bits of a set on and off. Returns true on a change.
bool bitToggles(const char* id, std::uint8_t& set, std::span<const Toggle> toggles)
{
    ImGui::PushID(id);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float gap = std::max(1.0f, style.FrameBorderSize); // one control, as segmented()
    const auto count = static_cast<float>(toggles.size());
    const float width = std::max(1.0f, (ImGui::GetContentRegionAvail().x - gap * (count - 1.0f)) / count);
    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, style.ItemSpacing.y));
    for (std::size_t i = 0; i < toggles.size(); ++i) {
        const Toggle& toggle = toggles[i];
        if (i > 0) {
            ImGui::SameLine();
        }
        const bool on = (set & toggle.mask) != 0;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_ButtonActive]);
        }
        const float w = i + 1 == toggles.size() ? std::max(1.0f, ImGui::GetContentRegionAvail().x) : width;
        if (ImGui::Button(toggle.label, ImVec2(w, 0.0f))) {
            set = static_cast<std::uint8_t>(set ^ toggle.mask);
            changed = true;
        }
        if (on) {
            ImGui::PopStyleColor(2);
        }
        if (toggle.tooltip != nullptr) {
            ImGui::SetItemTooltip("%s", toggle.tooltip);
        }
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

bool queryIsEmpty(const SearchQuery& query)
{
    return library::searchTerms(query.text).empty() && !query.filters.any();
}

// The same words and filters (the sort may differ).
bool sameSearch(const SearchQuery& a, const SearchQuery& b)
{
    return a.text == b.text && a.filters == b.filters;
}

std::string progressText(const library::LibraryStatus& status)
{
    switch (status.activity) {
    case LibraryActivity::Idle:
    case LibraryActivity::Loading:
        return "Loading the library\xE2\x80\xA6";
    case LibraryActivity::Checking:
        return "Looking through the collection: " + countText(status.foldersChecked) + " folders, " +
               countText(status.filesFound) + " files";
    case LibraryActivity::Reading:
        return "Reading tunes: " + countText(status.filesRead) + " of " + countText(status.filesToRead);
    case LibraryActivity::Indexing:
        return "Building the index\xE2\x80\xA6";
    case LibraryActivity::Saving:
        return "Saving the index cache\xE2\x80\xA6";
    }
    return {};
}

int historyCallback(ImGuiInputTextCallbackData* data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        *static_cast<int*>(data->UserData) += data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
    }
    return 0;
}

// The start of a line of text, shown dimmed or not; HVSC's "<?>" always dimmed.
void text(std::string_view value, bool dim = false)
{
    if (dim || isUnknownText(value)) {
        textDim(value);
    } else {
        ImGui::TextUnformatted(value.data(), value.data() + value.size());
    }
}

// Numbers line up on the right, as in the Browser.
void textRight(std::string_view value)
{
    const float width = ImGui::CalcTextSize(value.data(), value.data() + value.size()).x;
    const float available = ImGui::GetContentRegionAvail().x;
    if (width < available) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
    }
    ImGui::TextUnformatted(value.data(), value.data() + value.size());
}

// Dear ImGui (docking b48d1afbe) reads a table's saved settings back wrongly when only its
// sort was saved: imgui.ini then has one line, for the sorted column, and the columns it
// doesn't list get display order -1, which sorts the sorted column first (and that order is
// saved again). Numbering the unlisted entries as ImGui would have written them makes the
// load come out as saved. Call it before the table's first BeginTable() after a load.
void repairSavedTableOrder(ImGuiID table)
{
    ImGuiTableSettings* settings = ImGui::TableSettingsFindByID(table);
    if (settings == nullptr) {
        return;
    }
    ImGuiTableColumnSettings* saved = settings->GetColumnSettings();
    for (int n = 0; n < settings->ColumnsCount; ++n) {
        if (saved[n].Index == -1) {
            saved[n].Index = static_cast<ImGuiTableColumnIdx>(n);
            saved[n].DisplayOrder = static_cast<ImGuiTableColumnIdx>(n);
        }
    }
}

} // namespace

std::optional<SearchQuery> SearchThrottle::update(const SearchQuery& query, double now)
{
    if (query == sent_) {
        held_ = false;
        return std::nullopt;
    }
    // A frame asked for at exactly the due time must not come out a hair early.
    constexpr double slack = 1e-6;
    if (sentAt_ && now - *sentAt_ < interval_ - slack) {
        held_ = true;
        return std::nullopt;
    }
    sent_ = query;
    sentAt_ = now;
    held_ = false;
    return query;
}

std::optional<double> SearchThrottle::dueIn(double now) const
{
    if (!held_ || !sentAt_) {
        return std::nullopt;
    }
    return std::max(0.0, *sentAt_ + interval_ - now);
}

void SearchPanel::focus()
{
    focusRequested_ = true;
}

void SearchPanel::setText(std::string_view text)
{
    const std::size_t size = std::min(text.size(), text_.size() - 1);
    std::memcpy(text_.data(), text.data(), size);
    text_[size] = '\0';
    query_.text.assign(text_.data(), size);
    textSet_ = true;
}

void SearchPanel::setFilters(SearchFilters filters)
{
    query_.filters = std::move(filters);
}

void SearchPanel::setSort(SearchSort sort)
{
    sortRequested_ = sort;
}

void SearchPanel::selectRow(std::size_t row)
{
    rowRequested_ = row;
}

void SearchPanel::playSelected()
{
    playRequested_ = true;
}

void SearchPanel::openFilters()
{
    filtersRequested_ = true;
}

SearchCommands SearchPanel::draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
                                 SelectionModel& selection)
{
    library_ = &library;
    player_ = &player;
    SearchCommands commands;
    const double now = ImGui::GetTime();
    liked_ = library.liked;
    playingList_ = library.playingList;
    marking_ = marksPlaying(player);
    playingSubtune_ = player.subtune;

    // Only the results of the query sent last: an older query's are stale.
    if (library.searchResults && library.searchResults != shown_ &&
        library.searchResults->query == throttle_.sent()) {
        accept(library.searchResults, now, selection, commands);
    }
    if (player.tune != playingTune_) {
        playingTune_ = player.tune;
        playingMd5_ = player.tune ? library::Md5::fromHex(player.tune->md5) : std::nullopt;
    }
    // Selected in another panel (the Browser, a playlist) or cleared by Tune Info: the
    // highlight here goes, so the table and Tune Info don't show two different tunes.
    if (selection.generation() != selectionGeneration_) {
        selectionGeneration_ = selection.generation();
        if (selection.source() != SelectionModel::Source::Search) {
            selectedRow_.reset();
            selected_.reset();
        }
    }

    if (focusRequested_ || std::exchange(frontRequested_, false)) {
        ImGui::SetNextWindowFocus();
    }
    if (ImGui::Begin(searchPanelName, open)) {
        drawSearchRow(selection, commands);
        drawFilterTags();
        drawStatusLine(library, commands);
        drawTable(selection, commands);
    }
    ImGui::End();

    if (query_ != lastQuery_) {
        lastQuery_ = query_;
        changedAt_ = now;
        latencyShown_ = queryIsEmpty(query_);
    }
    // Typed on after Enter: that Enter was for words no longer there.
    if (playFirstOf_ && !sameSearch(*playFirstOf_, query_)) {
        playFirstOf_.reset();
    }
    // Also while the panel is hidden: a query set by a debug action still goes out.
    if (auto query = throttle_.update(query_, now)) {
        commands.search = std::move(query);
    }
    commands.redrawIn = throttle_.dueIn(now);
    return commands;
}

void SearchPanel::accept(std::shared_ptr<const SearchResults> results, double now,
                         SelectionModel& selection, SearchCommands& commands)
{
    const bool newSearch = !shown_ || !sameSearch(shown_->query, results->query);
    shown_ = std::move(results);
    selectedRow_.reset();
    if (newSearch) {
        // Other words or filters: a new list, read from the top.
        selected_.reset();
        scrollToTop_ = true;
    } else if (selected_ && shown_->index) {
        // Another order, or a new index: keep the selected tune, found again by path when
        // the index is new.
        std::optional<std::uint32_t> tune;
        if (selected_->index == shown_->index) {
            tune = selected_->tune;
        } else if (selected_->index) {
            tune = shown_->index->findPath(selected_->index->tune(selected_->tune).path);
        }
        const auto& hits = shown_->hits;
        const auto found = tune ? std::find_if(hits.begin(), hits.end(),
                                               [&](const library::SearchHit& hit) {
                                                   return hit.tune == *tune;
                                               })
                                : hits.end();
        if (found != hits.end()) {
            selectedRow_ = static_cast<std::size_t>(found - hits.begin());
            selected_ = Selected{shown_->index, *tune};
            scrollToSelection_ = true;
        } else {
            selected_.reset();
        }
    }
    if (playFirstOf_ && sameSearch(*playFirstOf_, shown_->query) && shown_->index) {
        playFirstOf_.reset();
        if (!shown_->hits.empty()) {
            select(0, selection);
            scrollToSelection_ = true;
            play(0, commands);
        }
    }
    // Without an index there was nothing to search; the service searches again when the
    // first index comes, and that's when the user sees results.
    if (!latencyShown_ && shown_->index && shown_->query == query_) {
        latencyShown_ = true;
        commands.shown = SearchCommands::Shown{shown_->query.text, shown_->hits.size(),
                                               shown_->seconds, now - changedAt_};
    }
}

void SearchPanel::drawSearchRow(SelectionModel& selection, SearchCommands& commands)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::size_t filterCount = filterTags(query_.filters).size();
    // "###filters": the same button whatever count it shows.
    const std::string filterLabel =
        filterCount > 0 ? "Filters (" + std::to_string(filterCount) + ")###filters" : "Filters###filters";
    // Filters, and the gear menu in front of it (#407), as the Browser has it.
    const float buttonWidth = ImGui::CalcTextSize(filterLabel.c_str(), nullptr, true).x +
                              style.FramePadding.x * 2.0f + ImGui::GetFrameHeight() + style.ItemSpacing.x;
    ImGui::SetNextItemWidth(
        std::max(ImGui::GetFontSize() * 4.0f,
                 ImGui::GetContentRegionAvail().x - buttonWidth - style.ItemSpacing.x));
    if (textSet_) {
        // A field being edited keeps its own copy of the text and would write it back over
        // the new one: let go of it, so it reads the new text.
        if (ImGui::GetActiveID() == ImGui::GetID("##search")) {
            ImGui::ClearActiveID();
        }
        textSet_ = false;
    }
    if (focusRequested_) {
        ImGui::SetKeyboardFocusHere();
        focusRequested_ = false;
    }
    constexpr ImGuiInputTextFlags flags =
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory |
        ImGuiInputTextFlags_EscapeClearsAll | ImGuiInputTextFlags_AutoSelectAll;
    int move = 0;
    ImGui::SetNextItemAllowOverlap();
    const bool entered = ImGui::InputTextWithHint(
        "##search", "Search titles, authors, released, paths, STIL\xE2\x80\xA6", text_.data(),
        text_.size(), flags, historyCallback, &move);
    widgets::clearButton("##clearSearch", text_.data());
    const bool typing = ImGui::IsItemActive();
    if (std::string_view(text_.data()) != query_.text) {
        query_.text = text_.data();
    }
    if (move != 0) {
        moveSelection(move, selection);
    }
    if (typing) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) {
            moveSelection(static_cast<std::ptrdiff_t>(pageRows_), selection);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
            moveSelection(-static_cast<std::ptrdiff_t>(pageRows_), selection);
        }
    }
    if (entered && !queryIsEmpty(query_)) {
        if (shown_ && sameSearch(shown_->query, query_)) {
            if (!selectedRow_) {
                select(0, selection);
            }
            if (selectedRow_) {
                play(*selectedRow_, commands);
            }
        } else {
            // The table still has the words before's results (dimmed): wait for these.
            playFirstOf_ = query_;
        }
    }

    ImGui::SameLine();
    {
        const library::LibraryStatus* status = library_->status;
        commands.options = listOptionsButton(*library_, status != nullptr &&
                                                            status->activity != LibraryActivity::Idle);
    }
    ImGui::SameLine();
    if (ImGui::Button(filterLabel.c_str()) || filtersRequested_) {
        ImGui::OpenPopup(filtersPopupName);
        filtersRequested_ = false;
    }
    ImGui::SetItemTooltip("Chip, clock, SIDs, format, speed, subtunes, length, year, category, "
                          "STIL and BUGlist");
    // Under the button, lined up with its right edge, so it doesn't cover the field.
    const ImVec2 button = ImGui::GetItemRectMax();
    ImGui::SetNextWindowPos(ImVec2(button.x, button.y + style.ItemSpacing.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 26.0f, 0.0f),
                                        ImVec2(FLT_MAX, FLT_MAX));
    if (ImGui::BeginPopup(filtersPopupName)) {
        drawFiltersPopup();
        ImGui::EndPopup();
    }
}

void SearchPanel::drawFilterTags()
{
    const std::vector<FilterTag> tags = filterTags(query_.filters);
    if (tags.empty()) {
        return;
    }
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const ImGuiStyle& style = ImGui::GetStyle();
    std::optional<FilterKind> remove;
    bool clearAll = false;
    for (std::size_t i = 0; i <= tags.size(); ++i) {
        const bool last = i == tags.size();
        if (last && tags.size() < 2) {
            break;
        }
        // The multiplication sign, as a "remove" cross.
        const std::string label = last ? "Clear all" : tags[i].label + "  \xC3\x97";
        const float width = ImGui::CalcTextSize(label.c_str()).x + style.FramePadding.x * 2.0f;
        if (i > 0) {
            ImGui::SameLine();
            if (ImGui::GetCursorScreenPos().x + width > right) {
                ImGui::NewLine();
            }
        }
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton(label.c_str())) {
            if (last) {
                clearAll = true;
            } else {
                remove = tags[i].kind;
            }
        }
        ImGui::SetItemTooltip(last ? "Remove every filter" : "Remove this filter");
        ImGui::PopID();
    }
    if (clearAll) {
        query_.filters = {};
    } else if (remove) {
        clearFilter(query_.filters, *remove);
    }
}

void SearchPanel::drawStatusLine(const LibraryView& library, SearchCommands& commands)
{
    const library::LibraryStatus* status = library.status;
    const bool busy = status != nullptr && status->activity != LibraryActivity::Idle;
    if (!library.index) {
        textDim(status != nullptr ? progressText(*status) : "No library");
        return;
    }
    const LibraryIndex& index = *library.index;
    if (index.mode() == IndexMode::Empty) {
        ImGui::AlignTextToFramePadding();
        textDim("No tunes to search: set the HVSC folder, or a Songlengths.md5 on its own.");
        ImGui::SameLine();
        if (ImGui::Button("Settings\xE2\x80\xA6")) {
            commands.openSettings = true;
        }
    } else {
        std::string line;
        bool dim = false;
        if (queryIsEmpty(query_)) {
            line = "Type to search " + countText(index.size()) + " tunes";
            if (index.hvscVersion() != 0) {
                line += " (HVSC #" + std::to_string(index.hvscVersion()) + ")";
            }
            dim = true;
        } else if (!shown_ || !sameSearch(shown_->query, query_)) {
            line = shown_ ? resultCountText(shown_->hits.size(), shown_->seconds) : "Searching\xE2\x80\xA6";
            dim = true; // the results of the words or filters before
        } else {
            line = resultCountText(shown_->hits.size(), shown_->seconds);
        }
        if (shown_ && !shown_->hidden.empty()) {
            line += " \xC2\xB7 " + countText(shown_->hidden.size()) +
                    (shown_->hidden.size() == 1 ? " copy hidden" : " copies hidden");
        }
        if (!queryIsEmpty(query_)) {
            ImGui::AlignTextToFramePadding(); // level with the checkbox
        }
        text(line, dim);
        if (!queryIsEmpty(query_)) {
            ImGui::SameLine();
            ImGui::Checkbox("Show duplicates", &query_.duplicates);
            ImGui::SetItemTooltip("Every copy of a tune (the same MD5, such as your own copies of HVSC "
                                  "tunes); without, one per tune, HVSC's own first");
        }
        if (index.mode() == IndexMode::SongLengthsOnly) {
            ImGui::SameLine();
            textDim("\xC2\xB7 from Songlengths.md5 alone: set the HVSC folder to play them");
        }
    }
    if (busy) {
        ImGui::SameLine();
        textDim("\xC2\xB7 " + progressText(*status));
    }
    if (status != nullptr && !status->problems.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(widgets::errorColor(), "%zu problem%s", status->problems.size(),
                           status->problems.size() == 1 ? "" : "s");
        if (ImGui::BeginItemTooltip()) {
            for (const std::string& problem : status->problems) {
                ImGui::BulletText("%s", problem.c_str());
            }
            ImGui::EndTooltip();
        }
    }
    if (queryIsEmpty(query_) && index.mode() != IndexMode::Empty) {
        ImGui::PushTextWrapPos(0.0f);
        textDim("Every word must be somewhere in the title, author, released, path or STIL "
                "entry; \"quotes\" keep a phrase together. Filters alone list every tune that "
                "passes them.");
        ImGui::PopTextWrapPos();
    }
}

void SearchPanel::syncRangeFields()
{
    const SearchFilters& f = query_.filters;
    const std::string texts[] = {countRangeText(f.minSubtunes, f.maxSubtunes),
                                 lengthRangeText(f.minLengthMs, f.maxLengthMs),
                                 countRangeText(f.minYear, f.maxYear)};
    std::array<char, 32>* fields[] = {&subtunesText_, &lengthText_, &yearText_};
    for (std::size_t i = 0; i < 3; ++i) {
        if (rangeEditing_[i]) {
            continue;
        }
        const std::size_t size = std::min(texts[i].size(), fields[i]->size() - 1);
        std::memcpy(fields[i]->data(), texts[i].data(), size);
        (*fields[i])[size] = '\0';
        rangeInvalid_[i] = false;
    }
    if (!authorEditing_) {
        const std::size_t size = std::min(f.author.size(), authorText_.size() - 1);
        std::memcpy(authorText_.data(), f.author.data(), size);
        authorText_[size] = '\0';
    }
    if (!releasedEditing_) {
        const std::size_t size = std::min(f.released.size(), releasedText_.size() - 1);
        std::memcpy(releasedText_.data(), f.released.data(), size);
        releasedText_[size] = '\0';
    }
}

void SearchPanel::drawFiltersPopup()
{
    SearchFilters& f = query_.filters;
    syncRangeFields();
    if (!ImGui::BeginTable("filters", 2, ImGuiTableFlags_SizingFixedFit)) {
        return;
    }
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);

    using library::Category;
    using library::SidModel;
    using library::SongSpeed;
    using library::TuneFormat;
    using library::VideoStandard;

    rowLabel("Chip", true);
    const Toggle chips[] = {
        {"6581", bit(SidModel::Mos6581)},
        {"8580", bit(SidModel::Mos8580)},
        {"Either", bit(SidModel::Both), "The header says the tune plays on both"},
        {"Unknown", bit(SidModel::Unknown)},
    };
    bitToggles("chips", f.chips, chips);

    rowLabel("Clock", true);
    const Toggle clocks[] = {
        {"PAL", bit(VideoStandard::Pal)},
        {"NTSC", bit(VideoStandard::Ntsc)},
        {"Either", bit(VideoStandard::Both), "The header says the tune plays on both"},
        {"Unknown", bit(VideoStandard::Unknown)},
    };
    bitToggles("clocks", f.clocks, clocks);

    rowLabel("SIDs", true);
    {
        // Any, 1, 2, 3, 2 or more: (min, max), 0 open.
        constexpr std::pair<std::uint8_t, std::uint8_t> choices[] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {2, 0}};
        const char* const labels[] = {"Any", "1", "2", "3", "2+"};
        int selected = -1;
        for (int i = 0; i < 5; ++i) {
            if (choices[i].first == f.minSids && choices[i].second == f.maxSids) {
                selected = i;
            }
        }
        if (widgets::segmented("sids", selected, labels)) {
            f.minSids = choices[selected].first;
            f.maxSids = choices[selected].second;
        }
    }

    rowLabel("Format", true);
    const Toggle formats[] = {
        {"PSID", bit(TuneFormat::Psid)},
        {"RSID", bit(TuneFormat::Rsid), "Tunes that need a real C64 environment"},
    };
    bitToggles("formats", f.formats, formats);

    rowLabel("Speed", true);
    const Toggle speeds[] = {
        {"VBI", bit(SongSpeed::Vbi), "Played at the video interrupt (50 Hz PAL, 60 Hz NTSC)"},
        {"CIA", bit(SongSpeed::Cia), "Played by a CIA timer, at any rate"},
    };
    bitToggles("speeds", f.speeds, speeds);

    const auto rangeRow = [this](std::size_t which, const char* label, const char* hint,
                                 std::array<char, 32>& field, auto parse, auto apply) {
        rowLabel(label, true);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool invalid = rangeInvalid_[which];
        if (invalid) {
            ImVec4 tint = widgets::errorColor();
            tint.w = 0.35f;
            ImGui::PushStyleColor(ImGuiCol_FrameBg, tint);
        }
        ImGui::PushID(label);
        const bool edited = ImGui::InputTextWithHint("##range", hint, field.data(), field.size());
        ImGui::PopID();
        rangeEditing_[which] = ImGui::IsItemActive();
        if (invalid) {
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Not a range: %s", hint);
        }
        if (edited) {
            const auto range = parse(std::string_view(field.data()));
            rangeInvalid_[which] = !range;
            if (range) {
                apply(*range);
            }
        }
    };
    rangeRow(0, "Subtunes", "e.g. 2-10, 5+, 1",
             subtunesText_, [](std::string_view t) { return parseCountRange(t, library::maxSongs); },
             [&f](NumberRange r) {
                 f.minSubtunes = static_cast<std::uint16_t>(r.min);
                 f.maxSubtunes = static_cast<std::uint16_t>(r.max);
             });
    rangeRow(1, "Length", "e.g. 1:00-3:00, 5:00+ (any subtune)", lengthText_,
             [](std::string_view t) { return parseLengthRange(t); },
             [&f](NumberRange r) {
                 f.minLengthMs = r.min;
                 f.maxLengthMs = r.max;
             });
    rangeRow(2, "Year", "e.g. 1985-1989, 1990+", yearText_,
             [](std::string_view t) { return parseYearRange(t); },
             [&f](NumberRange r) {
                 f.minYear = static_cast<std::uint16_t>(r.min);
                 f.maxYear = static_cast<std::uint16_t>(r.max);
             });

    rowLabel("Author", true);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##author", "e.g. Matt Gray (the header's, not STIL's)", authorText_.data(),
                                 authorText_.size())) {
        f.author = authorText_.data();
    }
    authorEditing_ = ImGui::IsItemActive();
    ImGui::SetItemTooltip("Tunes whose author has this text in it, so collaborations too");

    rowLabel("Released", true);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##released", "e.g. System 3 (the header's copyright)", releasedText_.data(),
                                 releasedText_.size())) {
        f.released = releasedText_.data();
    }
    releasedEditing_ = ImGui::IsItemActive();
    ImGui::SetItemTooltip("Tunes whose released field has this text in it: a publisher, a group, "
                          "or a year with it (\"1988 System 3\")");

    rowLabel("Category", true);
    const Toggle categories[] = {
        {"Musicians", bit(Category::Musicians)},
        {"Games", bit(Category::Games)},
        {"Demos", bit(Category::Demos)},
        {"Other", bit(Category::Other), "Folders of your own in the collection"},
    };
    bitToggles("categories", f.categories, categories);

    const auto yesNo = [](const char* id, const char* label, std::optional<bool>& value) {
        rowLabel(label, true);
        const char* const labels[] = {"Any", "Yes", "No"};
        int selected = !value ? 0 : *value ? 1 : 2;
        if (widgets::segmented(id, selected, labels)) {
            value = selected == 0 ? std::nullopt : std::optional<bool>(selected == 1);
        }
    };
    yesNo("stil", "STIL entry", f.hasStil);
    yesNo("bug", "In BUGlist", f.hasBug);
    ImGui::EndTable();

    ImGui::Spacing();
    ImGui::BeginDisabled(!f.any());
    if (ImGui::Button("Clear filters")) {
        f = {};
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    textDim("Header filters leave out tunes without a header.");
}

void SearchPanel::readSortSpecs()
{
    ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs();
    if (specs == nullptr) {
        return;
    }
    if (sortRequested_) {
        const SearchSort sort = *sortRequested_;
        sortRequested_.reset();
        if (sort.key == SortKey::Relevance) {
            if (const int column = columnOf(query_.sort.key); column >= 0) {
                ImGui::TableSetColumnSortDirection(column, ImGuiSortDirection_None, false);
            }
        } else if (const int column = columnOf(sort.key); column >= 0) {
            ImGui::TableSetColumnSortDirection(
                column, sort.descending ? ImGuiSortDirection_Descending : ImGuiSortDirection_Ascending,
                false);
        }
        specs = ImGui::TableGetSortSpecs();
    }
    if (specs == nullptr || !specs->SpecsDirty) {
        return;
    }
    SearchSort sort;
    if (specs->SpecsCount > 0) {
        sort.key = static_cast<SortKey>(specs->Specs[0].ColumnUserID);
        sort.descending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
    }
    query_.sort = sort;
    specs->SpecsDirty = false;
}

void SearchPanel::handleTableKeys(SelectionModel& selection, SearchCommands& commands)
{
    // A text field has them: the search field moves the selection itself.
    if (ImGui::GetIO().WantTextInput) {
        return;
    }
    // Routed to this panel while it or its table has the focus; owning the keys keeps
    // ImGui's own keyboard navigation from moving between the rows as well.
    constexpr ImGuiInputFlags repeat = ImGuiInputFlags_Repeat;
    const auto page = static_cast<std::ptrdiff_t>(pageRows_);
    const auto all = static_cast<std::ptrdiff_t>(shown_ ? shown_->hits.size() : 0);
    if (ImGui::Shortcut(ImGuiKey_DownArrow, repeat)) {
        moveSelection(1, selection);
    }
    if (ImGui::Shortcut(ImGuiKey_UpArrow, repeat)) {
        moveSelection(-1, selection);
    }
    if (ImGui::Shortcut(ImGuiKey_PageDown, repeat)) {
        moveSelection(page, selection);
    }
    if (ImGui::Shortcut(ImGuiKey_PageUp, repeat)) {
        moveSelection(-page, selection);
    }
    if (ImGui::Shortcut(ImGuiKey_Home)) {
        moveSelection(-all, selection);
    }
    if (ImGui::Shortcut(ImGuiKey_End)) {
        moveSelection(all, selection);
    }
    const bool enter = ImGui::Shortcut(ImGuiKey_Enter);
    if ((ImGui::Shortcut(ImGuiKey_KeypadEnter) || enter) && selectedRow_) {
        play(*selectedRow_, commands);
    }
}

void SearchPanel::moveSelection(std::ptrdiff_t delta, SelectionModel& selection)
{
    if (!shown_ || shown_->hits.empty() || queryIsEmpty(query_)) {
        return;
    }
    const auto count = static_cast<std::ptrdiff_t>(shown_->hits.size());
    // Without a selection, moving down starts just above the first row and moving up just
    // below the last: Down selects the first, End the last, Up the last.
    const std::ptrdiff_t from = selectedRow_ ? static_cast<std::ptrdiff_t>(*selectedRow_)
                                             : (delta > 0 ? -1 : count);
    const std::ptrdiff_t row = std::clamp<std::ptrdiff_t>(from + delta, 0, count - 1);
    select(static_cast<std::size_t>(row), selection);
    scrollToSelection_ = true;
}

const std::vector<SearchPanel::DisplayRow>& SearchPanel::displayRows()
{
    if (displayFor_ != shown_ || displayGeneration_ != openGeneration_) {
        displayFor_ = shown_;
        displayGeneration_ = openGeneration_;
        displayRows_.clear();
        if (shown_ && shown_->index) {
            displayRows_.reserve(shown_->hits.size());
            for (std::size_t hit = 0; hit < shown_->hits.size(); ++hit) {
                displayRows_.push_back({hit, 0});
                if (openTunes_.empty()) {
                    continue;
                }
                const LibraryTune& tune = shown_->index->tune(shown_->hits[hit].tune);
                if (tune.songs > 1 && openTunes_.contains(tune.path)) {
                    for (std::uint32_t s = 1; s <= tune.songs; ++s) {
                        displayRows_.push_back({hit, s});
                    }
                }
            }
        }
    }
    return displayRows_;
}

void SearchPanel::toggleSubtunes(std::size_t hit)
{
    if (!shown_ || !shown_->index || hit >= shown_->hits.size()) {
        return;
    }
    const LibraryTune& tune = shown_->index->tune(shown_->hits[hit].tune);
    if (tune.songs < 2) {
        return;
    }
    if (const auto it = openTunes_.find(tune.path); it != openTunes_.end()) {
        openTunes_.erase(it);
        if (selectedRow_ == hit) {
            selectedSubtune_ = 0; // its subtune row is gone
        }
    } else {
        openTunes_.emplace(tune.path);
    }
    ++openGeneration_;
}

void SearchPanel::drawSubtuneRow(const DisplayRow& row, SelectionModel& selection, SearchCommands& commands)
{
    const LibraryIndex& index = *shown_->index;
    const std::uint32_t tuneNumber = shown_->hits[row.hit].tune;
    const LibraryTune& tune = index.tune(tuneNumber);
    const std::uint32_t s = row.subtune;
    const bool isSelected = selectedRow_ == row.hit && selectedSubtune_ == s;
    const bool playing = marking_ && playingList_ == PlayList::Library && playingMd5_ && tune.md5 == *playingMd5_ &&
                         playingSubtune_ == s;
    constexpr ImGuiSelectableFlags rowFlags = ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick;
    const std::u8string path = index.filePath(tune).u8string();
    const std::string file(path.begin(), path.end());
    if (ImGui::Selectable("##subtune", isSelected, rowFlags)) {
        selectedRow_ = row.hit;
        selectedSubtune_ = s;
        selected_ = Selected{shown_->index, tuneNumber};
        selection.select(LibrarySelection{tune.md5, std::string(tune.path), s}, SelectionModel::Source::Search);
        selectionGeneration_ = selection.generation();
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !file.empty()) {
            commands.play = PlayRequest{file, s};
        }
    }
    dragTunes([&] { return std::vector<PlaylistEntry>{playlistEntry(index, tuneNumber, s)}; }, tuneTitle(tune).c_str());
    if (ImGui::BeginPopupContextItem("row")) {
        if (ImGui::MenuItem("Play", "Enter", false, !file.empty())) {
            commands.play = PlayRequest{file, s};
        }
        const PlaylistEntry entry = playlistEntry(index, tuneNumber, s);
        if (ImGui::MenuItem("Add to Active Playlist")) {
            commands.addToPlaylist = PlaylistAdd{{entry}, std::nullopt};
        }
        if (auto add = addToPlaylistsMenu(*library_, [&] { return std::vector<PlaylistEntry>{entry}; })) {
            commands.addToPlaylist = std::move(add);
        }
        showMenu(*library_, tune.md5, tune.path, commands.show);
        ImGui::Separator();
        const bool liked = liked_ != nullptr && liked_->contains(tune.md5, s);
        if (ImGui::MenuItem("Like", "L", liked)) {
            commands.like = LikeRequest{tune.md5, s, !liked, file};
        }
        const std::string current = library_->tuneMarkers ? library_->tuneMarkers->find(tune.md5, s) : std::string();
        if (const auto marker = widgets::markerMenu(current, !current.empty())) {
            commands.setTuneMarker = TuneMarkerRequest{{TuneMarkerRequest::Tune{tune.md5, s, std::string(tune.path)}}, *marker};
        }
        ImGui::EndPopup();
    }
    if (isSelected && scrollToSelection_) {
        ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
        scrollToSelection_ = false;
    }
    // Too short for "Just songs": dim, as it won't play in turn.
    const std::vector<bool> passedOver = passedOverSubtunes(*library_, tune);
    const bool dim = !playing && s <= passedOver.size() && passedOver[s - 1];
    const bool rowHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    ImGui::SameLine(0.0f, 0.0f);
    if (playing) {
        ImGui::PushStyleColor(ImGuiCol_Text, widgets::playingColor());
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, widgets::playingColor());
    } else if (dim) {
        pushPassedOver();
    }
    const float gutter = std::round(ImGui::GetFontSize() * 1.2f);
    // Under the title, in from it: "#3" and its STIL name, as the playlists show it.
    const float indent = std::round(ImGui::GetFontSize() * 0.75f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    // The marks under the tune's arrow, and the label in from its title.
    const auto color = libraryMarkerColor(*library_, tune.md5, s);
    if (playing) {
        widgets::drawPlayMark(at.x + gutter, gutter, at.y, color);
    } else if (color) {
        widgets::drawMarkerDot(at.x + gutter, gutter, at.y, *color);
    }
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gutter * 2.0f + indent);
    // A cover's artist dim after its title; the whole line, and why a dim one is, in the
    // tooltip.
    const SubtuneLabel label = subtuneLabelOf(&index, tune.md5, tune.path, s);
    const char* const startNote = s == tune.startSong ? "  (start)" : "";
    const ImVec2 textAt = ImGui::GetCursorScreenPos();
    const float right = textAt.x + ImGui::GetContentRegionAvail().x;
    // A cover's icon after it, as in the Browser, with room kept for it.
    const bool coverIcon = library_->markCovers && label.cover;
    const float iconRoom = coverIcon ? widgets::coverIconWidth() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    float textEnd = 0.0f;
    const bool cut = label.by.empty()
                         ? widgets::cutLine(textAt, right - iconRoom, label.text + startNote, {}, &textEnd)
                         : widgets::cutLine(textAt, right - iconRoom, label.text, label.by + startNote, &textEnd);
    if (coverIcon) {
        coverMark(textEnd + ImGui::GetStyle().ItemInnerSpacing.x, textAt.y, right, {});
    }
    ImGui::Dummy(ImVec2(std::max(textEnd - textAt.x, 0.0f), ImGui::GetTextLineHeight())); // drawn, not an item
    std::string tip = label.tip(cut);
    if (dim) {
        tip += (tip.empty() ? "" : "\n") + passedOverTip(*library_);
    }
    if (rowHovered && !tip.empty()) {
        ImGui::SetTooltip("%s", tip.c_str());
    }
    ImGui::TableNextColumn(); // Author: the subtune's own STIL AUTHOR, else the tune's
    text(authorOf(&index, tune.md5, tune.path, s, tune.author));
    ImGui::TableNextColumn(); // Released
    ImGui::TableNextColumn(); // Path
    ImGui::TableNextColumn(); // Songs
    ImGui::TableNextColumn();
    if (const auto ms = library_->lengthMs(tune, s)) {
        const bool users = library_->userLengths && library_->userLengths->lengthMs(tune.md5, s);
        textRight(formatTime(*ms) + (users ? "*" : ""));
    }
    if (playing) {
        ImGui::PopStyleColor(2);
    } else if (dim) {
        popPassedOver();
    }
}

void SearchPanel::select(std::size_t row, SelectionModel& selection)
{
    if (!shown_ || !shown_->index || row >= shown_->hits.size()) {
        return;
    }
    selectedRow_ = row;
    selectedSubtune_ = 0;
    const std::uint32_t tune = shown_->hits[row].tune;
    selected_ = Selected{shown_->index, tune};
    const LibraryTune& t = shown_->index->tune(tune);
    selection.select(LibrarySelection{t.md5, std::string(t.path), 0}, SelectionModel::Source::Search);
    selectionGeneration_ = selection.generation();
}

void SearchPanel::play(std::size_t row, SearchCommands& commands) const
{
    if (!shown_ || !shown_->index || row >= shown_->hits.size()) {
        return;
    }
    const LibraryIndex& index = *shown_->index;
    // Empty with Songlengths.md5 alone: there's no file to play.
    const std::filesystem::path file = index.filePath(index.tune(shown_->hits[row].tune));
    if (file.empty()) {
        return;
    }
    const std::u8string path = file.u8string();
    // A subtune row picked under it (#374): that subtune.
    commands.play = PlayRequest{std::string(path.begin(), path.end()), selectedRow_ == row ? selectedSubtune_ : 0};
}

void SearchPanel::drawTable(SelectionModel& selection, SearchCommands& commands)
{
    handleTableKeys(selection, commands);

    constexpr ImGuiTableFlags flags =
        ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable |
        ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate | ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
    const float height = std::max(ImGui::GetFrameHeight() * 3.0f, ImGui::GetContentRegionAvail().y);
    if (!tableSettingsChecked_) {
        repairSavedTableOrder(ImGui::GetID("results"));
        tableSettingsChecked_ = true;
    }
    if (!ImGui::BeginTable("results", static_cast<int>(std::size(columns)), flags, ImVec2(0.0f, height))) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    // A header's sort arrow takes this much next to its name (ImGui's TableHeader()).
    const float arrow = std::ceil(ImGui::GetFontSize() * 0.65f + ImGui::GetStyle().FramePadding.x);
    for (const Column& column : columns) {
        if (column.widest != nullptr) {
            // The header's name and its sort arrow, so a sorted "Length" isn't "Len...".
            const float width = std::max(ImGui::CalcTextSize(column.name).x + arrow,
                                         ImGui::CalcTextSize(column.widest).x);
            ImGui::TableSetupColumn(column.name, ImGuiTableColumnFlags_WidthFixed | column.flags,
                                    width, static_cast<ImGuiID>(column.key));
        } else {
            ImGui::TableSetupColumn(column.name, ImGuiTableColumnFlags_WidthStretch | column.flags,
                                    column.weight, static_cast<ImGuiID>(column.key));
        }
    }
    ImGui::TableHeadersRow();
    readSortSpecs();

    const float rowHeight = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
    pageRows_ = std::max<std::size_t>(1, static_cast<std::size_t>((height - rowHeight) / rowHeight) - 1);
    if (scrollToTop_) {
        ImGui::SetScrollY(0.0f);
        scrollToTop_ = false;
    }

    const bool current = shown_ && shown_->index && !queryIsEmpty(query_);
    if (tuneRequested_) {
        if (current) {
            for (std::size_t hit = 0; hit < shown_->hits.size(); ++hit) {
                if (shown_->index->tune(shown_->hits[hit].tune).md5 == *tuneRequested_) {
                    rowRequested_ = hit;
                    break;
                }
            }
        }
        tuneRequested_.reset();
    }
    if (rowRequested_) {
        if (current) {
            select(*rowRequested_, selection);
            scrollToSelection_ = true;
        }
        rowRequested_.reset();
    }
    if (playRequested_ && selectedRow_) {
        play(*selectedRow_, commands);
    }
    playRequested_ = false;
    // The hits, and the subtunes of those open (#374).
    const std::vector<DisplayRow>& display = current ? displayRows() : displayRows_;
    const std::size_t rows = current ? display.size() : 0;
    if (current && rows == 0 && sameSearch(shown_->query, query_)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        textDim("No tunes match.");
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows));
    if (scrollToSelection_ && selectedRow_ && rows != 0) {
        for (std::size_t i = 0; i < display.size(); ++i) {
            if (display[i].hit == *selectedRow_ && display[i].subtune == selectedSubtune_) {
                clipper.IncludeItemByIndex(static_cast<int>(i));
                break;
            }
        }
    }
    const float gutter = std::round(ImGui::GetFontSize() * 1.2f);
    std::optional<std::size_t> toggled; // after the loop: it changes the rows
    std::optional<std::size_t> opened;  // a double-click's: open, not toggled back
    while (clipper.Step()) {
        const LibraryIndex& index = *shown_->index;
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const DisplayRow shownRow = display[static_cast<std::size_t>(row)];
            if (shownRow.subtune != 0) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(row);
                drawSubtuneRow(shownRow, selection, commands);
                ImGui::PopID();
                continue;
            }
            const auto r = shownRow.hit;
            const LibraryTune& tune = index.tune(shown_->hits[r].tune);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(row);
            const bool isSelected = selectedRow_ == r && selectedSubtune_ == 0;
            constexpr ImGuiSelectableFlags rowFlags =
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick;
            // The Title column's right edge: a click left of it opens or closes the
            // subtunes (#374, user decision 2026-10-24), and selects the tune too.
            const float titleRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            const bool opens = tune.songs > 1;
            if (ImGui::Selectable("##row", isSelected, rowFlags)) {
                select(r, selection);
                if (opens && ImGui::GetMousePos().x < titleRight) {
                    (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ? opened : toggled) = r;
                }
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    play(r, commands);
                }
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                select(r, selection);
            }
            dragTunes([&] { return std::vector<PlaylistEntry>{playlistEntry(index, shown_->hits[r].tune, 0)}; },
                      tuneTitle(tune).c_str());
            if (ImGui::BeginPopupContextItem("row")) {
                const bool playable = !index.filePath(tune).empty();
                if (ImGui::MenuItem("Play", "Enter", false, playable)) {
                    play(r, commands);
                }
                if (auto add = addToPlaylistMenu(*library_, shown_->hits[r].tune)) {
                    commands.addToPlaylist = std::move(add);
                }
                showMenu(*library_, tune.md5, tune.path, commands.show);
                ImGui::Separator();
                {
                    const TuneRef ref{tune.md5, std::string(tune.path),
                                      std::max<std::uint32_t>(tune.startSong, 1), tune.songs};
                    overrideEverywhereMenu(*library_, player_, {&ref, 1}, commands.tunes);
                    resetEverywhereMenu(*library_, {&ref, 1}, commands.tunes);
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Copy Path")) {
                    ImGui::SetClipboardText(std::string(tune.path).c_str());
                }
                if (ImGui::MenuItem("Copy MD5")) {
                    ImGui::SetClipboardText(tune.md5.hex().c_str());
                }
                ImGui::Separator();
                const std::filesystem::path file = index.filePath(tune);
                const std::u8string fileText = file.u8string();
                if (auto like = likeMenu(liked_.get(), *library_, tune,
                                         std::string(fileText.begin(), fileText.end()), commands.addToPlaylist)) {
                    commands.like = std::move(like);
                }
                if (auto marker = tuneMarkerMenu(*library_, tune)) {
                    commands.setTuneMarker = std::move(marker);
                }
                ImGui::Separator();
                std::vector<TrashFile> trash;
                if (auto own = trashableTune(index, shown_->hits[r].tune)) {
                    trash.push_back(std::move(*own));
                }
                trashMenuItem((std::string("Move to ") + trashName).c_str(), std::move(trash), commands.askTrash,
                              commands.trashFiles);
                ImGui::EndPopup();
            }
            if (isSelected && scrollToSelection_) {
                ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
                scrollToSelection_ = false;
            }
            ImGui::SameLine(0.0f, 0.0f);
            // The tune that's loaded, when it was played from the library: the whole row in
            // the playing colour and a mark in a gutter every row has, so the title doesn't
            // move.
            const bool playing =
                marking_ && playingList_ == PlayList::Library && playingMd5_ &&
                tune.md5 == *playingMd5_;
            // Its colour marker (#369), in the play mark's gutter: a dot, or the play mark
            // in its colour.
            // A tune with subtunes has no play mark, as in the Browser: the playing
            // subtune's row has it.
            const auto color = libraryMarkerColor(*library_, tune.md5);
            if (playing) {
                ImGui::PushStyleColor(ImGuiCol_Text, widgets::playingColor());
                ImGui::PushStyleColor(ImGuiCol_TextDisabled, widgets::playingColor());
            }
            if (playing && !opens) {
                const ImVec2 at = ImGui::GetCursorScreenPos();
                widgets::drawPlayMark(at.x, gutter, at.y, color);
            } else if (color) {
                const ImVec2 at = ImGui::GetCursorScreenPos();
                widgets::drawMarkerDot(at.x, gutter, at.y, *color);
            }
            if (opens) {
                // The tree's arrow, after the play mark's gutter.
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const bool open = openTunes_.contains(tune.path);
                const float size = ImGui::GetFontSize();
                ImGui::RenderArrow(ImGui::GetWindowDrawList(),
                                   ImVec2(at.x + gutter + (gutter - size * 0.7f) * 0.5f,
                                          at.y + (ImGui::GetTextLineHeight() - size * 0.7f) * 0.5f),
                                   ImGui::GetColorU32(ImGuiCol_Text), open ? ImGuiDir_Down : ImGuiDir_Right, 0.7f);
            }
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gutter * 2.0f);
            text(tuneTitle(tune), !tune.hasHeader);
            // The cover icon when STIL says it covers another tune (#376), as in the
            // Browser: a tune with several subtunes has it on those.
            if (library_->markCovers && tune.songs <= 1 && coverCount(index, tune) != 0) {
                coverMark(ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetItemRectMin().y,
                          titleRight, subtuneName(&index, tune.md5, tune.path, 1));
            }

            ImGui::TableNextColumn();
            text(tune.author);
            ImGui::TableNextColumn();
            text(tune.released);
            ImGui::TableNextColumn();
            text(tune.path, true);
            ImGui::TableNextColumn();
            if (tune.songs != 0) {
                textRight(std::to_string(tune.songs));
            }
            ImGui::TableNextColumn();
            textRight(tuneLengthText(index, tune));
            if (tune.songs > 1 || index.lengthsMs(tune).size() > 1) {
                if (ImGui::BeginItemTooltip()) {
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
                    ImGui::TextUnformatted(tuneLengthsText(index, tune).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }
            ImGui::TableNextColumn();
            widgets::chipCell(tuneChipText(tune));
            ImGui::TableNextColumn();
            if (tune.sidCount != 0) {
                textRight(std::to_string(tune.sidCount));
            }
            ImGui::TableNextColumn();
            text(tuneFormatText(tune));
            ImGui::TableNextColumn();
            text(yearText(tune.released));
            ImGui::TableNextColumn();
            textRight(sizeText(tune.bytes));
            if (playing) {
                ImGui::PopStyleColor(2);
            }
            ImGui::PopID();
        }
    }
    clipper.End();
    if (toggled) {
        toggleSubtunes(*toggled);
    }
    if (opened && shown_ && *opened < shown_->hits.size() &&
        !openTunes_.contains(shown_->index->tune(shown_->hits[*opened].tune).path)) {
        toggleSubtunes(*opened);
    }
    // A selection that isn't in the clipped range any more (the list got shorter).
    scrollToSelection_ = false;
    ImGui::EndTable();
}

} // namespace flipsid::ui
