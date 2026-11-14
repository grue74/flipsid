// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Browser panel (library_panels.h): the filter box, the folder tree as a virtual list
// (only the rows in view are drawn, so 61k tunes cost what 40 do), and the library's
// status underneath.

#include "widgets.h"

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/search_format.h>

#include <imgui.h>
#include <imgui_internal.h> // ScrollToItem(), ClearActiveID()

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

namespace flipsid::ui {
namespace {

using library::LibraryIndex;
using library::LibraryTune;

// Formatted rows kept at most; the view shows a few dozen at a time.
constexpr std::size_t maxCachedRows = 4096;


std::string grouped(std::uint64_t value)
{
    std::string digits = std::to_string(value);
    for (std::size_t i = digits.size(); i > 3; i -= 3) {
        digits.insert(i - 3, ",");
    }
    return digits;
}

std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

void textRight(std::string_view text)
{
    const float width = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    const float available = ImGui::GetContentRegionAvail().x;
    if (width < available) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - width);
    }
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

// A tune's file, UTF-8; empty when there's none to play (Songlengths.md5 only).
std::string tuneFile(const LibraryIndex& index, std::uint32_t tune)
{
    return utf8(index.filePath(index.tune(tune)));
}

// A liked song's file name, for one the collection doesn't have.
std::string fileNameOf(const LikedSong& song)
{
    const std::string_view path = !song.file.empty() ? song.file : song.hvscPath;
    const std::size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

void drawFirstRun(Commands& commands)
{
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight()));
    {
        ScopedFont heading(fonts().heading, fonts().headingSize);
        ImGui::TextWrapped("No tune collection yet");
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Choose HVSC's C64Music folder, or any folder of SIDs, to browse its "
                       "tunes here; or let flipSID download HVSC, the High Voltage SID "
                       "Collection, which is free (hvsc.c64.org).");
    ImGui::Spacing();
    ImGui::TextWrapped("In Settings, a Songlengths.md5 on its own works too: it gives song "
                       "lengths and a list of HVSC's tunes, without the files.");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    // The first start's question again (DESIGN §8.1).
    if (ImGui::Button("Choose or download\xE2\x80\xA6")) {
        commands.openFirstStart = true;
    }
    widgets::setItemTooltip("Use a folder you have, or download HVSC");
    char label[64];
    std::snprintf(label, sizeof(label), "Open Settings\xE2\x80\xA6");
    if (ImGui::Button(label)) {
        commands.openSettings = true;
    }
    widgets::setItemTooltip("File > Settings (%s)", widgets::shortcutLabel(','));
}

// A subtune's label after an entry's name, dim, in the name's column (columnRight), cut
// with an ellipsis. The background channel spans the row (the node spans all columns):
// clipped to the column, or a long STIL name runs over the Author. Returns whether it was
// cut.
} // namespace

namespace {

// A playlist's or Liked Songs' subtune label after the name, dim; with `cover`, the cover
// icon after it (#376), with room kept for it.
bool subtuneAfterName(float x, float y, float columnRight, const std::string& label, bool cover)
{
    ImGui::TablePushBackgroundChannel();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(ImVec2(x, y), ImVec2(columnRight, y + ImGui::GetTextLineHeight()), true);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const float iconRoom = cover ? widgets::coverIconWidth() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    float end = x;
    const bool cut = widgets::cutLine(ImVec2(x, y), columnRight - iconRoom, label, {}, &end);
    ImGui::PopStyleColor();
    if (cover) {
        coverMark(end + ImGui::GetStyle().ItemInnerSpacing.x, y, columnRight, {});
    }
    draw->PopClipRect();
    ImGui::TablePopBackgroundChannel();
    return cut;
}

} // namespace

void coverMark(float x, float y, float maxX, const std::string& tip)
{
    const ImVec2 at(x, y);
    const float width = widgets::coverIconWidth();
    if (at.x + width > maxX) {
        return; // no room left in the column
    }
    widgets::drawCoverIcon(at, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    if (!tip.empty() && ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + ImGui::GetTextLineHeight())) &&
        ImGui::IsWindowHovered()) {
        widgets::setTooltip("A cover: %s", tip.c_str());
    }
}

ListOptions listOptionsButton(const LibraryView& library, bool busy)
{
    ListOptions picked;
    const float side = ImGui::GetFrameHeight();
    {
        const widgets::ScopedButtonColors colors(Color::GearBg, Color::GearBgHovered, Color::GearBgActive,
                                                 Color::GearFg);
        if (widgets::iconButton("##listOptions", widgets::Icon::Gear, ImVec2(side, side),
                                "Refresh, and what the Browser follows")) {
            ImGui::OpenPopup("##listOptionsMenu");
        }
    }
    if (ImGui::BeginPopup("##listOptionsMenu")) {
        const bool canRefresh = !busy && library.configured;
        if (ImGui::MenuItem("Refresh", nullptr, false, canRefresh)) {
            picked.refresh = true;
        }
        widgets::setItemTooltip("Look for new and changed tunes in the collection, and read "
                              "Songlengths.md5, STIL.txt and BUGlist.txt again");
        if (ImGui::MenuItem("Read Every Tune Again", nullptr, false, canRefresh)) {
            picked.reread = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Browser Follows Search", nullptr, library.browserFollowsSearch)) {
            picked.browserFollowsSearch = !library.browserFollowsSearch;
        }
        widgets::setItemTooltip("The tune selected in Search is shown in the Browser too, its folder "
                              "opened, without bringing the Browser to the front (%s does that)",
                              widgets::shortcutLabel('B'));
        if (ImGui::MenuItem("Browser Follows Playback", nullptr, library.browserFollowsPlayback)) {
            picked.browserFollowsPlayback = !library.browserFollowsPlayback;
        }
        widgets::setItemTooltip("Each tune that starts playing is shown in the Browser, its folder opened");
        ImGui::EndPopup();
    }
    return picked;
}

PlaylistEntry playlistEntry(const LibraryIndex& index, std::uint32_t tune, std::uint32_t subtune)
{
    const LibraryTune& t = index.tune(tune);
    PlaylistEntry entry;
    entry.md5 = t.md5;
    entry.subtune = subtune;
    entry.hvscPath = std::string(t.path);
    entry.file = tuneFile(index, tune);
    entry.title = tuneTitle(t);
    entry.author = std::string(t.author);
    return entry;
}

PlaylistEntry playlistEntry(const LikedSong& song, const LibraryIndex* index)
{
    PlaylistEntry entry;
    entry.md5 = song.md5;
    entry.subtune = song.subtune;
    entry.hvscPath = song.hvscPath;
    entry.file = song.file;
    entry.marker = song.marker;
    if (index != nullptr) {
        if (const auto tunes = index->findMd5(song.md5); !tunes.empty()) {
            const LibraryTune& t = index->tune(tunes.front());
            entry.title = tuneTitle(t);
            entry.author = std::string(t.author);
        }
    }
    return entry;
}

namespace {

// The tune of the index a playlist entry or a playing tune is: the copy at hvscPath, else
// any with the MD5.
const LibraryTune* tuneOf(const LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath)
{
    if (index == nullptr) {
        return nullptr;
    }
    const auto tunes = index->findMd5(md5);
    if (tunes.empty()) {
        return nullptr;
    }
    std::uint32_t found = tunes.front();
    for (const std::uint32_t tune : tunes) {
        if (index->tune(tune).path == hvscPath) {
            found = tune;
        }
    }
    return &index->tune(found);
}

std::optional<library::StilBlock> subtuneBlock(const LibraryIndex& index, const LibraryTune& t,
                                               std::uint32_t subtune)
{
    const auto entry = index.stilEntryOfAnyCopy(t);
    if (!entry) {
        return std::nullopt;
    }
    std::optional<library::StilBlock> block = entry->subtune(subtune);
    if (!block && t.songs <= 1) {
        block = entry->fileBlock();
    }
    return block;
}

// A wrapped field: one line is enough here.
std::string firstLine(std::string_view text)
{
    return std::string(text.substr(0, text.find('\n')));
}

// The Year and Size cells (#375, #389) of a playlist's or Liked Songs' row; empty for an
// entry outside the collection.
void yearAndSize(const library::LibraryTune* t)
{
    if (ImGui::TableNextColumn() && t != nullptr) {
        ImGui::TextUnformatted(yearText(t->released).c_str());
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        textRight(sizeText(t->bytes));
    }
}

} // namespace

std::string SubtuneName::full() const
{
    return artist.empty() ? title : title + " by " + artist;
}

std::string SubtuneName::brief() const
{
    return withoutBrackets(title);
}

std::string withoutBrackets(std::string_view text)
{
    std::string out;
    std::size_t depth = 0;
    for (const char c : text) {
        if (c == '[') {
            ++depth;
        } else if (c == ']' && depth > 0) {
            --depth;
        } else if (depth == 0) {
            out += c;
        }
    }
    // The spaces the brackets were between: "Overture [from X] (1:09)" is "Overture (1:09)".
    std::string tidy;
    for (const char c : out) {
        if (c != ' ' || (!tidy.empty() && tidy.back() != ' ')) {
            tidy += c;
        }
    }
    while (!tidy.empty() && tidy.back() == ' ') {
        tidy.pop_back();
    }
    // Nothing but brackets: better them than nothing.
    return tidy.empty() ? std::string(text) : tidy;
}

SubtuneName subtuneNameOf(const LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath,
                          std::uint32_t subtune, std::optional<std::uint64_t> positionMs)
{
    const LibraryTune* t = tuneOf(index, md5, hvscPath);
    if (t == nullptr) {
        return {};
    }
    const std::optional<library::StilBlock> block = subtuneBlock(*index, *t, subtune);
    if (!block) {
        return {};
    }
    if (const std::string_view name = block->first(library::StilFieldKind::Name); !name.empty()) {
        return {firstLine(name), {}};
    }
    // The covered tunes, each with the ARTIST that follows it. Their times say when each
    // plays: a medley has several, and only the one playing names the song; without a
    // position (a list) none does.
    struct Covered {
        std::string_view title;
        std::string_view artist;
    };
    std::vector<Covered> covered;
    for (const library::StilField field : *block) {
        if (field.kind == library::StilFieldKind::Title) {
            covered.push_back({field.text, {}});
        } else if (field.kind == library::StilFieldKind::Artist && !covered.empty() &&
                   covered.back().artist.empty()) {
            covered.back().artist = field.text;
        }
    }
    if (covered.empty()) {
        return {};
    }
    const auto named = [](std::string_view title, std::string_view artist) {
        return SubtuneName{firstLine(title), firstLine(artist), true};
    };
    if (!positionMs) {
        return covered.size() == 1 ? named(covered.front().title, covered.front().artist) : SubtuneName{};
    }
    SubtuneName current;
    for (const Covered& c : covered) {
        const auto time = library::stilTitleTime(c.title);
        if (!time) {
            // Untimed: it's the song's when it's the only one.
            if (covered.size() == 1) {
                current = named(c.title, c.artist);
            }
            continue;
        }
        if (*positionMs >= time->startMs && (!time->endMs || *positionMs < *time->endMs)) {
            current = named(time->title, c.artist);
        }
    }
    return current;
}

std::string subtuneName(const LibraryIndex* index, const library::Md5& md5,
                        std::string_view hvscPath, std::uint32_t subtune,
                        std::optional<std::uint64_t> positionMs)
{
    return subtuneNameOf(index, md5, hvscPath, subtune, positionMs).full();
}

std::string subtuneAuthor(const LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath,
                          std::uint32_t subtune)
{
    const LibraryTune* t = tuneOf(index, md5, hvscPath);
    if (t == nullptr || subtune == 0) {
        return {};
    }
    const std::optional<library::StilBlock> block = subtuneBlock(*index, *t, subtune);
    return block ? firstLine(block->first(library::StilFieldKind::Author)) : std::string();
}

std::string authorOf(const LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath,
                     std::uint32_t subtune, std::string_view tuneAuthor)
{
    std::string author = subtuneAuthor(index, md5, hvscPath, subtune);
    return author.empty() ? std::string(tuneAuthor) : author;
}

SubtuneLabel subtuneLabelOf(const LibraryIndex* index, const library::Md5& md5, std::string_view hvscPath,
                            std::uint32_t subtune)
{
    const SubtuneName name = subtuneNameOf(index, md5, hvscPath, subtune);
    SubtuneLabel label;
    label.text = "#" + std::to_string(subtune);
    if (!name.empty()) {
        label.text += " " + name.brief();
        label.full = "#" + std::to_string(subtune) + " " + name.full();
    } else {
        label.full = label.text;
    }
    if (!name.artist.empty()) {
        label.by = "by " + name.artist;
    }
    label.cover = name.cover;
    return label;
}

std::string SubtuneLabel::line() const
{
    return by.empty() ? text : text + " " + by;
}

std::string SubtuneLabel::tip(bool cut) const
{
    return cut || full != line() ? full : std::string();
}

std::string subtuneLabel(const LibraryIndex* index, const library::Md5& md5,
                         std::string_view hvscPath, std::uint32_t subtune)
{
    return subtuneLabelOf(index, md5, hvscPath, subtune).line();
}

