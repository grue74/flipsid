// SPDX-License-Identifier: GPL-2.0-or-later

#include "widgets.h"

#include <flipsid/ui/format.h>
#include <flipsid/ui/settings_window.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace flipsid::ui {
namespace {

// The window sizes itself to its content (ImGuiWindowFlags_AlwaysAutoResize), so nothing
// in it may size itself to the window: the fields and the wrapped text get fixed widths,
// in font sizes.
constexpr float fieldWidthEm = 24.0f;

float fieldWidth()
{
    return ImGui::GetFontSize() * fieldWidthEm;
}

// ImGui's text fields work on a char buffer; this one grows a std::string as needed, as
// imgui_stdlib does.
int resizeString(ImGuiInputTextCallbackData* data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

bool inputString(const char* id, const char* hint, std::string& text)
{
    return ImGui::InputTextWithHint(id, hint, text.data(), text.capacity() + 1,
                                    ImGuiInputTextFlags_CallbackResize, resizeString, &text);
}

void wrappedText(std::string_view text, float width, const ImVec4& color)
{
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

ImVec4 dimColor()
{
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

float labelWidth()
{
    return ImGui::CalcTextSize("Default length").x;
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
        return "Not set, and flipSID's own ROMs were left out of this installation. "
               "libsidplayfp's minimal KERNAL stands in, which plays nearly everything, but "
               "BASIC tunes need the real ROMs and won't play.";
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

bool SettingsWindow::pathRow(const char* label, SettingsPath which, const std::string& value,
                             std::string_view placeholder, const PathStatus& status,
                             std::string& result, SettingsEdits& edits)
{
    ImGui::PushID(label);
    widgets::rowLabel(label, true);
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
        ImGui::SetItemTooltip("%s", value.c_str());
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
    ImGui::SetItemTooltip("Clear");
    if (!status.text.empty()) {
        wrappedText(status.text, fieldWidth(), status.problem ? widgets::errorColor() : dimColor());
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
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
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
    const float contentWidth =
        labelWidth() + fieldWidth() + ImGui::GetStyle().CellPadding.x * 3.0f;

    Settings changed = settings;
    bool any = false;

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

    ImGui::SeparatorText("C64 ROMs");
    if (beginTable("roms")) {
        const bool read = status.roms != nullptr && status.roms->directory == settings.romDirectory;
        const bool noneAtAll = settings.romDirectory.empty() && status.bundledRoms.empty();
        const PathStatus roms{romStatusText(status.roms, settings.romDirectory, status.bundledRoms),
                              noneAtAll || (!settings.romDirectory.empty() && read && !status.roms->any())};
        any |= pathRow("ROM folder", SettingsPath::Roms, settings.romDirectory,
                       "flipSID's own, or a folder of yours, e.g. VICE's", roms,
                       changed.romDirectory, edits);
        ImGui::EndTable();
    }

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
        ImGui::SetItemTooltip("m:ss, or seconds");
        ImGui::SameLine();
        widgets::textDim(lengthInvalid_ ? "type a time like 3:00"
                                        : "for tunes whose length isn't known");

        // The width covers the -/+ buttons too: room for the widest value, and them.
        const ImGuiStyle& style = ImGui::GetStyle();
        const auto stepperWidth = [&style](const char* widest) {
            return ImGui::CalcTextSize(widest).x + style.FramePadding.x * 2.0f +
                   (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x) * 2.0f;
        };
        widgets::rowLabel("Silence", true);
        int silence = static_cast<int>(settings.silenceSeconds);
        ImGui::SetNextItemWidth(stepperWidth("600"));
        if (ImGui::InputInt("##silence", &silence, 1, 5)) {
            changed.silenceSeconds = static_cast<std::uint32_t>(
                std::clamp(silence, 0, static_cast<int>(maxSilenceSeconds)));
            any |= changed.silenceSeconds != settings.silenceSeconds;
        }
        ImGui::SetItemTooltip("0 turns it off. A tune whose length is known plays to it.");
        ImGui::SameLine();
        widgets::textDim(changed.silenceSeconds == 0 ? "off: silence doesn't end tunes"
                                                     : "seconds of silence end such a tune too");

        widgets::rowLabel("Fade out", true);
        float fade = static_cast<float>(settings.fadeOutMs) / 1000.0f;
        ImGui::SetNextItemWidth(stepperWidth("30.0 s"));
        if (ImGui::InputFloat("##fade", &fade, 0.5f, 1.0f, "%.1f s")) {
            const float seconds = std::clamp(fade, 0.0f, static_cast<float>(maxFadeOutMs) / 1000.0f);
            changed.fadeOutMs = static_cast<std::uint32_t>(std::lround(seconds * 1000.0f));
            any |= changed.fadeOutMs != settings.fadeOutMs;
        }
        ImGui::SetItemTooltip("0 ends tunes at full volume");
        ImGui::SameLine();
        widgets::textDim(changed.fadeOutMs == 0 ? "off: tunes end at full volume"
                                                : "over the end of every tune");
        ImGui::EndTable();
    }

    ImGui::SeparatorText("Display");
    if (ImGui::Checkbox("Show a banner in the top bar", &changed.showBanner)) {
        any |= changed.showBanner != settings.showBanner;
    }
    ImGui::SetItemTooltip("After the volume: flipSID's own, or an image of yours");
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
    ImGui::SetItemTooltip("Your banner fills the top bar's whole height and reaches its right "
                          "edge, without its margins");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    {
        int fps = static_cast<int>(settings.playingFps);
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("60").x + ImGui::GetStyle().FramePadding.x * 2.0f +
                                (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x) * 2.0f);
        if (ImGui::InputInt("##playingFps", &fps, 1, 5)) {
            changed.playingFps = static_cast<std::uint32_t>(
                std::clamp(fps, static_cast<int>(minPlayingFps), static_cast<int>(maxPlayingFps)));
            any |= changed.playingFps != settings.playingFps;
        }
        ImGui::SetItemTooltip("How often the window draws while a tune plays: the seek bar, the "
                              "time and a long title scrolling on the display. Fewer use less "
                              "power; moving the mouse draws more anyway.");
        ImGui::SameLine();
        widgets::textDim("frames a second while playing");
    }

    ImGui::SeparatorText("Dropped files");
    if (ImGui::Checkbox("Play dropped files at once", &changed.playDropped)) {
        any |= changed.playDropped != settings.playDropped;
    }
    ImGui::SetItemTooltip("Files and folders dropped on the window go to the end of the "
                          "playlist; this plays the first of them too.");

    ImGui::End();
    if (any) {
        edits.settings = std::move(changed);
    }
    return edits;
}

} // namespace flipsid::ui
