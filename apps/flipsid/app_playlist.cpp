// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of the playlist (app.h, DESIGN §4.4): playlist.json in the settings
// directory, loaded with the settings and saved with them; the Playlist panel's edits;
// playing an entry and moving on when it ends; files and folders dropped on the panel; and
// importing and exporting .m3u playlists.

#include "app.h"

#include "file_dialogs.h"

#include <flipsid/bundled_playlists.h>
#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/tune_info.h>
#include <flipsid/log/log.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/playlist/m3u.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/playlist_m3u.h>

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
    return ext == ".m3u" || ext == ".m3u8" || ext == ".json";
}

bool isJsonFile(const std::filesystem::path& path)
{
    std::string ext = fileio::utf8FromPath(path.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext == ".json";
}

// A playlist file is a line per tune: 4 MB is tens of thousands of them.
constexpr std::uintmax_t maxPlaylistBytes = 4 * 1024 * 1024;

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
    // The one playlist of before (playlist.json) becomes the first in the folder (Liked
    // Songs' file may be there already).
    const auto ids = playlistIdsIn(playlistsFolder_);
    if (const std::filesystem::path old = pref / "playlist.json";
        std::ranges::all_of(ids, [](const std::string& id) { return id == ui::likedPlaylistId; }) &&
        std::filesystem::is_regular_file(old, error)) {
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
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / fileio::pathFromUtf8(id + ".json"));
        slot.saved = readPlaylistFile(*slot.store);
        slot.stamp = stampOf(slot.store->path());
        slot.playlist = std::make_shared<const Playlist>(slot.saved);
        playlists_.push_back(std::move(slot));
    }
    logInfo("playlists: %zu in %s", playlists_.size(), fileio::utf8FromPath(playlistsFolder_).c_str());
    // Files the app named "<8 hex digits>.json" before 2026-10-24 are named after their
    // playlists now (#363), once; the open tabs follow them.
    std::vector<std::pair<std::string, std::string>> renamed;
    for (PlaylistSlot& slot : playlists_) {
        if (isGeneratedPlaylistId(slot.id) && slot.store) {
            const std::string was = slot.id;
            if (renameFile(slot)) {
                slot.id = fileIdOf(slot);
                renamed.emplace_back(was, slot.id);
            }
        }
    }
    if (playlists_.empty()) {
        // The first run: one to start with, saved once it has something.
        createPlaylist("Playlist", {}, false);
        // A new settings folder gets the bundled ones too; one whose settings.json went
        // missing doesn't, as its playlists are what the user left.
        if (settingsLoaded_ == SettingsStore::Status::Missing) {
            restoreBundledPlaylists();
        }
    }
    // The tabs that were open, and the one in front; the first playlist on the first run.
    // Ids that have no file any more are dropped, so they don't pile up.
    const auto current = [&](const std::string& id) {
        for (const auto& [was, now] : renamed) {
            if (id == was) {
                return now;
            }
        }
        return id;
    };
    std::vector<std::string> open;
    for (const std::string& saved : settings_.openPlaylists.value_or(std::vector<std::string>())) {
        const std::string id = current(saved);
        if (id == ui::likedPlaylistId || slotOf(id) != nullptr) {
            open.push_back(id);
        } else {
            logInfo("playlists: the tab of %s closed: there's no such playlist", saved.c_str());
        }
    }
    if (!settings_.openPlaylists) {
        open.push_back(playlists_.front().id);
    }
    mainWindow_.playlistPanel().setOpenPlaylists(std::move(open), current(settings_.activePlaylist));
    // Places of playlists that are gone, so they don't pile up.
    std::erase_if(settings_.playlistPlaces, [this](const auto& place) {
        return place.first != ui::likedPlaylistId && std::ranges::none_of(playlists_, [&](const PlaylistSlot& slot) {
                   return fileIdOf(slot) == place.first;
               });
    });
    expandWholeEntries();
}

std::size_t App::restoreBundledPlaylists(std::size_t* made)
{
    const std::span<const unsigned char>* const bundled[] = {
        &embedded::playlistEpic,      &embedded::playlistSoundTest, &embedded::playlistZoo2Sid,
        &embedded::playlistZooBangers, &embedded::playlistZooChill,  &embedded::playlistZooCovers,
        &embedded::playlistZooGames,   &embedded::playlistZooGrue,   &embedded::playlist10YearsHvsc,
    };
    std::size_t added = 0;
    for (const auto* data : bundled) {
        PlaylistRead read;
        const std::string_view json(reinterpret_cast<const char*>(data->data()), data->size());
        if (!parsePlaylist(json, read)) {
            logWarn("playlists: a bundled playlist isn't one");
            continue;
        }
        for (const std::string& note : read.notes) {
            logWarn("playlists: bundled \"%s\": %s", read.playlist.name.c_str(), note.c_str());
        }
        const auto same = std::ranges::find_if(
            playlists_, [&](const PlaylistSlot& slot) { return slot.playlist->name == read.playlist.name; });
        if (same == playlists_.end()) {
            added += read.playlist.entries.size();
            createPlaylist(read.playlist.name, std::move(read.playlist.entries), false);
            if (made != nullptr) {
                ++*made;
            }
            continue;
        }
        // The user's copy keeps its order and its own changes; what it lacks goes at its
        // end, so songs taken out come back but none twice.
        const std::string id = same->id;
        Playlist playlist = *same->playlist;
        const std::vector<bool> fresh = newEntries(playlist, read.playlist.entries);
        std::vector<std::optional<std::size_t>> oldOf;
        for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
            oldOf.emplace_back(i);
        }
        for (std::size_t i = 0; i < fresh.size(); ++i) {
            if (fresh[i]) {
                playlist.entries.push_back(std::move(read.playlist.entries[i]));
                oldOf.emplace_back(std::nullopt);
            }
        }
        const std::size_t extra = static_cast<std::size_t>(std::ranges::count(fresh, true));
        if (extra != 0) {
            logInfo("playlists: \"%s\": %zu bundled songs added again", playlist.name.c_str(), extra);
            added += extra;
            changePlaylist(id, std::move(playlist), oldOf);
        }
    }
    return added;
}

