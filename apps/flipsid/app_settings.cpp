// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of the settings (app.h): loading them at startup, applying them to the
// window, the player and the panels, noticing changes, saving them, and the Settings
// window's pickers.

#include "app.h"
#include "file_dialogs.h"

#include <flipsid/common/file_io.h>
#include <flipsid/default_banner.h>
#include <flipsid/log/log.h>
#include <flipsid/ui/fonts.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// Saved this long after the last change, so a volume drag or a string of engine tweaks is
// one write, not dozens.
constexpr auto settingsSaveDelay = std::chrono::seconds(1);

// Beside Windows' Default apps page, which says nothing of what to do there.
constexpr const char* defaultAppsHint = "In Default apps, click each one not set to flipSID and choose flipSID.";

bool exists(const std::filesystem::path& path, bool directory)
{
    std::error_code ec;
    return directory ? std::filesystem::is_directory(path, ec)
                     : std::filesystem::is_regular_file(path, ec);
}

std::filesystem::path pathOf(const std::string& utf8)
{
    try {
        return fileio::pathFromUtf8(utf8);
    } catch (const std::exception&) {
        return {};
    }
}

ui::PathStatus fileStatus(const std::string& path)
{
    if (path.empty()) {
        return {};
    }
    if (!exists(pathOf(path), false)) {
        return {"Not found", true};
    }
    return {};
}

// Where a picker starts: where the current choice is. A folder goes to SDL as it is, which
// takes it for a file: the picker opens in its parent, where it can be picked again
// (dialogFolder() would open it instead).
std::string startFolder(const std::string& current, bool isFolder)
{
    if (current.empty()) {
        return {};
    }
    const std::filesystem::path path = pathOf(current);
    return fileio::utf8FromPath(isFolder ? path : path.parent_path());
}

} // namespace

void App::copyBundledBanners(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return;
    }
    // A new release's banner reaches settings that are there already; one the user deleted
    // comes back too, which is the price of that.
    const std::filesystem::path folder = pathOf(prefDir) / "banners";
    const auto write = [&folder](const char* name, std::string_view data) {
        const std::filesystem::path file = folder / name;
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        std::string failure;
        if (!fileio::writeFileAtomically(file, data, failure)) {
            logWarn("banners: couldn't write %s: %s", fileio::utf8FromPath(file).c_str(), failure.c_str());
        } else {
            logInfo("banners: %s written", fileio::utf8FromPath(file).c_str());
        }
    };
    const auto missing = [&folder](const char* name) {
        std::error_code error;
        return !std::filesystem::exists(folder / name, error) && !error;
    };
    if (missing("flipSID.png")) {
        write("flipSID.png", std::string_view(reinterpret_cast<const char*>(embedded::defaultBanner.data()),
                                              embedded::defaultBanner.size()));
    }
    // A theme's logo ships in its folder beside the app, not in the binary; a distributor
    // who left the theme out leaves its logo out too.
    const std::pair<const char*, const char*> themeBanners[] = {
        {"Alumni.png", "alumni/alumni-logo.png"},
    };
    for (const auto& [name, source] : themeBanners) {
        if (!missing(name)) {
            continue;
        }
        for (const std::filesystem::path& root : bundledThemeRoots()) {
            std::string data;
            std::string failure;
            if (fileio::readWholeFile(root / pathOf(source), data, failure)) {
                write(name, data);
                break;
            }
        }
    }
}

