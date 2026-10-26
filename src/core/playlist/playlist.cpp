// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/playlist/playlist.h>

#include <flipsid/common/file_io.h>
#include <flipsid/playlist/m3u.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>
#include <random>
#include <set>
#include <system_error>
#include <numeric>
#include <utility>

namespace flipsid {
namespace {

// A few hundred bytes an entry: 16 MB is tens of thousands of them.
constexpr std::uintmax_t maxFileBytes = 16 * 1024 * 1024;

// The members an entry has in this version, written in this order.
void writeKnown(json::Writer& writer, const PlaylistEntry& entry)
{
    writer.string("md5", entry.md5.hex());
    if (entry.subtune != 0) {
        writer.integer("subtune", entry.subtune);
    }
    if (!entry.hvscPath.empty()) {
        writer.string("path", entry.hvscPath);
    }
    if (!entry.file.empty()) {
        writer.string("file", entry.file);
    }
    if (!entry.title.empty()) {
        writer.string("title", entry.title);
    }
    if (!entry.author.empty()) {
        writer.string("author", entry.author);
    }
    if (entry.lengthMs) {
        writer.integer("lengthMs", *entry.lengthMs);
    }
    if (entry.chip != 0) {
        writer.string("chip", chipOverrideName(entry.chip));
    }
    if (!entry.profile.empty()) {
        writer.string("profile", entry.profile);
    }
    if (!entry.sids.empty()) {
        writer.strings("sids", entry.sids);
    }
    if (!entry.marker.empty()) {
        writer.string("marker", entry.marker);
    }
}

// One entry from its JSON object; nullopt (noted) without a usable MD5.
std::optional<PlaylistEntry> readEntry(yyjson_val* value, const std::string& path,
                                       std::vector<std::string>& notes)
{
    // What an entry has in this version, to tell the members it doesn't know.
    const json::MutDoc known(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* knownEntry = yyjson_mut_obj(known.get());
    {
        json::Writer writer(known.get(), knownEntry);
        PlaylistEntry all;
        all.subtune = 1;
        all.hvscPath = all.file = all.title = all.author = "-";
        all.lengthMs = 1;
        all.chip = 6581;
        all.profile = "-";
        all.sids = {"-"};
        all.marker = "-";
        writeKnown(writer, all);
    }
    const json::Reader reader(value, path, &notes);
    PlaylistEntry entry;
    const auto md5 = reader.string("md5");
    const auto parsed = md5 ? library::Md5::fromHex(*md5) : std::nullopt;
    if (!parsed) {
        reader.note("md5", "missing or not 32 hex digits; skipped");
        return std::nullopt;
    }
    entry.md5 = *parsed;
    if (reader.get("subtune") != nullptr && !yyjson_is_null(reader.get("subtune"))) {
        if (const auto subtune = reader.integer("subtune", 1, 256)) {
            entry.subtune = static_cast<std::uint32_t>(*subtune);
        } else {
            reader.note("subtune", "playing the whole tune instead");
        }
    }
    if (const auto hvscPath = reader.string("path")) {
        entry.hvscPath = *hvscPath;
    }
    if (const auto file = reader.string("file")) {
        entry.file = *file;
    }
    if (const auto title = reader.string("title")) {
        entry.title = *title;
    }
    if (const auto author = reader.string("author")) {
        entry.author = *author;
    }
    if (reader.get("lengthMs") != nullptr && !yyjson_is_null(reader.get("lengthMs"))) {
        if (const auto length = reader.integer("lengthMs", 1, maxEntryLengthMs)) {
            entry.lengthMs = static_cast<std::uint32_t>(*length);
        } else {
            reader.note("lengthMs", "playing the tune's own length instead");
        }
    }
    if (const auto chip = reader.string("chip"); chip && !chip->empty()) {
        entry.chip = chipOverrideFromName(*chip);
        if (entry.chip == 0) {
            reader.note("chip", "expected \"6581\" or \"8580\"; playing the tune's own chip");
        }
    }
    if (const auto profile = reader.string("profile")) {
        entry.profile = *profile;
    }
    if (auto sids = reader.strings("sids")) {
        entry.sids = std::move(*sids);
    }
    if (const auto marker = reader.string("marker")) {
        entry.marker = *marker; // a colour this version doesn't have stays, unshown
    }
    if (yyjson_mut_val* extra = json::missingMembers(known.get(), value, knownEntry)) {
        entry.extra = json::writeCompact(json::sortedCopy(known.get(), extra));
    }
    return entry;
}

// The entry's members into `object`: the known ones, then the ones it only carries.
void writeEntry(yyjson_mut_doc* doc, yyjson_mut_val* object, const PlaylistEntry& entry)
{
    json::Writer writer(doc, object);
    writeKnown(writer, entry);
    if (!entry.extra.empty()) {
        std::string error;
        const json::Doc extra = json::parse(entry.extra, error);
        json::mergeMissing(doc, object, extra ? yyjson_doc_get_root(extra.get()) : nullptr);
    }
}

std::vector<std::size_t> sortedUnique(std::span<const std::size_t> rows, std::size_t size)
{
    std::vector<std::size_t> sorted;
    for (const std::size_t row : rows) {
        if (row < size) {
            sorted.push_back(row);
        }
    }
    std::ranges::sort(sorted);
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    return sorted;
}

} // namespace

std::string_view chipOverrideName(std::uint16_t chip)
{
    return chip == 6581 ? "6581" : chip == 8580 ? "8580" : "";
}

std::uint16_t chipOverrideFromName(std::string_view name)
{
    return name == "6581" ? 6581 : name == "8580" ? 8580 : 0;
}

std::vector<std::size_t> movedOrder(std::size_t size, std::span<const std::size_t> rows,
                                    std::size_t before)
{
    const std::vector<std::size_t> moving = sortedUnique(rows, size);
    before = std::min(before, size);
    std::vector<std::size_t> moved;
    std::vector<std::size_t> rest;
    std::size_t insertAt = 0;
    std::size_t next = 0;
    for (std::size_t i = 0; i < size; ++i) {
        if (i == before) {
            insertAt = rest.size();
        }
        if (next < moving.size() && moving[next] == i) {
            moved.push_back(i);
            ++next;
        } else {
            rest.push_back(i);
        }
    }
    if (before >= size) {
        insertAt = rest.size();
    }
    rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(insertAt), moved.begin(), moved.end());
    return rest;
}

std::size_t moveEntries(Playlist& playlist, std::span<const std::size_t> rows, std::size_t before)
{
    auto& entries = playlist.entries;
    const std::vector<std::size_t> order = movedOrder(entries.size(), rows, before);
    std::vector<PlaylistEntry> moved;
    moved.reserve(order.size());
    for (const std::size_t old : order) {
        moved.push_back(std::move(entries[old]));
    }
    entries = std::move(moved);
    // The first moved one is where the first of `rows` (in their order) went.
    const std::vector<std::size_t> moving = sortedUnique(rows, order.size());
    if (moving.empty()) {
        return std::min(before, entries.size());
    }
    return static_cast<std::size_t>(std::ranges::find(order, moving.front()) - order.begin());
}

std::optional<std::size_t> rowAfterRemoving(std::size_t row, std::span<const std::size_t> rows)
{
    std::size_t below = 0;
    for (const std::size_t removed : sortedUnique(rows, std::numeric_limits<std::size_t>::max())) {
        if (removed == row) {
            return std::nullopt;
        }
        below += removed < row ? 1 : 0;
    }
    return row - below;
}

void removeEntries(Playlist& playlist, std::span<const std::size_t> rows)
{
    const std::vector<std::size_t> removing = sortedUnique(rows, playlist.entries.size());
    for (auto it = removing.rbegin(); it != removing.rend(); ++it) {
        playlist.entries.erase(playlist.entries.begin() + static_cast<std::ptrdiff_t>(*it));
    }
}

bool parsePlaylist(std::string_view text, PlaylistRead& read)
{
    read = PlaylistRead{};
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
        if (read.schema > playlistSchemaVersion) {
            read.notes.push_back("written by a newer flipSID (schema " +
                                 std::to_string(read.schema) + "); reading what this version "
                                 "knows, and keeping the rest");
        }
    }
    if (const auto name = top.string("name"); name && !name->empty()) {
        read.playlist.name = *name;
    }

