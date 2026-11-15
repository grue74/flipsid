// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Theme files (DESIGN §5.8): theme.json's parsing and fallbacks, writing it back, theme
// folders and their relative paths, and font files that aren't there.

#include "fixtures/temp_dir.h"

#include <flipsid/ui/context.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme_file.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <misc/freetype/imgui_freetype.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

bool sameColor(ImVec4 a, ImVec4 b)
{
    return formatHexColor(a) == formatHexColor(b);
}

bool sameMetrics(const std::array<ImVec2, metricCount>& a, const std::array<ImVec2, metricCount>& b)
{
    return std::ranges::equal(a, b, [](ImVec2 x, ImVec2 y) { return x.x == y.x && x.y == y.y; });
}

bool anyNoteMentions(const std::vector<std::string>& notes, std::string_view part)
{
    return std::ranges::any_of(notes, [&](const std::string& note) {
        return note.find(part) != std::string::npos;
    });
}

void writeFile(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

TEST_CASE("theme file: hex colours")
{
    const auto green = parseHexColor("#20e000");
    REQUIRE(green);
    CHECK(green->x == doctest::Approx(0x20 / 255.0f));
    CHECK(green->y == doctest::Approx(0xe0 / 255.0f));
    CHECK(green->z == 0.0f);
    CHECK(green->w == 1.0f);
    const auto half = parseHexColor("#FFFFFF80");
    REQUIRE(half);
    CHECK(half->w == doctest::Approx(128 / 255.0f));
    for (const char* bad : {"", "20e000", "#20e00", "#20e0000", "#gg0000", "#20e000ff0"}) {
        CAPTURE(bad);
        CHECK_FALSE(parseHexColor(bad));
    }
    CHECK(formatHexColor(*green) == "#20e000");
    CHECK(formatHexColor(*half) == "#ffffff80");
    // Out of range is clamped.
    CHECK(formatHexColor(ImVec4(2.0f, -1.0f, 0.5f, 1.0f)) == "#ff0080");
}

TEST_CASE("theme file: a few base colours are a whole theme")
{
    std::vector<std::string> notes;
    const auto theme = parseTheme(R"({
        "schema": 1,
        "name": "Green",
        "author": "Someone",
        // Comments and trailing commas, as people edit it.
        "base": {"background": "#000100", "surface": "#051107", "text": "#90ff90", "accent": "#20e000",},
    })", notes);
    REQUIRE(theme);
    CHECK(notes.empty());
    CHECK(theme->name == "Green");
    CHECK(theme->author == "Someone");
    CHECK(sameColor(theme->base[static_cast<int>(BaseColor::Accent)], *parseHexColor("#20e000")));
    // What it leaves out is the template's.
    CHECK(sameColor(theme->base[static_cast<int>(BaseColor::Error)],
                    themeTemplate().base[static_cast<int>(BaseColor::Error)]));
    CHECK(theme->fonts == themeTemplate().fonts);
    CHECK(theme->metrics[*findMetric("rounding.frame")].x == themeTemplate().metrics[*findMetric("rounding.frame")].x);
    // Nothing set: every colour follows its base, none of the template's own.
    CHECK(std::ranges::none_of(theme->overrides, [](const auto& c) { return c.has_value(); }));
    const ThemeColors colors = resolveColors(*theme);
    CHECK(sameColor(colors[colorToken(ImGuiCol_WindowBg)], *parseHexColor("#051107")));
    CHECK(sameColor(colors[colorToken(ImGuiCol_CheckMark)], *parseHexColor("#20e000")));
}

