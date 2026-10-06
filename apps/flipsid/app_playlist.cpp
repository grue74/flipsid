// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of the playlist (app.h, DESIGN §4.4): playlist.json in the settings
// directory, loaded with the settings and saved with them; the Playlist panel's edits;
// playing an entry and moving on when it ends; and files and folders dropped on the panel.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/tune_info.h>
#include <flipsid/log/log.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/ui/library_panels.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>

namespace flipsid {
namespace {

// Tune files are no bigger than this (the player's and the scanner's limit too).
constexpr std::uintmax_t maxTuneBytes = 4 * 1024 * 1024;

bool isTuneFile(const std::filesystem::path& path)
{
    std::string ext = fileio::utf8FromPath(path.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext == ".sid" || ext == ".psid" || ext == ".rsid" || ext == ".mus" || ext == ".str";
}

} // namespace

void App::loadPlaylist(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // loadSettings() said nothing is saved
    }
    std::filesystem::path file;
    try {
        file = fileio::pathFromUtf8(prefDir) / "playlist.json";
    } catch (const std::exception&) {
        logWarn("playlist: the settings directory's name isn't UTF-8; not saving it");
        return;
    }
    playlistStore_ = std::make_unique<PlaylistStore>(std::move(file));
    PlaylistStore::Status status{};
    PlaylistRead read = playlistStore_->load(&status);
    const std::string name = fileio::utf8FromPath(playlistStore_->path());
    switch (status) {
    case PlaylistStore::Status::Loaded:
        logInfo("playlist: %zu entries, from %s", read.playlist.entries.size(), name.c_str());
        break;
    case PlaylistStore::Status::Missing:
        break;
    case PlaylistStore::Status::Corrupt:
        logWarn("playlist: %s isn't a playlist; starting empty", name.c_str());
        break;
    case PlaylistStore::Status::Unreadable:
        logWarn("playlist: %s can't be read; not saving it this session", name.c_str());
        break;
    }
    for (const std::string& note : read.notes) {
        logWarn("playlist: %s", note.c_str());
    }
    savedPlaylist_ = read.playlist;
    playlist_ = std::make_shared<const Playlist>(std::move(read.playlist));
    playOrder_.reset(playlist_->entries.size(), std::nullopt, settings_.playModes.shuffle);
    expandWholeEntries();
}

void App::expandWholeEntries()
{
    if (std::ranges::none_of(playlist_->entries, [](const PlaylistEntry& e) { return e.subtune == 0; })) {
        return;
    }
    const auto index = library_ ? library_->index() : nullptr;
    const bool configured = !settings_.hvscPath.empty() || !settings_.songlengthsPath.empty();
    if (index == nullptr && configured) {
        return; // the index is on its way: it knows how many subtunes they have
    }
    Playlist playlist;
    playlist.name = playlist_->name;
    std::vector<std::optional<std::size_t>> oldOf;
    std::optional<std::size_t> playing;
    std::size_t expanded = 0;
    for (std::size_t i = 0; i < playlist_->entries.size(); ++i) {
        const PlaylistEntry& entry = playlist_->entries[i];
        std::uint32_t songs = 1;
        if (entry.subtune == 0) {
            ++expanded;
            const auto tunes = index != nullptr ? index->findMd5(entry.md5) : std::span<const std::uint32_t>();
            if (!tunes.empty()) {
                songs = index->tune(tunes.front()).songs;
            } else if (std::string text, error;
                       !entry.file.empty() &&
                       fileio::readWholeFile(fileio::pathFromUtf8(entry.file), text, error, maxTuneBytes)) {
                const std::vector<std::uint8_t> data(text.begin(), text.end());
                if (const auto header = library::parseTuneHeader(data)) {
                    songs = header->songs;
                }
            }
        }
        for (std::uint32_t s = 1; s <= std::max<std::uint32_t>(songs, 1); ++s) {
            if (playingEntry_ == i && s == 1) {
                playing = playlist.entries.size();
            }
            PlaylistEntry one = entry;
            one.subtune = entry.subtune != 0 ? entry.subtune : s;
            playlist.entries.push_back(std::move(one));
            oldOf.push_back(s == 1 ? std::optional<std::size_t>(i) : std::nullopt);
            if (entry.subtune != 0) {
                break;
            }
        }
    }
    logInfo("playlist: %zu whole-tune entries made into their subtunes", expanded);
    changePlaylist(std::move(playlist), playing, oldOf);
}

void App::savePlaylist()
{
    if (!playlistStore_ || *playlist_ == savedPlaylist_) {
        return;
    }
    std::string error;
    if (playlistStore_->save(*playlist_, error)) {
        savedPlaylist_ = *playlist_;
        logInfo("playlist: saved, %zu entries", playlist_->entries.size());
    } else {
        logError("playlist: couldn't save: %s", error.c_str());
    }
}

void App::changePlaylist(Playlist playlist, std::optional<std::size_t> playingEntry,
                         const std::vector<std::optional<std::size_t>>& oldOf)
{
    playlist_ = std::make_shared<const Playlist>(std::move(playlist));
    playingEntry_ = playingEntry;
    playOrder_.update(oldOf, playingEntry_);
    settingsChanged();
    scheduler_.requestFrame();
}

std::string App::entryFile(const PlaylistEntry& entry) const
{
    if (library_) {
        if (const auto index = library_->index()) {
            const auto tunes = index->findMd5(entry.md5);
            std::optional<std::uint32_t> found;
            for (const std::uint32_t tune : tunes) {
                if (!found || index->tune(tune).path == entry.hvscPath) {
                    found = tune;
                }
            }
            if (found) {
                if (std::string file = fileio::utf8FromPath(index->filePath(index->tune(*found)));
                    !file.empty()) {
                    return file;
                }
            }
        }
    }
    return entry.file;
}

void App::playEntry(std::size_t row)
{
    skipAt_.reset(); // whatever plays now, it isn't the skip's business any more
    if (row >= playlist_->entries.size()) {
        return;
    }
    const PlaylistEntry& entry = playlist_->entries[row];
    const std::string file = entryFile(entry);
    if (file.empty()) {
        notice_ = "That playlist entry isn't in the collection, and its file isn't known.";
        logWarn("playlist: entry %zu (%s) has no file to play", row + 1, entry.md5.hex().c_str());
        scheduler_.requestFrame();
        return;
    }
    logInfo("playlist: playing entry %zu of %zu", row + 1, playlist_->entries.size());
    openFile(file, "playlist", static_cast<int>(entry.subtune), false);
    // After openFile(), which says the library.
    playingList_ = ui::PlayList::Playlist;
    playingEntry_ = row;
    // A subtune entry plays just that subtune; a whole tune all of them, or only its start
    // one.
    advanceSubtunes_ = entry.subtune == 0 && settings_.playModes.allSubtunes;
    applySongEnd();
    if (std::ranges::find(playOrder_.order(), row) == playOrder_.order().end() ||
        settings_.playModes.shuffle) {
        // Picked by hand: a shuffled order starts again from it.
        playOrder_.reset(playlist_->entries.size(), row, settings_.playModes.shuffle);
    }
}

void App::updatePlaylist(const PlayerSnapshot& s)
{
    const bool fromPlaylist = playingList_ == ui::PlayList::Playlist && playingEntry_.has_value();
    // An entry that couldn't play (a BASIC tune without ROMs, a file that's gone) or that
    // stopped on an error: its error stays up in the status bar for a while, then the
    // playlist goes on.
    if (s.errorCount != errorsSeen_) {
        errorsSeen_ = s.errorCount;
        if (fromPlaylist && s.state != PlayState::Playing && !settings_.playModes.stopAfterCurrent) {
            skipAt_ = std::chrono::steady_clock::now() + playlistErrorPause;
            scheduler_.requestFrameAt(*skipAt_);
            logInfo("playlist: entry %zu didn't play; going on in %lld s", *playingEntry_ + 1,
                    static_cast<long long>(
                        std::chrono::duration_cast<std::chrono::seconds>(playlistErrorPause).count()));
        }
    }
    if (skipAt_ && std::chrono::steady_clock::now() >= *skipAt_) {
        skipAt_.reset();
        if (fromPlaylist && s.state != PlayState::Playing) {
            playNextEntry();
        }
    }

    if (s.endStops == endStopsSeen_) {
        return;
    }
    endStopsSeen_ = s.endStops;
    if (!fromPlaylist) {
        return; // played from the library: the player has stopped after the tune, as before
    }
    if (settings_.playModes.stopAfterCurrent) {
        logInfo("playlist: stopped after the entry, as asked");
        return;
    }
    playNextEntry();
}

void App::playNextEntry()
{
    if (const auto next = playOrder_.next(*playingEntry_, settings_.playModes.repeat)) {
        playEntry(*next);
    } else {
        logInfo("playlist: played to its end");
    }
}

void App::applyPlaylistCommands(const ui::Commands& c)
{
    if (c.addToPlaylist && !c.addToPlaylist->entries.empty()) {
        Playlist playlist = *playlist_;
        const std::size_t size = playlist.entries.size();
        const std::size_t before = std::min(c.addToPlaylist->before.value_or(size), size);
        playlist.entries.insert(playlist.entries.begin() + static_cast<std::ptrdiff_t>(before),
                                c.addToPlaylist->entries.begin(), c.addToPlaylist->entries.end());
        const std::size_t count = c.addToPlaylist->entries.size();
        std::optional<std::size_t> playing = playingEntry_;
        if (playing && *playing >= before) {
            *playing += count;
        }
        std::vector<std::optional<std::size_t>> oldOf(playlist.entries.size());
        for (std::size_t i = 0; i < oldOf.size(); ++i) {
            if (i < before) {
                oldOf[i] = i;
            } else if (i >= before + count) {
                oldOf[i] = i - count;
            }
        }
        logInfo("playlist: added %zu entries at %zu", count, before + 1);
        changePlaylist(std::move(playlist), playing, oldOf);
        if (c.addToPlaylist->play) {
            playEntry(before);
        }
    }
    if (c.changeEntrySubtune && c.changeEntrySubtune->row < playlist_->entries.size()) {
        Playlist playlist = *playlist_;
        playlist.entries[c.changeEntrySubtune->row].subtune = c.changeEntrySubtune->subtune;
        std::vector<std::optional<std::size_t>> same(playlist.entries.size());
        for (std::size_t i = 0; i < same.size(); ++i) {
            same[i] = i;
        }
        changePlaylist(std::move(playlist), playingEntry_, same);
    }
    if (c.removeFromPlaylist && !c.removeFromPlaylist->empty()) {
        Playlist playlist = *playlist_;
        std::vector<std::optional<std::size_t>> oldOf;
        for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
            if (rowAfterRemoving(i, *c.removeFromPlaylist)) {
                oldOf.push_back(i);
            }
        }
        removeEntries(playlist, *c.removeFromPlaylist);
        // The playing entry, gone: what plays goes on, but nothing follows it.
        const std::optional<std::size_t> playing =
            playingEntry_ ? rowAfterRemoving(*playingEntry_, *c.removeFromPlaylist) : std::nullopt;
        logInfo("playlist: removed %zu entries", playlist_->entries.size() - playlist.entries.size());
        changePlaylist(std::move(playlist), playing, oldOf);
    }
    if (c.moveInPlaylist && !c.moveInPlaylist->rows.empty()) {
        Playlist playlist = *playlist_;
        const std::vector<std::size_t> order =
            movedOrder(playlist.entries.size(), c.moveInPlaylist->rows, c.moveInPlaylist->before);
        moveEntries(playlist, c.moveInPlaylist->rows, c.moveInPlaylist->before);
        std::optional<std::size_t> playing;
        if (playingEntry_) {
            const auto it = std::ranges::find(order, *playingEntry_);
            playing = static_cast<std::size_t>(it - order.begin());
        }
        changePlaylist(std::move(playlist), playing,
                       std::vector<std::optional<std::size_t>>(order.begin(), order.end()));
    }
    if (c.clearPlaylist && !playlist_->entries.empty()) {
        logInfo("playlist: cleared (%zu entries)", playlist_->entries.size());
        changePlaylist(Playlist{playlist_->name, {}}, std::nullopt, {});
    }
    if (c.playEntry) {
        playEntry(*c.playEntry);
    }
    if (c.playModes && *c.playModes != settings_.playModes) {
        const PlayModes was = settings_.playModes;
        settings_.playModes = *c.playModes;
        settingsChanged();
        logInfo("playlist: shuffle %s, repeat %s, stop after the entry %s, all subtunes %s",
                c.playModes->shuffle ? "on" : "off",
                c.playModes->repeat == RepeatMode::All   ? "all"
                : c.playModes->repeat == RepeatMode::One ? "one"
                                                         : "off",
                c.playModes->stopAfterCurrent ? "on" : "off", c.playModes->allSubtunes ? "on" : "off");
        if (was.shuffle != settings_.playModes.shuffle) {
            // A new order from what plays.
            playOrder_.reset(playlist_->entries.size(),
                             playingList_ == ui::PlayList::Playlist ? playingEntry_ : std::nullopt,
                             settings_.playModes.shuffle);
        }
        if (was.allSubtunes != settings_.playModes.allSubtunes) {
            // What plays now: a whole tune from the playlist or the library.
            const bool subtuneEntry = playingList_ == ui::PlayList::Playlist && playingEntry_ &&
                                      *playingEntry_ < playlist_->entries.size() &&
                                      playlist_->entries[*playingEntry_].subtune != 0;
            advanceSubtunes_ = !subtuneEntry && settings_.playModes.allSubtunes;
            applySongEnd();
        }
        scheduler_.requestFrame();
    }
    if ((c.nextEntry || c.previousEntry) && playingEntry_) {
        if (const auto to = playOrder_.skip(*playingEntry_, c.nextEntry ? 1 : -1,
                                            settings_.playModes.repeat)) {
            playEntry(*to);
        }
    }
}

