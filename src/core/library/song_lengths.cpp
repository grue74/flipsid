// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/song_lengths.h>

#include <flipsid/library/tune_info.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <system_error>
#include <utility>

namespace flipsid::library {
namespace {

constexpr std::uintmax_t maxFileSize = 64 * 1024 * 1024;

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

char toLowerAscii(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsIgnoringCase(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return toLowerAscii(x) == toLowerAscii(y);
           });
}

bool endsWithIgnoringCase(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() &&
           equalsIgnoringCase(text.substr(text.size() - suffix.size()), suffix);
}

// Reads digits into value; returns how many there were.
std::size_t readNumber(std::string_view& text, std::uint32_t& value)
{
    std::size_t count = 0;
    value = 0;
    while (count < text.size() && isDigit(text[count])) {
        if (count < 9) { // enough for any length, and no overflow
            value = value * 10 + static_cast<std::uint32_t>(text[count] - '0');
        }
        ++count;
    }
    text.remove_prefix(count);
    return count;
}

// "m:ss[.f]" in milliseconds; unknownLength when it isn't one. Minutes don't roll over
// into hours ("75:03"); seconds have one or two digits; the fraction is decimal and
// digits past the third (milliseconds) are dropped.
std::uint32_t parseLength(std::string_view token)
{
    std::uint32_t minutes = 0;
    std::uint32_t seconds = 0;
    const std::size_t minuteDigits = readNumber(token, minutes);
    if (minuteDigits == 0 || minuteDigits > 4 || token.empty() || token.front() != ':') {
        return SongLengths::unknownLength;
    }
    token.remove_prefix(1);
    const std::size_t secondDigits = readNumber(token, seconds);
    if (secondDigits == 0 || secondDigits > 2 || seconds >= 60) {
        return SongLengths::unknownLength;
    }
    std::uint32_t ms = (minutes * 60 + seconds) * 1000;
    if (!token.empty() && token.front() == '.') {
        token.remove_prefix(1);
        std::uint32_t scale = 100;
        std::size_t digits = 0;
        while (!token.empty() && isDigit(token.front())) {
            ms += static_cast<std::uint32_t>(token.front() - '0') * scale;
            scale /= 10;
            token.remove_prefix(1);
            ++digits;
        }
        if (digits == 0) {
            return SongLengths::unknownLength;
        }
    }
    return token.empty() ? ms : SongLengths::unknownLength;
}

} // namespace

SongLengths SongLengths::parse(std::string_view text, Stats* stats)
{
    Stats counts;
    SongLengths db;
    // HVSC #85 averages 85 bytes, 1.4 lengths and 40 bytes of path per entry.
    db.entries_.reserve(text.size() / 80 + 16);
    db.lengths_.reserve(text.size() / 50 + 16);
    db.paths_.reserve(text.size() / 2);

    // A UTF-8 byte order mark, which an editor may have added to the user's file.
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }

    bool inDatabase = true; // until a section says otherwise
    std::string_view pendingPath;
    while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        std::string_view line = trim(text.substr(0, newline));
        text.remove_prefix(newline == std::string_view::npos ? text.size() : newline + 1);

        if (line.empty()) {
            continue;
        }
        if (line.front() == ';') {
            // A comment that names a file is the next entry's path; other comments are
            // just comments.
            const std::string_view comment = trim(line.substr(1));
            if (!comment.empty() &&
                (comment.front() == '/' || endsWithIgnoringCase(comment, ".sid"))) {
                pendingPath = comment;
            }
            continue;
        }
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            inDatabase = close != std::string_view::npos &&
                         equalsIgnoringCase(trim(line.substr(1, close - 1)), "Database");
            if (close == std::string_view::npos) {
                ++counts.badLines;
            }
            pendingPath = {};
            continue;
        }

        if (!inDatabase) {
            pendingPath = {};
            continue;
        }
        const std::size_t equals = line.find('=');
        const std::optional<Md5> md5 = equals == std::string_view::npos
                                           ? std::nullopt
                                           : Md5::fromHex(trim(line.substr(0, equals)));
        if (!md5) {
            ++counts.badLines;
            continue;
        }

        Entry entry;
        entry.md5 = *md5;
        entry.lengthsBegin = static_cast<std::uint32_t>(db.lengths_.size());
        std::string_view values = line.substr(equals + 1);
        while (!values.empty()) {
            while (!values.empty() && isSpace(values.front())) {
                values.remove_prefix(1);
            }
            std::size_t tokenSize = 0;
            while (tokenSize < values.size() && !isSpace(values[tokenSize])) {
                ++tokenSize;
            }
            std::string_view token = values.substr(0, tokenSize);
            values.remove_prefix(tokenSize);
            // Old files' markers: "3:12(G)", or a "(G)" of its own.
            token = token.substr(0, token.find('('));
            if (token.empty()) {
                continue;
            }
            if (entry.lengthCount == maxSongs) {
                ++counts.badLengths; // more subtunes than a tune can have
                continue;
            }
            const std::uint32_t ms = parseLength(token);
            if (ms == unknownLength) {
                ++counts.badLengths;
            }
            db.lengths_.push_back(ms);
            ++entry.lengthCount;
        }
        const std::size_t pathSize = std::min<std::size_t>(pendingPath.size(), UINT16_MAX);
        entry.pathBegin = static_cast<std::uint32_t>(db.paths_.size());
        entry.pathSize = static_cast<std::uint16_t>(pathSize);
        db.paths_.append(pendingPath.substr(0, pathSize));
        pendingPath = {};
        db.entries_.push_back(entry);
    }

    // The last entry for an MD5 wins, as a later line in an edited file should. What a
    // dropped entry had stays in lengths_ and paths_, unreferenced; duplicates are rare.
    std::stable_sort(db.entries_.begin(), db.entries_.end(),
                     [](const Entry& a, const Entry& b) { return a.md5 < b.md5; });
    auto& entries = db.entries_;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i + 1 < entries.size() && entries[i + 1].md5 == entries[i].md5) {
            ++counts.duplicates;
            continue;
        }
        entries[kept++] = entries[i];
    }
    entries.resize(kept);
    entries.shrink_to_fit();
    db.lengths_.shrink_to_fit();
    db.paths_.shrink_to_fit();

    counts.entries = entries.size();
    for (const Entry& entry : entries) {
        counts.lengths += entry.lengthCount;
    }
    if (stats != nullptr) {
        *stats = counts;
    }
    return db;
}