void App::loadSettings(const std::string& prefDir)
{
    if (prefDir.empty()) {
        logWarn("settings: no settings directory, so nothing is saved");
    } else {
        settingsStore_ = std::make_unique<SettingsStore>(pathOf(prefDir) / "settings.json");
        SettingsStore::Status status{};
        SettingsRead read = settingsStore_->load(&status);
        settingsLoaded_ = status;
        const std::string file = fileio::utf8FromPath(settingsStore_->path());
        switch (status) {
        case SettingsStore::Status::Loaded:
            logInfo("settings: loaded %s", file.c_str());
            break;
        case SettingsStore::Status::Missing:
            logInfo("settings: none yet (%s), using the defaults", file.c_str());
            break;
        case SettingsStore::Status::Corrupt:
            logWarn("settings: %s isn't a settings file; using the defaults", file.c_str());
            break;
        case SettingsStore::Status::Unreadable:
            logWarn("settings: %s can't be read; using the defaults", file.c_str());
            break;
        }
        for (const std::string& note : read.notes) {
            logWarn("settings: %s", note.c_str());
        }
        settings_ = std::move(read.settings);
        settingsHadClock_ = read.hasClock;
        settingsHadStereo_ = read.hasStereo;
    }
    // After the settings: a converted profiles.json may move its clock and stereo there.
    loadProfiles(prefDir);
    loadTuneOverrides(prefDir);
    loadTuneMarkers(prefDir);
    loadUserLengths(prefDir);
    loadLiked(prefDir);
    loadPlaylists(prefDir);
    copyBundledBanners(prefDir);

    lastDirectory_ = settings_.lastDirectory;
    bundledRoms_ = bundledRomDirectory();
    logInfo("C64 ROMs of flipSID's own: %s", bundledRoms_.empty() ? "not there (left out)" : bundledRoms_.c_str());
    mainWindow_.setPanelVisibility(settings_.panels);
    mainWindow_.setTuneInfoFollowsPlayback(settings_.tuneInfoFollowsPlayback);
    mainWindow_.searchPanel().setDuplicates(settings_.searchDuplicates);
    for (const auto& [name, open] : mainWindow_.panelVisibility()) {
        settings_.panels[name] = open;
    }
    // What the file had; the additions just made (the panels it didn't list) are no reason
    // to write it.
    savedSettings_ = settings_;
    // The paths are checked when the Settings window opens, not here: a folder on a
    // network drive that's gone can take seconds to answer, and startup shouldn't wait.

    beforePlayer_.requestedEngine =
        engineSettings(profiles_->defaultFor(ChipModel::Auto), settings_.clock, settings_.stereo,
                       settings_.dualSid);
    advanceSubtunes_ = settings_.playModes.allSubtunes;
    beforePlayer_.volume = settings_.volume;
    beforePlayer_.muted = settings_.muted;
    beforePlayer_.songEnd = songEndOptions();
    loadHvsc(prefDir);
}

void App::savedWindowSize(int& width, int& height, SDL_DisplayID display) const
{
    const WindowPlacement& saved = settings_.window;
    if (saved.width <= 0 || saved.height <= 0) {
        return;
    }
    width = saved.width;
    height = saved.height;
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(display, &usable)) {
        width = std::min(width, usable.w);
        height = std::min(height, usable.h);
    }
}

bool App::savedWindowMaximized() const
{
    return settings_.window.maximized;
}

void App::restoreWindowPosition()
{
    const WindowPlacement& saved = settings_.window;
    if (!saved.hasPosition || window_ == nullptr) {
        return;
    }
    // Only where it can still be grabbed: its top edge on a display that's connected now.
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    bool visible = false;
    for (int i = 0; displays != nullptr && i < count && !visible; ++i) {
        SDL_Rect usable;
        if (SDL_GetDisplayUsableBounds(displays[i], &usable)) {
            const int margin = 40;
            visible = saved.x + margin < usable.x + usable.w && saved.x + saved.width - margin > usable.x &&
                      saved.y >= usable.y && saved.y + margin < usable.y + usable.h;
        }
    }
    SDL_free(displays);
    if (visible) {
        SDL_SetWindowPosition(window_, saved.x, saved.y);
    } else {
        logInfo("settings: the window's last place (%d, %d) is off every display now; centring it",
                saved.x, saved.y);
    }
}