void App::restoreBundledPlaylistsByHand()
{
    std::size_t made = 0;
    const std::size_t added = restoreBundledPlaylists(&made);
    if (added == 0) {
        showTimedNotice("The stock playlists have all their songs already.", shortNoticeTime);
    } else if (made != 0) {
        showTimedNotice("Stock playlists restored: " + std::to_string(made) + " made again, " +
                            std::to_string(added) + " songs added in all.",
                        shortNoticeTime);
    } else {
        showTimedNotice("Stock playlists restored: " + std::to_string(added) + " songs added back.", shortNoticeTime);
    }
}

std::optional<App::FileStamp> App::stampOf(const std::filesystem::path& file)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error) {
        return std::nullopt;
    }
    const auto time = std::filesystem::last_write_time(file, error);
    if (error) {
        return std::nullopt;
    }
    return FileStamp{size, time};
}

App::Outside App::checkPlaylistFile(PlaylistSlot& slot)
{
    if (!slot.store || slot.theirs || slot.gone) {
        return Outside::Same;
    }
    const auto stamp = stampOf(slot.store->path());
    if (stamp == slot.stamp) {
        return Outside::Same;
    }
    const bool edited = *slot.playlist != slot.saved;
    if (!stamp) {
        if (!slot.stamp) {
            return Outside::Same; // never saved yet
        }
        if (!edited) {
            return Outside::Gone;
        }
        slot.gone = true;
    } else {
        Playlist onDisk = readPlaylistFile(*slot.store);
        slot.stamp = stamp;
        if (onDisk == slot.saved) {
            return Outside::Same; // touched, or saved again as it was
        }
        if (!edited) {
            logInfo("playlists: \"%s\" changed outside flipSID: read again, %zu entries", onDisk.name.c_str(),
                    onDisk.entries.size());
            const auto oldOf = matchEntries(*slot.playlist, onDisk);
            slot.saved = onDisk;
            changePlaylist(slot.id, std::move(onDisk), oldOf);
            return Outside::Read;
        }
        slot.theirs = std::move(onDisk);
    }
    logWarn("playlists: \"%s\" was %s outside flipSID while it has changes here; asking", slot.playlist->name.c_str(),
            slot.gone ? "removed" : "changed");
    mainWindow_.playlistPanel().openPlaylist(slot.id);
    scheduler_.requestFrame();
    return Outside::Asked;
}

bool App::checkPlaylistFiles(bool newFiles)
{
    if (playlistsFolder_.empty()) {
        return false;
    }
    std::size_t read = 0;
    std::size_t asked = 0;
    std::size_t removed = 0;
    for (auto it = playlists_.begin(); it != playlists_.end();) {
        switch (checkPlaylistFile(*it)) {
        case Outside::Same:
            break;
        case Outside::Read:
            ++read;
            break;
        case Outside::Asked:
            ++asked;
            break;
        case Outside::Gone:
            logInfo("playlists: \"%s\" was removed outside flipSID", it->playlist->name.c_str());
            if (playingPlaylist_ == it->id) {
                playingEntry_.reset();
                playingPlaylist_.clear();
                playOrder_.clearGap();
            }
            mainWindow_.playlistPanel().closePlaylist(it->id);
            it = playlists_.erase(it);
            ++removed;
            continue;
        }
        ++it;
    }
    std::size_t added = 0;
    for (const std::string& id : newFiles ? playlistIdsIn(playlistsFolder_) : std::vector<std::string>()) {
        const bool known = id == ui::likedPlaylistId || std::ranges::any_of(playlists_, [&](const PlaylistSlot& slot) {
            return fileIdOf(slot) == id;
        });
        if (known || id.ends_with(".renaming")) {
            continue;
        }
        PlaylistSlot slot;
        slot.id = id;
        for (int n = 2; slotOf(slot.id) != nullptr; ++n) {
            slot.id = id + "#" + std::to_string(n);
        }
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / fileio::pathFromUtf8(id + ".json"));
        slot.saved = readPlaylistFile(*slot.store);
        slot.stamp = stampOf(slot.store->path());
        slot.playlist = std::make_shared<const Playlist>(slot.saved);
        logInfo("playlists: \"%s\" (%s.json) was added outside flipSID, %zu entries", slot.playlist->name.c_str(),
                id.c_str(), slot.playlist->entries.size());
        const std::string newId = slot.id;
        playlists_.push_back(std::move(slot));
        expandWholeEntries(newId);
        ++added;
    }
    const bool liked = checkLikedFile();
    if (read + asked + removed + added == 0 && !liked) {
        return false;
    }
    std::string parts;
    const auto part = [&](std::size_t n, const char* what) {
        if (n != 0) {
            parts += (parts.empty() ? "" : ", ") + std::to_string(n) + " " + what;
        }
    };
    part(added, "added");
    part(read + (liked && !likedTheirs_ ? 1 : 0), "read again");
    part(removed, "removed");
    part(asked + (likedTheirs_ ? 1 : 0), "to decide on");
    showTimedNotice("Playlists changed outside flipSID: " + parts + ".");
    settingsChanged();
    scheduler_.requestFrame();
    return true;
}

