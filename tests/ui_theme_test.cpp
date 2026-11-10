// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Themes (DESIGN §5.8): the token tables, deriving colours from a theme's base colours,
// overrides, and applying a theme to ImGui's style and the font roles.

#include <flipsid/ui/context.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>

#include <doctest/doctest.h>
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string>

namespace flipsid::ui {
namespace {

bool sameColor(ImVec4 a, ImVec4 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

BaseColors darkBase()
{
    return {ImVec4(0.05f, 0.05f, 0.06f, 1.0f), ImVec4(0.10f, 0.10f, 0.12f, 1.0f),
            ImVec4(0.90f, 0.90f, 0.90f, 1.0f), ImVec4(0.20f, 0.60f, 1.00f, 1.0f),
            ImVec4(0.50f, 0.90f, 0.80f, 1.0f), ImVec4(0.90f, 0.70f, 0.00f, 1.0f),
            ImVec4(0.95f, 0.40f, 0.40f, 1.0f)};
}

BaseColors lightBase()
{
    return {ImVec4(0.85f, 0.85f, 0.87f, 1.0f), ImVec4(0.97f, 0.97f, 0.98f, 1.0f),
            ImVec4(0.10f, 0.10f, 0.12f, 1.0f), ImVec4(0.10f, 0.40f, 0.85f, 1.0f),
            ImVec4(0.00f, 0.55f, 0.45f, 1.0f), ImVec4(0.75f, 0.50f, 0.00f, 1.0f),
            ImVec4(0.80f, 0.15f, 0.15f, 1.0f)};
}

TEST_CASE("theme: every colour token has a unique, stable name")
{
    const auto tokens = colorTokens();
    REQUIRE(tokens.size() == colorCount);
    std::set<std::string_view> names;
    for (int i = 0; i < colorCount; ++i) {
        const std::string_view name = tokens[i].name;
        CAPTURE(i);
        CHECK_FALSE(name.empty());
        CHECK_FALSE(tokens[i].area.empty());
        for (const char c : name) {
            CHECK((std::islower(static_cast<unsigned char>(c)) || c == '.'));
        }
        CHECK(names.insert(name).second);
        CHECK(findColorToken(name) == i);
    }
    CHECK_FALSE(findColorToken("no.such.token"));

    // Theme files name these: they must not move.
    CHECK(tokens[colorToken(ImGuiCol_Text)].name == "text");
    CHECK(tokens[colorToken(ImGuiCol_WindowBg)].name == "window.bg");
    CHECK(tokens[colorToken(ImGuiCol_ButtonHovered)].name == "button.hovered");
    CHECK(tokens[colorToken(ImGuiCol_TabSelected)].name == "tab.selected");
    CHECK(tokens[colorToken(ImGuiCol_ModalWindowDimBg)].name == "modal.dim.bg");
    CHECK(tokens[plotColorToken(1)].name == "graph.plot.bg");
    CHECK(tokens[colorToken(Color::Background)].name == "background");
    CHECK(tokens[colorToken(Color::DisplayDigits)].name == "display.digits");
    CHECK(tokens[colorToken(Color::CurveMarker)].name == "curve.marker");
}

TEST_CASE("theme: base colours, font roles, built-in fonts and metrics by name")
{
    for (int i = 0; i < baseColorCount; ++i) {
        const auto color = static_cast<BaseColor>(i);
        CHECK(findBaseColor(baseColorName(color)) == color);
    }
    CHECK(baseColorName(BaseColor::Accent) == "accent");
    for (int i = 0; i < fontRoleCount; ++i) {
        const auto role = static_cast<FontRole>(i);
        CHECK(findFontRole(fontRoleName(role)) == role);
    }
    CHECK(fontRoleName(FontRole::Mono) == "mono");
    for (int i = 0; i < static_cast<int>(BuiltinFont::Count); ++i) {
        const auto font = static_cast<BuiltinFont>(i);
        CHECK(findBuiltinFont(builtinFontName(font)) == font);
    }
    std::set<std::string_view> names;
    REQUIRE(metricInfos().size() == metricCount);
    for (int i = 0; i < metricCount; ++i) {
        CHECK(names.insert(metricInfos()[i].name).second);
        CHECK(findMetric(metricInfos()[i].name) == i);
    }
    CHECK(metricInfos()[*findMetric("padding.window")].pair);
    CHECK_FALSE(metricInfos()[*findMetric("rounding.frame")].pair);
}

TEST_CASE("theme: derivation is deterministic and follows the base colours")
{
    for (const BaseColors& base : {darkBase(), lightBase()}) {
        const ThemeColors a = deriveColors(base);
        const ThemeColors b = deriveColors(base);
        for (int i = 0; i < colorCount; ++i) {
            CAPTURE(colorTokens()[i].name);
            CHECK(sameColor(a[i], b[i]));
        }
        CHECK(sameColor(a[colorToken(ImGuiCol_Text)], base[static_cast<int>(BaseColor::Text)]));
        CHECK(sameColor(a[colorToken(ImGuiCol_WindowBg)], base[static_cast<int>(BaseColor::Surface)]));
        CHECK(sameColor(a[colorToken(Color::Background)], base[static_cast<int>(BaseColor::Background)]));
        CHECK(sameColor(a[colorToken(Color::Error)], base[static_cast<int>(BaseColor::Error)]));
        CHECK(sameColor(a[colorToken(Color::DisplayDigits)], base[static_cast<int>(BaseColor::Highlight)]));
        // ImPlot works its own out from ImGui's.
        CHECK(isAuto(a[plotColorToken(0)]));
    }

    // Another accent changes the controls, not the text.
    BaseColors other = darkBase();
    other[static_cast<int>(BaseColor::Accent)] = ImVec4(1.0f, 0.3f, 0.1f, 1.0f);
    const ThemeColors a = deriveColors(darkBase());
    const ThemeColors b = deriveColors(other);
    CHECK_FALSE(sameColor(a[colorToken(ImGuiCol_Button)], b[colorToken(ImGuiCol_Button)]));
    CHECK_FALSE(sameColor(a[colorToken(Color::Playing)], b[colorToken(Color::Playing)]));
    CHECK(sameColor(a[colorToken(ImGuiCol_Text)], b[colorToken(ImGuiCol_Text)]));

    // The playing mark is lighter than the accent on a dark theme, darker on a light one.
    const auto sum = [](ImVec4 c) { return c.x + c.y + c.z; };
    const ThemeColors dark = deriveColors(darkBase());
    const ThemeColors light = deriveColors(lightBase());
    CHECK(sum(dark[colorToken(Color::Playing)]) > sum(darkBase()[static_cast<int>(BaseColor::Accent)]));
    CHECK(sum(light[colorToken(Color::Playing)]) < sum(lightBase()[static_cast<int>(BaseColor::Accent)]));
}

float contrastRatio(ImVec4 a, ImVec4 b)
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

TEST_CASE("theme: text stays readable on a bright accent's buttons and selection")
{
    // Green phosphor: light green text, a bright green accent.
    BaseColors base = darkBase();
    base[static_cast<int>(BaseColor::Surface)] = ImVec4(0.02f, 0.067f, 0.027f, 1.0f);
    base[static_cast<int>(BaseColor::Text)] = ImVec4(0.565f, 1.0f, 0.565f, 1.0f);
    base[static_cast<int>(BaseColor::Accent)] = ImVec4(0.125f, 0.878f, 0.0f, 1.0f);
    for (const BaseColors& b : {base, darkBase(), lightBase()}) {
        const ThemeColors c = deriveColors(b);
        const ImVec4 text = c[colorToken(ImGuiCol_Text)];
        for (const ImGuiCol col : {ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive,
                                   ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive}) {
            CAPTURE(colorTokens()[colorToken(col)].name);
            CHECK(contrastRatio(text, c[colorToken(col)]) >= 4.4f);
        }
        // Still three steps apart.
        CHECK_FALSE(sameColor(c[colorToken(ImGuiCol_Button)], c[colorToken(ImGuiCol_ButtonHovered)]));
        CHECK_FALSE(sameColor(c[colorToken(ImGuiCol_ButtonHovered)], c[colorToken(ImGuiCol_ButtonActive)]));
    }
}

TEST_CASE("theme: overrides win over derived colours")
{
    Theme theme = builtinTheme();
    theme.base = darkBase();
    theme.overrides = {};
    const ImVec4 pink(1.0f, 0.0f, 0.5f, 1.0f);
    theme.overrides[colorToken(ImGuiCol_Button)] = pink;
    theme.overrides[colorToken(Color::DisplayDigits)] = pink;
    const ThemeColors derived = deriveColors(theme.base);
    const ThemeColors resolved = resolveColors(theme);
    // The tokens that follow these two until set (aliases) take the override too.
    const std::array followers{colorToken(Color::DisplayTime), colorToken(Color::MuteBg),
                               colorToken(Color::TransportBg), colorToken(Color::ModesBg),
                               colorToken(Color::GearBg)};
    for (int i = 0; i < colorCount; ++i) {
        CAPTURE(colorTokens()[i].name);
        if (i == colorToken(ImGuiCol_Button) || i == colorToken(Color::DisplayDigits) ||
            std::find(followers.begin(), followers.end(), i) != followers.end()) {
            CHECK(sameColor(resolved[i], pink));
        } else {
            CHECK(sameColor(resolved[i], derived[i]));
        }
    }
}

TEST_CASE("theme: a token that follows another is its own once set")
{
    Theme theme = builtinTheme();
    theme.base = darkBase();
    theme.overrides = {};
    const ThemeColors derived = deriveColors(theme.base);
    // Unset, the followers are what they follow.
    CHECK(sameColor(derived[colorToken(Color::SeekKnob)], derived[colorToken(ImGuiCol_Text)]));
    CHECK(sameColor(derived[colorToken(Color::LikedOff)], derived[colorToken(ImGuiCol_TextDisabled)]));
    CHECK(sameColor(derived[colorToken(Color::DisplayTitle)], derived[colorToken(Color::DisplayText)]));
    CHECK(derived[colorToken(Color::PlayingRowBg)].w == 0.0f);
    // Set, a follower keeps its own colour whatever the followed one becomes.
    const ImVec4 green(0.0f, 1.0f, 0.0f, 1.0f);
    const ImVec4 pink(1.0f, 0.0f, 0.5f, 1.0f);
    theme.overrides[colorToken(Color::SeekKnob)] = green;
    theme.overrides[colorToken(ImGuiCol_Text)] = pink;
    const ThemeColors resolved = resolveColors(theme);
    CHECK(sameColor(resolved[colorToken(Color::SeekKnob)], green));
    CHECK(sameColor(resolved[colorToken(Color::TransportFg)], pink));
    CHECK(sameColor(resolved[colorToken(Color::SeekKnobActive)], derived[colorToken(ImGuiCol_SliderGrabActive)]));
}

TEST_CASE("theme: the template theme files are read on top of is the M1 look")
{
    const ThemeColors colors = resolveColors(themeTemplate());
    CHECK(sameColor(colors[colorToken(ImGuiCol_WindowBg)], ImVec4(0.105f, 0.109f, 0.118f, 1.0f)));
    CHECK(sameColor(colors[colorToken(ImGuiCol_Text)], ImVec4(0.90f, 0.91f, 0.92f, 1.0f)));
    CHECK(sameColor(colors[colorToken(Color::Background)], ImVec4(0.075f, 0.078f, 0.086f, 1.0f)));
    CHECK(sameColor(colors[colorToken(Color::DisplayBg)], ImVec4(0.045f, 0.050f, 0.055f, 1.0f)));
    CHECK(sameColor(colors[colorToken(Color::DisplayDigits)], ImVec4(0.55f, 0.93f, 0.82f, 1.0f)));
    CHECK(sameColor(colors[colorToken(Color::Error)], ImVec4(0.95f, 0.45f, 0.40f, 1.0f)));
    CHECK(sameColor(colors[colorToken(Color::CurveChip)], ImVec4(1.0f, 0.62f, 0.25f, 1.0f)));
    // ImGui's dark accents, as before.
    ImGuiStyle dark;
    ImGui::StyleColorsDark(&dark);
    for (const ImGuiCol col : {ImGuiCol_Button, ImGuiCol_Header, ImGuiCol_CheckMark, ImGuiCol_Tab,
                               ImGuiCol_PlotHistogram}) {
        CAPTURE(colorTokens()[colorToken(col)].name);
        CHECK(sameColor(colors[colorToken(col)], dark.Colors[col]));
    }
}

TEST_CASE("theme: applying one sets ImGui's style, flipSID's colours and the font sizes")
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    REQUIRE(setupContext(nullptr, 1.0f));

    Theme theme = builtinTheme();
    theme.base = lightBase();
    theme.overrides = {};
    theme.metrics[*findMetric("rounding.frame")] = ImVec2(0.0f, 0.0f);
    theme.metrics[*findMetric("padding.window")] = ImVec2(6.0f, 5.0f);
    theme.fonts[static_cast<int>(FontRole::Text)].size = 16.0f;
    theme.fonts[static_cast<int>(FontRole::Heading)].size = 20.0f;
    applyTheme(theme, 2.0f);

    const ImGuiStyle& style = ImGui::GetStyle();
    CHECK(sameColor(style.Colors[ImGuiCol_WindowBg], lightBase()[static_cast<int>(BaseColor::Surface)]));
    CHECK(sameColor(themeColor(Color::Error), lightBase()[static_cast<int>(BaseColor::Error)]));
    CHECK(sameColor(backgroundColor(), lightBase()[static_cast<int>(BaseColor::Background)]));
    CHECK(style.FrameRounding == 0.0f);
    // Scaled by the content scale.
    CHECK(style.WindowPadding.x == doctest::Approx(12.0f));
    CHECK(style.WindowPadding.y == doctest::Approx(10.0f));
    CHECK(style.FontSizeBase == doctest::Approx(16.0f));
    CHECK(fonts().textSize == doctest::Approx(16.0f));
    CHECK(fonts().titleSize > fonts().headingSize);
    CHECK(currentTheme().base[0].x == lightBase()[0].x);

    // A font several roles use is loaded once.
    REQUIRE(loadFonts(*io.Fonts, theme));
    CHECK(fonts().display == fonts().mono);
    CHECK(fonts().effect == fonts().heading);
    CHECK(fonts().text != fonts().heading);
    CHECK(io.FontDefault == fonts().text);
    const int count = io.Fonts->Fonts.Size;
    // Loaded again, the old ones go.
    REQUIRE(loadFonts(*io.Fonts, theme));
    CHECK(io.Fonts->Fonts.Size == count);

    applyTheme(builtinTheme(), 1.0f);
    destroyContext();
}

} // namespace
} // namespace flipsid::ui