void App::applyPlayerSettings()
{
    installProfiles();
    player_->setVolume(settings_.volume);
    player_->setMuted(settings_.muted);
    player_->setDualSidSeparation(settings_.dualSidSeparation);
    player_->setLocalOutput(settings_.localOutput);
    if (const std::string roms = romDirectoryInUse(); !roms.empty()) {
        player_->setRomDirectory(roms);
    }
    player_->setSongEnd(songEndOptions());
    installSongLengths();
}

void App::settingsChanged()
{
    if (settingsStore_ || profileStore_ || tuneOverridesStore_ || tuneMarkersStore_ || likedStore_ ||
        !playlistsFolder_.empty() ||
        !userLengthsFile_.empty()) {
        settingsSaveAt_ = Clock::now() + settingsSaveDelay;
    }
}

std::optional<Clock::duration> App::untilSettingsSave(Clock::time_point now) const
{
    if (!settingsSaveAt_) {
        return std::nullopt;
    }
    return std::max(*settingsSaveAt_ - now, Clock::duration::zero());
}

void App::registerSidFiles(const char* why)
{
    std::string error;
    settings_.sidFilesRegisteredBy = SDL_GetBasePath() != nullptr ? SDL_GetBasePath() : "";
    settingsChanged();
    if (platform::registerSidFiles(error)) {
        logInfo("SID files: flipSID is offered as an opener (%s)", why);
    } else {
        logWarn("SID files: couldn't register flipSID as an opener: %s", error.c_str());
    }
}

void App::claimSidFiles()
{
    // Chosen in Settings: the question has its answer.
    if (!settings_.sidFilesAsked) {
        settings_.sidFilesAsked = true;
        settingsChanged();
    }
    const platform::FileAssociation result = platform::claimSidFiles();
    pathStatus_.sidFilesFlipsid = result.claimed;
    if (result.claimed) {
        logInfo("SID files: flipSID opens them now (Settings)");
        showTimedNotice("flipSID now opens .sid files.");
    } else if (result.userMustChoose) {
        // Windows keeps the choice to the user: the page where it's made, as Yes does.
        logInfo("SID files: another program has them; opening Default apps (Settings)");
        platform::openDefaultAppsForSid();
        showTimedNotice(defaultAppsHint);
    } else {
        logWarn("SID files: couldn't make flipSID open them: %s", result.error.c_str());
        showTimedNotice("Couldn't make flipSID open .sid files: " + result.error, timedNoticeTime, true);
    }
}

void App::answerSidFiles(bool open)
{
    settings_.sidFilesAsked = true;
    settingsChanged();
    if (!open) {
        logInfo("SID files: the user left the default as it is (asked once)");
        return;
    }
    const platform::FileAssociation result = platform::claimSidFiles();
    if (result.claimed) {
        logInfo("SID files: flipSID opens them now (asked once)");
        showTimedNotice("flipSID now opens .sid files.");
    } else if (result.userMustChoose) {
        // Windows keeps the choice to the user: the page where it's made.
        logInfo("SID files: another program has them; opening Default apps");
        platform::openDefaultAppsForSid();
        showTimedNotice(defaultAppsHint);
    } else {
        logWarn("SID files: couldn't make flipSID open them: %s", result.error.c_str());
        showTimedNotice("Couldn't make flipSID open .sid files: " + result.error, timedNoticeTime, true);
    }
}

void App::saveSettingsIfDue(Clock::time_point now)
{
    if (settingsSaveAt_ && now >= *settingsSaveAt_) {
        saveSettings();
    }
}

