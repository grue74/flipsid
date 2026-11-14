// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of the library (app.h): the LibraryService fed from the settings' paths,
// the browser's filter on a thread of its own, what the Browser, Search and Tune Info
// panels ask for, and how long searches take to show. Everything here runs on the UI
// thread and returns at once; the service and the filter wake the loop when they have
// something new.

#include "app.h"
#include "reveal.h"
#include "trash.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>

#include <SDL3/SDL_stdinc.h>

#include <chrono>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// Release builds log a search only when it took this long from the keystroke to the
// screen; debug builds log them all.
constexpr double slowSearchSeconds = 0.1;
#ifdef NDEBUG
constexpr bool logEverySearch = false;
#else
constexpr bool logEverySearch = true;
#endif

std::filesystem::path pathOf(const std::string& utf8)
{
    try {
        return fileio::pathFromUtf8(utf8);
    } catch (const std::exception&) {
        return {};
    }
}

std::filesystem::path pathFromEnvironment(const char* name)
{
    const char* value = SDL_getenv(name); // UTF-8, on Windows too
    return value != nullptr && *value != '\0' ? pathOf(value) : std::filesystem::path();
}

// Where the index cache goes: the per-user cache folder, which Windows' roaming profiles
// don't copy to a server at every logon and logoff, and backups may leave out, since the
// cache is rebuilt whenever it's missing. SDL has no call for it. Empty: none found.
std::filesystem::path userCacheDir()
{
    namespace fs = std::filesystem;
#if defined(_WIN32)
    const fs::path local = pathFromEnvironment("LOCALAPPDATA");
    return local.empty() ? fs::path() : local / "flipSID";
#elif defined(__APPLE__)
    const fs::path home = pathFromEnvironment("HOME");
    return home.empty() ? fs::path() : home / "Library" / "Caches" / "flipSID";
#else
    if (const fs::path xdg = pathFromEnvironment("XDG_CACHE_HOME"); xdg.is_absolute()) {
        return xdg / "flipSID";
    }
    const fs::path home = pathFromEnvironment("HOME");
    return home.empty() ? fs::path() : home / ".cache" / "flipSID";
#endif
}

} // namespace

void App::startLibrary(const std::string& prefDir)
{
    namespace fs = std::filesystem;
    const fs::path oldCache =
        prefDir.empty() ? fs::path() : pathOf(prefDir) / "cache" / "library.index";
    fs::path cacheDir = userCacheDir();
#ifndef NDEBUG
    // FLIPSID_PREF_DIR (prefDir()) keeps a test run's cache apart too.
    if (const char* dir = SDL_getenv("FLIPSID_PREF_DIR"); dir != nullptr && *dir != '\0') {
        cacheDir.clear();
    }
#endif
    if (cacheDir.empty()) {
        libraryCache_ = oldCache;
    } else {
        libraryCache_ = cacheDir / "library.index";
        // Earlier builds kept it with the settings: move it over once, so the next start
        // doesn't read the whole collection again.
        std::error_code ec;
        if (!oldCache.empty() && fs::is_regular_file(oldCache, ec)) {
            if (!fs::exists(libraryCache_, ec)) {
                fs::create_directories(cacheDir, ec);
                fs::rename(oldCache, libraryCache_, ec);
                if (!ec) {
                    logInfo("library: moved the index cache to %s",
                            fileio::utf8FromPath(libraryCache_).c_str());
                }
            }
            fs::remove(oldCache, ec);
            fs::remove(oldCache.parent_path(), ec); // only when empty
        }
    }
    // onChange runs on the service's threads; wake() is safe from any thread but the
    // audio ones.
    library_ = std::make_unique<library::LibraryService>([this] { wake(); });
    browserFilter_ = std::make_unique<library::TreeFilterWorker>([this] { wake(); });
    applyLibrarySources();
}

