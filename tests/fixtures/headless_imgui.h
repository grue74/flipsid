// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// An ImGui context with a pretend platform and renderer, like ImGui's own imgui_impl_null
// backend: textures are marked uploaded, nothing is drawn. For tests that draw whole
// frames of the main window or of one panel, with made-up snapshots, and feed it keys and
// text.

#pragma once

#include <flipsid/ui/context.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>

#include <functional>

namespace flipsid::test {

class HeadlessImGui {
public:
    explicit HeadlessImGui(ImVec2 displaySize = ImVec2(1280.0f, 800.0f), float contentScale = 1.0f)
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = displaySize;
        fontsLoaded = ui::setupContext(nullptr, contentScale);
    }

    ~HeadlessImGui() { ui::destroyContext(); }

    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;

    // One frame, 1/60 s after the last: draw() submits the windows.
    template <typename Draw>
    void frame(Draw&& draw)
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        if (ImDrawData* data = ImGui::GetDrawData(); data && data->Textures) {
            for (ImTextureData* texture : *data->Textures) {
                if (texture->Status == ImTextureStatus_WantDestroy) {
                    texture->SetTexID(ImTextureID_Invalid);
                    texture->SetStatus(ImTextureStatus_Destroyed);
                } else if (texture->Status != ImTextureStatus_OK) {
                    texture->SetTexID(static_cast<ImTextureID>(1));
                    texture->SetStatus(ImTextureStatus_OK);
                }
            }
        }
    }

    // One frame of the main window. before runs after NewFrame(), e.g. to focus a panel.
    ui::Commands frame(ui::MainWindow& window, const PlayerSnapshot& player = {},
                       const ui::OutputView& output = {}, const ui::LibraryView& library = {},
                       const std::function<void()>& before = {})
    {
        ui::Commands commands;
        frame([&] {
            if (before) {
                before();
            }
            commands = window.draw(player, output, {}, library);
        });
        return commands;
    }

    // A key pressed and released; ImGui spreads the two over the next frames.
    static void pressKey(ImGuiKey key)
    {
        ImGui::GetIO().AddKeyEvent(key, true);
        ImGui::GetIO().AddKeyEvent(key, false);
    }

    static void type(const char* utf8) { ImGui::GetIO().AddInputCharactersUTF8(utf8); }

    bool fontsLoaded = false;
};

} // namespace flipsid::test