void App::addFilesToPlaylist(const std::vector<std::string>& paths, bool play,
                             std::optional<std::size_t> before,
                             std::optional<std::pair<float, float>> at)
{
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::filesystem::path> files;
    for (const std::string& utf8 : paths) {
        std::filesystem::path path;
        try {
            path = fileio::pathFromUtf8(utf8);
        } catch (const std::exception&) {
            continue;
        }
        std::error_code error;
        if (std::filesystem::is_directory(path, error)) {
            // Folders are added with everything in them, in name order.
            std::vector<std::filesystem::path> found;
            for (auto it = std::filesystem::recursive_directory_iterator(
                     path, std::filesystem::directory_options::skip_permission_denied, error);
                 !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
                if (it->is_regular_file(error) && isTuneFile(it->path())) {
                    found.push_back(it->path());
                }
            }
            std::ranges::sort(found);
            files.insert(files.end(), found.begin(), found.end());
        } else {
            files.push_back(path);
        }
    }

    // A file in the collection comes from the index; any other is read for its MD5 and name.
    const auto index = library_ ? library_->index() : nullptr;
    const std::filesystem::path root =
        index != nullptr && !index->root().empty() ? fileio::pathFromUtf8(index->root())
                                                   : std::filesystem::path();
    std::vector<ui::WholeTune> tunes;
    std::size_t skipped = 0;
    std::vector<std::uint8_t> data;
    for (const std::filesystem::path& file : files) {
        if (!root.empty()) {
            const std::filesystem::path relative = file.lexically_relative(root);
            const std::u8string generic = relative.generic_u8string();
            const std::string hvscPath = "/" + std::string(generic.begin(), generic.end());
            if (!relative.empty() && !hvscPath.starts_with("/..")) {
                if (const auto tune = index->findPath(hvscPath)) {
                    const library::LibraryTune& t = index->tune(*tune);
                    tunes.push_back({ui::playlistEntry(*index, *tune, 0), t.songs, t.startSong});
                    continue;
                }
            }
        }
        std::string text;
        std::string error;
        if (!fileio::readWholeFile(file, text, error, maxTuneBytes)) {
            ++skipped;
            continue;
        }
        data.assign(text.begin(), text.end());
        const auto header = library::parseTuneHeader(data);
        if (!header) {
            ++skipped; // not a SID tune
            continue;
        }
        PlaylistEntry entry;
        entry.md5 = library::hvscMd5(data);
        entry.file = fileio::utf8FromPath(file);
        entry.title = header->title;
        entry.author = header->author;
        tunes.push_back({std::move(entry), header->songs, header->startSong});
    }
    logInfo("playlist: %zu dropped files in %.0f ms%s", tunes.size(),
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
            skipped != 0 ? (", " + std::to_string(skipped) + " skipped (not SID tunes)").c_str() : "");
    // "Tune.10.sid": the file's name already says which subtune (#208).
    for (ui::WholeTune& tune : tunes) {
        const std::string& file = tune.entry.file.empty() ? tune.entry.hvscPath : tune.entry.file;
        if (const auto named = subtuneFromFileName(file); named && *named >= 1 && *named <= tune.songs) {
            tune.named = *named;
        }
    }
    const bool several = std::ranges::any_of(tunes, [](const ui::WholeTune& t) {
        return t.songs > 1 && t.named == 0;
    });
    if (several) {
        // Tunes with several subtunes: which of them is the user's to say.
        mainWindow_.playlistPanel().askHowToAdd(std::move(tunes), before, play, at);
        scheduler_.requestFrame();
    } else if (!tunes.empty()) {
        // One subtune each: all of them, in order.
        ui::Commands commands;
        commands.addToPlaylist = ui::PlaylistAdd{{}, before, play};
        for (const ui::WholeTune& tune : tunes) {
            if (tune.named != 0) {
                PlaylistEntry entry = tune.entry;
                entry.subtune = tune.named;
                commands.addToPlaylist->entries.push_back(std::move(entry));
                continue;
            }
            for (PlaylistEntry& entry : ui::allSubtunes(tune.entry, tune.songs)) {
                commands.addToPlaylist->entries.push_back(std::move(entry));
            }
        }
        applyPlaylistCommands(commands);
    } else if (!paths.empty()) {
        notice_ = "Nothing to add: no SID tunes among what was dropped.";
        scheduler_.requestFrame();
    }
}

} // namespace flipsid
