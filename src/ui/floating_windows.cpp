// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Frames for floating windows (DESIGN §5.8, user request 2026-11-10): Settings, the theme
// editor, the HVSC window, a panel dragged out of the dock. ImGui draws them with the same
// border as everything else and no shadow, so they blend into the panels under them. At
// the end of the frame, each gets a border in the theme's floating colour, and the front
// one a brighter border and a soft shadow. The front window is above every other, so its
// shadow, drawn in its own list past its edge, falls on the windows under it and never
// on a tooltip above it.

#include <flipsid/ui/floating_windows.h>

#include <flipsid/ui/theme.h>

#include <imgui.h>
#include <imgui_internal.h> // ImGuiWindow, the window list

#include <algorithm>
#include <cmath>
#include <vector>

namespace flipsid::ui {
namespace {

// A window that floats over the panels: a root window with a title bar, or a dock node of
// its own floating with its tabs (its host has no title bar). Not menus and tooltips;
// modals yes, their dim doesn't frame them. Not the dockspace, the top bar or the status
// bar, which have no title bar.
bool isFloating(const ImGuiWindow* window)
{
    // Not ImGui's fallback window, which is begun every frame and hidden only at its end.
    if (!window->Active || window->Hidden || window->IsFallbackWindow || window->RootWindow != window) {
        return false;
    }
    if (window->DockNodeAsHost != nullptr) {
        return window->DockNodeAsHost->IsFloatingNode();
    }
    if (window->DockIsActive) {
        return false;
    }
    const ImGuiWindowFlags flags = window->Flags;
    if ((flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoTitleBar)) != 0) {
        return false;
    }
    if ((flags & ImGuiWindowFlags_Popup) != 0 && (flags & ImGuiWindowFlags_Modal) == 0) {
        return false;
    }
    return true;
}

} // namespace

void drawFloatingWindowFrames()
{
    ImGuiContext* g = ImGui::GetCurrentContext();
    if (g == nullptr) {
        return;
    }
    const float border = std::round(themeMetric(OwnMetric::FloatingBorder));
    const float shadow = std::round(themeMetric(OwnMetric::FloatingShadow));
    const ImVec4 shadowColor = themeColor(Color::FloatingShadow);
    if (border <= 0.0f && (shadow <= 0.0f || shadowColor.w <= 0.0f)) {
        return;
    }
    // Back to front, as they're drawn: the last is the front one.
    std::vector<ImGuiWindow*> floating;
    for (ImGuiWindow* window : g->Windows) {
        if (isFloating(window)) {
            floating.push_back(window);
        }
    }
    for (std::size_t i = 0; i < floating.size(); ++i) {
        ImGuiWindow* window = floating[i];
        const bool front = i + 1 == floating.size();
        const ImVec2 min = window->Pos;
        const ImVec2 max(window->Pos.x + window->Size.x, window->Pos.y + window->Size.y);
        const float rounding = window->WindowRounding;
        if (front && shadow > 0.0f && shadowColor.w > 0.0f) {
            // Rings of one pixel, fading out, from the edge outwards: a soft shadow all
            // round, as ImGui has none. In the window's own draw list with the clip rect
            // widened by the shadow: that list renders at the window's place in the
            // order, over the windows under it and under the tooltips and popups above
            // it. (On the foreground list it lay over a tooltip that reached past the
            // window's edge; the user, 2026-11-16.) Outside the edge, so not on the
            // window itself.
            ImDrawList* draw = window->DrawList;
            draw->PushClipRect(ImVec2(min.x - shadow, min.y - shadow),
                               ImVec2(max.x + shadow, max.y + shadow), false);
            const int rings = static_cast<int>(shadow);
            for (int r = 1; r <= rings; ++r) {
                const float t = 1.0f - static_cast<float>(r - 1) / static_cast<float>(rings);
                ImVec4 c = shadowColor;
                c.w *= t * t;
                const float d = static_cast<float>(r) - 0.5f;
                draw->AddRect(ImVec2(min.x - d, min.y - d), ImVec2(max.x + d, max.y + d),
                              ImGui::ColorConvertFloat4ToU32(c), rounding + d, 1.0f);
            }
            draw->PopClipRect();
        }
        if (border > 0.0f) {
            // Inside the window's edge, in its own draw list: over its contents' edge,
            // under whatever floats above it.
            const ImVec4 c = themeColor(front ? Color::FloatingBorderFront : Color::FloatingBorder);
            if (c.w > 0.0f) {
                ImDrawList* draw = window->DrawList;
                draw->PushClipRect(min, max, false);
                const float inset = border * 0.5f;
                draw->AddRect(ImVec2(min.x + inset, min.y + inset), ImVec2(max.x - inset, max.y - inset),
                              ImGui::ColorConvertFloat4ToU32(c), std::max(0.0f, rounding - inset), border);
                draw->PopClipRect();
            }
        }
    }
}

} // namespace flipsid::ui
