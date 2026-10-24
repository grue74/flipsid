// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/ui/playlist_m3u.h>

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/tune_info.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/ui/library_panels.h>

#include <algorithm>
#include <cctype>
#include <exception>
#include <string_view>
#include <utility>

namespace flipsid::ui {
namespace {

// Tune files are no bigger than this (the player's and the scanner's limit too).
constexpr std::uintmax_t maxTuneBytes = 4 * 1024 * 1024;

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

WholeTune wholeTune(const library::LibraryIndex& index, std::uint32_t tune)
{
    const library::LibraryTune& t = index.tune(tune);
    return WholeTune{playlistEntry(index, tune, 0), t.songs, t.startSong};
}

} // namespace

std::optional<WholeTune> wholeTuneFromFile(const library::LibraryIndex* index,
                                           const std::filesystem::path& file)
{
    // A file in the collection comes from the index; any other is read for its MD5 and name.
    if (index != nullptr && !index->root().empty()) {
        const std::filesystem::path relative =
            file.lexically_relative(fileio::pathFromUtf8(index->root()));
        const std::u8string generic = relative.generic_u8string();
        const std::string hvscPath = "/" + std::string(generic.begin(), generic.end());
        if (!relative.empty() && !hvscPath.starts_with("/..")) {
            if (const auto tune = index->findPath(hvscPath)) {
                return wholeTune(*index, *tune);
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
    // A copy of a collection tune (the same MD5, wherever it was) is the collection's
    // tune (#351): its path, title and lengths, and its file to play. The MD5 has to
    // match exactly: another version of the tune is a tune of its own (#355). With only
    // a Songlengths.md5 there's no collection file, so the copy is what plays.
    if (index != nullptr) {
        if (const auto found = index->findMd5(entry.md5); !found.empty()) {
            WholeTune tune = wholeTune(*index, found.front());
            if (tune.entry.file.empty()) {
                tune.entry.file = std::move(entry.file);
            }
            if (!index->tune(found.front()).hasHeader) {
                // Songlengths.md5 has no header to give: the file's own says the rest.
                tune.entry.title = header->title;
                tune.entry.author = header->author;
                tune.songs = header->songs;
                tune.startSong = header->startSong;
            }
            return tune;
        }
    }
    entry.title = header->title;
    entry.author = header->author;
    return WholeTune{std::move(entry), header->songs, header->startSong};
}

M3uImport entriesFromM3u(const M3u& m3u, const library::LibraryIndex* index,
                         const std::filesystem::path& folder)
{
    M3uImport result;
    for (const M3uEntry& line : m3u.entries) {
        std::optional<WholeTune> tune;
        std::filesystem::path path;
        try {
            path = fileio::pathFromUtf8(line.path);
        } catch (const std::exception&) {
            path.clear();
        }
        const auto inCollection = [&](std::string_view hvscPath) {
            if (index == nullptr || hvscPath.empty()) {
                return;
            }
            if (const auto found = index->findPath(hvscPath)) {
                tune = wholeTune(*index, *found);
            }
        };
        if (!path.is_absolute()) {
            inCollection(line.path);
        }
        // Ours (#322): the tune by its MD5, wherever the collection has it now.
        const std::optional<PlaylistEntry> carried =
            line.flipsid.empty() ? std::nullopt : parseM3uEntryJson(line.flipsid);
        if (!tune && carried && index != nullptr) {
            if (const auto found = index->findMd5(carried->md5); !found.empty()) {
                tune = wholeTune(*index, found.front());
            }
        }
        if (!tune && !path.empty()) {
            tune = wholeTuneFromFile(index, (path.is_absolute() ? path : folder / path).lexically_normal());
        }
        if (!tune) {
            const std::string rooted = "/" + line.path;
            inCollection(fromHvscFolder(rooted));
        }
        if (!tune) {
            result.notFound.push_back(line.path);
            continue;
        }
        const std::uint32_t songs = std::max<std::uint32_t>(tune->songs, 1);
        const auto valid = [&](std::uint32_t subtune) { return subtune >= 1 && subtune <= songs; };
        std::uint32_t subtune = line.subtune;
        if (!valid(subtune)) {
            if (subtune != 0) {
                result.badSubtunes.push_back({line.path, subtune});
            }
            subtune = subtuneFromFileName(line.path).value_or(0);
        }
        if (!valid(subtune)) {
            subtune = valid(tune->startSong) ? tune->startSong : 1;
        }
        tune->entry.subtune = subtune;
        if (carried) {
            // What the entry had of its own. The tune is the one found: a path that leads
            // to another file than the MD5 says is the file's line edited, or a newer
            // version of the tune.
            tune->entry.lengthMs = carried->lengthMs;
            tune->entry.chip = carried->chip;
            tune->entry.profile = carried->profile;
            tune->entry.marker = carried->marker;
            tune->entry.extra = carried->extra;
        }
        result.entries.push_back(std::move(tune->entry));
    }
    return result;
}

M3uExport tracksForM3u(const Playlist& playlist, const library::LibraryIndex* index, bool fullPaths)
{
    M3uExport result;
    for (const PlaylistEntry& entry : playlist.entries) {
        std::optional<std::uint32_t> tune;
        if (index != nullptr) {
            if (const auto found = index->findMd5(entry.md5); !found.empty()) {
                tune = found.front();
                for (const std::uint32_t t : found) {
                    if (index->tune(t).path == entry.hvscPath) {
                        tune = t;
                    }
                }
            }
        }
        const PlaylistEntry now = tune ? playlistEntry(*index, *tune, entry.subtune) : entry;
        M3uTrack track;
        if (!fullPaths && !now.hvscPath.empty()) {
            track.path = now.hvscPath.substr(now.hvscPath.front() == '/' ? 1 : 0);
        } else if (!now.file.empty()) {
            track.path = now.file;
        } else if (!now.hvscPath.empty() && index != nullptr && !index->root().empty()) {
            const std::filesystem::path whole =
                fileio::pathFromUtf8(index->root()) / fileio::pathFromUtf8(now.hvscPath.substr(1));
            track.path = fileio::utf8FromPath(whole.lexically_normal());
        } else {
            ++result.pathless;
            continue;
        }
        const bool single = tune && index->tune(*tune).songs <= 1;
        track.subtune = single ? 0 : entry.subtune;
        const std::string& title = now.title.empty() ? entry.title : now.title;
        const std::string& author = now.author.empty() ? entry.author : now.author;
        track.title = author.empty() || title.empty() ? author + title : author + " - " + title;
        if (entry.lengthMs && entry.subtune != 0) {
            track.seconds = (*entry.lengthMs + 500) / 1000; // what it plays here (#320)
        } else if (tune) {
            const library::LibraryTune& t = index->tune(*tune);
            if (const auto ms = index->lengthMs(t, entry.subtune != 0 ? entry.subtune : t.startSong)) {
                track.seconds = (*ms + 500) / 1000;
            }
        }
        track.flipsid = m3uEntryJson(entry);
        result.tracks.push_back(std::move(track));
    }
    return result;
}

} // namespace flipsid::ui
