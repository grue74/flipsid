// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Tune info panel (library_panels.h, DESIGN §5.3): the selected tune's details as
// tune_details.h formats them, made again only when the selection, the playing tune or the
// index changes.

#include "widgets.h"

#include <flipsid/library/library_index.h>
#include <flipsid/player/song_end.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/search_format.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {
namespace {

// The player routine (SIDId, DESIGN §5.4) gets a row once its task is done; until then the
// panel doesn't pretend to know.
constexpr bool showPlayerRoutine = false;

void wrappedText(std::string_view text)
{
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

void dimWrapped(std::string_view text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    wrappedText(text);
    ImGui::PopStyleColor();
}

bool beginTwoColumns(const char* id, float labelWidth)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) {
        return false;
    }
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// What was copied last, and when: its tooltip says so for a moment (#378).
struct Copied {
    std::string value;
    double at = -100.0;
};
Copied& lastCopied()
{
    static Copied copied;
    return copied;
}

// The item before: its value copied with a click (#378), with a hand to say it can be.
void clickToCopy(const std::string& value)
{
    if (value.empty() || !ImGui::IsItemHovered()) {
        return;
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked()) {
        ImGui::SetClipboardText(value.c_str());
        lastCopied() = {value, ImGui::GetTime()};
    }
    const bool copied = lastCopied().value == value && ImGui::GetTime() - lastCopied().at < 1.5;
    widgets::setTooltip("%s", copied ? "Copied" : "Click to copy");
}

// "Copy "<value>"" for a menu, cut short when it's long.
std::string copyLabel(const std::string& value)
{
    constexpr std::size_t shown = 40;
    std::string label = value.size() <= shown ? value : value.substr(0, shown) + "\xE2\x80\xA6";
    return "Copy \"" + label + "\"";
}

// The item before (the author, the released line, a STIL title): a click opens its menu
// of Search items and Copy (#378). `open`: opened by a debug action.
void valueMenu(const char* id, const std::string& value, bool open, const std::function<void()>& searchItems)
{
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        widgets::setTooltip("Click to search for it or copy it");
    }
    if (ImGui::IsItemClicked() || open) {
        ImGui::OpenPopup(id);
    }
    if (ImGui::BeginPopup(id)) {
        searchItems();
        ImGui::Separator();
        if (ImGui::MenuItem(copyLabel(value).c_str())) {
            ImGui::SetClipboardText(value.c_str());
        }
        ImGui::EndPopup();
    }
}

// A STIL line that names something (a cover's title, its artist): searched for as words.
bool namesSomething(const std::string& label)
{
    return label == "Title" || label == "Artist" || label == "Name" || label == "Author";
}

