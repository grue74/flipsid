// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/settings/settings.h>

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>
#include <flipsid/settings/json.h>
#include <flipsid/settings/json_file.h>
#include <flipsid/version.h>

#include <algorithm>
#include <array>
#include <cctype>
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
constexpr std::array<std::string_view, 3> clockNames{"auto", "pal", "ntsc"};
constexpr std::array<std::string_view, 3> repeatNames{"off", "all", "one"};
constexpr std::array<std::string_view, 3> themeBannerNames{"ask", "always", "never"};
constexpr std::array<std::string_view, 2> textRenderingNames{"sharp", "smooth"};
constexpr std::array<std::string_view, 3> ultimateQuitNames{"reset", "keepPlaying", "ask"};
constexpr std::array<std::string_view, usbSidKinds> usbSidKindNames{"hardsid4u", "hardsiduplay", "hardsiduno"};
constexpr std::array<std::string_view, 3> usbSidChipNames{"none", "6581", "8580"};
constexpr std::array<std::string_view, 2> usbSidPitchNames{"corrected", "raw"};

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

std::uint32_t clampSeconds(std::uint32_t seconds)
{
    return std::min(seconds, maxSilenceSeconds);
}

float finiteVolume(float volume)
{
    return std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.0f) : 1.0f;
}

// "ultimate": {"connectTimeoutMs": 3000, "requestTimeoutMs": 15000, "devices": [...]}. A device without an id, or with
// one an earlier device has, can't be told apart when saving (the file merges by id), so it
// is skipped.
void readUltimateDevices(const json::Reader& top, SettingsRead& read)
{
    const json::Reader ultimate = top.object("ultimate");
    if (const auto timeout = ultimate.integer("connectTimeoutMs", minUltimateConnectTimeoutMs,
                                              maxUltimateConnectTimeoutMs)) {
        read.settings.ultimateConnectTimeoutMs = static_cast<std::uint32_t>(*timeout);
    }
    if (const auto timeout = ultimate.integer("requestTimeoutMs", minUltimateRequestTimeoutMs,
                                              maxUltimateRequestTimeoutMs)) {
        read.settings.ultimateRequestTimeoutMs = static_cast<std::uint32_t>(*timeout);
    }
    yyjson_val* list = ultimate.get("devices");
    if (list == nullptr) {
        return;
    }
    if (!yyjson_is_arr(list)) {
        ultimate.note("devices", "expected an array");
        return;
    }
    std::vector<UltimateDeviceSettings>& devices = read.settings.ultimateDevices;
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "ultimate.devices[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object; skipped");
            continue;
        }
        const json::Reader reader(value, path, &read.notes);
        UltimateDeviceSettings device;
        if (const auto id = reader.string("id"); id && !id->empty()) {
            device.id = *id;
        } else {
            read.notes.push_back(path + ": no id; skipped");
            continue;
        }
        if (std::ranges::find(devices, device.id, &UltimateDeviceSettings::id) != devices.end()) {
            read.notes.push_back(path + ": the id \"" + device.id + "\" is taken; skipped");
            continue;
        }
        if (const auto text = reader.string("name")) {
            device.name = *text;
        }
        if (const auto text = reader.string("host")) {
            device.host = *text;
        }
        if (const auto text = reader.string("password")) {
            device.password = *text;
        }
        if (const auto flag = reader.boolean("active")) {
            device.active = *flag;
        }
        if (const auto delay = reader.integer("startDelayMs", 0, maxUltimateStartDelayMs)) {
            device.startDelayMs = static_cast<std::uint32_t>(*delay);
        }
        readEnum(reader, "onQuit", ultimateQuitNames, device.onQuit);
        readEnum(reader, "onDisconnect", ultimateQuitNames, device.onDisconnect);
        if (const auto text = reader.string("product")) {
            device.product = *text;
        }
        if (const auto text = reader.string("firmware")) {
            device.firmware = *text;
        }
        devices.push_back(std::move(device));
    }
}

// "mixers": {"devices": [...]} (#432). Ids as the Ultimates' are.
void readMixers(const json::Reader& top, SettingsRead& read)
{
    const json::Reader group = top.object("mixers");
    yyjson_val* list = group.get("devices");
    if (list == nullptr) {
        return;
    }
    if (!yyjson_is_arr(list)) {
        group.note("devices", "expected an array");
        return;
    }
    std::vector<MixerSettings>& mixers = read.settings.mixers;
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "mixers.devices[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object; skipped");
            continue;
        }
        const json::Reader reader(value, path, &read.notes);
        MixerSettings mixer;
        if (const auto id = reader.string("id"); id && !id->empty()) {
            mixer.id = *id;
        } else {
            read.notes.push_back(path + ": no id; skipped");
            continue;
        }
        if (std::ranges::find(mixers, mixer.id, &MixerSettings::id) != mixers.end()) {
            read.notes.push_back(path + ": the id \"" + mixer.id + "\" is taken; skipped");
            continue;
        }
        if (const auto text = reader.string("name")) {
            mixer.name = *text;
        }
        if (const auto text = reader.string("kind")) {
            if (*text == "xair") {
                mixer.kind = *text;
            } else {
                read.notes.push_back(path + ".kind: \"" + *text + "\" isn't one this version knows; skipped");
                continue;
            }
        }
        if (const auto flag = reader.boolean("active")) {
            mixer.active = *flag;
        }
        if (const auto flag = reader.boolean("manual")) {
            mixer.manual = *flag;
        }
        if (const auto text = reader.string("host")) {
            mixer.host = *text;
        }
        if (const auto port = reader.integer("port", 0, 65535)) {
            mixer.port = static_cast<std::uint16_t>(*port);
        }
        if (const auto channel = reader.integer("channel", 1, 256)) {
            mixer.channel = static_cast<std::uint32_t>(*channel);
        }
        // null (or missing): the mixer's own level.
        if (yyjson_val* level = reader.get("levelDb"); level != nullptr && !yyjson_is_null(level)) {
            if (const auto db = reader.number("levelDb", -90.0, 10.0)) {
                mixer.levelDb = static_cast<float>(*db);
            }
        }
        mixers.push_back(std::move(mixer));
    }
}

