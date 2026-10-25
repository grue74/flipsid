// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's side of Liked Songs (app.h, DESIGN §4.4): playlists/liked.json in the
// settings directory, loaded with the settings and saved with them, and the panels' likes.

#include "app.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <exception>
#include <filesystem>
#include <utility>

namespace flipsid {

void App::loadLiked(const std::string& prefDir)
{
    if (prefDir.empty()) {
        return; // loadSettings() said nothing is saved
    }
    std::filesystem::path pref;
    try {
        pref = fileio::pathFromUtf8(prefDir);
    } catch (const std::exception&) {
        logWarn("liked songs: the settings directory's name isn't UTF-8; not saving them");
        return;
    }
    // A playlist's file among the playlists since 2026-10-24 (#363): liked.json beside
    // settings.json moves there, once.
    std::filesystem::path file = pref / "playlists" / "liked.json";
    std::error_code error;
    bool moved = false;
    if (const std::filesystem::path old = pref / "liked.json"; std::filesystem::is_regular_file(old, error)) {
        if (std::filesystem::exists(file, error)) {
            logWarn("liked songs: %s is there too; %s is used, the other left as it is",
                    fileio::utf8FromPath(old).c_str(), fileio::utf8FromPath(file).c_str());
        } else {
            std::filesystem::create_directories(file.parent_path(), error);
            std::filesystem::rename(old, file, error);
            if (error) {
                logWarn("liked songs: couldn't move liked.json into playlists/: %s; using it where it is",
                        error.message().c_str());
                file = old;
            } else {
                logInfo("liked songs: liked.json moved to %s", fileio::utf8FromPath(file).c_str());
                moved = true;
            }
        }
    }
    likedStore_ = std::make_unique<LikedSongsStore>(std::move(file));
    LikedSongsStore::Status status{};
    LikedSongsRead read = likedStore_->load(&status);
    const std::string name = fileio::utf8FromPath(likedStore_->path());
    switch (status) {
    case LikedSongsStore::Status::Loaded:
        logInfo("liked songs: %zu, from %s", read.liked.songs().size(), name.c_str());
        break;
    case LikedSongsStore::Status::Missing:
        break;
    case LikedSongsStore::Status::Corrupt:
        logWarn("liked songs: %s isn't a liked songs file; starting empty", name.c_str());
        break;
    case LikedSongsStore::Status::Unreadable:
        logWarn("liked songs: %s can't be read; not saving them this session", name.c_str());
        break;
    }
    for (const std::string& note : read.notes) {
        logWarn("liked songs: %s", note.c_str());
    }
    // Moved: saved in a playlist's form at once, so it can be shared as one.
    savedLiked_ = moved ? LikedSongs{} : read.liked;
    likedStamp_ = stampOf(likedStore_->path());
    liked_ = std::make_shared<const LikedSongs>(std::move(read.liked));
}

bool App::reloadLiked()
{
    if (!likedStore_) {
        return false;
    }
    std::error_code error;
    LikedSongs onDisk;
    if (std::filesystem::exists(likedStore_->path(), error)) {
        LikedSongsRead read = likedStore_->load();
        for (const std::string& note : read.notes) {
            logWarn("liked songs: %s", note.c_str());
        }
        onDisk = std::move(read.liked);
    }
    likedStamp_ = stampOf(likedStore_->path());
    if (onDisk == savedLiked_ && !likedTheirs_) {
        return false;
    }
    likedTheirs_.reset();
    logInfo("liked songs: changed on disk: read again, %zu", onDisk.songs().size());
    const auto was = likedPlaylist();
    savedLiked_ = onDisk;
    liked_ = std::make_shared<const LikedSongs>(std::move(onDisk));
    likedChanged(was);
    return true;
}

bool App::checkLikedFile()
{
    if (!likedStore_ || likedTheirs_) {
        return false;
    }
    const auto stamp = stampOf(likedStore_->path());
    if (stamp == likedStamp_ || (!stamp && !likedStamp_)) {
        return false;
    }
    LikedSongs onDisk;
    if (stamp) {
        LikedSongsRead read = likedStore_->load();
        onDisk = std::move(read.liked);
    }
    likedStamp_ = stamp;
    if (onDisk == savedLiked_) {
        return false;
    }
    if (*liked_ == savedLiked_) {
        logInfo("liked songs: changed outside flipSID: read again, %zu", onDisk.songs().size());
        const auto was = likedPlaylist();
        savedLiked_ = onDisk;
        liked_ = std::make_shared<const LikedSongs>(std::move(onDisk));
        likedChanged(was);
    } else {
        logWarn("liked songs: changed outside flipSID while there are likes here; asking");
        likedTheirs_ = std::move(onDisk);
        mainWindow_.playlistPanel().openPlaylist(std::string(ui::likedPlaylistId));
    }
    scheduler_.requestFrame();
    return true;
}

void App::saveLiked()
{
    if (!likedStore_ || *liked_ == savedLiked_) {
        return;
    }
    // Not over a file changed outside flipSID (#367): the user is asked first.
    if (!likedTheirs_) {
        checkLikedFile();
    }
    if (likedTheirs_) {
        if (quitting_ && !playlistsFolder_.empty()) {
            // Kept beside it, as a playlist (a liked songs file is one).
            const std::string copy = uniquePlaylistFileStem(
                "Liked Songs (unsaved)", [&](const std::string& folded) { return playlistIdTaken(folded, nullptr); });
            const std::filesystem::path file = playlistsFolder_ / fileio::pathFromUtf8(copy + ".json");
            std::string error;
            if (fileio::writeFileAtomically(file, serializeLikedSongs(*liked_), error)) {
                logWarn("liked songs: changed outside flipSID and not decided on: this session's kept as "
                        "the playlist %s.json", copy.c_str());
            } else {
                logError("liked songs: couldn't keep this session's as %s.json: %s", copy.c_str(), error.c_str());
            }
        }
        return;
    }
    std::string error;
    std::error_code made;
    std::filesystem::create_directories(likedStore_->path().parent_path(), made);
    if (likedStore_->save(*liked_, error)) {
        savedLiked_ = *liked_;
        likedStamp_ = stampOf(likedStore_->path());
        logInfo("liked songs: saved, %zu", liked_->songs().size());
    } else {
        // Tried again with the next change; the songs stay liked meanwhile.
        logError("liked songs: couldn't save: %s", error.c_str());
    }
}

LikedSong App::likedSongOf(const ui::LikeRequest& request) const
{
    LikedSong song;
    song.md5 = request.md5;
    song.subtune = request.subtune;
    song.file = request.file;
    song.likedAt = static_cast<std::int64_t>(std::time(nullptr));
    // The hints: HVSC's path from the index (the tune at the file liked, if it's there
    // twice), and the index's file when the panel didn't know one.
    if (library_) {
        if (const auto index = library_->index()) {
            const auto tunes = index->findMd5(request.md5);
            for (const std::uint32_t tune : tunes) {
                const library::LibraryTune& t = index->tune(tune);
                const std::string file = fileio::utf8FromPath(index->filePath(t));
                if (song.hvscPath.empty() || (!song.file.empty() && file == song.file)) {
                    song.hvscPath = std::string(t.path);
                }
                if (song.file.empty()) {
                    song.file = file;
                }
            }
        }
    }
    return song;
}

void App::applyLike(const ui::LikeRequest& request)
{
    applyLikes({request});
}

void App::applyLikes(const std::vector<ui::LikeRequest>& requests, std::optional<std::size_t> before)
{
    LikedSongs liked = *liked_;
    std::vector<LikedSong> likes;
    std::size_t removed = 0;
    for (const ui::LikeRequest& request : requests) {
        if (request.liked) {
            likes.push_back(likedSongOf(request));
            const LikedSong& song = likes.back();
            logInfo("liked songs: liking %s #%u", song.hvscPath.empty() ? song.md5.hex().c_str() : song.hvscPath.c_str(),
                    song.subtune);
        } else if (liked.unlike(request.md5, request.subtune)) {
            logInfo("liked songs: removed %s #%u", request.md5.hex().c_str(), request.subtune);
            ++removed;
        }
    }
    // Several in their order (#372), at a drop's place (#381).
    const std::size_t count = likes.size();
    const std::size_t added = liked.likeAll(std::move(likes), before);
    if (added + removed == 0 && (!before || count == 0)) {
        return;
    }
    const auto was = likedPlaylist();
    liked_ = std::make_shared<const LikedSongs>(std::move(liked));
    likedChanged(was);
    settingsChanged();
    scheduler_.requestFrame();
    // Shown in Liked Songs' tab when it's in front, as a playlist shows what it got (#409):
    // the topmost, the newest, comes into view.
    if (count != 0) {
        const auto view = likedPlaylist();
        std::vector<std::size_t> rows;
        for (const ui::LikeRequest& request : requests) {
            if (request.liked && view) {
                if (const auto row = findEntryNear(*view, request.md5, request.subtune, 0)) {
                    rows.push_back(*row);
                }
            }
        }
        if (!rows.empty()) {
            const std::size_t newest = *std::min_element(rows.begin(), rows.end());
            mainWindow_.playlistPanel().showAdded(std::string(ui::likedPlaylistId), std::move(rows), newest);
        }
    }
}

} // namespace flipsid
