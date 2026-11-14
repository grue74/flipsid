// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/ui/playlist_panel.h>

#include "widgets.h"

#include <flipsid/common/file_io.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/player/song_end.h>
#include <flipsid/library/search.h>
#include <flipsid/library/text_fold.h>
#include <flipsid/ui/browser_tree.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/search_format.h>
#include <flipsid/ui/theme.h>
#include <flipsid/ui/tune_details.h>

#include <imgui.h>
#include <imgui_internal.h> // BeginDragDropTargetCustom(), BeginTabBarEx(), ImGuiTabBar

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

using library::LibraryIndex;
using library::LibraryTune;


std::string fileNameOf(std::string_view path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

void textRight(const std::string& text)
{
    const float width = ImGui::CalcTextSize(text.c_str()).x;
    const float available = ImGui::GetContentRegionAvail().x;
    if (width < available) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
    }
    ImGui::TextUnformatted(text.c_str());
}

std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// Scrolls the playlists' tab strip when its tabs don't fit: arrows at both ends (a click
// moves one tab, holding one scrolls steadily) and the mouse wheel or a touchpad over it.
// ImGui's own scroll buttons sit together at the window's right edge, under the info side's
// button, select the next tab rather than scroll, and only take a horizontal wheel.
// `tabs` is the strip's visible part, `whole` that and the arrows.
void scrollTabStrip(ImGuiTabBar& bar, const ImRect& tabs, const ImRect& whole, float arrowWidth)
{
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const float visible = tabs.GetWidth();
    const float maxScroll = std::max(0.0f, bar.WidthAllTabs - visible);
    const float before = std::clamp(bar.ScrollingTarget, 0.0f, maxScroll);
    float scroll = before;

    std::vector<TabExtent> extents;
    extents.reserve(static_cast<std::size_t>(bar.Tabs.Size));
    for (const ImGuiTabItem& tab : bar.Tabs) {
        extents.push_back({tab.Offset, tab.Width});
    }

    // Held this long, an arrow scrolls this fast (font sizes per second).
    constexpr float holdDelay = 0.35f;
    constexpr float holdSpeed = 30.0f;
    const ImGuiStyle& style = ImGui::GetStyle();
    const auto arrow = [&](const char* id, float x, ImGuiDir dir, bool enabled) {
        ImGui::SetCursorScreenPos(ImVec2(x, whole.Min.y));
        ImGui::BeginDisabled(!enabled);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_TabHovered]);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_TabHovered]);
        const int sign = dir == ImGuiDir_Left ? -1 : 1;
        if (ImGui::ArrowButtonEx(id, dir, ImVec2(arrowWidth, whole.GetHeight()),
                                 ImGuiButtonFlags_PressedOnClick)) {
            scroll = tabStripStep(extents, scroll, visible, sign);
        } else if (ImGui::IsItemActive() && g.ActiveIdTimer > holdDelay) {
            // Frames come every 33 ms or so while a button is down (scheduleImGuiFrames()),
            // and the first after a pause could be long.
            scroll += static_cast<float>(sign) * holdSpeed * g.FontSize * std::min(g.IO.DeltaTime, 0.1f);
        }
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        widgets::setItemTooltip(sign < 0 ? "Scroll the tabs left" : "Scroll the tabs right");
    };
    arrow("##tabsLeft", whole.Min.x, ImGuiDir_Left, before > 0.0f);
    arrow("##tabsRight", whole.Max.x - arrowWidth, ImGuiDir_Right, before < maxScroll);

    // A vertical wheel scrolls the strip too: most mice have no other, and a touchpad
    // gives both. Up and left go towards the first tab.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(whole.Min, whole.Max)) {
        scroll -= (g.IO.MouseWheel + g.IO.MouseWheelH) * 4.0f * g.FontSize;
        // So that nothing else scrolls with it, as ImGui's own tab bar does.
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelX, bar.ID);
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, bar.ID);
    }

    scroll = std::clamp(scroll, 0.0f, maxScroll);
    if (scroll != before) {
        // At once rather than ImGui's animation: frames stop a few after the input, which
        // would leave it halfway.
        bar.ScrollingTarget = scroll;
        bar.ScrollingAnim = scroll;
        bar.ScrollingTargetDistToVisibility = 0.0f;
    }
}

} // namespace

float tabStripStep(std::span<const TabExtent> tabs, float scroll, float visible, int dir)
{
    // Half a pixel either way counts as lined up already.
    constexpr float slack = 0.5f;
    if (dir < 0) {
        float target = 0.0f;
        for (const TabExtent& tab : tabs) {
            if (tab.offset < scroll - slack) {
                target = tab.offset;
            }
        }
        return target;
    }
    for (const TabExtent& tab : tabs) {
        if (tab.offset + tab.width > scroll + visible + slack) {
            return tab.offset + tab.width - visible;
        }
    }
    return scroll;
}

bool playlistFilterMatches(const LibraryIndex* index, const PlaylistEntry& entry,
                           const std::vector<std::string>& terms)
{
    if (terms.empty()) {
        return true;
    }
    const LibraryTune* tune = nullptr;
    if (index != nullptr) {
        const auto tunes = index->findMd5(entry.md5);
        for (const std::uint32_t t : tunes) {
            if (tune == nullptr || index->tune(t).path == entry.hvscPath) {
                tune = &index->tune(t);
            }
        }
    }
    // The fields apart, so a term can't match across two of them.
    std::string text;
    const auto add = [&text](std::string_view field) {
        library::appendFolded(text, field);
        text += '\x01';
    };
    add(tune != nullptr ? tuneTitle(*tune) : entry.title.empty() ? fileNameOf(entry.file) : entry.title);
    add(authorOf(index, entry.md5, entry.hvscPath, entry.subtune,
                 tune != nullptr ? std::string_view(tune->author) : std::string_view(entry.author)));
    if (entry.subtune != 0) {
        add(subtuneName(index, entry.md5, entry.hvscPath, entry.subtune));
    }
    add(tune != nullptr ? std::string_view(tune->path) : std::string_view(entry.hvscPath));
    add(entry.file);
    return std::ranges::all_of(terms, [&text](const std::string& term) {
        return text.find(term) != std::string::npos;
    });
}

void PlaylistPanel::updateShown()
{
    const std::string filter(filterText_.data());
    if (shownFor_ == playlist_ && shownIndex_ == library_->index && shownFilter_ == filter) {
        return;
    }
    shownFor_ = playlist_;
    shownIndex_ = library_->index;
    shownFilter_ = filter;
    shown_.clear();
    const std::vector<std::string> terms = library::searchTerms(filter);
    const auto& entries = playlist_->entries;
    for (std::size_t row = 0; row < entries.size(); ++row) {
        if (playlistFilterMatches(shownIndex_.get(), entries[row], terms)) {
            shown_.push_back(row);
        }
    }
    // A hidden row stays out of the selection, so Delete can't remove what isn't seen.
    std::erase_if(selected_, [this](std::size_t row) { return !std::ranges::binary_search(shown_, row); });
}

std::size_t PlaylistPanel::shownPosition(std::size_t row) const
{
    const auto at = std::ranges::lower_bound(shown_, row);
    return std::min(static_cast<std::size_t>(at - shown_.begin()), shown_.empty() ? 0 : shown_.size() - 1);
}

std::vector<std::size_t> PlaylistPanel::selectedRows() const
{
    return std::vector<std::size_t>(selected_.begin(), selected_.end());
}

std::optional<std::uint32_t> tuneOfEntry(const LibraryIndex& index, const PlaylistEntry& entry)
{
    const auto tunes = index.findMd5(entry.md5);
    for (const std::uint32_t tune : tunes) {
        if (index.tune(tune).path == entry.hvscPath) {
            return tune;
        }
    }
    return tunes.empty() ? std::nullopt : std::optional<std::uint32_t>(tunes.front());
}

PlaylistLength playlistLength(const Playlist& playlist, const std::vector<std::size_t>* rows,
                              const LibraryView& library, bool entryOverrides)
{
    PlaylistLength length;
    const auto count = [&](const PlaylistEntry& entry) {
        const std::optional<std::uint32_t> tune =
            library.index ? tuneOfEntry(*library.index, entry) : std::nullopt;
        if (entry.subtune != 0) {
            std::optional<std::uint32_t> ms = entryOverrides ? entry.lengthMs : std::nullopt;
            if (!ms && tune) {
                ms = library.lengthMs(library.index->tune(*tune), entry.subtune);
            } else if (!ms && library.userLengths) {
                // A tune the collection doesn't have can still have the user's length.
                ms = library.userLengths->lengthMs(entry.md5, entry.subtune);
            }
            if (ms) {
                length.ms += *ms;
            } else {
                ++length.unknown;
            }
            return;
        }
        if (!tune) {
            ++length.unknown;
            return;
        }
        const LibraryTune& t = library.index->tune(*tune);
        if (!library.playModes.allSubtunes) {
            const auto ms = library.lengthMs(t, t.startSong);
            ms ? void(length.ms += *ms) : void(++length.unknown);
            return;
        }
        // As playback picks them: the short ones are passed over under Just Songs.
        const auto lengthOf = [&](std::uint32_t subtune) { return library.lengthMs(t, subtune); };
        const std::vector<bool> skipped = skippedSubtunes(
            t.songs, library.playModes.justSongs ? library.skipShorterMs : 0, lengthOf);
        bool known = true;
        for (std::uint32_t subtune = 1; subtune <= t.songs; ++subtune) {
            if (skipped[subtune - 1]) {
                continue;
            }
            const auto ms = lengthOf(subtune);
            ms ? void(length.ms += *ms) : void(known = false);
        }
        length.unknown += known ? 0 : 1;
    };
    if (rows != nullptr) {
        for (const std::size_t row : *rows) {
            if (row < playlist.entries.size()) {
                count(playlist.entries[row]);
            }
        }
    } else {
        for (const PlaylistEntry& entry : playlist.entries) {
            count(entry);
        }
    }
    return length;
}

std::optional<std::uint32_t> PlaylistPanel::tuneOf(const PlaylistEntry& entry) const
{
    if (library_ == nullptr || library_->index == nullptr) {
        return std::nullopt;
    }
    return tuneOfEntry(*library_->index, entry);
}

std::string PlaylistPanel::fileOf(const PlaylistEntry& entry) const
{
    if (const auto tune = tuneOf(entry)) {
        if (std::string file = utf8(library_->index->filePath(library_->index->tune(*tune)));
            !file.empty()) {
            return file;
        }
    }
    return entry.file;
}

