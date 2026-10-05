// SPDX-License-Identifier: GPL-2.0-or-later
//
// The top bar (DESIGN §5): the transport, the play modes, a display of what plays in the
// manner of a hi-fi's LCD, the volume, and a seek bar across the window. It's fixed rather
// than a dockable panel: a layout without it would have no way to play.

#include "widgets.h"

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>
#include <imgui_internal.h> // BeginViewportSideBar(), RenderTextEllipsis()

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace flipsid::ui {
namespace {

using widgets::Icon;

// The display: darker than the panels, with its time in a phosphor green.
constexpr ImVec4 displayBackground{0.045f, 0.050f, 0.055f, 1.0f};
constexpr ImVec4 displayDigits{0.55f, 0.93f, 0.82f, 1.0f};
constexpr float timeFontSize = titleFontSize * 1.45f;

// The widest `ms` can get as m:ss in its number of digits, so what's laid out around the
// time doesn't move as it counts.
std::string widestTime(std::uint64_t ms)
{
    std::string text = formatTime(ms);
    std::replace_if(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }, '8');
    return text;
}

// One line of the display, cut with an ellipsis at maxX. Returns whether it was cut.
bool displayLine(ImVec2 at, float maxX, const std::string& text, ImU32 color)
{
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at, ImVec2(maxX, at.y + size.y), maxX,
                              text.c_str(), nullptr, &size);
    ImGui::PopStyleColor();
    return at.x + size.x > maxX;
}

// Line heights of the display's fonts, which set the bar's height.
struct DisplayMetrics {
    float heading = 0.0f; // the title's
    float body = 0.0f;
    float time = 0.0f;
    ImVec2 padding;

    float height() const { return std::round(padding.y * 2.0f + heading + body * 2.0f); }
};

DisplayMetrics displayMetrics()
{
    DisplayMetrics m;
    m.body = ImGui::GetTextLineHeight();
    {
        ScopedFont font(fonts().semiBold, headingFontSize);
        m.heading = ImGui::GetTextLineHeight();
    }
    {
        ScopedFont font(fonts().mono, timeFontSize);
        m.time = ImGui::GetTextLineHeight();
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    m.padding = ImVec2(std::round(style.FramePadding.x * 1.5f), std::round(style.FramePadding.y * 1.5f));
    return m;
}

} // namespace

