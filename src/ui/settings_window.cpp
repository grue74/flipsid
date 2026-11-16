// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"

#include <flipsid/ui/format.h>
#include <flipsid/ui/settings_window.h>
#include <flipsid/ui/theme.h>

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace flipsid::ui {
namespace {

// The fields and the wrapped text have fixed widths, in font sizes, and the window is at
// least that wide; a page taller than the window scrolls.
constexpr float fieldWidthEm = 24.0f;

float fieldWidth()
{
    return ImGui::GetFontSize() * fieldWidthEm;
}

using widgets::inputString;
using widgets::wrappedText;

ImVec4 dimColor()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

// A number field with its -/+ buttons: room for the widest value, and them.
float stepperWidth(const char* widest)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    return ImGui::CalcTextSize(widest).x + style.FramePadding.x * 2.0f +
           (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x) * 2.0f;
}

float labelWidth()
{
    float width = 0.0f;
    // Every page's labels: the widest sets the column.
    for (const char* label : {"Default length", "Display refresh", "Connect timeout",
                              "Request timeout", "Skip shorter than", "Fade at the end",
                              "Fade on a change"}) {
        width = std::max(width, ImGui::CalcTextSize(label).x);
    }
    return width;
}

bool beginTable(const char* id)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) {
        return false;
    }
    // One label width in every table of the window, so the fields line up.
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, labelWidth());
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthFixed, fieldWidth());
    return true;
}

} // namespace

std::string romStatusText(const C64Roms* roms, std::string_view directory,
                          std::string_view bundled)
{
    if (directory.empty() && bundled.empty()) {
        return "Not set. libsidplayfp's minimal KERNAL stands in, which plays nearly "
               "everything, but BASIC tunes need the real ROMs (e.g. VICE's) and won't play.";
    }
    if (directory.empty()) {
        return "Not set: flipSID's own KERNAL, BASIC and CHARGEN are used (" +
               std::string(bundled) + ").";
    }
    if (roms == nullptr || roms->directory != directory) {
        return "Looking\xE2\x80\xA6";
    }
    std::string text;
    const auto add = [&text](const char* name, const C64Rom& rom) {
        if (!rom.present()) {
            return;
        }
        text += text.empty() ? "" : "\n";
        text += std::string(name) + ": " + rom.description;
    };
    add("KERNAL", roms->kernal);
    add("BASIC", roms->basic);
    add("CHARGEN", roms->chargen);
    const bool none = text.empty();
    if (none) {
        text = "No C64 ROMs here. VICE's data folder, or the C64 folder in it, has them.";
    }
    for (const std::string& problem : roms->problems) {
        // With none found, "not found" three times over says nothing new.
        if (!none || problem.find("not found") == std::string::npos) {
            text += "\n" + problem;
        }
    }
    return text;
}