void App::resolveOutsideChange(const ui::Commands::OutsideChange& c)
{
    using Choice = ui::Commands::OutsideChange::Choice;
    const char* what = c.choice == Choice::SaveAnyway ? "this session's kept"
                       : c.choice == Choice::UseFile  ? "the file's used"
                                                      : "both merged";
    if (c.playlist == ui::likedPlaylistId) {
        if (!likedTheirs_) {
            return;
        }
        LikedSongs theirs = std::move(*likedTheirs_);
        likedTheirs_.reset();
        const auto was = likedPlaylist();
        if (c.choice == Choice::UseFile) {
            liked_ = std::make_shared<const LikedSongs>(theirs);
        } else if (c.choice == Choice::Merge) {
            liked_ = std::make_shared<const LikedSongs>(mergeLikedSongs(savedLiked_, *liked_, theirs));
        }
        savedLiked_ = std::move(theirs); // what the file has: anything else is saved
        likedChanged(was);
        logInfo("liked songs: changed outside flipSID: %s", what);
    } else if (PlaylistSlot* slot = slotOf(c.playlist); slot != nullptr && (slot->theirs || slot->gone)) {
        logInfo("playlists: \"%s\" changed outside flipSID: %s", slot->playlist->name.c_str(), what);
        if (slot->gone) {
            slot->gone = false;
            if (c.choice == Choice::UseFile) {
                // Removed there: removed here too.
                ui::Commands remove;
                remove.deletePlaylist = slot->id;
                applyPlaylistCommands(remove);
                return;
            }
            slot->saved.name = "\x01"; // saved again
            slot->stamp.reset();
        } else {
            Playlist theirs = std::move(*slot->theirs);
            slot->theirs.reset();
            const Playlist base = slot->saved;
            slot->saved = theirs;
            if (c.choice == Choice::UseFile) {
                const auto oldOf = matchEntries(*slot->playlist, theirs);
                changePlaylist(slot->id, std::move(theirs), oldOf);
            } else if (c.choice == Choice::Merge) {
                Playlist merged = mergePlaylists(base, *slot->playlist, theirs);
                const auto oldOf = matchEntries(*slot->playlist, merged);
                changePlaylist(slot->id, std::move(merged), oldOf);
            }
        }
    }
    settingsChanged();
    scheduler_.requestFrame();
}

Playlist App::readPlaylistFile(PlaylistStore& store)
{
    PlaylistStore::Status status{};
    PlaylistRead read = store.load(&status);
    const std::string name = fileio::utf8FromPath(store.path());
    if (status == PlaylistStore::Status::Corrupt) {
        logWarn("playlists: %s isn't a playlist; it's kept as an empty one", name.c_str());
    } else if (status == PlaylistStore::Status::Unreadable) {
        logWarn("playlists: %s can't be read; not saving it this session", name.c_str());
    }
    for (const std::string& note : read.notes) {
        logWarn("playlists: %s: %s", name.c_str(), note.c_str());
    }
    return std::move(read.playlist);
}

