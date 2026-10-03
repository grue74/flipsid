// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of song lengths and ends (app.h, DESIGN §4.3): HVSC's Songlengths.md5,
// as the library loaded it for its index, handed to the player as its length lookup, and
// the song-end settings for the player.

#include "app.h"

#include <flipsid/library/md5.h>
#include <flipsid/log/log.h>

#include <optional>
#include <string_view>

namespace flipsid {

void App::takeSongLengths(const library::LibraryIndex* index)
{
    // The library reads Songlengths.md5 once for both: its index (the Browser's lengths,
    // Search's length filter) and the player. A new index built from the same file keeps
    // the same database, which the player then keeps too.
    std::shared_ptr<const library::SongLengths> database =
        index != nullptr ? index->sources().songLengths : nullptr;
    if (database == songLengths_) {
        return;
    }
    songLengths_ = std::move(database);
    if (songLengths_) {
        logInfo("song lengths: %zu tunes, from the library", songLengths_->size());
    } else {
        logInfo("song lengths: none; every tune gets the default length");
    }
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
    options.advanceSubtunes = advanceSubtunes_;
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
