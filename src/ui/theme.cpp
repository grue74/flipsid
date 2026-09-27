// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>

namespace flipsid::ui {
namespace {

constexpr ImVec4 background{0.075f, 0.078f, 0.086f, 1.0f};

} // namespace

void applyTheme(float contentScale)
{
    if (contentScale <= 0.0f) {
        contentScale = 1.0f;
    }

    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);

    style.WindowPadding = ImVec2(10.0f, 10.0f);
    style.FramePadding = ImVec2(8.0f, 4.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.WindowRounding = 4.0f;
    style.ChildRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.PopupRounding = 4.0f;
    style.GrabRounding = 3.0f;
    style.TabRounding = 3.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.WindowMenuButtonPosition = ImGuiDir_None;

    // Neutral greys instead of ImGui's blue-tinted ones; the accents stay until #139.
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.105f, 0.109f, 0.118f, 1.0f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.125f, 0.129f, 0.141f, 0.98f);
    colors[ImGuiCol_Border] = ImVec4(0.22f, 0.23f, 0.25f, 1.0f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.085f, 0.088f, 0.096f, 1.0f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.085f, 0.088f, 0.096f, 1.0f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.125f, 0.129f, 0.141f, 1.0f);
    colors[ImGuiCol_DockingEmptyBg] = background;
    colors[ImGuiCol_Text] = ImVec4(0.90f, 0.91f, 0.92f, 1.0f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.54f, 0.57f, 1.0f);

    style.ScaleAllSizes(contentScale);
    style.FontSizeBase = bodyFontSize;
    style.FontScaleDpi = contentScale;

    // Between frames only: during a frame ImGui keeps its own copy of the font size.
    ImGui::GetStyle() = style;
}

ImVec4 backgroundColor()
{
    return background;
}

} // namespace flipsid::ui
