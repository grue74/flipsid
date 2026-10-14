// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The theme editor (DESIGN §5.8, #273): drawn headless, every section, and what its edits
// ask the app for. Also the helpers its New and Duplicate use.

#include "fixtures/temp_dir.h"

#include <flipsid/ui/context.h>
#include <flipsid/ui/theme_editor.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <fstream>
#include <string>
#include <vector>

namespace flipsid::ui {
namespace {

class HeadlessImGui {
public:
    HeadlessImGui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
        io.DisplaySize = ImVec2(1280.0f, 800.0f);
        io.IniFilename = nullptr;
        setupContext(nullptr, 1.0f);
    }
    ~HeadlessImGui()
    {
        applyTheme(builtinTheme(), 1.0f);
        destroyContext();
    }

    // One frame with the editor; how many errors ImGui's stack checks found.
    ThemeEditorCommands frame(ThemeEditor& editor, int& errors)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ThemeEditorCommands commands = editor.draw();
        errors += ImGui::GetCurrentContext()->ErrorCountCurrentFrame;
        ImGui::Render();
        for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
            if (texture->Status != ImTextureStatus_OK) {
                texture->SetStatus(texture->Status == ImTextureStatus_WantDestroy
                                       ? ImTextureStatus_Destroyed
                                       : ImTextureStatus_OK);
            }
        }
        return commands;
    }
};

