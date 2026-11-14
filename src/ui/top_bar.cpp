// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The top bar (DESIGN §5): the transport, the play modes, a display of what plays in the
// manner of a hi-fi's LCD, the volume, and a seek bar across the window. It's fixed rather
// than a dockable panel: a layout without it would have no way to play.

#include "widgets.h"

#include <flipsid/player/song_end.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/main_window.h>
#include <flipsid/ui/theme.h>

#include <imgui.h>
#include <imgui_internal.h> // BeginViewportSideBar(), RenderTextEllipsis()

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace flipsid::ui {
namespace {

using widgets::Icon;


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
        ScopedFont font(fonts().heading, fonts().headingSize);
        m.heading = ImGui::GetTextLineHeight();
    }
    {
        ScopedFont font(fonts().display, fonts().displaySize);
        m.time = ImGui::GetTextLineHeight();
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    m.padding = ImVec2(std::round(style.FramePadding.x * 1.5f), std::round(style.FramePadding.y * 1.5f));
    return m;
}

// The left block's rows: the transport and mode buttons, and the seek bar under them.
struct BlockMetrics {
    float button = 0.0f; // the transport buttons' height
    float seek = 0.0f;

    float height() const { return button + ImGui::GetStyle().ItemSpacing.y + seek; }
};

BlockMetrics blockMetrics()
{
    BlockMetrics m;
    m.button = std::round(ImGui::GetFrameHeight() * 1.3f);
    m.seek = std::round(ImGui::GetFrameHeight() * 1.1f);
    return m;
}

float contentHeight()
{
    return std::max(displayMetrics().height(), blockMetrics().height());
}

} // namespace

float MainWindow::topBarHeight() const
{
    return std::round(ImGui::GetStyle().WindowPadding.y * 2.0f + contentHeight());
}