std::vector<PlaylistEntry> allSubtunes(const PlaylistEntry& tune, std::uint32_t songs)
{
    std::vector<PlaylistEntry> entries;
    for (std::uint32_t s = 1; s <= std::max<std::uint32_t>(songs, 1); ++s) {
        PlaylistEntry entry = tune;
        entry.subtune = s;
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::uint32_t justSongsShorterMs(const LibraryView& library)
{
    return library.playModes.allSubtunes && library.playModes.justSongs ? library.skipShorterMs : 0;
}

std::vector<bool> passedOverSubtunes(const LibraryView& library, const LibraryTune& tune)
{
    const std::uint32_t shorterMs = justSongsShorterMs(library);
    if (shorterMs == 0 || tune.songs < 2) {
        return {};
    }
    std::vector<bool> skipped = skippedSubtunes(
        tune.songs, shorterMs, [&](std::uint32_t s) { return library.lengthMs(tune, s); });
    if (std::ranges::none_of(skipped, [](bool b) { return b; })) {
        skipped.clear();
    }
    return skipped;
}

void pushPassedOver()
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
}

void popPassedOver()
{
    ImGui::PopStyleColor();
}

std::string passedOverTip(const LibraryView& library)
{
    return "Just songs passes over it: shorter than " + formatSongLength(justSongsShorterMs(library));
}

std::vector<PlaylistEntry> songSubtunes(const LibraryView& library, const PlaylistEntry& tune, std::uint32_t songs)
{
    songs = std::max<std::uint32_t>(songs, 1);
    const LibraryTune* found = nullptr;
    if (library.index && library.skipShorterMs != 0 && songs > 1) {
        for (const std::uint32_t t : library.index->findMd5(tune.md5)) {
            found = &library.index->tune(t);
            break;
        }
    }
    if (found == nullptr) {
        return allSubtunes(tune, songs);
    }
    const std::vector<bool> skipped = skippedSubtunes(
        songs, library.skipShorterMs, [&](std::uint32_t s) { return library.lengthMs(*found, s); });
    std::vector<PlaylistEntry> entries;
    for (std::uint32_t s = 1; s <= songs; ++s) {
        if (!skipped[s - 1]) {
            PlaylistEntry entry = tune;
            entry.subtune = s;
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

std::string skipHint(const LibraryView& library)
{
    return library.skipShorterMs == 0 ? std::string() : formatSongLength(library.skipShorterMs) + " and longer";
}

std::string playlistName(const PlaylistItem& item)
{
    if (item.liked()) {
        return "Liked Songs";
    }
    return item.playlist == nullptr || item.playlist->name.empty() ? std::string("Playlist")
                                                                     : item.playlist->name;
}

DraggedRows& draggedRows()
{
    static DraggedRows dragged;
    return dragged;
}

std::vector<PlaylistEntry>& draggedTunes()
{
    static std::vector<PlaylistEntry> dragged;
    return dragged;
}

void dragTunes(const std::function<std::vector<PlaylistEntry>()>& entries, const char* label)
{
    if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        return;
    }
    // The payload says only that tunes are coming; they're made once, when the drag starts.
    if (ImGui::GetDragDropPayload() == nullptr ||
        !ImGui::GetDragDropPayload()->IsDataType(dragPayload)) {
        draggedTunes() = entries();
    }
    const char marker = 1;
    ImGui::SetDragDropPayload(dragPayload, &marker, sizeof(marker), ImGuiCond_Once);
    ImGui::TextUnformatted(label);
    widgets::textDim(draggedTunes().size() == 1
                         ? std::string("Drop it on the playlist")
                         : grouped(draggedTunes().size()) + " tunes: drop them on the playlist");
    ImGui::EndDragDropSource();
}

void acceptPlaylistDrop(const std::string& id, const LibraryView& library, Commands& commands)
{
    const LibraryIndex* index = library.index.get();
    if (ImGui::AcceptDragDropPayload(dragPayload) != nullptr) {
        PlaylistAdd add{{}, std::nullopt, false, id};
        for (PlaylistEntry& entry : draggedTunes()) {
            if (entry.subtune != 0) {
                add.entries.push_back(std::move(entry));
                continue;
            }
            std::uint32_t songs = 1;
            if (index != nullptr) {
                if (const auto tunes = index->findMd5(entry.md5); !tunes.empty()) {
                    songs = std::max<std::uint32_t>(index->tune(tunes.front()).songs, 1);
                }
            }
            for (PlaylistEntry& one : songSubtunes(library, entry, songs)) {
                add.entries.push_back(std::move(one));
            }
        }
        commands.addToPlaylist = std::move(add);
    }
    if (ImGui::AcceptDragDropPayload(rowsPayload) != nullptr && draggedRows().playlist != id) {
        commands.transferEntries = Commands::PlaylistTransfer{draggedRows().playlist, draggedRows().rows, id,
                                                              ImGui::GetIO().KeyShift};
    }
}

std::optional<PlaylistAdd> addToPlaylistsMenu(const LibraryView& library,
                                              const std::function<std::vector<PlaylistEntry>()>& entries,
                                              std::string_view except, const char* label)
{
    std::optional<PlaylistAdd> picked;
    if (!ImGui::BeginMenu(label)) {
        return picked;
    }
    bool any = false;
    // Liked Songs first (adding there likes them): the one way to like a folder's tunes.
    const auto item = [&](const PlaylistItem& playlist) {
        if (playlist.id == except) {
            return;
        }
        any = true;
        ImGui::PushID(playlist.id.c_str());
        if (ImGui::MenuItem(playlistName(playlist).c_str())) {
            picked = PlaylistAdd{entries(), std::nullopt, false, playlist.id};
        }
        ImGui::PopID();
    };
    for (const PlaylistItem& playlist : library.playlists) {
        if (playlist.liked()) {
            item(playlist);
        }
    }
    for (const PlaylistItem& playlist : library.playlists) {
        if (!playlist.liked()) {
            item(playlist);
        }
    }
    if (any) {
        ImGui::Separator();
    }
    if (ImGui::MenuItem("New Playlist")) {
        picked = PlaylistAdd{entries(), std::nullopt, false, {}, true};
    }
    ImGui::EndMenu();
    return picked;
}

std::uint16_t headerChipOf(const LibraryView& library, const library::Md5& md5)
{
    if (library.index) {
        for (const std::uint32_t t : library.index->findMd5(md5)) {
            return headerChip(library.index->tune(t));
        }
    }
    return 0;
}

std::uint16_t entryBaseChipOf(const LibraryView& library, const library::Md5& md5)
{
    return entryBaseChip(headerChipOf(library, md5),
                         library.tuneOverrides ? library.tuneOverrides->find(md5) : nullptr);
}

unsigned sidCountOf(const LibraryView& library, const library::Md5& md5)
{
    if (library.index) {
        for (const std::uint32_t t : library.index->findMd5(md5)) {
            return std::clamp<unsigned>(library.index->tune(t).sidCount, 1, 3);
        }
    }
    return 1;
}

namespace {

// One SID of the collection as a menu item: its name, and what it is and where, dim.
bool namedSidItem(const NamedSid& sid, bool selected)
{
    const std::string what = std::to_string(sid.chip) + ", " + sid.place;
    ImGui::PushID(sid.id.c_str());
    const bool picked = ImGui::MenuItem(sid.label.c_str(), what.c_str(), selected);
    if (!sid.notes.empty()) {
        widgets::setItemTooltip("%s", sid.notes.c_str());
    }
    ImGui::PopID();
    return picked;
}

} // namespace

std::optional<std::vector<std::string>> sidChoiceMenu(const LibraryView& library,
                                                      std::span<const std::string> current, unsigned chips)
{
    std::optional<std::vector<std::string>> picked;
    if (library.namedSids.empty()) {
        return picked;
    }
    if (!ImGui::BeginMenu("SID")) {
        widgets::setItemTooltip("The SID chip it plays on: one of your named SIDs on the HardSID devices");
        return picked;
    }
    chips = std::clamp(chips, 1u, 3u);
    if (ImGui::MenuItem("Automatic", nullptr, current.empty()) && !current.empty()) {
        picked = std::vector<std::string>{};
    }
    widgets::setItemTooltip("By the defaults for its kind of tune, or the first SIDs of its model");
    ImGui::Separator();
    const auto at = [&](std::size_t chip) { return chip < current.size() ? current[chip] : std::string(); };
    const auto unitOf = [&](const std::string& id) {
        const auto sid = std::ranges::find(library.namedSids, id, &NamedSid::id);
        return sid != library.namedSids.end() ? sid->unitId : std::string();
    };
    if (chips == 1) {
        for (const NamedSid& sid : library.namedSids) {
            if (namedSidItem(sid, at(0) == sid.id) && at(0) != sid.id) {
                picked = std::vector<std::string>{sid.id};
            }
        }
    } else {
        // One menu per SID of the tune; the first one picks the unit.
        const std::string unit = unitOf(at(0));
        for (unsigned chip = 0; chip < chips; ++chip) {
            const std::string label = "SID " + std::to_string(chip + 1);
            if (!ImGui::BeginMenu(label.c_str(), chip == 0 || !at(0).empty())) {
                continue;
            }
            for (const NamedSid& sid : library.namedSids) {
                if (chip != 0 && (sid.unitId != unit || sid.unitId.empty())) {
                    continue;
                }
                if (namedSidItem(sid, at(chip) == sid.id) && at(chip) != sid.id) {
                    std::vector<std::string> next(current.begin(), current.end());
                    next.resize(std::max<std::size_t>(next.size(), chip + 1));
                    next[chip] = sid.id;
                    if (chip == 0) {
                        // The others go with a unit change: they would be on another clock.
                        for (std::size_t other = 1; other < next.size(); ++other) {
                            if (!next[other].empty() && unitOf(next[other]) != sid.unitId) {
                                next[other].clear();
                            }
                        }
                    }
                    while (!next.empty() && next.back().empty()) {
                        next.pop_back();
                    }
                    picked = std::move(next);
                }
            }
            ImGui::EndMenu();
        }
    }
    ImGui::EndMenu();
    return picked;
}

std::optional<SoundPick> soundMenus(const LibraryView& library, std::uint16_t chip, std::string_view profile,
                                    std::uint16_t baseChip)
{
    std::optional<SoundPick> pick;
    if (ImGui::BeginMenu("Chip")) {
        if (ImGui::MenuItem("As the Tune Says", nullptr, chip == 0) && chip != 0) {
            pick = SoundPick{std::uint16_t{0}, std::nullopt};
        }
        for (const std::uint16_t model : {std::uint16_t{6581}, std::uint16_t{8580}}) {
            // The chip it plays as anyway is no override.
            const bool same = model == baseChip && chip != model;
            if (ImGui::MenuItem(std::string(chipOverrideName(model)).c_str(), nullptr, chip == model, !same) &&
                chip != model) {
                pick = SoundPick{model, std::string()};
            }
            if (same) {
                widgets::setItemTooltip("It plays as a %s already", std::string(chipOverrideName(model)).c_str());
            }
        }
        ImGui::EndMenu();
    }
    widgets::setItemTooltip("Plays it as a tune for that chip: with your default profile for it");
    if (ImGui::BeginMenu("Profile", library.profiles != nullptr)) {
        if (ImGui::MenuItem("None", nullptr, profile.empty()) && !profile.empty()) {
            pick = SoundPick{std::nullopt, std::string()};
        }
        ImGui::Separator();
        for (const Profile& p : library.profiles->profiles()) {
            ImGui::PushID(p.id.c_str());
            if (ImGui::MenuItem(p.name.c_str(), std::string(chipName(p.model)).c_str(), profile == p.id) &&
                profile != p.id) {
                pick = SoundPick{std::uint16_t{0}, p.id};
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    return pick;
}

std::optional<std::uint32_t> playingPositionMs(const PlayerSnapshot* player, const library::Md5& md5,
                                               std::uint32_t subtune)
{
    if (player == nullptr || !player->tune || !marksPlaying(*player) || !player->tuneHeard ||
        subtune == 0 || player->subtune != subtune || player->tune->md5 != md5.hex()) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(player->positionMs, 1, maxEntryLengthMs));
}

namespace {

// The subtunes a tune's lengths everywhere are about: each of a whole tune's, or the one.
std::pair<std::uint32_t, std::uint32_t> lengthSubtunes(const TuneRef& tune)
{
    return tune.songs > 1 ? std::pair<std::uint32_t, std::uint32_t>{1, tune.songs}
                          : std::pair<std::uint32_t, std::uint32_t>{tune.subtune, tune.subtune};
}

// What a subtune plays for now, the user's first: where a typed length starts.
std::optional<std::uint32_t> lengthInUse(const LibraryView& library, const TuneRef& tune, std::uint32_t subtune)
{
    if (const auto ms = library.userLengths->lengthMs(tune.md5, subtune)) {
        return ms;
    }
    if (library.index) {
        for (const std::uint32_t t : library.index->findMd5(tune.md5)) {
            return library.index->lengthMs(library.index->tune(t), subtune);
        }
    }
    return std::nullopt;
}

// One subtune's length everywhere: from the player, typed, and for a whole tune's list
// (reset) the way back, since its Reset Override menu takes all of them.
void lengthEverywhereItems(const LibraryView& library, const PlayerSnapshot* player, const TuneRef& tune,
                           std::uint32_t subtune, bool reset, TuneChanges& changes)
{
    const auto position = playingPositionMs(player, tune.md5, subtune);
    if (ImGui::MenuItem("Set to Current Position", position ? formatSongLength(*position).c_str() : nullptr,
                        false, position.has_value())) {
        changes.lengths.push_back(TuneLength{tune.md5, tune.hvscPath, subtune, position});
    }
    if (!position) {
        widgets::setItemTooltip("While this subtune plays or is paused");
    }
    if (ImGui::MenuItem("Enter\xE2\x80\xA6")) {
        // The position while it plays, else what it plays now.
        const auto start = position ? position : lengthInUse(library, tune, subtune);
        changes.askLength =
            TuneLength{tune.md5, tune.hvscPath, subtune, start.value_or(library.defaultSongLengthMs)};
    }
    if (reset) {
        ImGui::Separator();
        if (ImGui::MenuItem("Reset", nullptr, false, library.userLengths->lengthMs(tune.md5, subtune).has_value())) {
            changes.lengths.push_back(TuneLength{tune.md5, {}, subtune, std::nullopt});
        }
    }
}

void resetLengths(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes)
{
    for (const TuneRef& tune : tunes) {
        const auto [first, last] = lengthSubtunes(tune);
        for (std::uint32_t s = first; library.userLengths && s != 0 && s <= last; ++s) {
            if (library.userLengths->lengthMs(tune.md5, s)) {
                changes.lengths.push_back(TuneLength{tune.md5, {}, s, std::nullopt});
            }
        }
    }
}

} // namespace

void overrideEverywhereMenu(const LibraryView& library, const PlayerSnapshot* player,
                            std::span<const TuneRef> tunes, TuneChanges& changes)
{
    if (!ImGui::BeginMenu("Override Everywhere", !tunes.empty() && library.tuneOverrides != nullptr)) {
        return;
    }
    // One tune: what it has. Several: nothing ticked, and a pick is all of theirs.
    const TuneOverride* now = tunes.size() == 1 ? library.tuneOverrides->find(tunes.front().md5) : nullptr;
    if (const auto pick = soundMenus(library, now != nullptr ? now->chip : std::uint16_t{0},
                                     now != nullptr ? std::string_view(now->profile) : std::string_view(),
                                     tunes.size() == 1 ? headerChipOf(library, tunes.front().md5) : std::uint16_t{0})) {
        for (const TuneRef& tune : tunes) {
            changes.sounds.push_back(TuneSound{tune.md5, tune.hvscPath, pick->chip, pick->profile});
        }
    }
    // The SID (#315): a whole tune's (Browser, Search) for all of it, a subtune's or a
    // playlist entry's for that subtune.
    {
        const TuneRef* one = tunes.size() == 1 ? &tunes.front() : nullptr;
        const std::uint32_t subtune = one != nullptr && one->songs == 0 ? one->subtune : 0;
        const std::vector<std::string>* chosen = nullptr;
        if (now != nullptr) {
            chosen = subtune != 0 ? now->sidsFor(subtune) : (now->sids.empty() ? nullptr : &now->sids);
        }
        const unsigned chips = one != nullptr ? sidCountOf(library, one->md5) : 1;
        if (auto pick = sidChoiceMenu(library, chosen != nullptr ? std::span<const std::string>(*chosen)
                                                                 : std::span<const std::string>(),
                                      chips)) {
            for (const TuneRef& tune : tunes) {
                changes.sids.push_back(TuneSids{tune.md5, tune.hvscPath, tune.songs == 0 ? tune.subtune : 0, *pick});
            }
        }
    }
    // One song's length: a whole tune lists its subtunes.
    const bool one = tunes.size() == 1 && tunes.front().subtune != 0 && library.userLengths != nullptr;
    const bool list = one && tunes.front().songs > 1;
    char label[48] = "Length";
    if (one && !list) {
        std::snprintf(label, sizeof(label), "Length of Subtune %u", tunes.front().subtune);
    }
    if (ImGui::BeginMenu(label, one)) {
        const TuneRef& tune = tunes.front();
        if (!list) {
            lengthEverywhereItems(library, player, tune, tune.subtune, false, changes);
        }
        for (std::uint32_t s = 1; list && s <= tune.songs; ++s) {
            // As the Length column shows it: the user's with its mark.
            const bool users = library.userLengths->lengthMs(tune.md5, s).has_value();
            const auto ms = lengthInUse(library, tune, s);
            const bool plays = playingPositionMs(player, tune.md5, s).has_value();
            const SubtuneLabel name = subtuneLabelOf(library.index.get(), tune.md5, tune.hvscPath, s);
            const std::string rest = "   " + (ms ? formatSongLength(*ms) : std::string()) + (users ? "*" : "") +
                                     (plays ? "  (current)" : "");
            if (widgets::beginMenuWithDim(name.text, name.by, rest, std::to_string(s))) {
                lengthEverywhereItems(library, player, tune, s, true, changes);
                ImGui::EndMenu();
            }
        }
        ImGui::EndMenu();
    }
    ImGui::EndMenu();
}

EverywhereCounts everywhereCounts(const LibraryView& library, std::span<const TuneRef> tunes)
{
    EverywhereCounts counts;
    for (const TuneRef& tune : tunes) {
        if (const TuneOverride* now = library.tuneOverrides ? library.tuneOverrides->find(tune.md5) : nullptr) {
            counts.chips += now->chip != 0 ? 1 : 0;
            counts.profiles += !now->profile.empty() ? 1 : 0;
            counts.sids += !now->sids.empty() || !now->subtuneSids.empty() ? 1 : 0;
        }
        const auto [first, last] = lengthSubtunes(tune);
        for (std::uint32_t s = first; library.userLengths && s != 0 && s <= last; ++s) {
            counts.lengths += library.userLengths->lengthMs(tune.md5, s) ? 1 : 0;
        }
    }
    return counts;
}

namespace {

// The SIDs chosen for the tunes everywhere (#315), the whole tune's and each subtune's.
void resetSids(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes)
{
    for (const TuneRef& tune : tunes) {
        const TuneOverride* now = library.tuneOverrides ? library.tuneOverrides->find(tune.md5) : nullptr;
        if (now != nullptr && (!now->sids.empty() || !now->subtuneSids.empty())) {
            changes.sids.push_back(TuneSids{tune.md5, {}, 0, {}, true});
        }
    }
}

} // namespace

void resetEverywhereItems(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes)
{
    const EverywhereCounts counts = everywhereCounts(library, tunes);
    const auto reset = [&](bool chip) {
        for (const TuneRef& tune : tunes) {
            changes.sounds.push_back(TuneSound{tune.md5, {}, chip ? std::optional<std::uint16_t>(0) : std::nullopt,
                                               chip ? std::nullopt : std::optional<std::string>(std::string())});
        }
    };
    const auto tunesText = [&](std::size_t count, const char* one, const char* more) {
        return tunes.size() == 1 ? std::string() : std::to_string(count) + (count == 1 ? one : more);
    };
    // A whole tune may have several: then the count says so.
    const bool lengths = counts.lengths > 1 && tunes.size() == 1;
    if (counts.lengths != 0 &&
        ImGui::MenuItem(lengths ? "Lengths Everywhere" : "Length Everywhere",
                        lengths ? (std::to_string(counts.lengths) + " subtunes").c_str()
                                : tunesText(counts.lengths, " song", " songs").c_str())) {
        resetLengths(library, tunes, changes);
    }
    if (counts.chips != 0 && ImGui::MenuItem("Chip Everywhere", tunesText(counts.chips, " tune", " tunes").c_str())) {
        reset(true);
    }
    if (counts.profiles != 0 &&
        ImGui::MenuItem("Profile Everywhere", tunesText(counts.profiles, " tune", " tunes").c_str())) {
        reset(false);
    }
    if (counts.sids != 0 && ImGui::MenuItem("SID Everywhere", tunesText(counts.sids, " tune", " tunes").c_str())) {
        resetSids(library, tunes, changes);
    }
}

void resetEverywhere(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes)
{
    for (const TuneRef& tune : tunes) {
        if (library.tuneOverrides && library.tuneOverrides->find(tune.md5) != nullptr) {
            changes.sounds.push_back(TuneSound{tune.md5, {}, std::uint16_t{0}, std::string()});
        }
    }
    resetSids(library, tunes, changes);
    resetLengths(library, tunes, changes);
}

void resetEverywhereMenu(const LibraryView& library, std::span<const TuneRef> tunes, TuneChanges& changes)
{
    const EverywhereCounts counts = everywhereCounts(library, tunes);
    if (ImGui::BeginMenu("Reset Override", counts.kinds() != 0)) {
        resetEverywhereItems(library, tunes, changes);
        if (counts.kinds() > 1) {
            ImGui::Separator();
            if (ImGui::MenuItem("All")) {
                resetEverywhere(library, tunes, changes);
            }
        }
        ImGui::EndMenu();
    }
}

void showMenu(const LibraryView& library, const library::Md5& md5, std::string_view hvscPath,
              ShowRequests& show)
{
    const LibraryIndex* index = library.index.get();
    const auto tunes = index != nullptr ? index->findMd5(md5) : std::span<const std::uint32_t>();
    if (!ImGui::BeginMenu("Show", !tunes.empty())) {
        if (tunes.empty()) {
            widgets::setItemTooltip("It isn't in the collection");
        }
        return;
    }
    if (tunes.size() == 1) {
        if (ImGui::MenuItem("In Browser", widgets::shortcutLabel('B'))) {
            show.inBrowser = tunes.front();
        }
    } else if (ImGui::BeginMenu("In Browser")) {
        for (const std::uint32_t t : tunes) {
            if (ImGui::MenuItem(std::string(index->tune(t).path).c_str())) {
                show.inBrowser = t;
            }
        }
        ImGui::EndMenu();
    }
    // The row's own copy, else HVSC's.
    std::uint32_t own = tunes.front();
    for (const std::uint32_t t : tunes) {
        if (index->tune(t).path == hvscPath) {
            own = t;
        }
    }
    const LibraryTune& tune = index->tune(own);
    if (ImGui::MenuItem("All by Author", std::string(tune.author).c_str(), false, !tune.author.empty())) {
        show.author = std::string(tune.author);
    }
    std::string_view folder = index->folders()[tune.folder].path;
    if (folder.ends_with('/')) {
        folder.remove_suffix(1);
    }
    if (ImGui::MenuItem("All in Same Folder", nullptr, false, !folder.empty())) {
        show.folder = std::string(folder);
    }
    ImGui::EndMenu();
}

void exportPlaylistMenu(std::string_view id, bool enabled, Commands& commands)
{
    if (!ImGui::BeginMenu("Export Playlist", enabled)) {
        return;
    }
    if (ImGui::MenuItem("With Collection Paths\xE2\x80\xA6")) {
        commands.exportPlaylist = Commands::ExportPlaylist{std::string(id), false};
    }
    widgets::setItemTooltip("An .m3u file with paths like MUSICIANS/H/Hubbard_Rob/Delta.sid:\n"
                          "for Phosphor, for another computer with HVSC, and for any player\n"
                          "when the file is saved in the collection's folder");
    if (ImGui::MenuItem("With Full Paths\xE2\x80\xA6")) {
        commands.exportPlaylist = Commands::ExportPlaylist{std::string(id), true};
    }
    widgets::setItemTooltip("An .m3u file with each tune's whole path:\n"
                          "for any player on this computer");
    ImGui::Separator();
    if (ImGui::MenuItem("As flipSID Playlist (.json)\xE2\x80\xA6")) {
        commands.exportPlaylist = Commands::ExportPlaylist{std::string(id), false, true};
    }
    widgets::setItemTooltip("flipSID's own file, with everything the playlist has (lengths, chips,\n"
                          "profiles): for another flipSID, which imports it as it is");
    ImGui::EndMenu();
}

void playlistMenuItems(const LibraryView& library, const PlaylistItem& item, Commands& commands)
{
    const std::size_t size = item.playlist ? item.playlist->entries.size() : 0;
    if (size > 0) {
        if (auto add = addToPlaylistsMenu(library, [&] { return item.playlist->entries; }, item.id)) {
            commands.addToPlaylist = std::move(add);
        }
    }
    exportPlaylistMenu(item.id, size > 0, commands);
    if (item.liked()) {
        return;
    }
    const std::vector<std::size_t> duplicates = item.playlist ? duplicateRows(*item.playlist) : std::vector<std::size_t>{};
    char label[48];
    if (duplicates.empty()) {
        std::snprintf(label, sizeof(label), "Remove Duplicates");
    } else {
        std::snprintf(label, sizeof(label), "Remove %zu Duplicate%s", duplicates.size(), duplicates.size() == 1 ? "" : "s");
    }
    if (ImGui::MenuItem(label, nullptr, false, !duplicates.empty())) {
        commands.removeFromPlaylist = Commands::PlaylistRows{item.id, duplicates};
    }
    widgets::setItemTooltip("Takes out the entries for a song that's in the playlist already, the first "
                          "of each staying");
}

std::optional<std::uint32_t> libraryMarkerColor(const LibraryView& library, const library::Md5& md5,
                                                std::uint32_t subtune)
{
    return library.tuneMarkers ? widgets::markerColor(library.tuneMarkers->find(md5, subtune)) : std::nullopt;
}

std::optional<TuneMarkerRequest> tuneMarkerMenu(const LibraryView& library, const LibraryTune& tune)
{
    const std::string current = library.tuneMarkers ? library.tuneMarkers->find(tune.md5) : std::string();
    if (const auto marker = widgets::markerMenu(current, !current.empty())) {
        return TuneMarkerRequest{{TuneMarkerRequest::Tune{tune.md5, 0, std::string(tune.path)}}, *marker};
    }
    return std::nullopt;
}

std::optional<PlaylistAdd> addToPlaylistMenu(const LibraryView& library, std::uint32_t tune)
{
    std::optional<PlaylistAdd> picked;
    const LibraryIndex& index = *library.index;
    const LibraryTune& t = index.tune(tune);
    if (t.songs <= 1) {
        if (ImGui::MenuItem("Add to Active Playlist")) {
            picked = PlaylistAdd{{playlistEntry(index, tune, 1)}, std::nullopt};
        }
        if (auto add = addToPlaylistsMenu(
                library, [&] { return std::vector<PlaylistEntry>{playlistEntry(index, tune, 1)}; })) {
            picked = std::move(add);
        }
        return picked;
    }
    const PlaylistEntry whole = playlistEntry(index, tune, 0);
    // Without its sound effects and jingles first, when it has any: what's wanted most.
    const std::vector<PlaylistEntry> songs = songSubtunes(library, whole, t.songs);
    const bool some = songs.size() < t.songs;
    const std::string hint = skipHint(library);
    char label[64];
    if (some) {
        std::snprintf(label, sizeof(label), "Add %zu Subtune%s to Active Playlist", songs.size(),
                      songs.size() == 1 ? "" : "s");
        if (ImGui::MenuItem(label, hint.c_str())) {
            picked = PlaylistAdd{songs, std::nullopt};
        }
    }
    std::snprintf(label, sizeof(label), "Add All %u Subtunes to Active Playlist", t.songs);
    if (ImGui::MenuItem(label)) {
        picked = PlaylistAdd{allSubtunes(whole, t.songs), std::nullopt};
    }
    std::snprintf(label, sizeof(label), "Add Start Subtune (#%u) to Active Playlist", t.startSong);
    if (ImGui::MenuItem(label)) {
        picked = PlaylistAdd{{playlistEntry(index, tune, t.startSong)}, std::nullopt};
    }
    if (ImGui::BeginMenu("Add Subtune to Active Playlist")) {
        for (std::uint32_t s = 1; s <= t.songs; ++s) {
            const SubtuneLabel name = subtuneLabelOf(&index, t.md5, t.path, s);
            std::string length;
            if (const auto ms = library.lengthMs(t, s)) {
                const bool users = library.userLengths && library.userLengths->lengthMs(t.md5, s);
                length = formatSongLength(*ms) + (users ? "*" : "");
            }
            ImGui::PushID(static_cast<int>(s));
            if (widgets::menuItemWithDim(name.text, name.by, s == t.startSong ? "  (start)" : "", length.c_str())) {
                picked = PlaylistAdd{{playlistEntry(index, tune, s)}, std::nullopt};
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    if (some) {
        std::snprintf(label, sizeof(label), "Add %zu Subtune%s to", songs.size(), songs.size() == 1 ? "" : "s");
        if (auto add = addToPlaylistsMenu(library, [&] { return songs; }, {}, label)) {
            picked = std::move(add);
        }
        widgets::setItemTooltip("%s", hint.c_str());
    }
    std::snprintf(label, sizeof(label), "Add All %u Subtunes to", t.songs);
    if (auto add = addToPlaylistsMenu(library, [&] { return allSubtunes(whole, t.songs); }, {}, label)) {
        picked = std::move(add);
    }
    return picked;
}

std::optional<TrashFile> trashableTune(const LibraryIndex& index, std::uint32_t tune)
{
    const LibraryTune& t = index.tune(tune);
    if (t.category != library::Category::Other) {
        return std::nullopt;
    }
    std::string file = utf8(index.filePath(t));
    if (file.empty()) {
        return std::nullopt;
    }
    return TrashFile{std::move(file), tuneTitle(t)};
}

void trashMenuItem(const char* label, std::vector<TrashFile> files, std::vector<TrashFile>& askTrash,
                   std::vector<std::string>& trashFiles)
{
    const std::string text = std::string(label) + "\xE2\x80\xA6";
    const bool any = !files.empty();
    if (ImGui::MenuItem(text.c_str(), nullptr, false, any)) {
        if (ImGui::GetIO().KeyShift) {
            for (TrashFile& f : files) {
                trashFiles.push_back(std::move(f.file));
            }
        } else {
            askTrash = std::move(files);
        }
    }
    if (!any) {
        widgets::setItemTooltip("Only your own tunes, outside HVSC's MUSICIANS, GAMES and DEMOS, "
                              "can be moved to the %s here", trashName);
    } else {
        widgets::setItemTooltip("Deletes the file from the disk, into the %s, after asking. "
                              "Shift-click: without asking", trashName);
    }
}

std::optional<LikeRequest> likeMenu(const LikedSongs* liked, const LibraryView& library,
                                    const LibraryTune& tune, std::string_view file,
                                    std::optional<PlaylistAdd>& all)
{
    std::optional<LikeRequest> picked;
    if (liked == nullptr) {
        return picked;
    }
    const auto request = [&](std::uint32_t subtune, bool like) {
        picked = LikeRequest{tune.md5, subtune, like, std::string(file)};
    };
    if (tune.songs <= 1) {
        const bool on = liked->contains(tune.md5, 1);
        if (ImGui::MenuItem(on ? "Remove from Liked Songs" : "Like")) {
            request(1, !on);
        }
        return picked;
    }
    if (ImGui::BeginMenu("Like")) {
        PlaylistEntry whole;
        whole.md5 = tune.md5;
        whole.hvscPath = std::string(tune.path);
        whole.file = std::string(file);
        const auto likeItem = [&](const char* label, std::vector<PlaylistEntry> entries, const char* hint) {
            const bool someNot = std::ranges::any_of(
                entries, [&](const PlaylistEntry& e) { return !liked->contains(e.md5, e.subtune); });
            if (ImGui::MenuItem(label, hint, false, someNot)) {
                all = PlaylistAdd{std::move(entries), std::nullopt, false, std::string(likedPlaylistId)};
            }
        };
        // Without its sound effects and jingles first, as the Add menus have it.
        std::vector<PlaylistEntry> songs = songSubtunes(library, whole, tune.songs);
        char label[64];
        if (songs.size() < tune.songs) {
            const std::string hint = skipHint(library);
            std::snprintf(label, sizeof(label), "Like %zu Subtune%s", songs.size(), songs.size() == 1 ? "" : "s");
            likeItem(label, std::move(songs), hint.c_str());
        }
        std::snprintf(label, sizeof(label), "Like All %u Subtunes", tune.songs);
        likeItem(label, allSubtunes(whole, tune.songs), nullptr);
        ImGui::Separator();
        picked = likeSubtuneItems(*liked, library, tune, file);
        ImGui::EndMenu();
    }
    return picked;
}

std::optional<LikeRequest> likeSubtuneItems(const LikedSongs& liked, const LibraryView& library,
                                            const LibraryTune& tune, std::string_view file)
{
    std::optional<LikeRequest> picked;
    const LibraryIndex& index = *library.index;
    const std::vector<bool> passedOver = passedOverSubtunes(library, tune);
    for (std::uint32_t s = 1; s <= tune.songs; ++s) {
        const bool dim = s <= passedOver.size() && passedOver[s - 1];
        // As the Add Subtune menus have it: the number and STIL's name for it.
        const SubtuneLabel label = subtuneLabelOf(&index, tune.md5, tune.path, s);
        std::string length;
        if (const auto ms = index.lengthMs(tune, s)) {
            length = formatSongLength(*ms);
        }
        const bool on = liked.contains(tune.md5, s);
        if (dim) {
            pushPassedOver();
        }
        ImGui::PushID(static_cast<int>(s));
        if (widgets::menuItemWithDim(label.text, label.by, s == tune.startSong ? "  (start)" : "", length.c_str(),
                                     on)) {
            picked = LikeRequest{tune.md5, s, !on, std::string(file)};
        }
        ImGui::PopID();
        if (dim) {
            popPassedOver();
        }
    }
    return picked;
}

void BrowserPanel::setFilterText(std::string_view text)
{
    const std::size_t size = std::min(text.size(), filterText_.size() - 1);
    std::copy_n(text.begin(), size, filterText_.begin());
    filterText_[size] = '\0';
}

const TuneRowText& BrowserPanel::rowText(std::uint32_t tune)
{
    if (rowTexts_.size() >= maxCachedRows) {
        rowTexts_.clear();
    }
    auto [it, added] = rowTexts_.try_emplace(tune);
    if (added) {
        const LibraryIndex& index = *tree_.index();
        it->second = tuneRowText(index, index.tune(tune));
    }
    return it->second;
}

void BrowserPanel::syncSelection(const SelectionModel& selection)
{
    if (selection.generation() == selectionGeneration_) {
        return;
    }
    selectionGeneration_ = selection.generation();
    cursor_.reset();
    const auto& index = tree_.index();
    const auto& selected = selection.selected();
    if (index == nullptr || !selected) {
        return;
    }
    if (selected->likedSongs) {
        cursor_ = BrowserRow{BrowserRow::Kind::LikedFolder, 1, 0};
    } else if (selected->isFolder()) {
        if (const auto folder = index->findFolder(selected->path); folder && *folder != 0) {
            cursor_ = BrowserRow{BrowserRow::Kind::Folder, 0, *folder};
        }
    } else if (const auto tune = findSelectedTune(*index, *selected)) {
        cursor_ = BrowserRow{BrowserRow::Kind::Tune, 0, *tune};
        if (library_ != nullptr && library_->browserFollowsSearch &&
            selection.source() == SelectionModel::Source::Search) {
            follow(*tune);
        }
    }
}

// The song heard now, playing from somewhere else (a playlist, Liked Songs; the Browser's
// own rows get the playing colour): the play mark in the text's colour, or its marker's,
// so a tune the Browser follows (#407) shows which of its subtunes plays without looking
// as if it played from here (user request 2026-11-12).
namespace {
void drawHeardElsewhereMark(float left, float width, float y, std::optional<ImU32> markerColor)
{
    widgets::drawPlayMark(left, width, y, markerColor.value_or(ImGui::GetColorU32(ImGuiCol_Text)));
}
} // namespace

void BrowserPanel::follow(std::uint32_t tune)
{
    const LibraryIndex* index = tree_.index().get();
    if (index == nullptr || tune >= index->size()) {
        return;
    }
    // The user's filter stays: a tune it hides isn't followed.
    if (tree_.filtering() && !tree_.filter()->contains(tune)) {
        return;
    }
    for (auto it = followOpened_.rbegin(); it != followOpened_.rend(); ++it) {
        tree_.setOpen(*it, false);
    }
    followOpened_.clear();
    const auto folders = index->folders();
    for (std::uint32_t f = index->tune(tune).folder; f != 0; f = folders[f].parent) {
        if (!tree_.isOpen(f)) {
            followOpened_.push_back(f);
        }
    }
    if (const auto row = tree_.revealTune(tune)) {
        cursor_ = tree_.rows()[*row];
        scrollToCursor_ = true;
        centreCursor_ = true;
    }
}

void BrowserPanel::select(std::size_t row, SelectionModel& selection)
{
    const auto rows = tree_.rows();
    if (row >= rows.size()) {
        return;
    }
    cursor_ = rows[row];
    ownRow_ = cursor_;
    followOpened_.clear(); // used here: what following opened stays open
    const LibraryIndex& index = *tree_.index();
    if (cursor_->kind == BrowserRow::Kind::LikedFolder) {
        LibrarySelection liked;
        liked.likedSongs = true;
        selection.select(std::move(liked), SelectionModel::Source::Browser);
    } else if (cursor_->kind == BrowserRow::Kind::PlaylistsFolder ||
               cursor_->kind == BrowserRow::Kind::Playlist) {
        selection.clear(); // not something of the library's
    } else if (cursor_->kind == BrowserRow::Kind::PlaylistEntry) {
        if (const PlaylistEntry* entry = playlistEntryOf(*cursor_)) {
            selection.select({entry->md5, entry->hvscPath, entry->subtune, false,
                              tree_.playlists()[cursor_->list], cursor_->item, entry->file},
                             SelectionModel::Source::Browser);
        } else {
            selection.clear();
        }
    } else if (cursor_->kind == BrowserRow::Kind::Liked) {
        // The song's tune, at its subtune; one the collection doesn't have by its MD5 alone.
        const LikedSong& song = tree_.liked()->songs()[cursor_->item];
        const auto tune = tree_.likedTune(cursor_->item);
        selection.select({song.md5, tune ? std::string(index.tune(*tune).path) : song.hvscPath,
                          song.subtune, false, {}, 0, song.file},
                         SelectionModel::Source::Browser);
    } else if (cursor_->kind == BrowserRow::Kind::Tune) {
        const LibraryTune& tune = index.tune(cursor_->item);
        selection.select({tune.md5, std::string(tune.path)}, SelectionModel::Source::Browser);
    } else if (cursor_->kind == BrowserRow::Kind::Subtune) {
        const LibraryTune& tune = index.tune(cursor_->item);
        selection.select({tune.md5, std::string(tune.path), cursor_->list}, SelectionModel::Source::Browser);
    } else {
        selection.select({std::nullopt, std::string(index.folders()[cursor_->item].path)},
                         SelectionModel::Source::Browser);
    }
    selectionGeneration_ = selection.generation();
}

void BrowserPanel::activate(std::size_t row, Commands& commands)
{
    const auto rows = tree_.rows();
    if (row >= rows.size()) {
        return;
    }
    const BrowserRow r = rows[row];
    // Liked Songs and the playlists open in a tab.
    if (r.kind == BrowserRow::Kind::LikedFolder) {
        commands.openPlaylist = std::string(likedPlaylistId);
        return;
    }
    if (r.kind == BrowserRow::Kind::Playlist) {
        if (r.item < tree_.playlists().size()) {
            commands.openPlaylist = tree_.playlists()[r.item];
        }
        return;
    }
    if (r.isFolder()) {
        tree_.setOpen(r, !tree_.isOpen(r));
        return;
    }
    if (r.kind == BrowserRow::Kind::PlaylistEntry) {
        if (r.list < tree_.playlists().size()) {
            commands.playEntry = Commands::EntryRef{tree_.playlists()[r.list], r.item};
        }
        return;
    }
    if (r.kind == BrowserRow::Kind::Subtune) {
        // That subtune, as the library plays it (#374).
        if (std::string file = tuneFile(*tree_.index(), r.item); !file.empty()) {
            commands.playFile = PlayRequest{std::move(file), r.list};
        }
        return;
    }
    if (r.kind == BrowserRow::Kind::Liked) {
        if (std::string file = likedFile(r.item); !file.empty()) {
            commands.playFile = PlayRequest{std::move(file), tree_.liked()->songs()[r.item].subtune,
                                            PlayList::LikedSongs};
        }
        return;
    }
    if (std::string file = tuneFile(*tree_.index(), r.item); !file.empty()) {
        commands.playFile = PlayRequest{std::move(file), 0};
    }
}

void BrowserPanel::handleKeys(SelectionModel& selection, Commands& commands)
{
    // The focused route: these keys are the list's while the panel has the focus, over
    // ImGui's navigation and the player's Left/Right (main_window.cpp), and nobody's
    // otherwise.
    constexpr ImGuiInputFlags repeat = ImGuiInputFlags_Repeat;
    widgets::claimListKeys(true);
    const bool up = ImGui::Shortcut(ImGuiKey_UpArrow, repeat);
    const bool down = ImGui::Shortcut(ImGuiKey_DownArrow, repeat);
    const bool left = ImGui::Shortcut(ImGuiKey_LeftArrow, repeat);
    const bool right = ImGui::Shortcut(ImGuiKey_RightArrow, repeat);
    const bool pageUp = ImGui::Shortcut(ImGuiKey_PageUp, repeat);
    const bool pageDown = ImGui::Shortcut(ImGuiKey_PageDown, repeat);
    const bool home = ImGui::Shortcut(ImGuiKey_Home);
    const bool end = ImGui::Shortcut(ImGuiKey_End);
    const bool enter = ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_KeypadEnter);
    if (!(up || down || left || right || pageUp || pageDown || home || end || enter)) {
        return;
    }
    const auto rows = tree_.rows();
    if (rows.empty()) {
        return;
    }
    const std::size_t last = rows.size() - 1;
    // Plain values rather than an optional: g++ 10 can't tell the optional is always set
    // where it's read (-Wmaybe-uninitialized).
    const std::optional<std::size_t> found = cursor_ ? tree_.findRow(*cursor_) : std::nullopt;
    const bool haveCurrent = found.has_value();
    const std::size_t current = found.value_or(0);
    std::optional<std::size_t> target;
    const auto step = [&](std::ptrdiff_t delta) {
        if (!haveCurrent) {
            return std::size_t{0};
        }
        const auto moved = static_cast<std::ptrdiff_t>(current) + delta;
        return static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(moved, 0, static_cast<std::ptrdiff_t>(last)));
    };
    if (up) {
        target = step(-1);
    } else if (down) {
        target = step(1);
    } else if (pageUp) {
        target = step(-pageRows_);
    } else if (pageDown) {
        target = step(pageRows_);
    } else if (home) {
        target = 0;
    } else if (end) {
        target = last;
    } else if (haveCurrent && enter) {
        activate(current, commands);
    } else if (haveCurrent && (left || right)) {
        const BrowserRow row = rows[current];
        const bool folder = tree_.opens(row); // a folder, or a tune with subtunes (#374)
        const bool open = folder && tree_.isOpen(row);
        if (left && open) {
            tree_.setOpen(row, false);
        } else if (left) {
            target = tree_.parentRow(current);
        } else if (folder && !open) {
            tree_.setOpen(row, true);
        } else if (folder && current < last && rows[current + 1].depth > row.depth) {
            target = current + 1;
        }
    }
    if (target) {
        select(*target, selection);
        scrollToCursor_ = true;
    }
}

void BrowserPanel::drawTuneMenu(std::uint32_t tune, Commands& commands)
{
    const LibraryIndex& index = *tree_.index();
    const LibraryTune& t = index.tune(tune);
    const std::string file = tuneFile(index, tune);
    const bool playable = !file.empty();
    if (ImGui::MenuItem("Play", "Enter", false, playable)) {
        commands.playFile = PlayRequest{file, 0};
    }
    if (ImGui::BeginMenu("Play Subtune", playable && t.songs > 1)) {
        const std::vector<bool> passedOver = passedOverSubtunes(*library_, t);
        for (std::uint32_t s = 1; s <= t.songs; ++s) {
            // Its STIL name, and the length it plays for: the user's with its mark.
            const SubtuneLabel label = subtuneLabelOf(&index, t.md5, t.path, s);
            std::string length;
            if (const auto ms = library_->lengthMs(t, s)) {
                const bool users = library_->userLengths && library_->userLengths->lengthMs(t.md5, s);
                length = formatSongLength(*ms) + (users ? "*" : "");
            }
            const bool dim = s <= passedOver.size() && passedOver[s - 1];
            if (dim) {
                pushPassedOver();
            }
            ImGui::PushID(static_cast<int>(s));
            const bool picked =
                widgets::menuItemWithDim(label.text, label.by, s == t.startSong ? "  (start)" : "", length.c_str());
            ImGui::PopID();
            if (dim) {
                popPassedOver();
            }
            if (picked) {
                commands.playFile = PlayRequest{file, s};
            }
        }
        ImGui::EndMenu();
    }
    if (!playable) {
        widgets::setItemTooltip("Only Songlengths.md5 is loaded: choose HVSC's folder in "
                              "Settings to play its tunes");
    }
    if (auto add = addToPlaylistMenu(*library_, tune)) {
        commands.addToPlaylist = std::move(add);
    }
    showMenu(*library_, t.md5, t.path, commands.show);
    ImGui::Separator();
    {
        const TuneRef ref{t.md5, std::string(t.path), std::max<std::uint32_t>(t.startSong, 1), t.songs};
        overrideEverywhereMenu(*library_, player_, {&ref, 1}, commands.tunes);
        resetEverywhereMenu(*library_, {&ref, 1}, commands.tunes);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(revealLabel, nullptr, false, playable)) {
        commands.reveal = file;
    }
    if (ImGui::MenuItem("Copy HVSC Path")) {
        ImGui::SetClipboardText(std::string(t.path).c_str());
    }
    if (ImGui::MenuItem("Copy File Path", nullptr, false, playable)) {
        ImGui::SetClipboardText(file.c_str());
    }
    if (ImGui::MenuItem("Copy MD5")) {
        ImGui::SetClipboardText(t.md5.hex().c_str());
    }
    ImGui::Separator();
    if (auto like = likeMenu(tree_.liked().get(), *library_, t, file, commands.addToPlaylist)) {
        commands.like = std::move(like);
    }
    if (auto marker = tuneMarkerMenu(*library_, t)) {
        commands.setTuneMarker = std::move(marker);
    }
    ImGui::Separator();
    std::vector<TrashFile> trash;
    if (auto own = trashableTune(index, tune)) {
        trash.push_back(std::move(*own));
    }
    trashMenuItem((std::string("Move to ") + trashName).c_str(), std::move(trash), commands.askTrash,
                  commands.trashFiles);
}

std::string BrowserPanel::likedFile(std::uint32_t song) const
{
    if (const auto tune = tree_.likedTune(song)) {
        if (std::string file = tuneFile(*tree_.index(), *tune); !file.empty()) {
            return file;
        }
    }
    return tree_.liked()->songs()[song].file;
}

std::vector<PlaylistEntry> BrowserPanel::folderTunes(std::uint32_t folder) const
{
    const LibraryIndex& index = *tree_.index();
    const library::LibraryFolder& f = index.folders()[folder];
    std::vector<PlaylistEntry> entries;
    for (std::uint32_t t = f.firstTune; t < f.tuneEnd; ++t) {
        if (!tree_.filtering() || tree_.filter()->contains(t)) {
            entries.push_back(playlistEntry(index, t, 0));
        }
    }
    return entries;
}

std::vector<PlaylistEntry> BrowserPanel::folderEntries(std::uint32_t folder, FolderAdd which) const
{
    const LibraryIndex& index = *tree_.index();
    const library::LibraryFolder& f = index.folders()[folder];
    std::vector<PlaylistEntry> entries;
    for (std::uint32_t t = f.firstTune; t < f.tuneEnd; ++t) {
        if (!tree_.filtering() || tree_.filter()->contains(t)) {
            const LibraryTune& tune = index.tune(t);
            if (which != FolderAdd::Starts) {
                const PlaylistEntry whole = playlistEntry(index, t, 0);
                for (PlaylistEntry& entry : which == FolderAdd::All ? allSubtunes(whole, tune.songs)
                                                                    : songSubtunes(*library_, whole, tune.songs)) {
                    entries.push_back(std::move(entry));
                }
            } else {
                entries.push_back(playlistEntry(index, t, std::max<std::uint32_t>(tune.startSong, 1)));
            }
        }
    }
    return entries;
}

std::vector<PlaylistEntry> BrowserPanel::likedEntries() const
{
    std::vector<PlaylistEntry> entries;
    if (tree_.liked() == nullptr) {
        return entries;
    }
    const auto& songs = tree_.liked()->songs();
    for (std::uint32_t i = 0; i < songs.size(); ++i) {
        const auto tune = tree_.likedTune(i);
        if (!tree_.filtering() || (tune && tree_.filter()->contains(*tune))) {
            entries.push_back(playlistEntry(songs[i], tree_.index().get()));
        }
    }
    return entries;
}

void BrowserPanel::drawPlaylistsFolderRow(std::size_t r, const BrowserRow& row, bool selected,
                                          Commands& commands, std::optional<std::size_t>& clicked)
{
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_LabelSpanAllColumns;
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    const bool open = tree_.isOpen(row);
    ImGui::SetNextItemOpen(open, ImGuiCond_Always);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    constexpr const char* label = "Playlists";
    if (ImGui::TreeNodeEx("##playlistsFolder", flags, "%s", label) != open) {
        playlistsToggled_ = true;
    }
    {
        // How many, dim after the name, as folders show their counts.
        const std::string count = grouped(tree_.playlists().size() + (tree_.liked() != nullptr ? 1 : 0));
        const float x = start.x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(label).x +
                        ImGui::GetStyle().ItemSpacing.x;
        ImGui::TablePushBackgroundChannel();
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, start.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            count.c_str());
        ImGui::TablePopBackgroundChannel();
    }
    if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ||
        ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        clicked = r;
    }
    widgets::setItemTooltip("Liked Songs and your playlists. Click one to show it in a tab.");
    if (ImGui::BeginPopupContextItem("menu")) {
        if (ImGui::MenuItem("New Playlist")) {
            commands.askNewPlaylist = std::vector<PlaylistEntry>{};
        }
        if (ImGui::MenuItem("Reload Playlists from Disk")) {
            commands.reloadPlaylists = true;
        }
        ImGui::EndPopup();
    }
}

void BrowserPanel::drawPlaylistRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                                   std::optional<std::size_t>& clicked, std::optional<BrowserRow>& toggled)
{
    if (row.item >= tree_.playlists().size()) {
        return;
    }
    const std::string& id = tree_.playlists()[row.item];
    const PlaylistItem* item = library_->findPlaylist(id);
    if (item == nullptr) {
        return;
    }
    const std::string name = playlistName(*item);
    // As Liked Songs: the arrow opens it here, a click on its name in a tab.
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_LabelSpanAllColumns;
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    const bool open = tree_.isOpen(row);
    ImGui::SetNextItemOpen(open, ImGuiCond_Always);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    if (ImGui::TreeNodeEx("##playlist", flags, "%s", name.c_str()) != open) {
        toggled = row;
    }
    {
        const std::string count = grouped(item->playlist ? item->playlist->entries.size() : 0);
        const float x = start.x + ImGui::GetTreeNodeToLabelSpacing() + ImGui::CalcTextSize(name.c_str()).x +
                        ImGui::GetStyle().ItemSpacing.x;
        ImGui::TablePushBackgroundChannel();
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, start.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            count.c_str());
        ImGui::TablePopBackgroundChannel();
    }
    if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ||
        ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        clicked = r;
    }
    // A click (not on the arrow) brings its tab to the front, opening it if it isn't open.
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        commands.openPlaylist = id;
    }
    widgets::setItemTooltip("Click to show it in a tab, the arrow to list it here; drop tunes on it to add them");
    if (ImGui::BeginDragDropTarget()) {
        acceptPlaylistDrop(id, *library_, commands);
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem("menu")) {
        if (ImGui::MenuItem("Open Playlist", "Enter")) {
            commands.openPlaylist = id;
        }
        if (ImGui::MenuItem("Rename Playlist")) {
            commands.askRenamePlaylist = id;
        }
        if (ImGui::MenuItem("Delete Playlist\xE2\x80\xA6")) {
            commands.askDeletePlaylist = id;
        }
        ImGui::Separator();
        playlistMenuItems(*library_, *item, commands);
        ImGui::Separator();
        if (ImGui::MenuItem("New Playlist")) {
            commands.askNewPlaylist = std::vector<PlaylistEntry>{};
        }
        ImGui::EndPopup();
    }
}