TEST_CASE("theme file: tokens, fonts, banner and metrics")
{
    std::vector<std::string> notes;
    const auto theme = parseTheme(R"({
        "schema": 1,
        "name": "Full",
        "colors": {"button.hovered": "#5cff3d", "display.digits": "#20e000cc"},
        "fonts": {
            "text": {"file": "fonts/Mono.ttf", "builtin": "JetBrains Mono", "size": 15},
            "heading": {"builtin": "Inter Regular", "size": 18.5},
            "effect": {"file": "Pixel.ttf", "size": 24, "pixel": true}
        },
        "banner": "banner.png", "bannerEdgeToEdge": true,
        "metrics": {"rounding.frame": 0, "padding.window": [6, 4], "border.frame": 1}
    })", notes);
    REQUIRE(theme);
    CHECK(notes.empty());
    CHECK(sameColor(*theme->overrides[colorToken(ImGuiCol_ButtonHovered)], *parseHexColor("#5cff3d")));
    CHECK(theme->overrides[colorToken(Color::DisplayDigits)]->w == doctest::Approx(0xcc / 255.0f));
    const FontSpec& text = theme->fonts[static_cast<int>(FontRole::Text)];
    CHECK(text.file == "fonts/Mono.ttf");
    CHECK(text.builtin == BuiltinFont::JetBrainsMono);
    CHECK(text.size == 15.0f);
    CHECK(theme->fonts[static_cast<int>(FontRole::Heading)].builtin == BuiltinFont::InterRegular);
    CHECK(theme->fonts[static_cast<int>(FontRole::Heading)].size == 18.5f);
    CHECK(theme->fonts[static_cast<int>(FontRole::Effect)].file == "Pixel.ttf");
    CHECK(theme->fonts[static_cast<int>(FontRole::Effect)].pixel);
    CHECK_FALSE(text.pixel);
    CHECK(theme->banner == "banner.png");
    CHECK(theme->bannerEdgeToEdge);
    CHECK(theme->metrics[*findMetric("rounding.frame")].x == 0.0f);
    CHECK(theme->metrics[*findMetric("padding.window")].x == 6.0f);
    CHECK(theme->metrics[*findMetric("padding.window")].y == 4.0f);
    CHECK(theme->metrics[*findMetric("border.frame")].x == 1.0f);
}

TEST_CASE("theme file: bad values are notes, and the rest still loads")
{
    std::vector<std::string> notes;
    const auto theme = parseTheme(R"({
        "schema": 1,
        "name": "Bad",
        "base": {"accent": "green", "sparkle": "#ffffff", "text": "#eeeeee"},
        "colors": {"no.such.token": "#ffffff", "button": 3},
        "fonts": {
            "text": {"file": "/etc/passwd", "size": 200},
            "heading": {"file": "../other/Font.ttf"},
            "mono": {"builtin": "Comic Sans"},
            "fancy": {"size": 12}
        },
        "banner": "C:/banner.png",
        "metrics": {"rounding.frame": -1, "padding.window": [1], "glow": 4}
    })", notes);
    REQUIRE(theme);
    CHECK(theme->name == "Bad");
    CHECK(sameColor(theme->base[static_cast<int>(BaseColor::Text)], *parseHexColor("#eeeeee")));
    CHECK(sameColor(theme->base[static_cast<int>(BaseColor::Accent)],
                    themeTemplate().base[static_cast<int>(BaseColor::Accent)]));
    for (const char* part : {"base.accent", "base.sparkle", "colors.no.such.token", "colors.button",
                             "fonts.text.file", "fonts.text.size", "fonts.heading.file",
                             "fonts.mono.builtin", "fonts.fancy", "banner", "metrics.rounding.frame",
                             "metrics.padding.window", "metrics.glow"}) {
        CAPTURE(part);
        CHECK(anyNoteMentions(notes, part));
    }
    // Files outside the theme's folder aren't taken.
    CHECK(theme->fonts == themeTemplate().fonts);
    CHECK(theme->banner.empty());
    CHECK(sameMetrics(theme->metrics, themeTemplate().metrics));
}