    yyjson_val* entries = top.get("entries");
    if (entries != nullptr && !yyjson_is_arr(entries)) {
        top.note("entries", "expected an array");
        return true;
    }
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(entries);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "entries[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object");
            continue;
        }
        if (auto entry = readEntry(value, path, read.notes)) {
            read.playlist.entries.push_back(std::move(*entry));
        }
    }
    return true;
}

std::size_t dropCollectionFiles(Playlist& playlist)
{
    std::size_t dropped = 0;
    for (PlaylistEntry& entry : playlist.entries) {
        if (!entry.hvscPath.empty() && !entry.file.empty()) {
            entry.file.clear();
            ++dropped;
        }
    }
    return dropped;
}

namespace {

// With '/' for every separator and none at the end: a Windows folder and a file in it
// written with either compare.
std::string comparable(std::string_view path)
{
    std::string out(path);
    std::ranges::replace(out, '\\', '/');
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

// The rest of `file` after `root` ("/MUSICIANS/..."), both comparable(); empty when it
// isn't under it.
std::string_view underRoot(std::string_view file, std::string_view root)
{
    if (root.empty() || file.size() <= root.size() + 1 || !file.starts_with(root) || file[root.size()] != '/') {
        return {};
    }
    return file.substr(root.size());
}

} // namespace

std::optional<std::string> collectionRootOf(std::string_view hvscPath, std::string_view file)
{
    if (hvscPath.size() < 2 || hvscPath.front() != '/') {
        return std::nullopt;
    }
    const std::string path = comparable(file);
    if (path.size() <= hvscPath.size() || !path.ends_with(hvscPath)) {
        return std::nullopt;
    }
    // The file's own spelling, separators and all: it's compared comparable() anyway.
    std::string root(file.substr(0, file.size() - hvscPath.size()));
    if (comparable(root).empty()) {
        return std::nullopt; // "/MUSICIANS/..." itself says nothing of where it was
    }
    return root;
}

bool rebaseCollectionFile(std::string& hvscPath, std::string& file, std::span<const std::string> formerRoots,
                          std::string_view root)
{
    const std::string now = comparable(root);
    if (now.empty() || file.empty()) {
        return false;
    }
    const std::string path = comparable(file);
    std::string_view rest = underRoot(path, now);
    bool moved = false;
    if (rest.empty()) {
        for (const std::string& former : formerRoots) {
            const std::string was = comparable(former);
            if (was != now) {
                rest = underRoot(path, was);
                if (!rest.empty()) {
                    moved = true;
                    break;
                }
            }
        }
    }
    if (rest.empty()) {
        return false;
    }
    const std::string place(rest);
    bool changed = false;
    if (hvscPath.empty()) {
        hvscPath = place;
        changed = true;
    }
    if (moved) {
        // In the new folder's separators: "C:\HVSC" with backslashes, as Windows writes it.
        const char separator = root.find('/') == std::string_view::npos && root.find('\\') != std::string_view::npos
                                   ? '\\'
                                   : '/';
        std::string_view base = root;
        while (!base.empty() && (base.back() == '/' || base.back() == '\\')) {
            base.remove_suffix(1);
        }
        file = std::string(base) + place;
        if (separator != '/') {
            std::replace(file.begin() + static_cast<std::ptrdiff_t>(base.size()), file.end(), '/', separator);
        }
        changed = true;
    }
    return changed;
}

std::size_t rebaseCollectionFiles(Playlist& playlist, std::span<const std::string> formerRoots, std::string_view root)
{
    std::size_t changed = 0;
    for (PlaylistEntry& entry : playlist.entries) {
        changed += rebaseCollectionFile(entry.hvscPath, entry.file, formerRoots, root) ? 1 : 0;
    }
    return changed;
}

std::string serializePlaylist(const Playlist& playlist, std::string_view preserve)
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
    int schema = playlistSchemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }
    json::Writer top(doc.get(), root);
    top.integer("schema", schema);
    top.string("name", playlist.name);
    yyjson_mut_val* list = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "entries", list);
    for (const PlaylistEntry& entry : playlist.entries) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        yyjson_mut_arr_append(list, object);
        writeEntry(doc.get(), object, entry);
    }
    json::mergeMissing(doc.get(), root, oldRoot);
    return json::write(doc.get());
}