// "sockets": a socket is "6581", "8580" or "none" (the first form, still read and still
// written for a socket with neither id nor name), or {"id", "name", "chip"} for an
// installed SID with its own id and name. A socket the list doesn't reach, or whose chip
// isn't one of the three, is "none": never written to. `taken` says whether an id is in
// use already; a SID with such an id loses it (the app gives it a new one).
template <typename Taken>
void readUsbSidSockets(const json::Reader& reader, UsbSidDeviceSettings& device, const Taken& taken)
{
    yyjson_val* list = reader.get("sockets");
    if (list == nullptr) {
        return;
    }
    if (!yyjson_is_arr(list)) {
        reader.note("sockets", "expected an array of \"6581\", \"8580\" or \"none\"");
        return;
    }
    if (yyjson_arr_size(list) > usbSidSockets) {
        reader.note("sockets", "more than " + std::to_string(usbSidSockets) + " sockets; the rest is ignored");
    }
    const auto text = [](yyjson_val* value) {
        return yyjson_is_str(value) ? std::string_view(yyjson_get_str(value), yyjson_get_len(value))
                                    : std::string_view();
    };
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        if (index >= usbSidSockets) {
            break;
        }
        const std::size_t socket = index++;
        const bool object = yyjson_is_obj(value);
        if (object) {
            UsbSidInstalled& sid = device.sids[socket];
            sid.name = std::string(text(yyjson_obj_get(value, "name")));
            sid.notes = std::string(text(yyjson_obj_get(value, "notes")));
            const std::string_view id = text(yyjson_obj_get(value, "id"));
            const bool repeated = std::ranges::any_of(device.sids, [&](const UsbSidInstalled& other) {
                return &other != &sid && other.id == id;
            });
            if (!id.empty() && (repeated || id == device.id || taken(id))) {
                reader.note("sockets", "socket " + std::to_string(socket + 1) + ": the id \""
                                           + std::string(id) + "\" is taken; dropped");
            } else {
                sid.id = std::string(id);
            }
        }
        const std::string_view chip = object ? text(yyjson_obj_get(value, "chip")) : text(value);
        const auto name = std::ranges::find(usbSidChipNames, chip);
        if (name == usbSidChipNames.end()) {
            reader.note("sockets", "socket " + std::to_string(socket + 1)
                                       + ": expected \"6581\", \"8580\" or \"none\"");
            continue;
        }
        device.sockets[socket] = static_cast<UsbSidChip>(name - usbSidChipNames.begin());
    }
}

// "defaults": {"6581": ["51d00001"], "2sid8580": ["51d00004", "51d00001"]}: per kind of
// tune the ids of the SIDs it plays on, in the tune's SID order. A kind that is missing or
// empty has none. A spare's id is kept (its chip may be fitted again); one in no socket and
// no spare is dropped once the spares are read (pruneUsbSidDefaults(), #420).
void readUsbSidDefaults(const json::Reader& reader, std::array<UsbSidDefault, usbSidDefaultCases>& out)
{
    if (reader.get("defaults") == nullptr) {
        return;
    }
    const json::Reader defaults = reader.object("defaults");
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const std::string key(usbSidDefaultKey(kind));
        yyjson_val* list = defaults.get(key);
        if (list == nullptr) {
            continue;
        }
        if (!yyjson_is_arr(list)) {
            defaults.note(key, "expected an array of SID ids");
            continue;
        }
        const std::size_t count = usbSidDefaultCount(kind);
        if (yyjson_arr_size(list) > count) {
            defaults.note(key, "more than " + std::to_string(count)
                                   + (count == 1 ? " SID" : " SIDs") + "; the rest is ignored");
        }
        std::size_t sid = 0;
        yyjson_arr_iter iter = yyjson_arr_iter_with(list);
        while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
            if (sid >= count) {
                break;
            }
            if (yyjson_is_str(value)) {
                out[which][sid] = std::string(yyjson_get_str(value), yyjson_get_len(value));
            } else {
                defaults.note(key, "SID " + std::to_string(sid + 1) + ": expected a SID's id");
            }
            ++sid;
        }
    }
}