void App::saveSettings()
{
    settingsSaveAt_.reset();
    if (scripted_) {
        return; // its choices are for the run only
    }
    saveProfiles();
    saveTuneOverrides();
    saveTuneMarkers();
    saveUserLengths();
    saveLiked();
    savePlaylists();
    if (!settingsStore_ || settings_ == savedSettings_) {
        return;
    }
    const auto start = Clock::now();
    std::string error;
    if (settingsStore_->save(settings_, error)) {
        savedSettings_ = settings_;
        logInfo("settings: saved in %.1f ms",
                std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    } else {
        // Tried again with the next change; the settings stay in use meanwhile.
        logError("settings: couldn't save: %s", error.c_str());
    }
}

void App::noteWindowPlacement()
{
    if (window_ == nullptr || !interactive_) {
        return;
    }
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window_);
    WindowPlacement placement = settings_.window;
    placement.maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    // The size and place to come back to: not a maximized, minimized or full-screen one.
    if ((flags & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN |
                  SDL_WINDOW_HIDDEN)) == 0) {
        SDL_GetWindowSize(window_, &placement.width, &placement.height);
        placement.hasPosition = SDL_GetWindowPosition(window_, &placement.x, &placement.y);
    }
    if (!(placement == settings_.window)) {
        settings_.window = placement;
        settingsChanged();
    }
}

void App::notePanels()
{
    bool changed = false;
    for (const auto& [name, open] : mainWindow_.panelVisibility()) {
        const auto found = settings_.panels.find(name);
        if (found == settings_.panels.end() || found->second != open) {
            settings_.panels[name] = open;
            changed = true;
        }
    }
    if (const bool duplicates = mainWindow_.searchPanel().query().duplicates;
        duplicates != settings_.searchDuplicates) {
        settings_.searchDuplicates = duplicates;
        changed = true;
    }
    if (const bool follow = mainWindow_.tuneInfoFollowsPlayback(); follow != settings_.tuneInfoFollowsPlayback) {
        settings_.tuneInfoFollowsPlayback = follow;
        changed = true;
    }
    // The playlist tabs.
    // By their files' names, which a rename may have changed (#363).
    const auto fileId = [this](const std::string& id) {
        const PlaylistSlot* slot = slotOf(id);
        return slot != nullptr ? fileIdOf(*slot) : id;
    };
    std::vector<std::string> open;
    for (const std::string& id : mainWindow_.playlistPanel().openPlaylists()) {
        open.push_back(fileId(id));
    }
    const std::string active = fileId(mainWindow_.playlistPanel().activePlaylist());
    if (open != settings_.openPlaylists || active != settings_.activePlaylist) {
        settings_.openPlaylists = open;
        settings_.activePlaylist = active;
        changed = true;
    }
    if (changed) {
        settingsChanged();
    }
}

void App::checkSettingsPaths()
{
    ui::SettingsStatus status;
    // A folder of SIDs without HVSC's documents is a choice (DESIGN §8.1, decision 5): a
    // warning, not a problem. The release is for the line that opens the HVSC window.
    SettingsHvscCheck hvsc = settingsHvscCheck(settings_.hvscPath);
    status.hvsc = std::move(hvsc.status);
    status.hvscRelease = std::move(hvsc.release);
    status.songlengths = fileStatus(settings_.songlengthsPath);
    status.stil = fileStatus(settings_.stilPath);
    // A few registry or file reads, only when the window opens or comes back to the front.
    status.sidFilesFlipsid = platform::sidFilesDefault().flipsid;
    pathStatus_ = std::move(status);
}

ui::SettingsStatus App::settingsStatus(const PlayerSnapshot& snapshot) const
{
    ui::SettingsStatus status = pathStatus_;
    status.roms = snapshot.roms.get();
    status.bundledRoms = bundledRoms_;
    status.banner = bannerStatus_;
    return status;
}