void MainWindow::drawTopBar(const PlayerSnapshot& player, const LibraryView& library,
                            Commands& commands)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const DisplayMetrics metrics = displayMetrics();
    const float displayHeight = metrics.height();
    const float seekHeight = std::round(ImGui::GetFrameHeight() * 1.4f);
    const float barHeight =
        std::round(style.WindowPadding.y * 2.0f + displayHeight + style.ItemSpacing.y + seekHeight);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_NoScrollWithMouse |
                                       ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::BeginViewportSideBar(topBarName, ImGui::GetMainViewport(), ImGuiDir_Up, barHeight,
                                     flags)) {
        ImGui::End();
        return;
    }

    const bool loaded = player.tune != nullptr;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float right = origin.x + ImGui::GetContentRegionAvail().x;
    const float middle = origin.y + displayHeight * 0.5f;
    const float tight = std::round(style.ItemSpacing.x * 0.5f);
    const float group = std::round(style.ItemSpacing.x * 2.0f);
    const float button = std::round(ImGui::GetFrameHeight() * 1.6f);
    const ImVec2 transportSize(std::round(button * 1.25f), button);
    const ImVec2 modeSize(std::round(ImGui::GetFrameHeight() * 1.4f), ImGui::GetFrameHeight());
    const float sliderWidth = std::round(ImGui::GetFontSize() * 5.5f);

    // What fits, the display first: in a narrow window the volume goes (it's in Output
    // too), then the modes.
    const float transportWidth = transportSize.x * 4.0f + tight * 3.0f;
    const float modesWidth = modeSize.x * 5.0f + tight * 4.0f;
    const float volumeWidth = modeSize.x + tight + sliderWidth;
    const float minDisplay = ImGui::GetFontSize() * 18.0f;
    const float room = right - origin.x;
    const bool showVolume = room >= transportWidth + modesWidth + volumeWidth + group * 3.0f + minDisplay;
    const bool showModes = room >= transportWidth + modesWidth + group * 2.0f + minDisplay * 0.6f;

    float x = origin.x;
    // Moves to the next control of `size`, centred on the display's height.
    const auto place = [&](ImVec2 size, float before) {
        x += before;
        ImGui::SetCursorScreenPos(ImVec2(x, std::round(middle - size.y * 0.5f)));
        x += size.x;
    };

    ImGui::BeginDisabled(!loaded);
    // Playing the playlist, they step through it; the subtunes stay Left and Right's.
    const bool inPlaylist = library.playingList == PlayList::Playlist;
    place(transportSize, 0.0f);
    if (widgets::iconButton("##previous", Icon::Previous, transportSize,
                            inPlaylist ? "Previous in the playlist" : "Previous subtune (Left)")) {
        (inPlaylist ? commands.previousEntry : commands.previousSubtune) = true;
    }
    const bool playing = player.state == PlayState::Playing;
    place(transportSize, tight);
    if (widgets::iconButton("##playpause", playing ? Icon::Pause : Icon::Play, transportSize,
                            playing ? "Pause (Space)" : "Play (Space)")) {
        commands.playPause = true;
    }
    place(transportSize, tight);
    if (widgets::iconButton("##stop", Icon::Stop, transportSize, "Stop (Esc)") &&
        player.state != PlayState::Stopped) {
        commands.stop = true;
    }
    place(transportSize, tight);
    if (widgets::iconButton("##next", Icon::Next, transportSize,
                            inPlaylist ? "Next in the playlist" : "Next subtune (Right)")) {
        (inPlaylist ? commands.nextEntry : commands.nextSubtune) = true;
    }
    ImGui::EndDisabled();

    // How tunes and the playlist play: modes, so they work without a tune too.
    if (showModes) {
        PlayModes modes = library.playModes;
        place(modeSize, group);
        if (widgets::iconButton("##shuffle", Icon::Shuffle, modeSize,
                                modes.shuffle ? "Shuffle is on" : "Shuffle the playlist",
                                modes.shuffle)) {
            modes.shuffle = !modes.shuffle;
        }
        const char* repeatTip = modes.repeat == RepeatMode::Off ? "Repeat: off (click for all)"
                                : modes.repeat == RepeatMode::All ? "Repeat: all (click for one)"
                                                                  : "Repeat: this one (click for off)";
        place(modeSize, tight);
        if (widgets::iconButton("##repeat", modes.repeat == RepeatMode::One ? Icon::RepeatOne : Icon::Repeat,
                                modeSize, repeatTip, modes.repeat != RepeatMode::Off)) {
            modes.repeat = modes.repeat == RepeatMode::Off ? RepeatMode::All
                           : modes.repeat == RepeatMode::All ? RepeatMode::One
                                                             : RepeatMode::Off;
        }
        place(modeSize, tight);
        if (widgets::iconButton("##stopafter", Icon::StopAfter, modeSize,
                                modes.stopAfterCurrent ? "Stops after this entry"
                                                       : "Stop after this entry",
                                modes.stopAfterCurrent)) {
            modes.stopAfterCurrent = !modes.stopAfterCurrent;
        }
        place(modeSize, tight);
        if (widgets::iconButton("##allsubtunes", Icon::AllSubtunes, modeSize,
                                modes.allSubtunes
                                    ? "All subtunes: a whole tune plays all its subtunes in turn"
                                    : "All subtunes: off, a whole tune plays only its start "
                                      "subtune",
                                modes.allSubtunes)) {
            modes.allSubtunes = !modes.allSubtunes;
        }
        if (modes != library.playModes) {
            commands.playModes = modes;
        }
        const bool forever = player.songEnd.playForever;
        place(modeSize, tight);
        if (widgets::iconButton("##forever", Icon::Forever, modeSize,
                                forever ? "Play forever is on: tunes don't end (F)"
                                        : "Play forever (F): tunes don't end at their length or "
                                          "on silence",
                                forever)) {
            commands.playForever = !forever;
        }
    }

    const float displayRight = showVolume ? right - volumeWidth - group : right;
    drawDisplay(player, ImVec2(x + group, origin.y), ImVec2(displayRight, origin.y + displayHeight),
                commands);

    if (showVolume) {
        x = displayRight;
        place(modeSize, group);
        if (widgets::iconButton("##mute", player.muted ? Icon::SpeakerMuted : Icon::Speaker, modeSize,
                                player.muted ? "Unmute" : "Mute", player.muted)) {
            commands.muted = !player.muted;
        }
        place(ImVec2(sliderWidth, ImGui::GetFrameHeight()), tight);
        float db = dbFromGain(player.volume);
        ImGui::SetNextItemWidth(sliderWidth);
        // Volume is cheap to change, so it applies while dragging.
        if (ImGui::SliderFloat("##volume", &db, minVolumeDb, maxVolumeDb, "%.0f dB",
                               ImGuiSliderFlags_AlwaysClamp)) {
            commands.volume = gainFromDb(db);
        }
        ImGui::SetItemTooltip("Volume (%s+click to type a value)", widgets::commandKeyName());
    }

    // Under it all, as wide as the window: the control aimed at most, and the more points
    // it has, the finer the seeks.
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + displayHeight + style.ItemSpacing.y));
    // Where a seek is going (sent and not heard yet, or being worked on) shows at once.
    std::optional<std::uint64_t> target = pendingSeekMs_;
    if (!target && player.activity == PlayerActivity::Seeking) {
        target = player.seekTargetMs;
    }
    // Played on past its length (play forever): full.
    const std::uint64_t range = std::max<std::uint64_t>(player.lengthMs, player.positionMs);
    if (const auto seek = widgets::seekBar("seekbar", player.positionMs, range, target, loaded,
                                           seekHeight)) {
        commands.seekMs = *seek;
        pendingSeekMs_ = *seek;
    }
    ImGui::End();
}