void writeFile(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

ThemeEntry userEntry(const Theme& theme)
{
    return ThemeEntry{"mine", theme.name, theme.author, theme.folder, true};
}

TEST_CASE("theme editor: every section draws, and drawing changes nothing")
{
    HeadlessImGui imgui;
    test::TempDir dir;
    writeFile(dir / "fonts" / "Pixel.ttf", "not really a font, just listed");
    writeFile(dir / "banner.png", "png");
    Theme theme = builtinTheme();
    theme.folder = dir.path();
    theme.overrides[colorToken(ImGuiCol_Button)] = ImVec4(1.0f, 0.0f, 0.0f, 1.0f);

    ThemeEditor editor;
    CHECK_FALSE(editor.isOpen());
    int errors = 0;
    CHECK_FALSE(imgui.frame(editor, errors).preview); // closed: nothing
    editor.open(theme, userEntry(theme));
    CHECK(editor.isOpen());
    for (const auto section : {ThemeEditor::Section::Easy, ThemeEditor::Section::Advanced,
                               ThemeEditor::Section::Fonts, ThemeEditor::Section::Banner,
                               ThemeEditor::Section::Metrics}) {
        editor.showSection(section);
        for (int i = 0; i < 3; ++i) {
            const ThemeEditorCommands c = imgui.frame(editor, errors);
            CHECK_FALSE(c.preview);
            CHECK_FALSE(c.save);
            CHECK_FALSE(c.saveAs);
            CHECK_FALSE(c.revert);
        }
    }
    CHECK(errors == 0);
    CHECK_FALSE(editor.dirty());
}

TEST_CASE("theme editor: edits are previewed, and marked unsaved")
{
    HeadlessImGui imgui;
    Theme theme = builtinTheme();
    ThemeEditor editor;
    editor.open(theme, userEntry(theme));
    int errors = 0;

    const ImVec4 orange(0.99f, 0.6f, 0.04f, 1.0f);
    editor.setBase(BaseColor::Accent, orange);
    CHECK(editor.dirty());
    ThemeEditorCommands c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK_FALSE(c.fontsChanged);
    CHECK(c.preview->base[static_cast<int>(BaseColor::Accent)].x == orange.x);
    // Once: the next frame has nothing new to show.
    CHECK_FALSE(imgui.frame(editor, errors).preview);

    // A token set, and back to derived.
    editor.setToken(colorToken(Color::Playing), orange);
    c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK(c.preview->overrides[colorToken(Color::Playing)].has_value());
    editor.setToken(colorToken(Color::Playing), std::nullopt);
    c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK_FALSE(c.preview->overrides[colorToken(Color::Playing)].has_value());

    // A font's size needs no new font; another font does.
    FontSpec text = theme.fonts[static_cast<int>(FontRole::Text)];
    text.size = 18.0f;
    editor.setFont(FontRole::Text, text);
    c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK_FALSE(c.fontsChanged);
    CHECK(c.preview->fonts[static_cast<int>(FontRole::Text)].size == 18.0f);
    text.builtin = BuiltinFont::JetBrainsMono;
    editor.setFont(FontRole::Text, text);
    c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK(c.fontsChanged);

    editor.setMetric(*findMetric("rounding.frame"), ImVec2(0.0f, 0.0f));
    editor.setBanner("strip.png");
    editor.setName("Renamed");
    c = imgui.frame(editor, errors);
    REQUIRE(c.preview);
    CHECK(c.preview->metrics[*findMetric("rounding.frame")].x == 0.0f);
    CHECK(c.preview->banner == "strip.png");
    CHECK(c.preview->name == "Renamed");
    CHECK(editor.dirty());

    // Saved (the app writes it and says so): nothing to save any more.
    editor.setSaved(editor.edited(), userEntry(editor.edited()));
    CHECK_FALSE(editor.dirty());
    CHECK(editor.saved().name == "Renamed");
    CHECK(errors == 0);
}

TEST_CASE("theme editor: flipSID's own themes are saved as copies")
{
    HeadlessImGui imgui;
    ThemeEditor editor;
    editor.open(builtinTheme(), ThemeEntry{"", builtinTheme().name, {}, {}, false});
    CHECK_FALSE(editor.editableInPlace());
    editor.open(builtinTheme(), userEntry(builtinTheme()));
    CHECK(editor.editableInPlace());
}

TEST_CASE("theme editor: new themes get a folder name of their own")
{
    const std::vector<std::string> none;
    CHECK(themeIdFor("ZOO 2026", none) == "zoo-2026");
    CHECK(themeIdFor("  Green -- Phosphor! ", none) == "green-phosphor");
    CHECK(themeIdFor("\xC3\xA4\xC3\xB6", none) == "theme"); // nothing ASCII in it
    const std::vector<std::string> taken = {"", "alumni", "alumni-2"};
    CHECK(themeIdFor("Alumni", taken) == "alumni-3");
}

TEST_CASE("theme editor: a duplicate takes its files along")
{
    test::TempDir dir;
    const auto from = dir / "from";
    writeFile(from / "fonts" / "Pixel.ttf", "font bytes");
    writeFile(from / "banner.png", "png bytes");
    Theme theme = builtinTheme();
    theme.name = "Original";
    theme.folder = from;
    theme.fonts[static_cast<int>(FontRole::Effect)].file = "fonts/Pixel.ttf";
    theme.fonts[static_cast<int>(FontRole::Heading)].file = "Gone.ttf";
    theme.banner = "banner.png";

    std::vector<std::string> notes;
    std::string error;
    const auto to = dir / "user" / "copy";
    const auto copy = copyThemeFolder(theme, to, notes, error);
    REQUIRE(copy);
    CHECK(copy->folder == to);
    CHECK(std::filesystem::exists(to / "theme.json"));
    CHECK(std::filesystem::exists(to / "fonts" / "Pixel.ttf"));
    CHECK(std::filesystem::exists(to / "banner.png"));
    // The missing one is a note, not a failure.
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("Gone.ttf") != std::string::npos);

    std::vector<std::string> loadNotes;
    const auto back = loadThemeFolder(to, loadNotes);
    REQUIRE(back);
    CHECK(back->name == "Original");
    CHECK(back->banner == "banner.png");
    CHECK(back->fonts[static_cast<int>(FontRole::Effect)].file == "fonts/Pixel.ttf");
}

} // namespace
} // namespace flipsid::ui
