// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The UI fonts by role (DESIGN §5.5, §5.8): the theme picks a font and a size for each of
// text, headings, monospace (addresses, MD5s, registers), the display and effects. The
// built-in ones are compiled into the binary: Inter Regular and SemiBold, JetBrains Mono.
//
// ImGui 1.92 renders fonts at any size on demand, so each font is loaded once and sizes
// are picked per use: PushFont(fonts().mono, fonts().monoSize). Sizes are in unscaled
// pixels; ImGui multiplies them by style.FontScaleDpi (the display's content scale, see
// theme.h) and rasterizes at the framebuffer density, so Retina and 150 % displays get
// crisp text without separate atlases.
//
// FreeType rasterizes them (#139): hinted, so stems and baselines sit on the pixel grid
// at 1× density, where ImGui's own rasterizer left 15 px text smudged. A theme's pixel
// font (FontSpec::pixel) is drawn without anti-aliasing and hinting instead, so its
// pixels stay square.

#pragma once

#include <flipsid/settings/settings.h>

#include <imgui.h>

#include <string>
#include <vector>

namespace flipsid::ui {

struct Theme;

struct Fonts {
    ImFont* text = nullptr; // also ImGui's default font
    ImFont* heading = nullptr;
    ImFont* mono = nullptr;
    ImFont* display = nullptr;
    ImFont* effect = nullptr;
    // The current theme's sizes (applyTheme()).
    float textSize = 15.0f;
    float headingSize = 17.0f;
    float titleSize = 21.0f; // the heading font, larger
    float monoSize = 14.0f;
    float displaySize = 30.45f;
    float effectSize = 21.0f;
};

// How the outline fonts are rasterized (Settings > Display > Text; the enum is in
// settings.h). For the next loadFonts(): a change takes effect when the fonts are loaded
// again.
void setTextRendering(TextRendering rendering);
TextRendering textRendering();

// Puts the theme's fonts in the atlas, replacing those an earlier call added, the text
// font first so it becomes the default. A font used by several roles is loaded once.
// A font file that's missing or unreadable falls back to the role's built-in font, with a
// note. Returns false if any font failed. Between frames only.
bool loadFonts(ImFontAtlas& atlas, const Theme& theme, std::vector<std::string>* notes = nullptr);

// The fonts loadFonts() added to the current ImGui context's atlas.
const Fonts& fonts();

// PushFont()/PopFont() for a scope. A size of 0 keeps the current size.
class ScopedFont {
public:
    explicit ScopedFont(ImFont* font, float size = 0.0f) { ImGui::PushFont(font, size); }
    ~ScopedFont() { ImGui::PopFont(); }
    ScopedFont(const ScopedFont&) = delete;
    ScopedFont& operator=(const ScopedFont&) = delete;
};

namespace detail {
// applyTheme() sets the sizes.
Fonts& mutableFonts();
} // namespace detail

} // namespace flipsid::ui
