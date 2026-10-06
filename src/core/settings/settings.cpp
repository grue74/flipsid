// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/settings/settings.h>

#include <flipsid/common/file_io.h>
#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/settings/json.h>
#include <flipsid/settings/json_file.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <utility>

namespace flipsid {
namespace {

// A settings file is a few KB; anything this big isn't one, and gets the corrupt file's
// treatment rather than being read into memory.
constexpr std::uintmax_t maxFileBytes = 1024 * 1024;

// JSON spellings, in enum order.
constexpr std::array<std::string_view, 3> engineNames{"residfp", "resid", "lankila"};
constexpr std::array<std::string_view, 2> samplingNames{"interpolate", "resample"};
constexpr std::array<std::string_view, 3> chipNames{"auto", "6581", "8580"};
constexpr std::array<std::string_view, 3> clockNames{"auto", "pal", "ntsc"};
constexpr std::array<std::string_view, 3> waveformNames{"average", "weak", "strong"};
constexpr std::array<std::string_view, 3> repeatNames{"off", "all", "one"};
constexpr std::string_view customPresetKey = "custom";

// Preset keys are matched ignoring case (lankilaPresetFromKey(), preset6581FromKey()), so
// "custom" is too.
bool isCustomKey(std::string_view key)
{
    return std::ranges::equal(key, customPresetKey, [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    });
}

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
        if (isCustomKey(*key)) {
            settings.preset6581 = Preset6581::Custom;
        } else if (const auto preset = preset6581FromKey(*key)) {
            settings.preset6581 = *preset;
        } else {
            reader.note("preset6581", "unknown preset \"" + *key + "\"");
        }
    }
    if (const auto key = reader.string("preset8580")) {
        if (isCustomKey(*key)) {
            settings.preset8580 = Preset8580::Custom;
        } else if (const auto preset = preset8580FromKey(*key)) {
            settings.preset8580 = *preset;
        } else {
            reader.note("preset8580", "unknown preset \"" + *key + "\"");
        }
    }
}

// Lankila's presets, the same way: a preset named alone brings its values (applied by the
// caller), and an unknown one is noted and becomes Default.
void readLankilaPreset(const json::Reader& reader, std::string_view key, ChipModel model,
                       LankilaPreset& preset)
{
    const auto name = reader.string(key);
    if (!name) {
        return;
    }
    if (isCustomKey(*name)) {
        preset = LankilaPreset::Custom;
    } else if (const auto found = lankilaPresetFromKey(model, *name)) {
        preset = *found;
    } else {
        reader.note(key, "unknown preset \"" + *name + "\"; using Default");
        preset = LankilaPreset::Default;
    }
}

void readRanged(const json::Reader& reader, std::string_view key, const ValueRange& range,
                double& value)
{
    if (const auto number = reader.number(key, range.min, range.max)) {
        value = *number;
    }
}

void readLankila(const json::Reader& reader, EngineSettings& settings)
{
    const LankilaRanges6581& r6581 = lankilaRanges6581;
    Lankila6581& v6581 = settings.lankila6581;
    const json::Reader mos6581 = reader.object("lankila6581");
    readRanged(mos6581, "attenuation", r6581.attenuation, v6581.attenuation);
    readRanged(mos6581, "distortionNonlinearity", r6581.distortionNonlinearity,
               v6581.distortionNonlinearity);
    readRanged(mos6581, "voiceNonlinearity", r6581.voiceNonlinearity, v6581.voiceNonlinearity);
    readRanged(mos6581, "baseResistance", r6581.baseResistance, v6581.baseResistance);
    readRanged(mos6581, "offset", r6581.offset, v6581.offset);
    readRanged(mos6581, "steepness", r6581.steepness, v6581.steepness);
    readRanged(mos6581, "minimumFetResistance", r6581.minimumFetResistance,
               v6581.minimumFetResistance);

    const json::Reader mos8580 = reader.object("lankila8580");
    readRanged(mos8580, "k", lankilaRanges8580.k, settings.lankila8580.k);
    readRanged(mos8580, "b", lankilaRanges8580.b, settings.lankila8580.b);
}

