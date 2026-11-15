// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "widgets.h"

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/search_format.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/ui/theme.h>

#include <imgui_internal.h> // ImFormatString

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstring>
#include <string>

namespace flipsid::ui::widgets {

namespace {

// The format string is a caller's literal, checked at the caller (IM_FMTARGS).
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
void tooltipFormatted(const char* fmt, va_list args)
{
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * tooltipWrapEm);
    ImGui::TextV(fmt, args);
    ImGui::PopTextWrapPos();
}
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

} // namespace

void setTooltip(const char* fmt, ...)
{
    if (!ImGui::BeginTooltip()) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    tooltipFormatted(fmt, args);
    va_end(args);
    ImGui::EndTooltip();
}

void setItemTooltip(const char* fmt, ...)
{
    if (!ImGui::BeginItemTooltip()) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    tooltipFormatted(fmt, args);
    va_end(args);
    ImGui::EndTooltip();
}

bool beginTooltip()
{
    if (!ImGui::BeginTooltip()) {
        return false;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * tooltipWrapEm);
    return true;
}

bool beginItemTooltip()
{
    if (!ImGui::BeginItemTooltip()) {
        return false;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * tooltipWrapEm);
    return true;
}

void endTooltip()
{
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void tooltipText(std::string_view text, std::string_view technical)
{
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * tooltipWrapEm);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    if (!technical.empty()) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(technical.data(), technical.data() + technical.size());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
}

void itemTooltip(std::string_view text, std::string_view technical)
{
    if (ImGui::BeginItemTooltip()) {
        tooltipText(text, technical);
        ImGui::EndTooltip();
    }
}

bool segmented(const char* id, int& selected, std::span<const char* const> labels, float height,
               std::span<const char* const> tooltips, std::span<const char* const> technical)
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
        if (static_cast<std::size_t>(i) < tooltips.size() &&
            tooltips[static_cast<std::size_t>(i)] != nullptr) {
            if (ImGui::BeginItemTooltip()) {
                {
                    // The caller may have pushed a heading font for the labels; tooltips
                    // are body text. Its own scope: the font has to be popped before the
                    // tooltip window ends.
                    ScopedFont body(fonts().text, fonts().textSize);
                    const auto index = static_cast<std::size_t>(i);
                    const char* dim = index < technical.size() ? technical[index] : nullptr;
                    tooltipText(tooltips[index], dim != nullptr ? dim : "");
                }
                ImGui::EndTooltip();
            }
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

ScopedButtonColors::ScopedButtonColors(Color bg, Color bgHovered, Color bgActive, Color fg)
{
    ImGui::PushStyleColor(ImGuiCol_Button, themeColor(bg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, themeColor(bgHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, themeColor(bgActive));
    ImGui::PushStyleColor(ImGuiCol_Text, themeColor(fg));
}

ScopedButtonColors::~ScopedButtonColors()
{
    ImGui::PopStyleColor(4);
}

ScopedVolumeColors::ScopedVolumeColors()
{
    ImGui::PushStyleColor(ImGuiCol_FrameBg, themeColor(Color::VolumeBg));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, themeColor(Color::VolumeBgHovered));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, themeColor(Color::VolumeBgActive));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, themeColor(Color::VolumeGrab));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, themeColor(Color::VolumeGrabActive));
}

ScopedVolumeColors::~ScopedVolumeColors()
{
    ImGui::PopStyleColor(5);
}

bool iconButton(const char* id, Icon icon, ImVec2 size, const char* tooltip, bool on)
{
    if (on) {
        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_ButtonActive]);
    }
    const bool pressed = ImGui::Button(id, size);
    if (on) {
        ImGui::PopStyleColor(2);
    }
    if (tooltip != nullptr) {
        setItemTooltip("%s", tooltip);
    }
    drawIcon(icon, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_Text));
    return pressed;
}