void App::applyLibrarySources()
{
    if (!library_) {
        return;
    }
    library::LibrarySources sources;
    sources.hvscRoot = pathOf(settings_.hvscPath);
    sources.songLengths = pathOf(settings_.songlengthsPath);
    sources.stil = pathOf(settings_.stilPath);
    // A BUGlist.txt beside a Songlengths.md5 of its own is HVSC's documents downloaded
    // alone (app_hvsc.cpp): there is no setting for it, the folder's layout says enough.
    if (!sources.songLengths.empty()) {
        std::error_code ec;
        const std::filesystem::path bugList = sources.songLengths.parent_path() / "BUGlist.txt";
        if (std::filesystem::is_regular_file(bugList, ec)) {
            sources.bugList = bugList;
        }
    }
    sources.cacheFile = libraryCache_;
    // The same sources again do nothing (a Settings edit of another field).
    library_->setSources(std::move(sources));
}

void App::updateLibrary()
{
    if (!library_) {
        return;
    }
    // The frames that show its scan's progress come from scheduleProgressFrames().
    libraryStatus_ = library_->status();
    if (libraryStatus_.generation != libraryGeneration_) {
        libraryGeneration_ = libraryStatus_.generation;
        scheduler_.requestFrame();
        takeSongLengths(library_->index().get());
        expandWholeEntries();
        // A new index (a rescan, other settings): the browser's filter again, on it.
        if (!browserFilterText_.empty()) {
            filteredIndex_ = library_->index();
            browserFilter_->submit(filteredIndex_, browserFilterText_);
        }
    }
    reconcileTuneMarkers();
}