void checkLankilaPresets(EngineSettings& settings, const json::Reader& reader)
{
    const LankilaPreset6581Info* p6581 = lankilaPreset6581(settings.lankilaPreset6581);
    if (p6581 != nullptr && settings.lankila6581 != p6581->values) {
        reader.note("lankilaPreset6581",
                    "the values aren't the preset's any more; it's Custom now");
        settings.lankilaPreset6581 = LankilaPreset::Custom;
    }
    const LankilaPreset8580Info* p8580 = lankilaPreset8580(settings.lankilaPreset8580);
    if (p8580 != nullptr && settings.lankila8580 != p8580->values) {
        reader.note("lankilaPreset8580",
                    "the values aren't the preset's any more; it's Custom now");
        settings.lankilaPreset8580 = LankilaPreset::Custom;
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
    readLankilaPreset(reader, "lankilaPreset6581", ChipModel::Mos6581, settings.lankilaPreset6581);
    readLankilaPreset(reader, "lankilaPreset8580", ChipModel::Mos8580, settings.lankilaPreset8580);
    applyLankilaPreset(settings, ChipModel::Mos6581, settings.lankilaPreset6581);
    applyLankilaPreset(settings, ChipModel::Mos8580, settings.lankilaPreset8580);
    readLankila(reader, settings);
    if (const auto value = reader.boolean("stereo")) {
        settings.stereo = *value;
    }
    checkPreset(settings, settings.preset6581, ChipModel::Mos6581, reader, "preset6581");
    checkPreset(settings, settings.preset8580, ChipModel::Mos8580, reader, "preset8580");
    checkLankilaPresets(settings, reader);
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
    writer.string("lankilaPreset6581",
                  lankilaPresetKey(ChipModel::Mos6581, settings.lankilaPreset6581));
    writer.string("lankilaPreset8580",
                  lankilaPresetKey(ChipModel::Mos8580, settings.lankilaPreset8580));
    const Lankila6581& v6581 = settings.lankila6581;
    const Lankila6581& d6581 = defaults.lankila6581;
    json::Writer mos6581 = writer.object("lankila6581");
    mos6581.number("attenuation", finiteOr(v6581.attenuation, d6581.attenuation));
    mos6581.number("distortionNonlinearity",
                   finiteOr(v6581.distortionNonlinearity, d6581.distortionNonlinearity));
    mos6581.number("voiceNonlinearity", finiteOr(v6581.voiceNonlinearity, d6581.voiceNonlinearity));
    mos6581.number("baseResistance", finiteOr(v6581.baseResistance, d6581.baseResistance));
    mos6581.number("offset", finiteOr(v6581.offset, d6581.offset));
    mos6581.number("steepness", finiteOr(v6581.steepness, d6581.steepness));
    mos6581.number("minimumFetResistance",
                   finiteOr(v6581.minimumFetResistance, d6581.minimumFetResistance));
    json::Writer mos8580 = writer.object("lankila8580");
    mos8580.number("k", finiteOr(settings.lankila8580.k, defaults.lankila8580.k));
    mos8580.number("b", finiteOr(settings.lankila8580.b, defaults.lankila8580.b));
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
    if (const auto value = playback.boolean("shuffle")) {
        s.playModes.shuffle = *value;
    }
    readEnum(playback, "repeat", repeatNames, s.playModes.repeat);
    if (const auto value = playback.boolean("stopAfterCurrent")) {
        s.playModes.stopAfterCurrent = *value;
    }
    if (const auto value = playback.boolean("allSubtunes")) {
        s.playModes.allSubtunes = *value;
    }
    if (const auto value = playback.boolean("playDropped")) {
        s.playDropped = *value;
    }

    const json::Reader ui = top.object("ui");
    if (const auto value = ui.string("lastDirectory")) {
        s.lastDirectory = *value;
    }
    if (const auto value = ui.integer("playingFps", minPlayingFps, maxPlayingFps)) {
        s.playingFps = static_cast<std::uint32_t>(*value);
    }
    if (const auto value = ui.boolean("tuneInfoFollowsPlayback")) {
        s.tuneInfoFollowsPlayback = *value;
    }
    if (const auto value = ui.boolean("showBanner")) {
        s.showBanner = *value;
    }
    if (const auto value = ui.string("openPlaylists")) {
        s.openPlaylists = *value;
    }
    if (const auto value = ui.string("activePlaylist")) {
        s.activePlaylist = *value;
    }
    if (const auto value = ui.string("banner")) {
        s.bannerPath = *value;
    }
    if (const auto value = ui.boolean("bannerEdgeToEdge")) {
        s.bannerEdgeToEdge = *value;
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
    playback.boolean("shuffle", s.playModes.shuffle);
    playback.string("repeat", nameOf(repeatNames, s.playModes.repeat));
    playback.boolean("stopAfterCurrent", s.playModes.stopAfterCurrent);
    playback.boolean("allSubtunes", s.playModes.allSubtunes);
    playback.boolean("playDropped", s.playDropped);

    json::Writer ui = top.object("ui");
    ui.stringOrNull("lastDirectory", s.lastDirectory);
    ui.integer("playingFps", std::clamp(s.playingFps, minPlayingFps, maxPlayingFps));
    ui.boolean("tuneInfoFollowsPlayback", s.tuneInfoFollowsPlayback);
    ui.boolean("showBanner", s.showBanner);
    ui.stringOrNull("banner", s.bannerPath);
    if (s.openPlaylists) {
        ui.string("openPlaylists", *s.openPlaylists);
        ui.string("activePlaylist", s.activePlaylist);
    }
    ui.boolean("bannerEdgeToEdge", s.bannerEdgeToEdge);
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
    return json::badCopyPath(path_);
}

SettingsRead SettingsStore::load(Status* status)
{
    preserved_.clear();
    base_ = Settings{};

    SettingsRead read;
    std::vector<std::string> notes;
    const Status result = json::loadFile(
        path_, maxFileBytes, "settings",
        [&read](const std::string& text) { return parseSettings(text, read); }, preserved_,
        notes);
    if (result != Status::Loaded) {
        // parseSettings() may have noted why before it gave up; the settings are the defaults.
        read.settings = Settings{};
    }
    read.notes.insert(read.notes.end(), notes.begin(), notes.end());
    base_ = read.settings;
    saveRefused_ = result == Status::Unreadable;
    if (status != nullptr) {
        *status = result;
    }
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
    const std::string onDisk = json::readObjectFile(path_, maxFileBytes);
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