void MainWindow::drawDisplay(const PlayerSnapshot& player, const ImVec2& min, const ImVec2& max,
                             Commands& commands)
{
    if (max.x - min.x < 1.0f) {
        return;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    const DisplayMetrics metrics = displayMetrics();
    const ImVec2 pad = metrics.padding;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float rounding = style.FrameRounding * 2.0f;
    draw->AddRectFilled(min, max, ImGui::GetColorU32(displayBackground), rounding);
    draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Border), rounding);
    draw->PushClipRect(min, max, true);

    const TuneInfo* tune = player.tune.get();
    const bool loaded = tune != nullptr;
    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dimColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float height = max.y - min.y;

    // Right: the time, big, and under it the length or what's going on.
    std::string under;
    if (player.activity == PlayerActivity::Seeking) {
        char text[64];
        std::snprintf(text, sizeof(text), "seeking to %s, %.0f %%",
                      formatTime(player.seekTargetMs).c_str(),
                      static_cast<double>(player.activityProgress) * 100.0);
        under = text;
    } else if (player.activity == PlayerActivity::Loading) {
        under = "loading\xE2\x80\xA6";
    } else if (loaded && player.lengthMs > 0) {
        under = "of " + formatTime(player.lengthMs);
        if (player.songEnd.playForever) {
            under += ", forever";
        } else if (player.lengthSource == LengthSource::Default) {
            under += ", default";
        }
    }
    const std::string time = formatTime(player.positionMs);
    float timeWidth = 0.0f;
    {
        ScopedFont font(fonts().mono, timeFontSize);
        timeWidth = ImGui::CalcTextSize(
            widestTime(std::max<std::uint64_t>(player.lengthMs, player.positionMs)).c_str()).x;
    }
    const float underWidth = ImGui::CalcTextSize(under.c_str()).x;
    const float timeBlock = std::max(timeWidth, underWidth);
    const float timeRight = max.x - pad.x;
    const float timeLeft = timeRight - timeBlock;
    const float timeTop = std::round(min.y + (height - metrics.time - metrics.body) * 0.5f);
    {
        ImGui::SetCursorScreenPos(ImVec2(timeLeft, timeTop));
        ImGui::BeginDisabled(!loaded);
        if (ImGui::InvisibleButton("##time", ImVec2(timeBlock, metrics.time + metrics.body))) {
            ImGui::OpenPopup("##goto");
        }
        ImGui::SetItemTooltip("Click to go to a time");
        ImGui::EndDisabled();
        ScopedFont font(fonts().mono, timeFontSize);
        const ImVec4 digits = loaded ? displayDigits : style.Colors[ImGuiCol_TextDisabled];
        draw->AddText(ImVec2(timeRight - ImGui::CalcTextSize(time.c_str()).x, timeTop),
                      ImGui::GetColorU32(digits), time.c_str());
    }
    draw->AddText(ImVec2(timeRight - underWidth, timeTop + metrics.time), dimColor, under.c_str());

    // Middle: the subtune, "#4 / 9", which picks another when there are several.
    float textRight = timeLeft - pad.x * 2.0f;
    if (loaded) {
        const std::uint32_t count = tune->subtunes;
        char number[16];
        char of[16];
        std::snprintf(number, sizeof(number), "#%u", player.subtune);
        std::snprintf(of, sizeof(of), " / %u", count);
        // Laid out for the widest number the tune has, so the title's room doesn't change
        // with the subtune.
        char widest[16];
        std::snprintf(widest, sizeof(widest), "#%u", count);
        std::string note;
        std::string noteTip;
        // Until the tune is heard, player.subtune may still be the last tune's.
        if (const SubtuneNote named = player.tuneHeard ? fileNameSubtuneNote(*tune, player.subtune)
                                                       : SubtuneNote{};
            !named.note.empty()) {
            note = named.note;
            noteTip = "\n" + named.tooltip;
        } else if (count > 1 && tune->startSubtune != player.subtune) {
            note = "start #" + std::to_string(tune->startSubtune);
        }
        float numberWidth = 0.0f;
        float ofWidth = 0.0f;
        float numberHeight = 0.0f;
        {
            ScopedFont font(fonts().semiBold, headingFontSize);
            numberWidth = std::max(ImGui::CalcTextSize(widest).x, ImGui::CalcTextSize(number).x);
            numberHeight = ImGui::GetTextLineHeight();
        }
        ofWidth = ImGui::CalcTextSize(of).x;
        const float noteWidth = ImGui::CalcTextSize(note.c_str()).x;
        const float blockWidth = std::max(numberWidth + ofWidth, noteWidth);
        const float blockLeft = textRight - blockWidth;
        // Not when the window is too narrow for the title too.
        if (blockLeft > min.x + pad.x + ImGui::GetFontSize() * 6.0f) {
            const float blockHeight = numberHeight + (note.empty() ? 0.0f : metrics.body);
            const float top = std::round(min.y + (height - blockHeight) * 0.5f);
            const ImVec2 at(blockLeft, top);
            ImGui::SetCursorScreenPos(ImVec2(at.x - pad.x * 0.5f, at.y - pad.y * 0.5f));
            const ImVec2 size(blockWidth + pad.x, blockHeight + pad.y);
            ImGui::BeginDisabled(count < 2);
            if (ImGui::InvisibleButton("##subtune", size)) {
                ImGui::OpenPopup("##subtunes");
            }
            ImGui::EndDisabled();
            if (count > 1 && ImGui::IsItemHovered()) {
                draw->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                    ImGui::GetColorU32(ImGuiCol_FrameBgHovered), style.FrameRounding);
            }
            ImGui::SetItemTooltip("Subtune %u of %u%s%s", player.subtune, count,
                                  count > 1 ? ". Click to pick another (Left, Right)" : "",
                                  noteTip.c_str());
            {
                ScopedFont font(fonts().semiBold, headingFontSize);
                draw->AddText(at, textColor, number);
            }
            const float numberShown = [&] {
                ScopedFont font(fonts().semiBold, headingFontSize);
                return ImGui::CalcTextSize(number).x;
            }();
            // On the number's baseline: the fonts' line heights differ.
            draw->AddText(ImVec2(at.x + numberShown, at.y + numberHeight - metrics.body), dimColor, of);
            if (!note.empty()) {
                draw->AddText(ImVec2(at.x, at.y + numberHeight), dimColor, note.c_str());
            }
            textRight = blockLeft - pad.x * 2.0f;
        }
    }

    // Left: the title, author and release.
    const float left = min.x + pad.x;
    const float top = std::round(min.y + (height - metrics.heading - metrics.body * 2.0f) * 0.5f);
    bool cut = false;
    {
        ScopedFont font(fonts().semiBold, headingFontSize);
        cut = displayLine(ImVec2(left, top), textRight, loaded ? tune->title : "Nothing playing",
                          loaded ? textColor : dimColor) || cut;
    }
    if (loaded) {
        cut = displayLine(ImVec2(left, top + metrics.heading), textRight, tune->author, textColor) || cut;
        cut = displayLine(ImVec2(left, top + metrics.heading + metrics.body), textRight,
                          tune->released, dimColor) || cut;
        if (cut && ImGui::IsMouseHoveringRect(ImVec2(left, min.y), ImVec2(textRight, max.y)) &&
            ImGui::IsWindowHovered()) {
            ImGui::SetTooltip("%s\n%s\n%s", tune->title.c_str(), tune->author.c_str(),
                              tune->released.c_str());
        }
    } else {
        displayLine(ImVec2(left, top + metrics.heading), textRight,
                    std::string("Open a tune (") + widgets::shortcutLabel('O') +
                        "), or pick one in the Browser or the Playlist",
                    dimColor);
    }
    draw->PopClipRect();

    if (ImGui::BeginPopup("##subtunes")) {
        const std::uint32_t count = loaded ? tune->subtunes : 0;
        // The file name's subtune, when the tune has it (#208).
        const std::uint32_t named = loaded && tune->request.source == SubtuneSource::FileName &&
                                            tune->requestInRange()
                                        ? tune->request.subtune
                                        : 0;
        for (std::uint32_t i = 1; i <= count; ++i) {
            char label[64];
            const bool known = player.lengths && i <= player.lengths->size();
            const bool start = i == tune->startSubtune;
            const char* note = start && i == named ? "  (start, file name)"
                               : start             ? "  (start)"
                               : i == named        ? "  (file name)"
                                                   : "";
            std::snprintf(label, sizeof(label), "#%u   %s%s", i,
                          known ? formatTime((*player.lengths)[i - 1].ms).c_str() : "", note);
            const bool selected = i == player.subtune;
            if (ImGui::Selectable(label, selected) && !selected) {
                commands.subtune = i;
            }
            if (selected && ImGui::IsWindowAppearing()) {
                ImGui::SetScrollHereY();
            }
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("##goto")) {
        if (ImGui::IsWindowAppearing()) {
            goToText_.fill('\0');
            goToInvalid_ = false;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        const bool entered =
            ImGui::InputTextWithHint("##goto", "m:ss", goToText_.data(), goToText_.size(),
                                     ImGuiInputTextFlags_EnterReturnsTrue |
                                         ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemEdited()) {
            goToInvalid_ = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Go") || entered) {
            if (const auto ms = parseTime(goToText_.data())) {
                commands.seekMs = *ms;
                pendingSeekMs_ = *ms;
                ImGui::CloseCurrentPopup();
            } else {
                goToInvalid_ = true;
            }
        }
        if (goToInvalid_) {
            ImGui::TextColored(widgets::errorColor(), "Try m:ss, e.g. 1:30");
        }
        if (ImGui::Button("\xE2\x88\x92" "10 s")) { // minus sign
            seekBy(player, -10'000, commands);
        }
        ImGui::SetItemTooltip("Back 10 seconds (Shift+Left)");
        ImGui::SameLine();
        if (ImGui::Button("+10 s")) {
            seekBy(player, 10'000, commands);
        }
        ImGui::SetItemTooltip("Forward 10 seconds (Shift+Right)");
        ImGui::EndPopup();
    }
}

} // namespace flipsid::ui