TEST_CASE("theme file: the built-in theme is what the Graphite theme file was")
{
    // assets/themes/graphite/theme.json, before it became the built-in theme (2026-10-15).
    std::vector<std::string> notes;
    const auto graphite = parseTheme(R"({
        "schema": 1,
        "name": "Graphite",
        "author": "flipSID",
        "base": {
            "background": "#0e0f11", "surface": "#17191c", "text": "#e6e8eb", "accent": "#3d8bfd",
            "highlight": "#6ee7c8", "warning": "#f5b83d", "error": "#f26b5e"
        },
        "metrics": {"rounding.window": 6, "rounding.frame": 4, "rounding.tab": 4, "rounding.popup": 6}
    })", notes);
    REQUIRE(graphite);
    CHECK(notes.empty());
    const Theme& builtin = builtinTheme();
    CHECK(builtin.name == "flipSID");
    const ThemeColors a = resolveColors(*graphite);
    const ThemeColors b = resolveColors(builtin);
    for (int i = 0; i < colorCount; ++i) {
        CAPTURE(colorTokens()[i].name);
        CHECK(sameColor(a[i], b[i]));
    }
    CHECK(graphite->fonts == builtin.fonts);
    CHECK(sameMetrics(graphite->metrics, builtin.metrics));
}

TEST_CASE("theme file: what isn't a theme")
{
    std::vector<std::string> notes;
    CHECK_FALSE(parseTheme("{not json", notes));
    CHECK_FALSE(parseTheme("[1, 2]", notes));
    CHECK_FALSE(parseTheme(R"({"schema": 99, "name": "Future"})", notes));
    CHECK(anyNoteMentions(notes, "newer"));
}

TEST_CASE("theme file: written and read back, the same theme")
{
    Theme theme = themeTemplate();
    theme.name = "Round trip";
    theme.author = "Tests";
    theme.base[static_cast<int>(BaseColor::Accent)] = *parseHexColor("#fc990a");
    theme.overrides = {};
    theme.overrides[colorToken(ImGuiCol_Button)] = *parseHexColor("#00ceff");
    theme.overrides[colorToken(Color::Playing)] = *parseHexColor("#f5d06380");
    theme.fonts[static_cast<int>(FontRole::Text)] = FontSpec{"IBMPlexSans.ttf", BuiltinFont::InterRegular, 16.0f};
    theme.fonts[static_cast<int>(FontRole::Effect)] = FontSpec{"Sixtyfour.ttf", BuiltinFont::JetBrainsMono, 22.0f, true};
    theme.metrics[*findMetric("rounding.frame")] = ImVec2(0.0f, 0.0f);
    theme.metrics[*findMetric("padding.frame")] = ImVec2(5.0f, 3.0f);
    theme.banner = "strip.png";
    theme.bannerEdgeToEdge = true;

    const std::string json = serializeTheme(theme);
    CHECK(json.find("\"schema\": 1") != std::string::npos);
    // Only the set colours, and only the metrics that differ.
    CHECK(json.find("\"button\"") != std::string::npos);
    CHECK(json.find("\"button.hovered\"") == std::string::npos);
    CHECK(json.find("\"rounding.window\"") == std::string::npos);
    // "pixel" only where it's set.
    CHECK(json.find("\"pixel\": true") != std::string::npos);
    CHECK(json.find("\"pixel\": false") == std::string::npos);

    std::vector<std::string> notes;
    const auto back = parseTheme(json, notes);
    REQUIRE(back);
    CHECK(notes.empty());
    CHECK(back->name == theme.name);
    CHECK(back->author == theme.author);
    CHECK(back->banner == theme.banner);
    CHECK(back->bannerEdgeToEdge);
    CHECK(back->fonts == theme.fonts);
    CHECK(sameMetrics(back->metrics, theme.metrics));
    for (int i = 0; i < baseColorCount; ++i) {
        CHECK(formatHexColor(back->base[i]) == formatHexColor(theme.base[i]));
    }
    for (int i = 0; i < colorCount; ++i) {
        CAPTURE(colorTokens()[i].name);
        REQUIRE(back->overrides[i].has_value() == theme.overrides[i].has_value());
        if (theme.overrides[i]) {
            CHECK(formatHexColor(*back->overrides[i]) == formatHexColor(*theme.overrides[i]));
        }
    }
}

