// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The theme editor (DESIGN §5.8, #273): a floating window that edits the current theme
// while the UI shows each change at once. Easy mode has the base colours that everything
// else is derived from; Advanced lists every colour token by area, derived or set, with
// "Use default" to go back to the derived one; Fonts, Banner and Metrics edit the rest.
// The app applies what it asks for (ThemeEditorCommands) between frames.

#pragma once

#include <flipsid/ui/theme.h>
#include <flipsid/ui/theme_file.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::ui {

struct ThemeEditorCommands {
    std::optional<Theme> preview; // the edited theme, to show at once (not saved)
    bool fontsChanged = false;    // and its fonts' files changed: load them again
    bool save = false;            // write the edited theme to its folder
    // As a new theme in the user's themes folder, called `name`: the edited one
    // (Duplicate, or Save for one of flipSID's), or the built-in one (New).
    struct SaveAs {
        std::string name;
        bool fresh = false;
    };
    std::optional<SaveAs> saveAs;
    bool revert = false;     // back to the theme as saved
    bool openFolder = false; // the theme's folder in the file manager
};

class ThemeEditor {
public:
    // Opens it on `saved`, the theme in use, as `entry` lists it. Only a theme in the
    // user's themes folder is saved in place; one of flipSID's is saved as a copy.
    void open(const Theme& saved, const ThemeEntry& entry);
    bool isOpen() const { return open_; }
    // Edits not saved yet.
    bool dirty() const { return dirty_; }
    const Theme& edited() const { return edited_; }
    const Theme& saved() const { return saved_; }
    bool editableInPlace() const { return entry_.userTheme; }

    enum class Section : std::uint8_t { Easy, Advanced, Fonts, Banner, Metrics };
    // Brings a section's tab to the front in the next draw (debug actions, tests).
    void showSection(Section section) { showSection_ = section; }

    // After a save, a revert or a switch: what's saved now, with nothing to save.
    void setSaved(const Theme& saved, const ThemeEntry& entry);

    ThemeEditorCommands draw();

    // The edits the window's controls make (and the tests).
    void setName(std::string name);
    void setAuthor(std::string author);
    void setBase(BaseColor color, ImVec4 value);
    void setToken(int token, std::optional<ImVec4> value); // nullopt: derived again
    void setFont(FontRole role, FontSpec font);
    void setBanner(std::string file);
    void setBannerEdgeToEdge(bool on);
    void setMetric(int metric, ImVec2 value);

private:
    void markEdited(bool fonts = false);
    void scanFolder();
    void drawHeader(ThemeEditorCommands& commands);
    void drawEasy();
    void drawAdvanced();
    void drawFonts();
    void drawBanner();
    void drawMetrics();
    void drawPopups(ThemeEditorCommands& commands);

    bool open_ = false;
    bool dirty_ = false;
    bool changed_ = false;     // since the last draw: preview it
    bool fontsChanged_ = false;
    Theme saved_;
    Theme edited_;
    ThemeEntry entry_;
    std::vector<std::string> fontFiles_;  // TTF and OTF files in the theme's folder
    std::vector<std::string> imageFiles_; // PNG and BMP files
    std::array<char, 64> filter_{};       // Advanced's token filter
    std::array<char, 128> nameText_{};    // the name prompt's
    bool askName_ = false;
    bool askNameFresh_ = false;
    bool askClose_ = false;
    std::optional<Section> showSection_;
};

inline constexpr const char* themeEditorName = "Theme Editor";

} // namespace flipsid::ui
