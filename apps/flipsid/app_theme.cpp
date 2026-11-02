// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Themes (DESIGN §5.8, #217): finding the theme folders, switching between them (fonts and
// style, between frames), and whether a theme's banner replaces flipSID's own.

#include "app.h"
#include "reveal.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/theme.h>

#include <SDL3/SDL.h>

#include <system_error>

namespace flipsid {

using fileio::pathFromUtf8;
using fileio::utf8FromPath;

std::vector<std::filesystem::path> App::bundledThemeRoots()
{
    std::vector<std::filesystem::path> roots;
    // As the ROMs: macOS, the bundle's Contents/Resources/; Windows and a build tree, the
    // executable's folder; a Linux installation, <prefix>/share/flipsid/.
    if (const char* base = SDL_GetBasePath()) {
        const std::filesystem::path folder = pathFromUtf8(base);
        roots.push_back(folder / "themes");
        roots.push_back(folder / ".." / "share" / "flipsid" / "themes");
    }
    return roots;
}

std::vector<std::filesystem::path> App::themeRoots() const
{
    std::vector<std::filesystem::path> roots = bundledThemeRoots();
    if (!prefDir_.empty()) {
        roots.push_back(pathFromUtf8(prefDir_) / "themes");
    }
    return roots;
}

void App::refreshThemes()
{
    const std::vector<std::filesystem::path> roots = themeRoots();
    std::vector<std::string> notes;
    const std::size_t userRoot = prefDir_.empty() ? roots.size() : roots.size() - 1;
    std::vector<ui::ThemeEntry> found = ui::findThemes(roots, userRoot, notes);
    for (const std::string& note : notes) {
        logWarn("theme: %s", note.c_str());
    }
    if (found != themes_) {
        logInfo("themes: %zu found", found.size() - 1);
    }
    themes_ = std::move(found);
    mainWindow_.setThemes(themes_, settings_.theme);
}

void App::switchTheme(const std::string& id, bool ask)
{
    std::vector<std::string> notes;
    const ui::Theme theme = ui::loadTheme(themes_, id, notes);
    if (!ui::loadFonts(*ImGui::GetIO().Fonts, theme, &notes)) {
        logWarn("theme: a font failed to load");
    }
    ui::applyTheme(theme, contentScale_);
    for (const std::string& note : notes) {
        logWarn("theme: %s", note.c_str());
    }
    // A theme that's gone is the built-in one now; the setting keeps its name, so the
    // theme comes back when its folder does.
    const std::string inUse = theme.folder.empty() ? std::string() : id;
    logInfo("theme: %s%s", theme.name.c_str(), inUse.empty() ? " (built in)" : "");
    if (settings_.theme != id) {
        settings_.theme = id;
        settingsChanged();
    }
    mainWindow_.setThemes(themes_, inUse);
    if (themeEditor_.isOpen()) {
        themeEditor_.setSaved(theme, currentThemeEntry());
    }

    // Its banner: the user's own always wins, and then it's Always, Never, or asked.
    themeBannerPath_ = theme.banner.empty() ? std::string()
                                            : utf8FromPath(theme.folder / pathFromUtf8(theme.banner));
    themeBannerEdgeToEdge_ = theme.bannerEdgeToEdge;
    useThemeBanner_ = false;
    if (!themeBannerPath_.empty() && settings_.bannerPath.empty()) {
        switch (settings_.themeBanner) {
        case ThemeBanner::Always:
            useThemeBanner_ = true;
            break;
        case ThemeBanner::Never:
            break;
        case ThemeBanner::Ask:
            useThemeBanner_ = settings_.themeBannerAccepted == id;
            if (!useThemeBanner_ && ask) {
                mainWindow_.askThemeBanner(theme.name);
            }
            break;
        }
    }
    loadBanner();
    scheduler_.requestFrame();
}

void App::applyThemeCommands(const ui::Commands& c)
{
    if (c.listThemes) {
        refreshThemes();
    }
    if (c.theme) {
        switchTheme(*c.theme, true);
    }
    if (c.useThemeBanner) {
        if (c.themeBannerRemember) {
            settings_.themeBanner = *c.useThemeBanner ? ThemeBanner::Always : ThemeBanner::Never;
            logInfo("settings: theme banners %s", *c.useThemeBanner ? "always" : "never");
        }
        settings_.themeBannerAccepted = *c.useThemeBanner ? settings_.theme : std::string();
        settingsChanged();
        useThemeBanner_ = *c.useThemeBanner && !themeBannerPath_.empty();
        loadBanner();
    }
    if (c.editTheme) {
        themeEditor_.open(ui::currentTheme(), currentThemeEntry());
        scheduler_.requestFrame();
    }
    if (c.openThemesFolder && !prefDir_.empty()) {
        const std::filesystem::path folder = pathFromUtf8(prefDir_) / "themes";
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        std::string error;
        if (ec) {
            logError("couldn't make %s: %s", utf8FromPath(folder).c_str(), ec.message().c_str());
        } else if (!revealInFileManager(folder, error)) {
            logError("couldn't show %s in the file manager: %s", utf8FromPath(folder).c_str(),
                     error.c_str());
        }
    }
}

ui::ThemeEntry App::currentThemeEntry() const
{
    for (const ui::ThemeEntry& entry : themes_) {
        if (entry.id == settings_.theme) {
            return entry;
        }
    }
    return themes_.empty() ? ui::ThemeEntry{} : themes_.front();
}

void App::applyThemeEdits(const ui::ThemeEditorCommands& e)
{
    mainWindow_.setThemesLocked(themeEditor_.dirty());
    if (e.preview) {
        std::vector<std::string> notes;
        if (e.fontsChanged) {
            ui::loadFonts(*ImGui::GetIO().Fonts, *e.preview, &notes);
        }
        ui::applyTheme(*e.preview, contentScale_);
        for (const std::string& note : notes) {
            logWarn("theme: %s", note.c_str());
        }
        scheduler_.requestFrame();
    }
    if (e.revert) {
        const ui::Theme saved = themeEditor_.saved();
        ui::loadFonts(*ImGui::GetIO().Fonts, saved);
        ui::applyTheme(saved, contentScale_);
        themeEditor_.setSaved(saved, currentThemeEntry());
        scheduler_.requestFrame();
    }
    if (e.save) {
        const ui::Theme& theme = themeEditor_.edited();
        std::string error;
        if (theme.folder.empty() || !ui::saveThemeFolder(theme, theme.folder, error)) {
            logError("theme: couldn't save %s: %s", theme.name.c_str(),
                     theme.folder.empty() ? "it has no folder" : error.c_str());
        } else {
            logInfo("theme: saved %s", utf8FromPath(theme.folder / "theme.json").c_str());
            refreshThemes();
            switchTheme(settings_.theme, false);
        }
    }
    if (e.saveAs) {
        if (prefDir_.empty()) {
            logError("theme: no settings folder to save %s in", e.saveAs->name.c_str());
        } else {
            std::vector<std::string> taken;
            for (const ui::ThemeEntry& entry : themes_) {
                taken.push_back(entry.id);
            }
            const std::string id = ui::themeIdFor(e.saveAs->name, taken);
            ui::Theme theme = e.saveAs->fresh ? ui::builtinTheme() : themeEditor_.edited();
            theme.name = e.saveAs->name;
            std::vector<std::string> notes;
            std::string error;
            const std::filesystem::path folder = pathFromUtf8(prefDir_) / "themes" / pathFromUtf8(id);
            if (ui::copyThemeFolder(theme, folder, notes, error)) {
                logInfo("theme: saved %s as %s", theme.name.c_str(), utf8FromPath(folder).c_str());
                refreshThemes();
                switchTheme(id, false);
            } else {
                logError("theme: couldn't save %s: %s", theme.name.c_str(), error.c_str());
            }
            for (const std::string& note : notes) {
                logWarn("theme: %s", note.c_str());
            }
        }
    }
    if (e.openFolder) {
        const ui::Theme& theme = themeEditor_.edited();
        std::filesystem::path folder = theme.folder;
        if (folder.empty() && !prefDir_.empty()) {
            folder = pathFromUtf8(prefDir_) / "themes";
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
        }
        std::string error;
        if (!folder.empty() && !revealInFileManager(folder, error)) {
            logError("couldn't show %s in the file manager: %s", utf8FromPath(folder).c_str(),
                     error.c_str());
        }
    }
    mainWindow_.setThemesLocked(themeEditor_.dirty());
}

} // namespace flipsid
