// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Theme files (DESIGN §5.8): a theme is a folder, themes/<id>/theme.json, plus the files
// it names by a path relative to that folder (fonts, the banner). Sharing one is copying
// the folder. flipSID looks in its own themes/ (shipped beside the app) and the user's
// themes/ in the settings folder, one level down.
//
// theme.json:
//   {
//     "schema": 1,
//     "name": "Alumni", "author": "...",
//     "base": {"background": "#000100", "surface": "#051107", "text": "#90ff90", ...},
//     "colors": {"button.hovered": "#5cff3d", "display.digits": "#20e000cc", ...},
//     "fonts": {"text": {"file": "JetBrainsMono-Regular.ttf", "size": 15},
//               "heading": {"builtin": "Inter SemiBold", "size": 17},
//               "effect": {"file": "Silkscreen-Regular.ttf", "size": 24, "pixel": true}, ...},
//     "banner": "banner.png", "bannerEdgeToEdge": true,
//     "metrics": {"rounding.frame": 0, "padding.window": [10, 10], ...}
//   }
// Whatever it leaves out falls back to what its base colours derive (colours), then to the
// built-in theme. A bad value is a note, never a theme that fails to load.

#pragma once

#include <flipsid/ui/theme.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::ui {

inline constexpr int themeSchema = 1;

// "#rrggbb" or "#rrggbbaa".
std::optional<ImVec4> parseHexColor(std::string_view text);
std::string formatHexColor(ImVec4 color);

// The theme in `json`, on top of the built-in theme. Returns nothing when it isn't a
// theme at all (not JSON, not an object, or from a newer schema); notes say what was
// skipped.
std::optional<Theme> parseTheme(std::string_view json, std::vector<std::string>& notes);

// As theme.json: the base colours, the overrides, the fonts and metrics that differ from
// the built-in theme's, and the banner. Not the folder.
std::string serializeTheme(const Theme& theme);

// The theme in folder/theme.json, with `folder` set. Notes are prefixed with its path.
std::optional<Theme> loadThemeFolder(const std::filesystem::path& folder,
                                     std::vector<std::string>& notes);

// Writes folder/theme.json (creating the folder).
bool saveThemeFolder(const Theme& theme, const std::filesystem::path& folder, std::string& error);

// A folder name for a new theme called `name`: lowercase letters, digits and dashes,
// unlike any of `taken` ("my-theme", then "my-theme-2", ...).
std::string themeIdFor(std::string_view name, std::span<const std::string> taken);

// The theme as a new folder: theme.json, and the files it names (fonts, the banner) copied
// from its folder. Returns it with `folder` set to the new one; nothing on failure, with
// error saying why (a file it names that's missing is left out, with a note, rather than
// failing).
std::optional<Theme> copyThemeFolder(const Theme& theme, const std::filesystem::path& to,
                                     std::vector<std::string>& notes, std::string& error);

struct ThemeEntry {
    std::string id;               // the folder's name; empty for the built-in theme
    std::string name;             // from theme.json, or the id
    std::string author;
    std::filesystem::path folder; // empty for the built-in theme
    bool userTheme = false;       // in the user's themes/, not flipSID's
    bool operator==(const ThemeEntry&) const = default;
};

// The built-in theme first, then the theme folders in `roots`, by name. A later root's
// folder replaces an earlier one's of the same id, so a user's copy wins over flipSID's.
// Folders without a readable theme.json are left out, with a note.
std::vector<ThemeEntry> findThemes(std::span<const std::filesystem::path> roots,
                                   std::size_t userRoot, std::vector<std::string>& notes);

// The theme for `id` among `entries`: the built-in theme for "" or an id that's gone.
Theme loadTheme(std::span<const ThemeEntry> entries, std::string_view id,
                std::vector<std::string>& notes);

} // namespace flipsid::ui
