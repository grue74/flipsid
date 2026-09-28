// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/settings/settings.h>

#include <flipsid/common/file_io.h>
#include <flipsid/engines/chip_presets.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <system_error>
#include <utility>

namespace flipsid {
namespace {

// A settings file is a few KB; anything this big isn't one, and gets the corrupt file's
// treatment rather than being read into memory.
constexpr std::uintmax_t maxFileBytes = 1024 * 1024;

// JSON spellings, in enum order.
constexpr std::array<std::string_view, 2> engineNames{"residfp", "resid"};
constexpr std::array<std::string_view, 2> samplingNames{"interpolate", "resample"};
constexpr std::array<std::string_view, 3> chipNames{"auto", "6581", "8580"};
constexpr std::array<std::string_view, 3> clockNames{"auto", "pal", "ntsc"};
constexpr std::array<std::string_view, 3> waveformNames{"average", "weak", "strong"};
constexpr std::string_view customPresetKey = "custom";

template <typename Enum, std::size_t N>
std::string_view nameOf(const std::array<std::string_view, N>& names, Enum value)
{
    const auto index = static_cast<std::size_t>(value);
    return index < N ? names[index] : names[0];
}

template <typename Enum, std::size_t N>
void readEnum(const json::Reader& reader, std::string_view key,
              const std::array<std::string_view, N>& names, Enum& value)
{
    if (const auto index = reader.oneOf(key, names)) {
        value = static_cast<Enum>(*index);
    }
}

template <typename Preset>
std::string_view presetKey(Preset preset)
{
    const ChipPreset* p = chipPreset(preset);
    return p != nullptr ? p->key : customPresetKey;
}

// A preset's name only means something while the values are its values: a file edited by
// hand (or by a version with other preset values) makes it Custom.
template <typename Preset>
void checkPreset(EngineSettings& settings, Preset& preset, ChipModel model,
                 const json::Reader& reader, std::string_view key)
{
    const ChipPreset* p = chipPreset(preset);
    if (p != nullptr && chipValues(settings, model) != p->values) {
        reader.note(key, "the values aren't the preset's any more; it's Custom now");
        preset = Preset::Custom;
    }
}

void readPresets(const json::Reader& reader, EngineSettings& settings)
{
    if (const auto key = reader.string("preset6581")) {
        if (*key == customPresetKey) {
            settings.preset6581 = Preset6581::Custom;
        } else if (const auto preset = preset6581FromKey(*key)) {
            settings.preset6581 = *preset;
        } else {
            reader.note("preset6581", "unknown preset \"" + *key + "\"");
        }
    }
    if (const auto key = reader.string("preset8580")) {
        if (*key == customPresetKey) {
            settings.preset8580 = Preset8580::Custom;
        } else if (const auto preset = preset8580FromKey(*key)) {
            settings.preset8580 = *preset;
        } else {
            reader.note("preset8580", "unknown preset \"" + *key + "\"");
        }
    }
}

std::uint32_t clampSeconds(std::uint32_t seconds)
{
    return std::min(seconds, maxSilenceSeconds);
}

float finiteVolume(float volume)
{
    return std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.0f) : 1.0f;
}

double finiteOr(double value, double fallback)
{
    return std::isfinite(value) ? value : fallback;
}

} // namespace

void readEngineSettings(const json::Reader& reader, EngineSettings& settings)
{
    if (!reader.valid()) {
        return;
    }
    readEnum(reader, "engine", engineNames, settings.engine);
    readEnum(reader, "sampling", samplingNames, settings.sampling);
    if (const auto value = reader.boolean("fastSampling")) {
        settings.fastSampling = *value;
    }
    if (const auto value = reader.boolean("dither")) {
        settings.dither = *value;
    }
    if (const auto value = reader.boolean("filter")) {
        settings.filter = *value;
    }
    readEnum(reader, "chip", chipNames, settings.chip);
    readEnum(reader, "clock", clockNames, settings.clock);
    if (const auto value = reader.boolean("digiBoost")) {
        settings.digiBoost = *value;
    }
    // A named preset brings its values, so a file may name it alone; values given
    // explicitly then override them.
    readPresets(reader, settings);
    applyPreset(settings, settings.preset6581);
    applyPreset(settings, settings.preset8580);
    if (const auto value = reader.number("filter6581Curve", 0.0, 1.0)) {
        settings.filter6581Curve = *value;
    }
    if (const auto value = reader.number("filter8580Curve", 0.0, 1.0)) {
        settings.filter8580Curve = *value;
    }
    readEnum(reader, "combinedWaveforms6581", waveformNames, settings.combinedWaveforms6581);
    readEnum(reader, "combinedWaveforms8580", waveformNames, settings.combinedWaveforms8580);
    if (const auto value = reader.number("residBias6581", -maxResidBias6581, maxResidBias6581)) {
        settings.residBias6581 = *value;
    }
    if (const auto value = reader.number("residBias8580", -maxResidBias8580, maxResidBias8580)) {
        settings.residBias8580 = *value;
    }
    if (const auto value = reader.boolean("stereo")) {
        settings.stereo = *value;
    }
    checkPreset(settings, settings.preset6581, ChipModel::Mos6581, reader, "preset6581");
    checkPreset(settings, settings.preset8580, ChipModel::Mos8580, reader, "preset8580");
}

