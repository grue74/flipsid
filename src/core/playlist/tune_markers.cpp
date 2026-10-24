// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/playlist/tune_markers.h>

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace flipsid {
namespace {

// About 120 bytes a marker: 4 MB is every tune of HVSC several times over.
constexpr std::uintmax_t maxFileBytes = 4 * 1024 * 1024;

void writeKnown(json::Writer& writer, const TuneMarkers::Key& key, const TuneMarker& marker)
{
    writer.string("md5", key.first.hex());
    if (key.second != 0) {
        writer.integer("subtune", key.second);
    }
    if (!marker.hvscPath.empty()) {
        writer.string("path", marker.hvscPath);
    }
    writer.string("marker", marker.marker);
}

} // namespace

std::string TuneMarkers::find(const library::Md5& md5, std::uint32_t subtune) const
{
    const auto it = markers_.find({md5, subtune});
    return it != markers_.end() ? it->second.marker : std::string();
}

bool TuneMarkers::set(const library::Md5& md5, std::uint32_t subtune, std::string marker, std::string hvscPath)
{
    const Key key{md5, subtune};
    if (marker.empty()) {
        return markers_.erase(key) != 0;
    }
    TuneMarker& slot = markers_[key];
    if (slot.marker == marker && (hvscPath.empty() || slot.hvscPath == hvscPath)) {
        return false;
    }
    slot.marker = std::move(marker);
    if (!hvscPath.empty()) {
        slot.hvscPath = std::move(hvscPath);
    }
    return true;
}

TuneMarkers::Reconciled TuneMarkers::reconcile(
    const std::function<bool(const library::Md5&)>& has,
    const std::function<std::optional<library::Md5>(const std::string&)>& md5At)
{
    Reconciled result;
    std::map<Key, TuneMarker> kept;
    for (auto& [key, marker] : markers_) {
        if (has(key.first)) {
            kept.insert_or_assign(key, std::move(marker));
            continue;
        }
        const auto now = marker.hvscPath.empty() ? std::nullopt : md5At(marker.hvscPath);
        if (now) {
            // A marker the moved-to tune has already stays as it is.
            kept.emplace(Key{*now, key.second}, std::move(marker));
            ++result.moved;
        } else {
            ++result.removed;
        }
    }
    markers_ = std::move(kept);
    return result;
}

bool parseTuneMarkers(std::string_view text, TuneMarkers& markers, std::vector<std::string>& notes)
{
    markers = TuneMarkers{};
    std::string error;
    const json::Doc doc = json::parse(text, error);
    if (!doc) {
        notes.push_back("not valid JSON: " + error);
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        notes.push_back("not a JSON object");
        return false;
    }
    const json::Reader top(root, "", &notes);
    if (const auto schema = top.integer("schema", 1, std::numeric_limits<int>::max());
        schema && *schema > tuneMarkersSchemaVersion) {
        notes.push_back("written by a newer flipSID (schema " + std::to_string(*schema) +
                        "); reading what this version knows, and keeping the rest");
    }
    // What a marker has in this version, to tell the members it doesn't know.
    const json::MutDoc known(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* knownMarker = yyjson_mut_obj(known.get());
    {
        json::Writer writer(known.get(), knownMarker);
        writeKnown(writer, TuneMarkers::Key{library::Md5{}, 1}, TuneMarker{"-", "-", {}});
    }
    yyjson_val* list = top.get("markers");
    if (list != nullptr && !yyjson_is_arr(list)) {
        top.note("markers", "expected an array");
        return true;
    }
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "markers[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            notes.push_back(path + ": expected an object");
            continue;
        }
        const json::Reader reader(value, path, &notes);
        const auto md5 = reader.string("md5");
        const auto parsed = md5 ? library::Md5::fromHex(*md5) : std::nullopt;
        if (!parsed) {
            reader.note("md5", "missing or not 32 hex digits; skipped");
            continue;
        }
        std::uint32_t subtune = 0;
        if (reader.get("subtune") != nullptr) {
            if (const auto number = reader.integer("subtune", 1, 256)) {
                subtune = static_cast<std::uint32_t>(*number);
            } else {
                continue; // noted
            }
        }
        const auto colour = reader.string("marker");
        if (!colour || colour->empty()) {
            reader.note("marker", "missing; skipped");
            continue;
        }
        TuneMarker marker{*colour, reader.string("path").value_or(std::string()), {}};
        if (yyjson_mut_val* extra = json::missingMembers(known.get(), value, knownMarker)) {
            marker.extra = json::writeCompact(json::sortedCopy(known.get(), extra));
        }
        // The last of two for a tune wins, as in Songlengths.
        markers.markers_[{*parsed, subtune}] = std::move(marker);
    }
    return true;
}

std::string serializeTuneMarkers(const TuneMarkers& markers, std::string_view preserve)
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
    int schema = tuneMarkersSchemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }
    json::Writer top(doc.get(), root);
    top.integer("schema", schema);
    yyjson_mut_val* list = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "markers", list);
    for (const auto& [key, marker] : markers.markers()) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        yyjson_mut_arr_append(list, object);
        json::Writer writer(doc.get(), object);
        writeKnown(writer, key, marker);
        if (!marker.extra.empty()) {
            std::string error;
            const json::Doc extra = json::parse(marker.extra, error);
            json::mergeMissing(doc.get(), object, extra ? yyjson_doc_get_root(extra.get()) : nullptr);
        }
    }
    json::mergeMissing(doc.get(), root, oldRoot);
    return json::write(doc.get());
}

TuneMarkersStore::TuneMarkersStore(std::filesystem::path file) : path_(std::move(file)) {}

TuneMarkers TuneMarkersStore::load(std::vector<std::string>& notes, Status* status)
{
    TuneMarkers markers;
    const Status result = json::loadFile(
        path_, maxFileBytes, "the markers",
        [&](const std::string& text) { return parseTuneMarkers(text, markers, notes); }, preserved_, notes);
    if (result != Status::Loaded) {
        markers = TuneMarkers{};
    }
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
    return markers;
}

bool TuneMarkersStore::save(const TuneMarkers& markers, std::string& error)
{
    if (saveRefused_) {
        error = "markers.json couldn't be read at startup, so it isn't replaced";
        return false;
    }
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
    std::string text = serializeTuneMarkers(markers, onDisk.empty() ? std::string_view(preserved_) : onDisk);
    if (text.empty()) {
        error = "couldn't write the markers as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    return true;
}

} // namespace flipsid