// "usbSid": {"devices": [...]}, read after the Ultimates: an id is unique across both
// lists. An entry of a kind this version doesn't know is skipped like one without an id.
void readUsbSidDevices(const json::Reader& top, SettingsRead& read)
{
    const json::Reader usbSid = top.object("usbSid");
    yyjson_val* list = usbSid.get("devices");
    if (list == nullptr) {
        return;
    }
    if (!yyjson_is_arr(list)) {
        usbSid.note("devices", "expected an array");
        return;
    }
    std::vector<UsbSidDeviceSettings>& devices = read.settings.usbSidDevices;
    const std::vector<UltimateDeviceSettings>& ultimates = read.settings.ultimateDevices;
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "usbSid.devices[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object; skipped");
            continue;
        }
        const json::Reader reader(value, path, &read.notes);
        UsbSidDeviceSettings device;
        if (const auto id = reader.string("id"); id && !id->empty()) {
            device.id = *id;
        } else {
            read.notes.push_back(path + ": no id; skipped");
            continue;
        }
        if (std::ranges::find(devices, device.id, &UsbSidDeviceSettings::id) != devices.end()
            || std::ranges::find(ultimates, device.id, &UltimateDeviceSettings::id) != ultimates.end()) {
            read.notes.push_back(path + ": the id \"" + device.id + "\" is taken; skipped");
            continue;
        }
        // A missing kind is the one there is; another is a newer version's device.
        if (reader.get("kind") != nullptr) {
            if (const auto kind = reader.oneOf("kind", usbSidKindNames)) {
                device.kind = static_cast<UsbSidKind>(*kind);
            } else {
                read.notes.push_back(path + ": a kind this version doesn't know; skipped");
                continue;
            }
        }
        if (const auto text = reader.string("name")) {
            device.name = *text;
        }
        if (const auto flag = reader.boolean("active")) {
            device.active = *flag;
        }
        if (const auto text = reader.string("port")) {
            device.port = *text;
        }
        // A SID's id is unique across both lists and every entry's sockets.
        readUsbSidSockets(reader, device, [&](std::string_view id) {
            return std::ranges::find(ultimates, id, &UltimateDeviceSettings::id) != ultimates.end()
                   || std::ranges::any_of(devices, [&](const UsbSidDeviceSettings& other) {
                          return other.id == id
                                 || std::ranges::find(other.sids, id, &UsbSidInstalled::id)
                                        != other.sids.end();
                      });
        });
        // "playOn" is a session's since #315: a file from before has one, which is let go.
        // Before #315 each entry had its own; the first entry's that has any become the
        // collection's when the file has none of its own (readUsbSidCollectionDefaults()).
        readUsbSidDefaults(reader, device.defaults);
        // A socket the kind hasn't: a hand-edited file, or a kind changed by hand.
        const std::size_t sockets = usbSidSocketCount(device.kind);
        bool extra = false;
        for (std::size_t socket = sockets; socket < usbSidSockets; ++socket) {
            extra = extra || device.sockets[socket] != UsbSidChip::None;
            device.sockets[socket] = UsbSidChip::None;
            device.sids[socket] = {};
        }
        if (extra) {
            reader.note("sockets", "a " + std::string(usbSidKindLabel(device.kind)) + " has "
                                       + std::to_string(sockets) + " socket" + (sockets == 1 ? "" : "s")
                                       + "; the rest is ignored");
        }
        readEnum(reader, "pitch", usbSidPitchNames, device.pitch);
        if (const auto ppm = reader.integer("clockPpm", -maxUsbSidClockPpm, maxUsbSidClockPpm)) {
            device.clockPpm = static_cast<std::int32_t>(*ppm);
        }
        devices.push_back(std::move(device));
    }
}

// "usbSid": {"defaults": {...}}: the collection's defaults (#315), in the form an entry's
// had. Without it, the first entry's that has any, from a file of before #315.
void readUsbSidCollectionDefaults(const json::Reader& top, SettingsRead& read)
{
    Settings& s = read.settings;
    const json::Reader usbSid = top.object("usbSid");
    if (usbSid.get("defaults") != nullptr) {
        readUsbSidDefaults(usbSid, s.usbSidDefaults);
    } else {
        const auto any = [](const std::array<UsbSidDefault, usbSidDefaultCases>& defaults) {
            return std::ranges::any_of(defaults, [](const UsbSidDefault& d) {
                return std::ranges::any_of(d, [](const std::string& id) { return !id.empty(); });
            });
        };
        const auto first = std::ranges::find_if(s.usbSidDevices, [&](const UsbSidDeviceSettings& d) { return any(d.defaults); });
        if (first != s.usbSidDevices.end()) {
            // "#2" named a socket of that entry: by the SID's id now.
            s.usbSidDefaults = first->defaults;
            for (UsbSidDefault& chosen : s.usbSidDefaults) {
                for (std::string& id : chosen) {
                    // A SID with no id yet stays "#n": the app gives it one at its next
                    // change of the list, and the name with it (finishUsbSidDevices()).
                    if (id.starts_with('#')) {
                        const std::optional<std::size_t> socket = usbSidDefaultSocket(*first, id);
                        id = !socket ? std::string() : !first->sids[*socket].id.empty() ? first->sids[*socket].id : id;
                    }
                }
            }
        }
    }
    // Choices of SIDs removed from the collection (#420; a file from before the removal
    // forgot them). The spares are read by now.
    if (const std::size_t cleared = pruneUsbSidDefaults(s.usbSidDefaults, s.usbSidDevices, s.usbSidSpares)) {
        read.notes.push_back("usbSid.defaults: " + std::to_string(cleared) + (cleared == 1 ? " SID" : " SIDs")
                             + " no longer in the collection; automatic now");
    }
    syncUsbSidDefaults(s.usbSidDevices, s.usbSidDefaults);
}

