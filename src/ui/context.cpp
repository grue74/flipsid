// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/context.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>

#include <imgui.h>
#include <imgui_internal.h> // input queue, hover and settings timers
#include <implot.h>

namespace flipsid::ui {

bool setupContext(const char* iniPath, float contentScale)
{
    ImGuiIO& io = ImGui::GetIO();
    // No multi-viewports: panels stay inside the main window, which keeps a single GL
    // context and a single window to pace.
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = iniPath;
    // A blinking text cursor would mean two frames a second whenever a text field has
    // focus, for nothing.
    io.ConfigInputTextCursorBlink = false;

    // ImPlot's state for the filter curve graphs, one per ImGui context.
    if (ImPlot::GetCurrentContext() == nullptr) {
        ImPlot::CreateContext();
    }

    const bool fontsLoaded = loadFonts(*io.Fonts, currentTheme());
    applyTheme(contentScale);
    return fontsLoaded;
}

void destroyContext()
{
    if (ImPlot::GetCurrentContext() != nullptr) {
        ImPlot::DestroyContext();
    }
    ImGui::DestroyContext();
}

void scheduleImGuiFrames(FrameScheduler& scheduler, FrameScheduler::TimePoint now)
{
    using std::chrono::milliseconds;
    const ImGuiContext& g = *ImGui::GetCurrentContext();

    if (!g.InputEventsQueue.empty()) {
        scheduler.requestFrame();
    }

    // Tooltips wait for the mouse to rest (style.HoverStationaryDelay) and then for
    // style.HoverDelayNormal: well under a second, after which hovering needs no frames.
    // 50 ms steps show them at most 50 ms late.
    const bool delayedHover = g.HoverItemDelayId != 0 && g.HoverItemDelayTimer < 1.0f;
    const bool recentHover = g.HoveredId != 0 && g.HoveredIdTimer < 1.0f;
    if (delayedHover || recentHover) {
        scheduler.requestFrameAt(now + milliseconds(50));
    }

    if (ImGui::IsAnyMouseDown()) {
        scheduler.requestFrameAt(now + milliseconds(33));
    }

    // A modal's dim fades in over about 170 ms and out over 100 (DeltaTime x 6 and x 10 a
    // frame): the settle frames after the click that opened it stop it at a third, so the
    // full dim waited for the next mouse move. Frames until it's all there, or all gone.
    if (g.DimBgRatio > 0.0f && g.DimBgRatio < 1.0f) {
        scheduler.requestFrame();
    }

    if (g.SettingsDirtyTimer > 0.0f) {
        const auto delay = std::chrono::duration<float>(g.SettingsDirtyTimer);
        scheduler.requestFrameAt(
            now + std::chrono::ceil<FrameScheduler::Duration>(delay) + milliseconds(1));
    }
}

} // namespace flipsid::ui