void writeEngineSettings(json::Writer& writer, const EngineSettings& settings)
{
    const EngineSettings defaults;
    writer.string("engine", nameOf(engineNames, settings.engine));
    writer.string("sampling", nameOf(samplingNames, settings.sampling));
    writer.boolean("fastSampling", settings.fastSampling);
    writer.boolean("dither", settings.dither);
    writer.boolean("filter", settings.filter);
    writer.string("chip", nameOf(chipNames, settings.chip));
    writer.string("clock", nameOf(clockNames, settings.clock));
    writer.boolean("digiBoost", settings.digiBoost);
    writer.string("preset6581", presetKey(settings.preset6581));
    writer.string("preset8580", presetKey(settings.preset8580));
    writer.number("filter6581Curve", finiteOr(settings.filter6581Curve, defaults.filter6581Curve));
    writer.number("filter8580Curve", finiteOr(settings.filter8580Curve, defaults.filter8580Curve));
    writer.string("combinedWaveforms6581", nameOf(waveformNames, settings.combinedWaveforms6581));
    writer.string("combinedWaveforms8580", nameOf(waveformNames, settings.combinedWaveforms8580));
    writer.number("residBias6581", finiteOr(settings.residBias6581, defaults.residBias6581));
    writer.number("residBias8580", finiteOr(settings.residBias8580, defaults.residBias8580));
    writer.boolean("stereo", settings.stereo);
}

bool parseSettings(std::string_view text, SettingsRead& read)
{
    read = SettingsRead{};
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
    Settings& s = read.settings;

    if (const auto schema = top.integer("schema", 1, std::numeric_limits<int>::max())) {
        read.schema = static_cast<int>(*schema);
        if (read.schema > Settings::schemaVersion) {
            read.notes.push_back("written by a newer flipSID (schema " +
                                 std::to_string(read.schema) + "); reading what this version "
                                 "knows, and keeping the rest");
        }
    } else if (top.get("schema") == nullptr) {
        read.notes.push_back("schema: missing; reading it as schema " +
                             std::to_string(Settings::schemaVersion));
    }

    const json::Reader paths = top.object("paths");
    if (const auto value = paths.string("hvsc")) {
        s.hvscPath = *value;
    }
    if (const auto value = paths.string("songlengths")) {
        s.songlengthsPath = *value;
    }
    if (const auto value = paths.string("stil")) {
        s.stilPath = *value;
    }
    if (const auto value = paths.string("roms")) {
        s.romDirectory = *value;
    }

    readEngineSettings(top.object("engine"), s.engine);
    if (std::string why; !isValid(s.engine, &why)) {
        // Every member was range-checked, so this would be a combination.
        read.notes.push_back("engine: " + why + "; using the defaults");
        s.engine = EngineSettings{};
    }

    const json::Reader output = top.object("output");
    if (const auto value = output.string("device")) {
        s.outputDevice = *value;
    }
    if (const auto value = output.number("volume", 0.0, 1.0)) {
        s.volume = static_cast<float>(*value);
    }
    if (const auto value = output.boolean("muted")) {
        s.muted = *value;
    }

    const json::Reader playback = top.object("playback");
    if (const auto value = playback.integer("defaultSongLengthMs", minSongLengthMs, maxSongLengthMs)) {
        s.defaultSongLengthMs = static_cast<std::uint32_t>(*value);
    }
    if (const auto value = playback.integer("silenceSeconds", 0, maxSilenceSeconds)) {
        s.silenceSeconds = static_cast<std::uint32_t>(*value);
    }
    if (const auto value = playback.integer("fadeOutMs", 0, maxFadeOutMs)) {
        s.fadeOutMs = static_cast<std::uint32_t>(*value);
    }
    if (const auto value = playback.boolean("playForever")) {
        s.playForever = *value;
    }

    const json::Reader ui = top.object("ui");
    if (const auto value = ui.string("lastDirectory")) {
        s.lastDirectory = *value;
    }
    const json::Reader panels = ui.object("panels");
    if (panels.valid()) {
        yyjson_obj_iter iter = yyjson_obj_iter_with(panels.value());
        while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
            const std::string name(yyjson_get_str(key), yyjson_get_len(key));
            if (const auto open = panels.boolean(name)) {
                s.panels[name] = *open;
            }
        }
    }
    const json::Reader window = ui.object("window");
    constexpr std::int64_t maxCoordinate = 1 << 20;
    const auto width = window.integer("width", 0, maxCoordinate);
    const auto height = window.integer("height", 0, maxCoordinate);
    if (width && height) {
        s.window.width = static_cast<int>(*width);
        s.window.height = static_cast<int>(*height);
    }
    const auto x = window.integer("x", -maxCoordinate, maxCoordinate);
    const auto y = window.integer("y", -maxCoordinate, maxCoordinate);
    if (x && y) {
        s.window.hasPosition = true;
        s.window.x = static_cast<int>(*x);
        s.window.y = static_cast<int>(*y);
    }
    if (const auto value = window.boolean("maximized")) {
        s.window.maximized = *value;
    }
    return true;
}

