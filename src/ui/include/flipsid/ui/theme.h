// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Themes (DESIGN §5.8): every colour the UI draws, the fonts by role and the style
// metrics, in one struct. Colours are tokens with stable names: ImGui's style colours,
// ImPlot's, and flipSID's own from its custom renderers (the top bar's display, the
// playing and liked marks, the filter curves). A theme gives a few base colours, from
// which every token is derived, and overrides any token on top.

#pragma once

#include <imgui.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace flipsid::ui {

// flipSID's own colours, beside ImGui's and ImPlot's.
enum class Color : std::uint8_t {
    Background,     // behind the dockspace, and empty dock nodes
    DisplayBg,      // the top bar's display
    DisplayBorder,
    DisplayText,
    DisplayTextDim,
    DisplayDigits,  // its time, and the subtune number's outline
    Playing,        // the playing row in the lists, and its ▶
    Liked,          // a filled heart
    Error,
    Warning,        // "Modified", and other things to notice
    CurveProfile,   // the filter curves of the edited profile
    CurveChip,      // the measured chip the inline graph shows
    CurveOther,     // other measured chips
    CurveMarker,    // the cutoff marker
    // The colour markers of playlist entries (#368), in markerColors' order.
    MarkerRed,
    MarkerOrange,
    MarkerYellow,
    MarkerGreen,
    MarkerBlue,
    MarkerPurple,
    // The display's texts one by one (user request 2026-11-10): each follows display.text
    // or display.text.dim until a theme sets it. The aliases below work the same way; the
    // token each follows is in aliasTable (theme.cpp).
    DisplayTitle,
    DisplayTitleSubtune, // the " #4" after the title
    DisplayAuthor,
    DisplayReleased,
    DisplayTime,
    DisplayLength,       // under the time: "of 3:45", "seeking to…", "loading…"
    DisplaySubtune,      // the "#4" of the subtune picker
    DisplaySubtuneOf,    // its " / 9"
    DisplaySubtuneNote,
    DisplayHint,         // "Nothing playing", "Open a tune…"
    // The seek bar: its track, the played part, and the knob.
    SeekBg,
    SeekFill,
    SeekKnob,
    SeekKnobActive,
    // The heart when not liked, and under the mouse.
    LikedOff,
    LikedOffHovered,
    // The volume sliders (the top bar's, Output's, a mixer's fader) and the Mute button.
    VolumeBg,
    VolumeBgHovered,
    VolumeBgActive,
    VolumeGrab,
    VolumeGrabActive,
    MuteBg,
    MuteBgHovered,
    MuteBgActive,
    MuteFg,
    // The transport (Previous, Play, Stop, Next) and the play mode buttons, as groups.
    TransportBg,
    TransportBgHovered,
    TransportBgActive,
    TransportFg,
    ModesBg,
    ModesBgHovered,
    ModesBgActive,
    ModesFg,
    // The buttons that hide and show the sides, and the Browser's gear.
    SidebarBg,
    SidebarBgShown,
    SidebarBgHovered,
    SidebarFg,
    GearBg,
    GearBgHovered,
    GearBgActive,
    GearFg,
    // Behind the playing row in the lists; transparent until a theme sets it.
    PlayingRowBg,
    // Floating windows (Settings, the theme editor, undocked panels): their border, the
    // front one's, and its shadow (alpha 0: none). Drawn by drawFloatingWindowFrames().
    FloatingBorder,
    FloatingBorderFront,
    FloatingShadow,
    Count
};

// The token space: ImGui's colours first (by ImGuiCol), then ImPlot's, then flipSID's.
inline constexpr int imguiColorCount = ImGuiCol_COUNT;
inline constexpr int implotColorCount = 16; // ImPlotCol_COUNT, checked in theme.cpp
inline constexpr int flipsidColorCount = static_cast<int>(Color::Count);
inline constexpr int colorCount = imguiColorCount + implotColorCount + flipsidColorCount;

constexpr int colorToken(ImGuiCol color)
{
    return color;
}
constexpr int plotColorToken(int implotColor)
{
    return imguiColorCount + implotColor;
}
constexpr int colorToken(Color color)
{
    return imguiColorCount + implotColorCount + static_cast<int>(color);
}

// An ImPlot token's derived value: ImPlot works it out from ImGui's colours, as it does
// by default (IMPLOT_AUTO_COL).
inline constexpr ImVec4 autoColor{0.0f, 0.0f, 0.0f, -1.0f};
constexpr bool isAuto(ImVec4 color)
{
    return color.w < 0.0f;
}

struct ColorTokenInfo {
    std::string_view name; // stable: theme files use it
    std::string_view area; // for the editor's groups
};
// Every token, by index.
std::span<const ColorTokenInfo> colorTokens();
std::optional<int> findColorToken(std::string_view name);

