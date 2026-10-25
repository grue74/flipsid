// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A menu item's dim part (#376): drawn in the secondary colour, in a submenu too.

#include "fixtures/headless_imgui.h"

#include "../src/ui/widgets.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

namespace flipsid::ui {

namespace {

// Vertices of a window's draw list in `color`.
int verticesIn(const ImGuiWindow* window, ImU32 color)
{
    int count = 0;
    for (const ImDrawVert& v : window->DrawList->VtxBuffer) {
        count += v.col == color ? 1 : 0;
    }
    return count;
}

} // namespace

TEST_CASE("menuItemWithDim draws its dim part in a submenu")
{
    test::HeadlessImGui imgui;
    ImRect subItem;
    int dim = -1;
    int plainDim = -1;
    const auto draw = [&](bool withDim) {
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::Begin("w");
        if (ImGui::GetFrameCount() == 1) {
            ImGui::OpenPopup("p");
        }
        if (ImGui::BeginPopup("p")) {
            const bool open = ImGui::BeginMenu("Sub");
            subItem = ImGui::GetCurrentContext()->LastItemData.Rect;
            if (open) {
                const ImU32 color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
                const int before = verticesIn(ImGui::GetCurrentWindow(), color);
                if (withDim) {
                    widgets::menuItemWithDim("#3 Overture", "by Rossini", "", "0:21");
                } else {
                    ImGui::MenuItem("#3 Overture", "0:21");
                }
                (withDim ? dim : plainDim) = verticesIn(ImGui::GetCurrentWindow(), color) - before;
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
        ImGui::End();
    };
    for (int i = 0; i < 4; ++i) {
        imgui.frame([&] { draw(false); });
        ImGui::GetIO().AddMousePosEvent(subItem.GetCenter().x, subItem.GetCenter().y);
    }
    for (int i = 0; i < 4; ++i) {
        imgui.frame([&] { draw(true); });
    }
    REQUIRE(plainDim >= 0);
    REQUIRE(dim >= 0);
    // The shortcut is dim either way; "by Rossini" adds its 10 glyphs' vertices.
    CHECK(dim > plainDim);
}

} // namespace flipsid::ui