// The rows; a file row's "show it in its folder" goes to commands.reveal.
void drawDetailRows(const char* id, const std::vector<DetailRow>& rows, float labelWidth,
                    Commands& commands)
{
    if (rows.empty() || !beginTwoColumns(id, labelWidth)) {
        return;
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const DetailRow& row = rows[i];
        widgets::rowLabel(row.label.c_str());
        ImGui::PushID(static_cast<int>(i));
        if (row.file) {
            const ImVec4 color = ImGui::GetStyleColorVec4(row.dim ? ImGuiCol_TextDisabled : ImGuiCol_Text);
            if (widgets::pathText("file", row.value, widgets::PathKind::File,
                                  ImGui::GetContentRegionAvail().x, color)) {
                commands.reveal = row.value;
            }
            ImGui::PopID();
            continue;
        }
        if (row.mono) {
            ImGui::PushFont(fonts().mono, fonts().monoSize);
        }
        if (row.dim) {
            dimWrapped(row.value);
        } else {
            wrappedText(row.value);
        }
        if (row.mono) {
            ImGui::PopFont();
        }
        // Every value is copied with a click (#378).
        clickToCopy(row.value);
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void drawStil(const char* id, const std::vector<StilSection>& sections, float labelWidth, Commands& commands,
              std::string* openMenu, bool markCovers)
{
    ImGui::PushID(id);
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const StilSection& section = sections[i];
        if (!section.heading.empty()) {
            ImGui::Spacing();
            ScopedFont heading(fonts().heading);
            ImGui::TextUnformatted(section.heading.c_str());
            // The star the lists show for a cover, so it reads as one.
            if (markCovers && section.cover) {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                widgets::drawCoverIcon(at, ImGui::GetColorU32(ImGuiCol_TextDisabled));
                ImGui::Dummy(ImVec2(widgets::coverIconWidth(), ImGui::GetTextLineHeight()));
                widgets::setItemTooltip("A cover");
            }
        }
        ImGui::PushID(static_cast<int>(i));
        if (beginTwoColumns("lines", labelWidth)) {
            for (std::size_t j = 0; j < section.lines.size(); ++j) {
                const StilLine& line = section.lines[j];
                widgets::rowLabel(line.label.c_str());
                ImGui::PushID(static_cast<int>(j));
                wrappedText(line.text);
                if (namesSomething(line.label)) {
                    const bool open = openMenu != nullptr && *openMenu == "stil";
                    if (open) {
                        openMenu->clear();
                    }
                    valueMenu("##stilMenu", line.text, open, [&] {
                        const std::string label = "Search for \"" + line.text + "\"";
                        if (ImGui::MenuItem(label.c_str())) {
                            commands.show.text = line.text;
                        }
                    });
                } else {
                    clickToCopy(line.text);
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

// The subtunes' lengths in as many columns as fit, numbered down each column: a tune can
// have 256 of them.
// `shorterMs`: what "Just songs" passes over, dim (0: that mode is off).
void drawLengths(const TuneDetails& details, std::uint32_t shorterMs)
{
    const auto& lengths = details.lengths;
    const std::vector<bool> passedOver =
        skippedSubtunes(static_cast<std::uint32_t>(lengths.size()), shorterMs, [&](std::uint32_t s) {
            const SubtuneLengthRow& row = lengths[s - 1];
            return row.known ? std::optional<std::uint32_t>(row.ms) : std::nullopt;
        });
    const bool mixedSpeeds = std::any_of(lengths.begin(), lengths.end(), [&](const SubtuneLengthRow& l) {
        return l.speed != lengths.front().speed;
    });
    const ImGuiStyle& style = ImGui::GetStyle();
    const float numberWidth = ImGui::CalcTextSize(lengths.size() >= 100 ? "000" : "00").x;
    float lengthWidth = 0.0f;
    for (const SubtuneLengthRow& length : lengths) {
        lengthWidth = std::max(lengthWidth, ImGui::CalcTextSize(length.length.c_str()).x);
    }
    const float cellWidth = numberWidth + lengthWidth +
                            (mixedSpeeds ? ImGui::CalcTextSize("CIA").x + style.ItemSpacing.x : 0.0f) +
                            style.ItemSpacing.x + style.CellPadding.x * 2.0f;
    // One cell also says "start".
    const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("start").x -
                       style.ItemSpacing.x;
    const int columns = std::clamp(static_cast<int>(room / cellWidth), 1,
                                   std::max(1, static_cast<int>(lengths.size())));
    const std::size_t rows = (lengths.size() + static_cast<std::size_t>(columns) - 1) /
                             static_cast<std::size_t>(columns);
    if (!lengths.empty() && ImGui::BeginTable("lengths", columns, ImGuiTableFlags_SizingFixedFit)) {
        for (std::size_t row = 0; row < rows; ++row) {
            ImGui::TableNextRow();
            for (int column = 0; column < columns; ++column) {
                ImGui::TableNextColumn();
                const std::size_t i = static_cast<std::size_t>(column) * rows + row;
                if (i >= lengths.size()) {
                    continue;
                }
                const SubtuneLengthRow& length = lengths[i];
                const std::string number = std::to_string(length.subtune);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + numberWidth -
                                     ImGui::CalcTextSize(number.c_str()).x);
                ImGui::TextDisabled("%s", number.c_str());
                ImGui::SameLine();
                if (length.known && length.subtune <= passedOver.size() && passedOver[length.subtune - 1]) {
                    // Too short for "Just songs": dim, as the lists show it.
                    ImGui::TextDisabled("%s", length.length.c_str());
                    clickToCopy(length.length);
                } else if (length.known) {
                    ImGui::TextUnformatted(length.length.c_str());
                    clickToCopy(length.length);
                } else {
                    ImGui::TextDisabled("%s", length.length.c_str());
                    widgets::setItemTooltip("Not in Songlengths.md5: the default length");
                }
                if (mixedSpeeds) {
                    ImGui::SameLine();
                    ImGui::TextUnformatted(length.speed.c_str());
                }
                if (length.start) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("start");
                }
            }
        }
        ImGui::EndTable();
    }
    dimWrapped(details.lengthsNote);
}

std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

float labelWidth(const TuneDetails& details)
{
    float width = ImGui::CalcTextSize("Comment").x;
    for (const auto* rows : {&details.header, &details.library}) {
        for (const DetailRow& row : *rows) {
            width = std::max(width, ImGui::CalcTextSize(row.label.c_str()).x);
        }
    }
    return width;
}

} // namespace

void TuneInfoPanel::update(const LibraryView& library, const PlayerSnapshot& player,
                           const SelectionModel& selection)
{
    // What to show: the selection, which every new one brings back; with Follow playback,
    // each new tune that plays, until the next selection.
    const bool newSelection = selection.generation() != selectionGeneration_;
    const bool newTune = player.tune != playing_;
    if (newSelection) {
        followingPlayback_ = false;
    }
    if (followPlayback_ && newTune && player.tune) {
        followingPlayback_ = true;
    }
    if (library.index == index_ && !newSelection && !newTune &&
        library.defaultSongLengthMs == defaultLengthMs_ && followingPlayback_ == shownFollowing_ &&
        library.liked == liked_) {
        return;
    }
    liked_ = library.liked;
    index_ = library.index;
    selectionGeneration_ = selection.generation();
    playing_ = player.tune;
    defaultLengthMs_ = library.defaultSongLengthMs;
    shownFollowing_ = followingPlayback_;
    details_ = {};
    showsSelection_ = false;
    showsPlaying_ = false;

    const std::optional<library::Md5> playingMd5 =
        playing_ ? library::Md5::fromHex(playing_->md5) : std::nullopt;
    const auto& selected = selection.selected();
    if (followingPlayback_ && playing_) {
        // As below, for the tune that plays.
    } else if (selected && selected->likedSongs) {
        if (liked_) {
            details_ = likedSongsDetails(index_.get(), *liked_);
            showsSelection_ = true;
        }
    } else if (selected && index_ != nullptr) {
        if (selected->isFolder()) {
            if (const auto folder = index_->findFolder(selected->path)) {
                details_ = folderDetails(*index_, *folder);
                showsSelection_ = true;
            }
        } else if (const auto tune = findSelectedTune(*index_, *selected)) {
            showsSelection_ = true;
            showsPlaying_ = playingMd5 && *playingMd5 == index_->tune(*tune).md5;
            details_ = tuneDetails(*index_, *tune, defaultLengthMs_,
                                   showsPlaying_ ? playing_.get() : nullptr);
        }
    }
    // A tune the collection doesn't have (#351), or with no collection at all: what plays
    // says it, or else the file's own header, read once for this selection.
    // While the index loads, a collection tune (no file of its own) waits for it.
    if (!followingPlayback_ && !showsSelection_ && selected && !selected->likedSongs &&
        !selected->isFolder() && (index_ != nullptr || !selected->file.empty())) {
        showsSelection_ = true;
        if (playing_ && playingMd5 == selected->md5) {
            showsPlaying_ = true;
            details_ = playingDetails(*playing_, index_.get(), defaultLengthMs_);
        } else {
            // A playlist entry's own title and author, for a file that is gone.
            const PlaylistEntry* entry = nullptr;
            if (const PlaylistItem* item = library.findPlaylist(selected->playlist);
                item != nullptr && !item->liked() && item->playlist &&
                selected->entry < item->playlist->entries.size() &&
                item->playlist->entries[selected->entry].md5 == *selected->md5) {
                entry = &item->playlist->entries[selected->entry];
            }
            details_ = fileDetails(selected->file, *selected->md5, index_.get(), defaultLengthMs_,
                                   entry != nullptr ? std::string_view(entry->title) : std::string_view(),
                                   entry != nullptr ? std::string_view(entry->author) : std::string_view());
        }
    }
    if (followingPlayback_ && playing_) {
        const auto inIndex = index_ != nullptr && playingMd5 ? index_->findMd5(*playingMd5)
                                                              : std::span<const std::uint32_t>();
        details_ = !inIndex.empty()
                       ? tuneDetails(*index_, inIndex.front(), defaultLengthMs_, playing_.get())
                       : playingDetails(*playing_, index_.get(), defaultLengthMs_);
        showsPlaying_ = true;
    }
}

void TuneInfoPanel::drawHeart(const LibraryView& library, const PlayerSnapshot& player,
                              const SelectionModel& selection, Commands& commands)
{
    const LikedSongs* liked = library.liked.get();
    if (liked == nullptr) {
        return;
    }
    // The subtune the selection names (a playlist entry, a liked song), if any.
    const auto& selected = selection.selected();
    const std::uint32_t selectedSubtune = showsSelection_ && selected ? selected->subtune : 0;
    const bool inIndex = details_.tune != TuneDetails::noTune && index_ != nullptr;
    const library::LibraryTune* tune = inIndex ? &index_->tune(details_.tune) : nullptr;

    // After the title: what plays, as L likes it, unless the selection names another
    // subtune of it.
    if (showsPlaying_ && (selectedSubtune == 0 || selectedSubtune == player.subtune)) {
        if (const auto like = toggledLike(player, liked)) {
            ImGui::SameLine();
            if (widgets::heartToggle("like", !like->liked,
                                     like->liked ? "Like this subtune (L)"
                                                 : "Liked: click to remove it from Liked Songs (L)")) {
                commands.like = like;
            }
            return;
        }
    }
    if (tune == nullptr || details_.folder) {
        return;
    }
    const std::string file = utf8(index_->filePath(*tune));
    // One subtune: the selection's, or the tune's only one.
    if (selectedSubtune != 0 || tune->songs <= 1) {
        const std::uint32_t subtune = selectedSubtune != 0 ? selectedSubtune : 1;
        const bool on = liked->contains(tune->md5, subtune);
        ImGui::SameLine();
        char tip[80];
        std::snprintf(tip, sizeof(tip), on ? "Liked: click to remove subtune %u from Liked Songs"
                                           : "Like subtune %u", subtune);
        if (widgets::heartToggle("like", on, tip)) {
            commands.like = LikeRequest{tune->md5, subtune, !on, file};
        }
        return;
    }
    // A whole tune with several: filled when any is liked, and a click lists them.
    const std::size_t count = liked->likedCount(tune->md5);
    ImGui::SameLine();
    char tip[80];
    std::snprintf(tip, sizeof(tip), count == 0 ? "Like a subtune" : "%zu of its subtunes liked: click for which",
                  count);
    if (widgets::heartToggle("like", count > 0, tip)) {
        ImGui::OpenPopup("##likeSubtunes");
    }
    if (ImGui::BeginPopup("##likeSubtunes")) {
        ScopedFont body(fonts().text, fonts().textSize);
        if (auto like = likeSubtuneItems(*liked, library, *tune, file)) {
            commands.like = std::move(like);
        }
        ImGui::EndPopup();
    }
}

void TuneInfoPanel::draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
                         const SelectionModel& selection, Commands& commands)
{
    if (!ImGui::Begin(tuneInfoPanelName, open)) {
        ImGui::End();
        return;
    }
    update(library, player, selection);

    // Follow playback: a toggle in the panel's top right corner.
    {
        const char* label = "Follow playback";
        const float width = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
                            ImGui::CalcTextSize(label).x;
        const float x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), x));
        if (ImGui::Checkbox(label, &followPlayback_)) {
            followingPlayback_ = followPlayback_ && player.tune != nullptr;
        }
        widgets::setItemTooltip("Show each tune that starts playing, until something else is "
                              "selected");
    }

    if (details_.empty) {
        ImGui::Spacing();
        ImGui::NewLine();
        dimWrapped("Select a tune in the Browser, Search or the playlist to see what's known "
                   "about it: its header, song lengths, STIL entry and known bugs. With "
                   "Follow playback, each tune that starts playing shows here.");
        ImGui::End();
        return;
    }

    {
        ScopedFont title(fonts().heading, fonts().titleSize);
        if (isUnknownText(details_.title)) {
            dimWrapped(details_.title);
        } else {
            wrappedText(details_.title);
        }
        drawHeart(library, player, selection, commands);
        // What plays: a tag after the title, in the lists' playing colour, in place of a
        // Playing section (user request 2026-10-30; the top bar has its subtune and time).
        // Not when the selection names another subtune of it.
        const auto& selected = selection.selected();
        const std::uint32_t selectedSubtune = showsSelection_ && selected ? selected->subtune : 0;
        if (showsPlaying_ && player.tune && (selectedSubtune == 0 || selectedSubtune == player.subtune)) {
            const float titleHeight = ImGui::GetTextLineHeight();
            ImGui::SameLine();
            ScopedFont tag(fonts().heading, fonts().textSize * 0.8f);
            const char* playing = "PLAYING";
            if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(playing).x) {
                ImGui::NewLine();
            } else {
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (titleHeight - ImGui::GetTextLineHeight()) * 0.5f);
            }
            ImGui::TextColored(widgets::playingColor(), "%s", playing);
        }
    }
    // Heard without the ROMs it needs: said where the silence is noticed.
    if (showsPlaying_ && player.tune && player.tuneHeard && player.tune->basic && !player.romsInUse.basic) {
        ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
        wrappedText("Needs the C64's BASIC and KERNAL ROMs: choose their folder in File > Settings");
        ImGui::PopStyleColor();
        widgets::setItemTooltip("A BASIC program, which libsidplayfp can't run without the real ROMs. "
                              "They're copyrighted, so flipSID can't include them; VICE comes with "
                              "them.");
    }
    // A debug action's menu to open (openValueMenu()), once.
    const auto takeOpenMenu = [this](std::string_view which) {
        if (openMenu_ != which) {
            return false;
        }
        openMenu_.clear();
        return true;
    };
    if (isUnknownText(details_.author)) {
        dimWrapped(details_.author);
    } else if (!details_.author.empty()) {
        wrappedText(details_.author);
        // A Search item for each name (user decision 2026-10-24); Copy has them all.
        valueMenu("##authorMenu", details_.author, takeOpenMenu("author"), [&] {
            for (const std::string& name : authorNames(details_.author)) {
                const std::string label = "Search for Tunes by " + name;
                if (ImGui::MenuItem(label.c_str())) {
                    commands.show.author = name;
                }
            }
        });
    }
    if (!details_.released.empty()) {
        dimWrapped(details_.released);
        // Its year as Search's year filter (user decision 2026-10-24).
        const std::uint16_t year = library::releaseYear(details_.released);
        valueMenu("##releasedMenu", details_.released, takeOpenMenu("released"), [&] {
            char label[48];
            std::snprintf(label, sizeof(label), "Search for Tunes from %u", static_cast<unsigned>(year));
            if (ImGui::MenuItem(label, nullptr, false, year != 0)) {
                commands.show.year = year;
            }
        });
    }

    const float labels = labelWidth(details_);
    // A folder's summary leads; a tune's header goes last (user request 2026-10-30): what's
    // known about the tune comes before the file's own fields.
    if (details_.folder && !details_.header.empty()) {
        ImGui::SeparatorText("Folder");
        drawDetailRows("header", details_.header, labels, commands);
    }
    if constexpr (showPlayerRoutine) {
        ImGui::SeparatorText("Player");
    }
    // What the user chose for it (#321): everywhere, and in the playlist it was picked in,
    // else the one it plays from.
    // Made each frame: a menu changes it without the selection changing.
    if (!details_.folder) {
        const bool inIndex = details_.tune != TuneDetails::noTune && index_ != nullptr;
        const library::LibraryTune* t = inIndex ? &index_->tune(details_.tune) : nullptr;
        std::optional<library::Md5> md5;
        if (t != nullptr) {
            md5 = t->md5;
        } else if (showsPlaying_ && player.tune) {
            md5 = library::Md5::fromHex(player.tune->md5);
        } else if (const auto& selected = selection.selected(); showsSelection_ && selected) {
            md5 = selected->md5; // a file from outside the collection (#351)
        }
        const PlaylistItem* playingFrom = nullptr;
        const PlaylistEntry* entry = nullptr;
        const auto entryOf = [&](const std::string& id, std::size_t row) {
            const PlaylistItem* item = library.findPlaylist(id);
            if (md5 && item != nullptr && !item->liked() && item->playlist &&
                row < item->playlist->entries.size() && item->playlist->entries[row].md5 == *md5) {
                playingFrom = item;
                entry = &item->playlist->entries[row];
            }
        };
        if (const auto& selected = selection.selected(); selected && !selected->playlist.empty()) {
            entryOf(selected->playlist, selected->entry);
        }
        if (entry == nullptr && library.playingList == PlayList::Playlist && library.playingEntry) {
            entryOf(library.playingPlaylist, *library.playingEntry);
        }
        const TuneOverride* everywhere =
            md5 && library.tuneOverrides ? library.tuneOverrides->find(*md5) : nullptr;
        const library::UserSongLengths::Tune* userLengths = nullptr;
        if (md5 && library.userLengths) {
            if (const auto it = library.userLengths->tunes().find(*md5); it != library.userLengths->tunes().end()) {
                userLengths = &it->second;
            }
        }
        if (everywhere != nullptr || entry != nullptr || userLengths != nullptr) {
            const OverrideRows rows = overrideRows(
                everywhere, entry, library.profiles.get(), t != nullptr ? shortChipText(*t) : std::string(),
                userLengths, t != nullptr ? index_->lengthsMs(*t) : std::span<const std::uint32_t>(),
                library.defaultSongLengthMs);
            if (!rows.global.empty()) {
                ImGui::SeparatorText("Global overrides");
                drawDetailRows("overrides", rows.global, labels, commands);
            }
            if (!rows.playlist.empty()) {
                ImGui::SeparatorText(("Playlist \"" + playlistName(*playingFrom) + "\" overrides").c_str());
                drawDetailRows("playlistOverrides", rows.playlist, labels, commands);
            }
        }
    }
    if (!details_.library.empty()) {
        ImGui::SeparatorText("Library");
        drawDetailRows("library", details_.library, labels, commands);
    }
    if (!details_.lengths.empty()) {
        ImGui::SeparatorText("Song lengths");
        drawLengths(details_, justSongsShorterMs(library));
    }
    if (!details_.stil.empty()) {
        ImGui::SeparatorText("STIL");
        if (!details_.stilFrom.empty()) {
            dimWrapped(details_.stilFrom);
        }
        drawStil("stil", details_.stil, labels, commands, &openMenu_, library.markCovers);
    }
    if (!details_.folderStil.empty()) {
        ImGui::SeparatorText("STIL for the folder");
        dimWrapped(details_.folderStilPath);
        drawStil("folderStil", details_.folderStil, labels, commands, nullptr, false);
    }
    if (!details_.bugs.empty()) {
        ImGui::SeparatorText("Known bugs (BUGlist)");
        for (const std::string& bug : details_.bugs) {
            ImGui::Bullet();
            ImGui::SameLine();
            wrappedText(bug);
        }
    }
    if (!details_.folder && !details_.header.empty()) {
        ImGui::SeparatorText("Header");
        drawDetailRows("header", details_.header, labels, commands);
    }
    ImGui::End();
}

} // namespace flipsid::ui