const PlaylistEntry* BrowserPanel::playlistEntryOf(const BrowserRow& row) const
{
    if (row.list >= tree_.playlists().size()) {
        return nullptr;
    }
    const PlaylistItem* item = library_->findPlaylist(tree_.playlists()[row.list]);
    return item != nullptr && item->playlist && row.item < item->playlist->entries.size()
               ? &item->playlist->entries[row.item]
               : nullptr;
}

void BrowserPanel::drawPlaylistEntryRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                                        std::optional<std::size_t>& clicked,
                                        std::optional<std::size_t>& activated)
{
    const PlaylistEntry* found = playlistEntryOf(row);
    if (found == nullptr) {
        return;
    }
    const PlaylistEntry& e = *found;
    const std::string& id = tree_.playlists()[row.list];
    const LibraryIndex& index = *tree_.index();
    // The collection's tune, the entry's own path first.
    const LibraryTune* t = nullptr;
    for (const std::uint32_t tune : index.findMd5(e.md5)) {
        if (t == nullptr || index.tune(tune).path == e.hvscPath) {
            t = &index.tune(tune);
        }
    }
    const std::string_view path = !e.file.empty() ? e.file : e.hvscPath;
    const std::size_t slash = path.find_last_of("/\\");
    const std::string name = t != nullptr       ? tuneTitle(*t)
                             : !e.title.empty() ? e.title
                                                : std::string(path.substr(slash == std::string_view::npos ? 0 : slash + 1));
    const bool playing = marking_ && library_->playsEntry(id, row.item);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_Leaf;
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    // As a liked song's row: playing in the playing colour, dim when the collection doesn't
    // have it.
    const bool dim = t == nullptr;
    if (playing) {
        widgets::pushPlayingRow();
    } else if (dim) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    }
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float columnRight = start.x + ImGui::GetContentRegionAvail().x;
    const float nameRoom = ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing();
    ImGui::TreeNodeEx("##entry", flags, "%s", name.c_str());
    if (dim && !playing) {
        ImGui::PopStyleColor();
    }
    // The entry's colour marker (#368), as its playlist's tab shows it.
    const auto color = widgets::markerColor(e.marker);
    if (playing) {
        widgets::drawPlayMark(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, color);
    } else if (color) {
        widgets::drawMarkerDot(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, *color);
    }
    if (e.subtune != 0) {
        const SubtuneLabel label = subtuneLabelOf(&index, e.md5, e.hvscPath, e.subtune);
        const float x = start.x + ImGui::GetTreeNodeToLabelSpacing() +
                        std::min(ImGui::CalcTextSize(name.c_str()).x, nameRoom) + ImGui::GetStyle().ItemSpacing.x;
        if (subtuneAfterName(x, start.y, columnRight, label.line(), library_->markCovers && label.cover) ||
            !label.tip(false).empty()) {
            // IsWindowHovered(): a rect test alone knows nothing of the context menu open
            // over the row, and the tooltip came up over the menu, under its submenu (#456).
            if (ImGui::IsMouseHoveringRect(start, ImVec2(columnRight, start.y + ImGui::GetTextLineHeight())) &&
                ImGui::IsWindowHovered()) {
                widgets::setTooltip("%s %s", name.c_str(), label.full.c_str());
            }
        }
    } else if (library_->markCovers && t != nullptr && t->songs <= 1 && coverCount(index, *t) != 0) {
        // A whole tune of one song, as Search marks it.
        coverMark(start.x + ImGui::GetTreeNodeToLabelSpacing() + std::min(ImGui::CalcTextSize(name.c_str()).x, nameRoom) +
                      ImGui::GetStyle().ItemInnerSpacing.x,
                  start.y, columnRight, {});
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        clicked = r;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        activated = r;
    }
    if (dim) {
        widgets::setItemTooltip("Not in the collection%s%s", e.file.empty() ? "" : ": plays from ", e.file.c_str());
    }
    dragTunes([&] { return std::vector<PlaylistEntry>{e}; }, name.c_str());
    if (ImGui::BeginPopupContextItem("menu")) {
        // Moving and removing are in the playlist's tab.
        if (ImGui::MenuItem("Play", "Enter")) {
            commands.playEntry = Commands::EntryRef{id, row.item};
        }
        if (ImGui::MenuItem("Open Playlist")) {
            commands.openPlaylist = id;
        }
        if (ImGui::MenuItem("Add to Active Playlist")) {
            commands.addToPlaylist = PlaylistAdd{{e}, std::nullopt};
        }
        if (auto add = addToPlaylistsMenu(*library_, [&] { return std::vector<PlaylistEntry>{e}; })) {
            commands.addToPlaylist = std::move(add);
        }
        showMenu(*library_, e.md5, e.hvscPath, commands.show);
        ImGui::Separator();
        {
            // The entry's own and the tune's, as in the playlist's tab (one entry here).
            const std::uint32_t subtune = e.subtune != 0 ? e.subtune : t != nullptr ? t->startSong : 0;
            const TuneRef ref{e.md5, e.hvscPath, subtune};
            const std::span<const TuneRef> tunes(&ref, t != nullptr ? 1 : 0);
            const auto everywhereMs =
                library_->userLengths && subtune != 0 ? library_->userLengths->lengthMs(e.md5, subtune) : std::nullopt;
            // Not a ternary of optionals: GCC 13 thinks one of them may be read uninitialized.
            std::optional<std::uint32_t> ownMs = everywhereMs;
            if (!ownMs && t != nullptr) {
                ownMs = index.lengthMs(*t, subtune);
            }
            if (ImGui::BeginMenu("Override in This Playlist")) {
                if (const auto pick = soundMenus(*library_, e.chip, e.profile, entryBaseChipOf(*library_, e.md5))) {
                    commands.setEntrySound = Commands::EntrySound{id, {row.item}, pick->chip, pick->profile};
                }
                if (auto sids = sidChoiceMenu(*library_, e.sids, sidCountOf(*library_, e.md5))) {
                    commands.setEntrySound =
                        Commands::EntrySound{id, {row.item}, std::nullopt, std::nullopt, std::move(*sids)};
                }
                if (ImGui::BeginMenu("Length", e.subtune != 0)) {
                    const bool now = playing && player_ != nullptr && player_->tuneHeard &&
                                     player_->subtune == e.subtune;
                    const std::uint32_t position =
                        now ? static_cast<std::uint32_t>(
                                  std::clamp<std::uint64_t>(player_->positionMs, 1, maxEntryLengthMs))
                            : 0;
                    if (ImGui::MenuItem("Set to Current Position", now ? formatSongLength(position).c_str() : nullptr,
                                        false, now)) {
                        commands.setEntryLength = Commands::EntryLength{id, {row.item}, position};
                    }
                    if (!now) {
                        widgets::setItemTooltip("While this entry plays or is paused");
                    }
                    if (ImGui::MenuItem("Enter\xE2\x80\xA6")) {
                        const std::uint32_t from =
                            now ? position : e.lengthMs.value_or(ownMs.value_or(library_->defaultSongLengthMs));
                        commands.askEntryLength = Commands::EntryLength{id, {row.item}, from};
                    }
                    ImGui::EndMenu();
                }
                ImGui::EndMenu();
            }
            overrideEverywhereMenu(*library_, player_, tunes, commands.tunes);
            const EverywhereCounts everywhere = everywhereCounts(*library_, tunes);
            const std::size_t kinds = (e.lengthMs ? 1 : 0) + (e.chip != 0 ? 1 : 0) + (!e.profile.empty() ? 1 : 0) +
                                      everywhere.kinds();
            if (ImGui::BeginMenu("Reset Override", kinds != 0)) {
                const auto resetSound = [&](bool chip, bool profile) {
                    commands.setEntrySound = Commands::EntrySound{
                        id, {row.item}, chip ? std::optional<std::uint16_t>(0) : std::nullopt,
                        profile ? std::optional<std::string>(std::string()) : std::nullopt};
                };
                const auto resetLength = [&] {
                    commands.setEntryLength = Commands::EntryLength{id, {row.item}, std::nullopt};
                };
                if (e.lengthMs &&
                    ImGui::MenuItem("Length in This Playlist",
                                    ("back to " + formatSongLength(ownMs.value_or(library_->defaultSongLengthMs)))
                                        .c_str())) {
                    resetLength();
                }
                if (e.chip != 0 && ImGui::MenuItem("Chip in This Playlist")) {
                    resetSound(true, false);
                }
                if (!e.profile.empty() && ImGui::MenuItem("Profile in This Playlist")) {
                    resetSound(false, true);
                }
                resetEverywhereItems(*library_, tunes, commands.tunes);
                if (kinds > 1) {
                    ImGui::Separator();
                    if (ImGui::MenuItem("All")) {
                        if (e.lengthMs) {
                            resetLength();
                        }
                        if (e.chip != 0 || !e.profile.empty()) {
                            resetSound(e.chip != 0, !e.profile.empty());
                        }
                        resetEverywhere(*library_, tunes, commands.tunes);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Copy HVSC Path", nullptr, false, !e.hvscPath.empty())) {
            ImGui::SetClipboardText(e.hvscPath.c_str());
        }
        if (ImGui::MenuItem("Copy MD5")) {
            ImGui::SetClipboardText(e.md5.hex().c_str());
        }
        ImGui::EndPopup();
    }
    if (ImGui::TableNextColumn()) {
        ImGui::TextUnformatted(
            authorOf(&index, e.md5, e.hvscPath, e.subtune, t != nullptr ? std::string_view(t->author) : e.author).c_str());
    }
    if (ImGui::TableNextColumn() && t != nullptr && t->songs > 0) {
        textRight(std::to_string(t->songs));
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        // What it plays for: the entry's own, else the tune's everywhere.
        const std::uint32_t subtune = e.subtune != 0 ? e.subtune : t->startSong;
        const auto everywhere = library_->userLengths ? library_->userLengths->lengthMs(e.md5, subtune) : std::nullopt;
        const auto hvsc = index.lengthMs(*t, subtune);
        const auto own = e.subtune != 0 ? e.lengthMs : std::nullopt;
        if (own || everywhere) {
            textRight(formatTime(own ? *own : *everywhere) + "*");
            widgets::setItemTooltip(
                "%s", lengthOverrideNote(own, everywhere, hvsc, library_->defaultSongLengthMs).c_str());
        } else if (hvsc) {
            textRight(formatTime(*hvsc));
        }
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        const std::string chip = shortChipText(*t);
        const TuneOverride* chosen = library_->tuneOverrides ? library_->tuneOverrides->find(t->md5) : nullptr;
        if (const auto override = soundOverrideText(&e, chosen, library_->profiles.get(), chip)) {
            ImGui::TextUnformatted((override->chip + "*").c_str());
            widgets::setItemTooltip("%s", override->note.c_str());
        } else {
            widgets::chipCell(chip);
        }
    }
    yearAndSize(t);
    if (playing) {
        widgets::popPlayingRow();
    }
}

void BrowserPanel::drawLikedMenu(std::uint32_t song, Commands& commands)
{
    const LikedSong& s = tree_.liked()->songs()[song];
    const std::string file = likedFile(song);
    if (ImGui::MenuItem("Play", "Enter", false, !file.empty())) {
        commands.playFile = PlayRequest{file, s.subtune, PlayList::LikedSongs};
    }
    if (ImGui::MenuItem("Add to Active Playlist")) {
        commands.addToPlaylist = PlaylistAdd{{playlistEntry(s, tree_.index().get())}, std::nullopt};
    }
    if (auto add = addToPlaylistsMenu(*library_, [&] {
            return std::vector<PlaylistEntry>{playlistEntry(s, tree_.index().get())};
        })) {
        commands.addToPlaylist = std::move(add);
    }
    if (ImGui::MenuItem("Remove from Liked Songs", "L")) {
        commands.like = LikeRequest{s.md5, s.subtune, false, {}};
    }
    showMenu(*library_, s.md5, s.hvscPath, commands.show);
    ImGui::Separator();
    if (ImGui::MenuItem(revealLabel, nullptr, false, !file.empty())) {
        commands.reveal = file;
    }
    if (ImGui::MenuItem("Copy HVSC Path", nullptr, false, !s.hvscPath.empty())) {
        ImGui::SetClipboardText(s.hvscPath.c_str());
    }
    if (ImGui::MenuItem("Copy File Path", nullptr, false, !file.empty())) {
        ImGui::SetClipboardText(file.c_str());
    }
    if (ImGui::MenuItem("Copy MD5")) {
        ImGui::SetClipboardText(s.md5.hex().c_str());
    }
}

void BrowserPanel::drawLikedRow(std::size_t r, std::uint32_t song, bool selected,
                                Commands& commands, std::optional<std::size_t>& clicked,
                                std::optional<std::size_t>& activated)
{
    const LikedSong& s = tree_.liked()->songs()[song];
    const LibraryIndex& index = *tree_.index();
    const auto tune = tree_.likedTune(song);
    const LibraryTune* t = tune ? &index.tune(*tune) : nullptr;
    const std::string name = t != nullptr ? tuneTitle(*t) : fileNameOf(s);
    const bool heard = marking_ && playingMd5_ && s.md5 == *playingMd5_ && playingSubtune_ == s.subtune;
    const bool playing = heard && playingList_ == PlayList::LikedSongs;

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_Leaf;
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    // Playing: the whole row in the playing colour. Not in the collection: dim, and it
    // plays from the file it was liked from.
    const bool dim = t == nullptr;
    if (playing) {
        widgets::pushPlayingRow();
    } else if (dim) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    }
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float columnRight = start.x + ImGui::GetContentRegionAvail().x;
    const float nameRoom = ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing();
    ImGui::TreeNodeEx("##liked", flags, "%s", name.c_str());
    if (dim && !playing) {
        ImGui::PopStyleColor();
    }
    const auto color = widgets::markerColor(s.marker);
    if (playing) {
        widgets::drawPlayMark(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, color);
    } else if (heard) {
        drawHeardElsewhereMark(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, color);
    } else if (color) {
        widgets::drawMarkerDot(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, *color);
    }
    // The subtune after the title (and its STIL name), dim, as the folders' counts are.
    {
        const SubtuneLabel label = subtuneLabelOf(&index, s.md5, s.hvscPath, s.subtune);
        const float x = start.x + ImGui::GetTreeNodeToLabelSpacing() +
                        std::min(ImGui::CalcTextSize(name.c_str()).x, nameRoom) +
                        ImGui::GetStyle().ItemSpacing.x;
        if (subtuneAfterName(x, start.y, columnRight, label.line(), library_->markCovers && label.cover) ||
            !label.tip(false).empty()) {
            // IsWindowHovered(): a rect test alone knows nothing of the context menu open
            // over the row, and the tooltip came up over the menu, under its submenu (#456).
            if (ImGui::IsMouseHoveringRect(start, ImVec2(columnRight, start.y + ImGui::GetTextLineHeight())) &&
                ImGui::IsWindowHovered()) {
                widgets::setTooltip("%s %s", name.c_str(), label.full.c_str());
            }
        }
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        clicked = r;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        activated = r;
    }
    if (dim) {
        widgets::setItemTooltip("Not in the collection%s%s", s.file.empty() ? "" : ": plays from ",
                              s.file.c_str());
    }
    dragTunes([&] { return std::vector<PlaylistEntry>{playlistEntry(s, &index)}; }, name.c_str());
    if (ImGui::BeginPopupContextItem("menu")) {
        drawLikedMenu(song, commands);
        ImGui::EndPopup();
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        ImGui::TextUnformatted(authorOf(&index, s.md5, s.hvscPath, s.subtune, t->author).c_str());
    }
    if (ImGui::TableNextColumn() && t != nullptr && t->songs > 0) {
        textRight(std::to_string(t->songs));
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        if (const auto ms = index.lengthMs(*t, s.subtune)) {
            textRight(formatTime(*ms));
        }
    }
    if (ImGui::TableNextColumn() && t != nullptr) {
        const std::string chip = shortChipText(*t);
        const TuneOverride* chosen = library_->tuneOverrides ? library_->tuneOverrides->find(t->md5) : nullptr;
        if (const auto override = chosen != nullptr
                                      ? soundOverrideText(nullptr, chosen, library_->profiles.get(), chip)
                                      : std::nullopt) {
            ImGui::TextUnformatted((override->chip + "*").c_str());
            widgets::setItemTooltip("%s", override->note.c_str());
        } else {
            widgets::chipCell(chip);
        }
    }
    yearAndSize(t);
    if (playing) {
        widgets::popPlayingRow();
    }
}

void BrowserPanel::drawSubtuneRow(std::size_t r, const BrowserRow& row, bool selected, Commands& commands,
                                  std::optional<std::size_t>& clicked, std::optional<std::size_t>& activated)
{
    const LibraryIndex& index = *tree_.index();
    const LibraryTune& t = index.tune(row.item);
    const std::uint32_t s = row.list;
    // As the playlists and Liked Songs show a subtune: "#3" and its STIL name, then a
    // cover's artist, dim.
    const SubtuneLabel name = subtuneLabelOf(&index, t.md5, t.path, s);
    const char* const startNote = s == t.startSong ? "  (start)" : "";
    const std::string label = name.by.empty() ? name.text + startNote : name.text;
    const std::string after = name.by.empty() ? std::string() : name.by + startNote;
    const bool heard = marking_ && playingMd5_ && t.md5 == *playingMd5_ && playingSubtune_ == s;
    const bool playing = heard && playingList_ == PlayList::Library;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                               ImGuiTreeNodeFlags_Leaf;
    if (selected) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    // Too short for "Just songs": dim, as it won't play in turn.
    const std::vector<bool> passedOver = passedOverSubtunes(*library_, t);
    const bool dim = !playing && s <= passedOver.size() && passedOver[s - 1];
    if (playing) {
        widgets::pushPlayingRow();
    } else if (dim) {
        pushPassedOver();
    }
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float maxX = start.x + ImGui::GetContentRegionAvail().x;
    ImGui::TreeNodeEx("##subtune", flags, "%s", "");
    // A cover's icon after it (#376), with room kept for it when the line is cut.
    const bool coverIcon = library_->markCovers && name.cover;
    const float iconRoom = coverIcon ? widgets::coverIconWidth() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    float textEnd = 0.0f;
    const bool cut = widgets::cutLine(ImVec2(start.x + ImGui::GetTreeNodeToLabelSpacing(), start.y),
                                      maxX - iconRoom, label, after, &textEnd);
    if (coverIcon) {
        coverMark(textEnd + ImGui::GetStyle().ItemInnerSpacing.x, start.y, maxX, {});
    }
    // The whole of a cut or shortened line, and why a dim one is.
    std::string tip = name.tip(cut);
    if (dim) {
        tip += (tip.empty() ? "" : "\n") + passedOverTip(*library_);
    }
    if (!tip.empty()) {
        widgets::setItemTooltip("%s", tip.c_str());
    }
    const auto color = libraryMarkerColor(*library_, t.md5, s);
    if (playing) {
        widgets::drawPlayMark(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, color);
    } else if (heard) {
        drawHeardElsewhereMark(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, color);
    } else if (color) {
        widgets::drawMarkerDot(start.x, ImGui::GetTreeNodeToLabelSpacing(), start.y, *color);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        clicked = r;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        activated = r;
    }
    dragTunes([&] { return std::vector<PlaylistEntry>{playlistEntry(index, row.item, s)}; },
              (tuneTitle(t) + " " + name.line()).c_str());
    if (ImGui::BeginPopupContextItem("menu")) {
        drawSubtuneMenu(row.item, s, commands);
        ImGui::EndPopup();
    }
    if (ImGui::TableNextColumn()) {
        // The subtune's own STIL AUTHOR, else the tune's (user request 2026-10-28).
        const std::string author = authorOf(&index, t.md5, t.path, s, t.author);
        if (isUnknownText(author)) {
            widgets::textDim(author);
        } else {
            ImGui::TextUnformatted(author.c_str());
        }
    }
    ImGui::TableNextColumn(); // Songs
    if (ImGui::TableNextColumn()) {
        if (const auto ms = library_->lengthMs(t, s)) {
            const bool users = library_->userLengths && library_->userLengths->lengthMs(t.md5, s);
            textRight(formatTime(*ms) + (users ? "*" : ""));
        }
    }
    if (playing) {
        widgets::popPlayingRow();
    } else if (dim) {
        popPassedOver();
    }
}

void BrowserPanel::drawSubtuneMenu(std::uint32_t tune, std::uint32_t subtune, Commands& commands)
{
    const LibraryIndex& index = *tree_.index();
    const LibraryTune& t = index.tune(tune);
    const std::string file = tuneFile(index, tune);
    const bool playable = !file.empty();
    if (ImGui::MenuItem("Play", "Enter", false, playable)) {
        commands.playFile = PlayRequest{file, subtune};
    }
    const PlaylistEntry entry = playlistEntry(index, tune, subtune);
    if (ImGui::MenuItem("Add to Active Playlist")) {
        commands.addToPlaylist = PlaylistAdd{{entry}, std::nullopt};
    }
    if (auto add = addToPlaylistsMenu(*library_, [&] { return std::vector<PlaylistEntry>{entry}; })) {
        commands.addToPlaylist = std::move(add);
    }
    showMenu(*library_, t.md5, t.path, commands.show);
    ImGui::Separator();
    {
        const TuneRef ref{t.md5, std::string(t.path), subtune, 0};
        overrideEverywhereMenu(*library_, player_, {&ref, 1}, commands.tunes);
        resetEverywhereMenu(*library_, {&ref, 1}, commands.tunes);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy HVSC Path")) {
        ImGui::SetClipboardText(std::string(t.path).c_str());
    }
    if (ImGui::MenuItem("Copy MD5")) {
        ImGui::SetClipboardText(t.md5.hex().c_str());
    }
    ImGui::Separator();
    const bool liked = tree_.liked() != nullptr && tree_.liked()->contains(t.md5, subtune);
    if (ImGui::MenuItem("Like", "L", liked)) {
        commands.like = LikeRequest{t.md5, subtune, !liked, file};
    }
    const std::string current = library_->tuneMarkers ? library_->tuneMarkers->find(t.md5, subtune) : std::string();
    if (const auto marker = widgets::markerMenu(current, !current.empty())) {
        commands.setTuneMarker = TuneMarkerRequest{{TuneMarkerRequest::Tune{t.md5, subtune, std::string(t.path)}}, *marker};
    }
}

void BrowserPanel::drawFolderMenu(std::uint32_t folder, Commands& commands)
{
    const LibraryIndex& index = *tree_.index();
    const library::LibraryFolder& f = index.folders()[folder];
    const bool open = tree_.isOpen(folder);
    if (ImGui::MenuItem(open ? "Close" : "Open", "Enter")) {
        tree_.setOpen(folder, !open);
    }
    const std::string tunes = grouped(tree_.tuneCount(folder));
    // First what's wanted most: the tunes' subtunes without their sound effects and
    // jingles (Settings). Counting them would walk the folder each frame, so no numbers.
    const bool any = tree_.tuneCount(folder) > 0;
    const std::string hint = skipHint(*library_);
    char add[96];
    if (!hint.empty()) {
        std::snprintf(add, sizeof(add), "Add Subtunes of %s Tunes to Active Playlist", tunes.c_str());
        if (ImGui::MenuItem(add, hint.c_str(), false, any)) {
            commands.addToPlaylist = PlaylistAdd{folderEntries(folder, FolderAdd::Songs), std::nullopt};
        }
    }
    std::snprintf(add, sizeof(add), "Add All Subtunes of %s Tunes to Active Playlist", tunes.c_str());
    if (ImGui::MenuItem(add, nullptr, false, any)) {
        commands.addToPlaylist = PlaylistAdd{folderEntries(folder, FolderAdd::All), std::nullopt};
    }
    std::snprintf(add, sizeof(add), "Add Start Subtunes of %s Tunes to Active Playlist", tunes.c_str());
    if (ImGui::MenuItem(add, nullptr, false, any)) {
        commands.addToPlaylist = PlaylistAdd{folderEntries(folder, FolderAdd::Starts), std::nullopt};
    }
    if (any && !hint.empty()) {
        if (auto pick = addToPlaylistsMenu(
                *library_, [&] { return folderEntries(folder, FolderAdd::Songs); }, {}, "Add Subtunes to")) {
            commands.addToPlaylist = std::move(pick);
        }
        widgets::setItemTooltip("%s", hint.c_str());
    }
    if (any) {
        if (auto pick = addToPlaylistsMenu(
                *library_, [&] { return folderEntries(folder, FolderAdd::All); }, {}, "Add All Subtunes to")) {
            commands.addToPlaylist = std::move(pick);
        }
    }
    ImGui::Separator();
    const bool onDisk = index.mode() == library::IndexMode::Collection;
    if (ImGui::MenuItem(revealLabel, nullptr, false, onDisk)) {
        // "/MUSICIANS/H/Hubbard_Rob/" is <root>/MUSICIANS/H/Hubbard_Rob.
        std::string_view relative = f.path.substr(1);
        if (!relative.empty() && relative.back() == '/') {
            relative.remove_suffix(1);
        }
        const auto fromUtf8 = [](std::string_view text) {
            return std::filesystem::path(
                std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
        };
        commands.reveal = utf8(fromUtf8(index.root()) / fromUtf8(relative));
    }
    if (ImGui::MenuItem("Copy HVSC Path")) {
        ImGui::SetClipboardText(std::string(f.path).c_str());
    }
}

void BrowserPanel::drawRows(SelectionModel& selection, Commands& commands)
{
    const LibraryIndex& index = *tree_.index();
    const auto rows = tree_.rows();
    // Less than ImGui's usual indent: HVSC's tunes are three folders deep, and every level
    // comes out of the Name column.
    const float indent = std::round(ImGui::GetFontSize() * 0.75f);

    // What the rows ask for is done after the loop: opening a folder rebuilds the rows.
    std::optional<std::size_t> clicked;
    std::optional<std::size_t> activated;
    std::optional<std::uint32_t> toggled;
    bool likedToggled = false;
    std::optional<BrowserRow> playlistToggled;
    std::optional<BrowserRow> tuneToggled; // a tune's subtunes shown or hidden (#374)
    std::optional<BrowserRow> tuneOpened;  // shown by a double-click, which plays the tune

    std::optional<std::size_t> scrollRow;
    if (scrollToCursor_ && cursor_) {
        scrollRow = tree_.findRow(*cursor_);
    }
    // A step with the keys scrolls as little as it can; a jump centres the row, also one
    // just at the edge (a followed tune came out on the last line, #407).
    const ImGuiScrollFlags scrollFlags = centreCursor_ ? ImGuiScrollFlags_AlwaysCenterY
                                                       : ImGuiScrollFlags_KeepVisibleEdgeY;
    // On the frame its tab comes to the front the window's sizes are last time's: scroll
    // once more on the next (a followed tune came out on the last line, #407).
    if (!appearing_) {
        scrollToCursor_ = false;
        centreCursor_ = false;
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()));
    if (scrollRow) {
        clipper.IncludeItemByIndex(static_cast<int>(*scrollRow));
    }
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto r = static_cast<std::size_t>(i);
            const BrowserRow& row = rows[r];
            const bool folder = row.kind == BrowserRow::Kind::Folder;
            const bool selected = cursor_ && cursor_->same(row);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(row.list));
            ImGui::PushID(static_cast<int>(row.item * 8 + static_cast<std::uint32_t>(row.kind)));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent * row.depth);
            if (row.kind == BrowserRow::Kind::Subtune) {
                drawSubtuneRow(r, row, selected, commands, clicked, activated);
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                ImGui::PopID();
                ImGui::PopID();
                continue;
            }
            if (row.kind == BrowserRow::Kind::Liked) {
                drawLikedRow(r, row.item, selected, commands, clicked, activated);
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                ImGui::PopID();
                ImGui::PopID();
                continue;
            }
            if (row.kind == BrowserRow::Kind::PlaylistsFolder) {
                drawPlaylistsFolderRow(r, row, selected, commands, clicked);
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                ImGui::PopID();
                ImGui::PopID();
                continue;
            }
            if (row.kind == BrowserRow::Kind::Playlist || row.kind == BrowserRow::Kind::PlaylistEntry) {
                if (row.kind == BrowserRow::Kind::Playlist) {
                    drawPlaylistRow(r, row, selected, commands, clicked, playlistToggled);
                } else {
                    drawPlaylistEntryRow(r, row, selected, commands, clicked, activated);
                }
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                ImGui::PopID();
                ImGui::PopID();
                continue;
            }
            if (row.kind == BrowserRow::Kind::LikedFolder) {
                // The arrow opens it here; a double click opens it in a tab, as playlists do.
                ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns |
                                           ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                           ImGuiTreeNodeFlags_OpenOnArrow |
                                           ImGuiTreeNodeFlags_LabelSpanAllColumns;
                if (selected) {
                    flags |= ImGuiTreeNodeFlags_Selected;
                }
                const bool open = tree_.isOpen(row);
                ImGui::SetNextItemOpen(open, ImGuiCond_Always);
                const ImVec2 start = ImGui::GetCursorScreenPos();
                // The heart after the name, then the count.
                const float heart = ImGui::GetTextLineHeight();
                constexpr const char* likedLabel = "Liked Songs";
                if (ImGui::TreeNodeEx("##likedFolder", flags, "%s", likedLabel) != open) {
                    likedToggled = true;
                }
                {
                    const float x = start.x + ImGui::GetTreeNodeToLabelSpacing();
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    ImGui::TablePushBackgroundChannel();
                    const float spacing = ImGui::GetStyle().ItemSpacing.x;
                    const float name = x + ImGui::CalcTextSize(likedLabel).x + spacing;
                    widgets::drawHeart(draw, ImVec2(name + heart * 0.4f, start.y + heart * 0.5f),
                                       heart * 0.75f, widgets::likedColor(), true);
                    const std::string count = grouped(tree_.likedCount());
                    const float after = name + heart * 0.8f + spacing;
                    draw->AddText(ImVec2(after, start.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                  count.c_str());
                    ImGui::TablePopBackgroundChannel();
                }
                if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ||
                    ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    clicked = r;
                }
                // A click (not on the arrow) brings its tab to the front, opening it.
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
                    commands.openPlaylist = std::string(likedPlaylistId);
                }
                widgets::setItemTooltip("The songs you've liked, newest first (drag them into another "
                                      "order in their tab). Click to show them in a tab; like the "
                                      "playing one with L, or others from their menus.");
                dragTunes([this] { return likedEntries(); }, "Liked Songs");
                if (ImGui::BeginDragDropTarget()) {
                    acceptPlaylistDrop(std::string(likedPlaylistId), *library_, commands);
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::BeginPopupContextItem("menu")) {
                    if (ImGui::MenuItem("Open Playlist", "Enter")) {
                        commands.openPlaylist = std::string(likedPlaylistId);
                    }
                    if (ImGui::MenuItem("Add All to Active Playlist", nullptr, false, tree_.likedCount() > 0)) {
                        commands.addToPlaylist = PlaylistAdd{likedEntries(), std::nullopt};
                    }
                    if (tree_.likedCount() > 0) {
                        if (auto add = addToPlaylistsMenu(*library_, [this] { return likedEntries(); }, {},
                                                          "Add All to")) {
                            commands.addToPlaylist = std::move(add);
                        }
                    }
                    ImGui::EndPopup();
                }
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                ImGui::PopID();
                ImGui::PopID();
                continue;
            }

            ImGuiTreeNodeFlags flags =
                ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (selected) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            if (folder) {
                const library::LibraryFolder& f = index.folders()[row.item];
                const bool open = tree_.isOpen(row.item);
                // A folder has nothing for the other columns, so its name may run over them.
                flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                         ImGuiTreeNodeFlags_LabelSpanAllColumns;
                ImGui::SetNextItemOpen(open, ImGuiCond_Always);
                const std::string name(f.name);
                const ImVec2 start = ImGui::GetCursorScreenPos();
                if (ImGui::TreeNodeEx("##folder", flags, "%s", name.c_str()) != open) {
                    toggled = row.item;
                }
                // How many tunes, dim after the name, where the label is drawn: on the row's
                // background channel, which isn't clipped to the first column.
                {
                    const std::string count = grouped(tree_.tuneCount(row.item));
                    const float x = start.x + ImGui::GetTreeNodeToLabelSpacing() +
                                    ImGui::CalcTextSize(name.c_str()).x +
                                    ImGui::GetStyle().ItemSpacing.x;
                    ImGui::TablePushBackgroundChannel();
                    ImGui::GetWindowDrawList()->AddText(ImVec2(x, start.y),
                                                        ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                        count.c_str());
                    ImGui::TablePopBackgroundChannel();
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
                    clicked = r;
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    clicked = r;
                }
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                if (ImGui::BeginPopupContextItem("menu")) {
                    drawFolderMenu(row.item, commands);
                    ImGui::EndPopup();
                }
                dragTunes([this, item = row.item] { return folderTunes(item); }, name.c_str());
            } else {
                const LibraryTune& tune = index.tune(row.item);
                const TuneRowText& text = rowText(row.item);
                // Only when it was played from the library: one from Liked Songs (or a
                // playlist) is marked there.
                const bool heard = marking_ && playingMd5_ && tune.md5 == *playingMd5_;
                const bool playing = heard && playingList_ == PlayList::Library;
                // A name made from the file name, or HVSC's "<?>", is dimmed, as in Search.
                const bool dimName = !tune.hasHeader || isUnknownText(text.name);
                if (playing) {
                    // The whole row, dim parts too.
                    widgets::pushPlayingRow();
                } else if (dimName) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                // A tune with several subtunes opens to show them (#374): the arrow, or a
                // click on its name (user decision 2026-10-24), which selects it too.
                const bool opens = tree_.opens(row);
                if (opens) {
                    flags |= ImGuiTreeNodeFlags_OpenOnArrow;
                    ImGui::SetNextItemOpen(tree_.isOpen(row), ImGuiCond_Always);
                } else {
                    flags |= ImGuiTreeNodeFlags_Leaf;
                }
                const float nameRoom = ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing();
                const ImVec2 nameStart = ImGui::GetCursorScreenPos();
                ImGui::TreeNodeEx("##tune", flags, "%s", text.name.c_str());
                if (opens && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                    // A double-click's first click opened (or closed) it; its second
                    // leaves it open rather than closing it again.
                    (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) ? tuneOpened : tuneToggled) = row;
                }
                // The marks go in the arrow's space, which a tune without subtunes doesn't
                // use; with an arrow, in the indent in front of it.
                const float markLeft = opens ? nameStart.x - indent : nameStart.x;
                const float markWidth = opens ? indent : ImGui::GetTreeNodeToLabelSpacing();
                // Its colour marker (#369): a dot, or the play mark in its colour. A tune
                // with subtunes has no play mark: it's the playing subtune's row that gets
                // one, and the playing colour says the tune plays (user decision
                // 2026-10-25; next to the arrow the mark looked like a second arrow).
                const auto color = libraryMarkerColor(*library_, tune.md5);
                if (playing && !opens) {
                    widgets::drawPlayMark(markLeft, markWidth, nameStart.y, color);
                } else if (heard && !opens) {
                    drawHeardElsewhereMark(markLeft, markWidth, nameStart.y, color);
                } else if (color) {
                    widgets::drawMarkerDot(markLeft, markWidth, nameStart.y, *color);
                }
                // A small heart after the name when any of its subtunes is liked, then
                // the cover icon when STIL says it covers another tune (#376).
                float afterName = nameStart.x + ImGui::GetTreeNodeToLabelSpacing() +
                                  std::min(ImGui::CalcTextSize(text.name.c_str()).x, nameRoom) +
                                  ImGui::GetStyle().ItemInnerSpacing.x;
                if (tree_.liked() != nullptr && tree_.liked()->likedCount(tune.md5) > 0) {
                    const float size = ImGui::GetTextLineHeight() * 0.6f;
                    widgets::drawHeart(ImGui::GetWindowDrawList(),
                                       ImVec2(afterName + size * 0.5f, nameStart.y + ImGui::GetTextLineHeight() * 0.5f),
                                       size, widgets::likedColor(), true);
                    afterName += size + ImGui::GetStyle().ItemInnerSpacing.x;
                }
                // A tune with several subtunes has it on the subtunes that are covers.
                if (library_->markCovers && text.covers != 0 && tune.songs <= 1) {
                    coverMark(afterName, nameStart.y,
                              nameStart.x + ImGui::GetTreeNodeToLabelSpacing() + nameRoom,
                              subtuneName(&index, tune.md5, tune.path, 1));
                }
                if (dimName && !playing) {
                    ImGui::PopStyleColor();
                }
                bool cut = ImGui::CalcTextSize(text.name.c_str()).x > nameRoom;
                const bool hovered =
                    ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_Stationary);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
                    ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    clicked = r;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    activated = r;
                }
                if (scrollRow == r) {
                    ImGui::ScrollToItem(scrollFlags);
                }
                if (menuTune_ == row.item) {
                    ImGui::OpenPopup("menu");
                    menuTune_.reset();
                }
                if (ImGui::BeginPopupContextItem("menu")) {
                    if (!menuSubmenu_.empty()) {
                        ImGui::OpenPopup(std::exchange(menuSubmenu_, {}).c_str());
                    }
                    drawTuneMenu(row.item, commands);
                    ImGui::EndPopup();
                }
                dragTunes([&] { return std::vector<PlaylistEntry>{playlistEntry(index, row.item, 0)}; },
                          text.name.c_str());
                if (ImGui::TableNextColumn()) {
                    cut = cut || ImGui::CalcTextSize(text.author.c_str()).x > ImGui::GetContentRegionAvail().x;
                    if (isUnknownText(text.author)) {
                        widgets::textDim(text.author);
                    } else {
                        ImGui::TextUnformatted(text.author.c_str());
                    }
                }
                if (ImGui::TableNextColumn()) {
                    textRight(text.songs);
                }
                if (ImGui::TableNextColumn()) {
                    // The user's own for the start subtune (#143): marked.
                    const auto mine = library_->userLengths
                                          ? library_->userLengths->lengthMs(tune.md5, tune.startSong)
                                          : std::nullopt;
                    if (mine) {
                        textRight(formatTime(*mine) + "*");
                        widgets::setItemTooltip("%s", lengthOverrideNote(std::nullopt, mine,
                                                                       index.lengthMs(tune, tune.startSong),
                                                                       library_->defaultSongLengthMs)
                                                        .c_str());
                    } else {
                        textRight(text.length);
                    }
                }
                if (ImGui::TableNextColumn()) {
                    const TuneOverride* chosen =
                        library_->tuneOverrides ? library_->tuneOverrides->find(tune.md5) : nullptr;
                    const auto override = chosen != nullptr
                                              ? soundOverrideText(nullptr, chosen, library_->profiles.get(), text.chip)
                                              : std::nullopt;
                    if (override) {
                        // Chosen by the user: marked, with what the tune itself says.
                        ImGui::TextUnformatted((override->chip + "*").c_str());
                        widgets::setItemTooltip("%s", override->note.c_str());
                    } else {
                        widgets::chipCell(text.chip);
                    }
                }
                if (ImGui::TableNextColumn()) {
                    ImGui::TextUnformatted(yearText(tune.released).c_str());
                }
                if (ImGui::TableNextColumn()) {
                    textRight(sizeText(tune.bytes));
                }
                if (playing) {
                    widgets::popPlayingRow();
                }
                // The whole title and author, when the columns cut them short.
                if (hovered && cut && widgets::beginTooltip()) {
                    ImGui::TextUnformatted(text.name.c_str());
                    ImGui::TextUnformatted(text.author.c_str());
                    widgets::textDim(tune.released);
                    widgets::endTooltip();
                }
            }
            ImGui::PopID();
            ImGui::PopID();
        }
    }
    if (clipper.ItemsHeight > 0.0f) {
        pageRows_ = std::max(1, static_cast<int>(ImGui::GetWindowHeight() / clipper.ItemsHeight) - 2);
    }
    clipper.End();

    if (toggled) {
        tree_.setOpen(*toggled, !tree_.isOpen(*toggled));
    }
    if (playlistsToggled_) {
        playlistsToggled_ = false;
        const BrowserRow folder{BrowserRow::Kind::PlaylistsFolder, 0, 0};
        tree_.setOpen(folder, !tree_.isOpen(folder));
    }
    if (likedToggled) {
        const BrowserRow folder{BrowserRow::Kind::LikedFolder, 1, 0};
        tree_.setOpen(folder, !tree_.isOpen(folder));
    }
    if (playlistToggled) {
        tree_.setOpen(*playlistToggled, !tree_.isOpen(*playlistToggled));
    }
    if (tuneToggled) {
        tree_.setOpen(*tuneToggled, !tree_.isOpen(*tuneToggled));
    }
    if (tuneOpened) {
        tree_.setOpen(*tuneOpened, true);
    }
    if (clicked) {
        select(*clicked, selection);
    }
    if (activated) {
        activate(*activated, commands);
    }
}

