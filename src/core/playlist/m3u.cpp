// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/playlist/m3u.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <string>
#include <utility>

namespace flipsid {
namespace {

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string_view trimmed(std::string_view text)
{
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool startsWithNoCase(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), text.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) ==
                      std::tolower(static_cast<unsigned char>(b));
           });
}

// A whole number of at most 4 digits (a subtune is at most 256), or nullopt.
std::optional<std::uint32_t> number(std::string_view text)
{
    std::uint32_t value = 0;
    if (text.empty() || text.size() > 4) {
        return std::nullopt;
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string percentDecoded(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hexDigit(text[i + 1]) >= 0 &&
            hexDigit(text[i + 2]) >= 0) {
            out.push_back(static_cast<char>(hexDigit(text[i + 1]) * 16 + hexDigit(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

// Where a tune's extension ends in `line` when something follows it that could name a
// subtune ('?' or '#'): the last such place. npos when there's none.
std::size_t subtuneSuffixAt(std::string_view line)
{
    static constexpr std::array<std::string_view, 5> extensions = {".sid", ".psid", ".rsid", ".mus",
                                                                   ".str"};
    std::size_t best = std::string_view::npos;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] != '.') {
            continue;
        }
        for (const std::string_view extension : extensions) {
            const std::size_t end = i + extension.size();
            if (end < line.size() && (line[end] == '?' || line[end] == '#') &&
                startsWithNoCase(line.substr(i), extension)) {
                best = end;
            }
        }
    }
    return best;
}

// "?3", "?#3", "#3", "?subtune=3", "?song=3", "?track=3": the 3. nullopt for anything else.
std::optional<std::uint32_t> subtuneOfSuffix(std::string_view suffix)
{
    while (!suffix.empty() && (suffix.front() == '?' || suffix.front() == '#')) {
        suffix.remove_prefix(1);
    }
    if (const std::size_t equals = suffix.find('='); equals != std::string_view::npos) {
        const std::string_view key = suffix.substr(0, equals);
        if (!std::ranges::all_of(key, [](unsigned char c) { return std::isalpha(c) != 0; })) {
            return std::nullopt;
        }
        suffix.remove_prefix(equals + 1);
    }
    return number(suffix);
}

} // namespace

M3u parseM3u(std::string_view text)
{
    M3u m3u;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    std::uint32_t tagged = 0; // #PHOSPHOR's, for the next path
    std::string flipsid;      // #FLIPSID's, likewise
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = trimmed(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '#') {
            constexpr std::string_view playlist = "#PLAYLIST:";
            constexpr std::string_view phosphor = "#PHOSPHOR:";
            constexpr std::string_view ours = "#FLIPSID:";
            if (startsWithNoCase(line, playlist)) {
                m3u.name = trimmed(line.substr(playlist.size()));
            } else if (startsWithNoCase(line, ours)) {
                flipsid = trimmed(line.substr(ours.size()));
            } else if (startsWithNoCase(line, phosphor)) {
                // "song=3"; other keys may come, separated by commas.
                std::string_view rest = line.substr(phosphor.size());
                while (!rest.empty()) {
                    const std::size_t comma = rest.find(',');
                    const std::string_view item = trimmed(rest.substr(0, comma));
                    rest.remove_prefix(comma == std::string_view::npos ? rest.size() : comma + 1);
                    if (startsWithNoCase(item, "song=")) {
                        tagged = number(trimmed(item.substr(5))).value_or(0);
                    }
                }
            }
            continue;
        }

        M3uEntry entry;
        entry.subtune = std::exchange(tagged, 0);
        entry.flipsid = std::exchange(flipsid, {});
        if (const std::size_t at = subtuneSuffixAt(line); at != std::string_view::npos) {
            if (const auto subtune = subtuneOfSuffix(line.substr(at))) {
                entry.subtune = *subtune;
                line = line.substr(0, at);
            }
        }
        constexpr std::string_view scheme = "file://";
        if (startsWithNoCase(line, scheme)) {
            line.remove_prefix(scheme.size());
            if (startsWithNoCase(line, "localhost/")) {
                line.remove_prefix(9);
            }
            entry.path = percentDecoded(line);
            // "file:///C:/Music/Tune.sid": the drive, not a folder called "C:" at the root.
            if (entry.path.size() >= 3 && entry.path[0] == '/' && entry.path[2] == ':' &&
                std::isalpha(static_cast<unsigned char>(entry.path[1])) != 0) {
                entry.path.erase(0, 1);
            }
        } else {
            entry.path = line;
        }
        // Windows players write '\'; no tune's name has one.
        std::ranges::replace(entry.path, '\\', '/');
        m3u.entries.push_back(std::move(entry));
    }
    return m3u;
}

namespace {

void appendLine(std::string& out, std::string_view text)
{
    for (const char c : text) {
        out.push_back(c == '\n' || c == '\r' ? ' ' : c);
    }
}

} // namespace

std::string serializeM3u(std::string_view name, std::span<const M3uTrack> tracks)
{
    std::string out = "#EXTM3U\n";
    if (const std::string_view shown = trimmed(name); !shown.empty()) {
        out += "#PLAYLIST:";
        appendLine(out, shown);
        out += '\n';
    }
    for (const M3uTrack& track : tracks) {
        if (!track.title.empty() || track.seconds) {
            out += "#EXTINF:";
            out += track.seconds ? std::to_string(*track.seconds) : "-1";
            out += ',';
            appendLine(out, track.title);
            out += '\n';
        }
        if (!track.flipsid.empty()) {
            out += "#FLIPSID:";
            appendLine(out, track.flipsid);
            out += '\n';
        }
        if (track.subtune != 0) {
            out += "#PHOSPHOR:song=" + std::to_string(track.subtune) + "\n";
        }
        appendLine(out, track.path);
        out += '\n';
    }
    return out;
}

std::string playlistFileName(std::string_view name)
{
    std::string file;
    for (std::size_t i = 0; i < name.size();) {
        const char c = name[i];
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x80) {
            // A whole UTF-8 character stays; a byte that isn't one (a Latin-1 .m3u's name)
            // is '_', since Windows can't make a file name of it.
            const std::size_t length = byte >= 0xF0 && byte <= 0xF4 ? 4 : byte >= 0xE0 ? 3 : byte >= 0xC2 ? 2 : 0;
            bool whole = length != 0 && byte < 0xF5 && i + length <= name.size();
            for (std::size_t k = 1; whole && k < length; ++k) {
                whole = (static_cast<unsigned char>(name[i + k]) & 0xC0) == 0x80;
            }
            if (whole) {
                file.append(name.substr(i, length));
                i += length;
            } else {
                file.push_back('_');
                ++i;
            }
            continue;
        }
        const bool refused = byte < 0x20 || c == 0x7F ||
                             std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos;
        file.push_back(refused ? '_' : c);
        ++i;
    }
    const auto atEnd = [](char c) { return c == ' ' || c == '.'; };
    const auto trim = [&] {
        while (!file.empty() && atEnd(file.back())) {
            file.pop_back();
        }
        while (!file.empty() && atEnd(file.front())) {
            file.erase(file.begin());
        }
    };
    trim();
    // Far below the file systems' 255 bytes, so the folder's path fits Windows' 260
    // characters too; never in the middle of a UTF-8 character.
    if (file.size() > maxPlaylistFileNameBytes) {
        std::size_t cut = maxPlaylistFileNameBytes;
        while (cut > 0 && (static_cast<unsigned char>(file[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        file.resize(cut);
        trim();
    }
    // Windows' devices are these names with any extension: "CON.json" can't be a file.
    const std::size_t dot = file.find('.');
    std::string base = file.substr(0, dot);
    std::ranges::transform(base, base.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const bool numbered = base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) &&
                          base[3] >= '1' && base[3] <= '9';
    if (numbered || base == "CON" || base == "PRN" || base == "AUX" || base == "NUL") {
        file.insert(dot == std::string::npos ? file.size() : dot, "_");
    }
    return file.empty() ? "playlist" : file;
}

std::string playlistNameFromFile(std::string_view path)
{
    if (const std::size_t slash = path.find_last_of("/\\"); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    if (const std::size_t dot = path.rfind('.'); dot != std::string_view::npos && dot != 0) {
        path = path.substr(0, dot);
    }
    const bool underscores = path.find(' ') == std::string_view::npos;
    std::string name;
    for (char c : path) {
        if (underscores && c == '_') {
            c = ' ';
        }
        if (c == ' ' && (name.empty() || name.back() == ' ')) {
            continue;
        }
        name.push_back(c);
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return name;
}

} // namespace flipsid
