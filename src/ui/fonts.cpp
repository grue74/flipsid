// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/embedded_fonts.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>

#include <flipsid/common/file_io.h>

#include <misc/freetype/imgui_freetype.h>
#ifdef IMGUI_ENABLE_STB_TRUETYPE
#include <imgui_internal.h> // ImFontAtlasGetFontLoaderForStbTruetype
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <span>
#include <vector>

namespace flipsid::ui {
namespace {

// Font files bigger than this aren't UI fonts (Inter's full set is about 800 KB; a CJK
// fallback font can be 10 MB or more).
constexpr std::uintmax_t maxFontBytes = 32 * 1024 * 1024;

Fonts loaded;
// What loadFonts() added, to remove on the next call.
std::vector<ImFont*> added;
TextRendering rendering = TextRendering::Sharp;

// FreeType's flags for a font (ImFontConfig::FontLoaderFlags). An outline font follows the
// rendering setting. A pixel font is drawn monochrome and unhinted: anti-aliasing would
// blur its pixels and the auto-hinter would move them.
unsigned loaderFlags(bool pixel)
{
    if (pixel) {
        return ImGuiFreeTypeLoaderFlags_Monochrome | ImGuiFreeTypeLoaderFlags_NoHinting;
    }
    return rendering == TextRendering::Sharp ? ImGuiFreeTypeLoaderFlags_LightHinting
                                             : ImGuiFreeTypeLoaderFlags_NoHinting;
}

std::span<const unsigned char> builtinData(BuiltinFont font)
{
    switch (font) {
    case BuiltinFont::InterSemiBold:
        return embedded::interSemiBold;
    case BuiltinFont::JetBrainsMono:
        return embedded::jetBrainsMonoRegular;
    case BuiltinFont::InterRegular:
    case BuiltinFont::Count:
        break;
    }
    return embedded::interRegular;
}

// The sfnt header of a TTF or OTF file. ImGui asserts on data that isn't a font (debug
// builds), so a theme's file is checked before it gets there. Collections (ttcf) aren't
// taken: a theme can't say which font in one it means.
bool looksLikeFont(std::string_view data)
{
    if (data.size() < 256) {
        return false;
    }
    const std::string_view tag = data.substr(0, 4);
    return tag == std::string_view("\0\1\0\0", 4) || tag == "OTTO" || tag == "true";
}

// A font file of the theme's: the atlas keeps a copy of its data, which ImGui 1.92 reads
// again to rasterize new sizes on demand.
ImFont* addFile(ImFontAtlas& atlas, const std::filesystem::path& path, float size, bool pixel,
                BuiltinFont fallback, std::vector<std::string>* notes)
{
    std::string data;
    std::string error;
    if (!fileio::readWholeFile(path, data, error, maxFontBytes)) {
        if (notes != nullptr) {
            notes->push_back(fileio::utf8FromPath(path) + ": " + error +
                             "; the built-in font instead");
        }
        return nullptr;
    }
    if (!looksLikeFont(data)) {
        if (notes != nullptr) {
            notes->push_back(fileio::utf8FromPath(path) +
                             ": not a TrueType or OpenType font; the built-in font instead");
        }
        return nullptr;
    }
    void* copy = IM_ALLOC(data.size());
    std::memcpy(copy, data.data(), data.size());
    ImFontConfig config;
    config.FontDataOwnedByAtlas = true;
    config.FontLoaderFlags = loaderFlags(pixel);
    // A pixel font's glyphs advance whole pixels, or a monochrome glyph lands between two
    // columns and the texture filter smears it over both.
    config.PixelSnapH = pixel;
    std::snprintf(config.Name, sizeof(config.Name), "%s",
                  fileio::utf8FromPath(path.filename()).c_str());
    ImFont* font = atlas.AddFontFromMemoryTTF(copy, static_cast<int>(data.size()), size, &config);
    if (font == nullptr) {
        if (notes != nullptr) {
            notes->push_back(fileio::utf8FromPath(path) +
                             ": not a font ImGui can read; the built-in font instead");
        }
        return nullptr;
    }
    // The role's built-in font behind it, for the glyphs it lacks: a theme's font rarely
    // has the UI's symbols (the playing row's ▶, arrows).
    const std::span<const unsigned char> builtin = builtinData(fallback);
    ImFontConfig merge;
    merge.MergeMode = true;
    merge.DstFont = font;
    merge.FontDataOwnedByAtlas = false;
    merge.FontLoaderFlags = loaderFlags(false);
    std::snprintf(merge.Name, sizeof(merge.Name), "%s", builtinFontName(fallback).data());
    atlas.AddFontFromMemoryTTF(const_cast<unsigned char*>(builtin.data()),
                               static_cast<int>(builtin.size()), size, &merge);
    return font;
}

ImFont* addBuiltin(ImFontAtlas& atlas, BuiltinFont font, float size)
{
    const std::span<const unsigned char> data = builtinData(font);
    ImFontConfig config;
    // The data lives in the binary for the whole run, and ImGui 1.92 keeps reading it to
    // rasterize new sizes on demand.
    config.FontDataOwnedByAtlas = false;
    config.FontLoaderFlags = loaderFlags(false);
    std::snprintf(config.Name, sizeof(config.Name), "%s", builtinFontName(font).data());
    // ImGui takes void* but only reads the data when it doesn't own it.
    return atlas.AddFontFromMemoryTTF(const_cast<unsigned char*>(data.data()),
                                      static_cast<int>(data.size()), size, &config);
}

} // namespace

void setTextRendering(TextRendering value)
{
    rendering = value;
}

TextRendering textRendering()
{
    return rendering;
}

bool loadFonts(ImFontAtlas& atlas, const Theme& theme, std::vector<std::string>* notes)
{
#ifdef IMGUI_ENABLE_STB_TRUETYPE
    // Debug builds only: FLIPSID_STB_FONTS=1 rasterizes with ImGui's stb_truetype, the
    // loader before FreeType (#139), to compare the two (with FLIPSID_LOW_DENSITY=1 for a
    // 1× screen). stb_truetype ignores the FreeType flags, so Sharp and Smooth look alike.
    if (const char* stb = std::getenv("FLIPSID_STB_FONTS"); stb != nullptr && *stb == '1') {
        atlas.SetFontLoader(ImFontAtlasGetFontLoaderForStbTruetype());
    }
#endif
    for (ImFont* font : added) {
        // Only if it's this atlas's: a new ImGui context (the tests make one per case)
        // comes with a new atlas.
        if (atlas.Fonts.contains(font)) {
            atlas.RemoveFont(font);
        }
    }
    added.clear();

    // The text role first: the first font is ImGui's default.
    constexpr std::array order = {FontRole::Text, FontRole::Heading, FontRole::Mono,
                                  FontRole::Display, FontRole::Effect};
    std::array<ImFont*, fontRoleCount> byRole{};
    // What's loaded, by file (a failed one as null, so it's tried once) and by built-in
    // font: a font several roles use is one ImFont, each role at its own size.
    std::map<std::string, ImFont*> files;
    std::array<ImFont*, static_cast<int>(BuiltinFont::Count)> builtins{};
    bool ok = true;
    for (const FontRole role : order) {
        const FontSpec& spec = theme.fonts[static_cast<int>(role)];
        ImFont* font = nullptr;
        if (!spec.file.empty()) {
            const auto found = files.find(spec.file);
            if (found != files.end()) {
                font = found->second;
            } else {
                font = addFile(atlas, theme.folder / fileio::pathFromUtf8(spec.file), spec.size,
                               spec.pixel, spec.builtin, notes);
                ok = ok && font != nullptr;
                files.emplace(spec.file, font);
            }
        }
        if (font == nullptr) {
            ImFont*& builtin = builtins[static_cast<int>(spec.builtin)];
            if (builtin == nullptr) {
                builtin = addBuiltin(atlas, spec.builtin, spec.size);
                ok = ok && builtin != nullptr;
            }
            font = builtin;
        }
        if (font != nullptr && std::find(added.begin(), added.end(), font) == added.end()) {
            added.push_back(font);
        }
        byRole[static_cast<int>(role)] = font;
    }
    loaded.text = byRole[static_cast<int>(FontRole::Text)];
    loaded.heading = byRole[static_cast<int>(FontRole::Heading)];
    loaded.mono = byRole[static_cast<int>(FontRole::Mono)];
    loaded.display = byRole[static_cast<int>(FontRole::Display)];
    loaded.effect = byRole[static_cast<int>(FontRole::Effect)];
    ImGui::GetIO().FontDefault = loaded.text;
    return ok;
}

const Fonts& fonts()
{
    return loaded;
}

namespace detail {
Fonts& mutableFonts()
{
    return loaded;
}
} // namespace detail

} // namespace flipsid::ui
