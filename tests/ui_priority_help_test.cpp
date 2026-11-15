// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > Playback Priority Help... (priority_help_window.h, #200), drawn by ImGui without a
// window: what it says for each kind of limits, and the commands it copies.

#include "fixtures/headless_imgui.h"

#include <flipsid/ui/context.h>
#include <flipsid/ui/frame_scheduler.h>
#include <flipsid/ui/priority_help_window.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <string>

namespace flipsid::ui {
namespace {

TEST_CASE("priority help: says what the limits allow, and copies the setup one command at a time")
{
    test::HeadlessImGui imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    PriorityHelpWindow window;
    PriorityHelpView view;
    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                window.draw(view);
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(2);
    CHECK(text.empty()); // not open
    window.open();

    view = {0, 0, false, PriorityDistro::Arch};
    frames(3);
    REQUIRE(window.isOpen());
    // The verdict first.
    CHECK(text.find("Playback priority is low (nice 0)") != std::string::npos);
    CHECK(text.find("Playback priority is low (nice 0)") < text.find("flipSID just checked"));
    CHECK(text.find("Verify") != std::string::npos);
    CHECK(text.find("Undo changes") != std::string::npos);
    CHECK(text.find("sudo pacman -S --needed realtime-privileges") != std::string::npos);
    CHECK(text.find("sudo usermod -aG realtime \"$USER\"") != std::string::npos);
    // Never flipSID itself as root.
    CHECK(text.find("sudo flipsid") == std::string::npos);

    view = {0, -11, false, PriorityDistro::Arch};
    frames(2);
    CHECK(text.find("Playback priority is fine: raised (nice -11).") != std::string::npos);
    view = {0, -4, false, PriorityDistro::Arch};
    frames(2);
    CHECK(text.find("Playback priority is low (nice -4)") != std::string::npos);
    view = {0, -4, true, PriorityDistro::Arch};
    frames(2);
    CHECK(text.find("refuses it, probably") != std::string::npos);
    CHECK(text.find("Playback priority is low") != std::string::npos);
    view = {10, -4, false, PriorityDistro::Arch};
    frames(2);
    CHECK(text.find("Playback priority is fine: real time.") != std::string::npos);
    // SCHED_FIFO is a link of its own in the sentence, the priorities after it.
    CHECK(text.find("SCHED_FIFO") != std::string::npos);
    // In pieces: the wrap falls somewhere in the sentence, where depends on the font.
    CHECK(text.find("device's 11), so other programs") != std::string::npos);
    CHECK(text.find("Nothing to set up") != std::string::npos);

    // The first Copy of the first tab: the distributions' tab bar, its first tab, row 0.
    ImGuiWindow* found = ImGui::FindWindowByName(priorityHelpWindowName);
    REQUIRE(found != nullptr);
    ImGui::SetClipboardText("");
    const ImGuiID tabBar = ImHashStr("##distros", 0, found->ID);
    const ImGuiID tab = ImHashStr("Arch and derivatives", 0, tabBar);
    const int row = 0;
    ImGui::ActivateItemByID(ImHashStr("Copy###copy", 0, ImHashData(&row, sizeof(row), tab)));
    frames(3);
    CHECK(std::string(ImGui::GetClipboardText()) == "sudo pacman -S --needed realtime-privileges");
    CHECK(text.find("Copied") != std::string::npos);

    // The setup's "Go to Verify" puts that tab in front.
    CHECK(text.find("prlimit --rtprio --nice") == std::string::npos);
    ImGui::ActivateItemByID(ImHashStr("Go to Verify", 0, tab));
    frames(3);
    CHECK(text.find("prlimit --rtprio --nice") != std::string::npos);
    CHECK(text.find("DefaultLimitRTPRIO") != std::string::npos);
    CHECK(text.find("sudo pacman") == std::string::npos);
    // The sentence wraps word by word, every word kept; its names copy by a click.
    for (const char* word : {"Limits", "DefaultLimitNICE", "/etc/systemd/user.conf", "starts."}) {
        CAPTURE(word);
        CHECK(text.find(word) != std::string::npos);
    }
    const ImGuiID verify = ImHashStr("Verify", 0, tabBar);
    const int firstLink = 0;
    ImGui::SetClipboardText("");
    ImGui::ActivateItemByID(ImHashStr("DefaultLimitRTPRIO", 0, ImHashData(&firstLink, sizeof(firstLink), verify)));
    frames(3);
    CHECK(std::string(ImGui::GetClipboardText()) == "DefaultLimitRTPRIO");

    ImGui::FocusWindow(found);
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frames(1);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frames(1);
    CHECK_FALSE(window.isOpen());

    // Opened on Debian: its tab in front, with the generic setup, word for word.
    view = {0, 0, false, PriorityDistro::Debian};
    window.open();
    frames(3);
    CHECK(text.find("Debian, Ubuntu, Mint") != std::string::npos);
    CHECK(text.find("sudo pacman") == std::string::npos);
    CHECK(text.find("sudo groupadd -f -r realtime") != std::string::npos);
    CHECK(text.find("printf '%s\\n' '@realtime - rtprio 95' '@realtime - nice -19' | sudo tee "
                    "/etc/security/limits.d/99-realtime.conf") != std::string::npos);
}

TEST_CASE("priority help: the tab in front follows /etc/os-release")
{
    CHECK(distroFromOsRelease("NAME=\"Arch Linux\"\nID=arch\n") == PriorityDistro::Arch);
    // Derivatives name their parent in ID_LIKE, quoted or not, sometimes several.
    CHECK(distroFromOsRelease("NAME=Garuda\nID=garuda\nID_LIKE=arch\n") == PriorityDistro::Arch);
    CHECK(distroFromOsRelease("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\n") == PriorityDistro::Debian);
    CHECK(distroFromOsRelease("ID=debian\n") == PriorityDistro::Debian);
    CHECK(distroFromOsRelease("ID=fedora\n") == PriorityDistro::Fedora);
    CHECK(distroFromOsRelease("ID=\"rocky\"\nID_LIKE=\"rhel centos fedora\"\n") == PriorityDistro::Fedora);
    CHECK(distroFromOsRelease("ID=\"opensuse-tumbleweed\"\nID_LIKE=\"opensuse suse\"\n") == PriorityDistro::OpenSuse);
    // VERSION_ID= isn't ID=, and an unknown or missing file is Other.
    CHECK(distroFromOsRelease("VERSION_ID=arch\nID=void\n") == PriorityDistro::Other);
    CHECK(distroFromOsRelease("") == PriorityDistro::Other);
}

TEST_CASE("priority help: modal, its dim asks for frames until it has faded in, then none")
{
    test::HeadlessImGui imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    PriorityHelpWindow window;
    const auto frame = [&] { imgui.frame([&] { window.draw({}); }); };
    frame();
    window.open();
    frame();
    frame();
    ImGuiContext& g = *ImGui::GetCurrentContext();
    REQUIRE(ImGui::GetTopMostPopupModal() != nullptr);
    CHECK(std::string(ImGui::GetTopMostPopupModal()->Name) == priorityHelpWindowName);
    // Fading in: the next frame is asked for now.
    g.SettingsDirtyTimer = 0.0f;
    CHECK(g.DimBgRatio > 0.0f);
    CHECK(g.DimBgRatio < 1.0f);
    const auto now = FrameScheduler::Clock::now();
    FrameScheduler fading;
    scheduleImGuiFrames(fading, now);
    CHECK(fading.timeUntilNextFrame(now) == FrameScheduler::Duration::zero());

    // Fully in: none for it.
    for (int i = 0; i < 60; ++i) {
        frame();
    }
    g.SettingsDirtyTimer = 0.0f;
    g.HoveredId = 0;
    g.HoverItemDelayId = 0;
    CHECK(g.DimBgRatio == 1.0f);
    FrameScheduler idle;
    scheduleImGuiFrames(idle, now);
    CHECK_FALSE(idle.timeUntilNextFrame(now).has_value());
}

} // namespace
} // namespace flipsid::ui