void drawIcon(Icon icon, ImVec2 min, ImVec2 max, ImU32 color)
{
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    // Snap to whole pixels so the shapes' edges stay crisp at 1x.
    const float s = std::round(std::min(max.x - min.x, max.y - min.y) * 0.2f);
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
    case Icon::Forever: {
        // The lemniscate of Bernoulli, as the fonts have no infinity sign.
        constexpr int segments = 48;
        ImVec2 points[segments];
        const float a = s * 1.5f;
        for (int i = 0; i < segments; ++i) {
            const float t = 2.0f * 3.14159265f * static_cast<float>(i) / segments;
            const float d = 1.0f + std::sin(t) * std::sin(t);
            points[i] = ImVec2(c.x + a * std::cos(t) / d, c.y + a * std::sin(t) * std::cos(t) / d);
        }
        draw->AddPolyline(points, segments, color, std::max(1.0f, s * 0.3f), ImDrawFlags_Closed);
        break;
    }
    case Icon::Shuffle: {
        // Two crossing paths, arrowed at the right.
        const float line = std::max(1.0f, s * 0.3f);
        const float left = c.x - s * 1.4f;
        const float right = c.x + s * 1.1f;
        draw->AddLine(ImVec2(left, c.y - s * 0.8f), ImVec2(right, c.y + s * 0.8f), color, line);
        draw->AddLine(ImVec2(left, c.y + s * 0.8f), ImVec2(right, c.y - s * 0.8f), color, line);
        for (const float y : {c.y - s * 0.8f, c.y + s * 0.8f}) {
            draw->AddTriangleFilled(ImVec2(right + s * 0.5f, y), ImVec2(right - s * 0.1f, y - s * 0.45f),
                                    ImVec2(right - s * 0.1f, y + s * 0.45f), color);
        }
        break;
    }
    case Icon::Repeat:
    case Icon::RepeatOne: {
        // A loop: two arcs joined by straight runs, an arrow on the top one.
        const float line = std::max(1.0f, s * 0.3f);
        const float r = s * 0.75f;
        const float half = s * 0.7f;
        draw->PathArcTo(ImVec2(c.x - half, c.y), r, IM_PI * 0.5f, IM_PI * 1.5f, 12);
        draw->PathArcTo(ImVec2(c.x + half, c.y), r, IM_PI * 1.5f, IM_PI * 2.5f, 12);
        draw->PathStroke(color, line, ImDrawFlags_Closed);
        draw->AddTriangleFilled(ImVec2(c.x + s * 0.35f, c.y - r), ImVec2(c.x - s * 0.2f, c.y - r - s * 0.45f),
                                ImVec2(c.x - s * 0.2f, c.y - r + s * 0.45f), color);
        if (icon == Icon::RepeatOne) {
            const char* one = "1";
            const ImVec2 textSize = ImGui::CalcTextSize(one);
            draw->AddText(ImVec2(std::round(c.x - textSize.x * 0.5f), std::round(c.y - textSize.y * 0.5f)),
                          color, one);
        }
        break;
    }
    case Icon::StopAfter:
        // Play, then stop: this one, and no more.
        draw->AddTriangleFilled(ImVec2(c.x - s * 1.4f, c.y - s * 0.8f), ImVec2(c.x - s * 0.2f, c.y),
                                ImVec2(c.x - s * 1.4f, c.y + s * 0.8f), color);
        draw->AddRectFilled(ImVec2(c.x + s * 0.2f, c.y - s * 0.7f), ImVec2(c.x + s * 1.4f, c.y + s * 0.5f),
                            color);
        break;
    case Icon::AllSubtunes:
    case Icon::JustSongs:
    case Icon::StartSubtune: {
        // A list, each row led by a dot: every subtune in turn. Just the songs: the short
        // row between them is left out, its dot alone. The start subtune: one row.
        const float line = std::max(1.0f, s * 0.3f);
        int row = 0;
        for (const float y : {c.y - s * 0.8f, c.y, c.y + s * 0.8f}) {
            const bool middle = row++ == 1;
            if (icon == Icon::StartSubtune && !middle) {
                continue;
            }
            draw->AddCircleFilled(ImVec2(c.x - s * 1.1f, y), line * 0.9f, color);
            if (icon != Icon::JustSongs || !middle) {
                draw->AddLine(ImVec2(c.x - s * 0.55f, y), ImVec2(c.x + s * 1.3f, y), color, line);
            }
        }
        break;
    }
    case Icon::LeftSide:
    case Icon::RightSide: {
        // A window with one side filled, as macOS and editors draw their sidebar toggles.
        const float line = std::max(1.0f, std::round(s * 0.25f));
        const ImVec2 a(c.x - s * 1.4f, c.y - s * 1.0f);
        const ImVec2 b(c.x + s * 1.4f, c.y + s * 1.0f);
        draw->AddRect(a, b, color, s * 0.3f, line);
        const float side = s * 0.95f;
        if (icon == Icon::LeftSide) {
            draw->AddRectFilled(a, ImVec2(a.x + side, b.y), color, s * 0.3f, ImDrawFlags_RoundCornersLeft);
        } else {
            draw->AddRectFilled(ImVec2(b.x - side, a.y), b, color, s * 0.3f, ImDrawFlags_RoundCornersRight);
        }
        break;
    }
    case Icon::Grip: {
        // Two columns of three dots: the drag handle of reorderable lists, here the one
        // that moves the Playlists window (#471).
        const float r = std::max(1.0f, std::round(s * 0.3f));
        for (int col = -1; col <= 1; col += 2) {
            for (int row = -1; row <= 1; ++row) {
                draw->AddCircleFilled(ImVec2(c.x + col * s * 0.6f, c.y + row * s * 0.9f), r, color);
            }
        }
        break;
    }
    case Icon::Close: {
        const float line = std::max(1.0f, std::round(s * 0.3f));
        draw->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), color, line);
        draw->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), color, line);
        break;
    }
    case Icon::Gear: {
        // The usual options symbol, filled and simple (user decisions): a thick ring with
        // six teeth, the hole left open.
        const float line = std::max(1.0f, s * 0.45f);
        const float ring = s * 1.0f;
        draw->AddCircle(c, ring, color, 0, line);
        const float inner = ring;
        const float outer = s * 1.6f;
        const float half = s * 0.38f;
        constexpr int teeth = 6;
        for (int k = 0; k < teeth; ++k) {
            const float a = static_cast<float>(k) * 2.0f * 3.14159265f / teeth;
            const ImVec2 d(std::cos(a), std::sin(a));
            const ImVec2 n(-d.y, d.x);
            const ImVec2 quad[] = {
                ImVec2(c.x + d.x * inner + n.x * half, c.y + d.y * inner + n.y * half),
                ImVec2(c.x + d.x * outer + n.x * half * 0.8f, c.y + d.y * outer + n.y * half * 0.8f),
                ImVec2(c.x + d.x * outer - n.x * half * 0.8f, c.y + d.y * outer - n.y * half * 0.8f),
                ImVec2(c.x + d.x * inner - n.x * half, c.y + d.y * inner - n.y * half)};
            draw->AddConvexPolyFilled(quad, 4, color);
        }
        break;
    }
    case Icon::Speaker:
    case Icon::SpeakerMuted: {
        // A speaker, then sound waves, or a cross when muted.
        const float line = std::max(1.0f, s * 0.25f);
        const float back = c.x - s * 1.3f;
        const float neck = c.x - s * 0.7f;
        const float mouth = c.x - s * 0.1f;
        const ImVec2 cone[] = {ImVec2(back, c.y - s * 0.4f), ImVec2(neck, c.y - s * 0.4f),
                               ImVec2(mouth, c.y - s * 1.0f), ImVec2(mouth, c.y + s * 1.0f),
                               ImVec2(neck, c.y + s * 0.4f), ImVec2(back, c.y + s * 0.4f)};
        draw->AddConcavePolyFilled(cone, 6, color);
        if (icon == Icon::SpeakerMuted) {
            const float x = c.x + s * 0.8f;
            const float r = s * 0.45f;
            draw->AddLine(ImVec2(x - r, c.y - r), ImVec2(x + r, c.y + r), color, line);
            draw->AddLine(ImVec2(x - r, c.y + r), ImVec2(x + r, c.y - r), color, line);
        } else {
            for (const float r : {s * 0.6f, s * 1.15f}) {
                draw->PathArcTo(ImVec2(mouth, c.y), r, -IM_PI * 0.3f, IM_PI * 0.3f, 8);
                draw->PathStroke(color, line);
            }
        }
        break;
    }
    }
}

