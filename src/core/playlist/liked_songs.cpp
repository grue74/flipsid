// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/playlist/liked_songs.h>

#include <flipsid/playlist/playlist.h>

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <utility>

namespace flipsid {
namespace {

// liked.json holds one line or so per song; tens of thousands still fit.
constexpr std::uintmax_t maxFileBytes = 16 * 1024 * 1024;

// Days since 1970-01-01 for a proleptic Gregorian date, and back (Howard Hinnant's
// algorithms, public domain): no gmtime/timegm, which Windows spells differently.
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civilFromDays(std::int64_t z, std::int64_t& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<std::int64_t>(yoe) + era * 400 + (m <= 2);
}

// The members a song has in this version, written in this order.
void writeKnown(json::Writer& writer, const LikedSong& song)
{
    writer.string("md5", song.md5.hex());
    writer.integer("subtune", song.subtune);
    if (!song.hvscPath.empty()) {
        writer.string("path", song.hvscPath);
    }
    if (!song.file.empty()) {
        writer.string("file", song.file);
    }
    writer.string("liked", isoUtc(song.likedAt));
    if (!song.marker.empty()) {
        writer.string("marker", song.marker);
    }
}

} // namespace

std::string isoUtc(std::int64_t seconds)
{
    std::int64_t days = seconds / 86400;
    std::int64_t rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    std::int64_t y = 0;
    unsigned m = 0;
    unsigned d = 0;
    civilFromDays(days, y, m, d);
    // Room for any year a 64-bit count of days gives, so GCC can see nothing is cut.
    const auto second = static_cast<unsigned>(rest); // 0 to 86399
    char text[80];
    std::snprintf(text, sizeof(text), "%04lld-%02u-%02uT%02u:%02u:%02uZ", static_cast<long long>(y), m, d,
                  second / 3600, second / 60 % 60, second % 60);
    return text;
}

std::optional<std::int64_t> parseIsoUtc(std::string_view text)
{
    // Exactly "YYYY-MM-DDTHH:MM:SSZ", as isoUtc() writes it.
    if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != 'Z') {
        return std::nullopt;
    }
    const auto number = [&](std::size_t at, std::size_t digits) -> std::optional<unsigned> {
        unsigned value = 0;
        for (std::size_t i = at; i < at + digits; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return std::nullopt;
            }
            value = value * 10 + static_cast<unsigned>(text[i] - '0');
        }
        return value;
    };
    const auto y = number(0, 4);
    const auto mo = number(5, 2);
    const auto d = number(8, 2);
    const auto h = number(11, 2);
    const auto mi = number(14, 2);
    const auto s = number(17, 2);
    if (!y || !mo || !d || !h || !mi || !s || *mo < 1 || *mo > 12 || *d < 1 || *d > 31 ||
        *h > 23 || *mi > 59 || *s > 60) {
        return std::nullopt;
    }
    return daysFromCivil(*y, *mo, *d) * 86400 + *h * 3600 + *mi * 60 + *s;
}

bool LikedSongs::contains(const library::Md5& md5, std::uint32_t subtune) const
{
    return std::ranges::any_of(songs_, [&](const LikedSong& song) {
        return song.md5 == md5 && song.subtune == subtune;
    });
}

std::size_t LikedSongs::likedCount(const library::Md5& md5) const
{
    return static_cast<std::size_t>(
        std::ranges::count_if(songs_, [&](const LikedSong& song) { return song.md5 == md5; }));
}

bool LikedSongs::like(LikedSong song)
{
    const auto it = std::ranges::find_if(songs_, [&](const LikedSong& s) {
        return s.md5 == song.md5 && s.subtune == song.subtune;
    });
    if (it != songs_.end()) {
        if (!song.hvscPath.empty()) {
            it->hvscPath = std::move(song.hvscPath);
        }
        if (!song.file.empty()) {
            it->file = std::move(song.file);
        }
        return false;
    }
    songs_.insert(songs_.begin(), std::move(song));
    return true;
}