std::pair<std::uint32_t, std::uint32_t> PlaylistPanel::songsOf(const PlaylistEntry& entry) const
{
    if (const auto tune = tuneOf(entry)) {
        const LibraryTune& t = library_->index->tune(*tune);
        return {std::max<std::uint32_t>(t.songs, 1), std::max<std::uint32_t>(t.startSong, 1)};
    }
    return {1, 1};
}

void PlaylistPanel::setExternalDrag(std::optional<std::pair<float, float>> at)
{
    externalDrag_ = at;
}

bool PlaylistPanel::onPanel(float x, float y) const
{
    return right_ > left_ && x >= left_ && x < right_ && y >= top_ && y < bottom_;
}

std::optional<std::size_t> PlaylistPanel::dropPlace(float x, float y) const
{
    if (!onPanel(x, y) || !playlist_) {
        return std::nullopt;
    }
    for (const RowSpan& span : rowSpans_) {
        if (y < span.top) {
            return span.row; // above the first row in view
        }
        if (y < span.bottom) {
            return y > (span.top + span.bottom) * 0.5f ? span.row + 1 : span.row;
        }
    }
    return playlist_->entries.size(); // below the rows
}

void PlaylistPanel::drawOutsideBar(const PlaylistItem& item, Commands& commands)
{
    using Choice = Commands::OutsideChange::Choice;
    const bool removed = item.outside == PlaylistItem::Outside::Removed;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(themeColor(Color::Warning), "%s",
                       removed ? "This playlist's file was removed outside flipSID, and it has changes here "
                                 "too. Nothing is saved until you choose."
                               : "This playlist's file was changed outside flipSID, and it has changes here "
                                 "too. Nothing is saved until you choose.");
    ImGui::PopTextWrapPos();
    const auto choose = [&](Choice choice) {
        commands.outsideChange = Commands::OutsideChange{item.id, choice};
    };
    if (ImGui::Button(removed ? "Keep It" : "Save Anyway")) {
        choose(Choice::SaveAnyway);
    }
    widgets::setItemTooltip(removed ? "Save this playlist again, as it is here"
                                  : "Write this playlist as it is here over the file's changes");
    ImGui::SameLine();
    if (ImGui::Button(removed ? "Remove It" : "Use the File")) {
        choose(Choice::UseFile);
    }
    widgets::setItemTooltip(removed ? "Remove it here too" : "Read the file, leaving out the changes made here");
    if (!removed) {
        ImGui::SameLine();
        if (ImGui::Button("Merge")) {
            choose(Choice::Merge);
        }
        widgets::setItemTooltip("Keep the changes made in both: the file's order, without what was removed "
                              "here, with what was added here at the end");
    }
    ImGui::Separator();
}

void PlaylistPanel::askHowToAdd(std::vector<WholeTune> tunes, std::optional<std::size_t> before,
                                bool play, std::optional<std::pair<float, float>> at)
{
    howToAdd_ = HowToAdd{active_, std::move(tunes), before, play, at};
    openHowToAdd_ = true;
}

std::optional<PlaylistAdd> PlaylistPanel::resolveDrop(std::vector<PlaylistEntry> entries,
                                                      std::optional<std::size_t> before)
{
    // A whole tune whose file's name names a subtune ("Tune.10.sid", #208) is that one.
    for (PlaylistEntry& entry : entries) {
        if (entry.subtune != 0) {
            continue;
        }
        const std::string& name = entry.file.empty() ? entry.hvscPath : entry.file;
        if (const auto named = subtuneFromFileName(name); named && *named >= 1) {
            if (*named <= songsOf(entry).first) {
                entry.subtune = *named;
            }
        }
    }
    // Whole tunes with several subtunes in them: the user says which.
    std::vector<WholeTune> whole;
    bool several = false;
    for (const PlaylistEntry& entry : entries) {
        if (entry.subtune == 0) {
            const auto [songs, start] = songsOf(entry);
            whole.push_back({entry, songs, start});
            several = several || songs > 1;
        }
    }
    if (several && whole.size() == entries.size()) {
        askHowToAdd(std::move(whole), before, false, std::nullopt);
        return std::nullopt;
    }
    PlaylistAdd add{{}, before};
    for (PlaylistEntry& entry : entries) {
        if (entry.subtune != 0) {
            add.entries.push_back(std::move(entry));
            continue;
        }
        for (PlaylistEntry& one : songSubtunes(*library_, entry, songsOf(entry).first)) {
            add.entries.push_back(std::move(one));
        }
    }
    return add;
}

void PlaylistPanel::drawHowToAdd(Commands& commands)
{
    if (openHowToAdd_ && howToAdd_) {
        ImGui::OpenPopup("##howToAdd");
        openHowToAdd_ = false;
        if (howToAdd_->at) {
            ImGui::SetNextWindowPos(ImVec2(howToAdd_->at->first, howToAdd_->at->second));
        }
    }
    if (!ImGui::BeginPopup("##howToAdd")) {
        if (!openHowToAdd_) {
            howToAdd_.reset(); // closed without a choice
        }
        return;
    }
    const HowToAdd& how = *howToAdd_;
    const auto pick = [&](std::vector<PlaylistEntry> entries) {
        commands.addToPlaylist = PlaylistAdd{std::move(entries), how.before, how.play, how.playlist};
        ImGui::CloseCurrentPopup();
    };
    if (how.tunes.size() > 1) {
        // A folder, or several tunes: all subtunes, or each tune's start one.
        std::vector<PlaylistEntry> all;
        std::vector<PlaylistEntry> songs; // without the sound effects and jingles (Settings)
        std::vector<PlaylistEntry> starts;
        for (const WholeTune& tune : how.tunes) {
            if (tune.named != 0) {
                // Its file's name picked it: the same either way.
                PlaylistEntry named = tune.entry;
                named.subtune = tune.named;
                all.push_back(named);
                songs.push_back(named);
                starts.push_back(std::move(named));
                continue;
            }
            for (PlaylistEntry& entry : allSubtunes(tune.entry, tune.songs)) {
                all.push_back(std::move(entry));
            }
            for (PlaylistEntry& entry : songSubtunes(*library_, tune.entry, tune.songs)) {
                songs.push_back(std::move(entry));
            }
            PlaylistEntry start = tune.entry;
            start.subtune = tune.startSong;
            starts.push_back(std::move(start));
        }
        char heading[48];
        std::snprintf(heading, sizeof(heading), "%zu tunes", how.tunes.size());
        widgets::textDim(heading);
        ImGui::Separator();
        char label[64];
        // First, where the drop was: what's wanted most.
        if (songs.size() < all.size()) {
            std::snprintf(label, sizeof(label), "Subtunes (%zu)", songs.size());
            if (ImGui::MenuItem(label, skipHint(*library_).c_str())) {
                pick(std::move(songs));
            }
        }
        std::snprintf(label, sizeof(label), "All Subtunes (%zu)", all.size());
        if (ImGui::MenuItem(label)) {
            pick(std::move(all));
        }
        std::snprintf(label, sizeof(label), "Start Subtunes Only (%zu)", starts.size());
        if (ImGui::MenuItem(label)) {
            pick(std::move(starts));
        }
        ImGui::EndPopup();
        return;
    }
    const WholeTune& whole = how.tunes.front();
    const PlaylistEntry& tune = whole.entry;
    widgets::textDim(tune.title.empty() ? std::string("Add to the playlist") : tune.title);
    ImGui::Separator();
    const auto one = [&](std::uint32_t subtune) {
        PlaylistEntry entry = tune;
        entry.subtune = subtune;
        return std::vector<PlaylistEntry>{entry};
    };
    char label[64];
    // First, where the drop was: its subtunes without the sound effects and jingles.
    {
        std::vector<PlaylistEntry> songs = songSubtunes(*library_, tune, whole.songs);
        if (songs.size() < whole.songs) {
            std::snprintf(label, sizeof(label), "%zu Subtune%s", songs.size(), songs.size() == 1 ? "" : "s");
            if (ImGui::MenuItem(label, skipHint(*library_).c_str())) {
                pick(std::move(songs));
            }
        }
    }
    std::snprintf(label, sizeof(label), "All %u Subtunes", whole.songs);
    if (ImGui::MenuItem(label)) {
        pick(allSubtunes(tune, whole.songs));
    }
    std::snprintf(label, sizeof(label), "Start Subtune (#%u)", whole.startSong);
    if (ImGui::MenuItem(label)) {
        pick(one(whole.startSong));
    }
    if (ImGui::BeginMenu("Subtune")) {
        const auto t = tuneOf(tune);
        for (std::uint32_t s = 1; s <= whole.songs; ++s) {
            const SubtuneLabel name = subtuneLabelOf(library_->index.get(), tune.md5, tune.hvscPath, s);
            std::string length;
            if (t) {
                if (const auto ms = library_->lengthMs(library_->index->tune(*t), s)) {
                    const bool users = library_->userLengths && library_->userLengths->lengthMs(tune.md5, s);
                    length = formatTime(*ms) + (users ? "*" : "");
                }
            }
            ImGui::PushID(static_cast<int>(s));
            const bool picked =
                widgets::menuItemWithDim(name.text, name.by, s == whole.startSong ? "  (start)" : "", length.c_str());
            ImGui::PopID();
            if (picked) {
                pick(one(s));
            }
        }
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

void PlaylistPanel::selectRow(std::size_t row, SelectionModel& selection)
{
    cursor_ = row;
    const PlaylistEntry& entry = playlist_->entries[row];
    const auto tune = tuneOf(entry);
    selection.select({entry.md5, tune ? std::string(library_->index->tune(*tune).path) : entry.hvscPath,
                      entry.subtune, false, showsLiked() ? std::string() : active_, row, entry.file},
                     SelectionModel::Source::Playlist);
    selectionGeneration_ = selection.generation();
}

void PlaylistPanel::selectAllEntries()
{
    if (shown_.empty()) {
        return;
    }
    selected_.clear();
    selected_.insert(shown_.begin(), shown_.end());
    if (!cursor_) {
        cursor_ = shown_.front();
    }
    anchor_ = shown_.front();
}

void PlaylistPanel::selectEntry(std::size_t row, SelectionModel& selection)
{
    if (playlist_ != nullptr && row < playlist_->entries.size()) {
        selectRow(row, selection);
    }
}

void PlaylistPanel::clickRow(std::size_t row, SelectionModel& selection)
{
    noteInput();
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyShift && anchor_) {
        // A range from the anchor, in place of the selection (Cmd/Ctrl too: added to it);
        // of the shown rows only.
        if (!io.KeyCtrl) {
            selected_.clear();
        }
        const std::size_t from = shownPosition(*anchor_);
        const std::size_t to = shownPosition(row);
        for (std::size_t p = std::min(from, to); p <= std::max(from, to); ++p) {
            selected_.insert(shown_[p]);
        }
    } else if (io.KeyCtrl) {
        // Cmd on macOS (ImGui swaps it with Ctrl there).
        if (!selected_.erase(row)) {
            selected_.insert(row);
        }
        anchor_ = row;
    } else {
        selected_ = {row};
        anchor_ = row;
    }
    selectRow(row, selection);
}

void PlaylistPanel::handleKeys(SelectionModel& selection, Commands& commands)
{
    if (shown_.empty()) {
        return;
    }
    // The keys move among the shown rows; size is how many there are.
    const auto size = static_cast<std::ptrdiff_t>(shown_.size());
    const auto entries = static_cast<std::ptrdiff_t>(playlist_->entries.size());
    // How far each key goes: a row, a page (the rows in view, less one so a row stays in
    // sight), or to the end.
    const std::ptrdiff_t page = std::max<std::ptrdiff_t>(1, static_cast<std::ptrdiff_t>(pageRows_) - 1);
    const std::pair<ImGuiKey, std::ptrdiff_t> steps[] = {
        {ImGuiKey_UpArrow, -1}, {ImGuiKey_DownArrow, 1}, {ImGuiKey_PageUp, -page},
        {ImGuiKey_PageDown, page}, {ImGuiKey_Home, -size}, {ImGuiKey_End, size},
    };
    constexpr ImGuiInputFlags repeat = ImGuiInputFlags_Repeat;
    widgets::claimListKeys(false); // Alt moves the rows
    std::ptrdiff_t step = 0;
    bool extend = false; // Shift: the selection grows (or shrinks) from where it started
    bool move = false;   // Alt (Option): the selected rows move
    for (const auto& [key, by] : steps) {
        if (ImGui::Shortcut(key, repeat)) {
            step = by;
        } else if (ImGui::Shortcut(ImGuiMod_Shift | key, repeat)) {
            step = by;
            extend = true;
        } else if (ImGui::Shortcut(ImGuiMod_Alt | key, repeat)) {
            step = by;
            move = true;
        }
    }

    if (step != 0 && move) {
        noteInput();
        // Filtered, a move would pass rows that aren't shown, unseen.
        if (selected_.empty() || filtering()) {
            return;
        }
        // In front of the row `step` above the first, or after the one `step` below the
        // last (moveEntries() counts in the rows before the move).
        const std::vector<std::size_t> rows = selectedRows();
        const auto first = static_cast<std::ptrdiff_t>(rows.front());
        const auto last = static_cast<std::ptrdiff_t>(rows.back());
        if (step < 0 && first > 0) {
            moveRows(rows, static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, first + step)), commands);
        } else if (step > 0 && last + 1 < entries) {
            moveRows(rows, static_cast<std::size_t>(std::min(entries, last + 1 + step)), commands);
        }
        return;
    }
    if (step != 0) {
        std::ptrdiff_t position = 0;
        if (cursor_) {
            position = std::clamp<std::ptrdiff_t>(
                static_cast<std::ptrdiff_t>(shownPosition(*cursor_)) + step, 0, size - 1);
        } else if (step < 0) {
            position = size - 1;
        }
        const std::size_t row = shown_[static_cast<std::size_t>(position)];
        if (extend) {
            if (!anchor_) {
                anchor_ = cursor_.value_or(row);
            }
            selected_.clear();
            const std::size_t from = shownPosition(*anchor_);
            const auto to = static_cast<std::size_t>(position);
            for (std::size_t p = std::min(from, to); p <= std::max(from, to); ++p) {
                selected_.insert(shown_[p]);
            }
        } else {
            selected_ = {row};
            anchor_ = row;
        }
        selectRow(row, selection);
        scrollToCursor_ = true;
        noteInput();
        return;
    }
    // Cmd/Ctrl+A: every row shown.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A)) {
        selectAllEntries();
        noteInput();
        return;
    }
    const bool enter = ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_KeypadEnter);
    const bool remove = ImGui::Shortcut(ImGuiKey_Delete) || ImGui::Shortcut(ImGuiKey_Backspace);
    if (enter && cursor_) {
        noteInput();
        playedByUser_ = EntryRef{active_, *cursor_};
        commands.playEntry = Commands::EntryRef{active_, *cursor_};
    } else if (remove && !selected_.empty()) {
        noteInput();
        removeRows(selectedRows(), commands);
    }
}