TEST_CASE("theme file: folders, found in flipSID's and the user's themes")
{
    test::TempDir dir;
    const auto own = dir / "app-themes";
    const auto user = dir / "user-themes";
    writeFile(own / "alumni" / "theme.json", R"({"schema": 1, "name": "Alumni", "author": "flipSID"})");
    writeFile(own / "zoo" / "theme.json", R"({"schema": 1, "name": "ZOO 2026"})");
    writeFile(own / "broken" / "theme.json", "{oops");
    std::filesystem::create_directories(own / "empty"); // no theme.json: not a theme
    // The user's copy of a theme of flipSID's wins.
    writeFile(user / "zoo" / "theme.json", R"({"schema": 1, "name": "My ZOO"})");
    writeFile(user / "nameless" / "theme.json", R"({"schema": 1})");

    std::vector<std::string> notes;
    const std::vector<std::filesystem::path> roots = {own, user, dir / "not-there"};
    const std::vector<ThemeEntry> themes = findThemes(roots, 1, notes);
    REQUIRE(themes.size() == 4);
    CHECK(themes[0].id.empty()); // the built-in one first
    CHECK(themes[0].name == builtinTheme().name);
    CHECK(themes[1].name == "Alumni");
    CHECK_FALSE(themes[1].userTheme);
    CHECK(themes[1].author == "flipSID");
    CHECK(themes[2].name == "My ZOO");
    CHECK(themes[2].id == "zoo");
    CHECK(themes[2].userTheme);
    CHECK(themes[3].name == "nameless"); // the folder's name without one
    CHECK(anyNoteMentions(notes, "broken"));

    notes.clear();
    const Theme alumni = loadTheme(themes, "alumni", notes);
    CHECK(alumni.name == "Alumni");
    CHECK(alumni.folder == own / "alumni");
    CHECK(notes.empty());
    const Theme gone = loadTheme(themes, "deleted", notes);
    CHECK(gone.name == builtinTheme().name);
    CHECK(anyNoteMentions(notes, "deleted"));
    CHECK(loadTheme(themes, "", notes).name == builtinTheme().name);

    // Saved and found again.
    Theme mine = alumni;
    mine.name = "Mine";
    std::string error;
    REQUIRE(saveThemeFolder(mine, user / "mine", error));
    const auto found = findThemes(roots, 1, notes);
    CHECK(std::ranges::any_of(found, [](const ThemeEntry& e) { return e.id == "mine" && e.name == "Mine"; }));
}

TEST_CASE("theme file: a font file that isn't there falls back to the built-in font")
{
    test::TempDir dir;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    REQUIRE(setupContext(nullptr, 1.0f));

    Theme theme = builtinTheme();
    theme.folder = dir.path();
    theme.fonts[static_cast<int>(FontRole::Effect)] = FontSpec{"Missing.ttf", BuiltinFont::JetBrainsMono, 24.0f};
    writeFile(dir / "NotAFont.ttf", "this isn't a font");
    theme.fonts[static_cast<int>(FontRole::Heading)] = FontSpec{"NotAFont.ttf", BuiltinFont::InterSemiBold, 17.0f};
    std::vector<std::string> notes;
    CHECK_FALSE(loadFonts(*io.Fonts, theme, &notes));
    CHECK(anyNoteMentions(notes, "Missing.ttf"));
    CHECK(anyNoteMentions(notes, "NotAFont.ttf"));
    // Each role still has a font: its built-in one.
    REQUIRE(fonts().effect != nullptr);
    REQUIRE(fonts().heading != nullptr);
    CHECK(fonts().effect == fonts().mono); // JetBrains Mono, as the mono role's
    CHECK(fonts().heading->IsGlyphInFont(ImWchar{'A'}));

    // A real font file in the folder: the built-in one's bytes under another name.
    {
        // Reach the embedded font through the atlas: its source data.
        const ImFontConfig* config = fonts().text->Sources[0];
        writeFile(dir / "fonts" / "Copy.ttf",
                  std::string_view(static_cast<const char*>(config->FontData),
                                   static_cast<std::size_t>(config->FontDataSize)));
    }
    theme.fonts[static_cast<int>(FontRole::Effect)] = FontSpec{"fonts/Copy.ttf", BuiltinFont::JetBrainsMono, 24.0f};
    notes.clear();
    loadFonts(*io.Fonts, theme, &notes);
    CHECK_FALSE(anyNoteMentions(notes, "Copy.ttf"));
    REQUIRE(fonts().effect != nullptr);
    CHECK(fonts().effect != fonts().mono);
    CHECK(fonts().effect->IsGlyphInFont(ImWchar{0x00e4}));

    destroyContext();
}

