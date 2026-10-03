// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Tune info panel (library_panels.h, DESIGN §5.3): the selected tune's details as
// tune_details.h formats them, made again only when the selection, the playing tune or the
// index changes.

#include "widgets.h"

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/search_format.h>

#include <imgui.h>

#include <algorithm>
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

void drawDetailRows(const char* id, const std::vector<DetailRow>& rows, float labelWidth)
{
    if (rows.empty() || !beginTwoColumns(id, labelWidth)) {
        return;
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const DetailRow& row = rows[i];
        widgets::rowLabel(row.label.c_str());
        ImGui::PushID(static_cast<int>(i));
        if (row.mono) {
            ImGui::PushFont(fonts().mono, monoFontSize);
        }
        if (row.dim) {
            dimWrapped(row.value);
        } else {
            wrappedText(row.value);
        }
        if (row.mono) {
            ImGui::PopFont();
        }
        if (row.copyable) {
            if (ImGui::IsItemClicked()) {
                ImGui::SetClipboardText(row.value.c_str());
            }
            ImGui::SetItemTooltip("Click to copy");
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void drawStil(const char* id, const std::vector<StilSection>& sections, float labelWidth)
{
    ImGui::PushID(id);
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const StilSection& section = sections[i];
        if (!section.heading.empty()) {
            ImGui::Spacing();
            ScopedFont heading(fonts().semiBold);
            ImGui::TextUnformatted(section.heading.c_str());
        }
        ImGui::PushID(static_cast<int>(i));
        if (beginTwoColumns("lines", labelWidth)) {
            for (const StilLine& line : section.lines) {
                widgets::rowLabel(line.label.c_str());
                wrappedText(line.text);
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

// The subtunes' lengths in as many columns as fit, numbered down each column: a tune can
// have 256 of them.
void drawLengths(const TuneDetails& details)
{
    const auto& lengths = details.lengths;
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
                if (length.known) {
                    ImGui::TextUnformatted(length.length.c_str());
                } else {
                    ImGui::TextDisabled("%s", length.length.c_str());
                    ImGui::SetItemTooltip("Not in Songlengths.md5: the default length");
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
    if (library.index == index_ && selection.generation() == selectionGeneration_ &&
        player.tune == playing_ && library.defaultSongLengthMs == defaultLengthMs_) {
        return;
    }
    index_ = library.index;
    selectionGeneration_ = selection.generation();
    playing_ = player.tune;
    defaultLengthMs_ = library.defaultSongLengthMs;
    details_ = {};
    showsSelection_ = false;
    showsPlaying_ = false;

    const std::optional<library::Md5> playingMd5 =
        playing_ ? library::Md5::fromHex(playing_->md5) : std::nullopt;
    const auto& selected = selection.selected();
    if (selected && index_ != nullptr) {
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
    if (!showsSelection_ && playing_) {
        const auto inIndex = index_ != nullptr && playingMd5 ? index_->findMd5(*playingMd5)
                                                              : std::span<const std::uint32_t>();
        details_ = !inIndex.empty()
                       ? tuneDetails(*index_, inIndex.front(), defaultLengthMs_, playing_.get())
                       : playingDetails(*playing_, index_.get(), defaultLengthMs_);
        showsPlaying_ = true;
    }
}

std::optional<std::uint32_t> TuneInfoPanel::draw(bool* open, const LibraryView& library,
                                                 const PlayerSnapshot& player,
                                                 SelectionModel& selection, Commands& commands)
{
    if (!ImGui::Begin(tuneInfoPanelName, open)) {
        ImGui::End();
        return std::nullopt;
    }
    update(library, player, selection);
    std::optional<std::uint32_t> reveal;

    if (details_.empty) {
        ImGui::Spacing();
        dimWrapped("Play a tune, or select one in the Browser, Search or the playlist, to see "
                   "what's known about it: its header, song lengths, STIL entry and known "
                   "bugs. A SID file dropped on the window plays.");
        ImGui::End();
        return reveal;
    }

    // Which tune this is, and the ways to the others.
    const char* caption = showsSelection_ && showsPlaying_ ? "Selected, playing"
                          : showsSelection_                ? (details_.folder ? "Selected folder" : "Selected")
                                                           : "Playing";
    widgets::textDim(caption);
    const bool inIndex = details_.tune != TuneDetails::noTune && index_ != nullptr;
    if (showsSelection_ && inIndex && !showsPlaying_) {
        const std::filesystem::path file = index_->filePath(index_->tune(details_.tune));
        if (!file.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Play")) {
                const std::u8string text = file.u8string();
                commands.playFile = PlayRequest{std::string(text.begin(), text.end()), 0};
            }
        }
    }
    if (showsSelection_ && player.tune && !showsPlaying_) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Show Playing")) {
            selection.clear();
        }
        ImGui::SetItemTooltip("Show the playing tune here instead");
    }
    if (!showsSelection_ && inIndex) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Show in Browser")) {
            reveal = details_.tune;
        }
    }

    {
        ScopedFont title(fonts().semiBold, titleFontSize);
        // The heart likes the subtune that's heard, as L does (Liked Songs).
        if (showsPlaying_) {
            if (const auto like = toggledLike(player, library.liked.get())) {
                if (widgets::heartToggle("like", !like->liked,
                                         like->liked ? "Like this subtune (L)"
                                                     : "Liked: click to remove it from Liked Songs (L)")) {
                    commands.like = like;
                }
                ImGui::SameLine();
            }
        }
        if (isUnknownText(details_.title)) {
            dimWrapped(details_.title);
        } else {
            wrappedText(details_.title);
        }
    }
    if (isUnknownText(details_.author)) {
        dimWrapped(details_.author);
    } else if (!details_.author.empty()) {
        wrappedText(details_.author);
    }
    if (!details_.released.empty()) {
        dimWrapped(details_.released);
    }

    const float labels = labelWidth(details_);
    // What plays now: the subtune, the time (until M2 Now Playing's).
    if (showsPlaying_ && player.tune) {
        ImGui::SeparatorText("Playing");
        drawPlayingRows(player, labels);
    }
    if (!details_.header.empty()) {
        ImGui::SeparatorText(details_.folder ? "Folder" : "Header");
        drawDetailRows("header", details_.header, labels);
    }
    if constexpr (showPlayerRoutine) {
        ImGui::SeparatorText("Player");
    }
    if (!details_.library.empty()) {
        ImGui::SeparatorText("Library");
        drawDetailRows("library", details_.library, labels);
    }
    if (!details_.lengths.empty()) {
        ImGui::SeparatorText("Song lengths");
        drawLengths(details_);
    }
    if (!details_.stil.empty()) {
        ImGui::SeparatorText("STIL");
        drawStil("stil", details_.stil, labels);
    }
    if (!details_.folderStil.empty()) {
        ImGui::SeparatorText("STIL for the folder");
        dimWrapped(details_.folderStilPath);
        drawStil("folderStil", details_.folderStil, labels);
    }
    if (!details_.bugs.empty()) {
        ImGui::SeparatorText("Known bugs (BUGlist)");
        for (const std::string& bug : details_.bugs) {
            ImGui::Bullet();
            ImGui::SameLine();
            wrappedText(bug);
        }
    }
    ImGui::End();
    return reveal;
}

} // namespace flipsid::ui
