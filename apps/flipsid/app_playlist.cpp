// SPDX-License-Identifier: GPL-2.0-or-later
//
// The app's side of the playlist (app.h, DESIGN §4.4): playlist.json in the settings
// directory, loaded with the settings and saved with them; the Playlist panel's edits;
// playing an entry and moving on when it ends; files and folders dropped on the panel; and
// importing .m3u playlists.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/tune_info.h>
#include <flipsid/log/log.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/playlist/m3u.h>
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

bool isPlaylistFile(const std::filesystem::path& path)
{
    std::string ext = fileio::utf8FromPath(path.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext == ".m3u" || ext == ".m3u8";
}

// A playlist file is a line per tune: 4 MB is tens of thousands of them.
constexpr std::uintmax_t maxPlaylistBytes = 4 * 1024 * 1024;

// `path` from where HVSC's own folders start in it ("D:/C64Music/MUSICIANS/H/..." is
// "/MUSICIANS/H/..."): a playlist written on another computer still finds its tunes.
// Empty when it names none of them.
std::string_view fromHvscFolder(std::string_view path)
{
    std::size_t best = std::string_view::npos;
    for (const std::string_view folder : {"/MUSICIANS/", "/GAMES/", "/DEMOS/"}) {
        const auto found = std::ranges::find_end(path, folder, [](char a, char b) {
            return std::toupper(static_cast<unsigned char>(a)) == b;
        });
        if (!found.empty()) {
            const auto at = static_cast<std::size_t>(found.begin() - path.begin());
            best = best == std::string_view::npos ? at : std::min(best, at);
        }
    }
    return best == std::string_view::npos ? std::string_view() : path.substr(best);
}

} // namespace

namespace {

// For each entry of `now`, its place in `was` (the first not taken yet, by tune and
// subtune): how Liked Songs' entries are followed through a like or an unlike.
std::vector<std::optional<std::size_t>> matchEntries(const Playlist& was, const Playlist& now)
{
    std::vector<std::optional<std::size_t>> oldOf(now.entries.size());
    std::vector<bool> taken(was.entries.size(), false);
    for (std::size_t i = 0; i < now.entries.size(); ++i) {
        for (std::size_t j = 0; j < was.entries.size(); ++j) {
            if (!taken[j] && was.entries[j].md5 == now.entries[i].md5 &&
                was.entries[j].subtune == now.entries[i].subtune) {
                oldOf[i] = j;
                taken[j] = true;
                break;
            }
        }
    }
    return oldOf;
}

} // namespace

void App::loadPlaylists(const std::string& prefDir)
{
    if (prefDir.empty()) {
        // Nothing is saved: one playlist, in memory only.
        PlaylistSlot slot;
        slot.id = newPlaylistId();
        playlists_.push_back(std::move(slot));
        return;
    }
    std::filesystem::path pref;
    try {
        pref = fileio::pathFromUtf8(prefDir);
    } catch (const std::exception&) {
        logWarn("playlists: the settings directory's name isn't UTF-8; not saving them");
        return;
    }
    playlistsFolder_ = pref / "playlists";
    std::error_code error;
    // The one playlist of before (playlist.json) becomes the first in the folder.
    if (const std::filesystem::path old = pref / "playlist.json";
        playlistIdsIn(playlistsFolder_).empty() && std::filesystem::is_regular_file(old, error)) {
        std::filesystem::create_directories(playlistsFolder_, error);
        const std::filesystem::path moved = playlistsFolder_ / (newPlaylistId() + ".json");
        std::filesystem::rename(old, moved, error);
        if (error) {
            logWarn("playlists: couldn't move playlist.json into playlists/: %s", error.message().c_str());
        } else {
            logInfo("playlists: playlist.json moved to %s", fileio::utf8FromPath(moved).c_str());
        }
    }
    for (const std::string& id : playlistIdsIn(playlistsFolder_)) {
        if (id == ui::likedPlaylistId) {
            continue; // Liked Songs' id is its own
        }
        PlaylistSlot slot;
        slot.id = id;
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / (id + ".json"));
        PlaylistStore::Status status{};
        PlaylistRead read = slot.store->load(&status);
        const std::string name = fileio::utf8FromPath(slot.store->path());
        if (status == PlaylistStore::Status::Corrupt) {
            logWarn("playlists: %s isn't a playlist; it's kept as an empty one", name.c_str());
        } else if (status == PlaylistStore::Status::Unreadable) {
            logWarn("playlists: %s can't be read; not saving it this session", name.c_str());
        }
        for (const std::string& note : read.notes) {
            logWarn("playlists: %s: %s", id.c_str(), note.c_str());
        }
        slot.saved = read.playlist;
        slot.playlist = std::make_shared<const Playlist>(std::move(read.playlist));
        playlists_.push_back(std::move(slot));
    }
    logInfo("playlists: %zu in %s", playlists_.size(), fileio::utf8FromPath(playlistsFolder_).c_str());
    if (playlists_.empty()) {
        // The first run: one to start with, saved once it has something.
        createPlaylist("Playlist", {}, false);
    }
    // The tabs that were open, and the one in front; the first playlist on the first run.
    std::vector<std::string> open;
    const std::string saved = settings_.openPlaylists.value_or("");
    for (std::string_view rest = saved; !rest.empty();) {
        const std::size_t comma = rest.find(',');
        open.emplace_back(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
    }
    if (!settings_.openPlaylists) {
        open.push_back(playlists_.front().id);
    }
    mainWindow_.playlistPanel().setOpenPlaylists(std::move(open), settings_.activePlaylist);
    expandWholeEntries();
}