std::optional<std::uint64_t> seekBar(const char* id, std::uint64_t positionMs, std::uint64_t lengthMs,
                                     std::optional<std::uint64_t> shownTargetMs, bool enabled,
                                     float height, float width)
{
    ImGui::PushID(id);
    if (width <= 0.0f) {
        width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    }
    if (height <= 0.0f) {
        height = ImGui::GetFrameHeight();
    }
    ImGui::BeginDisabled(!enabled || lengthMs == 0);
    ImGui::InvisibleButton("##bar", ImVec2(width, height));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    const bool released = ImGui::IsItemDeactivated();
    ImGui::EndDisabled();

    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    // The knob's radius (the theme's share of the height; 0 draws none) keeps it inside the
    // item at both ends; the track stays clear of the ends as if there was one.
    const float knobSize = std::clamp(themeMetric(OwnMetric::SeekKnobSize), 0.0f, 0.5f);
    const float radius = std::round(height * std::max(knobSize, 0.3f));
    const float knobRadius = std::round(height * knobSize);
    const float left = min.x + radius;
    const float right = std::max(left + 1.0f, max.x - radius);
    const float mouseX = ImGui::GetIO().MousePos.x;
    const auto msAt = [&](float x) {
        const float t = std::clamp((x - left) / (right - left), 0.0f, 1.0f);
        return static_cast<std::uint64_t>(std::llround(static_cast<double>(t) * static_cast<double>(lengthMs)));
    };
    const auto xAt = [&](std::uint64_t ms) {
        const double t = lengthMs > 0 ? std::min(1.0, static_cast<double>(ms) / static_cast<double>(lengthMs)) : 0.0;
        return left + static_cast<float>(t) * (right - left);
    };

    std::uint64_t shown = shownTargetMs.value_or(positionMs);
    if (active) {
        shown = msAt(mouseX);
    }
    const float y = std::round((min.y + max.y) * 0.5f);
    // A thick track: it's the one control people aim at from across the window.
    const float track = std::max(2.0f, std::round(height * 0.3f));
    const ImGuiStyle& style = ImGui::GetStyle();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float alpha = enabled && lengthMs > 0 ? 1.0f : style.DisabledAlpha;
    // Through ImGui's colour conversion, so a disabled scope's alpha applies as to any item.
    const auto color = [&](Color c, float alphaMul) {
        ImVec4 v = themeColor(c);
        v.w *= alphaMul;
        return ImGui::GetColorU32(v);
    };
    draw->AddRectFilled(ImVec2(left, y - track * 0.5f), ImVec2(right, y + track * 0.5f),
                        color(Color::SeekBg, alpha), track * 0.5f);
    const float x = xAt(shown);
    draw->AddRectFilled(ImVec2(left, y - track * 0.5f), ImVec2(x, y + track * 0.5f),
                        color(Color::SeekFill, alpha), track * 0.5f);
    if (enabled && lengthMs > 0 && knobRadius > 0.0f) {
        const ImU32 knob = color(active ? Color::SeekKnobActive : Color::SeekKnob, 1.0f);
        // The theme's shape: rounded from a square (0) to a circle (1). Smaller at rest.
        const float r = active || hovered ? knobRadius : std::round(knobRadius * 0.7f);
        const float rounding = r * std::clamp(themeMetric(OwnMetric::SeekKnobRounding), 0.0f, 1.0f);
        draw->AddRectFilled(ImVec2(x - r, y - r), ImVec2(x + r, y + r), knob, rounding);
    }

    std::optional<std::uint64_t> seek;
    if (enabled && lengthMs > 0) {
        if (active || hovered) {
            // Where a release would go, at the mouse.
            setTooltip("%s", formatTime(msAt(mouseX)).c_str());
        }
        if (released) {
            seek = msAt(mouseX);
        }
    }
    ImGui::PopID();
    return seek;
}