const SongLengths::Entry* SongLengths::find(const Md5& md5) const
{
    const auto it =
        std::lower_bound(entries_.begin(), entries_.end(), md5,
                         [](const Entry& entry, const Md5& key) { return entry.md5 < key; });
    return it != entries_.end() && it->md5 == md5 ? &*it : nullptr;
}

std::optional<std::uint32_t> SongLengths::lengthMs(const Md5& md5, std::uint32_t subtune) const
{
    const std::span<const std::uint32_t> lengths = lengthsMs(md5);
    if (subtune == 0 || subtune > lengths.size() || lengths[subtune - 1] == unknownLength) {
        return std::nullopt;
    }
    return lengths[subtune - 1];
}

std::span<const std::uint32_t> SongLengths::lengthsMs(const Md5& md5) const
{
    const Entry* entry = find(md5);
    if (entry == nullptr) {
        return {};
    }
    return {lengths_.data() + entry->lengthsBegin, entry->lengthCount};
}

std::string_view SongLengths::pathHint(const Md5& md5) const
{
    const Entry* entry = find(md5);
    if (entry == nullptr) {
        return {};
    }
    return std::string_view(paths_).substr(entry->pathBegin, entry->pathSize);
}

SongLengths::EntryView SongLengths::entry(std::size_t i) const
{
    const Entry& record = entries_[i];
    return {record.md5,
            {lengths_.data() + record.lengthsBegin, record.lengthCount},
            std::string_view(paths_).substr(record.pathBegin, record.pathSize)};
}

std::size_t SongLengths::memoryBytes() const
{
    return entries_.capacity() * sizeof(Entry) + lengths_.capacity() * sizeof(std::uint32_t) +
           paths_.capacity();
}

std::filesystem::path songLengthsPath(const std::filesystem::path& hvscRoot)
{
    return hvscRoot / "DOCUMENTS" / "Songlengths.md5";
}

SongLengthsLoad loadSongLengths(const std::filesystem::path& file)
{
    const auto start = std::chrono::steady_clock::now();
    SongLengthsLoad result;
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec) {
        result.error = ec.message();
        return result;
    }
    if (size > maxFileSize) {
        result.error = "the file is too large for a song length database";
        return result;
    }
    std::string text;
    try {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            result.error = "can't open the file";
            return result;
        }
        text.resize(static_cast<std::size_t>(size));
        in.read(text.data(), static_cast<std::streamsize>(size));
        if (in.gcount() != static_cast<std::streamsize>(size)) {
            result.error = "can't read the file";
            return result;
        }
        result.database =
            std::make_shared<const SongLengths>(SongLengths::parse(text, &result.stats));
    } catch (const std::exception& e) {
        // Out of memory, in practice.
        result.error = e.what();
        return result;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    result.seconds = std::chrono::duration<double>(elapsed).count();
    return result;
}

SongLengthsLoader::SongLengthsLoader(std::filesystem::path file, std::function<void()> onDone)
{
    thread_ = std::thread([this, file = std::move(file), onDone = std::move(onDone)] {
        result_ = loadSongLengths(file);
        ready_.store(true, std::memory_order_release);
        if (onDone) {
            onDone();
        }
    });
}

SongLengthsLoader::~SongLengthsLoader()
{
    if (thread_.joinable()) {
        thread_.join();
    }
}

SongLengthsLoad SongLengthsLoader::take()
{
    if (!ready()) {
        return {};
    }
    return std::move(result_);
}

} // namespace flipsid::library
