// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Filter curves panel's explanations (#408): the "?" opens a popup that names the
// three curves and says why Plays runs below Fitted, and the Attenuation field says what
// the value does to the cutoff and the Q.

#include "fixtures/headless_imgui.h"

#include <flipsid/engines/engine_settings.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/filter_curves_panel.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <string>

namespace flipsid::ui {

namespace {

Profile lankilaProfile()
{
    Profile profile;
    profile.id = "lankila-test";
    profile.name = "Lankila test";
    profile.model = ChipModel::Mos6581;
    profile.sound = defaultSound(Engine::Lankila);
    return profile;
}

} // namespace

TEST_CASE("ui filter curves: the ? explains the curves and the attenuation (#408)")
{
    test::HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigErrorRecoveryEnableAssert = false;
    FilterCurvesPanel panel;
    const Profile profile = lankilaProfile();
    bool open = true;

    std::string text;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            imgui.frame([&] {
                ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, -1);
                panel.draw(&open, &profile);
                text = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            });
        }
    };
    frames(3);
    REQUIRE(text.find("Lankila test") != std::string::npos);
    CHECK(text.find("Why Plays runs below Fitted") == std::string::npos);

    // The ? is on the profile line under the toolbar: sweep the window's top rows with
    // the mouse and click whatever is hovered until the help is open. The toolbar's
    // checkboxes on the way only change what's shown.
    ImGuiWindow* window = ImGui::FindWindowByName(filterCurvesPanelName);
    REQUIRE(window != nullptr);
    const float rowHeight = ImGui::GetFrameHeightWithSpacing();
    bool explained = false;
    for (float y = window->Pos.y + window->TitleBarHeight + rowHeight * 0.5f;
         y < window->Pos.y + window->TitleBarHeight + rowHeight * 4.0f && !explained;
         y += rowHeight) {
        for (float x = window->Pos.x + 4.0f; x < window->Pos.x + window->Size.x && !explained; x += 6.0f) {
            io.AddMousePosEvent(x, y);
            frames(1);
            if (ImGui::GetCurrentContext()->HoveredId == 0) {
                continue;
            }
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frames(1);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frames(2);
            explained = text.find("Why Plays runs below Fitted") != std::string::npos;
        }
    }
    REQUIRE(explained);
    // The three curves by their legend names, the square root, and that 1 isn't "as measured".
    CHECK(text.find("Plays (quiet signals)") != std::string::npos);
    CHECK(text.find("Fitted to the chip") != std::string::npos);
    CHECK(text.find("Measured chip") != std::string::npos);
    CHECK(text.find("0.71") != std::string::npos);
    CHECK(text.find("as measured") != std::string::npos);
}

TEST_CASE("ui filter curves: Attenuation's help says what it does to the cutoff and the Q (#408)")
{
    bool found = false;
    for (const auto& field : lankilaFields6581()) {
        if (field.label == "Attenuation") {
            found = true;
            const std::string help(field.help);
            CHECK(help.find("square root") != std::string::npos);
            CHECK(help.find("0.71") != std::string::npos);
            CHECK(help.find("Q") != std::string::npos);
            CHECK(help.find("as measured") != std::string::npos);
        }
    }
    CHECK(found);
}

} // namespace flipsid::ui
