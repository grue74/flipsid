// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/playlist/tune_overrides.h>

#include <flipsid/common/file_io.h>
#include <flipsid/playlist/playlist.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>
#include <utility>

namespace flipsid {
namespace {

// About 150 bytes a tune: 4 MB is every tune of HVSC several times over.
constexpr std::uintmax_t maxFileBytes = 4 * 1024 * 1024;

void writeKnown(json::Writer& writer, const library::Md5& md5, const TuneOverride& override)
{
    writer.string("md5", md5.hex());
    if (!override.hvscPath.empty()) {
        writer.string("path", override.hvscPath);
    }
    if (override.chip != 0) {
        writer.string("chip", chipOverrideName(override.chip));
    }
    if (!override.profile.empty()) {
        writer.string("profile", override.profile);
    }
    if (!override.sids.empty()) {
        writer.strings("sids", override.sids);
    }
    if (!override.subtuneSids.empty()) {
        json::Writer subtunes = writer.object("subtuneSids");
        for (const auto& [subtune, sids] : override.subtuneSids) {
            subtunes.strings(std::to_string(subtune), sids);
        }
    }
}

} // namespace

std::uint16_t headerChip(const library::LibraryTune& tune)
{
    using library::SidModel;
    const auto only = [&tune](SidModel model) {
        return tune.hasHeader && tune.sidModels == (1u << static_cast<unsigned>(model));
    };
    return only(SidModel::Mos6581) ? 6581 : only(SidModel::Mos8580) ? 8580 : 0;
}

std::uint16_t entryBaseChip(std::uint16_t headerChip, const TuneOverride* everywhere)
{
    if (everywhere != nullptr && !everywhere->profile.empty()) {
        return 0;
    }
    return everywhere != nullptr && everywhere->chip != 0 ? everywhere->chip : headerChip;
}

const TuneOverride* TuneOverrides::find(const library::Md5& md5) const
{
    const auto it = tunes_.find(md5);
    return it != tunes_.end() ? &it->second : nullptr;
}

void TuneOverrides::set(const library::Md5& md5, TuneOverride override)
{
    if (override.any()) {
        tunes_[md5] = std::move(override);
    } else {
        tunes_.erase(md5);
    }
}

bool parseTuneOverrides(std::string_view text, TuneOverrides& overrides, std::vector<std::string>& notes)
{
    overrides = TuneOverrides{};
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
        schema && *schema > tuneOverridesSchemaVersion) {
        notes.push_back("written by a newer flipSID (schema " + std::to_string(*schema) +
                        "); reading what this version knows, and keeping the rest");
    }
    // What a tune has in this version, to tell the members it doesn't know.
    const json::MutDoc known(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* knownTune = yyjson_mut_obj(known.get());
    {
        json::Writer writer(known.get(), knownTune);
        TuneOverride all{6581, "-", "-", {}};
        all.sids = {"-"};
        writeKnown(writer, library::Md5{}, all);
        // Not an object here: its subtunes are this version's whatever their numbers.
        writer.string("subtuneSids", "-");
    }
    yyjson_val* tunes = top.get("tunes");
    if (tunes != nullptr && !yyjson_is_arr(tunes)) {
        top.note("tunes", "expected an array");
        return true;
    }
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(tunes);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "tunes[" + std::to_string(index++) + "]";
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
        TuneOverride override;
        if (const auto hvscPath = reader.string("path")) {
            override.hvscPath = *hvscPath;
        }
        if (const auto chip = reader.string("chip"); chip && !chip->empty()) {
            override.chip = chipOverrideFromName(*chip);
            if (override.chip == 0) {
                reader.note("chip", "expected \"6581\" or \"8580\"; playing the tune's own chip");
            }
        }
        if (const auto profile = reader.string("profile")) {
            override.profile = *profile;
        }
        if (auto sids = reader.strings("sids")) {
            override.sids = std::move(*sids);
        }
        if (const json::Reader subtunes = reader.object("subtuneSids"); subtunes.valid()) {
            yyjson_obj_iter members = yyjson_obj_iter_with(subtunes.value());
            while (yyjson_val* key = yyjson_obj_iter_next(&members)) {
                const std::string name(yyjson_get_str(key), yyjson_get_len(key));
                char* end = nullptr;
                const unsigned long subtune = std::strtoul(name.c_str(), &end, 10);
                if (name.empty() || *end != '\0' || subtune < 1 || subtune > 256) {
                    subtunes.note(name, "expected a subtune's number, 1 to 256; skipped");
                    continue;
                }
                if (auto sids = subtunes.strings(name); sids && !sids->empty()) {
                    override.subtuneSids[static_cast<std::uint32_t>(subtune)] = std::move(*sids);
                }
            }
        }
        if (yyjson_mut_val* extra = json::missingMembers(known.get(), value, knownTune)) {
            override.extra = json::writeCompact(json::sortedCopy(known.get(), extra));
        }
        // The last of two for a tune wins, as in Songlengths.
        overrides.set(*parsed, std::move(override));
    }
    return true;
}

std::string serializeTuneOverrides(const TuneOverrides& overrides, std::string_view preserve)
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
    int schema = tuneOverridesSchemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }
    json::Writer top(doc.get(), root);
    top.integer("schema", schema);
    yyjson_mut_val* list = yyjson_mut_arr(doc.get());
    yyjson_mut_obj_add_val(doc.get(), root, "tunes", list);
    for (const auto& [md5, override] : overrides.tunes()) {
        yyjson_mut_val* object = yyjson_mut_obj(doc.get());
        yyjson_mut_arr_append(list, object);
        json::Writer writer(doc.get(), object);
        writeKnown(writer, md5, override);
        if (!override.extra.empty()) {
            std::string error;
            const json::Doc extra = json::parse(override.extra, error);
            json::mergeMissing(doc.get(), object, extra ? yyjson_doc_get_root(extra.get()) : nullptr);
        }
    }
    json::mergeMissing(doc.get(), root, oldRoot);
    return json::write(doc.get());
}

TuneOverridesStore::TuneOverridesStore(std::filesystem::path file) : path_(std::move(file)) {}

TuneOverrides TuneOverridesStore::load(std::vector<std::string>& notes, Status* status)
{
    TuneOverrides overrides;
    const Status result = json::loadFile(
        path_, maxFileBytes, "the tune overrides",
        [&](const std::string& text) { return parseTuneOverrides(text, overrides, notes); },
        preserved_, notes);
    if (result != Status::Loaded) {
        overrides = TuneOverrides{};
    }
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
    return overrides;
}

bool TuneOverridesStore::save(const TuneOverrides& overrides, std::string& error)
{
    if (saveRefused_) {
        error = "overrides.json couldn't be read at startup, so it isn't replaced";
        return false;
    }
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
    std::string text =
        serializeTuneOverrides(overrides, onDisk.empty() ? std::string_view(preserved_) : onDisk);
    if (text.empty()) {
        error = "couldn't write the tune overrides as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    return true;
}

} // namespace flipsid