void BrowserPanel::drawStatus(const LibraryView& library, Commands& commands)
{
    const library::LibraryStatus* status = library.status;
    const auto& index = library.index;
    std::string text;
    float progress = -1.0f;
    if (status != nullptr) {
        switch (status->activity) {
        case library::LibraryActivity::Idle:
            break;
        case library::LibraryActivity::Loading:
            text = "Loading the library\xE2\x80\xA6";
            break;
        case library::LibraryActivity::Checking:
            text = "Looking for changes in the collection: " + grouped(status->foldersChecked) +
                   " folders\xE2\x80\xA6";
            break;
        case library::LibraryActivity::Reading:
            text = "Reading tunes: " + grouped(status->filesRead) + " of " +
                   grouped(status->filesToRead);
            if (status->filesToRead > 0) {
                progress = static_cast<float>(status->filesRead) /
                           static_cast<float>(status->filesToRead);
            }
            break;
        case library::LibraryActivity::Indexing:
            text = "Indexing\xE2\x80\xA6";
            break;
        case library::LibraryActivity::Saving:
            text = "Saving the index\xE2\x80\xA6";
            break;
        }
    }
    if (status == nullptr && index == nullptr) {
        text = "Loading the library\xE2\x80\xA6"; // the app hasn't started it yet
    }
    if (progress >= 0.0f) {
        ImGui::ProgressBar(progress, ImVec2(-FLT_MIN, 0.0f), text.c_str());
        return;
    }
    if (!text.empty()) {
        widgets::textDim(text);
        return;
    }
    if (index == nullptr) {
        return;
    }
    if (tree_.filtering()) {
        text = grouped(tree_.filter()->tunes.size()) + " of " + grouped(index->size()) +
               (index->size() == 1 ? " tune" : " tunes");
        if (library.filterBusy) {
            text += "\xE2\x80\xA6";
        }
    } else {
        text = grouped(index->size()) + (index->size() == 1 ? " tune" : " tunes");
        if (index->hvscVersion() != 0) {
            text += " \xC2\xB7 HVSC #" + std::to_string(index->hvscVersion());
        }
    }
    widgets::textDim(text);
    if (index->mode() == library::IndexMode::SongLengthsOnly) {
        ImGui::SameLine();
        widgets::textDim("\xC2\xB7 from Songlengths.md5 only");
        widgets::setItemTooltip("Without the collection, tunes can be browsed but not played: "
                              "choose HVSC's C64Music folder in Settings to play them");
    }
    if (status != nullptr && !status->problems.empty()) {
        ImGui::SameLine();
        const std::string problems = status->problems.size() == 1
                                         ? std::string("1 problem")
                                         : std::to_string(status->problems.size()) + " problems";
        ImGui::TextColored(widgets::errorColor(), "%s", problems.c_str());
        // Where they're mended: the HVSC window for the collection's folder (another
        // folder, or the download into it), Settings for the other sources.
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                (library.hvscFolderSet ? commands.openHvsc : commands.openSettings) = true;
            }
        }
        if (widgets::beginItemTooltip()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
            for (const std::string& problem : status->problems) {
                ImGui::BulletText("%s", problem.c_str());
            }
            widgets::textDim(library.hvscFolderSet ? "Click to open the HVSC window" : "Click to open Settings");
            ImGui::PopTextWrapPos();
            widgets::endTooltip();
        }
    }
}

