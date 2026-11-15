// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"
#include <flipsid/common/file_io.h>
#include <flipsid/ui/about_window.h>
#include <flipsid/ui/fonts.h>
#include <imgui.h>

#include <string>

namespace flipsid::ui {

std::string versionLine(const AboutView& view)
{
    std::string line = "flipSID " + view.version + " (" + view.build + " build)";
    if (!view.libraries.empty()) {
        line += ", " + view.libraries;
    }
    if (!view.platform.empty()) {
        line += ", " + view.platform;
    }
    return line;
}

void AboutWindow::open()
{
    open_ = true;
    focus_ = true;
}

AboutCommands AboutWindow::draw(const AboutView& view)
{
    AboutCommands commands;
    if (!open_) {
        return commands;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
    if (!widgets::beginModal(aboutWindowName, open_, flags)) {
        return commands;
    }
    // Escape closes it, as the Settings and HVSC windows do.
    if (widgets::modalEscape()) {
        open_ = false;
    }
    const float width = ImGui::GetFontSize() * 30.0f;
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);

    ImGui::PushFont(fonts().heading, fonts().titleSize);
    ImGui::TextUnformatted("flipSID");
    ImGui::PopFont();
    // As README.md's first line says it.
    ImGui::TextUnformatted("by");
    ImGui::SameLine(0.0f, ImGui::CalcTextSize(" ").x);
    ImGui::TextLinkOpenURL("Alumni", "https://thealumni.fi/");
    ImGui::Text("Version %s (%s build)", view.version.c_str(), view.build.c_str());
    ImGui::TextUnformatted(copyrightNotice);
    widgets::wrappedText("A small, fast player for Commodore 64 SID music. Free software under the "
                         "GNU General Public License, version 2 or later.",
                         width, ImGui::GetStyleColorVec4(ImGuiCol_Text));
    ImGui::Spacing();

    if (ImGui::BeginTable("##about", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("label");
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        const auto row = [](const char* label) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            widgets::textDim(label);
            ImGui::TableNextColumn();
        };
        row("Website");
        ImGui::TextLinkOpenURL("flipsid.thealumni.fi", "https://flipsid.thealumni.fi/");
        row("Bugs, ideas");
        ImGui::TextLinkOpenURL("GitLab issues", issuesUrl);
        widgets::setItemTooltip("%s", issuesUrl);
        row("Built with");
        ImGui::TextUnformatted(view.libraries.c_str());
        row("Platform");
        ImGui::TextUnformatted(view.platform.c_str());
        if (!view.logFile.empty()) {
            row("Log");
            if (widgets::pathText("log", view.logFile, widgets::PathKind::File, width, dim)) {
                commands.reveal = view.logFile;
            }
        }
        if (!view.settingsFolder.empty()) {
            row("Settings");
            if (widgets::pathText("settings", view.settingsFolder, widgets::PathKind::Folder, width, dim)) {
                commands.openFolder = view.settingsFolder;
            }
        }
        // The notices distribution needs (#243): the GPL and the libraries' and fonts'
        // licences come in the download, beside the app. A copied-out app no longer has
        // them beside it, so the source is named too.
        row("Licenses");
        {
            // The names are links while the files are there (the user's design, 2026-11-15).
            const float gap = ImGui::CalcTextSize(" ").x;
            if (view.copyingFile.empty()) {
                ImGui::TextUnformatted("COPYING.txt");
            } else if (ImGui::TextLink("COPYING.txt")) {
                commands.reveal = view.copyingFile;
            }
            ImGui::SameLine(0.0f, gap);
            ImGui::TextUnformatted("and");
            ImGui::SameLine(0.0f, gap);
            if (view.licensesFolder.empty()) {
                ImGui::TextUnformatted("licenses/");
            } else if (ImGui::TextLink("licenses/")) {
                commands.openFolder = view.licensesFolder;
            }
            ImGui::SameLine(0.0f, gap);
            ImGui::TextUnformatted("in the download");
        }
        row("Source");
        ImGui::TextLinkOpenURL("gitlab.com/dahliazone/c64/flipsid", sourceUrl);
        widgets::setItemTooltip("%s", sourceUrl);
        ImGui::EndTable();
    }
    ImGui::Spacing();

    // The same words as README.md's and README.txt's Support sections.
    ImGui::SeparatorText("Support");
    widgets::wrappedText("flipSID's development was kindly supported by Finer Things Software. To support "
                         "flipSID, try out their products.",
                         width, ImGui::GetStyleColorVec4(ImGuiCol_Text));
    // The SDL3 backend opens it with SDL_OpenURL, in the default browser.
    ImGui::TextLinkOpenURL("finerthings.software", "http://finerthings.software/");
    ImGui::Spacing();

    // A crash or a problem report wants the log, and which build it came from.
    ImGui::BeginDisabled(view.logFile.empty());
    if (ImGui::Button("Open Log Folder")) {
        commands.openFolder = fileio::utf8FromPath(fileio::pathFromUtf8(view.logFile).parent_path());
    }
    ImGui::EndDisabled();
    widgets::setItemTooltip("The log of this run (flipsid.log) and of the one before (flipsid.log.1)");
    ImGui::SameLine();
    if (ImGui::Button("Copy Version")) {
        ImGui::SetClipboardText(versionLine(view).c_str());
    }
    widgets::setItemTooltip("%s", versionLine(view).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Close")) {
        open_ = false;
    }
    widgets::endModal(open_);
    return commands;
}

} // namespace flipsid::ui
