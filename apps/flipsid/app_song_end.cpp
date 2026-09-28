// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of song lengths and ends (app.h, DESIGN §4.3): HVSC's Songlengths.md5,
// read on a thread of its own and handed to the player as its length lookup, and the
// song-end settings for the player.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/log/log.h>

#include <exception>
#include <optional>
#include <string_view>

namespace flipsid {

std::filesystem::path App::songLengthsFile() const
{
    try {
        // A standalone Songlengths.md5 wins over the HVSC folder's own (Settings).
        if (!settings_.songlengthsPath.empty()) {
            return fileio::pathFromUtf8(settings_.songlengthsPath);
        }
        if (!settings_.hvscPath.empty()) {
            return library::songLengthsPath(fileio::pathFromUtf8(settings_.hvscPath));
        }
    } catch (const std::exception& e) {
        logWarn("song lengths: a path in the settings isn't usable: %s", e.what());
    }
    return {};
}

void App::loadSongLengths()
{
    const std::filesystem::path file = songLengthsFile();
    if (file == songLengthsFile_ && (songLengthsLoader_ || songLengths_)) {
        return; // loaded, or on its way
    }
    // Waits for a load of the old file to finish: a few tens of milliseconds at most.
    songLengthsLoader_.reset();
    songLengthsFile_ = file;
    songLengths_.reset();
    installSongLengths();
    if (file.empty()) {
        logInfo("song lengths: none set; every tune gets the default length");
        return;
    }
    songLengthsLoader_ = std::make_unique<library::SongLengthsLoader>(file, [this] { wake(); });
}

void App::pollSongLengths()
{
    if (!songLengthsLoader_ || !songLengthsLoader_->ready()) {
        return;
    }
    library::SongLengthsLoad load = songLengthsLoader_->take();
    songLengthsLoader_.reset();
    const std::string file = fileio::utf8FromPath(songLengthsFile_);
    if (!load.database) {
        // The Settings window says what's wrong with the path; tunes get the default.
        logWarn("song lengths: can't read %s: %s", file.c_str(), load.error.c_str());
        return;
    }
    logInfo("song lengths: %zu tunes from %s in %.0f ms (%zu unreadable lengths, %zu bad lines)",
            load.stats.entries, file.c_str(), load.seconds * 1000.0, load.stats.badLengths,
            load.stats.badLines);
    songLengths_ = std::move(load.database);
    installSongLengths();
}

void App::installSongLengths()
{
    if (!player_) {
        return; // applyPlayerSettings() installs it
    }
    if (!songLengths_) {
        player_->setSongLengthLookup({});
        return;
    }
    // The database is immutable, and the lambda keeps it alive: safe on the player's worker.
    player_->setSongLengthLookup(
        [database = songLengths_](std::string_view md5, std::uint32_t subtune) -> std::optional<std::uint32_t> {
            const std::optional<library::Md5> key = library::Md5::fromHex(md5);
            return key ? database->lengthMs(*key, subtune) : std::nullopt;
        });
}

SongEndOptions App::songEndOptions() const
{
    SongEndOptions options;
    options.defaultLengthMs = settings_.defaultSongLengthMs;
    options.silenceSeconds = settings_.silenceSeconds;
    options.fadeOutMs = settings_.fadeOutMs;
    options.playForever = settings_.playForever;
    return options;
}

void App::applySongEnd()
{
    const SongEndOptions options = songEndOptions();
    beforePlayer_.songEnd = options;
    if (player_ && player_->snapshot().songEnd != options) {
        player_->setSongEnd(options);
    }
}

} // namespace flipsid
