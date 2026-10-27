// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"
#include <flipsid/ui/hardsid_setup_window.h>
#include <imgui.h>

#include <string>

namespace flipsid::ui {
namespace {

enum class System { Linux, Windows, MacOs };

#if defined(_WIN32)
constexpr System thisSystem = System::Windows;
#elif defined(__APPLE__)
constexpr System thisSystem = System::MacOs;
#else
constexpr System thisSystem = System::Linux;
#endif

// How long "Copied" stays beside a command.
constexpr double copiedSeconds = 2.0;

} // namespace

void HardSidSetupWindow::open(HardSidHelpTopic topic)
{
    open_ = true;
    focus_ = true;
    select_ = topic;
}

void HardSidSetupWindow::draw()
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
    if (!ImGui::Begin(hardsidSetupWindowName, &open_, flags)) {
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
    // A step: what it does, then its command in a field that can be selected from, with
    // Copy beside it. One at a time, as a terminal takes them.
    std::size_t row = 0;
    const auto step = [&](std::string_view what, const std::string& line) {
        paragraph(what, text);
        ImGui::PushID(static_cast<int>(row++));
        const float copyWidth = ImGui::CalcTextSize("Copied").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - copyWidth - ImGui::GetStyle().ItemSpacing.x);
        std::string shown = line; // ReadOnly: ImGui doesn't write to it
        ImGui::InputText("##command", shown.data(), shown.size() + 1, ImGuiInputTextFlags_ReadOnly);
        ImGui::SameLine();
        const bool justCopied = copied_ == line && ImGui::GetTime() - copiedAt_ < copiedSeconds;
        if (ImGui::Button(justCopied ? "Copied###copy" : "Copy###copy", ImVec2(copyWidth, 0.0f))) {
            ImGui::SetClipboardText(line.c_str());
            copied_ = line;
            copiedAt_ = ImGui::GetTime();
        }
        ImGui::SetItemTooltip("Copies the command, to paste into a terminal");
        ImGui::PopID();
        ImGui::Spacing();
    };
    const std::string writeRule = std::string(" | sudo tee ") + hardsidUdevRuleFile;
    const std::string reload = "sudo udevadm control --reload-rules";
    const std::string trigger = "sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581";
    const char* afterwards = "Then press Test on the HardSID's row. Still refused: replug the unit.";