void App::applySettingsEdits(const ui::SettingsEdits& edits, const PlayerSnapshot& snapshot)
{
    if (edits.browse) {
        showSettingsPicker(*edits.browse);
    }
    if (edits.openHvsc) {
        openHvscWindow();
    }
    if (edits.restorePlaylists) {
        restoreBundledPlaylistsByHand();
    }
    if (edits.claimSidFiles) {
        claimSidFiles();
    }
    if (edits.openDefaultApps && !platform::openDefaultAppsForSid()) {
        showTimedNotice("Couldn't open Windows Settings; look for Default apps there.", timedNoticeTime, true);
    }
    if (!edits.settings) {
        return;
    }
    const Settings& changed = *edits.settings;
    scheduler_.requestFrame();
    const auto logPath = [](const char* what, const std::string& path) {
        logInfo("settings: %s %s", what, path.empty() ? "cleared" : ("set to " + path).c_str());
    };
    if (changed.hvscPath != settings_.hvscPath) {
        logPath("HVSC folder", changed.hvscPath);
    }
    if (changed.songlengthsPath != settings_.songlengthsPath) {
        logPath("Songlengths.md5", changed.songlengthsPath);
    }
    if (changed.stilPath != settings_.stilPath) {
        logPath("STIL.txt", changed.stilPath);
    }
    const bool romsChanged = changed.romDirectory != settings_.romDirectory;
    if (romsChanged) {
        logPath("ROM folder", changed.romDirectory);
    }
    const bool hvscChanged = changed.hvscPath != settings_.hvscPath;
    settings_.hvscPath = changed.hvscPath;
    if (changed.hvsc.checkReleases != settings_.hvsc.checkReleases) {
        logInfo("settings: new HVSC releases %s", changed.hvsc.checkReleases ? "are checked for, about weekly"
                                                                            : "aren't checked for");
        settings_.hvsc.checkReleases = changed.hvsc.checkReleases;
    }
    settings_.songlengthsPath = changed.songlengthsPath;
    settings_.stilPath = changed.stilPath;
    settings_.romDirectory = changed.romDirectory;
    settings_.defaultSongLengthMs = changed.defaultSongLengthMs;
    settings_.silenceSeconds = changed.silenceSeconds;
    settings_.fadeOutMs = changed.fadeOutMs;
    settings_.changeFadeMs = changed.changeFadeMs;
    settings_.skipShorterSeconds = changed.skipShorterSeconds;
    if (changed.noDuplicates != settings_.noDuplicates) {
        logInfo("settings: playlists %s duplicates", changed.noDuplicates ? "take no" : "take");
    }
    settings_.noDuplicates = changed.noDuplicates;
    if (changed.playlistFollowsPlayback != settings_.playlistFollowsPlayback) {
        logInfo("settings: the playlist %s playback", changed.playlistFollowsPlayback ? "follows" : "doesn't follow");
    }
    settings_.playlistFollowsPlayback = changed.playlistFollowsPlayback;
    if (changed.multipleInstances != settings_.multipleInstances) {
        logInfo("settings: multiple instances %s (from the next launch)", changed.multipleInstances ? "allowed" : "off");
    }
    settings_.multipleInstances = changed.multipleInstances;
    settings_.markCovers = changed.markCovers;
    if (changed.playingFps != settings_.playingFps) {
        logInfo("settings: %u frames a second while playing", changed.playingFps);
    }
    settings_.playingFps = changed.playingFps;
    if (changed.textRendering != settings_.textRendering) {
        settings_.textRendering = changed.textRendering;
        logInfo("settings: %s text", changed.textRendering == TextRendering::Sharp ? "sharp" : "smooth");
        // The hinting is baked into each loaded font: load them again.
        ui::setTextRendering(settings_.textRendering);
        switchTheme(settings_.theme, false);
    }
    if (changed.ultimateConnectTimeoutMs != settings_.ultimateConnectTimeoutMs) {
        logInfo("settings: Ultimate connect timeout %u ms", changed.ultimateConnectTimeoutMs);
        settings_.ultimateConnectTimeoutMs = changed.ultimateConnectTimeoutMs;
        applyUltimateDevices();
    }
    if (changed.ultimateRequestTimeoutMs != settings_.ultimateRequestTimeoutMs) {
        logInfo("settings: Ultimate request timeout %u ms", changed.ultimateRequestTimeoutMs);
        settings_.ultimateRequestTimeoutMs = changed.ultimateRequestTimeoutMs;
        applyUltimateDevices();
    }
    if (changed.bannerPath != settings_.bannerPath || changed.showBanner != settings_.showBanner ||
        changed.bannerEdgeToEdge != settings_.bannerEdgeToEdge) {
        if (changed.bannerPath != settings_.bannerPath) {
            logPath("banner", changed.bannerPath);
        }
        if (changed.showBanner != settings_.showBanner) {
            logInfo("settings: banner %s", changed.showBanner ? "shown" : "hidden");
        }
        settings_.bannerPath = changed.bannerPath;
        settings_.showBanner = changed.showBanner;
        settings_.bannerEdgeToEdge = changed.bannerEdgeToEdge;
        loadBanner();
    }
    settingsChanged();
    checkSettingsPaths();
    applySongEnd();
    applyLibrarySources(); // Songlengths.md5 too: the player gets it with the new index
    if (hvscChanged) {
        probeHvsc(); // which release the new folder is, for the HVSC window and the status bar
    }

    if (romsChanged && player_) {
        player_->setRomDirectory(romDirectoryInUse());
        // A BASIC tune only does something with the ROMs: start it again with them. Other
        // tunes get them from their next session on, without an interruption now.
        if (snapshot.tune && snapshot.tune->basic && snapshot.subtune > 0) {
            ui::Commands restart;
            restart.subtune = snapshot.subtune;
            applyCommands(restart, snapshot);
        }
    }
}

