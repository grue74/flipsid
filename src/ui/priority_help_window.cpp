// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"
#include <flipsid/ui/priority_help_window.h>
#include <flipsid/ui/theme.h>
#include <imgui.h>

#include <cstdio>
#include <string>

namespace flipsid::ui {

void PriorityHelpWindow::open()
{
    open_ = true;
    focus_ = true;
    select_ = true;
}

PriorityDistro distroFromOsRelease(std::string_view osRelease)
{
    // ID, then ID_LIKE: a derivative names its own ID and its parent's family.
    std::string ids;
    for (const std::string_view key : {"ID=", "ID_LIKE="}) {
        std::size_t at = 0;
        while ((at = osRelease.find(key, at)) != std::string_view::npos) {
            if (at == 0 || osRelease[at - 1] == '\n') {
                const std::size_t end = osRelease.find('\n', at);
                ids += ' ';
                ids += osRelease.substr(at + key.size(), end == std::string_view::npos ? end : end - at - key.size());
                break;
            }
            at += key.size();
        }
    }
    for (char& c : ids) {
        c = c == '"' || c == '\'' ? ' ' : c;
    }
    ids += ' ';
    const auto has = [&](const char* id) { return ids.find(std::string(" ") + id + " ") != std::string::npos; };
    if (has("arch")) {
        return PriorityDistro::Arch;
    }
    if (has("debian") || has("ubuntu")) {
        return PriorityDistro::Debian;
    }
    if (has("fedora") || has("rhel") || has("centos")) {
        return PriorityDistro::Fedora;
    }
    if (has("suse") || has("opensuse")) {
        return PriorityDistro::OpenSuse;
    }
    return PriorityDistro::Other;
}

void PriorityHelpWindow::draw(const PriorityHelpView& view)
{
    if (!open_) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 44.0f, ImGui::GetFontSize() * 30.0f),
                             ImGuiCond_FirstUseEver);
    if (focus_) {
        ImGui::SetNextWindowFocus();
        focus_ = false;
    }
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse;
    if (!ImGui::Begin(priorityHelpWindowName, &open_, flags)) {
        ImGui::End();
        return;
    }
    // Escape closes it, as the Settings and About windows do.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && ImGui::Shortcut(ImGuiKey_Escape)) {
        open_ = false;
    }
    const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    const auto paragraph = [&](std::string_view words, const ImVec4& color) {
        widgets::wrappedText(words, ImGui::GetContentRegionAvail().x, color);
    };
    std::size_t row = 0;
    const auto step = [&](std::string_view what, const std::string& line) {
        paragraph(what, text);
        widgets::commandField(static_cast<int>(row++), line, copied_, copiedAt_);
        ImGui::Spacing();
    };

    // What this system allows now: the window is worth following only when it's little.
    // A click on "Go to Verify" last frame; one made this frame acts on the next.
    const bool showVerify = showVerify_;
    showVerify_ = false;

    // What flipSID just read from the system, first and short: fine in green, a problem in
    // the warning colour (a warning: playback still works). The details follow in the
    // text colour.
    const ImVec4 good = themeColor(Color::MarkerGreen); // as the mixer meter's safe range
    const ImVec4 warning = themeColor(Color::Warning);
    char line[160];
    char details[400];
    if (view.realtime > 0) {
        paragraph("Playback priority is fine: real time.", good);
        ImGui::Spacing();
        // SCHED_FIFO copies, for a search: the name of the policy, without its priority.
        char after[160];
        std::snprintf(after, sizeof(after),
                      " %d, the sound device's %d), so other programs can't push them aside. Nothing "
                      "to set up.",
                      view.realtime, view.realtime + 1);
        const widgets::TextPart parts[] = {
            {"flipSID just checked: this system lets its audio threads run at real-time priority ("},
            {"SCHED_FIFO", true},
            {after},
        };
        widgets::textWithCopies(parts, ImGui::GetContentRegionAvail().x, text, copied_, copiedAt_);
        details[0] = '\0';
    } else if (view.nice <= -11) {
        std::snprintf(line, sizeof(line), "Playback priority is fine: raised (nice %d).", view.nice);
        paragraph(line, good);
        std::snprintf(details, sizeof(details),
                      "flipSID just checked: %s, but its audio threads run at a raised priority, "
                      "enough for most loads. Real time would be stronger still: the setup below "
                      "allows it.",
                      view.realtimeRefused ? "the system refuses them real-time priority although your "
                                             "limits allow it (RT group scheduling?)"
                                           : "this system doesn't allow real-time priority");
    } else {
        std::snprintf(line, sizeof(line), "Playback priority is low (nice %d): playback may skip when the "
                                          "computer is busy.",
                      view.nice);
        paragraph(line, warning);
        if (view.realtimeRefused) {
            std::snprintf(details, sizeof(details),
                          "flipSID just checked: your limits allow real-time priority, but the system "
                          "refuses it, probably because flipSID's control group has no real-time share "
                          "(RT group scheduling). The setup below won't change that.");
        } else {
            std::snprintf(details, sizeof(details),
                          "flipSID just checked: this system allows its audio threads neither real-time "
                          "priority nor nice -11, so programs at a higher priority, or a very busy "
                          "computer, can starve them. The one-time setup below allows real time.");
        }
    }
    if (details[0] != '\0') {
        ImGui::Spacing();
        paragraph(details, text);
    }
    ImGui::Spacing();
    paragraph("Linux gives real-time priority only to the users its limits allow. The setup adds "
              "your user to a group that has them, and needs your password once. flipSID itself "
              "never has to run as root.",
              text);
    ImGui::Spacing();

    const std::string join = std::string("sudo usermod -aG ") + priorityGroup + " \"$USER\"";
    const std::string leave = std::string("sudo gpasswd -d \"$USER\" ") + priorityGroup;
    // After each setup: the restart, and the way to the tab that tells whether it worked.
    const auto restartNote = [&] {
        paragraph("Then restart the computer: logging out isn't always enough, since the desktop "
                  "can keep the limits it started with. After the restart, the Verify tab shows how "
                  "to check that it worked.",
                  text);
        if (ImGui::SmallButton("Go to Verify")) {
            showVerify_ = true;
        }
    };
    // The same for every distribution without a package for it (all checked: Debian 12+,
    // Ubuntu 22.04+, Fedora 43, openSUSE).
    const auto generic = [&](int first) {
        const std::string n1 = std::to_string(first) + ". ";
        const std::string n2 = std::to_string(first + 1) + ". ";
        const std::string n3 = std::to_string(first + 2) + ". ";
        step(n1 + "Make the group, if there isn't one:", std::string("sudo groupadd -f -r ") + priorityGroup);
        step(n2 + "Give it the limits:", std::string("printf '%s\\n' ") + priorityLimitsLines + " | sudo tee " +
                                             priorityLimitsFile);
        step(n3 + "Add your user to it:", join);
        restartNote();
    };
    const auto tabFlags = [&](PriorityDistro distro) {
        return select_ && view.distro == distro ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    };
    if (ImGui::BeginTabBar("##distros")) {
        if (ImGui::BeginTabItem("Arch and derivatives", nullptr, tabFlags(PriorityDistro::Arch))) {
            paragraph("Arch, Manjaro, EndeavourOS, Garuda, CachyOS. Tested on Garuda.", dim);
            ImGui::Spacing();
            step("1. Install the limits for the realtime group (Garuda has them already):",
                 "sudo pacman -S --needed realtime-privileges");
            step("2. Add your user to the group:", join);
            restartNote();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Debian and Ubuntu", nullptr, tabFlags(PriorityDistro::Debian))) {
            paragraph("Debian, Ubuntu, Mint, Pop!_OS. Not tested.", dim);
            ImGui::Spacing();
            generic(1);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Fedora", nullptr, tabFlags(PriorityDistro::Fedora))) {
            paragraph("Fedora, and RHEL and CentOS Stream 9 or later. Not tested.", dim);
            ImGui::Spacing();
            generic(1);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("openSUSE", nullptr, tabFlags(PriorityDistro::OpenSuse))) {
            paragraph("openSUSE Tumbleweed, openSUSE Leap. Not tested.", dim);
            ImGui::Spacing();
            step("1. See whether logins apply limits at all (a line means they do: skip to step 3):",
                 "grep pam_limits /etc/pam.d/common-session");
            step("2. Only if it printed nothing, turn them on:", "sudo pam-config -a --limits");
            step("3. Make the folder for the limits (openSUSE keeps its own elsewhere):",
                 "sudo mkdir -p /etc/security/limits.d");
            generic(4);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Other distros", nullptr, tabFlags(PriorityDistro::Other))) {
            paragraph("Any distribution whose logins apply /etc/security/limits.d (pam_limits): "
                      "most do. Not tested.",
                      dim);
            ImGui::Spacing();
            generic(1);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Verify", nullptr, showVerify ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
            paragraph("After the restart, in a terminal opened from the desktop:", text);
            ImGui::Spacing();
            step("Your user's groups (\"realtime\" should be among them):", "groups");
            step("The limits: RTPRIO 11 or more allows real time; NICE 31 or more allows nice -11 (0 and 0: "
                 "none):",
                 "prlimit --rtprio --nice");
            paragraph("Then open this window again: its first line says what flipSID gets now. The log "
                      "names each audio thread's priority too (Help > Open Log Folder).",
                      text);
            ImGui::Spacing();
            const widgets::TextPart userConf[] = {
                {"Limits right but flipSID still at normal priority: look for "},
                {"DefaultLimitRTPRIO", true},
                {" or "},
                {"DefaultLimitNICE", true},
                {" in "},
                {"/etc/systemd/user.conf", true},
                {", which can lower them for every program the desktop starts."},
            };
            widgets::textWithCopies(userConf, ImGui::GetContentRegionAvail().x, text, copied_, copiedAt_);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Undo changes")) {
            paragraph("Arch and derivatives:", text);
            ImGui::Spacing();
            step("Take your user out of the group:", leave);
            paragraph("The other distributions:", text);
            ImGui::Spacing();
            step("1. Take your user out of the group:", leave);
            step("2. Remove the limits:", std::string("sudo rm ") + priorityLimitsFile);
            step("3. Remove the group:", std::string("sudo groupdel ") + priorityGroup);
            paragraph("On openSUSE, if step 2 of its setup turned limits on: sudo pam-config -d --limits. "
                      "Then restart the computer.",
                      text);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    select_ = false;
    ImGui::Spacing();
    if (ImGui::Button("Close")) {
        open_ = false;
    }
    ImGui::End();
}

} // namespace flipsid::ui