ui::LibraryView App::libraryView()
{
    ui::LibraryView view;
    view.configured = !settings_.hvscPath.empty() || !settings_.songlengthsPath.empty() ||
                      !settings_.stilPath.empty();
    view.hvscFolderSet = !settings_.hvscPath.empty();
    view.defaultSongLengthMs = settings_.defaultSongLengthMs;
    view.skipShorterMs = settings_.skipShorterSeconds * 1000;
    view.markCovers = settings_.markCovers;
    view.browserFollowsSearch = settings_.browserFollowsSearch;
    view.browserFollowsPlayback = settings_.browserFollowsPlayback;
    view.playlistFollowsPlayback = settings_.playlistFollowsPlayback;
    view.liked = liked_;
    view.playingList = playingList_;
    // Liked Songs first, then the user's by name.
    if (liked_) {
        view.playlists.push_back(ui::PlaylistItem{std::string(ui::likedPlaylistId), likedPlaylist(),
                                                  likedTheirs_ ? ui::PlaylistItem::Outside::Changed
                                                               : ui::PlaylistItem::Outside::None,
                                                  stoppedAt(std::string(ui::likedPlaylistId), *likedPlaylist())});
    }
    std::vector<const PlaylistSlot*> sorted;
    for (const PlaylistSlot& slot : playlists_) {
        sorted.push_back(&slot);
    }
    const auto lower = [](std::string text) {
        std::ranges::transform(text, text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return text;
    };
    std::ranges::stable_sort(sorted, [&](const PlaylistSlot* a, const PlaylistSlot* b) {
        return lower(a->playlist->name) < lower(b->playlist->name);
    });
    for (const PlaylistSlot* slot : sorted) {
        view.playlists.push_back(ui::PlaylistItem{slot->id, slot->playlist,
                                                  slot->gone    ? ui::PlaylistItem::Outside::Removed
                                                  : slot->theirs ? ui::PlaylistItem::Outside::Changed
                                                                 : ui::PlaylistItem::Outside::None,
                                                  stoppedAt(fileIdOf(*slot), *slot->playlist)});
    }
    // Nothing loaded, or stopped (not paused): Play goes on in the tab in front where
    // listening stopped (#371), unless that's the playlist the stopped tune is from.
    const std::string& front = mainWindow_.playlistPanel().activePlaylist();
    const bool idle = !player_ || player_->snapshot().tune == nullptr ||
                      player_->snapshot().state == PlayState::Stopped;
    if (idle && !(playingList_ == ui::PlayList::Playlist && playingPlaylist_ == front)) {
        for (const ui::PlaylistItem& item : view.playlists) {
            if (item.id == front && item.stoppedAt) {
                view.resume = ui::LibraryView::Resume{item.id, *item.stoppedAt};
            }
        }
    }
    view.playingPlaylist = playingPlaylist_;
    view.profiles = profiles_;
    view.tuneOverrides = tuneOverrides_;
    view.namedSids = namedSids(settings_.usbSidDevices, settings_.usbSidSpares);
    view.tuneMarkers = tuneMarkers_;
    view.userLengths = userLengths_;
    view.playingEntry = playingEntry_;
    view.entrySteps = entrySteps_;
    view.playModes = settings_.playModes;
    if (library_) {
        view.index = library_->index();
        view.searchResults = library_->searchResults();
        view.status = &libraryStatus_;
    }
    if (browserFilter_) {
        view.filter = browserFilter_->result();
        view.filterBusy = browserFilter_->busy();
    }
    return view;
}

void App::applyLibraryCommands(const ui::Commands& c)
{
    if (c.redrawIn) {
        // A search held back by the throttle goes out then.
        scheduler_.requestFrameAt(Clock::now() + std::chrono::ceil<Clock::duration>(
                                                     std::chrono::duration<double>(*c.redrawIn)));
    }
    if (c.search && library_) {
        library_->search(*c.search);
    }
    if (c.searchShown) {
        const ui::SearchCommands::Shown& shown = *c.searchShown;
        if (logEverySearch || shown.latencySeconds >= slowSearchSeconds) {
            logInfo("search: \"%s\" found %zu tunes; the search took %.1f ms, the change to "
                    "the screen %.0f ms",
                    shown.text.c_str(), shown.tunes, shown.querySeconds * 1000.0,
                    shown.latencySeconds * 1000.0);
        }
    }
    if (c.browserFilter && library_) {
        browserFilterText_ = *c.browserFilter;
        if (browserFilterText_.empty()) {
            browserFilter_->clear();
            filteredIndex_.reset();
        } else {
            filteredIndex_ = library_->index();
            browserFilter_->submit(filteredIndex_, browserFilterText_);
        }
        scheduler_.requestFrame();
    }
    if ((c.refreshLibrary || c.rereadLibrary) && library_) {
        logInfo("library: %s", c.rereadLibrary ? "reading every tune again"
                                               : "looking for changes (Refresh)");
        library_->refresh(c.rereadLibrary);
        scheduler_.requestFrame();
    }
    if (c.playFile) {
        openFile(c.playFile->path, "library", static_cast<int>(c.playFile->subtune), false);
        playingList_ = c.playFile->list; // after openFile(), which says the library
    }
    if (c.like) {
        applyLike(*c.like);
    }
    if (!c.likes.empty()) {
        applyLikes(c.likes);
    }
    applyPlaylistCommands(c);
    if (c.setTuneMarker) {
        setTuneMarkers(*c.setTuneMarker);
    }
    if (c.reveal) {
        std::string error;
        if (!revealInFileManager(pathOf(*c.reveal), error)) {
            logError("couldn't show %s in the file manager: %s", c.reveal->c_str(), error.c_str());
            notice_ = "Couldn't open the file manager: " + error;
            scheduler_.requestFrame();
        }
    }
    if (!c.trashFiles.empty()) {
        // A tune that plays goes on: it's in memory. The index forgets the files, and
        // playlist entries find another copy by MD5, or show as gone.
        std::size_t moved = 0;
        std::string firstError;
        std::vector<std::filesystem::path> trashed;
        for (const std::string& file : c.trashFiles) {
            std::string error;
            if (moveToTrash(pathOf(file), error)) {
                logInfo("library: moved %s to the trash", file.c_str());
                trashed.push_back(pathOf(file));
                ++moved;
            } else {
                logError("couldn't move %s to the trash: %s", file.c_str(), error.c_str());
                if (firstError.empty()) {
                    firstError = fileio::utf8FromPath(pathOf(file).filename()) + ": " + error;
                }
            }
        }
        if (!firstError.empty()) {
            const std::size_t failed = c.trashFiles.size() - moved;
            notice_ = failed == 1 ? "Couldn't delete " + firstError
                                  : "Couldn't delete " + std::to_string(failed) + " files, e.g. " + firstError;
        }
        if (library_) {
            library_->forget(std::move(trashed)); // just those: no check of the whole collection
        }
        scheduler_.requestFrame();
    }
}

} // namespace flipsid