// "usbSid": {"spares": [{"id", "name", "chip", "notes"}]}: the named SIDs that aren't
// fitted (#315). One without an id, with a taken one, or with no chip model is skipped.
void readUsbSidSpares(const json::Reader& top, SettingsRead& read)
{
    const json::Reader usbSid = top.object("usbSid");
    yyjson_val* list = usbSid.get("spares");
    if (list == nullptr) {
        return;
    }
    if (!yyjson_is_arr(list)) {
        usbSid.note("spares", "expected an array");
        return;
    }
    const Settings& s = read.settings;
    const auto taken = [&](std::string_view id) {
        return std::ranges::find(s.ultimateDevices, id, &UltimateDeviceSettings::id) != s.ultimateDevices.end()
               || std::ranges::any_of(s.usbSidDevices, [&](const UsbSidDeviceSettings& device) {
                      return device.id == id
                             || std::ranges::find(device.sids, id, &UsbSidInstalled::id) != device.sids.end();
                  })
               || std::ranges::any_of(s.usbSidSpares, [&](const UsbSidSpare& spare) { return spare.sid.id == id; });
    };
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* value = yyjson_arr_iter_next(&iter)) {
        const std::string path = "usbSid.spares[" + std::to_string(index++) + "]";
        if (!yyjson_is_obj(value)) {
            read.notes.push_back(path + ": expected an object");
            continue;
        }
        const json::Reader reader(value, path, &read.notes);
        UsbSidSpare spare;
        spare.sid.id = reader.string("id").value_or(std::string());
        if (spare.sid.id.empty() || taken(spare.sid.id)) {
            read.notes.push_back(path + (spare.sid.id.empty() ? ": no id; skipped" : ": the id is taken; skipped"));
            continue;
        }
        spare.sid.name = reader.string("name").value_or(std::string());
        spare.sid.notes = reader.string("notes").value_or(std::string());
        const auto chip = reader.oneOf("chip", usbSidChipNames);
        if (!chip || *chip == 0) {
            reader.note("chip", "expected \"6581\" or \"8580\"; skipped");
            continue;
        }
        spare.chip = static_cast<UsbSidChip>(*chip);
        read.settings.usbSidSpares.push_back(std::move(spare));
    }
}

} // namespace

std::string_view usbSidKindKey(UsbSidKind kind) noexcept
{
    return nameOf(usbSidKindNames, kind);
}

