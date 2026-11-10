// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>
#include <flipsid/ui/theme_file.h>

#include <implot.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace flipsid::ui {
namespace {

static_assert(implotColorCount == ImPlotCol_COUNT);

// Explicit names rather than ImGui's own (GetStyleColorName()), which ImGui renames now
// and then (TabActive became TabSelected): theme files must keep working.
constexpr ColorTokenInfo tokenTable[] = {
    // ImGui, in ImGuiCol order.
    {"text", "Text"},
    {"text.disabled", "Text"},
    {"window.bg", "Windows"},
    {"child.bg", "Windows"},
    {"popup.bg", "Windows"},
    {"border", "Windows"},
    {"border.shadow", "Windows"},
    {"frame.bg", "Controls"},
    {"frame.bg.hovered", "Controls"},
    {"frame.bg.active", "Controls"},
    {"title.bg", "Windows"},
    {"title.bg.active", "Windows"},
    {"title.bg.collapsed", "Windows"},
    {"menubar.bg", "Windows"},
    {"scrollbar.bg", "Controls"},
    {"scrollbar.grab", "Controls"},
    {"scrollbar.grab.hovered", "Controls"},
    {"scrollbar.grab.active", "Controls"},
    {"checkmark", "Controls"},
    {"checkbox.selected.bg", "Controls"},
    {"slider.grab", "Controls"},
    {"slider.grab.active", "Controls"},
    {"button", "Controls"},
    {"button.hovered", "Controls"},
    {"button.active", "Controls"},
    {"header", "Lists and tables"},
    {"header.hovered", "Lists and tables"},
    {"header.active", "Lists and tables"},
    {"separator", "Windows"},
    {"separator.hovered", "Windows"},
    {"separator.active", "Windows"},
    {"resize.grip", "Windows"},
    {"resize.grip.hovered", "Windows"},
    {"resize.grip.active", "Windows"},
    {"input.cursor", "Controls"},
    {"tab.hovered", "Tabs and docking"},
    {"tab", "Tabs and docking"},
    {"tab.selected", "Tabs and docking"},
    {"tab.selected.overline", "Tabs and docking"},
    {"tab.dimmed", "Tabs and docking"},
    {"tab.dimmed.selected", "Tabs and docking"},
    {"tab.dimmed.selected.overline", "Tabs and docking"},
    {"docking.preview", "Tabs and docking"},
    {"docking.empty.bg", "Tabs and docking"},
    {"plot.lines", "Controls"},
    {"plot.lines.hovered", "Controls"},
    {"plot.histogram", "Controls"},
    {"plot.histogram.hovered", "Controls"},
    {"table.header.bg", "Lists and tables"},
    {"table.border.strong", "Lists and tables"},
    {"table.border.light", "Lists and tables"},
    {"table.row.bg", "Lists and tables"},
    {"table.row.bg.alt", "Lists and tables"},
    {"text.link", "Text"},
    {"text.selected.bg", "Text"},
    {"tree.lines", "Lists and tables"},
    {"dragdrop.target", "Lists and tables"},
    {"dragdrop.target.bg", "Lists and tables"},
    {"unsaved.marker", "Tabs and docking"},
    {"nav.cursor", "Other"},
    {"nav.windowing.highlight", "Other"},
    {"nav.windowing.dim.bg", "Other"},
    {"modal.dim.bg", "Other"},
    // ImPlot, in ImPlotCol order.
    {"graph.frame.bg", "Graphs"},
    {"graph.plot.bg", "Graphs"},
    {"graph.plot.border", "Graphs"},
    {"graph.legend.bg", "Graphs"},
    {"graph.legend.border", "Graphs"},
    {"graph.legend.text", "Graphs"},
    {"graph.title.text", "Graphs"},
    {"graph.inlay.text", "Graphs"},
    {"graph.axis.text", "Graphs"},
    {"graph.axis.grid", "Graphs"},
    {"graph.axis.tick", "Graphs"},
    {"graph.axis.bg", "Graphs"},
    {"graph.axis.bg.hovered", "Graphs"},
    {"graph.axis.bg.active", "Graphs"},
    {"graph.selection", "Graphs"},
    {"graph.crosshairs", "Graphs"},
    // flipSID, in Color order.
    {"background", "Windows"},
    {"display.bg", "Top bar display"},
    {"display.border", "Top bar display"},
    {"display.text", "Top bar display"},
    {"display.text.dim", "Top bar display"},
    {"display.digits", "Top bar display"},
    {"playing", "Marks"},
    {"liked", "Marks"},
    {"error", "Marks"},
    {"warning", "Marks"},
    {"curve.profile", "Graphs"},
    {"curve.chip", "Graphs"},
    {"curve.other", "Graphs"},
    {"curve.marker", "Graphs"},
    {"marker.red", "Marks"},
    {"marker.orange", "Marks"},
    {"marker.yellow", "Marks"},
    {"marker.green", "Marks"},
    {"marker.blue", "Marks"},
    {"marker.purple", "Marks"},
    {"display.title", "Top bar display"},
    {"display.title.subtune", "Top bar display"},
    {"display.author", "Top bar display"},
    {"display.released", "Top bar display"},
    {"display.time", "Top bar display"},
    {"display.length", "Top bar display"},
    {"display.subtune", "Top bar display"},
    {"display.subtune.of", "Top bar display"},
    {"display.subtune.note", "Top bar display"},
    {"display.hint", "Top bar display"},
    {"seek.bg", "Top bar controls"},
    {"seek.fill", "Top bar controls"},
    {"seek.knob", "Top bar controls"},
    {"seek.knob.active", "Top bar controls"},
    {"liked.off", "Marks"},
    {"liked.off.hovered", "Marks"},
    {"volume.bg", "Top bar controls"},
    {"volume.bg.hovered", "Top bar controls"},
    {"volume.bg.active", "Top bar controls"},
    {"volume.grab", "Top bar controls"},
    {"volume.grab.active", "Top bar controls"},
    {"mute.bg", "Top bar controls"},
    {"mute.bg.hovered", "Top bar controls"},
    {"mute.bg.active", "Top bar controls"},
    {"mute.fg", "Top bar controls"},
    {"transport.bg", "Top bar controls"},
    {"transport.bg.hovered", "Top bar controls"},
    {"transport.bg.active", "Top bar controls"},
    {"transport.fg", "Top bar controls"},
    {"modes.bg", "Top bar controls"},
    {"modes.bg.hovered", "Top bar controls"},
    {"modes.bg.active", "Top bar controls"},
    {"modes.fg", "Top bar controls"},
    {"sidebar.bg", "Panel buttons"},
    {"sidebar.bg.shown", "Panel buttons"},
    {"sidebar.bg.hovered", "Panel buttons"},
    {"sidebar.fg", "Panel buttons"},
    {"gear.bg", "Panel buttons"},
    {"gear.bg.hovered", "Panel buttons"},
    {"gear.bg.active", "Panel buttons"},
    {"gear.fg", "Panel buttons"},
    {"playing.row.bg", "Marks"},
    {"window.floating.border", "Windows"},
    {"window.floating.border.front", "Windows"},
    {"window.floating.shadow", "Windows"},
};
static_assert(std::size(tokenTable) == colorCount, "a colour token without a name");

// Tokens that follow another until a theme sets them: a theme that recolours display.text
// or the buttons recolours these too, as before they existed. Applied by resolveColors().
struct Alias {
    int token;
    int follows;
};
constexpr Alias aliasTable[] = {
    {colorToken(Color::DisplayTitle), colorToken(Color::DisplayText)},
    {colorToken(Color::DisplayTitleSubtune), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::DisplayAuthor), colorToken(Color::DisplayText)},
    {colorToken(Color::DisplayReleased), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::DisplayTime), colorToken(Color::DisplayDigits)},
    {colorToken(Color::DisplayLength), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::DisplaySubtune), colorToken(Color::DisplayText)},
    {colorToken(Color::DisplaySubtuneOf), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::DisplaySubtuneNote), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::DisplayHint), colorToken(Color::DisplayTextDim)},
    {colorToken(Color::SeekBg), colorToken(ImGuiCol_FrameBg)},
    {colorToken(Color::SeekFill), colorToken(ImGuiCol_SliderGrabActive)},
    {colorToken(Color::SeekKnob), colorToken(ImGuiCol_Text)},
    {colorToken(Color::SeekKnobActive), colorToken(ImGuiCol_SliderGrabActive)},
    {colorToken(Color::LikedOff), colorToken(ImGuiCol_TextDisabled)},
    {colorToken(Color::LikedOffHovered), colorToken(ImGuiCol_Text)},
    {colorToken(Color::VolumeBg), colorToken(ImGuiCol_FrameBg)},
    {colorToken(Color::VolumeBgHovered), colorToken(ImGuiCol_FrameBgHovered)},
    {colorToken(Color::VolumeBgActive), colorToken(ImGuiCol_FrameBgActive)},
    {colorToken(Color::VolumeGrab), colorToken(ImGuiCol_SliderGrab)},
    {colorToken(Color::VolumeGrabActive), colorToken(ImGuiCol_SliderGrabActive)},
    {colorToken(Color::MuteBg), colorToken(ImGuiCol_Button)},
    {colorToken(Color::MuteBgHovered), colorToken(ImGuiCol_ButtonHovered)},
    {colorToken(Color::MuteBgActive), colorToken(ImGuiCol_ButtonActive)},
    {colorToken(Color::MuteFg), colorToken(ImGuiCol_Text)},
    {colorToken(Color::TransportBg), colorToken(ImGuiCol_Button)},
    {colorToken(Color::TransportBgHovered), colorToken(ImGuiCol_ButtonHovered)},
    {colorToken(Color::TransportBgActive), colorToken(ImGuiCol_ButtonActive)},
    {colorToken(Color::TransportFg), colorToken(ImGuiCol_Text)},
    {colorToken(Color::ModesBg), colorToken(ImGuiCol_Button)},
    {colorToken(Color::ModesBgHovered), colorToken(ImGuiCol_ButtonHovered)},
    {colorToken(Color::ModesBgActive), colorToken(ImGuiCol_ButtonActive)},
    {colorToken(Color::ModesFg), colorToken(ImGuiCol_Text)},
    {colorToken(Color::SidebarBg), colorToken(ImGuiCol_Tab)},
    {colorToken(Color::SidebarBgShown), colorToken(ImGuiCol_TabSelected)},
    {colorToken(Color::SidebarBgHovered), colorToken(ImGuiCol_TabHovered)},
    {colorToken(Color::SidebarFg), colorToken(ImGuiCol_Text)},
    {colorToken(Color::GearBg), colorToken(ImGuiCol_Button)},
    {colorToken(Color::GearBgHovered), colorToken(ImGuiCol_ButtonHovered)},
    {colorToken(Color::GearBgActive), colorToken(ImGuiCol_ButtonActive)},
    {colorToken(Color::GearFg), colorToken(ImGuiCol_Text)},
};