// The base colours a theme derives every token from.
enum class BaseColor : std::uint8_t {
    Background, // the darkest (or lightest) layer: behind panels, the display
    Surface,    // panels
    Text,
    Accent,     // controls, selection, tabs
    Highlight,  // the display's digits, drop targets
    Warning,
    Error,
    Count
};
inline constexpr int baseColorCount = static_cast<int>(BaseColor::Count);
using BaseColors = std::array<ImVec4, baseColorCount>;
std::string_view baseColorName(BaseColor color);
std::optional<BaseColor> findBaseColor(std::string_view name);

enum class FontRole : std::uint8_t {
    Text,    // the UI
    Heading, // headings, and titles at a larger size
    Mono,    // addresses, MD5s, registers
    Display, // the top bar's time
    Effect,  // big titles
    Count
};
inline constexpr int fontRoleCount = static_cast<int>(FontRole::Count);
std::string_view fontRoleName(FontRole role);
std::optional<FontRole> findFontRole(std::string_view name);

// The fonts compiled into flipSID (DESIGN §5.5).
enum class BuiltinFont : std::uint8_t { InterRegular, InterSemiBold, JetBrainsMono, Count };
std::string_view builtinFontName(BuiltinFont font);
std::optional<BuiltinFont> findBuiltinFont(std::string_view name);

struct FontSpec {
    std::string file;    // in the theme's folder; empty for the built-in font
    BuiltinFont builtin = BuiltinFont::InterRegular;
    float size = 15.0f;  // unscaled pixels
    // A pixel font (Silkscreen, Sixtyfour): drawn without anti-aliasing or hinting, so its
    // pixels stay square. Only for a file: the built-in fonts are outlines.
    bool pixel = false;
    bool operator==(const FontSpec&) const = default;
};

// Style metrics: rounding, borders, padding. A float metric keeps its value in x. Most are
// ImGui's style's; flipSID's own (OwnMetric) shape its custom widgets.
struct MetricInfo {
    std::string_view name;
    bool pair; // an ImVec2 (x and y), not a float
};
std::span<const MetricInfo> metricInfos();
std::optional<int> findMetric(std::string_view name);
inline constexpr int metricCount = 26; // checked in theme.cpp

// flipSID's own metrics. The seek knob's are fractions, so they fit any font size; the
// floating windows' are pixels, scaled by the content scale as ImGui's are.
enum class OwnMetric : std::uint8_t {
    SeekKnobSize,     // the knob's radius as a share of the bar's height; 0: no knob
    SeekKnobRounding, // the knob's corners: 1 a circle, 0 a square
    FloatingBorder,   // a floating window's border, px; 0: none
    FloatingShadow,   // how far the front floating window's shadow reaches, px; 0: none
    Count
};
// The current theme's value, pixel metrics at the content scale.
float themeMetric(OwnMetric metric);

struct Theme {
    std::string name;
    std::string author;
    // Where its files are (font files and the banner are relative to it); empty for the
    // built-in theme.
    std::filesystem::path folder;
    std::string banner; // an image in the folder; empty: none
    // The banner fills the top bar's whole height up to its right edge, as the user's own
    // can (Settings::bannerEdgeToEdge): for an image made with its own margins.
    bool bannerEdgeToEdge = false;
    BaseColors base{};
    std::array<std::optional<ImVec4>, colorCount> overrides{};
    std::array<FontSpec, fontRoleCount> fonts{};
    std::array<ImVec2, metricCount> metrics{};
};

using ThemeColors = std::array<ImVec4, colorCount>;

// Every token from the base colours alone. Deterministic: the same base gives the same
// colours.
ThemeColors deriveColors(const BaseColors& base);
// The derived colours with the theme's overrides on top.
ThemeColors resolveColors(const Theme& theme);

// The theme compiled into flipSID, the default: the first in the list, and what a
// missing theme becomes.
const Theme& builtinTheme();
// What a theme file is read on top of, for anything it leaves out (the M1 look's fonts,
// metrics and colours); a theme is saved as what differs from it. Not a theme to pick.
const Theme& themeTemplate();

// The theme the UI draws with.
const Theme& currentTheme();
const ThemeColors& currentColors();
ImVec4 themeColor(Color color);
ImU32 themeColorU32(Color color, float alphaMul = 1.0f);

// Makes `theme` the current one: ImGui's and ImPlot's styles, flipSID's colours, and the
// font roles' sizes (the font files are loadFonts()'s), at the given content scale: the
// display's "make things bigger" factor, e.g. 1.5 at 150 % on Windows. macOS and Wayland
// report 1.0 on Retina/HiDPI screens; their extra pixel density is handled by the
// framebuffer scale. Between frames only: during a frame ImGui keeps its own copy of the
// font size.
void applyTheme(const Theme& theme, float contentScale);
// The current theme again, e.g. when the window moves to a display with another scale.
void applyTheme(float contentScale);

// The colour behind the dockspace, for glClear().
ImVec4 backgroundColor();

} // namespace flipsid::ui