namespace {

// Member by member, recursively: where ours has the value base has (it hasn't changed here
// since the file was read or written), the file's own value goes in instead, when the file
// has one. The schema is ours to decide.
void takeUnchanged(yyjson_mut_doc* doc, yyjson_mut_val* ours, yyjson_mut_val* base,
                   yyjson_val* file, bool top)
{
    if (!yyjson_mut_is_obj(ours) || !yyjson_mut_is_obj(base) || !yyjson_is_obj(file)) {
        return;
    }
    yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(ours);
    while (yyjson_mut_val* key = yyjson_mut_obj_iter_next(&iter)) {
        const char* name = yyjson_mut_get_str(key);
        const std::size_t length = yyjson_mut_get_len(key);
        if (top && std::string_view(name, length) == "schema") {
            continue;
        }
        yyjson_mut_val* value = yyjson_mut_obj_iter_get_val(key);
        yyjson_mut_val* before = yyjson_mut_obj_getn(base, name, length);
        yyjson_val* theirs = yyjson_obj_getn(file, name, length);
        if (before == nullptr || theirs == nullptr) {
            continue;
        }
        if (yyjson_mut_is_obj(value)) {
            takeUnchanged(doc, value, before, theirs, false);
        } else if (yyjson_mut_equals(value, before)) {
            // Replaces the value where it is, which leaves the iteration alone.
            yyjson_mut_obj_replace(ours, key, yyjson_val_mut_copy(doc, theirs));
        }
    }
}

void writeSettings(json::Writer& top, const Settings& s, int schema)
{
    top.integer("schema", schema);

    json::Writer paths = top.object("paths");
    paths.stringOrNull("hvsc", s.hvscPath);
    paths.stringOrNull("songlengths", s.songlengthsPath);
    paths.stringOrNull("stil", s.stilPath);
    paths.stringOrNull("roms", s.romDirectory);

    json::Writer engine = top.object("engine");
    writeEngineSettings(engine, s.engine);

    json::Writer output = top.object("output");
    output.stringOrNull("device", s.outputDevice);
    output.floatNumber("volume", finiteVolume(s.volume));
    output.boolean("muted", s.muted);

    json::Writer playback = top.object("playback");
    playback.integer("defaultSongLengthMs",
                     std::clamp(s.defaultSongLengthMs, minSongLengthMs, maxSongLengthMs));
    playback.integer("silenceSeconds", clampSeconds(s.silenceSeconds));
    playback.integer("fadeOutMs", std::min(s.fadeOutMs, maxFadeOutMs));
    playback.boolean("playForever", s.playForever);

    json::Writer ui = top.object("ui");
    ui.stringOrNull("lastDirectory", s.lastDirectory);
    json::Writer panels = ui.object("panels");
    for (const auto& [name, open] : s.panels) {
        panels.boolean(name, open);
    }
    json::Writer window = ui.object("window");
    if (s.window.width > 0 && s.window.height > 0) {
        window.integer("width", s.window.width);
        window.integer("height", s.window.height);
    }
    if (s.window.hasPosition) {
        window.integer("x", s.window.x);
        window.integer("y", s.window.y);
    }
    window.boolean("maximized", s.window.maximized);
}

} // namespace

