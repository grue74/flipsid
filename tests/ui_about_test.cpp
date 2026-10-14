// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > About flipSID... (about_window.h), drawn by ImGui without a window: the version
// line a report needs, and the window as one of the forms that keep their keys.

#include "fixtures/headless_imgui.h"

#include <flipsid/ui/about_window.h>
#include <flipsid/ui/main_window.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <memory>
#include <string>

namespace flipsid::ui {
namespace {

AboutView madeUpView()
{
    AboutView view;
    view.version = "0.1.0";
    view.build = "release";
    view.libraries = "SDL 3.4.16, Dear ImGui 1.92.9b";
    view.platform = "macOS";
    view.logFile = "/Users/someone/Library/Application Support/flipSID/logs/flipsid.log";
    view.settingsFolder = "/Users/someone/Library/Application Support/flipSID/";
    return view;
}

TEST_CASE("about: the version line is what the log's first line says")
{
    AboutView view = madeUpView();
    CHECK(versionLine(view) == "flipSID 0.1.0 (release build), SDL 3.4.16, Dear ImGui 1.92.9b, macOS");
    view.libraries.clear();
    view.platform.clear();
    CHECK(versionLine(view) == "flipSID 0.1.0 (release build)");
    CHECK(std::string(copyrightNotice) == "Copyright (C) 2026 Max A. Vilkki a.k.a. codise");
}

TEST_CASE("about: the window opens in front, keeps the player's keys, and Escape closes it")
{
    test::HeadlessImGui imgui;
    MainWindow window;
    AboutWindow about;
    const AboutView view = madeUpView();
    auto tune = std::make_shared<TuneInfo>();
    tune->title = "Commando";
    tune->subtunes = 1;
    tune->startSubtune = 1;
    PlayerSnapshot playing;
    playing.tune = tune;
    playing.state = PlayState::Playing;
    playing.subtune = 1;

    Commands commands;
    AboutCommands asked;
    const auto frame = [&] {
        imgui.frame([&] {
            commands = window.draw(playing, {}, {}, {});
            asked = about.draw(view);
        });
    };
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    CHECK(ImGui::FindWindowByName(aboutWindowName) == nullptr);

    about.open();
    frame();
    frame();
    ImGuiWindow* shown = ImGui::FindWindowByName(aboutWindowName);
    REQUIRE(shown != nullptr);
    CHECK(shown->Active);
    CHECK(ImGui::GetCurrentContext()->NavWindow == shown);
    CHECK_FALSE(asked.openFolder.has_value());
    CHECK_FALSE(asked.reveal.has_value());

    // Space is the window's while it has focus, not the player's.
    test::HeadlessImGui::pressKey(ImGuiKey_Space);
    bool played = false;
    for (int i = 0; i < 3; ++i) {
        frame();
        played = played || commands.playPause;
    }
    CHECK_FALSE(played);

    test::HeadlessImGui::pressKey(ImGuiKey_Escape);
    for (int i = 0; i < 3; ++i) {
        frame();
    }
    CHECK_FALSE(about.isOpen());
}

} // namespace
} // namespace flipsid::ui