void App::showSettingsPicker(ui::SettingsPath which)
{
    switch (which) {
    case ui::SettingsPath::Hvsc:
        showFileDialog(which, true, nullptr, 0, startFolder(settings_.hvscPath, true));
        break;
    case ui::SettingsPath::Roms:
        showFileDialog(which, true, nullptr, 0, startFolder(settings_.romDirectory, true));
        break;
    case ui::SettingsPath::Songlengths:
    case ui::SettingsPath::Stil: {
        const bool lengths = which == ui::SettingsPath::Songlengths;
        static const SDL_DialogFileFilter md5[] = {{"Song lengths (Songlengths.md5)", "md5"},
                                                   {"All files", "*"}};
        static const SDL_DialogFileFilter txt[] = {{"STIL (STIL.txt)", "txt"}, {"All files", "*"}};
        const std::string& current = lengths ? settings_.songlengthsPath : settings_.stilPath;
        std::string start = startFolder(current, false);
        if (start.empty() && !settings_.hvscPath.empty()) {
            start = settings_.hvscPath;
        }
        showFileDialog(which, false, lengths ? md5 : txt, 2, dialogFolder(start));
        break;
    }
    case ui::SettingsPath::Banner: {
        static const SDL_DialogFileFilter images[] = {{"Images (PNG, BMP)", "png;bmp"},
                                                      {"All files", "*"}};
        // Without an image of the user's, where flipSID's own are (copyBundledBanners()).
        const std::string start = !settings_.bannerPath.empty() || prefDir_.empty()
                                      ? startFolder(settings_.bannerPath, false)
                                      : fileio::utf8FromPath(pathOf(prefDir_) / "banners");
        showFileDialog(which, false, images, 2, dialogFolder(start));
        break;
    }
    }
}

void App::onSettingsPicked(ui::SettingsPath which, const std::string& path)
{
    ui::SettingsEdits edits;
    edits.settings = settings_;
    switch (which) {
    case ui::SettingsPath::Hvsc:
        edits.settings->hvscPath = path;
        break;
    case ui::SettingsPath::Songlengths:
        edits.settings->songlengthsPath = path;
        break;
    case ui::SettingsPath::Stil:
        edits.settings->stilPath = path;
        break;
    case ui::SettingsPath::Roms:
        edits.settings->romDirectory = path;
        break;
    case ui::SettingsPath::Banner:
        edits.settings->bannerPath = path;
        break;
    }
    applySettingsEdits(edits, player_ ? player_->snapshot() : snapshotBeforePlayer());
}

const PlayerSnapshot& App::snapshotBeforePlayer()
{
    // A tune from the command line already shows as loading.
    beforePlayer_.activity = pendingOpen_ ? PlayerActivity::Loading : PlayerActivity::Idle;
    return beforePlayer_;
}

} // namespace flipsid