std::string m3uEntryJson(const PlaylistEntry& entry)
{
    // What the file's own lines say stays out: they're what another player reads, and may
    // be edited there.
    PlaylistEntry carried;
    carried.md5 = entry.md5;
    carried.lengthMs = entry.lengthMs;
    carried.chip = entry.chip;
    carried.profile = entry.profile;
    carried.sids = entry.sids;
    carried.marker = entry.marker;
    carried.extra = entry.extra;
    const json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc) {
        return {};
    }
    yyjson_mut_val* object = yyjson_mut_obj(doc.get());
    writeEntry(doc.get(), object, carried);
    return json::writeCompact(object);
}

std::optional<PlaylistEntry> parseM3uEntryJson(std::string_view text)
{
    std::string error;
    const json::Doc doc = json::parse(text, error);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    if (!yyjson_is_obj(root)) {
        return std::nullopt;
    }
    std::vector<std::string> notes;
    return readEntry(root, "", notes);
}

PlaylistStore::PlaylistStore(std::filesystem::path file) : path_(std::move(file)) {}

PlaylistRead PlaylistStore::load(Status* status)
{
    PlaylistRead read;
    std::vector<std::string> notes;
    const Status result = json::loadFile(
        path_, maxFileBytes, "the playlist",
        [&read](const std::string& text) { return parsePlaylist(text, read); }, preserved_, notes);
    if (result != Status::Loaded) {
        read.playlist = Playlist{};
    }
    read.notes.insert(read.notes.end(), notes.begin(), notes.end());
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
    return read;
}