std::size_t LikedSongs::likeAll(std::vector<LikedSong> songs, std::optional<std::size_t> before)
{
    std::vector<std::pair<library::Md5, std::uint32_t>> keys;
    for (const LikedSong& song : songs) {
        keys.emplace_back(song.md5, song.subtune);
    }
    std::size_t added = 0;
    // The last first: each goes on top of the ones after it.
    for (auto it = songs.rbegin(); it != songs.rend(); ++it) {
        added += like(std::move(*it)) ? 1 : 0;
    }
    if (before) {
        // Taken out, then put back together in their order where the place was.
        const std::size_t place = std::min(*before + added, songs_.size());
        std::vector<LikedSong> placed(keys.size());
        std::vector<bool> found(keys.size(), false);
        std::vector<LikedSong> rest;
        std::size_t at = 0;
        for (std::size_t i = 0; i < songs_.size(); ++i) {
            const auto key = std::ranges::find(keys, std::pair(songs_[i].md5, songs_[i].subtune));
            const auto k = static_cast<std::size_t>(key - keys.begin());
            if (key != keys.end() && !found[k]) {
                placed[k] = std::move(songs_[i]);
                found[k] = true;
            } else {
                rest.push_back(std::move(songs_[i]));
            }
            if (i + 1 == place) {
                at = rest.size();
            }
        }
        std::vector<LikedSong> moved;
        for (std::size_t k = 0; k < placed.size(); ++k) {
            if (found[k]) {
                moved.push_back(std::move(placed[k]));
            }
        }
        rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(at), std::make_move_iterator(moved.begin()),
                    std::make_move_iterator(moved.end()));
        songs_ = std::move(rest);
    }
    return added;
}

void LikedSongs::move(std::span<const std::size_t> rows, std::size_t before)
{
    const std::vector<std::size_t> order = movedOrder(songs_.size(), rows, before);
    std::vector<LikedSong> moved;
    moved.reserve(songs_.size());
    for (const std::size_t old : order) {
        moved.push_back(std::move(songs_[old]));
    }
    songs_ = std::move(moved);
}

bool LikedSongs::setMarker(const library::Md5& md5, std::uint32_t subtune, const std::string& marker)
{
    const auto it = std::ranges::find_if(songs_, [&](const LikedSong& s) {
        return s.md5 == md5 && s.subtune == subtune;
    });
    if (it == songs_.end() || it->marker == marker) {
        return false;
    }
    it->marker = marker;
    return true;
}

bool LikedSongs::unlike(const library::Md5& md5, std::uint32_t subtune)
{
    const auto it = std::ranges::find_if(songs_, [&](const LikedSong& s) {
        return s.md5 == md5 && s.subtune == subtune;
    });
    if (it == songs_.end()) {
        return false;
    }
    songs_.erase(it);
    return true;
}

LikedSongs mergeLikedSongs(const LikedSongs& base, const LikedSongs& ours, const LikedSongs& theirs)
{
    LikedSongs merged;
    for (const LikedSong& song : theirs.songs_) {
        if (base.contains(song.md5, song.subtune) && !ours.contains(song.md5, song.subtune)) {
            continue; // unliked here
        }
        merged.songs_.push_back(song);
    }
    // Liked here: on top, in this session's order.
    std::vector<LikedSong> liked;
    for (const LikedSong& song : ours.songs_) {
        if (!base.contains(song.md5, song.subtune) && !merged.contains(song.md5, song.subtune)) {
            liked.push_back(song);
        }
    }
    merged.songs_.insert(merged.songs_.begin(), liked.begin(), liked.end());
    return merged;
}