void applyAliases(ThemeColors& colors, const std::array<std::optional<ImVec4>, colorCount>* overrides)
{
    for (const Alias& alias : aliasTable) {
        if (overrides == nullptr || !(*overrides)[alias.token]) {
            colors[alias.token] = colors[alias.follows];
        }
    }
}

constexpr std::string_view baseNames[] = {"background", "surface", "text",  "accent",
                                          "highlight",  "warning", "error"};
static_assert(std::size(baseNames) == baseColorCount);

constexpr std::string_view fontRoleNames[] = {"text", "heading", "mono", "display", "effect"};
static_assert(std::size(fontRoleNames) == fontRoleCount);

constexpr std::string_view builtinFontNames[] = {"Inter Regular", "Inter SemiBold",
                                                 "JetBrains Mono"};
static_assert(std::size(builtinFontNames) == static_cast<int>(BuiltinFont::Count));

using StyleMember = std::variant<float ImGuiStyle::*, ImVec2 ImGuiStyle::*, OwnMetric>;
struct Metric {
    MetricInfo info;
    StyleMember member;
};
const Metric metricTable[] = {
    {{"padding.window", true}, &ImGuiStyle::WindowPadding},
    {{"padding.frame", true}, &ImGuiStyle::FramePadding},
    {{"padding.cell", true}, &ImGuiStyle::CellPadding},
    {{"spacing.item", true}, &ImGuiStyle::ItemSpacing},
    {{"spacing.item.inner", true}, &ImGuiStyle::ItemInnerSpacing},
    {{"spacing.indent", false}, &ImGuiStyle::IndentSpacing},
    {{"rounding.window", false}, &ImGuiStyle::WindowRounding},
    {{"rounding.child", false}, &ImGuiStyle::ChildRounding},
    {{"rounding.frame", false}, &ImGuiStyle::FrameRounding},
    {{"rounding.popup", false}, &ImGuiStyle::PopupRounding},
    {{"rounding.grab", false}, &ImGuiStyle::GrabRounding},
    {{"rounding.tab", false}, &ImGuiStyle::TabRounding},
    {{"rounding.scrollbar", false}, &ImGuiStyle::ScrollbarRounding},
    {{"border.window", false}, &ImGuiStyle::WindowBorderSize},
    {{"border.child", false}, &ImGuiStyle::ChildBorderSize},
    {{"border.popup", false}, &ImGuiStyle::PopupBorderSize},
    {{"border.frame", false}, &ImGuiStyle::FrameBorderSize},
    {{"border.tab", false}, &ImGuiStyle::TabBorderSize},
    {{"border.tabbar", false}, &ImGuiStyle::TabBarBorderSize},
    {{"size.scrollbar", false}, &ImGuiStyle::ScrollbarSize},
    {{"size.grab", false}, &ImGuiStyle::GrabMinSize},
    {{"size.docking.separator", false}, &ImGuiStyle::DockingSeparatorSize},
    {{"seek.knob.size", false}, OwnMetric::SeekKnobSize},
    {{"seek.knob.rounding", false}, OwnMetric::SeekKnobRounding},
    {{"border.window.floating", false}, OwnMetric::FloatingBorder},
    {{"shadow.window.floating", false}, OwnMetric::FloatingShadow},
};
static_assert(std::size(metricTable) == metricCount);