App::PlaylistSlot* App::slotOf(std::string_view id)
{
    for (PlaylistSlot& slot : playlists_) {
        if (slot.id == id) {
            return &slot;
        }
    }
    return nullptr;
}

std::shared_ptr<const Playlist> App::playlistOf(std::string_view id)
{
    if (id == ui::likedPlaylistId) {
        return likedPlaylist();
    }
    PlaylistSlot* slot = slotOf(id);
    return slot != nullptr ? slot->playlist : nullptr;
}

std::shared_ptr<const Playlist> App::likedPlaylist()
{
    const auto index = library_ ? library_->index() : nullptr;
    if (!likedPlaylist_ || likedPlaylistFor_ != liked_ || likedPlaylistIndex_ != index) {
        Playlist playlist;
        playlist.name = "Liked Songs";
        for (const LikedSong& song : liked_->songs()) {
            playlist.entries.push_back(ui::playlistEntry(song, index.get()));
        }
        likedPlaylist_ = std::make_shared<const Playlist>(std::move(playlist));
        likedPlaylistFor_ = liked_;
        likedPlaylistIndex_ = index;
    }
    return likedPlaylist_;
}

void App::likedChanged(const std::shared_ptr<const Playlist>& was)
{
    // Playing from Liked Songs: its entries moved (a new like goes first).
    if (playingPlaylist_ == ui::likedPlaylistId && was) {
        const auto now = likedPlaylist();
        const auto oldOf = matchEntries(*was, *now);
        followPlaying(oldOf);
        playOrder_.update(oldOf, playingEntry_);
    }
}

std::string App::createPlaylist(std::string name, std::vector<PlaylistEntry> entries, bool open)
{
    std::vector<std::string> ids;
    std::vector<std::string> names;
    for (const PlaylistSlot& slot : playlists_) {
        ids.push_back(slot.id);
        names.push_back(slot.playlist->name);
    }
    PlaylistSlot slot;
    slot.id = newPlaylistId(ids);
    if (!playlistsFolder_.empty()) {
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / (slot.id + ".json"));
    }
    Playlist playlist;
    playlist.name = uniquePlaylistName(name, names);
    playlist.entries = std::move(entries);
    // Saved even when empty, so it's there next time.
    slot.saved.name = "\x01"; // never a name: makes the first save happen
    slot.playlist = std::make_shared<const Playlist>(std::move(playlist));
    logInfo("playlists: \"%s\" made (%s), %zu entries", slot.playlist->name.c_str(), slot.id.c_str(),
            slot.playlist->entries.size());
    const std::string id = slot.id;
    playlists_.push_back(std::move(slot));
    if (open) {
        mainWindow_.playlistPanel().openPlaylist(id);
    }
    settingsChanged();
    scheduler_.requestFrame();
    return id;
}

void App::expandWholeEntries()
{
    for (PlaylistSlot& slot : playlists_) {
        expandWholeEntries(slot.id);
    }
}