void MainWindow::drawTopBar(const PlayerSnapshot& player, const LibraryView& library,
                            const ImVec2& pos, const ImVec2& size, Commands& commands)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    // A plain window rather than a viewport side bar: a side bar takes its room out of
    // the viewport's work area, and ImGui keeps tooltips and popups inside that area, so
    // the bar's own came up below it.
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoScrollWithMouse |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool open = ImGui::Begin(topBarName, nullptr, flags);
    ImGui::PopStyleVar(2);
    if (!open) {
        ImGui::End();
        return;
    }

    const bool loaded = player.tune != nullptr;
    const BlockMetrics block = blockMetrics();
    const float height = contentHeight();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float right = origin.x + ImGui::GetContentRegionAvail().x;
    const float tight = std::round(style.ItemSpacing.x * 0.5f);
    const float group = std::round(style.ItemSpacing.x * 2.0f);
    const ImVec2 transportSize(std::round(block.button * 1.25f), block.button);
    const ImVec2 modeSize(std::round(ImGui::GetFrameHeight() * 1.4f), ImGui::GetFrameHeight());
    const float sliderWidth = std::round(ImGui::GetFontSize() * 5.5f);

    // What fits: the display gets its own width, up to a point; in a narrow window the
    // volume goes first (it's in Output too), then the modes, and the display shrinks.
    const float transportWidth = transportSize.x * 4.0f + tight * 3.0f;
    const float modesWidth = modeSize.x * 5.0f + tight * 4.0f;
    const float volumeWidth = modeSize.x + tight + sliderWidth;
    const float displayWidth = std::round(ImGui::GetFontSize() * 34.0f);
    const float minDisplay = std::round(ImGui::GetFontSize() * 14.0f);
    const float room = right - origin.x;
    const bool showModes = room >= transportWidth + group + modesWidth + group + minDisplay;
    const float blockWidth = showModes ? transportWidth + group + modesWidth : transportWidth;
    const bool showVolume = room >= blockWidth + group + minDisplay + group + volumeWidth;
    const float displayRoom = room - blockWidth - group - (showVolume ? volumeWidth + group : 0.0f);
    const float display = std::max(1.0f, std::min(displayWidth, displayRoom));

    // The block's rows, centred on the bar's height.
    const float blockTop = std::round(origin.y + (height - block.height()) * 0.5f);
    const float buttonRow = blockTop + block.button * 0.5f;
    float x = origin.x;
    const auto place = [&](ImVec2 itemSize, float before, float middle) {
        x += before;
        ImGui::SetCursorScreenPos(ImVec2(x, std::round(middle - itemSize.y * 0.5f)));
        x += itemSize.x;
    };

    {
        ImGui::BeginDisabled(!loaded);
        const widgets::ScopedButtonColors transportColors(Color::TransportBg, Color::TransportBgHovered,
                                                          Color::TransportBgActive, Color::TransportFg);
        // Playing the playlist, they step through it; the subtunes stay Left and Right's.
        const bool inPlaylist = library.playingList == PlayList::Playlist;
        place(transportSize, 0.0f, buttonRow);
        char tip[48];
        std::snprintf(tip, sizeof(tip), inPlaylist ? "Previous in the playlist (%s+Left)" : "Previous subtune (Left, %s+Left)",
                      widgets::commandKeyName());
        if (widgets::iconButton("##previous", Icon::Previous, transportSize, tip)) {
            (inPlaylist ? commands.previousEntry : commands.previousSubtune) = true;
        }
        const bool playing = player.state == PlayState::Playing;
        place(transportSize, tight, buttonRow);
        // Ultimate devices can't pause (DESIGN §7.1): Stop is the way to end what they play.
        const bool noPause = playing && externalPlayback_;
        // Nothing loaded or stopped: Play goes on from where listening stopped in the tab in
        // front (#371), which the app offers only then.
        const bool resume = library.resume.has_value();
        if (resume && !loaded) {
            ImGui::EndDisabled();
        }
        ImGui::BeginDisabled(noPause);
        if (widgets::iconButton("##playpause", playing ? Icon::Pause : Icon::Play, transportSize,
                                noPause ? "Pausing is off while an Ultimate device plays: Stop "
                                          "ends it on the device too"
                                : resume  ? "Play from where you stopped in this playlist (Space)"
                                : playing ? "Pause (Space)"
                                          : "Play (Space)")) {
            if (resume) {
                commands.playEntry = Commands::EntryRef{library.resume->playlist, library.resume->row};
            } else {
                commands.playPause = true;
            }
        }
        ImGui::EndDisabled();
        if (resume && !loaded) {
            ImGui::BeginDisabled(true);
        }
        place(transportSize, tight, buttonRow);
        if (widgets::iconButton("##stop", Icon::Stop, transportSize, "Stop (Esc)") &&
            player.state != PlayState::Stopped) {
            commands.stop = true;
        }
        place(transportSize, tight, buttonRow);
        std::snprintf(tip, sizeof(tip), inPlaylist ? "Next in the playlist (%s+Right)" : "Next subtune (Right, %s+Right)",
                      widgets::commandKeyName());
        if (widgets::iconButton("##next", Icon::Next, transportSize, tip)) {
            (inPlaylist ? commands.nextEntry : commands.nextSubtune) = true;
        }
        ImGui::EndDisabled();
    }

    // How tunes and the playlist play: modes, so they work without a tune too.
    if (showModes) {
        const widgets::ScopedButtonColors modeColors(Color::ModesBg, Color::ModesBgHovered,
                                                     Color::ModesBgActive, Color::ModesFg);
        PlayModes modes = library.playModes;
        place(modeSize, group, buttonRow);
        if (widgets::iconButton("##shuffle", Icon::Shuffle, modeSize,
                                modes.shuffle ? "Shuffle is on" : "Shuffle the playlist",
                                modes.shuffle)) {
            modes.shuffle = !modes.shuffle;
        }
        const char* repeatTip = modes.repeat == RepeatMode::Off ? "Repeat: off (click for all)"
                                : modes.repeat == RepeatMode::All ? "Repeat: all (click for one)"
                                                                  : "Repeat: this one (click for off)";
        place(modeSize, tight, buttonRow);
        if (widgets::iconButton("##repeat", modes.repeat == RepeatMode::One ? Icon::RepeatOne : Icon::Repeat,
                                modeSize, repeatTip, modes.repeat != RepeatMode::Off)) {
            modes.repeat = modes.repeat == RepeatMode::Off ? RepeatMode::All
                           : modes.repeat == RepeatMode::All ? RepeatMode::One
                                                             : RepeatMode::Off;
        }
        place(modeSize, tight, buttonRow);
        if (widgets::iconButton("##stopafter", Icon::StopAfter, modeSize,
                                modes.stopAfterCurrent ? "Stops after this entry"
                                                       : "Stop after this entry",
                                modes.stopAfterCurrent)) {
            modes.stopAfterCurrent = !modes.stopAfterCurrent;
        }
        place(modeSize, tight, buttonRow);
        // Which of a whole tune's subtunes play, as Repeat goes round: just the songs
        // (no step when nothing is short enough to pass over), all of them, the start one.
        const std::uint32_t skipSeconds = library.skipShorterMs / 1000;
        const bool justSongs = modes.allSubtunes && modes.justSongs && skipSeconds != 0;
        char subtunesTip[200];
        if (justSongs) {
            std::snprintf(subtunesTip, sizeof(subtunesTip),
                          "Just songs: a tune's subtunes play in turn, without the sound effects and "
                          "jingles (shorter than %u s; Next and Previous pass over them too)\n"
                          "Click for all subtunes",
                          skipSeconds);
        } else if (modes.allSubtunes) {
            std::snprintf(subtunesTip, sizeof(subtunesTip),
                          "All subtunes: a tune's subtunes play in turn, sound effects and jingles "
                          "too\nClick for the start subtune only");
        } else {
            std::snprintf(subtunesTip, sizeof(subtunesTip),
                          "Start subtune only: a tune plays its start subtune\nClick for %s",
                          skipSeconds != 0 ? "just songs" : "all subtunes");
        }
        if (widgets::iconButton("##allsubtunes",
                                justSongs ? Icon::JustSongs
                                : modes.allSubtunes ? Icon::AllSubtunes
                                                    : Icon::StartSubtune,
                                modeSize, subtunesTip, modes.allSubtunes)) {
            if (justSongs) {
                modes.justSongs = false;
            } else if (modes.allSubtunes) {
                modes.allSubtunes = false;
            } else {
                modes.allSubtunes = true;
                modes.justSongs = true;
            }
        }
        if (modes != library.playModes) {
            commands.playModes = modes;
        }
        const bool forever = player.songEnd.playForever;
        place(modeSize, tight, buttonRow);
        if (widgets::iconButton("##forever", Icon::Forever, modeSize,
                                forever ? "Play forever is on: tunes don't end (F)"
                                        : "Play forever (F): tunes don't end at their length or "
                                          "on silence",
                                forever)) {
            commands.playForever = !forever;
        }
    }

    // Under the buttons, as wide as they are.
    ImGui::SetCursorScreenPos(ImVec2(origin.x, blockTop + block.button + style.ItemSpacing.y));
    // Where a seek is going (sent and not heard yet, or being worked on) shows at once.
    std::optional<std::uint64_t> target = pendingSeekMs_;
    if (!target && player.activity == PlayerActivity::Seeking) {
        target = player.seekTargetMs;
    }
    // Played on past its length (play forever): full.
    const std::uint64_t range = std::max<std::uint64_t>(player.lengthMs, player.positionMs);
    // An Ultimate device can't seek, so the emulation doesn't either (DESIGN §7.1).
    if (const auto seek = widgets::seekBar("seekbar", player.positionMs, range, target,
                                           loaded && !externalPlayback_, block.seek, blockWidth)) {
        commands.seekMs = *seek;
        pendingSeekMs_ = *seek;
    }

    const float displayLeft = origin.x + blockWidth + group;
    drawDisplay(player, library, ImVec2(displayLeft, origin.y),
                ImVec2(displayLeft + display, origin.y + height), commands);
    x = displayLeft + display;

    const float middle = origin.y + height * 0.5f;
    if (showVolume) {
        place(modeSize, group, middle);
        {
            const widgets::ScopedButtonColors muteColors(Color::MuteBg, Color::MuteBgHovered,
                                                         Color::MuteBgActive, Color::MuteFg);
            if (widgets::iconButton("##mute", player.muted ? Icon::SpeakerMuted : Icon::Speaker, modeSize,
                                    player.muted ? "Unmute" : "Mute", player.muted)) {
                commands.muted = !player.muted;
            }
        }
        place(ImVec2(sliderWidth, ImGui::GetFrameHeight()), tight, middle);
        float db = dbFromGain(player.volume);
        ImGui::SetNextItemWidth(sliderWidth);
        // Volume is cheap to change, so it applies while dragging.
        const widgets::ScopedVolumeColors volumeColors;
        if (ImGui::SliderFloat("##volume", &db, minVolumeDb, maxVolumeDb, "%.0f dB",
                               ImGuiSliderFlags_AlwaysClamp)) {
            commands.volume = gainFromDb(db);
        }
        widgets::setItemTooltip("Volume (%s+click to type a value)", widgets::commandKeyName());
    }

    // The user's banner after the volume, as high as the display, its aspect kept: at the
    // bar's right end when it fits, else right after the volume and cut at the window's
    // edge. The texture samples nearest pixels.
    if (banner_ != ImTextureID_Invalid && bannerHeight_ > 0) {
        // Edge to edge: the window's whole height, up to its right edge, over the padding.
        // Below the menu bar's line, though: a theme with framed controls has one there
        // (ImGui draws it with FrameBorderSize, half of it over this bar), and it would
        // cover the image's top.
        const ImVec2 window = ImGui::GetWindowPos();
        const ImVec2 windowSize = ImGui::GetWindowSize();
        const float line = std::ceil(style.FrameBorderSize * 0.5f);
        const float top = bannerEdgeToEdge_ ? window.y + line : origin.y;
        const float tall = bannerEdgeToEdge_ ? windowSize.y - line : height;
        const float end = bannerEdgeToEdge_ ? window.x + windowSize.x : right;
        const float bannerWidth = std::round(tall * static_cast<float>(bannerWidth_) /
                                             static_cast<float>(bannerHeight_));
        const float after = x + group;
        const ImVec2 at(after + bannerWidth <= end ? end - bannerWidth : after, top);
        if (at.x < end) {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(ImVec2(after, window.y), ImVec2(end, window.y + windowSize.y), false);
            // Nearest-pixel sampling for the image alone. The OpenGL backend binds a sampler
            // object of its own (linear), which overrides the texture's own filter, so it's
            // asked through ImGui's sampler callbacks, and back to linear after.
            const ImGuiPlatformIO& io = ImGui::GetPlatformIO();
            if (io.DrawCallback_SetSamplerNearest != nullptr) {
                draw->AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
            }
            draw->AddImage(banner_, at, ImVec2(at.x + bannerWidth, at.y + tall));
            if (io.DrawCallback_SetSamplerLinear != nullptr) {
                draw->AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
            }
            draw->PopClipRect();
        }
    }

    ImGui::End();
}