TEST_CASE("theme file: FreeType rasterizes the fonts, hinted, and a pixel font monochrome (#139)")
{
    test::TempDir dir;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    setTextRendering(TextRendering::Sharp);
    REQUIRE(setupContext(nullptr, 1.0f));
    CHECK(std::string_view(io.Fonts->FontLoaderName).starts_with("FreeType"));

    // Sharp: light hinting on every source, the built-in fonts included.
    REQUIRE(fonts().text != nullptr);
    REQUIRE_FALSE(fonts().text->Sources.empty());
    CHECK((fonts().text->Sources[0]->FontLoaderFlags & ImGuiFreeTypeLoaderFlags_LightHinting) != 0);
    CHECK((fonts().text->Sources[0]->FontLoaderFlags & ImGuiFreeTypeLoaderFlags_Monochrome) == 0);
    CHECK_FALSE(fonts().text->Sources[0]->PixelSnapH);

    // A pixel font of the theme's (the built-in font's bytes stand in for one): monochrome,
    // unhinted, whole-pixel advances; the built-in font merged behind it stays hinted.
    {
        const ImFontConfig* config = fonts().text->Sources[0];
        writeFile(dir / "Pixel.ttf",
                  std::string_view(static_cast<const char*>(config->FontData),
                                   static_cast<std::size_t>(config->FontDataSize)));
    }
    Theme theme = builtinTheme();
    theme.folder = dir.path();
    theme.fonts[static_cast<int>(FontRole::Effect)] = FontSpec{"Pixel.ttf", BuiltinFont::JetBrainsMono, 24.0f, true};
    std::vector<std::string> notes;
    REQUIRE(loadFonts(*io.Fonts, theme, &notes));
    CHECK(notes.empty());
    REQUIRE(fonts().effect != nullptr);
    REQUIRE(fonts().effect->Sources.size() == 2);
    const ImFontConfig& pixel = *fonts().effect->Sources[0];
    CHECK((pixel.FontLoaderFlags & ImGuiFreeTypeLoaderFlags_Monochrome) != 0);
    CHECK((pixel.FontLoaderFlags & ImGuiFreeTypeLoaderFlags_NoHinting) != 0);
    CHECK(pixel.PixelSnapH);
    const ImFontConfig& behind = *fonts().effect->Sources[1];
    CHECK(behind.MergeMode);
    CHECK((behind.FontLoaderFlags & ImGuiFreeTypeLoaderFlags_LightHinting) != 0);
    CHECK_FALSE(behind.PixelSnapH);

    // Smooth: loaded again, no hinting on the outline fonts.
    setTextRendering(TextRendering::Smooth);
    REQUIRE(loadFonts(*io.Fonts, theme, &notes));
    CHECK((fonts().text->Sources[0]->FontLoaderFlags & ImGuiFreeTypeLoaderFlags_NoHinting) != 0);
    CHECK((fonts().text->Sources[0]->FontLoaderFlags & ImGuiFreeTypeLoaderFlags_LightHinting) == 0);
    setTextRendering(TextRendering::Sharp);

    destroyContext();
}

} // namespace
} // namespace flipsid::ui