// The own metrics' defaults: the seek bar as it was drawn before they existed; a 2 px
// border and a 16 px shadow on floating windows, so they stand out from the panels
// (user request 2026-11-10).
constexpr float ownMetricDefaults[] = {0.3f, 1.0f, 2.0f, 16.0f};
constexpr bool ownMetricInPixels[] = {false, false, true, true};
static_assert(std::size(ownMetricInPixels) == static_cast<int>(OwnMetric::Count));
static_assert(std::size(ownMetricDefaults) == static_cast<int>(OwnMetric::Count));
auto currentOwnMetrics = std::to_array(ownMetricDefaults);

// A metric's value: ImGui's from the style, flipSID's own its default (for the template).
ImVec2 readMetric(const ImGuiStyle& style, const StyleMember& member)
{
    if (const auto* f = std::get_if<float ImGuiStyle::*>(&member)) {
        return ImVec2(style.**f, 0.0f);
    }
    if (const auto* own = std::get_if<OwnMetric>(&member)) {
        return ImVec2(ownMetricDefaults[static_cast<int>(*own)], 0.0f);
    }
    return style.*std::get<ImVec2 ImGuiStyle::*>(member);
}

// Into the style, or into the current own metrics at the content scale.
void writeMetric(ImGuiStyle& style, const StyleMember& member, ImVec2 value, float contentScale)
{
    if (const auto* f = std::get_if<float ImGuiStyle::*>(&member)) {
        style.**f = value.x;
    } else if (const auto* own = std::get_if<OwnMetric>(&member)) {
        const int i = static_cast<int>(*own);
        currentOwnMetrics[i] = value.x * (ownMetricInPixels[i] ? contentScale : 1.0f);
    } else {
        style.*std::get<ImVec2 ImGuiStyle::*>(member) = value;
    }
}

