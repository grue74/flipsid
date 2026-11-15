// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The volume bar (#452): a click sets it where the mouse is, a drag follows, the wheel
// steps 5 %, and while muted it shows nothing and a click sets a level (the caller
// unmutes).

#include "../src/ui/widgets.h"

#include <flipsid/ui/context.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <optional>

namespace flipsid::ui {
namespace {

class Headless {
public:
    Headless()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(640.0f, 400.0f);
        setupContext(nullptr, 1.0f);
    }
    ~Headless() { destroyContext(); }
    Headless(const Headless&) = delete;
    Headless& operator=(const Headless&) = delete;

    struct Frame {
        std::optional<int> set;
        ImRect bar;
    };

    // One frame with the bar alone in a window, 300 px wide.
    Frame frame(int percent, bool muted)
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 200.0f));
        ImGui::Begin("volume", nullptr, ImGuiWindowFlags_NoSavedSettings);
        Frame result;
        result.set = widgets::volumeBar("vol", percent, muted, 300.0f);
        result.bar = ImGui::GetCurrentContext()->LastItemData.Rect;
        ImGui::End();
        ImGui::Render();
        if (ImDrawData* data = ImGui::GetDrawData(); data && data->Textures) {
            for (ImTextureData* texture : *data->Textures) {
                if (texture->Status != ImTextureStatus_OK) {
                    texture->SetTexID(static_cast<ImTextureID>(1));
                    texture->SetStatus(ImTextureStatus_OK);
                }
            }
        }
        return result;
    }
};

// The x of `percent` along the bar: its track is inset by 0.3 of the height at both ends.
float xOf(const ImRect& bar, int percent)
{
    const float inset = std::round(bar.GetHeight() * 0.3f);
    return bar.Min.x + inset + (bar.Max.x - bar.Min.x - 2.0f * inset) * static_cast<float>(percent) / 100.0f;
}

} // namespace

TEST_CASE("ui volume bar: a click sets the level under the mouse, a drag follows it (#452)")
{
    Headless imgui;
    ImGuiIO& io = ImGui::GetIO();
    ImRect bar;
    for (int i = 0; i < 3; ++i) {
        bar = imgui.frame(80, false).bar;
    }
    REQUIRE(bar.GetWidth() == doctest::Approx(300.0f));
    const float y = bar.GetCenter().y;

    // Resting on it changes nothing.
    io.AddMousePosEvent(xOf(bar, 30), y);
    CHECK_FALSE(imgui.frame(80, false).set);

    // Press: it goes where the mouse is at once.
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    auto pressed = imgui.frame(80, false).set;
    REQUIRE(pressed);
    CHECK(*pressed == 30);
    // Dragged on: it follows.
    io.AddMousePosEvent(xOf(bar, 55), y);
    auto dragged = imgui.frame(30, false).set;
    REQUIRE(dragged);
    CHECK(*dragged == 55);
    // Past the end: the end.
    io.AddMousePosEvent(bar.Max.x + 50.0f, y);
    auto past = imgui.frame(55, false).set;
    REQUIRE(past);
    CHECK(*past == 100);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    imgui.frame(100, false);
    // Let go: nothing more, and nothing when the level is already the one under the
    // mouse.
    CHECK_FALSE(imgui.frame(100, false).set);
}

TEST_CASE("ui volume bar: the wheel steps 5 %, within 0-100 (#452)")
{
    Headless imgui;
    ImGuiIO& io = ImGui::GetIO();
    ImRect bar;
    for (int i = 0; i < 3; ++i) {
        bar = imgui.frame(50, false).bar;
    }
    io.AddMousePosEvent(bar.GetCenter().x, bar.GetCenter().y);
    imgui.frame(50, false);
    io.AddMouseWheelEvent(0.0f, 1.0f);
    auto up = imgui.frame(50, false).set;
    REQUIRE(up);
    CHECK(*up == 55);
    io.AddMouseWheelEvent(0.0f, -1.0f);
    auto down = imgui.frame(55, false).set;
    REQUIRE(down);
    CHECK(*down == 50);
    io.AddMouseWheelEvent(0.0f, -1.0f);
    auto floor = imgui.frame(3, false).set;
    REQUIRE(floor);
    CHECK(*floor == 0);
    io.AddMouseWheelEvent(0.0f, -1.0f);
    CHECK_FALSE(imgui.frame(0, false).set); // already there
    io.AddMouseWheelEvent(0.0f, 1.0f);
    auto ceiling = imgui.frame(98, false).set;
    REQUIRE(ceiling);
    CHECK(*ceiling == 100);
}

TEST_CASE("ui volume bar: muted, it shows nothing and any setting is a new level (#452)")
{
    Headless imgui;
    ImGuiIO& io = ImGui::GetIO();
    ImRect bar;
    for (int i = 0; i < 3; ++i) {
        bar = imgui.frame(80, true).bar;
    }
    const float y = bar.GetCenter().y;
    // A click at the remembered level still counts: it's the unmute.
    io.AddMousePosEvent(xOf(bar, 80), y);
    imgui.frame(80, true);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    auto set = imgui.frame(80, true).set;
    REQUIRE(set);
    CHECK(*set == 80);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    imgui.frame(80, false);
    // The wheel from muted steps up from 0, not from the remembered level.
    io.AddMouseWheelEvent(0.0f, 1.0f);
    auto wheel = imgui.frame(80, true).set;
    REQUIRE(wheel);
    CHECK(*wheel == 5);
}

} // namespace flipsid::ui
