// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of song lengths and ends (app.h, DESIGN §4.3): HVSC's Songlengths.md5,
// as the library loaded it for its index, handed to the player as its length lookup, and
// the song-end settings for the player.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/log/log.h>

#include <optional>
#include <tuple>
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
    std::optional<std::uint32_t> entryMs = entryOverrides_ ? entryOverrides_->lengthMs : std::nullopt;
    if (!songLengths_ && !entryMs && userLengths_->tunes().empty()) {
        player_->setSongLengthLookup({});
        return;
    }
    // The database is immutable, and the lambda keeps it alive: safe on the player's worker.
    // The playing playlist entry's own length (#320) goes first, by value.
    player_->setSongLengthLookup(
        [database = songLengths_, user = userLengths_, entryMs, entryMd5 = entryOverrides_ ? entryOverrides_->md5 : std::string(),
         entrySubtune = entryOverrides_ ? entryOverrides_->subtune : 0](
            std::string_view md5, std::uint32_t subtune) -> std::optional<std::uint32_t> {
            if (entryMs && entrySubtune == subtune && entryMd5 == md5) {
                return entryMs;
            }
            const std::optional<library::Md5> key = library::Md5::fromHex(md5);
            if (!key) {
                return std::nullopt;
            }
            // The user's own for the tune everywhere (#143), then HVSC's.
            if (const auto ms = user->lengthMs(*key, subtune)) {
                return ms;
            }
            return database ? database->lengthMs(*key, subtune) : std::nullopt;
        });
}

std::optional<App::EntryOverrides> App::entryOverridesOf(const PlaylistEntry& entry)
{
    // A whole tune has a length per subtune, and no choices of its own.
    if (entry.subtune == 0 || (!entry.lengthMs && entry.chip == 0 && entry.profile.empty())) {
        return std::nullopt;
    }
    EntryOverrides overrides;
    overrides.md5 = entry.md5.hex();
    overrides.subtune = entry.subtune;
    overrides.lengthMs = entry.lengthMs;
    overrides.choice.profileId = entry.profile;
    overrides.choice.chip = entry.chip == 6581   ? ChipModel::Mos6581
                            : entry.chip == 8580 ? ChipModel::Mos8580
                                                 : ChipModel::Auto;
    return overrides;
}

void App::setEntryOverrides(std::optional<EntryOverrides> overrides)
{
    if (overrides == entryOverrides_) {
        return;
    }
    const auto lengthOf = [](const std::optional<EntryOverrides>& o) {
        return o && o->lengthMs ? std::optional(std::tuple(o->md5, o->subtune, *o->lengthMs)) : std::nullopt;
    };
    const auto choiceOf = [](const std::optional<EntryOverrides>& o) {
        return o && o->choice != ProfileChoice{} ? std::optional(std::tuple(o->md5, o->subtune, o->choice))
                                                 : std::nullopt;
    };
    const bool length = lengthOf(overrides) != lengthOf(entryOverrides_);
    const bool choice = choiceOf(overrides) != choiceOf(entryOverrides_);
    entryOverrides_ = std::move(overrides);
    if (length) {
        if (entryOverrides_ && entryOverrides_->lengthMs) {
            logInfo("song lengths: subtune %u plays %u ms, the playlist entry's own",
                    entryOverrides_->subtune, *entryOverrides_->lengthMs);
        }
        installSongLengths();
    }
    if (choice) {
        installProfiles();
    }
}

void App::loadUserLengths(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // nothing is saved
    }
    std::filesystem::path file;
    try {
        file = fileio::pathFromUtf8(prefDir) / "songlengths.user.md5";
    } catch (const std::exception&) {
        return;
    }
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        std::string text;
        std::string error;
        if (!fileio::readWholeFile(file, text, error)) {
            // Not replaced with what little we know: the user's lengths are in it.
            logError("song lengths: %s couldn't be read (%s); the user's lengths aren't saved "
                     "this session",
                     fileio::utf8FromPath(file).c_str(), error.c_str());
            return;
        }
        library::UserSongLengths lengths = library::parseUserSongLengths(text);
        logInfo("song lengths: the user's own for %zu tunes, from %s", lengths.tunes().size(),
                fileio::utf8FromPath(file).c_str());
        savedUserLengths_ = lengths;
        userLengths_ = std::make_shared<const library::UserSongLengths>(std::move(lengths));
    }
    userLengthsFile_ = std::move(file);
}