void PlaylistPanel::drawTabBar(bool* open, Commands& commands)
{
    // At the panel's top edge, where the other panels have their dock tab bars, rather
    // than under the window padding.
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetCursorPosY(std::max(0.0f, ImGui::GetCursorPosY() - style.WindowPadding.y));
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    float right = start.x + ImGui::GetContentRegionAvail().x;
    float tabsLeft = start.x;

    // Alone in a dock node (no dock tab row, see draw()): the window's grip at the left
    // end and its X at the right, where the other panels have theirs. Coloured as a tab
    // unless the theme says otherwise (the sidebar.* tokens). Tabbed with other panels, or
    // floating alone, the dock tab or the title bar has both.
    ImGuiWindow* self = ImGui::GetCurrentWindow();
    ImGuiDockNode* node = self->DockNode;
    if (self->DockIsActive && node != nullptr && node->Windows.Size == 1) {
        const ImVec2 size(std::round(height * 1.3f), height);
        const widgets::ScopedButtonColors colors(Color::SidebarBg, Color::SidebarBgHovered,
                                                 Color::SidebarBgHovered, Color::SidebarFg);
        ImGui::SetCursorScreenPos(start);
        widgets::iconButton("##grip", widgets::Icon::Grip, size,
                            "Drag to move the Playlists window: onto another panel as a tab, "
                            "to a side, or out to float");
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
            // As a dock tab dragged out of its bar (imgui_widgets.cpp, TabItemEx): the
            // window leaves the node under the mouse and ImGui's docking preview takes
            // over. The node stays empty until something is dropped there.
            ImGuiContext& g = *ImGui::GetCurrentContext();
            ImGui::DockContextQueueUndockWindow(&g, self);
            g.MovingWindow = self;
            ImGui::SetActiveID(self->MoveId, self);
            const ImVec2 grip = ImGui::GetItemRectMin();
            g.ActiveIdClickOffset.x -= self->Pos.x - grip.x;
            g.ActiveIdClickOffset.y -= self->Pos.y - grip.y;
            g.ActiveIdNoClearOnFocusLoss = true;
            ImGui::SetActiveIdUsingAllKeyboardKeys();
        }
        tabsLeft = start.x + size.x + style.ItemInnerSpacing.x;
        if (open != nullptr) {
            ImGui::SetCursorScreenPos(ImVec2(right - size.x, start.y));
            if (widgets::iconButton("##close", widgets::Icon::Close, size,
                                    "Hide the Playlists window (View > Playlists shows it)")) {
                *open = false;
            }
            right -= size.x + style.ItemInnerSpacing.x;
        }
    }

    // The tabs between them: the open playlists, each with its close button and its menu,
    // and each a drop target for tunes and for another playlist's rows.
    const ImRect whole(tabsLeft, start.y, right, start.y + height);
    const ImGuiID barId = ImGui::GetID("##playlists");
    ImGuiTabBar* bar = ImGui::GetCurrentContext()->TabBars.GetOrAddByKey(barId);
    // Tabs that didn't fit last frame get scroll arrows at both ends.
    const bool overflow = bar->Tabs.Size > 1 && bar->WidthAllTabs > whole.GetWidth();
    const float arrowWidth = overflow ? std::round(height * 0.8f) : 0.0f;
    const ImRect strip(whole.Min.x + arrowWidth, whole.Min.y, whole.Max.x - arrowWidth, whole.Max.y);
    if (overflow) {
        scrollTabStrip(*bar, strip, whole, arrowWidth);
    }
    ImGui::SetCursorScreenPos(strip.Min);
    ImGui::PushClipRect(ImVec2(overflow ? strip.Min.x : start.x, start.y), strip.Max, true);
    // BeginTabBar() with our own rectangle: it would reach the window's right edge, under
    // the X.
    bar->ID = barId;
    bar->SeparatorMinX = strip.Min.x;
    bar->SeparatorMaxX = strip.Max.x;
    if (ImGui::BeginTabBarEx(bar, strip,
                             ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_Reorderable |
                                 ImGuiTabBarFlags_NoTabListScrollingButtons | ImGuiTabBarFlags_IsFocused)) {
        // A copy: a closed tab leaves open_.
        const std::vector<std::string> tabs = open_;
        for (const std::string& id : tabs) {
            const PlaylistItem* item = library_->findPlaylist(id);
            if (item == nullptr) {
                continue;
            }
            // The playlist what plays (or played last) is from: room for its icon before
            // the name, ▶ while it plays, ❚❚ while paused or stopped.
            const bool playsHere = library_->playsFrom(id);
            const std::string label = (playsHere ? "      " : "") + playlistName(*item) + "###" + id;
            bool keep = true;
            const ImGuiTabItemFlags flags = front_ == id ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            const bool visible = ImGui::BeginTabItem(label.c_str(), &keep, flags);
            if (playsHere) {
                // As big as the transport's icons would be in a tab-high button.
                const ImVec2 min = ImGui::GetItemRectMin();
                const float box = ImGui::GetItemRectSize().y * 1.3f;
                const float x = min.x + ImGui::GetStyle().FramePadding.x * 0.5f;
                const float y = min.y + (ImGui::GetItemRectSize().y - box) * 0.5f;
                widgets::drawIcon(playState_ == PlayState::Playing ? widgets::Icon::Play : widgets::Icon::Pause,
                                  ImVec2(x, y), ImVec2(x + box, y + box),
                                  ImGui::GetColorU32(widgets::playingColor()));
            }
            if (ImGui::BeginPopupContextItem("##tabMenu")) {
                drawTabMenu(*item, commands);
                ImGui::EndPopup();
            }
            if (id != active_) {
                acceptOnPlaylist(id, commands);
            }
            if (visible) {
                // A tab asked to the front (openPlaylist()) gets there a frame later: until
                // then it's the one in front for the panel, not what ImGui still shows.
                if (front_.empty() || front_ == id) {
                    active_ = id;
                    front_.clear();
                }
                ImGui::EndTabItem();
            }
            if (!keep) {
                closePlaylist(id);
            }
        }
        if (std::ranges::find(open_, front_) == open_.end()) {
            front_.clear();
        }
        // Tabs dragged into another order: the bar keeps its tabs in the order shown, which
        // open_ (and so the settings) follows.
        if (bar->Tabs.Size == static_cast<int>(open_.size())) {
            std::vector<std::string> order;
            for (const ImGuiTabItem& tab : bar->Tabs) {
                for (const std::string& id : open_) {
                    if (ImGui::GetID(("###" + id).c_str()) == tab.ID) {
                        order.push_back(id);
                    }
                }
            }
            if (order.size() == open_.size()) {
                open_ = std::move(order);
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::PopClipRect();
}

void PlaylistPanel::setOpenPlaylists(std::vector<std::string> open, std::string active)
{
    open_ = std::move(open);
    active_ = std::move(active);
    front_ = active_;
}

void PlaylistPanel::openPlaylist(std::string_view id)
{
    if (id.empty()) {
        return;
    }
    if (std::ranges::find(open_, id) == open_.end()) {
        open_.emplace_back(id);
    }
    active_ = std::string(id);
    front_ = active_;
}

void PlaylistPanel::closePlaylist(std::string_view id)
{
    const auto it = std::ranges::find(open_, id);
    if (it == open_.end()) {
        return;
    }
    const auto at = static_cast<std::size_t>(it - open_.begin());
    open_.erase(it);
    stash_.erase(std::string(id));
    if (active_ == id) {
        // The tab beside it comes to the front, the one after it first.
        active_ = open_.empty() ? std::string() : open_[std::min(at, open_.size() - 1)];
        front_ = active_;
    }
}

namespace {
// Used this recently, the list isn't scrolled by Playlist Follows Playback when a tune
// ends on its own (#467, user decision 2026-11-12: a few seconds): someone scrolling or
// arrowing through it isn't yanked back to the playing row. Next and Previous scroll
// anyway: the user asked for the entry.
constexpr double followDelay = 3.0;
} // namespace

void PlaylistPanel::noteInput()
{
    lastInput_ = ImGui::GetTime();
}

void PlaylistPanel::followPlaying(const LibraryView& library, SelectionModel& selection)
{
    std::optional<EntryRef> playing;
    if (library.playingList == PlayList::Playlist && library.playingEntry && marksPlaying(*player_)) {
        playing = EntryRef{library.playingPlaylist, *library.playingEntry};
    }
    const bool stepped = library.entrySteps != lastEntrySteps_; // Next or Previous
    lastEntrySteps_ = library.entrySteps;
    if (playing != lastPlaying_) {
        const std::optional<EntryRef> was = lastPlaying_;
        lastPlaying_ = playing;
        const bool busy = playing && playing->playlist == active_ && ImGui::GetTime() - lastInput_ < followDelay;
        if (!playing) {
            follow_.reset(); // stopped
        } else if (playedByUser_ == playing) {
            // Double-clicked, Enter or Play here: the user sees it already (and a centring
            // would move the list under the mouse).
            follow_.reset();
        } else if (library.playlistFollowsPlayback && (stepped || !busy)) {
            follow_ = playing;
        }
        playedByUser_.reset();
        // The cursor moves along only when it sat on the entry that played, alone: right
        // after a double-click it keeps up with the music; one put elsewhere stays.
        if (library.playlistFollowsPlayback && was && playing && was->playlist == playing->playlist) {
            if (was->playlist == active_) {
                if (cursor_ == was->row && selected_ == std::set<std::size_t>{was->row} && playlist_ &&
                    playing->row < playlist_->entries.size()) {
                    selected_ = {playing->row};
                    anchor_ = playing->row;
                    selectRow(playing->row, selection);
                }
            } else if (const auto it = stash_.find(was->playlist); it != stash_.end()) {
                TabState& state = it->second;
                if (state.cursor == was->row && state.selected == std::set<std::size_t>{was->row}) {
                    state.selected = {playing->row};
                    state.anchor = state.cursor = playing->row;
                }
            }
        }
    }
    if (!follow_ || follow_->playlist != active_) {
        return; // nothing to do, or its tab isn't in front: it scrolls when it comes
    }
    if (!playlist_ || follow_->row >= playlist_->entries.size() ||
        !std::ranges::binary_search(shown_, follow_->row)) {
        follow_.reset(); // gone, or the filter hides it: the user's filter stays
        return;
    }
    scrollToRow_ = follow_->row;
    follow_.reset();
}

void PlaylistPanel::showTab(const std::string& id)
{
    if (id == shownId_) {
        return;
    }
    if (!shownId_.empty()) {
        stash_[shownId_] = TabState{std::move(selected_), anchor_, cursor_, filterText_};
    }
    TabState state = std::move(stash_[id]);
    stash_.erase(id);
    selected_ = std::move(state.selected);
    anchor_ = state.anchor;
    cursor_ = state.cursor;
    filterText_ = state.filterText;
    selectAfterChange_.reset();
    shownFor_.reset(); // the shown rows are made again for it
    shownId_ = id;
    ownScrollFrames_ = 2; // its table's own scroll, not a scroll of the user's
}

// The asks only note what's asked: they come between frames too (from the Browser, a
// debug action), when library_ points at last frame's view, which is gone. The names are
// filled in when the popups open, in draw().
void PlaylistPanel::askRename(std::string_view id)
{
    renaming_ = std::string(id);
    openRename_ = true;
}

void PlaylistPanel::askNewPlaylist(std::vector<PlaylistEntry> entries)
{
    newEntries_ = std::move(entries);
    openNew_ = true;
}

void PlaylistPanel::askDelete(std::string_view id)
{
    deleting_ = std::string(id);
    openDelete_ = true;
}

void PlaylistPanel::drawTabMenu(const PlaylistItem& item, Commands& commands)
{
    const bool liked = item.liked();
    if (ImGui::MenuItem("Rename Playlist", nullptr, false, !liked)) {
        askRename(item.id);
    }
    if (ImGui::MenuItem("Close Tab")) {
        closePlaylist(item.id);
    }
    if (ImGui::MenuItem("Delete Playlist\xE2\x80\xA6", nullptr, false, !liked)) {
        askDelete(item.id);
    }
    if (liked) {
        widgets::setItemTooltip("Liked Songs can't be renamed or deleted");
    }
    ImGui::Separator();
    playlistMenuItems(*library_, item, commands);
    ImGui::Separator();
    if (ImGui::MenuItem("New Playlist")) {
        askNewPlaylist({});
    }
}

void PlaylistPanel::drawRenameAndDelete(Commands& commands)
{
    if (openRename_) {
        const PlaylistItem* item = library_->findPlaylist(renaming_);
        const std::string name = item != nullptr ? playlistName(*item) : std::string();
        std::snprintf(renameText_.data(), renameText_.size(), "%s", name.c_str());
        ImGui::OpenPopup("##renamePlaylist");
        openRename_ = false;
    }
    if (ImGui::BeginPopup("##renamePlaylist")) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        const bool entered = ImGui::InputText("##name", renameText_.data(), renameText_.size(),
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::SameLine();
        if ((ImGui::Button("Rename") || entered) && renameText_[0] != '\0') {
            commands.renamePlaylist = Commands::RenamePlaylist{renaming_, renameText_.data()};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (openNew_) {
        // A name that's free, selected, so typing replaces it.
        std::vector<std::string> names;
        for (const PlaylistItem& item : library_->playlists) {
            if (!item.liked() && item.playlist) {
                names.push_back(item.playlist->name);
            }
        }
        const std::string name = uniquePlaylistName("New Playlist", names);
        std::snprintf(newName_.data(), newName_.size(), "%s", name.c_str());
        ImGui::OpenPopup("##newPlaylist");
        openNew_ = false;
    }
    if (ImGui::BeginPopup("##newPlaylist")) {
        const std::string what = newEntries_.empty()
                                     ? std::string("A new playlist")
                                     : "A new playlist with " + std::to_string(newEntries_.size()) +
                                           (newEntries_.size() == 1 ? " entry" : " entries");
        widgets::textDim(what);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        const bool entered = ImGui::InputText("##name", newName_.data(), newName_.size(),
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::SameLine();
        if ((ImGui::Button("Create") || entered) && newName_[0] != '\0') {
            commands.newPlaylist = Commands::NewPlaylist{newName_.data(), std::move(newEntries_)};
            newEntries_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (openDelete_) {
        ImGui::OpenPopup("##deletePlaylist");
        openDelete_ = false;
    }
    if (ImGui::BeginPopup("##deletePlaylist")) {
        const PlaylistItem* item = library_->findPlaylist(deleting_);
        if (item == nullptr) {
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::Text("Delete \"%s\" and its %zu entries?", playlistName(*item).c_str(),
                        item->playlist ? item->playlist->entries.size() : std::size_t{0});
            if (ImGui::Button("Delete")) {
                commands.deletePlaylist = deleting_;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
}

void PlaylistPanel::acceptOnPlaylist(const std::string& id, Commands& commands)
{
    if (ImGui::BeginDragDropTarget()) {
        acceptPlaylistDrop(id, *library_, commands);
        ImGui::EndDragDropTarget();
    }
}

void PlaylistPanel::removeRows(std::vector<std::size_t> rows, Commands& commands)
{
    if (rows.empty() || !playlist_) {
        return;
    }
    std::ranges::sort(rows);
    const std::size_t size = playlist_->entries.size();
    // The first row left after the removed area, which moves up by as many as go; else
    // the last one left before it, which stays where it is.
    std::optional<std::size_t> next;
    for (std::size_t r = rows.back() + 1; r < size && !next; ++r) {
        next = r - rows.size();
    }
    if (!next && rows.front() > 0) {
        next = rows.front() - 1;
    }
    selectAfterChange_ = next ? PendingSelection{{*next}, next} : PendingSelection{};
    commands.removeFromPlaylist = Commands::PlaylistRows{active_, std::move(rows)};
}

void PlaylistPanel::moveRows(std::vector<std::size_t> rows, std::size_t before, Commands& commands)
{
    if (rows.empty() || !playlist_) {
        return;
    }
    // Where each of them lands: the same move on numbers (movedOrder() gives each new
    // place's old row).
    const std::vector<std::size_t> order = movedOrder(playlist_->entries.size(), rows, before);
    PendingSelection pending;
    for (std::size_t place = 0; place < order.size(); ++place) {
        if (std::ranges::find(rows, order[place]) != rows.end()) {
            pending.rows.push_back(place);
        }
        if (cursor_ && order[place] == *cursor_) {
            pending.cursor = place;
        }
    }
    if (!pending.cursor || std::ranges::find(pending.rows, *pending.cursor) == pending.rows.end()) {
        pending.cursor = pending.rows.front();
    }
    selectAfterChange_ = std::move(pending);
    commands.moveInPlaylist = Commands::PlaylistMove{active_, std::move(rows), before};
}

void PlaylistPanel::drawMenu(std::size_t row, Commands& commands)
{
    const PlaylistEntry& entry = playlist_->entries[row];
    const std::string file = fileOf(entry);
    // What the menu works on: the selection when the row is in it, else the row.
    const std::vector<std::size_t> rows =
        selected_.contains(row) ? selectedRows() : std::vector<std::size_t>{row};
    const bool many = rows.size() > 1;
    if (many) {
        char heading[48];
        std::snprintf(heading, sizeof(heading), "%zu entries", rows.size());
        widgets::textDim(heading);
        ImGui::Separator();
    }
    if (ImGui::MenuItem("Play", "Enter", false, !file.empty())) {
        playedByUser_ = EntryRef{active_, row};
        commands.playEntry = Commands::EntryRef{active_, row};
    }
    if (many) {
        widgets::setItemTooltip("This one, the one right-clicked");
    }
    // In Liked Songs removing is unliking, and says so.
    char remove[64];
    if (showsLiked()) {
        std::snprintf(remove, sizeof(remove),
                      rows.size() == 1 ? "Remove from Liked Songs" : "Remove %zu from Liked Songs", rows.size());
    } else {
        std::snprintf(remove, sizeof(remove), rows.size() == 1 ? "Remove" : "Remove %zu Entries", rows.size());
    }
    if (ImGui::MenuItem(remove, "Delete")) {
        removeRows(rows, commands);
    }
    if (ImGui::MenuItem("Move to Top", nullptr, false, row > 0 || rows.size() > 1)) {
        moveRows(rows, 0, commands);
    }
    if (ImGui::MenuItem("Move to Bottom")) {
        moveRows(rows, playlist_->entries.size(), commands);
    }
    // Copies of them in another playlist.
    if (auto add = addToPlaylistsMenu(*library_, [&] {
            std::vector<PlaylistEntry> entries;
            for (const std::size_t r : rows) {
                entries.push_back(playlist_->entries[r]);
            }
            return entries;
        }, active_, "Copy to Playlist")) {
        commands.addToPlaylist = std::move(add);
    }
    // One marker an entry (#368): ticked when all of them have it, and No Marker clears
    // them all, however many colours they have.
    std::string common = entry.marker;
    bool anyMarked = false;
    for (const std::size_t r : rows) {
        if (playlist_->entries[r].marker != common) {
            common.clear();
        }
        anyMarked = anyMarked || !playlist_->entries[r].marker.empty();
    }
    if (const auto marker = widgets::markerMenu(common, anyMarked)) {
        commands.setMarker = Commands::SetMarker{active_, rows, *marker};
    }
    const auto tune = tuneOf(entry);
    if (const auto [songs, start] = songsOf(entry); !many && songs > 1 && ImGui::BeginMenu("Change Subtune")) {
        for (std::uint32_t s = 1; s <= songs; ++s) {
            const SubtuneLabel name = subtuneLabelOf(library_->index.get(), entry.md5, entry.hvscPath, s);
            std::string length;
            if (const auto ms = library_->lengthMs(library_->index->tune(*tune), s)) {
                const bool users = library_->userLengths && library_->userLengths->lengthMs(entry.md5, s);
                length = formatTime(*ms) + (users ? "*" : "");
            }
            ImGui::PushID(static_cast<int>(s));
            const bool picked = widgets::menuItemWithDim(name.text, name.by, s == start ? "  (start)" : "",
                                                         length.c_str(), s == entry.subtune);
            ImGui::PopID();
            if (picked && s != entry.subtune) {
                commands.changeEntrySubtune = Commands::SubtuneChange{active_, row, s};
            }
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    drawOverrideMenus(row, rows, commands);
    ImGui::Separator();
    // In Liked Songs every row is liked, and Remove above unlikes.
    const bool likes = library_->liked != nullptr && !showsLiked();
    if (likes && many) {
        // Several: liked all, unless all are liked already, then all unliked.
        bool all = true;
        for (const std::size_t r : rows) {
            const PlaylistEntry& e = playlist_->entries[r];
            all = all && e.subtune != 0 && library_->liked->contains(e.md5, e.subtune);
        }
        char label[48];
        std::snprintf(label, sizeof(label), all ? "Remove %zu from Liked Songs" : "Like %zu Songs",
                      rows.size());
        if (ImGui::MenuItem(label)) {
            for (const std::size_t r : rows) {
                const PlaylistEntry& e = playlist_->entries[r];
                if (e.subtune != 0 && library_->liked->contains(e.md5, e.subtune) == all) {
                    commands.likes.push_back(LikeRequest{e.md5, e.subtune, !all, fileOf(e)});
                }
            }
        }
    } else if (likes) {
        // A subtune entry is one song; a whole tune's subtunes are liked one by one.
        if (entry.subtune != 0) {
            const bool on = library_->liked->contains(entry.md5, entry.subtune);
            if (ImGui::MenuItem(on ? "Remove from Liked Songs" : "Like")) {
                commands.like = LikeRequest{entry.md5, entry.subtune, !on, file};
            }
        } else if (tune) {
            if (auto like = likeMenu(library_->liked.get(), *library_,
                                     library_->index->tune(*tune), file, commands.addToPlaylist)) {
                commands.like = std::move(like);
            }
        }
    }
    // The one right-clicked, as Play.
    showMenu(*library_, entry.md5, entry.hvscPath, commands.show);
    // Several: one line each.
    const auto copy = [&](const std::function<std::string(const PlaylistEntry&)>& text) {
        std::string lines;
        for (const std::size_t r : rows) {
            lines += (lines.empty() ? "" : "\n") + text(playlist_->entries[r]);
        }
        ImGui::SetClipboardText(lines.c_str());
    };
    // The right-clicked one's file, as Play.
    if (ImGui::MenuItem(revealLabel, nullptr, false, !file.empty())) {
        commands.reveal = file;
    }
    if (many) {
        widgets::setItemTooltip("The right-clicked entry's file");
    }
    // The copies in a submenu (user request 2026-10-25): the menu is long enough.
    if (ImGui::BeginMenu("Copy")) {
        const bool anyHvsc = std::ranges::any_of(rows, [&](std::size_t r) {
            return !playlist_->entries[r].hvscPath.empty();
        });
        if (ImGui::MenuItem(many ? "HVSC Paths" : "HVSC Path", nullptr, false, anyHvsc)) {
            // Those outside the collection have none, and no line.
            std::string lines;
            for (const std::size_t r : rows) {
                if (const std::string& path = playlist_->entries[r].hvscPath; !path.empty()) {
                    lines += (lines.empty() ? "" : "\n") + path;
                }
            }
            ImGui::SetClipboardText(lines.c_str());
        }
        if (ImGui::MenuItem(many ? "File Paths" : "File Path", nullptr, false, !file.empty())) {
            copy([this](const PlaylistEntry& e) { return fileOf(e); });
        }
        if (ImGui::MenuItem(many ? "MD5s" : "MD5")) {
            copy([](const PlaylistEntry& e) { return e.md5.hex(); });
        }
        ImGui::EndMenu();
    }
    // The files themselves, off the disk (user request 2026-10-28): worded apart from
    // Remove, and only here, with no key. Custom tunes only; a file outside the collection
    // counts as one. Entries for several subtunes of a tune share its file.
    {
        std::vector<TrashFile> trash;
        for (const std::size_t r : rows) {
            const PlaylistEntry& e = playlist_->entries[r];
            std::optional<TrashFile> own;
            if (const auto t = tuneOf(e)) {
                own = trashableTune(*library_->index, *t);
            } else if (std::error_code ec; !e.file.empty() && std::filesystem::is_regular_file(fileio::pathFromUtf8(e.file), ec)) {
                own = TrashFile{e.file, e.title.empty() ? fileNameOf(e.file) : e.title};
            }
            if (own && std::ranges::none_of(trash, [&](const TrashFile& f) { return f.file == own->file; })) {
                trash.push_back(std::move(*own));
            }
        }
        ImGui::Separator();
        const std::string label = (trash.size() > 1 ? "Move " + std::to_string(trash.size()) + " SID Files to "
                                                    : std::string("Move SID File to ")) +
                                  trashName;
        trashMenuItem(label.c_str(), std::move(trash), commands.askTrash, commands.trashFiles);
    }
    if (showsLiked()) {
        return; // Liked Songs can't be cleared all at once by mistake
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Clear Playlist")) {
        commands.clearPlaylist = active_;
    }
}

bool PlaylistPanel::playsNow(std::size_t row) const
{
    const PlaylistEntry& entry = playlist_->entries[row];
    return player_ != nullptr && library_->playsEntry(active_, row) && marksPlaying(*player_) &&
           player_->tuneHeard && entry.subtune != 0 && player_->subtune == entry.subtune;
}

std::optional<std::uint32_t> PlaylistPanel::hvscLength(const PlaylistEntry& entry) const
{
    const auto tune = tuneOf(entry);
    if (!tune) {
        return std::nullopt;
    }
    const LibraryTune& t = library_->index->tune(*tune);
    return library_->index->lengthMs(t, entry.subtune != 0 ? entry.subtune : t.startSong);
}

std::optional<std::uint32_t> PlaylistPanel::everywhereLength(const PlaylistEntry& entry) const
{
    if (!library_->userLengths) {
        return std::nullopt;
    }
    std::uint32_t subtune = entry.subtune;
    if (subtune == 0) {
        const auto tune = tuneOf(entry);
        subtune = tune ? library_->index->tune(*tune).startSong : 1;
    }
    return library_->userLengths->lengthMs(entry.md5, subtune);
}

std::optional<std::uint32_t> PlaylistPanel::ownLength(const PlaylistEntry& entry) const
{
    const auto mine = everywhereLength(entry);
    return mine ? mine : hvscLength(entry);
}

void PlaylistPanel::askTuneLength(const TuneLength& length)
{
    std::snprintf(lengthText_.data(), lengthText_.size(), "%s",
                  formatSongLength(length.ms.value_or(1)).c_str());
    LengthQuestion question;
    question.md5 = length.md5;
    question.subtune = length.subtune;
    question.everywhere = true;
    question.hvscPath = length.hvscPath;
    lengthQuestion_ = std::move(question);
    openLengthQuestion_ = true;
}

void PlaylistPanel::askEntryLength(const std::string& playlist, std::size_t row, std::uint32_t startMs)
{
    const PlaylistItem* item = library_ != nullptr ? library_->findPlaylist(playlist) : nullptr;
    if (item == nullptr || !item->playlist || row >= item->playlist->entries.size()) {
        return;
    }
    const PlaylistEntry& entry = item->playlist->entries[row];
    std::snprintf(lengthText_.data(), lengthText_.size(), "%s", formatSongLength(startMs).c_str());
    lengthQuestion_ = LengthQuestion{playlist, row, entry.md5, entry.subtune, false, {}};
    openLengthQuestion_ = true;
}

void PlaylistPanel::drawOverrideMenus(std::size_t row, const std::vector<std::size_t>& rows,
                                      Commands& commands)
{
    const PlaylistEntry& entry = playlist_->entries[row];
    const bool many = rows.size() > 1;
    // Liked Songs has likes, not entries of its own (liked.json): only "everywhere" there.
    const bool own = !showsLiked();
    std::vector<TuneRef> tunes;
    std::vector<std::size_t> withLength, withChip, withProfile, withSids;
    for (const std::size_t r : rows) {
        const PlaylistEntry& e = playlist_->entries[r];
        // A song each for the lengths; the chip and profile changes are a tune's, and
        // setting one twice does no harm.
        if (std::ranges::none_of(tunes, [&](const TuneRef& t) { return t.md5 == e.md5 && t.subtune == e.subtune; })) {
            tunes.push_back(TuneRef{e.md5, e.hvscPath, e.subtune});
        }
        if (own && e.lengthMs) {
            withLength.push_back(r);
        }
        if (own && e.chip != 0) {
            withChip.push_back(r);
        }
        if (own && !e.profile.empty()) {
            withProfile.push_back(r);
        }
        if (own && !e.sids.empty()) {
            withSids.push_back(r);
        }
    }
    if (own && ImGui::BeginMenu("Override in This Playlist")) {
        // One entry: what it has. Several: nothing ticked, and a pick is all of theirs.
        if (const auto pick = soundMenus(*library_, many ? std::uint16_t{0} : entry.chip,
                                         many ? std::string_view() : std::string_view(entry.profile),
                                         many ? std::uint16_t{0} : entryBaseChipOf(*library_, entry.md5))) {
            commands.setEntrySound = Commands::EntrySound{active_, rows, pick->chip, pick->profile};
        }
        if (auto sids = sidChoiceMenu(*library_, many ? std::span<const std::string>() : std::span<const std::string>(entry.sids),
                                      sidCountOf(*library_, entry.md5))) {
            commands.setEntrySound = Commands::EntrySound{active_, rows, std::nullopt, std::nullopt, std::move(*sids)};
        }
        // One song's length: for the entry right-clicked, when it's one subtune.
        if (ImGui::BeginMenu("Length", !many && entry.subtune != 0)) {
            const bool now = playsNow(row);
            const std::uint32_t position =
                now ? static_cast<std::uint32_t>(std::clamp<std::uint64_t>(player_->positionMs, 1,
                                                                           maxEntryLengthMs))
                    : 0;
            if (ImGui::MenuItem("Set to Current Position", now ? formatSongLength(position).c_str() : nullptr,
                                false, now)) {
                commands.setEntryLength = Commands::EntryLength{active_, {row}, position};
            }
            if (!now) {
                widgets::setItemTooltip("While this entry plays or is paused");
            }
            if (ImGui::MenuItem("Enter\xE2\x80\xA6")) {
                // The position while it plays, else what it plays now.
                const std::uint32_t start =
                    now ? position
                        : entry.lengthMs.value_or(ownLength(entry).value_or(library_->defaultSongLengthMs));
                std::snprintf(lengthText_.data(), lengthText_.size(), "%s", formatSongLength(start).c_str());
                lengthQuestion_ = LengthQuestion{active_, row, entry.md5, entry.subtune, false, {}};
                openLengthQuestion_ = true;
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    overrideEverywhereMenu(*library_, player_, tunes, commands.tunes);

    const EverywhereCounts everywhere = everywhereCounts(*library_, tunes);
    const std::size_t kinds = (withLength.empty() ? 0 : 1) + (withChip.empty() ? 0 : 1) +
                              (withProfile.empty() ? 0 : 1) + (withSids.empty() ? 0 : 1) + everywhere.kinds();
    if (!ImGui::BeginMenu("Reset Override", kinds != 0)) {
        return;
    }
    const auto entriesText = [&](const std::vector<std::size_t>& with) {
        return !many ? std::string()
                     : std::to_string(with.size()) + (with.size() == 1 ? " entry" : " entries");
    };
    const auto resetLength = [&] {
        commands.setEntryLength = Commands::EntryLength{active_, withLength, std::nullopt};
    };
    // Chip, profile and SIDs are one command: whichever is asked for, the others as they are.
    const auto resetSound = [&](bool chip, bool profile, bool sids = false) {
        std::vector<std::size_t> resetRows = chip ? withChip : std::vector<std::size_t>{};
        for (const auto& with : {profile ? withProfile : std::vector<std::size_t>{},
                                 sids ? withSids : std::vector<std::size_t>{}}) {
            for (const std::size_t r : with) {
                if (std::ranges::find(resetRows, r) == resetRows.end()) {
                    resetRows.push_back(r);
                }
            }
        }
        commands.setEntrySound = Commands::EntrySound{
            active_, std::move(resetRows), chip ? std::optional<std::uint16_t>(0) : std::nullopt,
            profile ? std::optional<std::string>(std::string()) : std::nullopt,
            sids ? std::optional<std::vector<std::string>>(std::vector<std::string>{}) : std::nullopt};
    };
    if (!withLength.empty()) {
        const std::string to =
            many ? entriesText(withLength)
                 : "back to " + formatSongLength(ownLength(entry).value_or(library_->defaultSongLengthMs));
        if (ImGui::MenuItem("Length in This Playlist", to.c_str())) {
            resetLength();
        }
    }
    if (!withChip.empty() && ImGui::MenuItem("Chip in This Playlist", entriesText(withChip).c_str())) {
        resetSound(true, false);
    }
    if (!withProfile.empty() &&
        ImGui::MenuItem("Profile in This Playlist", entriesText(withProfile).c_str())) {
        resetSound(false, true);
    }
    if (!withSids.empty() && ImGui::MenuItem("SID in This Playlist", entriesText(withSids).c_str())) {
        resetSound(false, false, true);
    }
    resetEverywhereItems(*library_, tunes, commands.tunes);
    if (kinds > 1) {
        ImGui::Separator();
        if (ImGui::MenuItem("All")) {
            if (!withLength.empty()) {
                resetLength();
            }
            if (!withChip.empty() || !withProfile.empty() || !withSids.empty()) {
                resetSound(true, true, true);
            }
            resetEverywhere(*library_, tunes, commands.tunes);
        }
    }
    ImGui::EndMenu();
}

void PlaylistPanel::drawLengthQuestion(Commands& commands)
{
    if (openLengthQuestion_) {
        ImGui::OpenPopup("##entryLength");
        openLengthQuestion_ = false;
    }
    if (!ImGui::BeginPopup("##entryLength")) {
        return;
    }
    // Still the entry asked about?
    const PlaylistItem* item = lengthQuestion_ ? library_->findPlaylist(lengthQuestion_->playlist) : nullptr;
    const Playlist* playlist = item != nullptr ? item->playlist.get() : nullptr;
    const bool everywhere = lengthQuestion_ && lengthQuestion_->everywhere;
    if (!lengthQuestion_ ||
        (!everywhere && (playlist == nullptr || lengthQuestion_->row >= playlist->entries.size() ||
                         playlist->entries[lengthQuestion_->row].md5 != lengthQuestion_->md5 ||
                         playlist->entries[lengthQuestion_->row].subtune != lengthQuestion_->subtune))) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    if (everywhere) {
        char heading[64];
        std::snprintf(heading, sizeof(heading), "Length of subtune %u everywhere", lengthQuestion_->subtune);
        widgets::textDim(heading);
    } else {
        widgets::textDim("Length in this playlist");
    }
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    const bool entered = ImGui::InputText("##length", lengthText_.data(), lengthText_.size(),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const std::optional<std::uint64_t> ms = parseTime(lengthText_.data());
    const bool valid = ms && *ms >= 1 && *ms <= maxEntryLengthMs;
    ImGui::SameLine();
    ImGui::BeginDisabled(!valid);
    const bool set = ImGui::Button("Set");
    ImGui::EndDisabled();
    if ((set || entered) && valid) {
        if (everywhere) {
            commands.tunes.lengths.push_back(TuneLength{lengthQuestion_->md5, lengthQuestion_->hvscPath,
                                                        lengthQuestion_->subtune,
                                                        static_cast<std::uint32_t>(*ms)});
        } else {
            commands.setEntryLength = Commands::EntryLength{lengthQuestion_->playlist, {lengthQuestion_->row},
                                                            static_cast<std::uint32_t>(*ms)};
        }
        ImGui::CloseCurrentPopup();
    }
    if (!valid) {
        widgets::textDim("As 1:30 or 1:30.250");
    }
    ImGui::EndPopup();
}

void PlaylistPanel::draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
                         SelectionModel& selection, Commands& commands)
{
    library_ = &library;
    player_ = &player;
    // Tabs of playlists that are gone (deleted, or missing after a restart) close.
    if (!library.playlists.empty()) {
        std::erase_if(open_, [&](const std::string& id) { return library.findPlaylist(id) == nullptr; });
    }
    if (std::ranges::find(open_, active_) == open_.end()) {
        active_ = open_.empty() ? std::string() : open_.front();
    }
    showTab(active_);
    const PlaylistItem* activeItem = library.findPlaylist(active_);
    const std::shared_ptr<const Playlist> current = activeItem != nullptr ? activeItem->playlist : nullptr;
    if (current != playlist_) {
        playlist_ = current;
        // Rows that are gone aren't selected any more.
        const std::size_t size = playlist_ ? playlist_->entries.size() : 0;
        std::erase_if(selected_, [size](std::size_t row) { return row >= size; });
        if (cursor_ && *cursor_ >= size) {
            cursor_.reset();
        }
        if (anchor_ && *anchor_ >= size) {
            anchor_.reset();
        }
        if (selectAfterChange_) {
            // What a removal picked (one row, or nothing when the playlist is empty), or
            // where moved rows went.
            selected_.clear();
            cursor_.reset();
            anchor_.reset();
            for (const std::size_t row : selectAfterChange_->rows) {
                if (row < size) {
                    selected_.insert(row);
                }
            }
            if (const auto row = selectAfterChange_->cursor; row && *row < size) {
                anchor_ = selected_.empty() ? *row : *selected_.begin();
                selectRow(*row, selection);
                scrollToCursor_ = true;
            }
            selectAfterChange_.reset();
        }
    }
    if (reveal_ && reveal_->first == active_ && playlist_) {
        if (reveal_->second < playlist_->entries.size()) {
            filterText_.fill('\0');
            shownFor_.reset();
            selected_ = {reveal_->second};
            anchor_ = reveal_->second;
            selectRow(reveal_->second, selection);
            scrollToCursor_ = true;
        }
        reveal_.reset();
    }
    if (selection.generation() != selectionGeneration_ &&
        selection.source() != SelectionModel::Source::Playlist) {
        // Another panel selected something: ours isn't the selection any more.
        selected_.clear();
        selectionGeneration_ = selection.generation();
    }
    playingMd5_ = player.tune ? library::Md5::fromHex(player.tune->md5) : std::nullopt;
    playState_ = player.state;

    rowSpans_.clear();
    // Alone in its dock node, the panel shows no dock tab row: its own tab bar is at the
    // top, with a grip to drag the window by and an X (#471). Tabbed with other panels
    // (dropped on, or dragged onto them), the node's tab row is theirs and the playlist
    // tabs sit under it, as for any window. Last frame's node says which it was.
    bool alone = true;
    if (const ImGuiWindow* self = ImGui::FindWindowByName(playlistPanelName);
        self != nullptr && self->DockNode != nullptr) {
        alone = self->DockNode->Windows.Size <= 1;
    }
    ImGuiWindowClass windowClass;
    windowClass.DockNodeFlagsOverrideSet = alone ? static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_NoTabBar) : ImGuiDockNodeFlags_None;
    ImGui::SetNextWindowClass(&windowClass);
    if (!ImGui::Begin(playlistPanelName, open)) {
        right_ = left_;
        ImGui::End();
        return;
    }
    {
        const ImVec2 min = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        left_ = min.x;
        top_ = min.y;
        right_ = min.x + size.x;
        bottom_ = min.y + size.y;
    }
    drawTabBar(open, commands);
    // A tab clicked to the front: its playlist and its state from now on.
    if (activeItem == nullptr || activeItem->id != active_) {
        showTab(active_);
        const PlaylistItem* now = library.findPlaylist(active_);
        playlist_ = now != nullptr ? now->playlist : nullptr;
    }
    // The first time a tab shows this session: at where listening stopped (#371).
    if (const PlaylistItem* item = library.findPlaylist(active_);
        item != nullptr && item->stoppedAt && placed_.insert(active_).second && selected_.empty()) {
        selected_ = {*item->stoppedAt};
        anchor_ = cursor_ = *item->stoppedAt;
        scrollToCursor_ = true;
    }
    drawRenameAndDelete(commands);
    drawLengthQuestion(commands);
    if (!playlist_) {
        // No playlist open: what to do about it.
        ImGui::Spacing();
        widgets::textDim("No playlist is open.");
        ImGui::PushTextWrapPos(0.0f);
        widgets::textDim("Open one from the Playlists folder at the top of the Browser (double "
                         "click it), or make a new one.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("New Playlist")) {
            askNewPlaylist({});
        }
        drawHowToAdd(commands);
        ImGui::End();
        return;
    }
    if (const PlaylistItem* item = library.findPlaylist(active_);
        item != nullptr && item->outside != PlaylistItem::Outside::None) {
        drawOutsideBar(*item, commands);
    }
    if (!playlist_->entries.empty()) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (focusFilter_) {
            ImGui::SetKeyboardFocusHere();
            focusFilter_ = false;
        }
        ImGui::SetNextItemAllowOverlap();
        ImGui::InputTextWithHint("##filter", "Filter by title, author or path", filterText_.data(),
                                 filterText_.size(), ImGuiInputTextFlags_EscapeClearsAll);
        widgets::setItemTooltip("Shows only the matching entries; what plays next stays the "
                              "playlist's order");
        widgets::clearButton("##clearFilter", filterText_.data());
    }
    updateShown();
    // Not while the filter box takes the keys (its own arrows, Delete and Enter).
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput) {
        handleKeys(selection, commands);
    }
    followPlaying(library, selection);

    const auto& entries = playlist_->entries;
    const LibraryIndex* index = library.index.get();
    const bool playlistPlays = library.playsFrom(active_) && marksPlaying(player);
    const PlaylistItem* shownItem = library.findPlaylist(active_);
    const std::optional<std::size_t> stoppedAt = shownItem != nullptr ? shownItem->stoppedAt : std::nullopt;
    bool rowTarget = false; // a row took the drop target this frame

    const auto acceptDrop = [&](std::optional<std::size_t> before, ImGuiDragDropFlags flags) {
        if (ImGui::AcceptDragDropPayload(dragPayload, flags) != nullptr) {
            if (auto add = resolveDrop(draggedTunes(), before)) {
                commands.addToPlaylist = std::move(add);
            }
        }
        if (ImGui::AcceptDragDropPayload(rowsPayload, flags) != nullptr &&
            draggedRows().playlist == active_) {
            moveRows(selectedRows(), before.value_or(entries.size()), commands);
        }
    };

    if (entries.empty()) {
        ImGui::Spacing();
        widgets::textDim("The playlist is empty.");
        ImGui::PushTextWrapPos(0.0f);
        widgets::textDim("Add tunes from the Browser, Search or Liked Songs with their menus "
                         "(Add to Active Playlist), drag them here, or drop files and folders from "
                         "your file manager on the window.");
        ImGui::PopTextWrapPos();
    } else {
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoPadOuterX;
        const float footer = widgets::statusLineHeight();
        const ImVec2 size(0.0f, std::max(ImGui::GetContentRegionAvail().y - footer, footer));
        // Not "playlist": tables keep their column widths in the ini file, and the Title
        // column got more room (2026-10-06) than the widths saved before. Each playlist's
        // table under its own id keeps its own scroll.
        ImGui::PushID(active_.c_str());
        if (ImGui::BeginTable("entries", 6, flags, size)) {
            {
                // The list in use (#467): a scroll that isn't ours (the wheel, the
                // scrollbar, a touchpad), the wheel at an end, a button held over it.
                const float scrollY = ImGui::GetScrollY();
                if (ownScrollFrames_ > 0) {
                    --ownScrollFrames_;
                } else if (scrollY != lastScrollY_) {
                    noteInput();
                }
                lastScrollY_ = scrollY;
                const ImGuiIO& io = ImGui::GetIO();
                if (ImGui::IsWindowHovered() && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f ||
                                                 ImGui::IsAnyMouseDown())) {
                    noteInput();
                }
            }
            if (focusList_) {
                // The table's own scrolling window, where the keys are handled.
                ImGui::SetWindowFocus();
                focusList_ = false;
                std::optional<std::size_t> row;
                if (cursor_ && std::ranges::binary_search(shown_, *cursor_)) {
                    row = cursor_;
                } else if (!shown_.empty()) {
                    row = shown_.front();
                }
                if (row) {
                    selected_ = {*row};
                    anchor_ = *row;
                    selectRow(*row, selection);
                    scrollToCursor_ = true;
                }
            }
            const float digit = ImGui::CalcTextSize("0").x;
            ImGui::TableSetupScrollFreeze(0, 1);
            // More room for the title than the Browser gives its names: it carries the
            // subtune's STIL name too ("Last Ninja 2  #4 The Street (in-game)").
            ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch |
                                                 ImGuiTableColumnFlags_NoHide, 4.0f);
            ImGui::TableSetupColumn("Author", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed,
                                    std::max(ImGui::CalcTextSize("Length").x, digit * 5.5f));
            ImGui::TableSetupColumn("Chip", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::CalcTextSize("2\xC3\x97 6581").x);
            // Hidden until the header's menu shows it; last, as the table keeps its columns
            // by their place (#375).
            ImGui::TableSetupColumn("Year", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide,
                                    ImGui::CalcTextSize("1989").x);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide,
                                    ImGui::CalcTextSize("63.9 KB").x);
            ImGui::TableHeadersRow();
            const float gutter = std::round(ImGui::GetFontSize() * 1.2f);

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(shown_.size()));
            if (scrollToCursor_ && cursor_) {
                clipper.IncludeItemByIndex(static_cast<int>(shownPosition(*cursor_)));
            }
            if (scrollToRow_) {
                clipper.IncludeItemByIndex(static_cast<int>(shownPosition(*scrollToRow_)));
            }
            while (clipper.Step()) {
                for (int position = clipper.DisplayStart; position < clipper.DisplayEnd; ++position) {
                    const std::size_t row = shown_[static_cast<std::size_t>(position)];
                    // By entry, so a row keeps its id (its menu, a drag) as the filter changes.
                    const int i = static_cast<int>(row);
                    const PlaylistEntry& entry = entries[row];
                    const auto tune = tuneOf(entry);
                    const LibraryTune* t = tune ? &index->tune(*tune) : nullptr;
                    std::string title = t != nullptr ? tuneTitle(*t)
                                        : !entry.title.empty() ? entry.title
                                                               : fileNameOf(entry.file);
                    // Another subtune picked in the top bar plays on from this entry, but
                    // the song is no longer this entry's: no mark then.
                    const bool playing = playlistPlays && library.playsEntry(active_, row) &&
                                         (entry.subtune == 0 || !player.tuneHeard ||
                                          player.subtune == entry.subtune);

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushID(i);
                    if (playing) {
                        widgets::pushPlayingRow();
                    }
                    constexpr ImGuiSelectableFlags rowFlags =
                        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick;
                    const ImVec2 start = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##row", selected_.contains(row), rowFlags)) {
                        clickRow(row, selection);
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            playedByUser_ = EntryRef{active_, row};
                            commands.playEntry = Commands::EntryRef{active_, row};
                        }
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !selected_.contains(row)) {
                        clickRow(row, selection);
                    }
                    if (menuRow_ == row) {
                        menuRow_.reset();
                        ImGui::OpenPopup("menu");
                    }
                    if (ImGui::BeginPopupContextItem("menu")) {
                        drawMenu(row, commands);
                        ImGui::EndPopup();
                    }
                    // Dragged: the selection when this row is in it, else this row.
                    if (ImGui::BeginDragDropSource()) {
                        if (!selected_.contains(row)) {
                            selected_ = {row};
                            anchor_ = row;
                        }
                        draggedRows() = DraggedRows{active_, selectedRows()};
                        const char marker = 1;
                        ImGui::SetDragDropPayload(rowsPayload, &marker, sizeof(marker));
                        ImGui::TextUnformatted(selected_.size() == 1
                                                   ? title.c_str()
                                                   : (std::to_string(selected_.size()) + " entries").c_str());
                        ImGui::EndDragDropSource();
                    }
                    rowSpans_.push_back({row, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().y});
                    // Dropped on a row: in front of it, or after it on its lower half,
                    // shown by a line there.
                    if (ImGui::BeginDragDropTarget()) {
                        rowTarget = true;
                        const ImVec2 min = ImGui::GetItemRectMin();
                        const ImVec2 max = ImGui::GetItemRectMax();
                        const bool after = ImGui::GetMousePos().y > (min.y + max.y) * 0.5f;
                        const float y = after ? max.y : min.y;
                        ImGui::GetForegroundDrawList()->AddLine(
                            ImVec2(min.x, y), ImVec2(max.x, y),
                            ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f);
                        acceptDrop(after ? row + 1 : row, ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
                        ImGui::EndDragDropTarget();
                    }
                    if (scrollToCursor_ && cursor_ == row) {
                        ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
                        scrollToCursor_ = false;
                        ownScrollFrames_ = 2;
                    }
                    if (scrollToRow_ == row) {
                        // The playing entry, centred (#467), also one at an edge. On the
                        // frame its tab comes to the front the table's size is last
                        // time's: once more on the next.
                        ImGui::ScrollToItem(ImGuiScrollFlags_AlwaysCenterY);
                        if (!ImGui::IsWindowAppearing()) {
                            scrollToRow_.reset();
                        }
                        ownScrollFrames_ = 2;
                    }
                    ImGui::SameLine(0.0f, 0.0f);
                    // The colour marker (#368) shares the play mark's gutter: a dot, or
                    // the play mark in its colour.
                    const auto color = widgets::markerColor(entry.marker);
                    if (playing) {
                        widgets::drawPlayMark(start.x, gutter, start.y, color);
                    } else if (stoppedAt == row && !playlistPlays) {
                        // Where listening stopped (#371): the play mark's outline, dim.
                        widgets::drawStoppedMark(start.x, gutter, start.y, color);
                    } else if (color) {
                        widgets::drawMarkerDot(start.x, gutter, start.y, *color);
                    }
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gutter);
                    const float titleRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                    if (t == nullptr) {
                        widgets::textDim(title);
                        widgets::setItemTooltip("Not in the collection%s%s",
                                              entry.file.empty() ? "" : ": plays from ",
                                              entry.file.c_str());
                    } else {
                        ImGui::TextUnformatted(title.c_str());
                    }
                    if (entry.subtune != 0) {
                        // The subtune after the title (and its STIL name), dim, as in
                        // Liked Songs; the whole line in a tooltip when the column cuts it.
                        // A cover's icon after it (#376), with room kept for it.
                        const SubtuneLabel label =
                            subtuneLabelOf(index, entry.md5, entry.hvscPath, entry.subtune);
                        ImGui::SameLine();
                        const bool coverIcon = library.markCovers && label.cover;
                        const float iconRoom =
                            coverIcon ? widgets::coverIconWidth() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
                        const ImVec2 at = ImGui::GetCursorScreenPos();
                        float end = at.x;
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                        const bool cut =
                            widgets::cutLine(ImVec2(at.x, at.y + ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset),
                                             titleRight - iconRoom, label.line(), {}, &end);
                        ImGui::PopStyleColor();
                        if (coverIcon) {
                            coverMark(end + ImGui::GetStyle().ItemInnerSpacing.x, at.y, titleRight, {});
                        }
                        ImGui::Dummy(ImVec2(std::max(end - at.x, 0.0f), ImGui::GetTextLineHeight()));
                        if (!label.tip(cut).empty()) {
                            widgets::setItemTooltip("%s %s", title.c_str(), label.full.c_str());
                        }
                    } else if (library.markCovers && t != nullptr && t->songs <= 1 && coverCount(*index, *t) != 0) {
                        // A whole tune of one song, as Search marks it.
                        coverMark(ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemInnerSpacing.x,
                                  ImGui::GetItemRectMin().y, titleRight, {});
                    }

                    if (ImGui::TableNextColumn()) {
                        const std::string author =
                            authorOf(index, entry.md5, entry.hvscPath, entry.subtune,
                                     t != nullptr ? std::string_view(t->author) : std::string_view(entry.author));
                        ImGui::TextUnformatted(author.c_str());
                    }
                    if (ImGui::TableNextColumn()) {
                        const auto mine = entry.subtune != 0 && !showsLiked() ? entry.lengthMs : std::nullopt;
                        const auto everywhere = everywhereLength(entry);
                        const auto hvsc = hvscLength(entry);
                        if (mine || everywhere) {
                            // The user's, here or everywhere: marked, with what it replaces.
                            textRight(formatTime(mine ? *mine : *everywhere) + "*");
                            widgets::setItemTooltip("%s", lengthOverrideNote(mine, everywhere, hvsc,
                                                                           library.defaultSongLengthMs).c_str());
                        } else if (hvsc) {
                            textRight(formatTime(*hvsc));
                        }
                    }
                    if (ImGui::TableNextColumn()) {
                        const std::string chip = t != nullptr ? shortChipText(*t) : std::string();
                        const TuneOverride* everywhere =
                            library.tuneOverrides ? library.tuneOverrides->find(entry.md5) : nullptr;
                        // Liked Songs' entries have nothing of their own.
                        if (const auto override =
                                soundOverrideText(showsLiked() ? nullptr : &entry, everywhere,
                                                  library.profiles.get(), chip)) {
                            // Chosen by the user: marked, with what the tune itself says.
                            ImGui::TextUnformatted((override->chip + "*").c_str());
                            widgets::setItemTooltip("%s", override->note.c_str());
                        } else {
                            widgets::chipCell(chip);
                        }
                    }
                    if (ImGui::TableNextColumn() && t != nullptr) {
                        ImGui::TextUnformatted(yearText(t->released).c_str());
                    }
                    if (ImGui::TableNextColumn() && t != nullptr) {
                        textRight(sizeText(t->bytes));
                    }
                    if (playing) {
                        widgets::popPlayingRow();
                    }
                    ImGui::PopID();
                }
            }
            clipper.End();
            // The rows in view, for Page Up and Down (the clipper draws just those).
            pageRows_ = rowSpans_.size();
            ImGui::EndTable();
        }
        ImGui::PopID();
        widgets::statusLineStart();
        char status[96];
        if (filtering()) {
            std::snprintf(status, sizeof(status), "%zu of %zu entries", shown_.size(), entries.size());
        } else {
            std::snprintf(status, sizeof(status), entries.size() == 1 ? "%zu entry" : "%zu entries",
                          entries.size());
        }
        if (duplicatesFor_ != playlist_) {
            duplicatesFor_ = playlist_;
            duplicates_ = duplicateRows(*playlist_).size();
        }
        // Counted again only when something it is counted from changes (#348): a new
        // playlist, index or set of the user's lengths is a new object, the filter is its
        // text, and the play modes decide which subtunes a whole tune plays.
        const LengthKey key{playlist_,
                            library.index,
                            library.userLengths,
                            std::string(filterText_.data()),
                            library.playModes.allSubtunes,
                            library.playModes.justSongs,
                            library.skipShorterMs,
                            !showsLiked()};
        if (!(key == lengthFor_)) {
            lengthFor_ = key;
            length_ = playlistLength(*playlist_, filtering() ? &shown_ : nullptr, library, key.entryOverrides);
        }
        const char* dot = " \xC2\xB7 ";
        widgets::textDim(std::string(status) + dot + formatDuration(length_.ms));
        widgets::setItemTooltip("How long playing %s takes, by each one's song length: its own, the "
                              "collection's, or Songlengths.md5's. A month counts as 30 days and a "
                              "year as 365.",
                              filtering() ? "the entries shown" : "the playlist");
        if (length_.unknown > 0) {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextColored(themeColor(Color::Warning), "%s%zu without a length", dot, length_.unknown);
            widgets::setItemTooltip("Entries whose song length isn't known: they aren't in the total. "
                                  "The default length (Settings) would play for them.");
        }
        if (duplicates_ > 0) {
            ImGui::SameLine(0.0f, 0.0f);
            widgets::textDim(dot + std::to_string(duplicates_) + (duplicates_ == 1 ? " duplicate" : " duplicates"));
            widgets::setItemTooltip("Entries for a song that's in the playlist already. The tab's menu "
                                  "removes them (Remove Duplicates).");
        }
        widgets::statusLineEnd();
    }

    // Files dragged from the file manager: the line where they'd go.
    if (externalDrag_ && onPanel(externalDrag_->first, externalDrag_->second)) {
        const std::size_t place = *dropPlace(externalDrag_->first, externalDrag_->second);
        float y = top_;
        for (const RowSpan& span : rowSpans_) {
            if (span.row == place) {
                y = span.top;
            } else if (span.row + 1 == place) {
                y = span.bottom;
            }
        }
        ImGui::GetForegroundDrawList()->AddLine(ImVec2(left_, y), ImVec2(right_, y),
                                                ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f);
    }
    drawHowToAdd(commands);

    // Anywhere else on the panel: at the end.
    if (!rowTarget) {
        const ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (ImGui::BeginDragDropTargetCustom(window->InnerRect, ImGui::GetID("##dropEnd"))) {
            acceptDrop(std::nullopt, ImGuiDragDropFlags_None);
            ImGui::EndDragDropTarget();
        }
    }
    ImGui::End();
}

} // namespace flipsid::ui