std::string_view usbSidKindLabel(UsbSidKind kind) noexcept
{
    switch (kind) {
    case UsbSidKind::HardSid4U: return "HardSID 4U";
    case UsbSidKind::HardSidUPlay: return "HardSID UPlay";
    case UsbSidKind::HardSidUno: return "HardSID Uno";
    }
    return "HardSID";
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
    read.app = top.string("app").value_or(appBeforeVersions);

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

    const json::Reader hvsc = top.object("hvsc");
    if (const auto value = hvsc.string("source")) {
        s.hvsc.source = *value;
    }
    if (const auto value = hvsc.boolean("checkReleases")) {
        s.hvsc.checkReleases = *value;
    }
    if (const auto value = hvsc.integer("lastCheck", 0, std::numeric_limits<std::int64_t>::max())) {
        s.hvsc.lastCheck = *value;
    }
    if (const auto value = hvsc.integer("latestSeen", 0, maxHvscRelease)) {
        s.hvsc.latestSeen = static_cast<int>(*value);
    }
    if (const auto value = hvsc.boolean("asked")) {
        s.hvsc.asked = *value;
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
    read.hasStereo = output.get("stereo") != nullptr;
    if (const auto value = output.boolean("stereo")) {
        s.stereo = *value;
    }
    if (const auto value = output.boolean("localOutput")) {
        s.localOutput = *value;
    }
    if (const auto value = output.boolean("dualSid")) {
        s.dualSid = *value;
    }
    if (const auto value = output.string("dualSidProfile")) {
        s.dualSidProfile = *value;
    }
    if (const auto value = output.number("dualSidSeparation", 0.0, 1.0)) {
        s.dualSidSeparation = static_cast<float>(*value);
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
    if (const auto value = output.boolean("fadeOut")) {
        s.fadeOut = *value;
    } else if (s.fadeOutMs == 0) {
        // From before the switch, when 0 was how it was off (and the default): on now,
        // with the new default (user request 2026-10-28).
        s.fadeOutMs = defaultFadeOutMs;
    }
    if (const auto value = playback.integer("changeFadeMs", 0, maxChangeFadeMs)) {
        s.changeFadeMs = static_cast<std::uint32_t>(*value);
    }
    if (const auto value = playback.boolean("playForever")) {
        s.playForever = *value;
    }
    if (const auto value = playback.integer("skipShorterSeconds", 0, maxSkipShorterSeconds)) {
        s.skipShorterSeconds = static_cast<std::uint32_t>(*value);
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
    if (const auto value = playback.boolean("justSongs")) {
        s.playModes.justSongs = *value;
    }
    if (const auto value = playback.boolean("multipleInstances")) {
        s.multipleInstances = *value;
    }
    if (const auto value = playback.string("sidFilesRegisteredBy")) {
        s.sidFilesRegisteredBy = *value;
    }
    if (const auto value = playback.boolean("sidFilesAsked")) {
        s.sidFilesAsked = *value;
    }
    if (const auto value = playback.boolean("noDuplicates")) {
        s.noDuplicates = *value;
    }
    // Not the old "engine" group's clock: that was the defaults' before profiles, and is
    // left in the file unread, like any member this version doesn't know.
    read.hasClock = playback.get("clock") != nullptr;
    readEnum(playback, "clock", clockNames, s.clock);

    const json::Reader ui = top.object("ui");
    if (const auto value = ui.string("lastDirectory")) {
        s.lastDirectory = *value;
    }
    if (const auto value = ui.integer("playingFps", minPlayingFps, maxPlayingFps)) {
        s.playingFps = static_cast<std::uint32_t>(*value);
    }
    readEnum(ui, "textRendering", textRenderingNames, s.textRendering);
    if (const auto value = ui.boolean("tuneInfoFollowsPlayback")) {
        s.tuneInfoFollowsPlayback = *value;
    }
    if (const auto value = ui.boolean("searchDuplicates")) {
        s.searchDuplicates = *value;
    }
    if (const auto value = ui.boolean("markCovers")) {
        s.markCovers = *value;
    }
    if (const auto value = ui.boolean("browserFollowsSearch")) {
        s.browserFollowsSearch = *value;
    }
    if (const auto value = ui.boolean("browserFollowsPlayback")) {
        s.browserFollowsPlayback = *value;
    }
    if (const auto value = ui.boolean("playlistFollowsPlayback")) {
        s.playlistFollowsPlayback = *value;
    }
    if (const auto value = ui.boolean("showBanner")) {
        s.showBanner = *value;
    }
    if (yyjson_val* open = ui.get("openPlaylists"); yyjson_is_arr(open)) {
        s.openPlaylists.emplace();
        yyjson_arr_iter iter = yyjson_arr_iter_with(open);
        while (yyjson_val* id = yyjson_arr_iter_next(&iter)) {
            if (yyjson_is_str(id)) {
                s.openPlaylists->emplace_back(yyjson_get_str(id), yyjson_get_len(id));
            }
        }
    } else if (const auto value = ui.string("openPlaylists")) {
        // Before 2026-10-24: comma-separated, when ids couldn't hold a comma.
        s.openPlaylists.emplace();
        for (std::string_view rest = *value; !rest.empty();) {
            const std::size_t comma = rest.find(',');
            s.openPlaylists->emplace_back(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
        }
    }
    if (const auto value = ui.string("activePlaylist")) {
        s.activePlaylist = *value;
    }
    if (yyjson_val* places = ui.get("playlistPlaces"); yyjson_is_obj(places)) {
        yyjson_obj_iter iter = yyjson_obj_iter_with(places);
        while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
            const std::string id(yyjson_get_str(key), yyjson_get_len(key));
            const json::Reader place(yyjson_obj_iter_get_val(key), "ui.playlistPlaces." + id, &read.notes);
            const auto md5 = place.string("md5");
            const auto subtune = place.integer("subtune", 0, 256);
            const auto row = place.integer("row", 0, std::numeric_limits<std::uint32_t>::max());
            if (!place.valid() || !md5 || md5->size() != 32 || !subtune || !row) {
                read.notes.push_back("ui.playlistPlaces." + id + ": expected md5, subtune and row; skipped");
                continue;
            }
            s.playlistPlaces[id] = Settings::PlaylistPlace{*md5, static_cast<std::uint32_t>(*subtune),
                                                           static_cast<std::uint32_t>(*row)};
        }
    }
    if (const auto value = ui.string("banner")) {
        s.bannerPath = *value;
    }
    if (const auto value = ui.boolean("bannerEdgeToEdge")) {
        s.bannerEdgeToEdge = *value;
    }
    if (const auto value = ui.string("theme")) {
        // Graphite became the built-in theme (2026-10-15): the same look, no folder. Basic
        // Blue was renamed Violet and Paper went (2026-11-02).
        if (*value == "graphite" || *value == "paper") {
            s.theme.clear();
        } else {
            s.theme = *value == "basic-blue" ? std::string("violet") : *value;
        }
    }
    readEnum(ui, "themeBanner", themeBannerNames, s.themeBanner);
    if (const auto value = ui.string("themeBannerAccepted")) {
        s.themeBannerAccepted = *value;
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

    readUltimateDevices(top, read);
    readUsbSidDevices(top, read);
    readMixers(top, read);
    readUsbSidSpares(top, read);
    readUsbSidCollectionDefaults(top, read);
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
        if (top && (std::string_view(name, length) == "schema" || std::string_view(name, length) == "app")) {
            continue; // ours to say: the file is this version's once it writes it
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
    top.string("app", versionString);

    json::Writer paths = top.object("paths");
    paths.stringOrNull("hvsc", s.hvscPath);
    paths.stringOrNull("songlengths", s.songlengthsPath);
    paths.stringOrNull("stil", s.stilPath);
    paths.stringOrNull("roms", s.romDirectory);

    json::Writer hvsc = top.object("hvsc");
    hvsc.stringOrNull("source", s.hvsc.source);
    hvsc.boolean("checkReleases", s.hvsc.checkReleases);
    hvsc.integer("lastCheck", std::max<std::int64_t>(s.hvsc.lastCheck, 0));
    hvsc.integer("latestSeen", std::clamp(s.hvsc.latestSeen, 0, maxHvscRelease));
    hvsc.boolean("asked", s.hvsc.asked);

    json::Writer output = top.object("output");
    output.stringOrNull("device", s.outputDevice);
    output.floatNumber("volume", finiteVolume(s.volume));
    output.boolean("muted", s.muted);
    output.boolean("stereo", s.stereo);
    output.boolean("localOutput", s.localOutput);
    output.boolean("fadeOut", s.fadeOut);
    output.boolean("dualSid", s.dualSid);
    output.stringOrNull("dualSidProfile", s.dualSidProfile);
    output.floatNumber("dualSidSeparation",
                       std::isfinite(s.dualSidSeparation)
                           ? std::clamp(s.dualSidSeparation, 0.0f, 1.0f)
                           : 1.0f);

    json::Writer playback = top.object("playback");
    playback.integer("defaultSongLengthMs",
                     std::clamp(s.defaultSongLengthMs, minSongLengthMs, maxSongLengthMs));
    playback.integer("silenceSeconds", clampSeconds(s.silenceSeconds));
    playback.integer("fadeOutMs", std::min(s.fadeOutMs, maxFadeOutMs));
    playback.integer("changeFadeMs", std::min(s.changeFadeMs, maxChangeFadeMs));
    playback.boolean("playForever", s.playForever);
    playback.integer("skipShorterSeconds", std::min(s.skipShorterSeconds, maxSkipShorterSeconds));
    playback.boolean("shuffle", s.playModes.shuffle);
    playback.string("repeat", nameOf(repeatNames, s.playModes.repeat));
    playback.boolean("stopAfterCurrent", s.playModes.stopAfterCurrent);
    playback.boolean("allSubtunes", s.playModes.allSubtunes);
    playback.boolean("justSongs", s.playModes.justSongs);
    playback.boolean("multipleInstances", s.multipleInstances);
    playback.string("sidFilesRegisteredBy", s.sidFilesRegisteredBy);
    playback.boolean("sidFilesAsked", s.sidFilesAsked);
    playback.boolean("noDuplicates", s.noDuplicates);
    playback.string("clock", nameOf(clockNames, s.clock));

    json::Writer ui = top.object("ui");
    ui.stringOrNull("lastDirectory", s.lastDirectory);
    ui.integer("playingFps", std::clamp(s.playingFps, minPlayingFps, maxPlayingFps));
    ui.string("textRendering", nameOf(textRenderingNames, s.textRendering));
    ui.boolean("tuneInfoFollowsPlayback", s.tuneInfoFollowsPlayback);
    ui.boolean("searchDuplicates", s.searchDuplicates);
    ui.boolean("markCovers", s.markCovers);
    ui.boolean("browserFollowsSearch", s.browserFollowsSearch);
    ui.boolean("browserFollowsPlayback", s.browserFollowsPlayback);
    ui.boolean("playlistFollowsPlayback", s.playlistFollowsPlayback);
    ui.boolean("showBanner", s.showBanner);
    ui.stringOrNull("banner", s.bannerPath);
    if (s.openPlaylists) {
        yyjson_mut_val* open = yyjson_mut_arr(ui.doc());
        for (const std::string& id : *s.openPlaylists) {
            yyjson_mut_arr_add_strncpy(ui.doc(), open, id.data(), id.size());
        }
        yyjson_mut_obj_add_val(ui.doc(), ui.value(), "openPlaylists", open);
        ui.string("activePlaylist", s.activePlaylist);
    }
    if (!s.playlistPlaces.empty()) {
        json::Writer places = ui.object("playlistPlaces");
        for (const auto& [id, place] : s.playlistPlaces) {
            json::Writer one = places.object(id);
            one.string("md5", place.md5);
            one.integer("subtune", place.subtune);
            one.integer("row", place.row);
        }
    }
    ui.boolean("bannerEdgeToEdge", s.bannerEdgeToEdge);
    ui.stringOrNull("theme", s.theme);
    ui.string("themeBanner", nameOf(themeBannerNames, s.themeBanner));
    ui.stringOrNull("themeBannerAccepted", s.themeBannerAccepted);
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

    // Always written, even empty: arrays aren't merged, so a device removed here stays
    // removed. Each device's unknown members come back by id in serializeSettings().
    json::Writer ultimate = top.object("ultimate");
    ultimate.integer("connectTimeoutMs", std::clamp(s.ultimateConnectTimeoutMs,
                                                    minUltimateConnectTimeoutMs,
                                                    maxUltimateConnectTimeoutMs));
    ultimate.integer("requestTimeoutMs", std::clamp(s.ultimateRequestTimeoutMs,
                                                    minUltimateRequestTimeoutMs,
                                                    maxUltimateRequestTimeoutMs));
    yyjson_mut_doc* doc = ultimate.doc();
    yyjson_mut_val* devices = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, ultimate.value(), "devices", devices);
    for (const UltimateDeviceSettings& device : s.ultimateDevices) {
        yyjson_mut_val* object = yyjson_mut_obj(doc);
        yyjson_mut_arr_append(devices, object);
        json::Writer writer(doc, object);
        writer.string("id", device.id);
        writer.string("name", device.name);
        writer.string("host", device.host);
        writer.stringOrNull("password", device.password);
        writer.boolean("active", device.active);
        writer.integer("startDelayMs", std::min(device.startDelayMs, maxUltimateStartDelayMs));
        writer.string("onQuit", nameOf(ultimateQuitNames, device.onQuit));
        writer.string("onDisconnect", nameOf(ultimateQuitNames, device.onDisconnect));
        writer.string("product", device.product);
        writer.string("firmware", device.firmware);
    }

    // The same rules as the Ultimates' list: always written, merged by id.
    json::Writer mixersGroup = top.object("mixers");
    yyjson_mut_val* mixerList = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, mixersGroup.value(), "devices", mixerList);
    for (const MixerSettings& mixer : s.mixers) {
        yyjson_mut_val* object = yyjson_mut_obj(doc);
        yyjson_mut_arr_append(mixerList, object);
        json::Writer writer(doc, object);
        writer.string("id", mixer.id);
        writer.string("name", mixer.name);
        writer.string("kind", mixer.kind);
        writer.boolean("active", mixer.active);
        writer.boolean("manual", mixer.manual);
        writer.string("host", mixer.host);
        writer.integer("port", mixer.port);
        writer.integer("channel", std::clamp<std::uint32_t>(mixer.channel, 1, 256));
        if (mixer.levelDb && std::isfinite(*mixer.levelDb)) {
            writer.floatNumber("levelDb", std::clamp(*mixer.levelDb, -90.0f, 10.0f));
        } else {
            yyjson_mut_obj_add_null(doc, object, "levelDb");
        }
    }

    json::Writer usbSid = top.object("usbSid");
    yyjson_mut_val* usbDevices = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, usbSid.value(), "devices", usbDevices);
    for (const UsbSidDeviceSettings& device : s.usbSidDevices) {
        yyjson_mut_val* object = yyjson_mut_obj(doc);
        yyjson_mut_arr_append(usbDevices, object);
        json::Writer writer(doc, object);
        writer.string("id", device.id);
        writer.string("kind", nameOf(usbSidKindNames, device.kind));
        writer.string("name", device.name);
        writer.boolean("active", device.active);
        writer.string("port", device.port);
        yyjson_mut_val* sockets = yyjson_mut_arr(doc);
        yyjson_mut_obj_add_val(doc, object, "sockets", sockets);
        for (std::size_t socket = 0; socket < device.sockets.size(); ++socket) {
            const std::string_view chip = nameOf(usbSidChipNames, device.sockets[socket]);
            const UsbSidInstalled& sid = device.sids[socket];
            if (sid.id.empty() && sid.name.empty()) {
                // The first form, which versions before the names read too.
                yyjson_mut_arr_add_strncpy(doc, sockets, chip.data(), chip.size());
                continue;
            }
            yyjson_mut_val* installed = yyjson_mut_obj(doc);
            yyjson_mut_arr_append(sockets, installed);
            json::Writer entry(doc, installed);
            entry.string("id", sid.id);
            entry.string("name", sid.name);
            entry.string("chip", chip);
            if (!sid.notes.empty()) {
                entry.string("notes", sid.notes);
            }
        }
        writer.string("pitch", nameOf(usbSidPitchNames, device.pitch));
        writer.integer("clockPpm", std::clamp(device.clockPpm, -maxUsbSidClockPpm, maxUsbSidClockPpm));
    }
    // The collection's defaults (#315): every kind, so that the file shows what can be
    // set; [] is the automatic choice. Not without a HardSID entry or a default.
    const bool anyDefault = std::ranges::any_of(s.usbSidDefaults, [](const UsbSidDefault& d) {
        return std::ranges::any_of(d, [](const std::string& id) { return !id.empty(); });
    });
    yyjson_mut_val* defaults = yyjson_mut_obj(doc);
    if (!s.usbSidDevices.empty() || anyDefault) {
        yyjson_mut_obj_add_val(doc, usbSid.value(), "defaults", defaults);
    }
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const UsbSidDefault& chosen = s.usbSidDefaults[which];
        // Up to the last SID that has a choice: one before it without is "".
        std::size_t count = usbSidDefaultCount(kind);
        while (count != 0 && chosen[count - 1].empty()) {
            --count;
        }
        yyjson_mut_val* list = yyjson_mut_arr(doc);
        const std::string_view key = usbSidDefaultKey(kind);
        yyjson_mut_obj_add(defaults, yyjson_mut_strncpy(doc, key.data(), key.size()), list);
        for (std::size_t sid = 0; sid < count; ++sid) {
            yyjson_mut_arr_add_strncpy(doc, list, chosen[sid].data(), chosen[sid].size());
        }
    }
    // The named SIDs that aren't fitted (#315); written only when there are some.
    if (!s.usbSidSpares.empty()) {
        yyjson_mut_val* spares = yyjson_mut_arr(doc);
        yyjson_mut_obj_add_val(doc, usbSid.value(), "spares", spares);
        for (const UsbSidSpare& spare : s.usbSidSpares) {
            yyjson_mut_val* object = yyjson_mut_obj(doc);
            yyjson_mut_arr_append(spares, object);
            json::Writer writer(doc, object);
            writer.string("id", spare.sid.id);
            writer.string("name", spare.sid.name);
            writer.string("chip", nameOf(usbSidChipNames, spare.chip));
            if (!spare.sid.notes.empty()) {
                writer.string("notes", spare.sid.notes);
            }
        }
    }
}

// The object in `list` (an array) whose id is `id`, if any.
yyjson_val* objectWithId(yyjson_val* list, std::string_view id)
{
    yyjson_arr_iter iter = yyjson_arr_iter_with(list);
    while (yyjson_val* object = yyjson_arr_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_get(object, "id");
        if (yyjson_is_str(value) &&
            std::string_view(yyjson_get_str(value), yyjson_get_len(value)) == id) {
            return object;
        }
    }
    return nullptr;
}

// What a newer version keeps per device (members this one doesn't know) comes back from
// the file's device with the same id, as profiles.json does it; known members stay ours.
// `group` is "ultimate", "usbSid" or "mixers".
void mergeUnknownDeviceMembers(yyjson_mut_doc* doc, yyjson_mut_val* root, yyjson_val* oldRoot,
                               const char* group)
{
    yyjson_mut_val* devices = yyjson_mut_obj_get(yyjson_mut_obj_get(root, group), "devices");
    yyjson_val* oldDevices = yyjson_obj_get(yyjson_obj_get(oldRoot, group), "devices");
    if (!yyjson_mut_is_arr(devices) || !yyjson_is_arr(oldDevices)) {
        return;
    }
    yyjson_mut_arr_iter iter = yyjson_mut_arr_iter_with(devices);
    while (yyjson_mut_val* device = yyjson_mut_arr_iter_next(&iter)) {
        yyjson_mut_val* id = yyjson_mut_obj_get(device, "id");
        if (!yyjson_mut_is_str(id)) {
            continue;
        }
        const std::string_view key(yyjson_mut_get_str(id), yyjson_mut_get_len(id));
        yyjson_val* old = objectWithId(oldDevices, key);
        if (!yyjson_is_obj(old)) {
            continue;
        }
        json::mergeMissing(doc, device, old);
        // Saved before #315, a session's (playOn) and the collection's (defaults) since:
        // not carried on from an old file.
        if (std::string_view(group) == "usbSid") {
            yyjson_mut_obj_remove_key(device, "playOn");
            yyjson_mut_obj_remove_key(device, "defaults");
        }
        // A USB SID entry's installed SIDs, by their own ids: one that moved to another
        // socket keeps what a newer version said of it.
        yyjson_mut_val* sockets = yyjson_mut_obj_get(device, "sockets");
        yyjson_val* oldSockets = yyjson_obj_get(old, "sockets");
        if (!yyjson_mut_is_arr(sockets) || !yyjson_is_arr(oldSockets)) {
            continue;
        }
        yyjson_mut_arr_iter socketIter = yyjson_mut_arr_iter_with(sockets);
        while (yyjson_mut_val* socket = yyjson_mut_arr_iter_next(&socketIter)) {
            yyjson_mut_val* sid = yyjson_mut_obj_get(socket, "id");
            if (!yyjson_mut_is_str(sid) || yyjson_mut_get_len(sid) == 0) {
                continue;
            }
            const std::string_view sidKey(yyjson_mut_get_str(sid), yyjson_mut_get_len(sid));
            if (yyjson_val* oldSocket = objectWithId(oldSockets, sidKey); yyjson_is_obj(oldSocket)) {
                json::mergeMissing(doc, socket, oldSocket);
            }
        }
    }
}

#ifndef _WIN32
bool hasPassword(const Settings& s)
{
    return std::ranges::any_of(s.ultimateDevices, [](const UltimateDeviceSettings& device) {
        return !device.password.empty();
    });
}

std::error_code makeOwnerOnly(const std::filesystem::path& path)
{
    namespace fs = std::filesystem;
    std::error_code failed;
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace, failed);
    return failed;
}
#endif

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
    // After takeUnchanged(): an unchanged list is the file's own already, unknowns and all.
    mergeUnknownDeviceMembers(doc.get(), root, oldRoot, "ultimate");
    mergeUnknownDeviceMembers(doc.get(), root, oldRoot, "usbSid");
    mergeUnknownDeviceMembers(doc.get(), root, oldRoot, "mixers");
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
#ifndef _WIN32
    // The Ultimate passwords are plain text (DESIGN §7.1): other users mustn't read them.
    // What's written counts, so a password another instance or a hand edit put there is
    // covered too. The file goes owner-only before the write as well, so the temporary
    // copy, which takes the file's mode, never has the password readable by others; a new
    // file is only fixed after it. Later saves keep the mode (writeFileAtomically() copies
    // it). Windows' per-user profile folder is private already.
    SettingsRead written;
    const bool secret = parseSettings(text, written) && hasPassword(written.settings);
    if (secret) {
        makeOwnerOnly(path_);
    }
#endif
    if (!fileio::writeFileAtomically(path_, text, error)) {
        return false;
    }
#ifndef _WIN32
    if (secret) {
        if (const std::error_code failed = makeOwnerOnly(path_)) {
            logWarn("settings: couldn't make " + fileio::utf8FromPath(path_) +
                    " readable by its owner only: " + failed.message());
        }
    }
#endif
    preserved_ = std::move(text);
    base_ = settings;
    return true;
}

} // namespace flipsid