bool PlaylistStore::save(const Playlist& playlist, std::string& error)
{
    if (saveRefused_) {
        error = fileio::utf8FromPath(path_.filename()) + " couldn't be read at startup, so it isn't replaced";
        return false;
    }
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
    std::string text =
        serializePlaylist(playlist, onDisk.empty() ? std::string_view(preserved_) : onDisk);
    if (text.empty()) {
        error = "couldn't write the playlist as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    return true;
}

bool PlaylistStore::rename(const std::filesystem::path& to, std::string& error)
{
    std::error_code code;
    if (!std::filesystem::exists(path_, code)) {
        path_ = to; // not saved yet: it's saved under the new name
        return true;
    }
    if (std::filesystem::exists(to, code) && !std::filesystem::equivalent(path_, to, code)) {
        error = fileio::utf8FromPath(to.filename()) + " is there already";
        return false;
    }
    // "party" to "Party" on a case-insensitive file system can be a rename to itself,
    // which does nothing: through another name first.
    std::filesystem::path from = path_;
    if (foldPlaylistId(fileio::utf8FromPath(from.filename())) ==
        foldPlaylistId(fileio::utf8FromPath(to.filename()))) {
        std::filesystem::path step = to;
        step += ".renaming";
        std::filesystem::rename(from, step, code);
        if (code) {
            error = code.message();
            return false;
        }
        from = step;
    }
    std::filesystem::rename(from, to, code);
    if (code) {
        error = code.message();
        if (from != path_) {
            std::error_code back;
            std::filesystem::rename(from, path_, back);
        }
        return false;
    }
    path_ = to;
    return true;
}

void PlayOrder::reset(std::size_t count, std::optional<std::size_t> current, bool shuffle,
                      std::uint32_t seed)
{
    order_.resize(count);
    std::iota(order_.begin(), order_.end(), std::size_t{0});
    gap_.reset();
    shuffle_ = shuffle;
    random_.seed(seed);
    if (current && *current >= count) {
        current.reset();
    }
    if (shuffle) {
        shuffleFrom(current, std::nullopt);
    }
}

void PlayOrder::shuffleFrom(std::optional<std::size_t> first, std::optional<std::size_t> notFirst)
{
    std::ranges::shuffle(order_, random_);
    if (first) {
        // It's playing already: it leads, and the rest follow in their shuffled order.
        const auto it = std::ranges::find(order_, *first);
        std::rotate(order_.begin(), it, it + 1);
    } else if (notFirst && order_.size() > 1 && order_.front() == *notFirst) {
        // A new round shouldn't start with what just ended it.
        std::swap(order_.front(), order_.back());
    }
}

void PlayOrder::update(std::span<const std::optional<std::size_t>> oldOf,
                       std::optional<std::size_t> current, std::optional<std::size_t> removedCurrent)
{
    if (removedCurrent) {
        const auto it = std::ranges::find(order_, *removedCurrent);
        gap_ = static_cast<std::size_t>(it - order_.begin());
        if (it == order_.end()) {
            gap_ = shuffle_ ? order_.size() : std::min(*removedCurrent, order_.size());
        }
    }
    if (!shuffle_) {
        // In order: in front of the first entry that came after it.
        if (gap_) {
            const std::size_t next = *gap_ < order_.size() ? order_[*gap_] : std::numeric_limits<std::size_t>::max();
            const std::size_t after = removedCurrent ? *removedCurrent + 1 : next;
            std::size_t place = oldOf.size();
            for (std::size_t i = 0; i < oldOf.size(); ++i) {
                if (oldOf[i] && *oldOf[i] >= after) {
                    place = i;
                    break;
                }
            }
            gap_ = place;
        }
        order_.resize(oldOf.size());
        std::iota(order_.begin(), order_.end(), std::size_t{0});
        return;
    }
    // Old numbers to new ones, for what's still there.
    std::size_t oldSize = 0;
    for (const auto& old : oldOf) {
        oldSize = old ? std::max(oldSize, *old + 1) : oldSize;
    }
    oldSize = std::max(oldSize, order_.empty() ? 0 : *std::ranges::max_element(order_) + 1);
    std::vector<std::optional<std::size_t>> newOf(oldSize);
    std::vector<std::size_t> added;
    for (std::size_t i = 0; i < oldOf.size(); ++i) {
        if (oldOf[i]) {
            newOf[*oldOf[i]] = i;
        } else {
            added.push_back(i);
        }
    }
    std::vector<std::size_t> order;
    std::optional<std::size_t> gap;
    for (std::size_t k = 0; k < order_.size(); ++k) {
        if (gap_ && *gap_ == k) {
            gap = order.size();
        }
        const std::size_t old = order_[k];
        if (old < newOf.size() && newOf[old]) {
            order.push_back(*newOf[old]);
        }
    }
    if (gap_ && !gap) {
        gap = order.size();
    }
    gap_ = gap;
    // Added ones at random places after the one playing, or the gap it left (all of them
    // when none plays).
    std::size_t from = gap_.value_or(0);
    if (current) {
        if (const auto it = std::ranges::find(order, *current); it != order.end()) {
            from = static_cast<std::size_t>(it - order.begin()) + 1;
        }
    }
    for (const std::size_t entry : added) {
        std::uniform_int_distribution<std::size_t> place(from, order.size());
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(place(random_)), entry);
    }
    order_ = std::move(order);
}