void App::expandWholeEntries(const std::string& id)
{
    const auto current = playlistOf(id);
    if (!current ||
        std::ranges::none_of(current->entries, [](const PlaylistEntry& e) { return e.subtune == 0; })) {
        return;
    }
    const auto index = library_ ? library_->index() : nullptr;
    const bool configured = !settings_.hvscPath.empty() || !settings_.songlengthsPath.empty();
    if (index == nullptr && configured) {
        return; // the index is on its way: it knows how many subtunes they have
    }
    Playlist playlist;
    playlist.name = current->name;
    std::vector<std::optional<std::size_t>> oldOf;
    std::size_t expanded = 0;
    for (std::size_t i = 0; i < current->entries.size(); ++i) {
        const PlaylistEntry& entry = current->entries[i];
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
            PlaylistEntry one = entry;
            one.subtune = entry.subtune != 0 ? entry.subtune : s;
            playlist.entries.push_back(std::move(one));
            oldOf.push_back(s == 1 ? std::optional<std::size_t>(i) : std::nullopt);
            if (entry.subtune != 0) {
                break;
            }
        }
    }
    logInfo("playlists: %s: %zu whole-tune entries made into their subtunes", id.c_str(), expanded);
    changePlaylist(id, std::move(playlist), oldOf);
}

void App::savePlaylists()
{
    for (PlaylistSlot& slot : playlists_) {
        if (!slot.store || *slot.playlist == slot.saved) {
            continue;
        }
        std::string error;
        std::error_code made;
        std::filesystem::create_directories(playlistsFolder_, made);
        if (slot.store->save(*slot.playlist, error)) {
            slot.saved = *slot.playlist;
            logInfo("playlists: saved \"%s\", %zu entries", slot.playlist->name.c_str(),
                    slot.playlist->entries.size());
        } else {
            logError("playlists: couldn't save \"%s\": %s", slot.playlist->name.c_str(), error.c_str());
        }
    }
}

void App::followPlaying(const std::vector<std::optional<std::size_t>>& oldOf)
{
    if (!playingEntry_) {
        return;
    }
    const auto it = std::ranges::find(oldOf, std::optional<std::size_t>(*playingEntry_));
    // The playing entry, gone: what plays goes on, but nothing follows it.
    playingEntry_ = it != oldOf.end() ? std::optional<std::size_t>(static_cast<std::size_t>(it - oldOf.begin()))
                                      : std::nullopt;
}

