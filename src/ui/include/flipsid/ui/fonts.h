// SPDX-License-Identifier: GPL-2.0-or-later
//
// The UI fonts (DESIGN §5.5), compiled into the binary: Inter Regular for text, Inter
// SemiBold for headings, JetBrains Mono for tabular data (addresses, MD5s, registers).
//
// ImGui 1.92 renders fonts at any size on demand, so each font is loaded once and sizes
// are picked per use: PushFont(fonts().mono, monoFontSize). Sizes are in unscaled pixels;
// ImGui multiplies them by style.FontScaleDpi (the display's content scale, see theme.h)
// and rasterizes at the framebuffer density, so Retina and 150 % displays get crisp text
// without separate atlases.

#pragma once

#include <imgui.h>

namespace flipsid::ui {

inline constexpr float bodyFontSize = 15.0f;
inline constexpr float headingFontSize = 17.0f;
inline constexpr float titleFontSize = 21.0f;
// JetBrains Mono looks bigger than Inter at the same pixel size (wider glyphs).
inline constexpr float monoFontSize = 14.0f;

struct Fonts {
    ImFont* regular = nullptr; // also ImGui's default font
    ImFont* semiBold = nullptr;
    ImFont* mono = nullptr;
};

// Adds the embedded fonts to the atlas, Inter Regular first so it becomes the default.
// Returns false if one fails to load (a corrupt embed); ImGui then falls back to its own
// font for the missing ones.
bool loadFonts(ImFontAtlas& atlas);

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

} // namespace flipsid::ui