std::string pastedPath(std::string text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && space(text.back())) {
        text.pop_back();
    }
    std::size_t start = 0;
    while (start < text.size() && space(text[start])) {
        ++start;
    }
    text.erase(0, start);
    if (text.size() >= 2 && ((text.front() == '"' && text.back() == '"') ||
                             (text.front() == '\'' && text.back() == '\''))) {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

void SettingsWindow::open()
{
    open_ = true;
    focus_ = true;
}

void SettingsWindow::openPage(std::string page)
{
    open();
    openPage_ = std::move(page);
}

void SettingsWindow::open(SettingsPath field)
{
    open();
    showField_ = field;
    pageSelected_ = false;
}

bool SettingsWindow::pathRow(const char* label, SettingsPath which, const std::string& value,
                             std::string_view placeholder, const PathStatus& status,
                             std::string& result, SettingsEdits& edits)
{
    ImGui::PushID(label);
    widgets::rowLabel(label, true);
    if (showField_ == which) {
        ImGui::SetScrollHereY(0.25f);
        showField_.reset();
    }
    std::string& draft = pathDrafts_[static_cast<std::size_t>(which)];
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* choose = "Choose\xE2\x80\xA6";
    const float chooseWidth = ImGui::CalcTextSize(choose).x + style.FramePadding.x * 2.0f;
    const float clearWidth = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(fieldWidth() - chooseWidth - clearWidth - style.ItemSpacing.x * 2.0f);
    const std::string hint(placeholder);
    inputString("##path", hint.c_str(), draft);
    bool changed = false;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        result = pastedPath(draft);
        changed = result != value;
    } else if (!ImGui::IsItemActive()) {
        draft = value; // follows the settings (a picker's choice) unless being typed in
    }
    if (!value.empty()) {
        widgets::setItemTooltip("%s", value.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(choose, ImVec2(chooseWidth, 0.0f))) {
        edits.browse = which;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(value.empty());
    if (ImGui::Button("\xC3\x97", ImVec2(clearWidth, 0.0f))) { // multiplication sign
        result.clear();
        changed = true;
    }
    ImGui::EndDisabled();
    widgets::setItemTooltip("Clear");
    if (!status.text.empty()) {
        wrappedText(status.text, fieldWidth(),
                    status.problem   ? widgets::errorColor()
                    : status.warning ? themeColor(Color::Warning)
                                     : dimColor());
    }
    ImGui::PopID();
    return changed;
}

SettingsEdits SettingsWindow::draw(const Settings& settings, const SettingsStatus& status)
{
    SettingsEdits edits;
    if (!open_) {
        return edits;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    // Resizable, with the settings on pages (user request 2026-10-25): one long list was
    // hard to find things in, and taller than a small screen.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float pageWidth = labelWidth() + fieldWidth() + style.CellPadding.x * 3.0f;
    const float minWidth = pageWidth + style.WindowPadding.x * 2.0f + style.ScrollbarSize;
    ImGui::SetNextWindowSizeConstraints(ImVec2(minWidth, ImGui::GetFrameHeightWithSpacing() * 8.0f),
                                        ImVec2(FLT_MAX, FLT_MAX));
    ImGui::SetNextWindowSize(ImVec2(minWidth, std::min(viewport->WorkSize.y * 0.8f, ImGui::GetFontSize() * 34.0f)),
                             ImGuiCond_FirstUseEver);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse;
    if (!ImGui::Begin(settingsWindowName, &open_, flags)) {
        ImGui::End();
        return edits;
    }
    // Escape closes it, as a dialog's does; the player's keys leave this window alone
    // (MainWindow). Not while a field or a popup has it.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        ImGui::Shortcut(ImGuiKey_Escape)) {
        open_ = false;
    }
    if (ImGui::IsWindowAppearing()) {
        lengthInvalid_ = false;
    }
    const float contentWidth = pageWidth;

    Settings changed = settings;
    bool any = false;

    // open(field): the page with that field, put in front once.
    const char* fieldPage = nullptr;
    const std::string page = std::exchange(openPage_, {});
    if (showField_ && !pageSelected_) {
        fieldPage = *showField_ == SettingsPath::Banner ? "Display" : "Library";
        pageSelected_ = true;
    } else if (!page.empty()) {
        fieldPage = page.c_str();
    }
    // Each page scrolls by itself under the tabs.
    const auto beginPage = [fieldPage](const char* name) {
        const bool select = fieldPage != nullptr && std::string_view(name) == fieldPage;
        if (!ImGui::BeginTabItem(name, nullptr, select ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
            return false;
        }
        ImGui::BeginChild("##page", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        return true;
    };
    const auto endPage = [] {
        ImGui::EndChild();
        ImGui::EndTabItem();
    };
    if (!ImGui::BeginTabBar("pages")) {
        ImGui::End();
        return edits;
    }

    if (beginPage("Library")) {
        ImGui::SeparatorText("HVSC");
        if (beginTable("hvsc")) {
            any |= pathRow("HVSC folder", SettingsPath::Hvsc, settings.hvscPath,
                           "The C64Music folder", status.hvsc, changed.hvscPath, edits);
            const std::string_view fromHvsc =
                settings.hvscPath.empty() ? std::string_view("Not set") : "From the HVSC folder";
            any |= pathRow("Song lengths", SettingsPath::Songlengths, settings.songlengthsPath,
                           fromHvsc, status.songlengths, changed.songlengthsPath, edits);
            any |= pathRow("STIL", SettingsPath::Stil, settings.stilPath, fromHvsc, status.stil,
                           changed.stilPath, edits);
            ImGui::EndTable();
        }
        wrappedText("Without the whole collection, HVSC's Songlengths.md5 (and STIL.txt) work on "
                    "their own. Set here, they're used instead of the HVSC folder's.",
                    contentWidth, dimColor());
        // The release, and the way to the window that downloads and updates it (DESIGN §8.1).
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(status.hvscRelease.empty() ? "No HVSC installed"
                                                          : status.hvscRelease.c_str());
        ImGui::SameLine();
        // A folder of SIDs that isn't an HVSC (the folder's warning) has nothing to update either.
        if (ImGui::Button(status.hvscRelease.empty() || status.hvsc.warning
                              ? "Download\xE2\x80\xA6###hvscUpdate"
                              : "Update\xE2\x80\xA6###hvscUpdate")) {
            edits.openHvsc = true;
        }
        widgets::setItemTooltip("The HVSC window: download the collection, check for a new release "
                              "and update to it");
        if (ImGui::Checkbox("Check for new HVSC releases", &changed.hvsc.checkReleases)) {
            any |= changed.hvsc.checkReleases != settings.hvsc.checkReleases;
        }
        widgets::setItemTooltip("%s", checkReleasesTooltip);

        ImGui::SeparatorText("C64 ROMs");
        if (beginTable("roms")) {
            const bool read = status.roms != nullptr && status.roms->directory == settings.romDirectory;
            const bool noneAtAll = settings.romDirectory.empty() && status.bundledRoms.empty();
            const PathStatus roms{romStatusText(status.roms, settings.romDirectory, status.bundledRoms),
                                  noneAtAll || (!settings.romDirectory.empty() && read && !status.roms->any())};
            any |= pathRow("ROM folder", SettingsPath::Roms, settings.romDirectory,
                           "A folder with the C64 ROMs, e.g. VICE's", roms,
                           changed.romDirectory, edits);
            ImGui::EndTable();
        }
        endPage();
    }

    if (beginPage("Playback")) {
        ImGui::SeparatorText("Song ends");
        if (beginTable("ends")) {
            widgets::rowLabel("Default length", true);
            if (!lengthEditing_ && !lengthInvalid_) {
                std::snprintf(lengthText_.data(), lengthText_.size(), "%s",
                              formatTime(settings.defaultSongLengthMs).c_str());
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            if (lengthInvalid_) {
                ImGui::PushStyleColor(ImGuiCol_Text, widgets::errorColor());
            }
            ImGui::InputText("##length", lengthText_.data(), lengthText_.size());
            if (lengthInvalid_) {
                ImGui::PopStyleColor();
            }
            lengthEditing_ = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                const auto ms = parseTime(lengthText_.data());
                lengthInvalid_ = !ms || *ms < minSongLengthMs || *ms > maxSongLengthMs;
                if (!lengthInvalid_) {
                    changed.defaultSongLengthMs = static_cast<std::uint32_t>(*ms);
                    any |= changed.defaultSongLengthMs != settings.defaultSongLengthMs;
                }
            }
            widgets::setItemTooltip("m:ss, or seconds");
            ImGui::SameLine();
            widgets::textDim(lengthInvalid_ ? "type a time like 3:00"
                                            : "for tunes whose length isn't known");

            widgets::rowLabel("Silence", true);
            int silence = static_cast<int>(settings.silenceSeconds);
            ImGui::SetNextItemWidth(stepperWidth("600"));
            if (ImGui::InputInt("##silence", &silence, 1, 5)) {
                changed.silenceSeconds = static_cast<std::uint32_t>(
                    std::clamp(silence, 0, static_cast<int>(maxSilenceSeconds)));
                any |= changed.silenceSeconds != settings.silenceSeconds;
            }
            widgets::setItemTooltip("0 turns it off. A tune whose length is known plays to it.");
            ImGui::SameLine();
            widgets::textDim(changed.silenceSeconds == 0 ? "off: silence doesn't end tunes"
                                                         : "seconds of silence end such a tune too");

            // The fades are switched in the Output panel ("Fade out"); these are their times.
            widgets::rowLabel("Fade at the end", true);
            float fade = static_cast<float>(settings.fadeOutMs) / 1000.0f;
            ImGui::SetNextItemWidth(stepperWidth("30.0 s"));
            if (ImGui::InputFloat("##fade", &fade, 0.5f, 1.0f, "%.1f s")) {
                const float seconds = std::clamp(fade, 0.0f, static_cast<float>(maxFadeOutMs) / 1000.0f);
                changed.fadeOutMs = static_cast<std::uint32_t>(std::lround(seconds * 1000.0f));
                any |= changed.fadeOutMs != settings.fadeOutMs;
            }
            widgets::setItemTooltip("Over the end of a tune that ends by its length, at most a quarter of it "
                                  "(a 16 s jingle fades over 4 s). 0 ends tunes at full volume. On while the "
                                  "Output panel's \"Fade out\" is.");
            ImGui::SameLine();
            widgets::textDim(changed.fadeOutMs == 0 ? "off: tunes end at full volume"
                                                    : "over the end of every tune");

            widgets::rowLabel("Fade on a change", true);
            float changeFade = static_cast<float>(settings.changeFadeMs) / 1000.0f;
            ImGui::SetNextItemWidth(stepperWidth("30.0 s"));
            if (ImGui::InputFloat("##changeFade", &changeFade, 0.1f, 0.5f, "%.1f s")) {
                const float seconds =
                    std::clamp(changeFade, 0.0f, static_cast<float>(maxChangeFadeMs) / 1000.0f);
                changed.changeFadeMs = static_cast<std::uint32_t>(std::lround(seconds * 1000.0f));
                any |= changed.changeFadeMs != settings.changeFadeMs;
            }
            widgets::setItemTooltip("When you pick another tune or subtune, or press Next, Previous or Stop "
                                  "while one plays: it fades out over this long first, and the change "
                                  "comes after. 0 changes at once.");
            ImGui::SameLine();
            widgets::textDim(changed.changeFadeMs == 0 ? "off: a change cuts in at once"
                                                       : "before another tune, subtune or Stop");

            widgets::rowLabel("Skip shorter than", true);
            int skip = static_cast<int>(settings.skipShorterSeconds);
            ImGui::SetNextItemWidth(stepperWidth("600"));
            if (ImGui::InputInt("##skipShorter", &skip, 1, 5)) {
                changed.skipShorterSeconds =
                    static_cast<std::uint32_t>(std::clamp(skip, 0, static_cast<int>(maxSkipShorterSeconds)));
                any |= changed.skipShorterSeconds != settings.skipShorterSeconds;
            }
            widgets::setItemTooltip("Sound effects and jingles: subtunes known to be shorter aren't played when a "
                                  "tune goes through its subtunes, and \"Add\" leaves them out unless you ask "
                                  "for all. One you pick yourself always plays. 0 turns it off.");
            ImGui::SameLine();
            widgets::textDim(changed.skipShorterSeconds == 0 ? "off: every subtune plays"
                                                             : "seconds: shorter subtunes are passed over");
            ImGui::EndTable();
        }

        ImGui::SeparatorText("Playlists");
        if (ImGui::Checkbox("No duplicates in a playlist", &changed.noDuplicates)) {
            any |= changed.noDuplicates != settings.noDuplicates;
        }
        widgets::setItemTooltip("A song (a tune's subtune) that's already in a playlist isn't added "
                              "to it again, and the status bar says so. Liked Songs never has one "
                              "twice anyway.");
        if (ImGui::Checkbox("Play dropped files at once", &changed.playDropped)) {
            any |= changed.playDropped != settings.playDropped;
        }
        widgets::setItemTooltip("Files and folders dropped on the window go to the end of the "
                              "playlist; this plays the first of them too.");
        if (ImGui::Checkbox("Playlist follows playback", &changed.playlistFollowsPlayback)) {
            any |= changed.playlistFollowsPlayback != settings.playlistFollowsPlayback;
        }
        widgets::setItemTooltip("When the playlist goes on to another song (on its own, or with Next or "
                              "Previous), it scrolls so the song is in the middle of the list. Not "
                              "while you're using the list; a few seconds after. Another playlist's "
                              "tab stays in front, and that one scrolls when you come back to it.");
        endPage();
    }

    if (beginPage("Display")) {
        ImGui::SeparatorText("Redrawing");
        if (beginTable("refresh")) {
            widgets::rowLabel("Display refresh", true);
            int fps = static_cast<int>(settings.playingFps);
            ImGui::SetNextItemWidth(stepperWidth("60"));
            if (ImGui::InputInt("##playingFps", &fps, 1, 5)) {
                changed.playingFps = static_cast<std::uint32_t>(
                    std::clamp(fps, static_cast<int>(minPlayingFps), static_cast<int>(maxPlayingFps)));
                any |= changed.playingFps != settings.playingFps;
            }
            widgets::setItemTooltip("How many times a second the window redraws while a tune plays: "
                                  "the seek bar, the time, the visuals and a long title scrolling "
                                  "on the display. Fewer use less power, on battery too; moving "
                                  "the mouse or typing draws more anyway, and nothing redraws "
                                  "while the window is hidden. 1 to 60, default 15.");
            ImGui::SameLine();
            widgets::textDim("FPS");
            ImGui::EndTable();
        }
        ImGui::SeparatorText("Text");
        if (beginTable("text")) {
            widgets::rowLabel("Rendering", true);
            if (ImGui::RadioButton("Sharp", changed.textRendering == TextRendering::Sharp)) {
                changed.textRendering = TextRendering::Sharp;
                any |= changed.textRendering != settings.textRendering;
            }
            widgets::setItemTooltip("Letters snap to the pixel grid, so stems and baselines are "
                                  "crisp on a 100 %% display. The default.");
            ImGui::SameLine();
            if (ImGui::RadioButton("Smooth", changed.textRendering == TextRendering::Smooth)) {
                changed.textRendering = TextRendering::Smooth;
                any |= changed.textRendering != settings.textRendering;
            }
            widgets::setItemTooltip("Letters keep their drawn shapes, softer on a 100 %% display. "
                                  "On a Retina or 200 %% display the two look much the same.");
            ImGui::EndTable();
        }
        ImGui::SeparatorText("Banner");
        if (ImGui::Checkbox("Show a banner in the top bar", &changed.showBanner)) {
            any |= changed.showBanner != settings.showBanner;
        }
        widgets::setItemTooltip("After the volume: flipSID's own, or an image of yours");
        ImGui::BeginDisabled(!changed.showBanner);
        if (beginTable("display")) {
            any |= pathRow("Banner", SettingsPath::Banner, settings.bannerPath,
                           "flipSID's own, or choose a PNG or BMP", status.banner,
                           changed.bannerPath, edits);
            ImGui::EndTable();
        }
        // Only for an image of the user's: flipSID's own is made for the margins.
        ImGui::BeginDisabled(settings.bannerPath.empty());
        if (ImGui::Checkbox("Edge to edge", &changed.bannerEdgeToEdge)) {
            any |= changed.bannerEdgeToEdge != settings.bannerEdgeToEdge;
        }
        widgets::setItemTooltip("Your banner fills the top bar's whole height and reaches its right "
                              "edge, without its margins");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        endPage();
    }

    if (beginPage("Devices")) {
        ImGui::SeparatorText("Ultimate devices");
        if (beginTable("ultimate")) {
            const auto secondsRow = [&](const char* label, const char* id, std::uint32_t valueMs,
                                        std::uint32_t minMs, std::uint32_t maxMs, std::uint32_t& out,
                                        const char* tooltip) {
                widgets::rowLabel(label, true);
                float value = static_cast<float>(valueMs) / 1000.0f;
                ImGui::SetNextItemWidth(stepperWidth("30.0 s"));
                if (ImGui::InputFloat(id, &value, 0.5f, 1.0f, "%.1f s")) {
                    const float seconds = std::clamp(value, static_cast<float>(minMs) / 1000.0f,
                                                     static_cast<float>(maxMs) / 1000.0f);
                    out = static_cast<std::uint32_t>(std::lround(seconds * 1000.0f));
                    any |= out != valueMs;
                }
                widgets::setItemTooltip("%s", tooltip);
            };
            secondsRow("Connect timeout", "##ultimateConnect", settings.ultimateConnectTimeoutMs,
                       minUltimateConnectTimeoutMs, maxUltimateConnectTimeoutMs,
                       changed.ultimateConnectTimeoutMs,
                       "How long flipSID tries to reach an Ultimate device when it sends a tune, "
                       "a stop or a check. A device that's off or at a wrong address fails after "
                       "this, and the tune plays without it (the status bar says why). On a "
                       "local network a device answers in milliseconds: raise it only for a slow "
                       "or distant one. 0.5 to 30 s, default 3 s.");
            secondsRow("Request timeout", "##ultimateRequest", settings.ultimateRequestTimeoutMs,
                       minUltimateRequestTimeoutMs, maxUltimateRequestTimeoutMs,
                       changed.ultimateRequestTimeoutMs,
                       "Once connected, how long a request may go without any progress, sending "
                       "the tune or waiting for the device's answer, before flipSID gives up on "
                       "that device. The device starts the tune before it answers, so this covers "
                       "that too. A tune waits at most both timeouts together (at least 15 s) for "
                       "the devices. 1 to 60 s, default 15 s.");
            ImGui::EndTable();
        }
        endPage();
    }

    // How flipSID sits in the system, and the maintenance actions (user design 2026-11-16).
    if (beginPage("System")) {
        ImGui::SeparatorText("Instances");
        wrappedText("Normally a second flipSID launch hands its file to the running one. With "
                    "this on, every launch is a player of its own (from the next launch; "
                    "--new-instance does it once).",
                    contentWidth, dimColor());
        if (ImGui::Checkbox("Allow multiple flipSID instances", &changed.multipleInstances)) {
            any |= changed.multipleInstances != settings.multipleInstances;
        }
        widgets::setItemTooltip("Each instance opens its own audio device and SID hardware.");
#ifdef __APPLE__
        if (changed.multipleInstances) {
            // Launch Services routes an open to a running app of the same bundle id, and
            // picks which: the setting can't reach that path.
            wrappedText("On macOS this is for launches from a terminal, or \"open -n -a flipSID\". "
                        "Finder always hands a double-clicked .sid to a flipSID that's already "
                        "running, and chooses which one.",
                        contentWidth, dimColor());
        }
#endif
        if (changed.multipleInstances) {
            // The instances share one settings folder: worth a warning, not a tooltip.
            wrappedText("The instances share this settings folder, so settings, playlists and the "
                        "window layout aren't kept apart: the last instance to save wins. For "
                        "separate settings, start each instance with its own folder: "
                        "flipsid --settings-dir <folder>.",
                        contentWidth, widgets::errorColor());
        }

        ImGui::SeparatorText("SID files");
#ifdef _WIN32
        wrappedText("flipSID is registered for .sid, .psid and .rsid files, so it's in a file's "
                    "Open with menu. Windows leaves the default program to you, in Default apps.",
                    contentWidth, dimColor());
#else
        wrappedText("flipSID is listed under a .sid file's Open With already. This makes it the "
                    "program that opens them.",
                    contentWidth, dimColor());
#endif
        if (ImGui::Button("Open SID Files with flipSID")) {
            edits.claimSidFiles = true;
        }
#ifdef _WIN32
        widgets::setItemTooltip("Registers flipSID for .sid, .psid and .rsid files, so it's in a "
                              "file's Open with menu and opens them when no other program does. "
                              "Windows leaves the choice of the default program to you: Default "
                              "Apps opens the page.");
        ImGui::SameLine();
        if (ImGui::Button("Default Apps...")) {
            edits.openDefaultApps = true;
        }
        widgets::setItemTooltip("Windows Settings > Default apps, where .sid can be given to flipSID.");
#else
        widgets::setItemTooltip("Makes flipSID the program that opens .sid, .psid and .rsid files "
                              "(a double-click in the file manager). flipSID is listed under a "
                              "file's Open With already; this makes it the default.");
#endif

        ImGui::SeparatorText("Playlists");
        wrappedText("The playlists that come with flipSID, back as they came; your own songs in "
                    "them stay.",
                    contentWidth, dimColor());
        if (ImGui::Button("Restore Stock Playlists")) {
            edits.restorePlaylists = true;
        }
        widgets::setItemTooltip("The playlists that come with flipSID (Epic C64 SID Collection, "
                              "Sound Test SIDs, the ZOO 2026 ones and 10 Years HVSC): one that's "
                              "gone is made again, and songs taken out of one go back at its end. "
                              "Songs you added stay, and none are there twice.");
        endPage();
    }
    ImGui::EndTabBar();

    ImGui::End();
    if (any) {
        edits.settings = std::move(changed);
    }
    return edits;
}

} // namespace flipsid::ui