std::optional<int> volumeBar(const char* id, int percent, bool muted, float width, float height)
{
    ImGui::PushID(id);
    if (width <= 0.0f) {
        width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    }
    if (height <= 0.0f) {
        height = ImGui::GetFrameHeight();
    }
    ImGui::InvisibleButton("##bar", ImVec2(width, height));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    // The tooltip's hover has the usual delay; the wheel and the colours don't wait.
    const bool tooltipHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();

    // The same track as the seek bar's, with the ends it would have under a knob.
    const float track = std::max(2.0f, std::round(height * 0.3f));
    const float inset = std::round(height * 0.3f);
    const float left = min.x + inset;
    const float right = std::max(left + 1.0f, max.x - inset);
    const auto percentAt = [&](float x) {
        const float t = std::clamp((x - left) / (right - left), 0.0f, 1.0f);
        return static_cast<int>(std::lround(t * 100.0f));
    };

    std::optional<int> set;
    if (active) {
        // While the mouse is down, the bar follows it; the volume is cheap to change, so
        // it applies at once.
        set = percentAt(ImGui::GetIO().MousePos.x);
    } else if (hovered) {
        // The wheel is ours, not the window's scroll.
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (const float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) {
            const int shown = muted ? 0 : percent;
            set = std::clamp(shown + (wheel > 0.0f ? 5 : -5), 0, 100);
        }
    }
    if (set && !muted && *set == percent) {
        set.reset();
    }

    const int shown = set ? *set : muted ? 0 : percent;
    const float y = std::round((min.y + max.y) * 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const auto color = [&](Color c) { return ImGui::GetColorU32(themeColor(c)); };
    draw->AddRectFilled(ImVec2(left, y - track * 0.5f), ImVec2(right, y + track * 0.5f),
                        color(active ? Color::VolumeBgActive
                              : hovered ? Color::VolumeBgHovered
                                        : Color::VolumeBg),
                        track * 0.5f);
    if (shown > 0) {
        const float x = left + (right - left) * static_cast<float>(shown) / 100.0f;
        draw->AddRectFilled(ImVec2(left, y - track * 0.5f), ImVec2(x, y + track * 0.5f),
                            color(active ? Color::VolumeGrabActive : Color::VolumeGrab),
                            track * 0.5f);
    }

    if (active || tooltipHovered) {
        // Where a click would put it, or where it's being dragged to; the decibels for
        // those who think in them.
        const int at = active ? shown : percentAt(ImGui::GetIO().MousePos.x);
        if (at == 0) {
            setTooltip("0 %% (silent)");
        } else {
            setTooltip("%d %% (%.1f dB)", at, static_cast<double>(dbFromGain(gainFromPercent(at))));
        }
    }
    ImGui::PopID();
    return set;
}

bool clearButton(const char* id, char* text)
{
    if (text == nullptr || text[0] == '\0') {
        return false;
    }
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    // Put back after the button, so it's as if only the field was drawn.
    const ImGuiLastItemData field = g.LastItemData;
    const ImVec2 cursor = window->DC.CursorPos;
    const ImVec2 prevLine = window->DC.CursorPosPrevLine;
    const ImVec2 prevSize = window->DC.PrevLineSize;
    const float prevBaseline = window->DC.PrevLineTextBaseOffset;
    const bool sameLine = window->DC.IsSameLine;
    const ImVec2 maxPos = window->DC.CursorMaxPos;

    const ImVec2 min = field.Rect.Min;
    const ImVec2 max = field.Rect.Max;
    const float size = max.y - min.y;
    ImGui::SetCursorScreenPos(ImVec2(max.x - size, min.y));
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered();
    setItemTooltip("Clear");
    const ImVec2 c(std::round(max.x - size * 0.5f), std::round(min.y + size * 0.5f));
    const float r = std::round(size * 0.18f);
    const ImU32 color = ImGui::GetColorU32(hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float line = std::max(1.0f, std::round(size * 0.07f));
    draw->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), color, line);
    draw->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), color, line);

    g.LastItemData = field;
    window->DC.CursorPos = cursor;
    window->DC.CursorPosPrevLine = prevLine;
    window->DC.PrevLineSize = prevSize;
    window->DC.PrevLineTextBaseOffset = prevBaseline;
    window->DC.IsSameLine = sameLine;
    window->DC.CursorMaxPos = maxPos;
    if (clicked) {
        text[0] = '\0';
    }
    return clicked;
}

