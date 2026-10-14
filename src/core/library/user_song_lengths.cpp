// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/user_song_lengths.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <set>

namespace flipsid::library {
namespace {

constexpr std::uint32_t maxSubtunes = 256;
constexpr std::string_view marker = "; user ";

// "3:12", "1:05.5", "0:00.001": Songlengths.md5's spelling.
std::string lengthText(std::uint32_t ms)
{
    char text[32];
    const std::uint32_t seconds = ms / 1000;
    int size = std::snprintf(text, sizeof(text), "%u:%02u", seconds / 60, seconds % 60);
    if (const std::uint32_t fraction = ms % 1000; fraction != 0) {
        size += std::snprintf(text + size, sizeof(text) - static_cast<std::size_t>(size), ".%03u", fraction);
        while (text[size - 1] == '0') {
            text[--size] = '\0';
        }
    }
    return text;
}

} // namespace

std::optional<std::uint32_t> UserSongLengths::lengthMs(const Md5& md5, std::uint32_t subtune) const
{
    const auto it = tunes_.find(md5);
    if (it == tunes_.end() || subtune == 0 || subtune > it->second.ms.size() ||
        it->second.ms[subtune - 1] == 0) {
        return std::nullopt;
    }
    return it->second.ms[subtune - 1];
}

void UserSongLengths::set(const Md5& md5, std::uint32_t subtune, std::optional<std::uint32_t> ms,
                          std::string_view path)
{
    if (subtune == 0 || subtune > maxSubtunes) {
        return;
    }
    auto it = tunes_.find(md5);
    if (it == tunes_.end()) {
        if (!ms || *ms == 0) {
            return;
        }
        it = tunes_.emplace(md5, Tune{}).first;
    }
    Tune& tune = it->second;
    if (tune.ms.size() < subtune) {
        tune.ms.resize(subtune, 0);
    }
    tune.ms[subtune - 1] = ms.value_or(0);
    if (!path.empty()) {
        tune.path = path;
    }
    while (!tune.ms.empty() && tune.ms.back() == 0) {
        tune.ms.pop_back();
    }
    if (tune.ms.empty()) {
        tunes_.erase(it);
    }
}

UserSongLengths parseUserSongLengths(std::string_view text)
{
    // Which subtunes are the user's, from our comments; the lengths as any Songlengths.md5.
    std::map<Md5, std::set<std::uint32_t>> marked;
    for (std::string_view rest = text; !rest.empty();) {
        const std::size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (!line.starts_with(marker)) {
            continue;
        }
        line.remove_prefix(marker.size());
        const std::size_t equals = line.find('=');
        const auto md5 = equals == 32 ? Md5::fromHex(line.substr(0, 32)) : std::nullopt;
        if (!md5) {
            continue;
        }
        std::set<std::uint32_t>& subtunes = marked[*md5];
        for (std::string_view list = line.substr(33); !list.empty();) {
            const std::size_t space = list.find_first_of(" \t\r");
            const std::string_view number = list.substr(0, space);
            list.remove_prefix(space == std::string_view::npos ? list.size() : space + 1);
            std::uint32_t subtune = 0;
            const auto [last, error] = std::from_chars(number.data(), number.data() + number.size(), subtune);
            if (!number.empty() && error == std::errc() && last == number.data() + number.size()) {
                subtunes.insert(subtune);
            }
        }
    }

    UserSongLengths lengths;
    const SongLengths database = SongLengths::parse(text);
    for (std::size_t i = 0; i < database.size(); ++i) {
        const SongLengths::EntryView entry = database.entry(i);
        const auto mine = marked.find(entry.md5);
        for (std::size_t s = 0; s < entry.lengthsMs.size(); ++s) {
            const auto subtune = static_cast<std::uint32_t>(s + 1);
            const std::uint32_t ms = entry.lengthsMs[s];
            if (ms == SongLengths::unknownLength || ms == 0 ||
                (mine != marked.end() && !mine->second.contains(subtune))) {
                continue;
            }
            lengths.set(entry.md5, subtune, ms, entry.pathHint);
        }
    }
    return lengths;
}

std::string serializeUserSongLengths(const UserSongLengths& lengths, const SongLengths* hvsc,
                                     std::uint32_t defaultLengthMs)
{
    std::string text = "[Database]\n";
    for (const auto& [md5, tune] : lengths.tunes()) {
        const std::string hex = md5.hex();
        if (!tune.path.empty()) {
            text += "; " + tune.path + "\n";
        }
        std::string mine = std::string(marker) + hex + "=";
        std::string line = hex + "=";
        for (std::size_t s = 0; s < tune.ms.size(); ++s) {
            const auto subtune = static_cast<std::uint32_t>(s + 1);
            std::uint32_t ms = tune.ms[s];
            if (ms != 0) {
                mine += (mine.back() == '=' ? "" : " ") + std::to_string(subtune);
            } else {
                ms = (hvsc != nullptr ? hvsc->lengthMs(md5, subtune) : std::nullopt).value_or(defaultLengthMs);
            }
            line += (s == 0 ? "" : " ") + lengthText(ms);
        }
        text += mine + "\n" + line + "\n";
    }
    return text;
}

} // namespace flipsid::library