void App::changePlaylist(const std::string& id, Playlist playlist,
                         const std::vector<std::optional<std::size_t>>& oldOf)
{
    PlaylistSlot* slot = slotOf(id);
    if (slot == nullptr) {
        return; // Liked Songs changes through likes
    }
    slot->playlist = std::make_shared<const Playlist>(std::move(playlist));
    if (playingPlaylist_ == id) {
        followPlaying(oldOf);
        playOrder_.update(oldOf, playingEntry_);
    }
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

void App::playEntry(const std::string& id, std::size_t row, bool byHand)
{
    skipAt_.reset(); // whatever plays now, it isn't the skip's business any more
    const auto playlist = playlistOf(id);
    if (!playlist || row >= playlist->entries.size()) {
        return;
    }
    const PlaylistEntry& entry = playlist->entries[row];
    const std::string file = entryFile(entry);
    if (file.empty()) {
        notice_ = "That playlist entry isn't in the collection, and its file isn't known.";
        logWarn("playlists: %s entry %zu (%s) has no file to play", id.c_str(), row + 1,
                entry.md5.hex().c_str());
        scheduler_.requestFrame();
        return;
    }
    logInfo("playlists: playing \"%s\" entry %zu of %zu", playlist->name.c_str(), row + 1,
            playlist->entries.size());
    openFile(file, "playlist", static_cast<int>(entry.subtune), false);
    // After openFile(), which says the library.
    const bool samePlaylist = playingPlaylist_ == id;
    playingList_ = ui::PlayList::Playlist;
    playingPlaylist_ = id;
    playingEntry_ = row;
    // A subtune entry plays just that subtune; a whole tune all of them, or only its start
    // one.
    advanceSubtunes_ = entry.subtune == 0 && settings_.playModes.allSubtunes;
    applySongEnd();
    if (!samePlaylist || std::ranges::find(playOrder_.order(), row) == playOrder_.order().end() ||
        (byHand && settings_.playModes.shuffle)) {
        // Another playlist, or picked by hand: a shuffled order starts again from it.
        playOrder_.reset(playlist->entries.size(), row, settings_.playModes.shuffle);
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
        playEntry(playingPlaylist_, *next, false);
    } else {
        logInfo("playlists: played to the end of it");
    }
}

std::string App::targetPlaylist(const std::string& id)
{
    if (!id.empty()) {
        return id;
    }
    // The tab in front, or a new playlist when no tab is open.
    if (const std::string& active = mainWindow_.playlistPanel().activePlaylist(); !active.empty()) {
        return active;
    }
    return createPlaylist("Playlist", {}, true);
}

void App::addEntries(const std::string& id, std::vector<PlaylistEntry> entries,
                     std::optional<std::size_t> before, bool play)
{
    if (entries.empty()) {
        return;
    }
    if (id == ui::likedPlaylistId) {
        // Liked Songs: liking them. A whole tune gives its start subtune.
        for (const PlaylistEntry& entry : entries) {
            const std::uint32_t subtune = entry.subtune != 0 ? entry.subtune : 1;
            applyLike(ui::LikeRequest{entry.md5, subtune, true, entry.file});
        }
        return;
    }
    const auto current = playlistOf(id);
    if (!current) {
        return;
    }
    Playlist playlist = *current;
    const std::size_t size = playlist.entries.size();
    const std::size_t at = std::min(before.value_or(size), size);
    const std::size_t count = entries.size();
    playlist.entries.insert(playlist.entries.begin() + static_cast<std::ptrdiff_t>(at),
                            std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
    std::vector<std::optional<std::size_t>> oldOf(playlist.entries.size());
    for (std::size_t i = 0; i < oldOf.size(); ++i) {
        if (i < at) {
            oldOf[i] = i;
        } else if (i >= at + count) {
            oldOf[i] = i - count;
        }
    }
    logInfo("playlists: \"%s\": added %zu entries at %zu", playlist.name.c_str(), count, at + 1);
    changePlaylist(id, std::move(playlist), oldOf);
    if (play) {
        playEntry(id, at);
    }
}

void App::removeEntries(const std::string& id, const std::vector<std::size_t>& rows)
{
    const auto current = playlistOf(id);
    if (!current || rows.empty()) {
        return;
    }
    if (id == ui::likedPlaylistId) {
        // Liked Songs: unliking them.
        for (const std::size_t row : rows) {
            if (row < current->entries.size()) {
                const PlaylistEntry& entry = current->entries[row];
                applyLike(ui::LikeRequest{entry.md5, entry.subtune, false, entry.file});
            }
        }
        return;
    }
    Playlist playlist = *current;
    std::vector<std::optional<std::size_t>> oldOf;
    for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
        if (rowAfterRemoving(i, rows)) {
            oldOf.push_back(i);
        }
    }
    flipsid::removeEntries(playlist, rows);
    logInfo("playlists: \"%s\": removed %zu entries", playlist.name.c_str(),
            current->entries.size() - playlist.entries.size());
    changePlaylist(id, std::move(playlist), oldOf);
}

void App::applyPlaylistCommands(const ui::Commands& c)
{
    if (c.newPlaylist) {
        createPlaylist(c.newPlaylist->name, c.newPlaylist->entries, true);
    }
    if (c.addToPlaylist && !c.addToPlaylist->entries.empty()) {
        if (c.addToPlaylist->newPlaylist) {
            const std::string id = createPlaylist("", c.addToPlaylist->entries, true);
            if (c.addToPlaylist->play) {
                playEntry(id, 0);
            }
        } else {
            addEntries(targetPlaylist(c.addToPlaylist->playlist), c.addToPlaylist->entries,
                       c.addToPlaylist->before, c.addToPlaylist->play);
        }
    }
    if (c.transferEntries && c.transferEntries->from != c.transferEntries->to) {
        const ui::Commands::PlaylistTransfer& t = *c.transferEntries;
        if (const auto from = playlistOf(t.from)) {
            std::vector<PlaylistEntry> entries;
            for (const std::size_t row : t.rows) {
                if (row < from->entries.size()) {
                    entries.push_back(from->entries[row]);
                }
            }
            logInfo("playlists: %zu entries %s from %s to %s", entries.size(), t.move ? "moved" : "copied",
                    t.from.c_str(), t.to.c_str());
            addEntries(t.to, std::move(entries), std::nullopt, false);
            if (t.move) {
                removeEntries(t.from, t.rows);
            }
        }
    }
    if (c.renamePlaylist) {
        if (PlaylistSlot* slot = slotOf(c.renamePlaylist->playlist)) {
            std::vector<std::string> names;
            for (const PlaylistSlot& other : playlists_) {
                if (&other != slot) {
                    names.push_back(other.playlist->name);
                }
            }
            Playlist playlist = *slot->playlist;
            playlist.name = uniquePlaylistName(c.renamePlaylist->name, names);
            logInfo("playlists: \"%s\" renamed \"%s\"", slot->playlist->name.c_str(), playlist.name.c_str());
            slot->playlist = std::make_shared<const Playlist>(std::move(playlist));
            settingsChanged();
            scheduler_.requestFrame();
        }
    }
    if (c.deletePlaylist) {
        const auto it = std::ranges::find_if(playlists_, [&](const PlaylistSlot& slot) {
            return slot.id == *c.deletePlaylist;
        });
        if (it != playlists_.end()) {
            logInfo("playlists: \"%s\" deleted (%s)", it->playlist->name.c_str(), it->id.c_str());
            if (it->store) {
                std::error_code error;
                std::filesystem::remove(it->store->path(), error);
            }
            if (playingPlaylist_ == it->id) {
                // What plays goes on, but nothing follows it.
                playingEntry_.reset();
                playingPlaylist_.clear();
            }
            mainWindow_.playlistPanel().closePlaylist(it->id);
            playlists_.erase(it);
            settingsChanged();
            scheduler_.requestFrame();
        }
    }
    if (c.changeEntrySubtune && c.changeEntrySubtune->playlist != ui::likedPlaylistId) {
        const auto current = playlistOf(c.changeEntrySubtune->playlist);
        if (current && c.changeEntrySubtune->row < current->entries.size()) {
            Playlist playlist = *current;
            playlist.entries[c.changeEntrySubtune->row].subtune = c.changeEntrySubtune->subtune;
            std::vector<std::optional<std::size_t>> same(playlist.entries.size());
            for (std::size_t i = 0; i < same.size(); ++i) {
                same[i] = i;
            }
            changePlaylist(c.changeEntrySubtune->playlist, std::move(playlist), same);
        }
    }
    if (c.removeFromPlaylist) {
        removeEntries(c.removeFromPlaylist->playlist, c.removeFromPlaylist->rows);
    }
    if (c.moveInPlaylist && !c.moveInPlaylist->rows.empty() &&
        c.moveInPlaylist->playlist == ui::likedPlaylistId) {
        // Liked Songs' order is the user's too (a new like still goes first).
        LikedSongs liked = *liked_;
        liked.move(c.moveInPlaylist->rows, c.moveInPlaylist->before);
        const auto was = likedPlaylist();
        liked_ = std::make_shared<const LikedSongs>(std::move(liked));
        likedChanged(was);
        settingsChanged();
        scheduler_.requestFrame();
    } else if (c.moveInPlaylist && !c.moveInPlaylist->rows.empty()) {
        if (const auto current = playlistOf(c.moveInPlaylist->playlist)) {
            Playlist playlist = *current;
            const std::vector<std::size_t> order =
                movedOrder(playlist.entries.size(), c.moveInPlaylist->rows, c.moveInPlaylist->before);
            moveEntries(playlist, c.moveInPlaylist->rows, c.moveInPlaylist->before);
            changePlaylist(c.moveInPlaylist->playlist, std::move(playlist),
                           std::vector<std::optional<std::size_t>>(order.begin(), order.end()));
        }
    }
    if (c.clearPlaylist && *c.clearPlaylist != ui::likedPlaylistId) {
        if (const auto current = playlistOf(*c.clearPlaylist); current && !current->entries.empty()) {
            logInfo("playlists: \"%s\" cleared (%zu entries)", current->name.c_str(), current->entries.size());
            changePlaylist(*c.clearPlaylist, Playlist{current->name, {}}, {});
        }
    }
    if (c.playEntry) {
        playEntry(c.playEntry->playlist, c.playEntry->row);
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
        const auto playing = playlistOf(playingPlaylist_);
        if (was.shuffle != settings_.playModes.shuffle && playing) {
            // A new order from what plays.
            playOrder_.reset(playing->entries.size(),
                             playingList_ == ui::PlayList::Playlist ? playingEntry_ : std::nullopt,
                             settings_.playModes.shuffle);
        }
        if (was.allSubtunes != settings_.playModes.allSubtunes) {
            // What plays now: a whole tune from a playlist or the library.
            const bool subtuneEntry = playingList_ == ui::PlayList::Playlist && playingEntry_ && playing &&
                                      *playingEntry_ < playing->entries.size() &&
                                      playing->entries[*playingEntry_].subtune != 0;
            advanceSubtunes_ = !subtuneEntry && settings_.playModes.allSubtunes;
            applySongEnd();
        }
        scheduler_.requestFrame();
    }
    if ((c.nextEntry || c.previousEntry) && playingEntry_) {
        if (const auto to = playOrder_.skip(*playingEntry_, c.nextEntry ? 1 : -1,
                                            settings_.playModes.repeat)) {
            playEntry(playingPlaylist_, *to, false);
        }
    }
}

void App::addFilesToPlaylist(const std::vector<std::string>& paths, bool play,
                             std::optional<std::size_t> before,
                             std::optional<std::pair<float, float>> at)
{
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::filesystem::path> files;
    std::vector<std::string> playlistFiles;
    for (const std::string& utf8 : paths) {
        std::filesystem::path path;
        try {
            path = fileio::pathFromUtf8(utf8);
        } catch (const std::exception&) {
            continue;
        }
        std::error_code error;
        if (isPlaylistFile(path) && !std::filesystem::is_directory(path, error)) {
            playlistFiles.push_back(utf8);
            continue;
        }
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

    // Playlists become playlists of their own, whatever else was dropped with them.
    if (!playlistFiles.empty()) {
        importPlaylists(playlistFiles);
        if (files.empty()) {
            return;
        }
    }

    std::vector<ui::WholeTune> tunes;
    std::size_t skipped = 0;
    for (const std::filesystem::path& file : files) {
        if (auto tune = tuneFromFile(file)) {
            tunes.push_back(std::move(*tune));
        } else {
            ++skipped; // unreadable, or not a SID tune
        }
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
        commands.addToPlaylist = ui::PlaylistAdd{{}, before, play, {}};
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

std::optional<ui::WholeTune> App::tuneFromFile(const std::filesystem::path& file) const
{
    // A file in the collection comes from the index; any other is read for its MD5 and name.
    const auto index = library_ ? library_->index() : nullptr;
    if (index != nullptr && !index->root().empty()) {
        const std::filesystem::path relative =
            file.lexically_relative(fileio::pathFromUtf8(index->root()));
        const std::u8string generic = relative.generic_u8string();
        const std::string hvscPath = "/" + std::string(generic.begin(), generic.end());
        if (!relative.empty() && !hvscPath.starts_with("/..")) {
            if (const auto tune = index->findPath(hvscPath)) {
                const library::LibraryTune& t = index->tune(*tune);
                return ui::WholeTune{ui::playlistEntry(*index, *tune, 0), t.songs, t.startSong};
            }
        }
    }
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(file, text, error, maxTuneBytes)) {
        return std::nullopt;
    }
    const std::vector<std::uint8_t> data(text.begin(), text.end());
    const auto header = library::parseTuneHeader(data);
    if (!header) {
        return std::nullopt; // not a SID tune
    }
    PlaylistEntry entry;
    entry.md5 = library::hvscMd5(data);
    entry.file = fileio::utf8FromPath(file);
    entry.title = header->title;
    entry.author = header->author;
    return ui::WholeTune{std::move(entry), header->songs, header->startSong};
}

void App::importPlaylists(const std::vector<std::string>& paths)
{
    const auto started = std::chrono::steady_clock::now();
    const auto index = library_ ? library_->index() : nullptr;
    std::size_t made = 0;
    std::size_t entryCount = 0;
    std::size_t missing = 0;
    std::string lastName;
    std::string failed; // the last file that gave nothing, and why
    for (const std::string& utf8 : paths) {
        std::filesystem::path file;
        try {
            file = fileio::pathFromUtf8(utf8);
        } catch (const std::exception&) {
            continue;
        }
        std::string text;
        std::string error;
        if (!fileio::readWholeFile(file, text, error, maxPlaylistBytes)) {
            logWarn("playlists: import of %s failed: %s", utf8.c_str(), error.c_str());
            failed = fileio::utf8FromPath(file.filename()) + " couldn't be read";
            continue;
        }
        const M3u m3u = parseM3u(text);
        const std::filesystem::path folder = file.parent_path();
        std::vector<PlaylistEntry> entries;
        std::size_t notFound = 0;
        for (const M3uEntry& line : m3u.entries) {
            std::optional<ui::WholeTune> tune;
            std::filesystem::path path;
            try {
                path = fileio::pathFromUtf8(line.path);
            } catch (const std::exception&) {
                path.clear();
            }
            // By its path in the collection (as Phosphor writes them), then as a file, from
            // the playlist's folder when the path is relative; then by the collection's
            // part of a path from somewhere else.
            const auto inCollection = [&](std::string_view hvscPath) {
                if (const auto found = index != nullptr && !hvscPath.empty() ? index->findPath(hvscPath)
                                                                             : std::nullopt) {
                    const library::LibraryTune& t = index->tune(*found);
                    tune = ui::WholeTune{ui::playlistEntry(*index, *found, 0), t.songs, t.startSong};
                }
            };
            if (!path.is_absolute()) {
                inCollection(line.path);
            }
            if (!tune && !path.empty()) {
                tune = tuneFromFile((path.is_absolute() ? path : folder / path).lexically_normal());
            }
            if (!tune) {
                inCollection(fromHvscFolder("/" + line.path));
            }
            if (!tune) {
                ++notFound;
                logWarn("playlists: import of %s: %s not found", utf8.c_str(), line.path.c_str());
                continue;
            }
            // The subtune the playlist names, or the file's name does (#208); without
            // either, or with one the tune doesn't have, the tune's start subtune.
            const std::uint32_t songs = std::max<std::uint32_t>(tune->songs, 1);
            const auto valid = [&](std::uint32_t subtune) { return subtune >= 1 && subtune <= songs; };
            std::uint32_t subtune = line.subtune;
            if (!valid(subtune)) {
                if (subtune != 0) {
                    logWarn("playlists: import of %s: %s has no subtune %u, its start subtune instead",
                            utf8.c_str(), line.path.c_str(), subtune);
                }
                subtune = subtuneFromFileName(line.path).value_or(0);
            }
            if (!valid(subtune)) {
                subtune = valid(tune->startSong) ? tune->startSong : 1;
            }
            tune->entry.subtune = subtune;
            entries.push_back(std::move(tune->entry));
        }
        missing += notFound;
        if (entries.empty()) {
            logWarn("playlists: nothing imported from %s (%zu lines, none found)", utf8.c_str(),
                    m3u.entries.size());
            failed = m3u.entries.empty() ? fileio::utf8FromPath(file.filename()) + " lists no tunes"
                                         : "none of the tunes in " +
                                               fileio::utf8FromPath(file.filename()) + " were found";
            continue;
        }
        std::string name = m3u.name.empty() ? playlistNameFromFile(utf8) : m3u.name;
        logInfo("playlists: import of %s: %zu entries, %zu not found", utf8.c_str(), entries.size(),
                notFound);
        entryCount += entries.size();
        // The first opens in a tab; the rest are in the Browser's Playlists folder.
        const std::string id = createPlaylist(std::move(name), std::move(entries), made == 0);
        if (const auto playlist = playlistOf(id)) {
            lastName = playlist->name;
        }
        ++made;
    }
    logInfo("playlists: %zu of %zu files imported in %.0f ms", made, paths.size(),
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());

    std::string notice;
    if (made == 0) {
        notice = failed.empty() ? "Nothing imported." : "Nothing imported: " + failed + ".";
        if (index == nullptr) {
            notice += " The library isn't ready yet.";
        }
    } else {
        notice = made == 1 ? "Imported \"" + lastName + "\": " : "Imported " + std::to_string(made) + " playlists: ";
        notice += std::to_string(entryCount) + (entryCount == 1 ? " entry" : " entries");
        if (missing != 0) {
            notice += ", " + std::to_string(missing) + (missing == 1 ? " tune" : " tunes") +
                      " not found (see the log)";
        }
        notice += ".";
    }
    showTimedNotice(std::move(notice));
}

} // namespace flipsid