bool parseLikedSongs(std::string_view text, LikedSongsRead& read)
{
    read = LikedSongsRead{};
    std::string error;
    const json::Doc doc = json::parse(text, error);
    if (!doc) {
        read.notes.push_back("not valid JSON: " + error);
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        read.notes.push_back("not a JSON object");
        return false;
    }
    const json::Reader top(root, "", &read.notes);
    if (const auto schema = top.integer("schema", 1, std::numeric_limits<int>::max())) {
        read.schema = static_cast<int>(*schema);
        if (read.schema > likedSongsSchemaVersion) {
            read.notes.push_back("written by a newer flipSID (schema " +
                                 std::to_string(read.schema) + "); reading what this version "
                                 "knows, and keeping the rest");
        }
    }

    // What a song has in this version, to tell the members it doesn't know.
    const json::MutDoc known(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* knownSong = yyjson_mut_obj(known.get());
    {
        json::Writer writer(known.get(), knownSong);
        LikedSong all;
        all.hvscPath = "/";
        all.file = "/";
        all.marker = "-";
        writeKnown(writer, all);
    }

    // A playlist's "entries" since 2026-10-24 (#363); "songs" before.
    const char* key = top.get("entries") != nullptr ? "entries" : "songs";
    yyjson_val* songs = top.get(key);
    if (songs != nullptr && !yyjson_is_arr(songs)) {
        top.note(key, "expected an array");
        return true;
    }
    // Kept in the file's order, which is newest first; like() would turn it around.
    std::vector<LikedSong> list;
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(songs);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = std::string(key) + "[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object");
            continue;
        }
        const json::Reader reader(value, path, &read.notes);
        LikedSong song;
        const auto md5 = reader.string("md5");
        const auto parsed = md5 ? library::Md5::fromHex(*md5) : std::nullopt;
        if (!parsed) {
            reader.note("md5", "missing or not 32 hex digits; skipped");
            continue;
        }
        song.md5 = *parsed;
        if (const auto subtune = reader.integer("subtune", 1, 256)) {
            song.subtune = static_cast<std::uint32_t>(*subtune);
        } else {
            reader.note("subtune", "missing or out of range; skipped");
            continue;
        }
        if (const auto hvscPath = reader.string("path")) {
            song.hvscPath = *hvscPath;
        }
        if (const auto file = reader.string("file")) {
            song.file = *file;
        }
        if (const auto liked = reader.string("liked")) {
            if (const auto seconds = parseIsoUtc(*liked)) {
                song.likedAt = *seconds;
            } else {
                reader.note("liked", "expected a time such as 2026-10-03T08:20:00Z");
            }
        }
        if (const auto marker = reader.string("marker")) {
            song.marker = *marker;
        }
        if (yyjson_mut_val* extra = json::missingMembers(known.get(), value, knownSong)) {
            song.extra = json::writeCompact(json::sortedCopy(known.get(), extra));
        }
        const bool duplicate = std::ranges::any_of(list, [&](const LikedSong& s) {
            return s.md5 == song.md5 && s.subtune == song.subtune;
        });
        if (duplicate) {
            reader.note("md5", "liked twice; kept the first");
            continue;
        }
        list.push_back(std::move(song));
    }
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        read.liked.like(std::move(*it));
    }
    return true;
}

std::size_t LikedSongs::dropCollectionFiles()
{
    std::size_t dropped = 0;
    for (LikedSong& song : songs_) {
        if (!song.hvscPath.empty() && !song.file.empty()) {
            song.file.clear();
            ++dropped;
        }
    }
    return dropped;
}

std::size_t LikedSongs::rebaseCollectionFiles(std::span<const std::string> formerRoots, std::string_view root)
{
    std::size_t changed = 0;
    for (LikedSong& song : songs_) {
        changed += rebaseCollectionFile(song.hvscPath, song.file, formerRoots, root) ? 1 : 0;
    }
    return changed;
}

std::string serializeLikedSongs(const LikedSongs& liked, std::string_view preserve)
{
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return {};
    }
    yyjson_mut_val* root = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), root);

    json::Doc old;
    if (!preserve.empty()) {
        std::string ignored;
        old = json::parse(preserve, ignored);
    }
    yyjson_val* oldRoot = old ? yyjson_doc_get_root(old.get()) : nullptr;
    int schema = likedSongsSchemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }
    json::Writer top(doc.get(), root);
    top.integer("schema", schema);
    top.string("name", likedSongsName);
    yyjson_mut_val* list = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "entries", list);
    for (const LikedSong& song : liked.songs()) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        yyjson_mut_arr_append(list, object);
        json::Writer writer(doc.get(), object);
        writeKnown(writer, song);
        if (!song.extra.empty()) {
            std::string error;
            const json::Doc extra = json::parse(song.extra, error);
            json::mergeMissing(doc.get(), object, extra ? yyjson_doc_get_root(extra.get()) : nullptr);
        }
    }
    json::mergeMissing(doc.get(), root, oldRoot);
    yyjson_mut_obj_remove_key(root, "songs"); // the list's name before (a file of before)
    return json::write(doc.get());
}

LikedSongsStore::LikedSongsStore(std::filesystem::path file) : path_(std::move(file)) {}

LikedSongsRead LikedSongsStore::load(Status* status)
{
    LikedSongsRead read;
    std::vector<std::string> notes;
    const Status result = json::loadFile(
        path_, maxFileBytes, "liked songs",
        [&read](const std::string& text) { return parseLikedSongs(text, read); }, preserved_,
        notes);
    if (result != Status::Loaded) {
        read.liked = LikedSongs{};
    }
    read.notes.insert(read.notes.end(), notes.begin(), notes.end());
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
    return read;
}

bool LikedSongsStore::save(const LikedSongs& liked, std::string& error)
{
    if (saveRefused_) {
        error = fileio::utf8FromPath(path_.filename()) + " couldn't be read at startup, so it isn't replaced";
        return false;
    }
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
    std::string text =
        serializeLikedSongs(liked, onDisk.empty() ? std::string_view(preserved_) : onDisk);
    if (text.empty()) {
        error = "couldn't write the liked songs as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    return true;
}

} // namespace flipsid