namespace {

float statusGap()
{
    return std::round(ImGui::GetStyle().ItemSpacing.y * 0.5f);
}

} // namespace

float statusLineHeight(bool frame)
{
    const float line = frame ? ImGui::GetFrameHeight() : ImGui::GetTextLineHeight();
    const float intoPadding = std::round(ImGui::GetStyle().WindowPadding.y * 0.6f);
    return std::max(1.0f, line + statusGap() - intoPadding);
}

void statusLineStart()
{
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + statusGap());
}

void statusLineEnd()
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const float contentBottom = window->Pos.y + window->Size.y - window->WindowPadding.y;
    window->DC.CursorMaxPos.y = std::min(window->DC.CursorMaxPos.y, contentBottom);
}

void textDim(std::string_view text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
}

void chipCell(std::string_view chip)
{
    const std::string shown = chipColumnText(chip);
    if (shown == "?") {
        textDim(shown);
    } else {
        ImGui::TextUnformatted(shown.c_str());
    }
    if (shown != chip) {
        setItemTooltip("%.*s", static_cast<int>(chip.size()), chip.data());
    }
}

ImVec4 dimPartColor()
{
    // On a line that's dim already (a subtune Just songs passes over), dimmer still, so the
    // part stays apart from the rest.
    const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    if (text.x == dim.x && text.y == dim.y && text.z == dim.z) {
        dim.w *= 0.55f;
    }
    return dim;
}

bool cutLine(ImVec2 at, float maxX, std::string_view text, std::string_view after, float* end)
{
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float lineHeight = ImGui::GetTextLineHeight();
    const auto line = [&](float x, std::string_view part) {
        const ImVec2 size = ImGui::CalcTextSize(part.data(), part.data() + part.size());
        ImGui::RenderTextEllipsis(draw, ImVec2(x, at.y), ImVec2(maxX, at.y + lineHeight), maxX,
                                  part.data(), part.data() + part.size(), &size);
        return x + size.x;
    };
    const auto ended = [&](float x, bool cut) {
        if (end != nullptr) {
            *end = std::min(x, maxX);
        }
        return cut;
    };
    const float textEnd = line(at.x, text);
    if (textEnd > maxX || after.empty()) {
        return ended(textEnd, textEnd > maxX);
    }
    const float x = textEnd + ImGui::CalcTextSize(" ").x;
    if (x >= maxX - ImGui::CalcTextSize("\xE2\x80\xA6").x) {
        return ended(textEnd, true);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, dimPartColor());
    const float afterEnd = line(x, after);
    ImGui::PopStyleColor();
    return ended(afterEnd, afterEnd > maxX);
}

bool cutText(std::string_view text, std::string_view after)
{
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float room = ImGui::GetContentRegionAvail().x;
    const float width = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x +
                        (after.empty() ? 0.0f
                                       : ImGui::CalcTextSize(" ").x +
                                             ImGui::CalcTextSize(after.data(), after.data() + after.size()).x);
    const bool cut = cutLine(ImVec2(at.x, at.y + ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset),
                             at.x + room, text, after);
    ImGui::Dummy(ImVec2(std::min(width, room), ImGui::GetTextLineHeight()));
    return cut;
}

std::string labelWithRoom(std::string_view text, std::string_view dim, std::string_view rest)
{
    std::string label(text);
    if (!dim.empty()) {
        const float room = ImGui::CalcTextSize(" ").x + ImGui::CalcTextSize(dim.data(), dim.data() + dim.size()).x;
        // One space's width is rounded up to a whole pixel: measured over many, it isn't.
        const std::string spaces(64, ' ');
        const float space = std::max(ImGui::CalcTextSize(spaces.c_str()).x / 64.0f, 0.5f);
        label.append(static_cast<std::size_t>(std::ceil(room / space)), ' ');
    }
    label += rest;
    return label;
}

void drawDimPart(ImVec2 labelPos, std::string_view text, std::string_view dim, bool enabled)
{
    if (dim.empty()) {
        return;
    }
    const float x = labelPos.x + ImGui::CalcTextSize(text.data(), text.data() + text.size()).x +
                    ImGui::CalcTextSize(" ").x;
    ImVec4 dimColor = dimPartColor();
    dimColor.w *= enabled ? 1.0f : ImGui::GetStyle().DisabledAlpha;
    ImGui::GetWindowDrawList()->AddText(
        ImVec2(x, labelPos.y), ImGui::GetColorU32(dimColor), dim.data(), dim.data() + dim.size());
}

namespace {

// Where a menu's item puts its label, from the cursor before it.
ImVec2 menuLabelPos(ImVec2 cursor)
{
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    return ImVec2(cursor.x + window->DC.MenuColumns.OffsetLabel, cursor.y + window->DC.CurrLineTextBaseOffset);
}

} // namespace

bool menuItemWithDim(std::string_view text, std::string_view dim, std::string_view rest, const char* shortcut,
                     bool selected, bool enabled)
{
    const ImVec2 at = menuLabelPos(ImGui::GetCursorScreenPos());
    const bool picked = ImGui::MenuItem(labelWithRoom(text, dim, rest).c_str(), shortcut, selected, enabled);
    if (ImGui::IsItemVisible()) {
        drawDimPart(at, text, dim, enabled);
    }
    return picked;
}

