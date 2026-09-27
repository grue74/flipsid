// SPDX-License-Identifier: GPL-2.0-or-later

#include "widgets.h"

#include <imgui_internal.h> // ImFormatString

#include <algorithm>
#include <cmath>
#include <string>

namespace flipsid::ui::widgets {

bool segmented(const char* id, int& selected, std::span<const char* const> labels, float height)
{
    const auto count = static_cast<int>(labels.size());
    if (count == 0) {
        return false;
    }
    ImGui::PushID(id);
    // A group, so a tooltip or hover test after this call covers the whole control.
    ImGui::BeginGroup();
    const ImGuiStyle& style = ImGui::GetStyle();
    // One pixel between segments reads as one control; a normal item gap reads as separate
    // buttons.
    const float gap = std::max(1.0f, std::floor(style.FrameBorderSize));
    const float width = ImGui::GetContentRegionAvail().x;
    const float segment = std::max(1.0f, (width - gap * static_cast<float>(count - 1)) / count);
    if (height <= 0.0f) {
        height = ImGui::GetFrameHeight();
    }

    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, style.ItemSpacing.y));
    for (int i = 0; i < count; ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        const bool isSelected = i == selected;
        if (isSelected) {
            ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_ButtonActive]);
        }
        // The last segment takes what rounding left over, so the row ends flush.
        const float w = i == count - 1 ? std::max(1.0f, ImGui::GetContentRegionAvail().x) : segment;
        ImGui::PushID(i);
        if (ImGui::Button(labels[static_cast<std::size_t>(i)], ImVec2(w, height)) && !isSelected) {
            selected = i;
            changed = true;
        }
        ImGui::PopID();
        if (isSelected) {
            ImGui::PopStyleColor(2);
        }
    }
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

bool iconButton(const char* id, Icon icon, ImVec2 size, const char* tooltip)
{
    const bool pressed = ImGui::Button(id, size);
    if (tooltip != nullptr) {
        ImGui::SetItemTooltip("%s", tooltip);
    }

    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    // Snap to whole pixels so the shapes' edges stay crisp at 1x.
    const float s = std::round(std::min(max.x - min.x, max.y - min.y) * 0.2f);
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    const auto triangle = [&](float x, float direction) {
        // A right-pointing (direction 1) or left-pointing (-1) triangle whose flat side is
        // at x.
        draw->AddTriangleFilled(ImVec2(x, c.y - s), ImVec2(x + direction * s * 1.6f, c.y),
                                ImVec2(x, c.y + s), color);
    };
    switch (icon) {
    case Icon::Play:
        triangle(c.x - s * 0.7f, 1.0f);
        break;
    case Icon::Pause: {
        const float bar = s * 0.6f;
        draw->AddRectFilled(ImVec2(c.x - s * 0.9f, c.y - s), ImVec2(c.x - s * 0.9f + bar, c.y + s),
                            color);
        draw->AddRectFilled(ImVec2(c.x + s * 0.9f - bar, c.y - s), ImVec2(c.x + s * 0.9f, c.y + s),
                            color);
        break;
    }
    case Icon::Stop:
        draw->AddRectFilled(ImVec2(c.x - s * 0.85f, c.y - s * 0.85f),
                            ImVec2(c.x + s * 0.85f, c.y + s * 0.85f), color);
        break;
    case Icon::Previous:
        draw->AddRectFilled(ImVec2(c.x - s * 1.1f, c.y - s), ImVec2(c.x - s * 0.7f, c.y + s), color);
        triangle(c.x + s * 1.0f, -1.0f);
        break;
    case Icon::Next:
        triangle(c.x - s * 1.0f, 1.0f);
        draw->AddRectFilled(ImVec2(c.x + s * 0.7f, c.y - s), ImVec2(c.x + s * 1.1f, c.y + s), color);
        break;
    }
    return pressed;
}

void textDim(std::string_view text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
}

void copyableText(const char* id, std::string_view text)
{
    ImGui::PushID(id);
    const std::string label(text);
    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None,
                          ImGui::CalcTextSize(label.c_str()))) {
        ImGui::SetClipboardText(label.c_str());
    }
    ImGui::SetItemTooltip("Click to copy");
    ImGui::PopID();
}

void rowLabel(const char* label, bool widgetRow)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (widgetRow) {
        ImGui::AlignTextToFramePadding();
    }
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
}

const char* commandKeyName()
{
    return ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl";
}

const char* shortcutLabel(char key)
{
    static char label[16];
    ImFormatString(label, sizeof(label), "%s+%c", commandKeyName(), key);
    return label;
}

ImVec4 errorColor()
{
    return ImVec4(0.95f, 0.45f, 0.40f, 1.0f);
}

} // namespace flipsid::ui::widgets