constexpr ImVec4 mix(ImVec4 a, ImVec4 b, float t)
{
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                  a.w + (b.w - a.w) * t);
}

constexpr ImVec4 withAlpha(ImVec4 c, float alpha)
{
    return ImVec4(c.x, c.y, c.z, alpha);
}

constexpr float luminance(ImVec4 c)
{
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

// WCAG's contrast ratio, 1 to 21, from the colours' relative luminance in linear light.
float contrast(ImVec4 a, ImVec4 b)
{
    const auto linear = [](float v) {
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    const auto relative = [&](ImVec4 c) {
        return 0.2126f * linear(c.x) + 0.7152f * linear(c.y) + 0.0722f * linear(c.z);
    };
    const float la = relative(a);
    const float lb = relative(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

// How far from the surface towards the accent a background under text can go (up to
// `most`) with the text on it still at `minContrast`: a bright accent under light text (a
// green phosphor theme's buttons) stays a tint rather than washing the text out.
float readableReach(ImVec4 surface, ImVec4 accent, ImVec4 text, float most, float minContrast)
{
    float t = most;
    while (t > 0.0f && contrast(mix(surface, accent, t), text) < minContrast) {
        t = std::max(0.0f, t - 0.025f);
    }
    return t;
}

// What ImGui's style looked like before themes (M1): ImGui's dark style with neutral
// greys and its blue accents. Theme files are read on top of it (themeTemplate()), so
// the themes made for it keep their look whatever the default is.
ImGuiStyle m1Style()
{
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
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.105f, 0.109f, 0.118f, 1.0f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.125f, 0.129f, 0.141f, 0.98f);
    colors[ImGuiCol_Border] = ImVec4(0.22f, 0.23f, 0.25f, 1.0f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.085f, 0.088f, 0.096f, 1.0f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.085f, 0.088f, 0.096f, 1.0f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.125f, 0.129f, 0.141f, 1.0f);
    colors[ImGuiCol_DockingEmptyBg] = ImVec4(0.075f, 0.078f, 0.086f, 1.0f);
    colors[ImGuiCol_Text] = ImVec4(0.90f, 0.91f, 0.92f, 1.0f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.54f, 0.57f, 1.0f);
    return style;
}

Theme makeTemplate()
{
    Theme theme;
    const ImGuiStyle style = m1Style();
    theme.base = {
        style.Colors[ImGuiCol_DockingEmptyBg],
        style.Colors[ImGuiCol_WindowBg],
        style.Colors[ImGuiCol_Text],
        style.Colors[ImGuiCol_CheckMark],
        ImVec4(0.55f, 0.93f, 0.82f, 1.0f), // phosphor green
        style.Colors[ImGuiCol_PlotHistogram],
        ImVec4(0.95f, 0.45f, 0.40f, 1.0f),
    };
    // ImGui's dark colours aren't all a mix of the base: what the derivation doesn't
    // reproduce is set.
    const ThemeColors derived = deriveColors(theme.base);
    for (int i = 0; i < imguiColorCount; ++i) {
        const ImVec4 m1 = style.Colors[i];
        const ImVec4 d = derived[colorToken(i)];
        if (m1.x != d.x || m1.y != d.y || m1.z != d.z || m1.w != d.w) {
            theme.overrides[colorToken(i)] = m1;
        }
    }
    theme.overrides[colorToken(Color::DisplayBg)] = ImVec4(0.045f, 0.050f, 0.055f, 1.0f);
    theme.overrides[colorToken(Color::DisplayBorder)] = style.Colors[ImGuiCol_Border];
    theme.overrides[colorToken(Color::DisplayTextDim)] = style.Colors[ImGuiCol_TextDisabled];
    theme.overrides[colorToken(Color::CurveChip)] = ImVec4(1.0f, 0.62f, 0.25f, 1.0f);
    theme.overrides[colorToken(Color::CurveOther)] = style.Colors[ImGuiCol_TextDisabled];

    theme.fonts = {
        FontSpec{{}, BuiltinFont::InterRegular, 15.0f},
        FontSpec{{}, BuiltinFont::InterSemiBold, 17.0f},
        // JetBrains Mono looks bigger than Inter at the same pixel size (wider glyphs).
        FontSpec{{}, BuiltinFont::JetBrainsMono, 14.0f},
        FontSpec{{}, BuiltinFont::JetBrainsMono, 21.0f * 1.45f},
        FontSpec{{}, BuiltinFont::InterSemiBold, 21.0f},
    };
    for (int i = 0; i < metricCount; ++i) {
        theme.metrics[i] = readMetric(style, metricTable[i].member);
    }
    return theme;
}

// The default (the user's pick of the candidates, 2026-10-15, #274): what was the
// Graphite theme file, its colours all from its base.
Theme makeBuiltinTheme()
{
    Theme theme = themeTemplate();
    theme.name = "flipSID";
    theme.author = "flipSID";
    // Read as the file read them, to the same floats.
    const auto hex = [](std::string_view text) { return *parseHexColor(text); };
    theme.base = {hex("#0e0f11"), hex("#17191c"), hex("#e6e8eb"), hex("#3d8bfd"),
                  hex("#6ee7c8"), hex("#f5b83d"), hex("#f26b5e")};
    theme.overrides = {};
    theme.metrics[*findMetric("rounding.window")] = ImVec2(6.0f, 0.0f);
    theme.metrics[*findMetric("rounding.frame")] = ImVec2(4.0f, 0.0f);
    theme.metrics[*findMetric("rounding.tab")] = ImVec2(4.0f, 0.0f);
    theme.metrics[*findMetric("rounding.popup")] = ImVec2(6.0f, 0.0f);
    return theme;
}

Theme current = builtinTheme();
ThemeColors currentResolved = resolveColors(current);

} // namespace

std::span<const ColorTokenInfo> colorTokens()
{
    return tokenTable;
}

std::optional<int> findColorToken(std::string_view name)
{
    for (int i = 0; i < colorCount; ++i) {
        if (tokenTable[i].name == name) {
            return i;
        }
    }
    return std::nullopt;
}

std::string_view baseColorName(BaseColor color)
{
    return baseNames[static_cast<int>(color)];
}

std::optional<BaseColor> findBaseColor(std::string_view name)
{
    for (int i = 0; i < baseColorCount; ++i) {
        if (baseNames[i] == name) {
            return static_cast<BaseColor>(i);
        }
    }
    return std::nullopt;
}

std::string_view fontRoleName(FontRole role)
{
    return fontRoleNames[static_cast<int>(role)];
}

std::optional<FontRole> findFontRole(std::string_view name)
{
    for (int i = 0; i < fontRoleCount; ++i) {
        if (fontRoleNames[i] == name) {
            return static_cast<FontRole>(i);
        }
    }
    return std::nullopt;
}

std::string_view builtinFontName(BuiltinFont font)
{
    return builtinFontNames[static_cast<int>(font)];
}

std::optional<BuiltinFont> findBuiltinFont(std::string_view name)
{
    for (int i = 0; i < static_cast<int>(BuiltinFont::Count); ++i) {
        if (builtinFontNames[i] == name) {
            return static_cast<BuiltinFont>(i);
        }
    }
    return std::nullopt;
}

std::span<const MetricInfo> metricInfos()
{
    static const auto infos = [] {
        std::array<MetricInfo, metricCount> table{};
        for (int i = 0; i < metricCount; ++i) {
            table[i] = metricTable[i].info;
        }
        return table;
    }();
    return infos;
}

std::optional<int> findMetric(std::string_view name)
{
    for (int i = 0; i < metricCount; ++i) {
        if (metricTable[i].info.name == name) {
            return i;
        }
    }
    return std::nullopt;
}

ThemeColors deriveColors(const BaseColors& base)
{
    const ImVec4 bg = base[static_cast<int>(BaseColor::Background)];
    const ImVec4 surface = base[static_cast<int>(BaseColor::Surface)];
    const ImVec4 text = base[static_cast<int>(BaseColor::Text)];
    const ImVec4 accent = base[static_cast<int>(BaseColor::Accent)];
    const ImVec4 highlight = base[static_cast<int>(BaseColor::Highlight)];
    const ImVec4 warning = base[static_cast<int>(BaseColor::Warning)];
    const ImVec4 error = base[static_cast<int>(BaseColor::Error)];
    const bool light = luminance(surface) > 0.5f;
    constexpr ImVec4 none{0.0f, 0.0f, 0.0f, 0.0f};
    const ImVec4 white{1.0f, 1.0f, 1.0f, 1.0f};
    const ImVec4 black{0.0f, 0.0f, 0.0f, 1.0f};
    // Raised layers move from the surface towards the text: lighter on a dark theme,
    // darker on a light one.
    const auto raised = [&](float t) { return mix(surface, text, t); };
    // Backgrounds under text keep it readable (4.5 is WCAG's AA for body text): all the
    // tints scale down together, so hovered and active stay apart.
    constexpr float strongestTint = 0.85f;
    const float reach = readableReach(surface, accent, text, strongestTint, 4.5f);
    const auto tinted = [&](float t) { return mix(surface, accent, t * reach / strongestTint); };

    ThemeColors c{};
    const auto set = [&c](ImGuiCol col, ImVec4 v) { c[colorToken(col)] = v; };
    set(ImGuiCol_Text, text);
    set(ImGuiCol_TextDisabled, mix(text, surface, 0.45f));
    set(ImGuiCol_WindowBg, surface);
    set(ImGuiCol_ChildBg, none);
    set(ImGuiCol_PopupBg, withAlpha(raised(0.04f), 0.98f));
    set(ImGuiCol_Border, raised(0.14f));
    set(ImGuiCol_BorderShadow, none);
    set(ImGuiCol_FrameBg, raised(0.08f));
    set(ImGuiCol_FrameBgHovered, mix(raised(0.08f), accent, 0.25f));
    set(ImGuiCol_FrameBgActive, mix(raised(0.08f), accent, 0.40f));
    set(ImGuiCol_TitleBg, mix(bg, surface, 0.5f));
    set(ImGuiCol_TitleBgActive, raised(0.04f));
    set(ImGuiCol_TitleBgCollapsed, withAlpha(mix(bg, surface, 0.5f), 0.75f));
    set(ImGuiCol_MenuBarBg, mix(bg, surface, 0.5f));
    set(ImGuiCol_ScrollbarBg, withAlpha(bg, 0.5f));
    set(ImGuiCol_ScrollbarGrab, raised(0.22f));
    set(ImGuiCol_ScrollbarGrabHovered, raised(0.30f));
    set(ImGuiCol_ScrollbarGrabActive, raised(0.38f));
    set(ImGuiCol_CheckMark, accent);
    set(ImGuiCol_CheckboxSelectedBg, tinted(0.40f));
    set(ImGuiCol_SliderGrab, mix(accent, surface, 0.15f));
    set(ImGuiCol_SliderGrabActive, accent);
    set(ImGuiCol_Button, tinted(0.40f));
    set(ImGuiCol_ButtonHovered, tinted(0.65f));
    set(ImGuiCol_ButtonActive, tinted(0.85f));
    set(ImGuiCol_Header, tinted(0.30f));
    set(ImGuiCol_HeaderHovered, tinted(0.50f));
    set(ImGuiCol_HeaderActive, tinted(0.65f));
    set(ImGuiCol_Separator, raised(0.14f));
    set(ImGuiCol_SeparatorHovered, tinted(0.60f));
    set(ImGuiCol_SeparatorActive, accent);
    set(ImGuiCol_ResizeGrip, withAlpha(accent, 0.20f));
    set(ImGuiCol_ResizeGripHovered, withAlpha(accent, 0.67f));
    set(ImGuiCol_ResizeGripActive, withAlpha(accent, 0.95f));
    set(ImGuiCol_InputTextCursor, text);
    // Tabs as ImGui's dark style makes them: from the headers and the title bar.
    const ImVec4 titleActive = raised(0.04f);
    const ImVec4 titleBg = mix(bg, surface, 0.5f);
    set(ImGuiCol_TabHovered, tinted(0.50f));
    set(ImGuiCol_Tab, mix(tinted(0.30f), titleActive, 0.80f));
    set(ImGuiCol_TabSelected, mix(tinted(0.65f), titleActive, 0.60f));
    set(ImGuiCol_TabSelectedOverline, accent);
    set(ImGuiCol_TabDimmed, mix(mix(tinted(0.30f), titleActive, 0.80f), titleBg, 0.80f));
    set(ImGuiCol_TabDimmedSelected, mix(mix(tinted(0.65f), titleActive, 0.60f), titleBg, 0.40f));
    set(ImGuiCol_TabDimmedSelectedOverline, withAlpha(accent, 0.0f));
    set(ImGuiCol_DockingPreview, withAlpha(accent, 0.70f));
    set(ImGuiCol_DockingEmptyBg, bg);
    set(ImGuiCol_PlotLines, raised(0.60f));
    set(ImGuiCol_PlotLinesHovered, highlight);
    // Progress bars and "Modified": the warning colour, as ImGui's yellow.
    set(ImGuiCol_PlotHistogram, warning);
    set(ImGuiCol_PlotHistogramHovered, mix(warning, text, 0.30f));
    set(ImGuiCol_TableHeaderBg, raised(0.06f));
    set(ImGuiCol_TableBorderStrong, raised(0.18f));
    set(ImGuiCol_TableBorderLight, raised(0.10f));
    set(ImGuiCol_TableRowBg, none);
    set(ImGuiCol_TableRowBgAlt, withAlpha(text, 0.03f));
    set(ImGuiCol_TextLink, mix(accent, text, light ? 0.0f : 0.2f));
    set(ImGuiCol_TextSelectedBg, withAlpha(accent, 0.35f));
    set(ImGuiCol_TreeLines, raised(0.14f));
    set(ImGuiCol_DragDropTarget, highlight);
    set(ImGuiCol_DragDropTargetBg, none);
    set(ImGuiCol_UnsavedMarker, text);
    set(ImGuiCol_NavCursor, accent);
    set(ImGuiCol_NavWindowingHighlight, withAlpha(white, 0.70f));
    set(ImGuiCol_NavWindowingDimBg, withAlpha(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), 0.20f));
    set(ImGuiCol_ModalWindowDimBg, withAlpha(black, light ? 0.20f : 0.35f));

    for (int i = 0; i < implotColorCount; ++i) {
        c[plotColorToken(i)] = autoColor;
    }

    const auto setOwn = [&c](Color col, ImVec4 v) { c[colorToken(col)] = v; };
    setOwn(Color::Background, bg);
    // A display set into the panel: darker than everything on a dark theme, a shade
    // under the surface on a light one.
    setOwn(Color::DisplayBg, light ? mix(surface, text, 0.06f) : mix(bg, black, 0.4f));
    setOwn(Color::DisplayBorder, raised(0.14f));
    setOwn(Color::DisplayText, text);
    setOwn(Color::DisplayTextDim, mix(text, surface, 0.45f));
    setOwn(Color::DisplayDigits, highlight);
    setOwn(Color::Playing, light ? mix(accent, black, 0.20f) : mix(accent, white, 0.35f));
    // The text's: the heart reads as part of the line, not as a warning.
    setOwn(Color::Liked, text);
    setOwn(Color::Error, error);
    setOwn(Color::Warning, warning);
    setOwn(Color::CurveProfile, text);
    setOwn(Color::CurveChip, mix(warning, error, 0.4f));
    setOwn(Color::CurveOther, mix(text, surface, 0.45f));
    setOwn(Color::CurveMarker, accent);
    // Saturated enough to tell apart on both: darker on a light theme.
    const auto marker = [&](float r, float g, float b) {
        const ImVec4 v(r, g, b, 1.0f);
        return light ? mix(v, black, 0.15f) : mix(v, white, 0.10f);
    };
    setOwn(Color::MarkerRed, marker(0.93f, 0.27f, 0.27f));
    setOwn(Color::MarkerOrange, marker(0.98f, 0.55f, 0.15f));
    setOwn(Color::MarkerYellow, marker(0.92f, 0.76f, 0.10f));
    setOwn(Color::MarkerGreen, marker(0.25f, 0.75f, 0.35f));
    setOwn(Color::MarkerBlue, marker(0.25f, 0.52f, 0.96f));
    setOwn(Color::MarkerPurple, marker(0.66f, 0.38f, 0.95f));
    // The playing row's text is coloured already; a background is a theme's choice.
    setOwn(Color::PlayingRowBg, none);
    // Floating windows: an accent edge, the front one's full, and a shadow on any
    // surface (a light theme's too).
    setOwn(Color::FloatingBorder, mix(accent, surface, 0.3f));
    setOwn(Color::FloatingBorderFront, accent);
    setOwn(Color::FloatingShadow, withAlpha(black, light ? 0.3f : 0.65f));
    applyAliases(c, nullptr);
    return c;
}

ThemeColors resolveColors(const Theme& theme)
{
    ThemeColors colors = deriveColors(theme.base);
    for (int i = 0; i < colorCount; ++i) {
        if (theme.overrides[i]) {
            colors[i] = *theme.overrides[i];
        }
    }
    // An alias follows what its token became, overridden or not.
    applyAliases(colors, &theme.overrides);
    return colors;
}

float themeMetric(OwnMetric metric)
{
    return currentOwnMetrics[static_cast<int>(metric)];
}

const Theme& themeTemplate()
{
    static const Theme theme = makeTemplate();
    return theme;
}

const Theme& builtinTheme()
{
    static const Theme theme = makeBuiltinTheme();
    return theme;
}

const Theme& currentTheme()
{
    return current;
}

const ThemeColors& currentColors()
{
    return currentResolved;
}

ImVec4 themeColor(Color color)
{
    return currentResolved[colorToken(color)];
}

ImU32 themeColorU32(Color color, float alphaMul)
{
    ImVec4 c = themeColor(color);
    c.w *= alphaMul;
    return ImGui::ColorConvertFloat4ToU32(c);
}

void applyTheme(const Theme& theme, float contentScale)
{
    if (contentScale <= 0.0f) {
        contentScale = 1.0f;
    }
    if (&theme != &current) {
        current = theme;
    }
    currentResolved = resolveColors(current);

    ImGuiStyle style;
    for (int i = 0; i < metricCount; ++i) {
        writeMetric(style, metricTable[i].member, current.metrics[i], contentScale);
    }
    style.WindowMenuButtonPosition = ImGuiDir_None;
    for (int i = 0; i < imguiColorCount; ++i) {
        style.Colors[i] = currentResolved[colorToken(i)];
    }
    if (ImPlot::GetCurrentContext() != nullptr) {
        ImPlotStyle& plot = ImPlot::GetStyle();
        for (int i = 0; i < implotColorCount; ++i) {
            plot.Colors[i] = currentResolved[plotColorToken(i)];
        }
    }

    Fonts& f = detail::mutableFonts();
    const auto size = [&](FontRole role) {
        return current.fonts[static_cast<int>(role)].size;
    };
    f.textSize = size(FontRole::Text);
    f.headingSize = size(FontRole::Heading);
    f.titleSize = f.headingSize * (21.0f / 17.0f);
    f.monoSize = size(FontRole::Mono);
    f.displaySize = size(FontRole::Display);
    f.effectSize = size(FontRole::Effect);

    style.ScaleAllSizes(contentScale);
    style.FontSizeBase = f.textSize;
    style.FontScaleDpi = contentScale;
    ImGui::GetStyle() = style;
}

void applyTheme(float contentScale)
{
    applyTheme(current, contentScale);
}

ImVec4 backgroundColor()
{
    return themeColor(Color::Background);
}

} // namespace flipsid::ui