std::string serializeSettings(const Settings& s, std::string_view preserve, const Settings* base)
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
    int schema = Settings::schemaVersion;
    if (yyjson_val* oldSchema = yyjson_obj_get(oldRoot, "schema"); yyjson_is_int(oldSchema)) {
        // A newer version's file stays theirs: it keeps its schema, so that version doesn't
        // take it for an old file to migrate.
        schema = static_cast<int>(std::clamp<std::int64_t>(yyjson_get_sint(oldSchema), schema,
                                                           std::numeric_limits<int>::max()));
    }

    json::Writer top(doc.get(), root);
    writeSettings(top, s, schema);
    if (base != nullptr && oldRoot != nullptr) {
        yyjson_mut_val* baseRoot = yyjson_mut_obj(doc.get());
        json::Writer baseTop(doc.get(), baseRoot);
        writeSettings(baseTop, *base, schema);
        takeUnchanged(doc.get(), root, baseRoot, oldRoot, true);
    }
    json::mergeMissing(doc.get(), root, oldRoot);
    return json::write(doc.get());
}

SettingsStore::SettingsStore(std::filesystem::path file) : path_(std::move(file)) {}

std::filesystem::path SettingsStore::badCopyPath() const
{
    std::filesystem::path bad = path_;
    bad += ".bad";
    return bad;
}

SettingsRead SettingsStore::load(Status* status)
{
    const auto report = [status](Status value) {
        if (status != nullptr) {
            *status = value;
        }
    };
    preserved_.clear();
    base_ = Settings{};
    saveRefused_ = false;

    SettingsRead read;
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) {
        if (ec) {
            // Can't even tell: don't risk replacing a file that is there.
            saveRefused_ = true;
            read.notes.push_back("can't check for " + fileio::utf8FromPath(path_) + ": " +
                                 ec.message() + "; not saving settings this session");
            report(Status::Unreadable);
        } else {
            report(Status::Missing);
        }
        return read;
    }

    std::string text;
    std::string error;
    const std::uintmax_t size = std::filesystem::file_size(path_, ec);
    const bool tooLarge = !ec && size > maxFileBytes;
    if (!tooLarge && !fileio::readWholeFile(path_, text, error, maxFileBytes)) {
        saveRefused_ = true;
        read.notes.push_back("can't read " + fileio::utf8FromPath(path_) + ": " + error +
                             "; not saving settings this session");
        report(Status::Unreadable);
        return read;
    }

    if (!tooLarge && parseSettings(text, read)) {
        preserved_ = std::move(text);
        base_ = read.settings;
        report(Status::Loaded);
        return read;
    }

    // Not settings at all. Keep a copy for the user (and for a bug report), then start
    // from the defaults; the next save replaces the file.
    if (tooLarge) {
        read.notes.push_back("the file is too large (" + std::to_string(size) + " bytes)");
    }
    const std::filesystem::path bad = badCopyPath();
    std::filesystem::copy_file(path_, bad, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        read.notes.push_back("couldn't keep a copy as " + fileio::utf8FromPath(bad) + ": " +
                             ec.message());
    } else {
        read.notes.push_back("kept a copy as " + fileio::utf8FromPath(bad));
    }
    report(Status::Corrupt);
    return read;
}

bool SettingsStore::save(const Settings& settings, std::string& error)
{
    if (saveRefused_) {
        error = "the settings file couldn't be read at startup, so it isn't replaced";
        return false;
    }
    // The file as it is now, which another flipSID or a hand edit may have changed since
    // it was read; what it has that this process didn't change stays as it is there.
    std::string onDisk;
    std::string readError;
    if (fileio::readWholeFile(path_, onDisk, readError, maxFileBytes)) {
        std::string parseError;
        const json::Doc doc = json::parse(onDisk, parseError);
        if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc.get()))) {
            onDisk.clear();
        }
    }
    std::string text =
        serializeSettings(settings, onDisk.empty() ? std::string_view(preserved_) : onDisk, &base_);
    if (text.empty()) {
        error = "couldn't write the settings as JSON";
        return false;
    }
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
    preserved_ = std::move(text);
    base_ = settings;
    return true;
}

} // namespace flipsid