std::optional<std::size_t> PlayOrder::fromGap(int step, RepeatMode repeat)
{
    if (!gap_ || order_.empty()) {
        return std::nullopt;
    }
    const std::size_t gap = std::min(*gap_, order_.size());
    if (step > 0 && gap < order_.size()) {
        return order_[gap];
    }
    if (step < 0 && gap > 0) {
        return order_[gap - 1];
    }
    if (repeat != RepeatMode::All) {
        return std::nullopt;
    }
    if (step > 0) {
        if (shuffle_) {
            shuffleFrom(std::nullopt, std::nullopt);
        }
        return order_.front();
    }
    return order_.back();
}

std::optional<std::size_t> PlayOrder::next(std::size_t current, RepeatMode repeat)
{
    if (repeat == RepeatMode::One && current < order_.size()) {
        return current;
    }
    return skip(current, 1, repeat);
}

std::optional<std::size_t> PlayOrder::skip(std::size_t current, int step, RepeatMode repeat)
{
    if (order_.empty()) {
        return std::nullopt;
    }
    const auto it = std::ranges::find(order_, current);
    if (it == order_.end()) {
        // Not in the order (the playlist changed): from the start, or the end backwards.
        return step > 0 ? order_.front() : order_.back();
    }
    const auto at = static_cast<std::ptrdiff_t>(it - order_.begin());
    const auto size = static_cast<std::ptrdiff_t>(order_.size());
    const std::ptrdiff_t to = at + (step > 0 ? 1 : -1);
    if (to >= 0 && to < size) {
        return order_[static_cast<std::size_t>(to)];
    }
    if (repeat != RepeatMode::All) {
        return std::nullopt;
    }
    if (to >= size) {
        if (shuffle_) {
            shuffleFrom(std::nullopt, current);
        }
        return order_.front();
    }
    return order_.back();
}