    if (!ImGui::BeginTabBar("##topics")) {
        ImGui::End();
        return;
    }
    const auto topicFlags = [&](HardSidHelpTopic topic) {
        return select_ == topic ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    };
    const bool access = ImGui::BeginTabItem("Access", nullptr, topicFlags(HardSidHelpTopic::Access));
    // Only this system's steps (user decision, 2026-10-26): the others' are in README.md.
    // A plain if, so every system's text is compiled everywhere.
    if (access && thisSystem == System::Linux) {
        paragraph("Linux lets a program open a USB device only if your user may use it. A udev "
                  "rule allows the HardSID units (4U, UPlay, Uno). It's a one-time setup: the "
                  "rule stays through reboots and replugs.",
                  text);
        ImGui::Spacing();
        // By the distribution's init, which decides the rule (user request, 2026-10-26).
        if (ImGui::BeginTabBar("##linux")) {
            if (ImGui::BeginTabItem("Distros with systemd")) {
                paragraph("Arch, Manjaro, Garuda, Debian, Ubuntu, Mint, Fedora, openSUSE. Tested on "
                          "Garuda (Arch).",
                          dim);
                ImGui::Spacing();
                step("1. Give the HardSID units to the logged-in user:",
                     "echo '" + std::string(hardsidUdevRule) + "'" + writeRule);
                step("2. Load the new rule:", reload);
                step("3. Apply it to a unit that is plugged in:", trigger);
                paragraph(afterwards, text);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Without systemd")) {
                paragraph("Alpine, Void, Gentoo with OpenRC. Not tested.", dim);
                ImGui::Spacing();
                step("1. Let every user of this computer open the HardSID units:",
                     "echo '" + std::string(hardsidUdevRuleNoLogind) + "'" + writeRule);
                step("2. Load the new rule:", reload);
                step("3. Apply it to a unit that is plugged in:", trigger);
                paragraph(afterwards, text);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Undo")) {
                ImGui::Spacing();
                step("1. Remove the rule:", std::string("sudo rm ") + hardsidUdevRuleFile);
                step("2. Load the rules without it:", reload);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    if (access && thisSystem == System::Windows) {
        paragraph("Windows needs the WinUSB driver on the unit, in place of the vendor's, once "
                  "per model. Not tested with flipSID yet.",
                  text);
        ImGui::Spacing();
        paragraph("1. If the official HardSID driver is installed: in Device Manager, uninstall the "
                  "HardSID with \"Delete the driver software for this device\" ticked, and restart.",
                  text);
        ImGui::Spacing();
        // The SDL3 backend opens it with SDL_OpenURL, in the default browser.
        ImGui::TextUnformatted("2. Download Zadig from");
        ImGui::SameLine();
        ImGui::TextLinkOpenURL("zadig.akeo.ie", "https://zadig.akeo.ie/");
        ImGui::SetItemTooltip("Opens https://zadig.akeo.ie/ in your browser");
        ImGui::Spacing();
        paragraph("3. In Zadig, with the unit on, pick \"HardSID 4U\" (USB ID 6581 8580; UPlay "
                  "8581, Uno 8582), choose WinUSB and press Install Driver.",
                  text);
        // Zadig hides devices that have a driver, unless Options > List All Devices is on.
        paragraph("HardSID missing from Zadig's list? The official driver is still installed: go "
                  "back to step 1. Don't use Options > List All Devices to get around it.",
                  dim);
    }
    if (access && thisSystem == System::MacOs) {
        paragraph("Nothing to set up. A refused open means another program has the unit, such "
                  "as ACID64 or another flipSID: quit it, then press Test.",
                  text);
    }
    if (access) {
        ImGui::EndTabItem();
    }
    // Another USB device that streams beside the unit (#421; found with a sound card on
    // Linux, 2026-10-26). Anything isochronous reserves bandwidth the same way: a headset,
    // a microphone, a webcam (user request, 2026-10-27: not only sound cards).
    if (ImGui::BeginTabItem("Dropouts", nullptr, topicFlags(HardSidHelpTopic::Dropouts))) {
        if (thisSystem == System::Windows) {
            // Windows refuses the second one outright (the same machine and ports as the
            // Linux finding, 2026-10-27).
            paragraph("The HardSID 4U reserves part of its USB bus as soon as it's switched on, "
                      "whether a program uses it or not. Another USB device that streams on the "
                      "same USB controller (a second HardSID, a sound card, headset, microphone or "
                      "webcam) may then not get enough, and Windows refuses whichever of the two comes second: the device "
                      "won't work (a sound card won't open), or the HardSID doesn't start (Code 10 in "
                      "Device Manager). Unticking the HardSID doesn't free the bandwidth; its power "
                      "switch does.",
                      text);
        } else {
            paragraph("The HardSID 4U reserves part of its USB bus as soon as it's plugged in. "
                      "Another USB device that streams on the same USB controller (a second HardSID, "
                      "a sound card, headset, microphone or webcam) may then not get enough: a sound card drops out "
                      "about once a second, the computer's audio stutters, and the HardSID runs dry "
                      "and slows down.",
                      text);
        }
        ImGui::Spacing();
        paragraph("Give them separate shares of USB:", text);
        paragraph("- Plug that device, or the HardSID, into a port on another USB controller: "
                  "the back ports instead of the front ones, for example.",
                  text);
        paragraph("- Or plug that device into a USB 2.0 hub: the devices behind a hub get a "
                  "share of their own.",
                  text);
        // Two units reserve twice, near a whole full-speed share (#424; unverified).
        paragraph("- With two HardSIDs: give each its own USB controller, or put each behind its "
                  "own USB 2.0 hub.",
                  text);
        paragraph("- Or, to listen to the HardSID only, turn off Play through this computer in the "
                  "Output panel: then no sound card is used at all.",
                  text);
        ImGui::Spacing();
        if (thisSystem == System::Linux) {
            step("See which bus each device is on (the same Bus number shares it):", "lsusb -t");
            step("See whether the kernel refused a device its bandwidth:",
                 "journalctl -k -b | grep -i 'not enough bandwidth'");
        }
        if (thisSystem == System::Windows) {
            paragraph("After moving a cable, switch the HardSID off and on, so that Windows starts "
                      "it again.",
                      text);
            ImGui::Spacing();
        }
        paragraph("Seen with a USB sound card beside a HardSID 4U on Linux; behind a USB 2.0 hub "
                  "both played cleanly.",
                  dim);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    select_.reset();
    ImGui::Spacing();
    if (ImGui::Button("Close")) {
        open_ = false;
    }
    ImGui::End();
}

} // namespace flipsid::ui