void App::reloadPlaylists()
{
    if (playlistsFolder_.empty()) {
        return;
    }
    std::size_t added = 0;
    std::size_t changed = 0;
    std::size_t removed = 0;
    // Gone: a file that was there (one made this session but not saved yet has none).
    for (auto it = playlists_.begin(); it != playlists_.end();) {
        std::error_code error;
        const bool saved = it->saved.name != "\x01";
        if (it->store && saved && !std::filesystem::exists(it->store->path(), error)) {
            logInfo("playlists: \"%s\" (%s) is gone from the folder", it->playlist->name.c_str(),
                    fileio::utf8FromPath(it->store->path().filename()).c_str());
            if (playingPlaylist_ == it->id) {
                // What plays goes on, but nothing follows it.
                playingEntry_.reset();
                playingPlaylist_.clear();
                playOrder_.clearGap();
            }
            mainWindow_.playlistPanel().closePlaylist(it->id);
            it = playlists_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    // Changed: what the file has isn't what was last read or written. This session's
    // edits that weren't saved yet stay when the file is as it was.
    for (PlaylistSlot& slot : playlists_) {
        std::error_code error;
        if (!slot.store || !std::filesystem::exists(slot.store->path(), error)) {
            continue;
        }
        Playlist onDisk = readPlaylistFile(*slot.store);
        slot.stamp = stampOf(slot.store->path());
        slot.gone = false;
        if (onDisk == slot.saved && !slot.theirs) {
            continue;
        }
        slot.theirs.reset();
        logInfo("playlists: \"%s\" changed on disk: read again, %zu entries", onDisk.name.c_str(),
                onDisk.entries.size());
        const auto oldOf = matchEntries(*slot.playlist, onDisk);
        slot.saved = onDisk;
        changePlaylist(slot.id, std::move(onDisk), oldOf);
        ++changed;
    }
    // New: files no playlist has.
    for (const std::string& id : playlistIdsIn(playlistsFolder_)) {
        const bool known = id == ui::likedPlaylistId || std::ranges::any_of(playlists_, [&](const PlaylistSlot& slot) {
            return fileIdOf(slot) == id;
        });
        if (known) {
            continue;
        }
        PlaylistSlot slot;
        // Its file's name, unless a renamed playlist still has that id this session.
        slot.id = id;
        for (int n = 2; slotOf(slot.id) != nullptr; ++n) {
            slot.id = id + "#" + std::to_string(n);
        }
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / fileio::pathFromUtf8(id + ".json"));
        slot.saved = readPlaylistFile(*slot.store);
        slot.stamp = stampOf(slot.store->path());
        slot.playlist = std::make_shared<const Playlist>(slot.saved);
        logInfo("playlists: \"%s\" (%s.json) is new in the folder, %zu entries", slot.playlist->name.c_str(),
                id.c_str(), slot.playlist->entries.size());
        const std::string newId = slot.id;
        playlists_.push_back(std::move(slot));
        expandWholeEntries(newId);
        ++added;
    }
    const bool likedChangedOnDisk = reloadLiked();
    likedTheirs_.reset();
    logInfo("playlists: reloaded from disk: %zu new, %zu changed, %zu gone%s", added, changed, removed,
            likedChangedOnDisk ? ", Liked Songs changed" : "");
    std::string notice = "Playlists reloaded";
    if (added + changed + removed == 0 && !likedChangedOnDisk) {
        notice += ": nothing had changed.";
    } else {
        std::string parts;
        const auto part = [&](std::size_t n, const char* what) {
            if (n != 0) {
                parts += (parts.empty() ? "" : ", ") + std::to_string(n) + " " + what;
            }
        };
        part(added, "new");
        part(changed, "changed");
        part(removed, "gone");
        if (likedChangedOnDisk) {
            parts += parts.empty() ? "Liked Songs changed" : ", Liked Songs changed";
        }
        notice += ": " + parts + ".";
    }
    showTimedNotice(std::move(notice));
    settingsChanged();
    scheduler_.requestFrame();
}

std::optional<std::size_t> App::stoppedAt(const std::string& fileId, const Playlist& playlist) const
{
    const auto it = settings_.playlistPlaces.find(fileId);
    if (it == settings_.playlistPlaces.end()) {
        return std::nullopt;
    }
    const auto md5 = library::Md5::fromHex(it->second.md5);
    return md5 ? findEntryNear(playlist, *md5, it->second.subtune, it->second.row) : std::nullopt;
}

std::string App::fileIdOf(const PlaylistSlot& slot)
{
    return slot.store ? fileio::utf8FromPath(slot.store->path().stem()) : slot.id;
}

bool App::playlistIdTaken(const std::string& folded, const PlaylistSlot* except)
{
    if (folded == ui::likedPlaylistId) {
        return true; // Liked Songs' file
    }
    for (const PlaylistSlot& slot : playlists_) {
        if (&slot != except &&
            (foldPlaylistId(slot.id) == folded || foldPlaylistId(fileIdOf(slot)) == folded)) {
            return true;
        }
    }
    // A file nobody has read yet, or one put there since.
    for (const std::string& id : playlistIdsIn(playlistsFolder_)) {
        if (foldPlaylistId(id) == folded && (except == nullptr || id != fileIdOf(*except))) {
            return true;
        }
    }
    return false;
}

bool App::renameFile(PlaylistSlot& slot)
{
    const std::string now = fileIdOf(slot);
    const std::string wanted = uniquePlaylistFileStem(
        slot.playlist->name, [&](const std::string& folded) { return playlistIdTaken(folded, &slot); });
    if (!slot.store || wanted == now) {
        return false;
    }
    std::string error;
    if (!slot.store->rename(playlistsFolder_ / fileio::pathFromUtf8(wanted + ".json"), error)) {
        logWarn("playlists: couldn't rename %s.json to %s.json: %s; it keeps its file's name", now.c_str(),
                wanted.c_str(), error.c_str());
        return false;
    }
    logInfo("playlists: %s.json renamed %s.json", now.c_str(), wanted.c_str());
    slot.stamp = stampOf(slot.store->path());
    if (const auto place = settings_.playlistPlaces.extract(now)) {
        settings_.playlistPlaces[wanted] = place.mapped();
        settingsChanged();
    }
    return true;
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
        const auto playing = playingEntry_;
        followPlaying(oldOf);
        playOrder_.update(oldOf, playingEntry_, playing && !playingEntry_ ? playing : std::nullopt);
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
    Playlist playlist;
    playlist.name = uniquePlaylistName(name, names);
    if (playlistsFolder_.empty()) {
        slot.id = newPlaylistId(ids);
    } else {
        // Its file is named after it (#363); the id is that name for the session.
        slot.id = uniquePlaylistFileStem(playlist.name, [&](const std::string& folded) {
            return playlistIdTaken(folded, nullptr);
        });
        slot.store = std::make_unique<PlaylistStore>(playlistsFolder_ / fileio::pathFromUtf8(slot.id + ".json"));
    }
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
        // Not over a file changed outside flipSID (#367): the user is asked first.
        if (!slot.theirs && !slot.gone) {
            checkPlaylistFile(slot);
        }
        if (slot.theirs || slot.gone) {
            if (quitting_) {
                // Never asked: this session's playlist is kept beside the file, as a copy.
                const std::string copy = uniquePlaylistFileStem(
                    slot.playlist->name + " (unsaved)",
                    [&](const std::string& folded) { return playlistIdTaken(folded, nullptr); });
                PlaylistStore store(playlistsFolder_ / fileio::pathFromUtf8(copy + ".json"));
                std::string error;
                if (store.save(*slot.playlist, error)) {
                    logWarn("playlists: \"%s\" changed outside flipSID and wasn't decided on: this "
                            "session's kept as %s.json", slot.playlist->name.c_str(), copy.c_str());
                } else {
                    logError("playlists: couldn't keep \"%s\" as %s.json: %s", slot.playlist->name.c_str(),
                             copy.c_str(), error.c_str());
                }
            }
            continue;
        }
        std::string error;
        std::error_code made;
        std::filesystem::create_directories(playlistsFolder_, made);
        if (slot.store->save(*slot.playlist, error)) {
            slot.saved = *slot.playlist;
            slot.stamp = stampOf(slot.store->path());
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
    // The playing entry, gone: what plays goes on, and the play order keeps its place.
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
        const auto playing = playingEntry_;
        followPlaying(oldOf);
        // Removed while it plays: it plays to its end, then the playlist goes on from its
        // place (#373).
        playOrder_.update(oldOf, playingEntry_, playing && !playingEntry_ ? playing : std::nullopt);
        // What the playing entry has of its own may be new, or gone (#320, #158).
        if (playingList_ == ui::PlayList::Playlist && playingEntry_ &&
            *playingEntry_ < slot->playlist->entries.size()) {
            setEntryOverrides(entryOverridesOf(slot->playlist->entries[*playingEntry_]));
        }
    }
    settingsChanged();
    scheduler_.requestFrame();
}

void App::rebaseCollectionFiles(const std::string& root)
{
    // Where the collection was: the folders the setting had (a copied settings.json's), and
    // what the files themselves say (an M3U from another computer's "E:\HVSC\...").
    std::vector<std::string> former = hvscFolders_;
    const auto learn = [&](const std::string& hvscPath, const std::string& file) {
        if (auto was = collectionRootOf(hvscPath, file); was && std::ranges::find(former, *was) == former.end()) {
            former.push_back(std::move(*was));
        }
    };
    for (const PlaylistSlot& slot : playlists_) {
        for (const PlaylistEntry& entry : slot.playlist->entries) {
            learn(entry.hvscPath, entry.file);
        }
    }
    for (const LikedSong& song : liked_->songs()) {
        learn(song.hvscPath, song.file);
    }
    std::size_t moved = 0;
    for (PlaylistSlot& slot : playlists_) {
        Playlist playlist = *slot.playlist;
        if (const std::size_t changed = flipsid::rebaseCollectionFiles(playlist, former, root); changed != 0) {
            moved += changed;
            std::vector<std::optional<std::size_t>> same(playlist.entries.size());
            for (std::size_t i = 0; i < same.size(); ++i) {
                same[i] = i;
            }
            changePlaylist(slot.id, std::move(playlist), same);
        }
    }
    LikedSongs liked = *liked_;
    if (const std::size_t changed = liked.rebaseCollectionFiles(former, root); changed != 0) {
        moved += changed;
        const auto was = likedPlaylist();
        liked_ = std::make_shared<const LikedSongs>(std::move(liked));
        likedChanged(was);
        settingsChanged();
    }
    if (moved != 0) {
        logInfo("playlists: the files of %zu entr%s point into the collection's folder %s now", moved,
                moved == 1 ? "y" : "ies", root.c_str());
    }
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

void App::playEntry(const std::string& id, std::size_t row, bool byHand, int onward)
{
    skipAt_.reset(); // whatever plays now, it isn't the skip's business any more
    const auto playlist = playlistOf(id);
    if (!playlist || row >= playlist->entries.size()) {
        return;
    }
    std::string file = entryFile(playlist->entries[row]);
    if (file.empty()) {
        logWarn("playlists: %s entry %zu (%s) has no file to play", id.c_str(), row + 1,
                playlist->entries[row].md5.hex().c_str());
        // Moving on: past it, along the order, to one that has a file; a lap at most. The
        // order is the playing playlist's, which is where the playlist moves on in.
        std::size_t passed = 1;
        if (!byHand && id == playingPlaylist_) {
            std::optional<std::size_t> to = row;
            for (std::size_t n = 0; n < playlist->entries.size() && file.empty(); ++n) {
                to = playOrder_.skip(*to, onward, settings_.playModes.repeat);
                if (!to) {
                    break; // the end of the playlist, without Repeat All
                }
                file = entryFile(playlist->entries[*to]);
                if (!file.empty()) {
                    row = *to;
                } else {
                    ++passed;
                }
            }
        }
        if (file.empty()) {
            notice_ = byHand ? "That playlist entry isn't in the collection, and its file isn't known."
                             : "No playlist entry that way has a file to play.";
            scheduler_.requestFrame();
            return;
        }
        logInfo("playlists: passed %zu entr%s without a file", passed, passed == 1 ? "y" : "ies");
    }
    const PlaylistEntry& entry = playlist->entries[row];
    logInfo("playlists: playing \"%s\" entry %zu of %zu", playlist->name.c_str(), row + 1,
            playlist->entries.size());
    nextEntryOverrides_ = entryOverridesOf(entry);
    openFile(file, "playlist", static_cast<int>(entry.subtune), false);
    // After openFile(), which says the library.
    const bool samePlaylist = playingPlaylist_ == id;
    playingList_ = ui::PlayList::Playlist;
    playingPlaylist_ = id;
    playingEntry_ = row;
    // While the tune loads: it starts on the entry's SID (#315).
    refreshSidOutChoices();
    playOrder_.clearGap();
    // Where listening stopped, for the next start (#371).
    const PlaylistSlot* slot = slotOf(id);
    settings_.playlistPlaces[slot != nullptr ? fileIdOf(*slot) : id] =
        Settings::PlaylistPlace{entry.md5.hex(), entry.subtune, static_cast<std::uint32_t>(row)};
    settingsChanged();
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
    // A removed playing entry still plays from the playlist (#373).
    const bool fromPlaylist =
        playingList_ == ui::PlayList::Playlist && (playingEntry_.has_value() || playOrder_.hasGap());
    // An entry that couldn't play (a BASIC tune without ROMs, a file that's gone or broken)
    // or that stopped on an error: its error stays up in the status bar for a while, then
    // the playlist goes on. One that didn't load is passed even while the tune before it
    // plays on: a failed load leaves a playing tune playing (#562).
    if (s.errorCount != errorsSeen_) {
        errorsSeen_ = s.errorCount;
        const bool loadFailed = s.failedLoads != failedLoadsSeen_;
        failedLoadsSeen_ = s.failedLoads;
        if (fromPlaylist && (loadFailed || s.state != PlayState::Playing) &&
            !settings_.playModes.stopAfterCurrent) {
            skipFailedLoad_ = loadFailed;
            skipAt_ = std::chrono::steady_clock::now() + playlistErrorPause;
            scheduler_.requestFrameAt(*skipAt_);
            logInfo("playlist: entry %zu didn't play; going on in %lld s", playingEntry_.value_or(0) + 1,
                    static_cast<long long>(
                        std::chrono::duration_cast<std::chrono::seconds>(playlistErrorPause).count()));
        }
    }
    if (skipAt_ && std::chrono::steady_clock::now() >= *skipAt_) {
        skipAt_.reset();
        if (fromPlaylist && (skipFailedLoad_ || s.state != PlayState::Playing)) {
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
    const auto next = playingEntry_ ? playOrder_.next(*playingEntry_, settings_.playModes.repeat)
                                    : playOrder_.fromGap(1, settings_.playModes.repeat);
    if (next) {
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

std::vector<bool> App::addEntries(const std::string& id, std::vector<PlaylistEntry> entries,
                                  std::optional<std::size_t> before, bool play)
{
    std::vector<bool> added(entries.size(), true);
    if (entries.empty()) {
        return added;
    }
    if (id == ui::likedPlaylistId) {
        // Liked Songs: liking them, in their order, where they were dropped (no place: on
        // top, as the newest). A whole tune gives its start subtune.
        std::vector<ui::LikeRequest> likes;
        for (const PlaylistEntry& entry : entries) {
            const std::uint32_t subtune = entry.subtune != 0 ? entry.subtune : 1;
            likes.push_back(ui::LikeRequest{entry.md5, subtune, true, entry.file});
        }
        applyLikes(likes, before);
        return added;
    }
    const auto current = playlistOf(id);
    if (!current) {
        return std::vector<bool>(entries.size(), false);
    }
    Playlist playlist = *current;
    if (settings_.noDuplicates) {
        added = newEntries(playlist, entries);
        const auto already = static_cast<std::size_t>(std::count(added.begin(), added.end(), false));
        if (already == entries.size()) {
            // Nothing to do but say so; Play plays the one that's there.
            logInfo("playlists: \"%s\": %zu entries already there, none added", playlist.name.c_str(), already);
            showTimedNotice(already == 1 ? "Already in \"" + playlist.name + "\": not added again."
                                         : "All " + std::to_string(already) + " are already in \"" + playlist.name +
                                               "\": none added.",
                            shortNoticeTime, true);
            if (play) {
                if (const auto row = findEntryNear(playlist, entries.front().md5, entries.front().subtune, 0)) {
                    playEntry(id, *row);
                }
            }
            return added;
        }
        if (already != 0) {
            std::vector<PlaylistEntry> fresh;
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (added[i]) {
                    fresh.push_back(std::move(entries[i]));
                }
            }
            entries = std::move(fresh);
            showTimedNotice("Added " + std::to_string(entries.size()) + " to \"" + playlist.name + "\"; " +
                                std::to_string(already) + (already == 1 ? " was" : " were") + " already there.",
                            shortNoticeTime, true);
        }
    }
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
    std::vector<std::size_t> rows(count);
    for (std::size_t i = 0; i < count; ++i) {
        rows[i] = at + i;
    }
    mainWindow_.playlistPanel().showAdded(id, std::move(rows), at + count - 1);
    if (play) {
        playEntry(id, at);
    }
    return added;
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

void App::setMarker(const ui::Commands::SetMarker& c)
{
    const auto current = playlistOf(c.playlist);
    if (!current) {
        return;
    }
    std::size_t changed = 0;
    if (c.playlist == ui::likedPlaylistId) {
        // Kept with the liked song, in its file.
        LikedSongs liked = *liked_;
        for (const std::size_t row : c.rows) {
            if (row < current->entries.size()) {
                const PlaylistEntry& entry = current->entries[row];
                changed += liked.setMarker(entry.md5, entry.subtune, c.marker) ? 1 : 0;
            }
        }
        if (changed != 0) {
            const auto was = likedPlaylist();
            liked_ = std::make_shared<const LikedSongs>(std::move(liked));
            likedChanged(was);
        }
    } else {
        Playlist playlist = *current;
        for (const std::size_t row : c.rows) {
            if (row < playlist.entries.size() && playlist.entries[row].marker != c.marker) {
                playlist.entries[row].marker = c.marker;
                ++changed;
            }
        }
        if (changed != 0) {
            std::vector<std::optional<std::size_t>> same(playlist.entries.size());
            for (std::size_t i = 0; i < same.size(); ++i) {
                same[i] = i;
            }
            changePlaylist(c.playlist, std::move(playlist), same);
        }
    }
    if (changed != 0) {
        logInfo("playlists: \"%s\": %zu entr%s marked %s", current->name.c_str(), changed, changed == 1 ? "y" : "ies",
                c.marker.empty() ? "with nothing" : c.marker.c_str());
        settingsChanged();
        scheduler_.requestFrame();
    }
}

void App::applyPlaylistCommands(const ui::Commands& c)
{
    if (c.reloadPlaylists) {
        reloadPlaylists();
    }
    if (c.outsideChange) {
        resolveOutsideChange(*c.outsideChange);
    }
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
            const std::vector<bool> added = addEntries(t.to, std::move(entries), std::nullopt, false);
            if (t.move) {
                // Those the other playlist had already stay where they were (#402).
                std::vector<std::size_t> moved;
                std::size_t i = 0;
                for (const std::size_t row : t.rows) {
                    if (row < from->entries.size()) {
                        if (added[i++]) {
                            moved.push_back(row);
                        }
                    }
                }
                removeEntries(t.from, moved);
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
            renameFile(*slot); // its id stays for the session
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
            settings_.playlistPlaces.erase(fileIdOf(*it));
            if (it->store) {
                std::error_code error;
                std::filesystem::remove(it->store->path(), error);
            }
            if (playingPlaylist_ == it->id) {
                // What plays goes on, but nothing follows it.
                playingEntry_.reset();
                playingPlaylist_.clear();
                playOrder_.clearGap();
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
    if (c.setEntryLength && c.setEntryLength->playlist != ui::likedPlaylistId) {
        if (const auto current = playlistOf(c.setEntryLength->playlist)) {
            Playlist playlist = *current;
            std::size_t changed = 0;
            for (const std::size_t row : c.setEntryLength->rows) {
                // A whole tune has a length per subtune: not one of its own.
                if (row >= playlist.entries.size() || playlist.entries[row].subtune == 0) {
                    continue;
                }
                PlaylistEntry& entry = playlist.entries[row];
                // The length it plays for anyway is no override (user decision 2026-10-11).
                std::optional<std::uint32_t> ms = c.setEntryLength->ms;
                if (ms && ms == lengthEverywhere(entry.md5, entry.subtune, true)) {
                    ms.reset();
                }
                if (entry.lengthMs != ms) {
                    entry.lengthMs = ms;
                    ++changed;
                }
            }
            if (changed != 0) {
                logInfo("playlists: \"%s\": %zu entr%s %s", current->name.c_str(), changed,
                        changed == 1 ? "y" : "ies",
                        c.setEntryLength->ms
                            ? ("plays " + std::to_string(*c.setEntryLength->ms) + " ms here").c_str()
                            : "back to the tune's own length");
                std::vector<std::optional<std::size_t>> same(playlist.entries.size());
                for (std::size_t i = 0; i < same.size(); ++i) {
                    same[i] = i;
                }
                changePlaylist(c.setEntryLength->playlist, std::move(playlist), same);
            }
        }
    }
    if (c.setEntrySound && c.setEntrySound->playlist != ui::likedPlaylistId) {
        if (const auto current = playlistOf(c.setEntrySound->playlist)) {
            Playlist playlist = *current;
            std::size_t changed = 0;
            const bool onlySids = !c.setEntrySound->chip && !c.setEntrySound->profile;
            for (const std::size_t row : c.setEntrySound->rows) {
                if (row >= playlist.entries.size()) {
                    continue;
                }
                PlaylistEntry& entry = playlist.entries[row];
                const PlaylistEntry before = entry;
                if (c.setEntrySound->sids) {
                    entry.sids = *c.setEntrySound->sids;
                }
                // A whole tune has no chip or profile of its own, but may have SIDs (#315).
                if (entry.subtune == 0) {
                    changed += entry != before ? 1 : 0;
                    continue;
                }
                entry.chip = c.setEntrySound->chip.value_or(entry.chip);
                entry.profile = c.setEntrySound->profile.value_or(entry.profile);
                // The chip it plays as anyway is no override.
                if (entry.profile.empty()) {
                    entry.chip = chipOverride(entry.chip, entryBaseChip(headerChipOf(entry.md5),
                                                                        tuneOverrides_->find(entry.md5)));
                }
                changed += entry != before ? 1 : 0;
            }
            if (changed != 0 && onlySids) {
                logInfo("playlists: \"%s\": %zu entr%s: SIDs %s", current->name.c_str(), changed,
                        changed == 1 ? "y" : "ies", c.setEntrySound->sids->empty() ? "automatic" : "chosen");
            } else if (changed != 0) {
                logInfo("playlists: \"%s\": %zu entr%s: chip %s, profile %s", current->name.c_str(),
                        changed, changed == 1 ? "y" : "ies",
                        !c.setEntrySound->chip ? "as it was"
                        : *c.setEntrySound->chip == 0 ? "the tune's"
                                                      : std::string(chipOverrideName(*c.setEntrySound->chip)).c_str(),
                        !c.setEntrySound->profile ? "as it was"
                        : c.setEntrySound->profile->empty() ? "none"
                                                            : c.setEntrySound->profile->c_str());
                std::vector<std::optional<std::size_t>> same(playlist.entries.size());
                for (std::size_t i = 0; i < same.size(); ++i) {
                    same[i] = i;
                }
                changePlaylist(c.setEntrySound->playlist, std::move(playlist), same);
            }
        }
    }
    if (c.setMarker) {
        setMarker(*c.setMarker);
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
        logInfo("playlist: shuffle %s, repeat %s, stop after the entry %s, all subtunes %s, just songs %s",
                c.playModes->shuffle ? "on" : "off",
                c.playModes->repeat == RepeatMode::All   ? "all"
                : c.playModes->repeat == RepeatMode::One ? "one"
                                                         : "off",
                c.playModes->stopAfterCurrent ? "on" : "off", c.playModes->allSubtunes ? "on" : "off",
                c.playModes->justSongs ? "on" : "off");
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
        } else if (was.justSongs != settings_.playModes.justSongs) {
            applySongEnd();
        }
        scheduler_.requestFrame();
    }
    if ((c.nextEntry || c.previousEntry) && (playingEntry_ || playOrder_.hasGap())) {
        const int step = c.nextEntry ? 1 : -1;
        if (const auto to = playingEntry_ ? playOrder_.skip(*playingEntry_, step, settings_.playModes.repeat)
                                          : playOrder_.fromGap(step, settings_.playModes.repeat)) {
            ++entrySteps_;
            playEntry(playingPlaylist_, *to, false, step);
        }
    }
}

void App::dropFiles(const std::vector<std::string>& paths, bool onPlaylist,
                    std::optional<std::size_t> before, std::optional<std::pair<float, float>> at)
{
    if (!onPlaylist && paths.size() == 1) {
        std::error_code error;
        std::filesystem::path path;
        try {
            path = fileio::pathFromUtf8(paths.front());
        } catch (const std::exception&) {
            return;
        }
        // A playlist file is imported and a folder added, wherever they're dropped. Any other
        // file is opened: one that isn't a tune shows the player's error.
        if (!isPlaylistFile(path) && !std::filesystem::is_directory(path, error)) {
            openFile(paths.front(), "drop", 0);
            return;
        }
    }
    addFilesToPlaylist(paths, !onPlaylist, onPlaylist ? before : std::nullopt, at);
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

    const auto index = library_ ? library_->index() : nullptr;
    std::vector<ui::WholeTune> tunes;
    std::size_t skipped = 0;
    for (const std::filesystem::path& file : files) {
        if (auto tune = ui::wholeTuneFromFile(index.get(), file)) {
            // "Tune.10.sid": the file's name already says which subtune (#208). The name
            // dropped, not the collection's that a copy is added as (#351).
            if (const auto named = subtuneFromFileName(fileio::utf8FromPath(file));
                named && *named >= 1 && *named <= tune->songs) {
                tune->named = *named;
            }
            tunes.push_back(std::move(*tune));
        } else {
            ++skipped; // unreadable, or not a SID tune
        }
    }
    logInfo("playlist: %zu dropped files in %.0f ms%s", tunes.size(),
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
            skipped != 0 ? (", " + std::to_string(skipped) + " skipped (not SID tunes)").c_str() : "");
    const bool several = std::ranges::any_of(tunes, [](const ui::WholeTune& t) {
        return t.songs > 1 && t.named == 0;
    });
    if (several) {
        // Tunes with several subtunes: which of them is the user's to say.
        mainWindow_.playlistPanel().askHowToAdd(std::move(tunes), before, play, at);
        // Not one frame: ImGui hides a popup on the frame it opens, to measure it, so one
        // frame left the menu unseen until the next event, a mouse move (#351).
        scheduler_.noteInput();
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
        if (isJsonFile(file)) {
            // flipSID's own (#365): as it is, overrides and all. A liked songs file of before
            // 2026-10-24 ("songs") becomes a playlist of its songs.
            PlaylistRead read;
            const bool parsed = parsePlaylist(text, read);
            for (const std::string& note : read.notes) {
                logWarn("playlists: import of %s: %s", utf8.c_str(), note.c_str());
            }
            if (LikedSongsRead liked; parsed && read.playlist.entries.empty() && parseLikedSongs(text, liked)) {
                read.playlist.name = likedSongsName;
                for (const LikedSong& song : liked.liked.songs()) {
                    read.playlist.entries.push_back(ui::playlistEntry(song, index.get()));
                }
            }
            if (!parsed || read.playlist.entries.empty()) {
                logWarn("playlists: nothing imported from %s (%s)", utf8.c_str(),
                        parsed ? "no entries" : "not a flipSID playlist");
                failed = fileio::utf8FromPath(file.filename()) +
                         (parsed ? " has no entries" : " isn't a flipSID playlist");
                continue;
            }
            logInfo("playlists: import of %s: %zu entries", utf8.c_str(), read.playlist.entries.size());
            entryCount += read.playlist.entries.size();
            const std::string id = createPlaylist(read.playlist.name, std::move(read.playlist.entries), made == 0);
            expandWholeEntries(id);
            if (const auto playlist = playlistOf(id)) {
                lastName = playlist->name;
            }
            ++made;
            continue;
        }
        const M3u m3u = parseM3u(text);
        ui::M3uImport imported = ui::entriesFromM3u(m3u, index.get(), file.parent_path());
        for (const std::string& path : imported.notFound) {
            logWarn("playlists: import of %s: %s not found", utf8.c_str(), path.c_str());
        }
        for (const ui::M3uImport::BadSubtune& bad : imported.badSubtunes) {
            logWarn("playlists: import of %s: %s has no subtune %u, its start subtune instead",
                    utf8.c_str(), bad.path.c_str(), bad.subtune);
        }
        std::vector<PlaylistEntry> entries = std::move(imported.entries);
        const std::size_t notFound = imported.notFound.size();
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

void App::askExportPlaylist(const std::string& id, bool fullPaths, bool json)
{
    const std::string which = id.empty() ? mainWindow_.playlistPanel().activePlaylist() : id;
    const auto playlist = playlistOf(which);
    if (!playlist || playlist->entries.empty()) {
        showTimedNotice(playlist ? "Nothing to export: \"" + playlist->name + "\" is empty."
                                 : "Nothing to export: no playlist is open.");
        return;
    }
    static const SDL_DialogFileFilter m3uFilters[] = {
        {"M3U playlist", "m3u;m3u8"},
        {"All files", "*"},
    };
    static const SDL_DialogFileFilter jsonFilters[] = {
        {"flipSID playlist", "json"},
        {"All files", "*"},
    };
    exporting_ = ui::Commands::ExportPlaylist{which, fullPaths, json};
    showFileDialog(std::nullopt, false, json ? jsonFilters : m3uFilters, 2,
                   dialogFolder(lastDirectory_) + playlistFileName(playlist->name) + (json ? ".json" : ".m3u"),
                   DialogUse::ExportPlaylist);
}

void App::writePlaylistFile(const std::string& id, bool fullPaths, const std::string& file, bool json)
{
    const auto playlist = playlistOf(id);
    if (!playlist) {
        logWarn("playlists: export: no playlist %s", id.c_str());
        return;
    }
    std::filesystem::path path;
    try {
        path = fileio::pathFromUtf8(file);
    } catch (const std::exception&) {
        showTimedNotice("The playlist wasn't exported: the file's name isn't valid.");
        return;
    }
    // A dialog that doesn't add the extension itself (GTK's) gives the name as typed.
    if (!path.has_extension()) {
        path += json ? ".json" : ".m3u";
    }
    if (json) {
        // As it's saved, and what Import Playlist reads back, but without this computer's
        // files for the tunes the collection has (an HVSC path finds them anywhere).
        std::string text;
        if (id == ui::likedPlaylistId) {
            LikedSongs shared = *liked_;
            shared.dropCollectionFiles();
            text = serializeLikedSongs(shared);
        } else {
            Playlist shared = *playlist;
            dropCollectionFiles(shared);
            text = serializePlaylist(shared);
        }
        std::string error;
        if (text.empty() || !fileio::writeFileAtomically(path, text, error)) {
            logError("playlists: export of \"%s\" to %s failed: %s", playlist->name.c_str(),
                     fileio::utf8FromPath(path).c_str(), error.c_str());
            showTimedNotice("The playlist wasn't exported: " + (error.empty() ? std::string("out of memory") : error));
            return;
        }
        logInfo("playlists: \"%s\" exported to %s as flipSID's own file: %zu entries", playlist->name.c_str(),
                fileio::utf8FromPath(path).c_str(), playlist->entries.size());
        showTimedNotice("Exported \"" + playlist->name + "\" to " + fileio::utf8FromPath(path.filename()) + ": " +
                        std::to_string(playlist->entries.size()) +
                        (playlist->entries.size() == 1 ? " entry." : " entries."));
        return;
    }

    const auto index = library_ ? library_->index() : nullptr;
    const ui::M3uExport exported = ui::tracksForM3u(*playlist, index.get(), fullPaths);
    const std::vector<M3uTrack>& tracks = exported.tracks;
    const std::size_t pathless = exported.pathless;

    const std::string shown = fileio::utf8FromPath(path.filename());
    std::string error;
    if (tracks.empty()) {
        showTimedNotice("Nothing to export: \"" + playlist->name + "\" has no tunes with a path.");
        return;
    }
    if (!fileio::writeFileAtomically(path, serializeM3u(playlist->name, tracks), error)) {
        logError("playlists: export of \"%s\" to %s failed: %s", playlist->name.c_str(),
                 fileio::utf8FromPath(path).c_str(), error.c_str());
        showTimedNotice("The playlist wasn't exported: " + error);
        return;
    }
    logInfo("playlists: \"%s\" exported to %s (%s paths): %zu entries, %zu without a path left out",
            playlist->name.c_str(), fileio::utf8FromPath(path).c_str(),
            fullPaths ? "full" : "collection", tracks.size(), pathless);
    std::string notice = "Exported \"" + playlist->name + "\" to " + shown + ": " +
                         std::to_string(tracks.size()) + (tracks.size() == 1 ? " entry" : " entries");
    if (pathless != 0) {
        notice += ", " + std::to_string(pathless) + " without a path left out";
    }
    showTimedNotice(notice + ".");
}

} // namespace flipsid