PlaylistEntry playingEntry(const PlayerSnapshot& player, const LibraryView& library)
{
    const TuneInfo& tune = *player.tune;
    const std::uint32_t subtune = player.subtune != 0 ? player.subtune : tune.startSubtune;
    const auto md5 = library::Md5::fromHex(tune.md5);
    if (md5 && library.index) {
        // The collection's tune, the one at the file that plays when it's there twice.
        const auto tunes = library.index->findMd5(*md5);
        for (const std::uint32_t t : tunes) {
            if (library.index->filePath(library.index->tune(t)) == std::filesystem::path(std::u8string(
                                                                       tune.path.begin(), tune.path.end()))) {
                return playlistEntry(*library.index, t, subtune);
            }
        }
        if (!tunes.empty()) {
            return playlistEntry(*library.index, tunes.front(), subtune);
        }
    }
    // A file outside the collection: as that file.
    PlaylistEntry entry;
    entry.md5 = md5.value_or(library::Md5{});
    entry.subtune = subtune;
    entry.file = tune.path;
    entry.title = tune.title;
    entry.author = tune.author;
    return entry;
}

void MainWindow::drawDisplay(const PlayerSnapshot& player, const LibraryView& library,
                             const ImVec2& min, const ImVec2& max, Commands& commands)
{
    if (max.x - min.x < 1.0f) {
        return;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    const DisplayMetrics metrics = displayMetrics();
    const ImVec2 pad = metrics.padding;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float rounding = style.FrameRounding * 2.0f;
    draw->AddRectFilled(min, max, themeColorU32(Color::DisplayBg), rounding);
    draw->AddRect(min, max, themeColorU32(Color::DisplayBorder), rounding);
    draw->PushClipRect(min, max, true);

    const TuneInfo* tune = player.tune.get();
    const bool loaded = tune != nullptr;
    // Each text has its own token, following display.text or display.text.dim until a
    // theme sets it.
    const ImU32 dimColor = themeColorU32(Color::DisplayTextDim);
    const ImU32 titleColor = themeColorU32(Color::DisplayTitle);
    const ImU32 titleSubtuneColor = themeColorU32(Color::DisplayTitleSubtune);
    const ImU32 authorColor = themeColorU32(Color::DisplayAuthor);
    const ImU32 releasedColor = themeColorU32(Color::DisplayReleased);
    const ImU32 lengthColor = themeColorU32(Color::DisplayLength);
    const ImU32 hintColor = themeColorU32(Color::DisplayHint);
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
    } else if (loaded && fadingNow(player)) {
        under = "fading out";
    } else if (loaded && player.lengthMs > 0) {
        under = "of " + formatTime(player.lengthMs);
        if (player.songEnd.playForever) {
            under += ", forever";
        } else if (player.lengthSource == LengthSource::Default) {
            under += ", default";
        }
    }
    under = steadyText(steadyUnder_, std::move(under), player, commands);
    const std::string time = formatTime(player.positionMs);
    float timeWidth = 0.0f;
    {
        ScopedFont font(fonts().display, fonts().displaySize);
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
        ImGui::BeginDisabled(!loaded || externalPlayback_);
        if (ImGui::InvisibleButton("##time", ImVec2(timeBlock, metrics.time + metrics.body),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight)) {
            ImGui::OpenPopup("##goto");
        }
        widgets::setItemTooltip(externalPlayback_ ? "Going to a time is off while an Ultimate "
                                                  "device plays"
                                                : "Click to go to a time");
        ImGui::EndDisabled();
        ScopedFont font(fonts().display, fonts().displaySize);
        draw->AddText(ImVec2(timeRight - ImGui::CalcTextSize(time.c_str()).x, timeTop),
                      loaded ? themeColorU32(Color::DisplayTime) : dimColor, time.c_str());
    }
    draw->AddText(ImVec2(timeRight - underWidth, timeTop + metrics.time), lengthColor, under.c_str());

    // The title has the whole top row up to the time (#401, user request 2026-10-25);
    // author and release share theirs with the subtune.
    const float textRight = timeLeft - pad.x * 2.0f;
    float infoRight = textRight;
    bool subtuneHovered = false; // its tooltip, not the title's
    const float textTop = std::round(min.y + (height - metrics.heading - metrics.body * 2.0f) * 0.5f);
    // Under the title's end, centred on author and release: the subtune, "#4 / 9", which
    // picks another when there are several, with its note in front.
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
        // Until the tune is heard, player.subtune may still be the last tune's. Which one
        // is the start subtune is in the list and Tune Info, so it isn't said here.
        if (const SubtuneNote named = player.tuneHeard ? fileNameSubtuneNote(*tune, player.subtune)
                                                       : SubtuneNote{};
            !named.note.empty()) {
            note = named.note;
            noteTip = "\n" + named.tooltip;
        }
        // Where Next or Previous was pressed in vain, briefly, over the file name's note.
        const bool stepNote = !subtuneNote_.empty() && subtuneNoteFor_ == player.subtune;
        if (stepNote) {
            note = subtuneNote_;
        }
        float numberWidth = 0.0f;
        float ofWidth = 0.0f;
        float numberHeight = 0.0f;
        {
            ScopedFont font(fonts().heading, fonts().headingSize);
            numberWidth = std::max(ImGui::CalcTextSize(widest).x, ImGui::CalcTextSize(number).x);
            numberHeight = ImGui::GetTextLineHeight();
        }
        ofWidth = ImGui::CalcTextSize(of).x;
        const float noteWidth = ImGui::CalcTextSize(note.c_str()).x;
        const float noteGap = note.empty() ? 0.0f : ImGui::CalcTextSize("  ").x;
        const float blockWidth = noteWidth + noteGap + numberWidth + ofWidth;
        const float blockLeft = textRight - blockWidth;
        // Not when the window is too narrow for author and release too.
        if (blockLeft > min.x + pad.x + ImGui::GetFontSize() * 6.0f) {
            const float blockHeight = numberHeight;
            const float top = std::round(textTop + metrics.heading + (metrics.body * 2.0f - blockHeight) * 0.5f);
            const ImVec2 at(blockLeft + noteWidth + noteGap, top);
            ImGui::SetCursorScreenPos(ImVec2(blockLeft - pad.x * 0.5f, at.y - pad.y * 0.5f));
            const ImVec2 size(blockWidth + pad.x, blockHeight + pad.y);
            ImGui::BeginDisabled(count < 2);
            // Either button: a right click is where people look for a list like this.
            if (ImGui::InvisibleButton("##subtune", size,
                                       ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight) ||
                std::exchange(subtuneListRequested_, false)) {
                ImGui::OpenPopup("##subtunes");
            }
            ImGui::EndDisabled();
            subtuneHovered = ImGui::IsItemHovered();
            if (count > 1 && subtuneHovered) {
                // An outline, drawn like the display's own lines rather than a button.
                draw->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                              themeColorU32(Color::DisplayDigits), style.FrameRounding);
            }
            widgets::setItemTooltip("Subtune %u of %u%s%s", player.subtune, count,
                                  count > 1 ? ". Click to pick another" : "", noteTip.c_str());
            {
                ScopedFont font(fonts().heading, fonts().headingSize);
                draw->AddText(at, themeColorU32(Color::DisplaySubtune), number);
            }
            const float numberShown = [&] {
                ScopedFont font(fonts().heading, fonts().headingSize);
                return ImGui::CalcTextSize(number).x;
            }();
            // On the number's baseline: the fonts' line heights differ.
            draw->AddText(ImVec2(at.x + numberShown, at.y + numberHeight - metrics.body),
                          themeColorU32(Color::DisplaySubtuneOf), of);
            if (!note.empty()) {
                draw->AddText(ImVec2(blockLeft, at.y + numberHeight - metrics.body),
                              stepNote ? themeColorU32(Color::DisplayDigits)
                                       : themeColorU32(Color::DisplaySubtuneNote),
                              note.c_str());
            }
            infoRight = blockLeft - pad.x * 2.0f;
        }
    }

    // Left: the title (with the subtune's STIL name and number), author (the subtune's,
    // when STIL names one) and release.
    const float left = min.x + pad.x;
    const float top = textTop;
    bool cut = false;
    std::string title = loaded ? tune->title : std::string("Nothing playing");
    std::string number;
    std::string author = loaded ? tune->author : std::string();
    if (loaded && player.tuneHeard && player.subtune != 0) {
        if (const auto md5 = library::Md5::fromHex(tune->md5)) {
            author = authorOf(library.index.get(), *md5, {}, player.subtune, tune->author);
            // Copies of a tune share its STIL entry, so any of them will do.
            const std::string name =
                subtuneName(library.index.get(), *md5, {}, player.subtune, player.positionMs);
            if (!name.empty() && name != tune->title) {
                title += " - " + name;
            }
        }
        if (tune->subtunes > 1) {
            number = " #" + std::to_string(player.subtune);
        }
    }
    {
        ScopedFont font(fonts().heading, fonts().headingSize);
        // The number after the title, grey.
        const float numberWidth = ImGui::CalcTextSize(number.c_str()).x;
        const float titleWidth = ImGui::CalcTextSize(title.c_str()).x;
        const float overflow = left + titleWidth + numberWidth - textRight;
        if (overflow > 0.0f && player.state == PlayState::Playing) {
            // Too long while it plays: it scrolls to its end and back, slowly, resting at
            // each end, as hi-fi displays do. Paused or stopped, it keeps its ellipsis, so
            // nothing draws frames for it then.
            const std::string line = title + number;
            if (line != scrollingTitle_) {
                scrollingTitle_ = line;
                scrollStart_ = ImGui::GetTime();
            }
            const double speed = ImGui::GetFontSize() * 2.0; // points a second
            constexpr double rest = 1.5;                     // seconds at each end
            const double travel = overflow / speed;
            const double t = std::fmod(ImGui::GetTime() - scrollStart_, 2.0 * (rest + travel));
            const double along = t < rest                  ? 0.0
                                 : t < rest + travel       ? (t - rest) / travel
                                 : t < 2.0 * rest + travel ? 1.0
                                                           : 1.0 - (t - 2.0 * rest - travel) / travel;
            const float x = std::round(left - overflow * static_cast<float>(along));
            draw->PushClipRect(ImVec2(left, min.y), ImVec2(textRight, max.y), true);
            draw->AddText(ImVec2(x, top), titleColor, title.c_str());
            draw->AddText(ImVec2(x + titleWidth, top), titleSubtuneColor, number.c_str());
            draw->PopClipRect();
            title = line;
        } else {
            scrollingTitle_.clear();
            const bool numberFits = overflow <= 0.0f;
            cut = displayLine(ImVec2(left, top), textRight, title, loaded ? titleColor : hintColor) || cut;
            if (numberFits && !number.empty()) {
                draw->AddText(ImVec2(left + titleWidth, top), titleSubtuneColor, number.c_str());
            } else if (!number.empty()) {
                cut = true;
                title += number;
            }
        }
    }
    if (loaded) {
        cut = displayLine(ImVec2(left, top + metrics.heading), infoRight, author, authorColor) || cut;
        cut = displayLine(ImVec2(left, top + metrics.heading + metrics.body), infoRight,
                          tune->released, releasedColor) || cut;
        // The song that plays can be dragged to a playlist from here (#380): its tune and
        // the subtune heard, as a Browser row's would be. A click does nothing.
        // Not over the subtune's button.
        if (infoRight > left) {
            ImGui::SetCursorScreenPos(ImVec2(left, min.y));
            ImGui::InvisibleButton("##song", ImVec2(infoRight - left, height));
            dragTunes([&] { return std::vector<PlaylistEntry>{playingEntry(player, library)}; }, title.c_str());
        }
        if (cut && !subtuneHovered && ImGui::IsMouseHoveringRect(ImVec2(left, min.y), ImVec2(textRight, max.y)) &&
            ImGui::IsWindowHovered()) {
            widgets::setTooltip("%s\n%s\n%s", title.c_str(), author.c_str(),
                              tune->released.c_str());
        }
    } else {
        displayLine(ImVec2(left, top + metrics.heading), textRight,
                    std::string("Open a tune (") + widgets::shortcutLabel('O') +
                        "), or pick one in the Browser or the Playlist",
                    hintColor);
    }
    draw->PopClipRect();

    if (ImGui::BeginPopup("##subtunes")) {
        const std::uint32_t count = loaded ? tune->subtunes : 0;
        // The file name's subtune, when the tune has it (#208).
        const std::uint32_t named = loaded && tune->request.source == SubtuneSource::FileName &&
                                            tune->requestInRange()
                                        ? tune->request.subtune
                                        : 0;
        const auto md5 = loaded ? library::Md5::fromHex(tune->md5) : std::nullopt;
        // Those "Just songs" passes over, dim, by the lengths they play for.
        const std::vector<bool> passedOver =
            skippedSubtunesOf(count, justSongsShorterMs(library), player.lengths.get());
        for (std::uint32_t i = 1; i <= count; ++i) {
            char label[64];
            const bool known = player.lengths && i <= player.lengths->size();
            const bool start = i == tune->startSubtune;
            const char* note = start && i == named ? "  (start, file name)"
                               : start             ? "  (start)"
                               : i == named        ? "  (file name)"
                                                   : "";
            std::snprintf(label, sizeof(label), "#%u   %s", i,
                          known ? formatTime((*player.lengths)[i - 1].ms).c_str() : "");
            // STIL's name for it (a cover's title), as the playlists and their menus show it.
            // Without what's in brackets, which the display above shows in full.
            const SubtuneName stil = md5 ? subtuneNameOf(library.index.get(), *md5, {}, i) : SubtuneName{};
            // The artist dim after the title, as the menus have it.
            const std::string text = std::string(label) + (stil.empty() ? "" : "   " + stil.brief());
            const std::string by = stil.artist.empty() ? std::string() : "by " + stil.artist;
            const std::string item = widgets::labelWithRoom(text, by, note);
            const bool selected = i == player.subtune;
            const bool dim = !selected && i <= passedOver.size() && passedOver[i - 1];
            if (dim) {
                pushPassedOver();
            }
            ImGui::PushID(static_cast<int>(i));
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::Selectable(item.c_str(), selected);
            widgets::drawDimPart(at, text, by);
            ImGui::PopID();
            if (dim) {
                popPassedOver();
                widgets::setItemTooltip("%s", passedOverTip(library).c_str());
            }
            if (clicked && !selected) {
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
        widgets::setItemTooltip("Back 10 seconds (Shift+Left)");
        ImGui::SameLine();
        if (ImGui::Button("+10 s")) {
            seekBy(player, 10'000, commands);
        }
        widgets::setItemTooltip("Forward 10 seconds (Shift+Right)");
        ImGui::EndPopup();
    }
}

} // namespace flipsid::ui
