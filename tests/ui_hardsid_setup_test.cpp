// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > HardSID USB Setup... (hardsid_setup_window.h, #419), drawn by ImGui without a
// window: the commands to copy, the way to it from a refused unit's row, and the READMEs
// saying the same rule.

#include "fixtures/headless_imgui.h"

#include <flipsid/ui/hardsid_setup_window.h>
#include <flipsid/ui/main_window.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#ifndef FLIPSID_SOURCE_DIR
#error "FLIPSID_SOURCE_DIR must name the source tree (set in tests/CMakeLists.txt)"
#endif

namespace flipsid::ui {
namespace {

std::string readSource(const char* relative)
{
    std::ifstream in(std::string(FLIPSID_SOURCE_DIR) + "/" + relative, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST_CASE("hardsid setup: the READMEs and the shipped file carry the window's rule")
{
    for (const char* file : {"README.md", "assets/dist/README.txt.in", "assets/dist/linux/70-hardsid.rules"}) {
        CAPTURE(file);
        const std::string text = readSource(file);
        REQUIRE_FALSE(text.empty());
        CHECK(text.find(hardsidUdevRule) != std::string::npos);
    }
    // The one-line command, as the window writes it.
    const std::string command = "echo '" + std::string(hardsidUdevRule) + "' | sudo tee " + hardsidUdevRuleFile;
    CHECK(readSource("README.md").find(command) != std::string::npos);
    CHECK(readSource("assets/dist/README.txt.in").find(command) != std::string::npos);
}

TEST_CASE("hardsid setup: the window's commands copy one at a time, and Escape closes it")
{
    test::HeadlessImGui imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    HardSidSetupWindow window;
    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                window.draw();
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(2);
    CHECK(text.empty()); // not open
    window.open();
    frames(3);
    REQUIRE(window.isOpen());
    CHECK(text.find("HardSID") != std::string::npos);
#if defined(__linux__)
    // This system's section is open: Linux's commands are there.
    CHECK(text.find("udevadm control --reload-rules") != std::string::npos);
    // The tab for distros with systemd is in front: its rule, not the other's.
    CHECK(text.find(hardsidUdevRule) != std::string::npos);
    CHECK(text.find(hardsidUdevRuleNoLogind) == std::string::npos);
    CHECK(text.find("Without systemd") != std::string::npos);
#endif

    // The first Copy button copies the first command of the open section.
    ImGuiWindow* found = ImGui::FindWindowByName(hardsidSetupWindowName);
    REQUIRE(found != nullptr);
    ImGui::SetClipboardText("");
    // Row 0 of the first tab, as ImGui makes its id: the pages' tab bar and Access, the
    // distributions' tab bar and its first tab, then the row.
    const ImGuiID topics = ImHashStr("##topics", 0, found->ID);
    const ImGuiID access = ImHashStr("Access", 0, topics);
    const ImGuiID tabBar = ImHashStr("##linux", 0, access);
    const ImGuiID tab = ImHashStr("Distros with systemd", 0, tabBar);
    const int row = 0;
    const ImGuiID first = ImHashStr("Copy###copy", 0, ImHashData(&row, sizeof(row), tab));
    ImGui::ActivateItemByID(first);
    frames(3);
#if defined(__linux__)
    CHECK(std::string(ImGui::GetClipboardText()) ==
          "echo '" + std::string(hardsidUdevRule) + "' | sudo tee " + hardsidUdevRuleFile);
    CHECK(text.find("Copied") != std::string::npos);
#endif

    ImGui::FocusWindow(found);
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frames(1);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frames(1);
    CHECK_FALSE(window.isOpen());
}

TEST_CASE("hardsid setup: Help's menu item and a refused unit's row lead to it")
{
    test::HeadlessImGui imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    MainWindow main;
    UsbSidDeviceSettings settings;
    settings.id = "aaaa0001";
    settings.name = "HardSID";
    std::vector<OutputView::UsbSidDevice> devices(1);
    OutputView::UsbSidDevice& device = devices[0];
    device.settings = &settings;
    device.state = "Failed";
    device.problem = true;
    device.message = "The system refused to open the unit (USB: access denied).";
    device.setupHelp = true;
    OutputView output;
    output.usbSidDevices = devices;

    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 3400.0f);
    std::string text;
    Commands commands;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                commands = main.draw({}, output);
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(3);
    // The Output panel is a tab: in front, as a click on its tab puts it.
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);
    // The state, the button and the reason, on the name's line; the reason isn't said
    // again below.
    CHECK(text.find("Failed") != std::string::npos);
    CHECK(text.find("Fix\xE2\x80\xA6") != std::string::npos);
    CHECK(text.find("access denied") > text.find("Fix\xE2\x80\xA6"));
    CHECK(text.find("access denied") == text.rfind("access denied"));
    // A failed test's note says the reason already: not twice.
    devices[0].testFailed = true;
    devices[0].testNote = "Test failed: the system refused to open the unit (USB: access denied)";
    frames(2);
    CHECK(text.find("access denied") == text.rfind("access denied"));
    devices[0].testFailed = false;
    devices[0].testNote = {};
    CHECK_FALSE(commands.openHardsidHelp);
    // Without the flag, neither the button nor a click on the message.
    devices[0].setupHelp = false;
    frames(2);
    CHECK(text.find("Fix") == std::string::npos);
    CHECK(text.find("Failed") != std::string::npos);
    CHECK(text.find("access denied") != std::string::npos);
}

TEST_CASE("hardsid setup: the status bar's dropout warning opens the help at Dropouts (#421)")
{
    test::HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    MainWindow main;
    HardSidSetupWindow help;
    main.setDropoutWarning("Audio keeps dropping out", "The audio device dropped out 12 times.");
    std::string text;
    std::optional<HardSidHelpTopic> asked;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                const Commands commands = main.draw({}, OutputView{});
                help.draw();
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
                if (commands.openHardsidHelp) {
                    asked = commands.openHardsidHelp;
                }
            });
        }
    };
    frames(3);
    CHECK(text.find("Audio keeps dropping out") != std::string::npos);
    // Its place on the bar, by sweeping the mouse along it; then a click.
    ImGuiWindow* bar = ImGui::FindWindowByName("##StatusBar");
    REQUIRE(bar != nullptr);
    const float y = bar->Pos.y + bar->Size.y * 0.5f;
    for (float x = bar->Pos.x + 2.0f; x < bar->Pos.x + bar->Size.x && !asked; x += 4.0f) {
        io.AddMousePosEvent(x, y);
        frames(1);
        if (ImGui::GetCurrentContext()->HoveredId != 0) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frames(1);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frames(1);
        }
    }
    REQUIRE(asked.has_value());
    CHECK(*asked == HardSidHelpTopic::Dropouts);

    // The help opens at that page: its words, not Access's.
    help.open(*asked);
    frames(3);
    CHECK(text.find("USB 2.0 hub") != std::string::npos);
    CHECK(text.find("udevadm") == std::string::npos);