bool beginMenuWithDim(std::string_view text, std::string_view dim, std::string_view rest, std::string_view id)
{
    const ImVec2 at = menuLabelPos(ImGui::GetCursorScreenPos());
    const std::string label = labelWithRoom(text, dim, rest) + "###" + std::string(id);
    const bool open = ImGui::BeginMenu(label.c_str());
    // An open menu's items come after; the item drawn is the one before them.
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (open) {
        // BeginMenu() moved into the submenu's window: draw in its parent's.
        ImGuiWindow* parent = window->ParentWindow;
        if (parent != nullptr) {
            const float x = at.x + ImGui::CalcTextSize(text.data(), text.data() + text.size()).x +
                            ImGui::CalcTextSize(" ").x;
            parent->DrawList->AddText(ImVec2(x, at.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), dim.data(),
                                      dim.data() + dim.size());
        }
    } else if (ImGui::IsItemVisible()) {
        drawDimPart(at, text, dim);
    }
    return open;
}

float drawCoverIcon(ImVec2 at, ImU32 color)
{
    // A filled five-pointed star (user decision 2026-10-25: a record in its sleeve didn't
    // read at this size), a line high, centred on the line.
    const float h = ImGui::GetTextLineHeight();
    const float outer = h * 0.4f;
    const float inner = outer * 0.42f;
    const ImVec2 centre(at.x + outer, at.y + h * 0.5f + outer * 0.08f);
    ImVec2 points[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = -IM_PI * 0.5f + static_cast<float>(i) * IM_PI / 5.0f;
        const float r = i % 2 == 0 ? outer : inner;
        points[i] = ImVec2(centre.x + std::cos(angle) * r, centre.y + std::sin(angle) * r);
    }
    ImGui::GetWindowDrawList()->AddConcavePolyFilled(points, 10, color);
    return outer * 2.0f;
}

float coverIconWidth()
{
    return ImGui::GetTextLineHeight() * 0.8f;
}

bool beginModal(const char* name, bool& open, ImGuiWindowFlags flags)
{
    if (!open) {
        return false;
    }
    if (!ImGui::IsPopupOpen(name)) {
        ImGui::OpenPopup(name);
    }
    return ImGui::BeginPopupModal(name, &open, flags);
}

void endModal(bool open)
{
    if (!open) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

bool modalEscape()
{
    // AnyPopupId without AnyPopupLevel: a popup above this one, not this one itself.
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) && ImGui::Shortcut(ImGuiKey_Escape);
}

// How long "Copied" stays after a click on Copy or a copyable word.
constexpr double copiedSeconds = 2.0;

void textWithCopies(std::span<const TextPart> parts, float width, const ImVec4& color, std::string& copied,
                    double& copiedAt)
{
    const float left = ImGui::GetCursorPosX();
    const float space = ImGui::CalcTextSize(" ").x;
    float x = 0.0f; // where the line has got to, from left
    bool lineStarted = false;
    // One word, or one copyable part, after a space in the text or straight after the last.
    const auto place = [&](std::string_view word, bool spaceBefore, bool copy, int id) {
        const std::string label(word);
        const float w = ImGui::CalcTextSize(label.c_str()).x;
        const float gap = spaceBefore ? space : 0.0f;
        if (lineStarted && x + gap + w > width) {
            x = 0.0f; // a new line: the item below starts at left
        } else if (lineStarted) {
            ImGui::SameLine(0.0f, 0.0f);
            if (gap > 0.0f) {
                ImGui::SetCursorPosX(left + x + gap);
            }
            x += gap;
        }
        if (x == 0.0f) {
            ImGui::SetCursorPosX(left);
        }
        if (copy) {
            ImGui::PushID(id);
            if (ImGui::TextLink(label.c_str())) {
                ImGui::SetClipboardText(label.c_str());
                copied = label;
                copiedAt = ImGui::GetTime();
            }
            const bool justCopied = copied == label && ImGui::GetTime() - copiedAt < copiedSeconds;
            setItemTooltip("%s", justCopied ? "Copied" : "Click to copy");
            ImGui::PopID();
        } else {
            ImGui::TextColored(color, "%s", label.c_str());
        }
        x += w;
        lineStarted = true;
    };
    bool spaceBefore = false;
    int id = 0;
    for (const TextPart& part : parts) {
        if (part.copy) {
            place(part.text, spaceBefore, true, id++);
            spaceBefore = false;
            continue;
        }
        std::size_t at = 0;
        while (at < part.text.size()) {
            if (part.text[at] == ' ') {
                spaceBefore = true;
                ++at;
                continue;
            }
            std::size_t end = part.text.find(' ', at);
            if (end == std::string_view::npos) {
                end = part.text.size();
            }
            place(part.text.substr(at, end - at), spaceBefore, false, 0);
            spaceBefore = false;
            at = end;
        }
    }
}