void App::saveUserLengths()
{
    if (userLengthsFile_.empty() || *userLengths_ == savedUserLengths_) {
        return;
    }
    std::string error;
    if (fileio::writeFileAtomically(
            userLengthsFile_,
            library::serializeUserSongLengths(*userLengths_, songLengths_.get(), settings_.defaultSongLengthMs),
            error)) {
        savedUserLengths_ = *userLengths_;
        logInfo("song lengths: the user's own saved, %zu tunes", userLengths_->tunes().size());
    } else {
        logError("song lengths: couldn't save the user's own: %s", error.c_str());
    }
}

std::uint16_t App::headerChipOf(const library::Md5& md5) const
{
    if (const auto index = library_ ? library_->index() : nullptr) {
        for (const std::uint32_t tune : index->findMd5(md5)) {
            return headerChip(index->tune(tune));
        }
    }
    return 0;
}

std::optional<std::uint32_t> App::lengthEverywhere(const library::Md5& md5, std::uint32_t subtune,
                                                   bool withUsers) const
{
    if (withUsers) {
        if (const auto ms = userLengths_->lengthMs(md5, subtune)) {
            return ms;
        }
    }
    if (const auto index = library_ ? library_->index() : nullptr) {
        for (const std::uint32_t tune : index->findMd5(md5)) {
            return index->lengthMs(index->tune(tune), subtune);
        }
    }
    return std::nullopt;
}

void App::applyLengthCommands(const ui::Commands& c)
{
    if (c.tunes.lengths.empty()) {
        return;
    }
    library::UserSongLengths lengths = *userLengths_;
    for (ui::TuneLength change : c.tunes.lengths) {
        // Songlengths' own length is no override (user decision 2026-10-11).
        if (change.ms && change.ms == lengthEverywhere(change.md5, change.subtune, false)) {
            change.ms.reset();
        }
        lengths.set(change.md5, change.subtune, change.ms, change.hvscPath);
        logInfo("song lengths: %s subtune %u: %s", change.md5.hex().c_str(), change.subtune,
                change.ms ? (std::to_string(*change.ms) + " ms everywhere").c_str()
                          : "the user's own taken back");
    }
    if (lengths == *userLengths_) {
        return;
    }
    userLengths_ = std::make_shared<const library::UserSongLengths>(std::move(lengths));
    installSongLengths(); // what plays gets it at once
    settingsChanged();
    scheduler_.requestFrame();
}

SongEndOptions App::songEndOptions() const
{
    SongEndOptions options;
    options.defaultLengthMs = settings_.defaultSongLengthMs;
    options.silenceSeconds = settings_.silenceSeconds;
    // The Output panel's "Fade out" (also on each mixer's row) switches the fades for
    // flipSID's audio and the mixers alike (user decision 2026-10-30): off, a mixer
    // doesn't fade either.
    options.fadeOutMs = settings_.fadeOut ? settings_.fadeOutMs : 0;
    options.changeFadeMs = settings_.fadeOut ? settings_.changeFadeMs : 0;
    options.fadeAudio = settings_.fadeOut;
    options.playForever = settings_.playForever;
    options.skipShorterThanMs = settings_.playModes.justSongs ? settings_.skipShorterSeconds * 1000 : 0;
    options.advanceSubtunes = advanceSubtunes_;
    return fadesIfHeard(options, fadeHeard());
}

bool App::fadeHeard() const
{
    // A $D418 fade on the chips themselves (#302) would count here too.
    return settings_.localOutput || mixerFades();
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