void BrowserPanel::draw(bool* open, const LibraryView& library, const PlayerSnapshot& player,
                        SelectionModel& selection, Commands& commands)
{
    // A tab behind another (Search, by default) draws nothing, so a reveal would wait for
    // the user to click the tab: bring it to the front instead.
    if ((pendingReveal_ && library.index != nullptr) || std::exchange(frontRequested_, false)) {
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(browserPanelName, open)) {
        ImGui::End();
        return;
    }
    library_ = &library;
    player_ = &player;
    appearing_ = ImGui::IsWindowAppearing();
    {
        // The Playlists folder's playlists (Liked Songs has its own row), by name.
        std::vector<std::string> ids;
        std::vector<std::uint32_t> sizes;
        for (const PlaylistItem& item : library.playlists) {
            if (!item.liked()) {
                ids.push_back(item.id);
                sizes.push_back(item.playlist ? static_cast<std::uint32_t>(item.playlist->entries.size()) : 0);
            }
        }
        tree_.setPlaylists(std::move(ids), std::move(sizes));
    }

    if (library.index != tree_.index()) {
        rowTexts_.clear();
        tree_.setIndex(library.index);
        selectionGeneration_ = ~std::uint64_t{0}; // the tune numbers changed
    }
    tree_.setFilter(filterText_[0] != '\0' ? library.filter : nullptr);
    tree_.setLiked(library.liked);
    if (const std::string shown = tree_.filtering() ? tree_.filter()->text : std::string();
        shown != shownFilter_) {
        // Other rows: keep the selection in view if it's still there, else start at the top.
        shownFilter_ = shown;
        if (cursor_ && tree_.findRow(*cursor_)) {
            scrollToCursor_ = true;
            centreCursor_ = true;
        } else {
            scrollToTop_ = true;
        }
    }
    if (player.tune != playingTune_) {
        playingTune_ = player.tune;
        playingMd5_ = playingTune_ ? library::Md5::fromHex(playingTune_->md5) : std::nullopt;
        // A new tune playing, when the Browser follows playback (#407): HVSC's copy.
        if (library.browserFollowsPlayback && playingMd5_ && tree_.index() != nullptr) {
            if (const auto tunes = tree_.index()->findMd5(*playingMd5_); !tunes.empty()) {
                follow(tunes.front());
            }
        }
    }
    playingSubtune_ = player.subtune;
    marking_ = marksPlaying(player);
    playingList_ = library.playingList;
    syncSelection(selection);
    if (pendingReveal_ && tree_.index() != nullptr) {
        if (tree_.filtering() && !tree_.filter()->contains(*pendingReveal_)) {
            // Hidden by the filter: show the whole tree again to get to it.
            filterText_[0] = '\0';
            commands.browserFilter = std::string();
            tree_.setFilter(nullptr);
        }
        if (const auto row = tree_.revealTune(*pendingReveal_)) {
            select(*row, selection);
            scrollToCursor_ = true;
            centreCursor_ = true;
        }
        pendingReveal_.reset();
    }

    const bool empty = library.index == nullptr || library.index->empty();
    const bool busy = library.status != nullptr &&
                      library.status->activity != library::LibraryActivity::Idle;
    if (!library.configured && empty && !busy) {
        drawFirstRun(commands);
        ImGui::End();
        return;
    }

    // The filter box, and the gear menu after it (Refresh and following, #407).
    const float gearWidth = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - gearWidth - ImGui::GetStyle().ItemSpacing.x);
    if (focusFilter_) {
        ImGui::SetKeyboardFocusHere();
        focusFilter_ = false;
    }
    ImGui::SetNextItemAllowOverlap();
    bool filterEdited = ImGui::InputTextWithHint("##filter", "Filter by title, author or path",
                                                 filterText_.data(), filterText_.size(),
                                                 ImGuiInputTextFlags_EscapeClearsAll);
    // After the box, which stays the last item for the checks below.
    filterEdited = widgets::clearButton("##clearFilter", filterText_.data()) || filterEdited;
    if (filterEdited) {
        commands.browserFilter = std::string(filterText_.data());
    }
    const bool filterActive = ImGui::IsItemActive();
    // Down or Enter in the filter box goes to the list, to the first match.
    const bool toList = (filterActive && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ||
                        (ImGui::IsItemDeactivated() && (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                                        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)));
    ImGui::SameLine();
    const ListOptions options = listOptionsButton(library, busy);
    commands.refreshLibrary = commands.refreshLibrary || options.refresh;
    commands.rereadLibrary = commands.rereadLibrary || options.reread;
    if (options.browserFollowsSearch) {
        commands.browserFollowsSearch = options.browserFollowsSearch;
    }
    if (options.browserFollowsPlayback) {
        commands.browserFollowsPlayback = options.browserFollowsPlayback;
    }

    if (toList) {
        focusList_ = true;
        ImGui::ClearActiveID();
        if (!tree_.rows().empty()) {
            // The first tune, past the folders it's in.
            const auto rows = tree_.rows();
            std::size_t first = 0;
            while (first + 1 < rows.size() && rows[first].isFolder() &&
                   tree_.filtering()) {
                ++first;
            }
            select(first, selection);
            scrollToCursor_ = true;
        }
    } else if (!filterActive) {
        handleKeys(selection, commands);
    }

    // The status line is a progress bar while tunes are read, else a line of text.
    const bool progressBar = library.status != nullptr &&
                             library.status->activity == library::LibraryActivity::Reading;
    const float footer = widgets::statusLineHeight(progressBar);
    if (empty) {
        // The first scan, or nothing found: the status says which.
        ImGui::Spacing();
        if (!busy && library.index != nullptr) {
            widgets::textDim(library.index->mode() == library::IndexMode::Empty
                                 ? "No tunes found."
                                 : "No tunes.");
        }
    } else {
        // Sortable (#375, user decision 2026-10-24): a column's order for each folder's
        // tunes, folders first by name; a third click goes back to the collection's order.
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoPadOuterX |
                                          ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
        const ImVec2 size(0.0f, std::max(ImGui::GetContentRegionAvail().y - footer, footer));
        if (ImGui::BeginTable("tree", 7, flags, size)) {
            const float digit = ImGui::CalcTextSize("0").x;
            ImGui::TableSetupScrollFreeze(0, 1);
            using library::SortKey;
            const auto id = [](SortKey key) { return static_cast<ImGuiID>(key); };
            // Names get most of the room: in an author's folder the Author column says the
            // same on every row, and a cut author or title shows whole in the row's tooltip.
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch |
                                                ImGuiTableColumnFlags_NoHide, 3.4f, id(SortKey::Title));
            ImGui::TableSetupColumn("Author", ImGuiTableColumnFlags_WidthStretch, 1.2f, id(SortKey::Author));
            ImGui::TableSetupColumn("Songs", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
                                    std::max(ImGui::CalcTextSize("Songs").x, digit * 3.0f), id(SortKey::Subtunes));
            ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
                                    std::max(ImGui::CalcTextSize("Length").x, digit * 5.5f), id(SortKey::Length));
            ImGui::TableSetupColumn("Chip", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::CalcTextSize("2\xC3\x97 6581").x, id(SortKey::Chip));
            // Hidden until the header's menu shows it; last, as the table keeps its columns
            // by their place.
            ImGui::TableSetupColumn("Year", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide,
                                    ImGui::CalcTextSize("1989").x, id(SortKey::Year));
            // A sample tune stands out by its size (#389).
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide |
                                                ImGuiTableColumnFlags_PreferSortDescending,
                                    ImGui::CalcTextSize("63.9 KB").x, id(SortKey::Size));
            ImGui::TableHeadersRow();
            if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs != nullptr && specs->SpecsDirty) {
                library::SearchSort sort;
                if (specs->SpecsCount > 0) {
                    sort.key = static_cast<SortKey>(specs->Specs[0].ColumnUserID);
                    sort.descending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
                }
                tree_.setSort(sort);
                specs->SpecsDirty = false;
            }
            if (focusList_) {
                ImGui::SetWindowFocus();
                focusList_ = false;
            }
            if (restoreOwnRow_) {
                restoreOwnRow_ = false;
                std::optional<std::size_t> row = ownRow_ ? tree_.findRow(*ownRow_) : std::nullopt;
                if (!row && !tree_.rows().empty()) {
                    row = 0;
                }
                if (row) {
                    select(*row, selection);
                    scrollToCursor_ = true;
                }
            }
            if (scrollToTop_) {
                ImGui::SetScrollY(0.0f);
                scrollToTop_ = false;
            }
            drawRows(selection, commands);
            ImGui::EndTable();
        }
        widgets::statusLineStart();
    }
    drawStatus(library, commands);
    widgets::statusLineEnd();
    ImGui::End();
}

} // namespace flipsid::ui