#if defined(__linux__)
    CHECK(text.find("lsusb -t") != std::string::npos);
#endif
    // Opened again at Access, Access is in front.
    help.open(HardSidHelpTopic::Access);
    frames(3);
    CHECK(text.find("USB 2.0 hub") == std::string::npos);

    main.setDropoutWarning({}, {});
    frames(2);
    CHECK(text.find("Audio keeps dropping out") == std::string::npos);
}

TEST_CASE("hardsid setup: local output off with a HardSID: the Output panel says no sound card is used (#421)")
{
    test::HeadlessImGui imgui;
    ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 3400.0f);
    MainWindow main;
    OutputView output;
    output.open = true;
    output.silent = true;
    output.silentByChoice = true;
    output.localOutput = false;
    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                main.draw({}, output);
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(3);
    ImGuiWindow* panel = ImGui::FindWindowByName(outputPanelName);
    REQUIRE(panel != nullptr);
    ImGui::FocusWindow(panel);
    frames(3);
    CHECK(text.find("no sound card is used while the SID hardware plays") != std::string::npos);
    CHECK(text.find("System default (not used)") != std::string::npos);
    // Not the warning of a computer without a device, nor its Try again.
    CHECK(text.find("No audio device") == std::string::npos);
    CHECK(text.find("Try again") == std::string::npos);
    output.silentByChoice = false;
    frames(2);
    CHECK(text.find("No audio device") != std::string::npos);
    CHECK(text.find("same USB controller") == std::string::npos);
    // A sound card a running HardSID took the bandwidth of (Windows): named, with the help.
    output.bandwidthRival = "Razer USB Sound Card";
    frames(2);
    CHECK(text.find("The HardSID on the same USB controller as Razer USB Sound Card") != std::string::npos);
    // Not when the silence is chosen.
    output.silentByChoice = true;
    frames(2);
    CHECK(text.find("same USB controller") == std::string::npos);
}

} // namespace
} // namespace flipsid::ui