std::vector<std::size_t> duplicateRows(const Playlist& playlist)
{
    std::vector<std::size_t> rows;
    std::set<std::pair<std::string, std::uint32_t>> seen;
    for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
        const PlaylistEntry& entry = playlist.entries[i];
        if (!seen.emplace(entry.md5.hex(), entry.subtune).second) {
            rows.push_back(i);
        }
    }
    return rows;
}

std::vector<bool> newEntries(const Playlist& playlist, std::span<const PlaylistEntry> entries)
{
    std::set<std::pair<std::string, std::uint32_t>> seen;
    for (const PlaylistEntry& entry : playlist.entries) {
        seen.emplace(entry.md5.hex(), entry.subtune);
    }
    std::vector<bool> fresh;
    fresh.reserve(entries.size());
    for (const PlaylistEntry& entry : entries) {
        fresh.push_back(seen.emplace(entry.md5.hex(), entry.subtune).second);
    }
    return fresh;
}

std::optional<std::size_t> findEntryNear(const Playlist& playlist, const library::Md5& md5,
                                         std::uint32_t subtune, std::size_t hint)
{
    std::optional<std::size_t> best;
    std::size_t bestDistance = 0;
    for (std::size_t i = 0; i < playlist.entries.size(); ++i) {
        const PlaylistEntry& entry = playlist.entries[i];
        if (entry.md5 != md5 || entry.subtune != subtune) {
            continue;
        }
        const std::size_t distance = i > hint ? i - hint : hint - i;
        if (!best || distance < bestDistance) {
            best = i;
            bestDistance = distance;
        }
    }
    return best;
}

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

