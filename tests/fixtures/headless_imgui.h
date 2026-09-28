// SPDX-License-Identifier: GPL-2.0-or-later
//
// An ImGui context with a pretend platform and renderer, like ImGui's own
// imgui_impl_null backend: textures are marked uploaded, nothing is drawn. For drawing the
// main window's panels in tests, frame by frame, with made-up snapshots.

#pragma once

#include <flipsid/ui/context.h>
#include <flipsid/ui/main_window.h>

#include <imgui.h>

#include <functional>

namespace flipsid::test {

class HeadlessImGui {
public:
    explicit HeadlessImGui(float contentScale = 1.0f)
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        fontsLoaded = ui::setupContext(nullptr, contentScale);
    }

    ~HeadlessImGui() { ImGui::DestroyContext(); }

    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;

    // One frame of the window. before runs after NewFrame(), e.g. to focus a panel.
    ui::Commands frame(ui::MainWindow& window, const PlayerSnapshot& player = {},
                       const ui::OutputView& output = {}, const ui::LibraryView& library = {},
                       const std::function<void()>& before = {})
    {
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        if (before) {
            before();
        }
        const ui::Commands commands = window.draw(player, output, {}, library);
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
        return commands;
    }

    bool fontsLoaded = false;
};

} // namespace flipsid::test