void commandField(int id, const std::string& line, std::string& copied, double& copiedAt)
{
    ImGui::PushID(id);
    const float copyWidth = ImGui::CalcTextSize("Copied").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - copyWidth - ImGui::GetStyle().ItemSpacing.x);
    std::string shown = line; // ReadOnly: ImGui doesn't write to it
    ImGui::InputText("##command", shown.data(), shown.size() + 1, ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine();
    const bool justCopied = copied == line && ImGui::GetTime() - copiedAt < copiedSeconds;
    if (ImGui::Button(justCopied ? "Copied###copy" : "Copy###copy", ImVec2(copyWidth, 0.0f))) {
        ImGui::SetClipboardText(line.c_str());
        copied = line;
        copiedAt = ImGui::GetTime();
    }
    setItemTooltip("Copies the command, to paste into a terminal");
    ImGui::PopID();
}

void wrappedText(std::string_view text, float width, const ImVec4& color)
{
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

namespace {

// ImGui's text fields work on a char buffer; this grows the std::string behind it.
int resizeString(ImGuiInputTextCallbackData* data)
{
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

} // namespace

bool inputString(const char* id, const char* hint, std::string& text)
{
    return ImGui::InputTextWithHint(id, hint, text.data(), text.capacity() + 1,
                                    ImGuiInputTextFlags_CallbackResize, resizeString, &text);
}

void copyableText(const char* id, std::string_view text)
{
    ImGui::PushID(id);
    const std::string label(text);
    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None,
                          ImGui::CalcTextSize(label.c_str()))) {
        ImGui::SetClipboardText(label.c_str());
    }
    setItemTooltip("Click to copy");
    ImGui::PopID();
}

bool pathText(const char* id, std::string_view path, PathKind kind, float width, const ImVec4& color)
{
    const bool folder = kind == PathKind::Folder;
    ImGui::PushID(id);
    wrappedText(path, width, color);
    // Text has no id of its own, but its rectangle is the last item's.
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        setItemTooltip(folder ? "Click to open the folder in the file manager or copy its path"
                                     : "Click to show the file in its folder or copy its path");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            ImGui::OpenPopup("path");
        }
    }
    bool open = false;
    if (ImGui::BeginPopup("path")) {
        if (ImGui::MenuItem(folder ? openFolderLabel : revealLabel)) {
            open = true;
        }
        if (ImGui::MenuItem("Copy Path")) {
            const std::string text(path);
            ImGui::SetClipboardText(text.c_str());
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return open;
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

void claimListKeys(bool altToo)
{
    constexpr ImGuiKey keys[] = {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_PageUp,
                                 ImGuiKey_PageDown, ImGuiKey_Home,    ImGuiKey_End};
    constexpr ImGuiKeyChord mods[] = {ImGuiMod_Ctrl, ImGuiMod_Super, ImGuiMod_Ctrl | ImGuiMod_Shift,
                                      ImGuiMod_Super | ImGuiMod_Shift, ImGuiMod_Alt};
    for (const ImGuiKeyChord mod : mods) {
        if (mod == ImGuiMod_Alt && !altToo) {
            continue;
        }
        for (const ImGuiKey key : keys) {
            ImGui::Shortcut(mod | key, ImGuiInputFlags_Repeat); // a route and an owner: nothing to do
        }
    }
    // Left and Right with the modifiers the player doesn't use (ImGuiMod_Ctrl is Cmd on
    // macOS, Super the Ctrl key there; Shift+Left/Right seeks and Cmd/Ctrl+Left/Right
    // steps, both global routes a focused no-op would take).
    constexpr ImGuiKey sideKeys[] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow};
    constexpr ImGuiKeyChord sideMods[] = {ImGuiMod_Super, ImGuiMod_Super | ImGuiMod_Shift, ImGuiMod_Ctrl | ImGuiMod_Shift};
    for (const ImGuiKey key : sideKeys) {
        for (const ImGuiKeyChord mod : sideMods) {
            ImGui::Shortcut(mod | key, ImGuiInputFlags_Repeat);
        }
        if (altToo) {
            ImGui::Shortcut(ImGuiMod_Alt | key, ImGuiInputFlags_Repeat);
        }
    }
    // And whatever else got through (Ctrl+Alt+…): the list draws its own selection, so
    // ImGui's navigation rectangle is never shown while the list has the keyboard.
    if (ImGui::GetCurrentContext()->NavCursorVisible) {
        ImGui::SetNavCursorVisible(false);
    }
}

const char* shortcutLabel(char key)
{
    static char label[16];
    ImFormatString(label, sizeof(label), "%s+%c", commandKeyName(), key);
    return label;
}

ImVec4 errorColor()
{
    return themeColor(Color::Error);
}

void drawHeart(ImDrawList* draw, ImVec2 center, float size, ImU32 color, bool filled)
{
    // A square on its corner with a half circle on each upper side, and its bottom corner
    // rounded: a softer heart than the classic curve's sharp point. d is half the
    // square's diagonal; the shape is (1 + sqrt 2) d wide.
    const float d = size / 2.4142f;
    const float r = d * 0.70711f; // the lobes' radius: half the square's side
    const float k = d * 0.4f;     // the bottom corner's radius
    // From the lobes' tops (-1.207 d) to the rounded bottom (d - 0.414 k), centred.
    const float y = center.y + (1.2071f * d - (d - 0.4142f * k)) * 0.5f;
    const float x = center.x;
    constexpr float pi = IM_PI;
    draw->PathClear();
    draw->PathArcTo(ImVec2(x + d * 0.5f, y - d * 0.5f), r, pi * 0.25f, -pi * 0.75f, 16);
    draw->PathArcTo(ImVec2(x - d * 0.5f, y - d * 0.5f), r, -pi * 0.25f, -pi * 1.25f, 16);
    draw->PathArcTo(ImVec2(x, y + d - k * 1.41421f), k, pi * 0.75f, pi * 0.25f, 8);
    if (filled) {
        draw->PathFillConcave(color);
    } else {
        draw->PathStroke(color, std::max(1.0f, size / 10.0f), ImDrawFlags_Closed);
    }
}

ImU32 likedColor()
{
    return themeColorU32(Color::Liked);
}

bool heartToggle(const char* id, bool liked, const char* tooltip)
{
    const float size = ImGui::GetTextLineHeight();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered();
    if (tooltip != nullptr) {
        // In the UI font: Tune Info draws the heart after its title, in the title's font,
        // which the tooltip would inherit.
        ScopedFont font(fonts().text, fonts().textSize);
        setItemTooltip("%s", tooltip);
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 c(min.x + size * 0.5f, min.y + size * 0.5f);
    const ImU32 color = liked ? likedColor()
                              : ImGui::GetColorU32(themeColor(hovered ? Color::LikedOffHovered
                                                                      : Color::LikedOff));
    drawHeart(ImGui::GetWindowDrawList(), c, size * 0.8f, color, liked);
    return clicked;
}

ImVec4 playingColor()
{
    return themeColor(Color::Playing);
}

void pushPlayingRow()
{
    ImGui::PushStyleColor(ImGuiCol_Text, playingColor());
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, playingColor());
    // Over the alternating row colour, under the selection and hover.
    if (const ImVec4 bg = themeColor(Color::PlayingRowBg); bg.w > 0.0f) {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(bg));
    }
}