Playlist mergePlaylists(const Playlist& base, const Playlist& ours, const Playlist& theirs)
{
    const auto oursFrom = matchEntries(base, ours);
    const auto theirsFrom = matchEntries(base, theirs);
    // Base entry -> ours that kept it.
    std::vector<std::optional<std::size_t>> oursOf(base.entries.size());
    for (std::size_t i = 0; i < oursFrom.size(); ++i) {
        if (oursFrom[i]) {
            oursOf[*oursFrom[i]] = i;
        }
    }
    // What both added, the same tune and subtune: once, as the file has it.
    Playlist addedByUs;
    std::vector<std::size_t> addedRows;
    for (std::size_t i = 0; i < ours.entries.size(); ++i) {
        if (!oursFrom[i]) {
            addedByUs.entries.push_back(ours.entries[i]);
            addedRows.push_back(i);
        }
    }
    Playlist addedByThem;
    for (std::size_t i = 0; i < theirs.entries.size(); ++i) {
        if (!theirsFrom[i]) {
            addedByThem.entries.push_back(theirs.entries[i]);
        }
    }
    const auto bothAdded = matchEntries(addedByThem, addedByUs);

    Playlist merged;
    merged.name = ours.name != base.name ? ours.name : theirs.name;
    for (std::size_t i = 0; i < theirs.entries.size(); ++i) {
        const PlaylistEntry& entry = theirs.entries[i];
        if (const auto b = theirsFrom[i]) {
            const auto o = oursOf[*b];
            if (!o) {
                continue; // removed here
            }
            // Changed here (and maybe there too): this session's.
            merged.entries.push_back(ours.entries[*o] != base.entries[*b] ? ours.entries[*o] : entry);
        } else {
            merged.entries.push_back(entry);
        }
    }
    for (std::size_t k = 0; k < addedByUs.entries.size(); ++k) {
        if (!bothAdded[k]) {
            merged.entries.push_back(addedByUs.entries[k]);
        }
    }
    return merged;
}

std::string newPlaylistId(std::span<const std::string> taken)
{
    static std::mt19937 random{std::random_device{}()};
    for (;;) {
        char id[9];
        std::snprintf(id, sizeof(id), "%08x", static_cast<unsigned>(random()));
        if (std::ranges::find(taken, std::string_view(id)) == taken.end()) {
            return id;
        }
    }
}

bool isGeneratedPlaylistId(std::string_view id)
{
    return id.size() == 8 && std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9');
    });
}

bool isPlaylistId(std::string_view id)
{
    return !id.empty() && id.front() != '.';
}

std::vector<std::string> playlistIdsIn(const std::filesystem::path& folder)
{
    std::vector<std::string> ids;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        const std::filesystem::path& path = it->path();
        if (foldPlaylistId(fileio::utf8FromPath(path.extension())) != ".json" ||
            !it->is_regular_file(error)) {
            continue;
        }
        // The bytes the file system has (an "ö" may be one code point or two): rebuilding
        // the name from typed text could name another file.
        const std::string id = fileio::utf8FromPath(path.stem());
        if (isPlaylistId(id)) {
            ids.push_back(id);
        }
    }
    std::ranges::sort(ids);
    return ids;
}

std::string foldPlaylistId(std::string_view text)
{
    std::string folded(text);
    std::ranges::transform(folded, folded.begin(), [](unsigned char c) {
        return c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    });
    return folded;
}

std::string uniquePlaylistFileStem(std::string_view name,
                                   const std::function<bool(const std::string& folded)>& taken)
{
    std::string base = playlistFileName(name);
    std::string stem = base;
    for (int n = 2; taken(foldPlaylistId(stem)); ++n) {
        char number[16];
        std::snprintf(number, sizeof(number), "-%03d", n);
        stem = base + number;
    }
    return stem;
}

std::string uniquePlaylistName(std::string_view wanted, std::span<const std::string> taken)
{
    while (!wanted.empty() && wanted.front() == ' ') {
        wanted.remove_prefix(1);
    }
    while (!wanted.empty() && wanted.back() == ' ') {
        wanted.remove_suffix(1);
    }
    const std::string base = wanted.empty() ? std::string("Playlist") : std::string(wanted);
    const auto lower = [](std::string text) {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    const auto isTaken = [&](const std::string& name) {
        return std::ranges::any_of(taken, [&](const std::string& t) { return lower(t) == lower(name); });
    };
    std::string name = base;
    for (int n = 2; isTaken(name); ++n) {
        name = base + " " + std::to_string(n);
    }
    return name;
}

} // namespace flipsid
