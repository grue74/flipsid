// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of the library (app.h): the LibraryService fed from the settings' paths,
// the browser's filter on a thread of its own, what the Browser, Search and Tune Info
// panels ask for, and how long searches take to show. Everything here runs on the UI
// thread and returns at once; the service and the filter wake the loop when they have
// something new.

#include "app.h"
#include "reveal.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>

#include <chrono>
#include <exception>
#include <string>
#include <utility>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// How often the browser's progress line is redrawn while the library is busy: the
// service's scan progress is a set of counters that nothing announces.
constexpr auto libraryPollInterval = std::chrono::milliseconds(250);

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

} // namespace

void App::startLibrary(const std::string& prefDir)
{
    if (!prefDir.empty()) {
        libraryCache_ = pathOf(prefDir) / "cache" / "library.index";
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
    sources.cacheFile = libraryCache_;
    // The same sources again do nothing (a Settings edit of another field).
    library_->setSources(std::move(sources));
}

void App::updateLibrary()
{
    if (!library_) {
        return;
    }
    libraryStatus_ = library_->status();
    const auto now = Clock::now();
    if (libraryStatus_.activity == library::LibraryActivity::Idle) {
        libraryPollAt_.reset();
    } else if (!libraryPollAt_ || now >= *libraryPollAt_) {
        // One poll outstanding at a time, however often the loop comes by.
        libraryPollAt_ = now + libraryPollInterval;
        scheduler_.requestFrameAt(*libraryPollAt_);
    }
    if (libraryStatus_.generation != libraryGeneration_) {
        libraryGeneration_ = libraryStatus_.generation;
        scheduler_.requestFrame();
        takeSongLengths(library_->index().get());
        // A new index (a rescan, other settings): the browser's filter again, on it.
        if (!browserFilterText_.empty()) {
            filteredIndex_ = library_->index();
            browserFilter_->submit(filteredIndex_, browserFilterText_);
        }
    }
}

ui::LibraryView App::libraryView()
{
    ui::LibraryView view;
    view.configured = !settings_.hvscPath.empty() || !settings_.songlengthsPath.empty() ||
                      !settings_.stilPath.empty();
    view.defaultSongLengthMs = settings_.defaultSongLengthMs;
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
    }
    if (c.reveal) {
        std::string error;
        if (!revealInFileManager(pathOf(*c.reveal), error)) {
            logError("couldn't show %s in the file manager: %s", c.reveal->c_str(), error.c_str());
            notice_ = "Couldn't open the file manager: " + error;
            scheduler_.requestFrame();
        }
    }
}

} // namespace flipsid