void popPlayingRow()
{
    ImGui::PopStyleColor(2);
}

void drawPlayMark(float left, float width, float y, std::optional<ImU32> color)
{
    constexpr const char* mark = "\xE2\x96\xB6"; // ▶, which the UI fonts have
    const float markWidth = ImGui::CalcTextSize(mark).x;
    ImGui::GetWindowDrawList()->AddText(ImVec2(std::round(left + (width - markWidth) * 0.5f), y),
                                        color.value_or(ImGui::GetColorU32(playingColor())), mark);
}

std::optional<ImU32> markerColor(std::string_view name)
{
    for (std::size_t i = 0; i < std::size(markerColors); ++i) {
        if (name == markerColors[i]) {
            return ImGui::GetColorU32(
                themeColor(static_cast<Color>(static_cast<std::size_t>(Color::MarkerRed) + i)));
        }
    }
    return std::nullopt;
}

void drawMarkerDot(float left, float width, float y, ImU32 color)
{
    const float radius = std::round(ImGui::GetFontSize() * 0.28f);
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(left + width * 0.5f, y + ImGui::GetTextLineHeight() * 0.5f), radius, color);
}

std::optional<std::string> markerMenu(std::string_view current, bool anyMarked)
{
    std::optional<std::string> picked;
    if (!ImGui::BeginMenu("Marker")) {
        return picked;
    }
    // The dot goes in the room the label's leading spaces leave.
    constexpr const char* room = "      ";
    const float slot = ImGui::CalcTextSize(room).x;
    for (const char* name : markerColors) {
        std::string label = std::string(room) + name;
        label[std::strlen(room)] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        if (ImGui::MenuItem(label.c_str(), nullptr, current == name)) {
            picked = name;
        }
        if (const auto color = markerColor(name)) {
            drawMarkerDot(ImGui::GetItemRectMin().x, slot, ImGui::GetItemRectMin().y,
                          *color);
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("No Marker", nullptr, false, anyMarked)) {
        picked = std::string();
    }
    ImGui::EndMenu();
    return picked;
}

void drawStoppedMark(float left, float width, float y, std::optional<ImU32> color)
{
    // The ▶'s place and size, drawn as an outline: the fonts have no hollow one.
    const float size = ImGui::GetFontSize() * 0.55f;
    const float x = std::round(left + (width - size) * 0.5f);
    const float top = y + (ImGui::GetTextLineHeight() - size) * 0.5f;
    ImGui::GetWindowDrawList()->AddTriangle(ImVec2(x, top), ImVec2(x, top + size),
                                            ImVec2(x + size * 0.87f, top + size * 0.5f),
                                            color.value_or(ImGui::GetColorU32(ImGuiCol_TextDisabled)), 1.5f);
}

ImGuiID dockNodeOf(const char* windowName)
{
    ImGuiID node = 0;
    if (const ImGuiWindow* window = ImGui::FindWindowByName(windowName)) {
        node = window->DockId;
    } else if (const ImGuiWindowSettings* settings =
                   ImGui::FindWindowSettingsByID(ImHashStr(windowName))) {
        node = settings->DockId;
    }
    return node != 0 && ImGui::DockBuilderGetNode(node) != nullptr ? node : 0;
}

} // namespace flipsid::ui::widgets
