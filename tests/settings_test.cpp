// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/settings: the settings document and the settings file; core/common's atomic file
// replacement.

#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>
#include <flipsid/settings/settings.h>
#include <flipsid/version.h>

#include <doctest/doctest.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

std::string readText(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeText(const fs::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    out << text;
}

bool contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

bool anyNoteMentions(const std::vector<std::string>& notes, const std::string& part)
{
    return std::ranges::any_of(notes, [&](const std::string& note) { return contains(note, part); });
}

std::vector<std::string> filesIn(const fs::path& dir)
{
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        names.push_back(fileio::utf8FromPath(entry.path().filename()));
    }
    std::ranges::sort(names);
    return names;
}

// Every field away from its default, with non-ASCII paths.
Settings unusualSettings()
{
    Settings s;
    s.hvscPath = "/Users/Jyrki Mäkinen/Musiikki/C64Music";
    s.songlengthsPath = "C:\\Users\\Søren\\HVSC\\Songlengths.md5";
    s.stilPath = "/home/なまえ/STIL.txt";
    s.searchDuplicates = true;
    s.markCovers = false;
    s.browserFollowsSearch = false;
    s.browserFollowsPlayback = true;
    s.playlistFollowsPlayback = false;
    s.playlistPlaces["Party, 2"] = Settings::PlaylistPlace{std::string(32, 'a'), 3, 41};
    s.playlistPlaces["liked"] = Settings::PlaylistPlace{std::string(32, 'b'), 1, 0};
    s.romDirectory = "/opt/vice/data";
    s.hvsc = {.source = "http://peili.example:8080/HVSC", .checkReleases = true,
              .lastCheck = 1'791'800'000, .latestSeen = 86, .asked = true};
    s.outputDevice = "{0.0.0.00000000}.{a1b2c3d4-e5f6-7890-abcd-ef0123456789}";
    s.volume = 0.25f;
    s.muted = true;
    s.defaultSongLengthMs = 5 * 60 * 1000 + 30 * 1000;
    s.silenceSeconds = 0;
    s.fadeOutMs = 1500;
    s.playForever = true;
    s.playModes = {.shuffle = true, .repeat = RepeatMode::One, .stopAfterCurrent = true,
                   .allSubtunes = false, .justSongs = false};
    s.multipleInstances = true;
    s.sidFilesRegisteredBy = "/Applications/flipSID.app/Contents/MacOS/flipSID";
    s.sidFilesAsked = true;
    s.noDuplicates = false;
    s.stereo = false;
    s.dualSid = true;
    s.dualSidSeparation = 0.25f;
    s.clock = ClockMode::Ntsc;
    s.lastDirectory = "/Volumes/Ünïcödé/tunes";
    s.panels = {{"Now Playing", true}, {"Engine", false}, {"Output", false}};
    s.window = {.width = 1234, .height = 777, .hasPosition = true, .x = -1500, .y = 40, .maximized = true};
    s.localOutput = false;
    s.ultimateConnectTimeoutMs = 7500;
    s.ultimateRequestTimeoutMs = 42000;
    s.ultimateDevices = {
        {.id = "1a2b3c4d", .name = "Kellari U64", .host = "192.168.1.64", .password = "sälä \"x\"",
         .active = true, .startDelayMs = 250, .onQuit = UltimateQuit::KeepPlaying,
         .onDisconnect = UltimateQuit::Reset,
         .product = "Ultimate 64 Elite", .firmware = "3.15a"},
        {.id = "ffff0000", .name = "", .host = "u2plus.local:8080"},
    };
    s.usbSidDevices = {
        {.id = "5eed0001", .kind = UsbSidKind::HardSid4U, .name = "Lainassa \"4U\"", .active = true,
         .port = "0-1.2",
         .sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580},
         .pitch = UsbSidPitch::Raw, .clockPpm = -282,
         .sids = {UsbSidInstalled{"51d00001", "R4AR 3789", "warm filter"}}},
        {.id = "5eed0002"},
    };
    s.usbSidSpares = {{UsbSidInstalled{"51d00009", "Spare 8580", ""}, UsbSidChip::Mos8580}};
    return s;
}

SettingsRead parse(const std::string& text)
{
    SettingsRead read;
    const bool ok = parseSettings(text, read);
    REQUIRE_MESSAGE(ok, (read.notes.empty() ? std::string() : read.notes.front()));
    return read;
}

TEST_CASE("settings: the defaults and every field survive a round trip")
{
    for (const Settings& settings : {Settings{}, unusualSettings()}) {
        const std::string text = serializeSettings(settings);
        REQUIRE(!text.empty());
        CHECK(contains(text, "\"schema\": 1"));
        // The flipSID that wrote it, for an upgrade path (0.4.0 on); a file without it is
        // 0.3.0's (user decision 2026-11-13).
        CHECK(contains(text, std::string("\"app\": \"") + versionString + "\""));
        const SettingsRead read = parse(text);
        CHECK(read.schema == Settings::schemaVersion);
        CHECK(read.app == versionString);
        CHECK(parse(R"({"schema": 1})").app == appBeforeVersions);
        CHECK(parse(R"({"schema": 1, "app": "0.9.0"})").app == "0.9.0");
        CHECK(read.notes.empty());
        CHECK(read.settings == settings);
    }
    // Written as UTF-8, not escaped, so the file stays readable.
    CHECK(contains(serializeSettings(unusualSettings()), "Mäkinen"));
}

TEST_CASE("settings: the file uses the documented names")
{
    Settings settings;
    settings.hvscPath = "/music/C64Music";
    settings.volume = 0.1f;
    const std::string text = serializeSettings(settings);
    CHECK(contains(text, "\"volume\": 0.1,")); // not 0.10000000149011612
    CHECK(contains(text, "\"hvsc\": \"/music/C64Music\""));
    CHECK(contains(text, "\"songlengths\": null")); // unset paths are null
    CHECK(contains(text, "\"defaultSongLengthMs\": 180000"));
    CHECK(contains(text, "\"fadeOutMs\": 3000"));
    CHECK(contains(text, "\"changeFadeMs\": 500"));
    CHECK(contains(text, "\"fadeOut\": true"));
    CHECK(text.back() == '\n');
    // The engine settings are profiles' now.
    CHECK_FALSE(contains(text, "\"engine\""));
}

TEST_CASE("settings: the fades, and a file from before their switch")
{
    // Before the Output panel's "Fade out", 0 (the default) was off: on now, at 3 s.
    SettingsRead read = parse(R"({"schema": 1, "playback": {"fadeOutMs": 0}})");
    CHECK(read.settings.fadeOut);
    CHECK(read.settings.fadeOutMs == defaultFadeOutMs);
    CHECK(read.settings.changeFadeMs == defaultChangeFadeMs);
    // One set by hand stays.
    read = parse(R"({"schema": 1, "playback": {"fadeOutMs": 1500}})");
    CHECK(read.settings.fadeOut);
    CHECK(read.settings.fadeOutMs == 1500);
    // With the switch, 0 is 0, and off is off.
    read = parse(R"({"schema": 1, "output": {"fadeOut": false}, "playback": {"fadeOutMs": 0, "changeFadeMs": 0}})");
    CHECK_FALSE(read.settings.fadeOut);
    CHECK(read.settings.fadeOutMs == 0);
    CHECK(read.settings.changeFadeMs == 0);
    // Past the range: the default, noted.
    read = parse(R"({"schema": 1, "output": {"fadeOut": true}, "playback": {"changeFadeMs": 99999}})");
    CHECK(read.settings.changeFadeMs == defaultChangeFadeMs);
}

TEST_CASE("settings: mixers (#432)")
{
    Settings s;
    s.mixers = {
        {.id = "m1x00001", .name = "FOH", .kind = "xair", .active = true, .host = "192.168.1.20",
         .port = 0, .channel = 3, .levelDb = std::nullopt},
        {.id = "m1x00002", .name = "Stage", .kind = "xair", .active = false, .host = "10.0.0.5",
         .port = 10025, .channel = 12, .levelDb = -5.5f, .manual = true},
    };
    const std::string text = serializeSettings(s);
    for (const char* member : {"\"mixers\": {", "\"kind\": \"xair\"", "\"levelDb\": null",
                               "\"levelDb\": -5.5", "\"channel\": 12"}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    const SettingsRead read = parse(text);
    CHECK_MESSAGE(read.notes.empty(), (read.notes.empty() ? std::string() : read.notes.front()));
    CHECK(read.settings.mixers == s.mixers);

    // An unknown kind or a duplicate id is skipped, noted; the rest is read.
    const SettingsRead bad = parse(R"({"schema": 1, "mixers": {"devices": [
        {"id": "a", "kind": "yamaha-ql", "host": "x"},
        {"id": "b", "host": "y", "channel": 999},
        {"id": "b", "host": "z"}]}})");
    REQUIRE(bad.settings.mixers.size() == 1);
    CHECK(bad.settings.mixers[0].host == "y");
    CHECK(bad.settings.mixers[0].channel == 1); // out of range: the default
    CHECK(bad.notes.size() >= 3);
}

TEST_CASE("settings: the hvsc group (DESIGN §8.1)")
{
    // Nobody was asked yet: no check, no source of the user's own.
    const Settings defaults;
    CHECK(defaults.hvsc.source.empty());
    CHECK_FALSE(defaults.hvsc.checkReleases);
    CHECK(defaults.hvsc.lastCheck == 0);
    CHECK(defaults.hvsc.latestSeen == 0);
    CHECK_FALSE(defaults.hvsc.asked);
    std::string text = serializeSettings(defaults);
    for (const char* member : {"\"hvsc\": {", "\"source\": null", "\"checkReleases\": false",
                               "\"lastCheck\": 0", "\"latestSeen\": 0", "\"asked\": false"}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }

    Settings settings;
    settings.hvsc = {.source = "http://mirror.example/HVSC", .checkReleases = true,
                     .lastCheck = 4'102'444'800, .latestSeen = 86, .asked = true}; // past 2038
    text = serializeSettings(settings);
    for (const char* member : {"\"source\": \"http://mirror.example/HVSC\"", "\"checkReleases\": true",
                               "\"lastCheck\": 4102444800", "\"latestSeen\": 86", "\"asked\": true"}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    CHECK(parse(text).settings.hvsc == settings.hvsc);

    // A file from before the group: the defaults, and nothing to note.
    const SettingsRead before = parse(R"({"schema": 1, "paths": {"hvsc": "/music/C64Music"}})");
    CHECK(before.settings.hvsc == HvscSettings{});
    CHECK(before.notes.empty());

    // What can't be used is noted and keeps its default; the rest is read.
    const SettingsRead bad = parse(R"({"schema": 1, "hvsc": {"source": 7, "checkReleases": "yes",
        "lastCheck": -5, "latestSeen": 10000, "asked": true}})");
    CHECK(bad.settings.hvsc == HvscSettings{.asked = true});
    CHECK(bad.notes.size() == 4);

    // Out of range values never reach the file.
    settings.hvsc.lastCheck = -1;
    settings.hvsc.latestSeen = 123456;
    text = serializeSettings(settings);
    CHECK(contains(text, "\"lastCheck\": 0"));
    CHECK(contains(text, "\"latestSeen\": 9999"));
}

TEST_CASE("settings: Ultimate devices and local output use the documented names")
{
    // An empty list is still written: arrays aren't merged, so it can't come back.
    std::string text = serializeSettings(Settings{});
    CHECK(contains(text, "\"localOutput\": true"));
    CHECK(contains(text, "\"ultimate\": {"));
    CHECK(contains(text, "\"devices\": []"));
    CHECK(contains(text, "\"connectTimeoutMs\": 3000"));
    CHECK(contains(text, "\"requestTimeoutMs\": 15000"));

    Settings settings;
    settings.ultimateDevices.push_back({.id = "0badf00d", .host = "c64u", .active = true,
                                        .startDelayMs = 99999});
    text = serializeSettings(settings);
    for (const char* member : {"\"id\": \"0badf00d\"", "\"name\": \"\"", "\"host\": \"c64u\"",
                               "\"password\": null", "\"active\": true",
                               "\"startDelayMs\": 5000", "\"onQuit\": \"ask\"",
                               "\"onDisconnect\": \"ask\"",
                               "\"product\": \"\"", "\"firmware\": \"\""}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    const SettingsRead read = parse(text);
    REQUIRE(read.settings.ultimateDevices.size() == 1);
    CHECK(read.settings.ultimateDevices[0].startDelayMs == maxUltimateStartDelayMs);
    CHECK(read.settings.ultimateDevices[0].password.empty());
    CHECK(read.notes.empty());
}

TEST_CASE("settings: bad Ultimate devices are noted and skipped, the rest is read")
{
    const SettingsRead read = parse(R"({"schema": 1, "ultimate": {"devices": [
        {"id": "aaaa0001", "host": "u64", "startDelayMs": -5, "onQuit": "explode",
         "active": "yes", "password": 7},
        42,
        {"host": "no-id"},
        {"id": "", "host": "empty-id"},
        {"id": "aaaa0001", "host": "taken"},
        {"id": "aaaa0002", "host": "u2", "onQuit": "KEEPPLAYING", "password": "pw",
         "onDisconnect": "reset"}
    ]}})");
    const auto& devices = read.settings.ultimateDevices;
    REQUIRE(devices.size() == 2);
    CHECK(devices[0].id == "aaaa0001");
    CHECK(devices[0].host == "u64");
    CHECK(devices[0].startDelayMs == 0);
    CHECK(devices[0].onQuit == UltimateQuit::Ask);
    CHECK(devices[0].onDisconnect == UltimateQuit::Ask);
    CHECK_FALSE(devices[0].active);
    CHECK(devices[0].password.empty());
    CHECK(devices[1].id == "aaaa0002");
    CHECK(devices[1].onQuit == UltimateQuit::KeepPlaying);
    CHECK(devices[1].onDisconnect == UltimateQuit::Reset);
    CHECK(devices[1].password == "pw");
    for (const char* key : {"ultimate.devices[0].startDelayMs:", "ultimate.devices[0].onQuit:",
                            "ultimate.devices[0].active:", "ultimate.devices[0].password:",
                            "ultimate.devices[1]: expected an object",
                            "ultimate.devices[2]: no id", "ultimate.devices[3]: no id",
                            "ultimate.devices[4]: the id \"aaaa0001\" is taken"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, key));
    }

    const SettingsRead badTimeout = parse(
        R"({"schema": 1, "ultimate": {"connectTimeoutMs": 10, "requestTimeoutMs": 999999}})");
    CHECK(badTimeout.settings.ultimateConnectTimeoutMs == 3000);
    CHECK(badTimeout.settings.ultimateRequestTimeoutMs == 15000);
    CHECK(anyNoteMentions(badTimeout.notes, "ultimate.connectTimeoutMs:"));
    CHECK(anyNoteMentions(badTimeout.notes, "ultimate.requestTimeoutMs:"));
    CHECK(parse(R"({"schema": 1, "ultimate": {"connectTimeoutMs": 30000}})")
              .settings.ultimateConnectTimeoutMs == maxUltimateConnectTimeoutMs);

    const SettingsRead notList = parse(R"({"schema": 1, "ultimate": {"devices": {"id": "x"}}})");
    CHECK(notList.settings.ultimateDevices.empty());
    CHECK(anyNoteMentions(notList.notes, "ultimate.devices: expected an array"));
    const SettingsRead notObject = parse(R"({"schema": 1, "ultimate": [], "output": {"localOutput": 1}})");
    CHECK(notObject.settings == Settings{});
    CHECK(anyNoteMentions(notObject.notes, "ultimate: expected an object"));
    CHECK(anyNoteMentions(notObject.notes, "output.localOutput:"));
}

TEST_CASE("settings: a device's unknown members are kept by id when the list changes")
{
    const std::string file = R"({"schema": 1, "ultimate": {"futureGroup": 1, "devices": [
        {"id": "aaaa0001", "name": "U64", "host": "u64", "futureKnob": {"level": 3}},
        {"id": "aaaa0002", "name": "U2+", "host": "u2", "futureKnob": "gone with it"}
    ]}})";
    const SettingsRead read = parse(file);
    REQUIRE(read.settings.ultimateDevices.size() == 2);
    Settings ours = read.settings;
    ours.ultimateDevices[0].name = "Kellari";
    ours.ultimateDevices.erase(ours.ultimateDevices.begin() + 1);
    ours.ultimateDevices.push_back({.id = "aaaa0003", .host = "c64u"});

    const std::string saved = serializeSettings(ours, file, &read.settings);
    CHECK(parse(saved).settings == ours);
    CHECK(contains(saved, "\"level\": 3"));
    CHECK(contains(saved, "\"futureGroup\": 1"));
    CHECK_FALSE(contains(saved, "gone with it")); // removed here: stays removed
    CHECK_FALSE(contains(saved, "\"u2\""));

    // Unchanged here: the file's list as it is, another instance's edit included.
    const std::string theirs = R"({"schema": 1, "ultimate": {"devices": [
        {"id": "aaaa0001", "name": "Theirs", "host": "u64", "futureKnob": 1}]}})";
    Settings volumeOnly = read.settings;
    volumeOnly.volume = 0.5f;
    const SettingsRead again = parse(serializeSettings(volumeOnly, theirs, &read.settings));
    REQUIRE(again.settings.ultimateDevices.size() == 1);
    CHECK(again.settings.ultimateDevices[0].name == "Theirs");
    CHECK(again.settings.volume == 0.5f);
}

TEST_CASE("settings: USB SID devices use the documented names")
{
    // Written even when empty, like the Ultimates' list, and nothing else of the group.
    std::string text = serializeSettings(Settings{});
    CHECK(contains(text, "\"usbSid\": {\n    \"devices\": []\n  }"));

    Settings settings;
    settings.usbSidDevices.push_back({.id = "5eed0001", .clockPpm = 99999});
    settings.usbSidDevices.push_back(
        {.id = "5eed0002", .name = "4U", .active = true, .port = "0-1.2",
         .sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos8580, UsbSidChip::None, UsbSidChip::None},
         .pitch = UsbSidPitch::Raw, .clockPpm = -282});
    text = serializeSettings(settings);
    for (const char* member : {"\"id\": \"5eed0001\"", "\"kind\": \"hardsid4u\"", "\"name\": \"\"",
                               "\"active\": false", "\"port\": \"\"",
                               "\"pitch\": \"corrected\"", "\"clockPpm\": 2000",
                               "\"active\": true", "\"port\": \"0-1.2\"",
                               "\"pitch\": \"raw\"", "\"clockPpm\": -282"}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    const SettingsRead read = parse(text);
    CHECK(read.notes.empty());
    REQUIRE(read.settings.usbSidDevices.size() == 2);
    CHECK(read.settings.usbSidDevices[0].clockPpm == maxUsbSidClockPpm);
    // A new entry: no socket has a chip, so it can't play yet.
    CHECK(read.settings.usbSidDevices[0].sockets == std::array<UsbSidChip, usbSidSockets>{});
    settings.usbSidDevices[0].clockPpm = maxUsbSidClockPpm;
    CHECK(read.settings == settings);

    // What a user types by hand: the fewest members that play.
    const SettingsRead byHand = parse(R"({"schema": 1, "usbSid": {"devices": [
        {"id": "hardsid1", "active": true, "sockets": ["6581", "6581"]}]}})");
    CHECK(byHand.notes.empty());
    REQUIRE(byHand.settings.usbSidDevices.size() == 1);
    const UsbSidDeviceSettings& device = byHand.settings.usbSidDevices[0];
    CHECK(device.kind == UsbSidKind::HardSid4U);
    CHECK(device.active);
    CHECK(device.port.empty());
    CHECK(device.sockets == std::array<UsbSidChip, usbSidSockets>{UsbSidChip::Mos6581, UsbSidChip::Mos6581,
                                                                  UsbSidChip::None, UsbSidChip::None});
    CHECK(device.playOn == 0);
    CHECK(device.pitch == UsbSidPitch::Corrected);
    CHECK(device.clockPpm == 0);
    // Without the group nothing is there: no USB code runs.
    CHECK(parse(R"({"schema": 1})").settings.usbSidDevices.empty());
}

TEST_CASE("settings: the SID collection's defaults: SID ids per kind of tune (#334, #315)")
{
    Settings settings;
    UsbSidDeviceSettings device;
    device.id = "5eed0002";
    device.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::Mos8580};
    device.sids = {{{"51d00001", "R4AR 3789", ""}, {"51d00002", "", ""}, {"51d00003", "", ""}, {"51d00004", "", ""}}};
    settings.usbSidDevices.push_back(device);
    // Nothing set: every kind is written, empty, once for the collection.
    std::string text = serializeSettings(settings);
    for (const char* member : {"\"defaults\": {", "\"6581\": []", "\"2sid6581\": []",
                               "\"3sid6581\": []", "\"8580\": []", "\"2sid8580\": []",
                               "\"3sid8580\": []"}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    CHECK(text.find("\"defaults\"") == text.rfind("\"defaults\""));
    SettingsRead read = parse(text);
    CHECK(read.notes.empty());
    CHECK(read.settings == settings);

    // Set: the ids in the tune's SID order; a SID without a choice before one with is "".
    // Every entry has them, as the collection's.
    auto& defaults = settings.usbSidDefaults;
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Sid6581)] = {"51d00003"};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Sid8580)] = {"51d00004"};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Dual6581)] = {"51d00002", "51d00001"};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Triple6581)] = {"51d00001", "", "51d00003"};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Dual8580)] = {"51d00004", ""};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Triple8580)] = {"51d00004", "51d00001", "gone0001"};
    syncUsbSidDefaults(settings.usbSidDevices, settings.usbSidDefaults);
    text = serializeSettings(settings);
    read = parse(text);
    // A SID in no socket and not a spare was removed from the collection: its choice goes,
    // noted (#420). The rest are read as written.
    REQUIRE(read.notes.size() == 1);
    CHECK(anyNoteMentions(read.notes, "usbSid.defaults: 1 SID no longer in the collection"));
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Triple8580)][2].clear();
    syncUsbSidDefaults(settings.usbSidDevices, settings.usbSidDefaults);
    CHECK(read.settings == settings);
    CHECK(read.settings.usbSidDevices[0].defaults == defaults);
    CHECK(contains(text, "\"2sid8580\": [\n        \"51d00004\"\n      ]"));
    // A spare's choice stays: the chip may be fitted again.
    settings.usbSidSpares.push_back({{"5aa00001", "Spare one", ""}, UsbSidChip::Mos6581});
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Triple8580)][2] = "5aa00001";
    syncUsbSidDefaults(settings.usbSidDevices, settings.usbSidDefaults);
    read = parse(serializeSettings(settings));
    CHECK(read.notes.empty());
    CHECK(read.settings.usbSidDefaults == defaults);

    // A file from before has none: every default is automatic, and nothing is noted.
    read = parse(R"({"schema": 1, "usbSid": {"devices": [
        {"id": "hardsid1", "sockets": ["6581", "8580"], "playOn": 2}]}})");
    CHECK(read.notes.empty());
    REQUIRE(read.settings.usbSidDevices.size() == 1);
    CHECK(read.settings.usbSidDefaults == Settings{}.usbSidDefaults);
    // "Play on" is a session's since #315: an old file's is let go of, unnoted.
    CHECK(read.settings.usbSidDevices[0].playOn == 0);

    // Before #315 each entry had its own: the first entry's that has any become the
    // collection's, a socket's "#n" by the SID's id when it has one. What is wrong is
    // noted and the rest is read.
    read = parse(R"({"schema": 1, "usbSid": {"devices": [
        {"id": "hardsid0", "defaults": {}},
        {"id": "hardsid1", "sockets": [{"id": "51d0000a", "name": "", "chip": "6581"}, "6581", "none", "8580"],
         "defaults": {"8580": ["#4"], "2sid6581": ["#1", "#2", "#4"], "6581": "#1",
                      "3sid6581": ["#1", 2, "#4"], "4sid6581": ["#1"]}},
        {"id": "hardsid2", "defaults": []}]}})");
    REQUIRE(read.settings.usbSidDevices.size() == 3);
    const auto& byHand = read.settings.usbSidDefaults;
    CHECK(byHand[static_cast<std::size_t>(UsbSidDefaultCase::Sid8580)] == UsbSidDefault{"#4", "", ""});
    CHECK(byHand[static_cast<std::size_t>(UsbSidDefaultCase::Dual6581)] == UsbSidDefault{"51d0000a", "#2", ""});
    CHECK(byHand[static_cast<std::size_t>(UsbSidDefaultCase::Sid6581)] == UsbSidDefault{});
    CHECK(byHand[static_cast<std::size_t>(UsbSidDefaultCase::Triple6581)] == UsbSidDefault{"51d0000a", "", "#4"});
    CHECK(read.settings.usbSidDevices[2].defaults == byHand);
    for (const char* key : {"usbSid.devices[1].defaults.2sid6581: more than 2 SIDs",
                            "usbSid.devices[1].defaults.6581: expected an array",
                            "usbSid.devices[1].defaults.3sid6581: SID 2:",
                            "usbSid.devices[2].defaults: expected an object"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, key));
    }

    // A newer version's kind inside "defaults" stays in the file when it is written.
    const std::string newer = R"({"schema": 1, "usbSid": {"devices": [{"id": "5eed0002", "sockets": ["6581"]}],
        "defaults": {"6581": ["old"], "4sid6581": ["x"]}}})";
    text = serializeSettings(settings, newer);
    CHECK(contains(text, "\"4sid6581\""));
    CHECK(parse(text).settings == settings);
}

TEST_CASE("settings: a HardSID UPlay and a Uno (#304)")
{
    Settings settings;
    settings.usbSidDevices.push_back({.id = "5eed0001", .kind = UsbSidKind::HardSidUPlay,
                                      .sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos8580}});
    settings.usbSidDevices.push_back({.id = "5eed0002", .kind = UsbSidKind::HardSidUno,
                                      .sockets = {UsbSidChip::Mos8580}});
    const std::string text = serializeSettings(settings);
    CHECK(contains(text, "\"kind\": \"hardsiduplay\""));
    CHECK(contains(text, "\"kind\": \"hardsiduno\""));
    const SettingsRead read = parse(text);
    CHECK(read.notes.empty());
    CHECK(read.settings == settings);

    CHECK(usbSidSocketCount(UsbSidKind::HardSid4U) == 4);
    CHECK(usbSidSocketCount(UsbSidKind::HardSidUPlay) == 2);
    CHECK(usbSidSocketCount(UsbSidKind::HardSidUno) == 1);
    CHECK(usbSidLiveSockets(UsbSidKind::HardSidUPlay) == 1);
    CHECK(usbSidKindKey(UsbSidKind::HardSidUno) == "hardsiduno");
    CHECK(usbSidKindLabel(UsbSidKind::HardSidUPlay) == "HardSID UPlay");

    // By hand: sockets and a "Play on" past what the kind has are let go of, once noted.
    const SettingsRead byHand = parse(R"({"schema": 1, "usbSid": {"devices": [
        {"id": "uno1", "kind": "hardsiduno", "sockets": ["6581", "8580", "8580"], "playOn": 3}]}})");
    REQUIRE(byHand.settings.usbSidDevices.size() == 1);
    const UsbSidDeviceSettings& uno = byHand.settings.usbSidDevices[0];
    CHECK(uno.sockets == std::array<UsbSidChip, usbSidSockets>{UsbSidChip::Mos6581});
    CHECK(uno.playOn == 0);
    CHECK(byHand.notes.size() == 1);
    CHECK(anyNoteMentions(byHand.notes, "a HardSID Uno has 1 socket"));
}

TEST_CASE("settings: bad USB SID devices are noted and skipped, the rest is read")
{
    const SettingsRead read = parse(R"({"schema": 1,
        "ultimate": {"devices": [{"id": "aaaa0001", "host": "u64"}]},
        "usbSid": {"devices": [
            {"id": "bbbb0001", "sockets": ["6581", "sid", 8580, "8580", "6581"], "playOn": 5,
             "pitch": "flat", "clockPpm": 5000, "active": 1, "port": 3},
            7,
            {"name": "no id"},
            {"id": "bbbb0001", "name": "taken"},
            {"id": "aaaa0001", "name": "an Ultimate's"},
            {"id": "bbbb0002", "kind": "usbsidpico"},
            {"id": "bbbb0003", "kind": "HardSID4U", "sockets": "6581", "playOn": "left"},
            {"id": "bbbb0004", "playOn": "auto", "pitch": "RAW", "clockPpm": -2000}
        ]}})");
    const auto& devices = read.settings.usbSidDevices;
    REQUIRE(devices.size() == 3);
    CHECK(devices[0].id == "bbbb0001");
    CHECK(devices[0].sockets == std::array<UsbSidChip, usbSidSockets>{UsbSidChip::Mos6581, UsbSidChip::None,
                                                                      UsbSidChip::None, UsbSidChip::Mos8580});
    CHECK(devices[0].playOn == 0);
    CHECK(devices[0].pitch == UsbSidPitch::Corrected);
    CHECK(devices[0].clockPpm == 0);
    CHECK_FALSE(devices[0].active);
    CHECK(devices[0].port.empty());
    CHECK(devices[1].id == "bbbb0003");
    CHECK(devices[1].sockets == std::array<UsbSidChip, usbSidSockets>{});
    CHECK(devices[2].id == "bbbb0004");
    CHECK(devices[2].pitch == UsbSidPitch::Raw);
    CHECK(devices[2].clockPpm == -2000);
    for (const char* key : {"usbSid.devices[0].sockets: socket 2:", "usbSid.devices[0].sockets: socket 3:",
                            "usbSid.devices[0].sockets: more than 4 sockets",
                            "usbSid.devices[0].pitch:",
                            "usbSid.devices[0].clockPpm:", "usbSid.devices[0].active:",
                            "usbSid.devices[0].port:", "usbSid.devices[1]: expected an object",
                            "usbSid.devices[2]: no id", "usbSid.devices[3]: the id \"bbbb0001\" is taken",
                            "usbSid.devices[4]: the id \"aaaa0001\" is taken",
                            "usbSid.devices[5]: a kind this version doesn't know",
                            "usbSid.devices[6].sockets: expected an array"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, key));
    }
    // The Ultimate with that id is untouched.
    REQUIRE(read.settings.ultimateDevices.size() == 1);

    const SettingsRead notList = parse(R"({"schema": 1, "usbSid": {"devices": 4}})");
    CHECK(notList.settings.usbSidDevices.empty());
    CHECK(anyNoteMentions(notList.notes, "usbSid.devices: expected an array"));
    CHECK(anyNoteMentions(parse(R"({"schema": 1, "usbSid": []})").notes, "usbSid: expected an object"));
}

TEST_CASE("settings: a USB SID device's unknown members are kept by id when the list changes")
{
    const std::string file = R"({"schema": 1, "usbSid": {"futureGroup": 1, "devices": [
        {"id": "bbbb0001", "name": "4U", "sockets": ["6581", "6581", "none", "none"],
         "futureKnob": {"level": 3}},
        {"id": "bbbb0002", "name": "Other", "futureKnob": "gone with it"}
    ]}})";
    const SettingsRead read = parse(file);
    REQUIRE(read.settings.usbSidDevices.size() == 2);
    Settings ours = read.settings;
    ours.usbSidDevices[0].active = true;
    ours.usbSidDevices.erase(ours.usbSidDevices.begin() + 1);

    const std::string saved = serializeSettings(ours, file, &read.settings);
    CHECK(parse(saved).settings == ours);
    CHECK(contains(saved, "\"level\": 3"));
    CHECK(contains(saved, "\"futureGroup\": 1"));
    CHECK_FALSE(contains(saved, "gone with it")); // removed here: stays removed

    // Unchanged here: the file's list as it is, as when the user edits it while flipSID runs.
    const std::string theirs = R"({"schema": 1, "usbSid": {"devices": [
        {"id": "bbbb0001", "name": "Theirs", "active": true, "sockets": ["8580"]}]}})";
    Settings volumeOnly = read.settings;
    volumeOnly.volume = 0.5f;
    const SettingsRead again = parse(serializeSettings(volumeOnly, theirs, &read.settings));
    REQUIRE(again.settings.usbSidDevices.size() == 1);
    CHECK(again.settings.usbSidDevices[0].name == "Theirs");
    CHECK(again.settings.usbSidDevices[0].active);
    CHECK(again.settings.usbSidDevices[0].sockets[0] == UsbSidChip::Mos8580);
    CHECK(again.settings.volume == 0.5f);

    // A file from before the group existed gets it, empty, when it is next written.
    const std::string old = R"({"schema": 1, "output": {"volume": 1}})";
    CHECK(contains(serializeSettings(Settings{}, old, nullptr), "\"usbSid\""));
}

TEST_CASE("settings: an installed SID has its own id and name, in the socket's object form")
{
    Settings settings;
    UsbSidDeviceSettings device{.id = "5eed0001", .name = "4U"};
    device.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    device.sids[0] = {"51d00001", "R4AR 3789"};
    device.sids[1] = {"51d00002", ""};   // an id alone: not named yet
    device.sids[3] = {"", "8580R5 \"warm\""};  // a name alone: the app hasn't given the id yet
    settings.usbSidDevices.push_back(device);
    const std::string text = serializeSettings(settings);
    for (const char* member :
         {"\"id\": \"51d00001\"", "\"name\": \"R4AR 3789\"", "\"chip\": \"6581\"",
          "\"id\": \"51d00002\"", "\"name\": \"8580R5 \\\"warm\\\"\"", "\"chip\": \"8580\""}) {
        CAPTURE(member);
        CHECK(contains(text, member));
    }
    // A socket with neither stays in the first form, which older versions read too.
    CHECK(contains(text, "\"none\""));
    const SettingsRead read = parse(text);
    CHECK(read.notes.empty());
    CHECK(read.settings == settings);

    // The first form is read as chips with no names and no ids; both forms mix.
    const SettingsRead mixed = parse(R"({"schema": 1, "usbSid": {"devices": [
        {"id": "bbbb0001", "sockets": ["6581", {"id": "51d00009", "name": "Old faithful", "chip": "8580"},
                                       {"name": "No chip said"}, {"chip": "6581"}]}]}})");
    REQUIRE(mixed.settings.usbSidDevices.size() == 1);
    const UsbSidDeviceSettings& got = mixed.settings.usbSidDevices[0];
    CHECK(got.sockets == std::array<UsbSidChip, usbSidSockets>{UsbSidChip::Mos6581, UsbSidChip::Mos8580,
                                                               UsbSidChip::None, UsbSidChip::Mos6581});
    CHECK(got.sids[0] == UsbSidInstalled{});
    CHECK(got.sids[1] == UsbSidInstalled{"51d00009", "Old faithful"});
    CHECK(got.sids[2] == UsbSidInstalled{"", "No chip said"});
    CHECK(got.sids[3] == UsbSidInstalled{});
    CHECK(anyNoteMentions(mixed.notes, "usbSid.devices[0].sockets: socket 3:"));
    CHECK(mixed.notes.size() == 1);
}

TEST_CASE("settings: an installed SID's id is unique; a taken one is dropped, the SID is kept")
{
    const SettingsRead read = parse(R"({"schema": 1,
        "ultimate": {"devices": [{"id": "aaaa0001", "host": "u64"}]},
        "usbSid": {"devices": [
            {"id": "bbbb0001", "sockets": [{"id": "51d00001", "name": "First", "chip": "6581"},
                                           {"id": "51d00001", "name": "Its twin", "chip": "6581"},
                                           {"id": "bbbb0001", "name": "The entry's", "chip": "8580"},
                                           {"id": "aaaa0001", "name": "An Ultimate's", "chip": "8580"}]},
            {"id": "bbbb0002", "sockets": [{"id": "51d00001", "name": "Another entry's", "chip": "6581"},
                                           {"id": "bbbb0001", "name": "That entry's", "chip": "6581"},
                                           {"id": "51d00002", "name": "Fine", "chip": "8580"}]}
        ]}})");
    const auto& devices = read.settings.usbSidDevices;
    REQUIRE(devices.size() == 2);
    CHECK(devices[0].sids[0] == UsbSidInstalled{"51d00001", "First"});
    CHECK(devices[0].sids[1] == UsbSidInstalled{"", "Its twin"});
    CHECK(devices[0].sids[2] == UsbSidInstalled{"", "The entry's"});
    CHECK(devices[0].sids[3] == UsbSidInstalled{"", "An Ultimate's"});
    CHECK(devices[0].sockets[1] == UsbSidChip::Mos6581);
    CHECK(devices[1].sids[0] == UsbSidInstalled{"", "Another entry's"});
    CHECK(devices[1].sids[1] == UsbSidInstalled{"", "That entry's"});
    CHECK(devices[1].sids[2] == UsbSidInstalled{"51d00002", "Fine"});
    CHECK(read.notes.size() == 5);
    CHECK(anyNoteMentions(read.notes, "usbSid.devices[0].sockets: socket 2: the id \"51d00001\" is taken"));
    CHECK(anyNoteMentions(read.notes, "usbSid.devices[1].sockets: socket 1: the id \"51d00001\" is taken"));
}

TEST_CASE("settings: an installed SID's unknown members follow its id, also to another socket")
{
    const std::string file = R"({"schema": 1, "usbSid": {"devices": [
        {"id": "bbbb0001", "sockets": [
            {"id": "51d00001", "name": "R4AR", "chip": "6581", "futureBias": 0.25},
            {"id": "51d00002", "name": "R5", "chip": "8580", "futureBias": 0.75},
            "none", "none"]}]}})";
    const SettingsRead read = parse(file);
    REQUIRE(read.settings.usbSidDevices.size() == 1);
    Settings ours = read.settings;
    UsbSidDeviceSettings& device = ours.usbSidDevices[0];
    // The 8580 moves to socket 4 and is renamed; the 6581 stays.
    std::swap(device.sockets[1], device.sockets[3]);
    std::swap(device.sids[1], device.sids[3]);
    device.sids[3].name = "R5 warm";

    const std::string saved = serializeSettings(ours, file, &read.settings);
    CHECK(parse(saved).settings == ours);
    CHECK(contains(saved, "\"futureBias\": 0.25"));
    CHECK(contains(saved, "\"futureBias\": 0.75"));
    // Each with its own SID still: the 8580's is behind the 6581's, in socket 4's object.
    const auto renamed = saved.find("\"name\": \"R5 warm\"");
    const auto moved = saved.find("\"futureBias\": 0.75");
    REQUIRE(renamed != std::string::npos);
    REQUIRE(moved != std::string::npos);
    CHECK(saved.find("\"futureBias\": 0.25") < renamed);
    CHECK(moved > renamed);
    CHECK(saved.find('}', renamed) > moved);
}

TEST_CASE("settings: missing members keep their defaults")
{
    const SettingsRead read = parse(R"({"schema": 1, "output": {"volume": 0.5}})");
    Settings expected;
    expected.volume = 0.5f;
    CHECK(read.settings == expected);
    CHECK(read.notes.empty());

    const SettingsRead empty = parse("{}");
    CHECK(empty.settings == Settings{});
    CHECK(empty.schema == 0);
    CHECK(anyNoteMentions(empty.notes, "schema: missing"));
}

TEST_CASE("settings: a bad member keeps its default and is noted, the rest is read")
{
    const SettingsRead read = parse(R"({
        "schema": 1,
        "paths": {"hvsc": 42, "roms": "/roms"},
        "engine": {"engine": "resid", "chip": "6582", "filter6581Curve": 2.0,
                   "residBias8580": -9000, "dither": "yes", "combinedWaveforms8580": "WEAK"},
        "output": {"volume": "loud", "muted": true},
        "playback": {"silenceSeconds": -1, "defaultSongLengthMs": 1.5, "fadeOutMs": 99999},
        "ui": {"panels": {"Engine": false, "Output": "no"}, "window": {"width": 800}},
        "engine2": []
    })");
    const Settings& s = read.settings;
    const Settings defaults;
    CHECK(s.hvscPath.empty());
    CHECK(s.romDirectory == "/roms");
    CHECK(s.volume == defaults.volume);
    CHECK(s.muted);
    CHECK(s.silenceSeconds == defaults.silenceSeconds);
    CHECK(s.defaultSongLengthMs == defaults.defaultSongLengthMs);
    CHECK(s.fadeOutMs == defaults.fadeOutMs);
    CHECK(s.panels == std::map<std::string, bool>{{"Engine", false}});
    CHECK(s.window == WindowPlacement{}); // a width without a height is no size

    for (const char* key : {"paths.hvsc", "output.volume",
                            "playback.silenceSeconds", "playback.defaultSongLengthMs",
                            "playback.fadeOutMs", "ui.panels.Output"}) {
        CAPTURE(key);
        CHECK(anyNoteMentions(read.notes, std::string(key) + ":"));
    }
}

TEST_CASE("settings: a whole group of the wrong type is noted and skipped")
{
    const SettingsRead read = parse(R"({"schema": 1, "playback": "fast", "output": {"muted": true}})");
    CHECK(read.settings.defaultSongLengthMs == Settings{}.defaultSongLengthMs);
    CHECK(read.settings.muted);
    CHECK(anyNoteMentions(read.notes, "playback: expected an object"));
}

TEST_CASE("settings: text that isn't a JSON object isn't settings")
{
    for (const char* text : {"", "not json", "{\"schema\": 1,", "[1, 2]", "\"settings\"", "null"}) {
        CAPTURE(text);
        SettingsRead read;
        CHECK_FALSE(parseSettings(text, read));
        CHECK(read.settings == Settings{});
        CHECK_FALSE(read.notes.empty());
    }
    SettingsRead read;
    CHECK_FALSE(parseSettings("{\n  \"schema\": 1,\n  oops\n}", read));
    CHECK(anyNoteMentions(read.notes, "line 3"));
}

TEST_CASE("settings: hand edits with comments, trailing commas and a BOM are read")
{
    const SettingsRead read = parse("\xEF\xBB\xBF{\n"
                                    "  // my settings\n"
                                    "  \"schema\": 1,\n"
                                    "  \"output\": {\"muted\": true, /* for now */ },\n"
                                    "}\n");
    CHECK(read.settings.muted);
    CHECK(read.notes.empty());
}

TEST_CASE("settings: an old file's engine group is kept, unused")
{
    // Its clock and stereo were the defaults' before profiles: they don't feed the global
    // ones that came with #241.
    const std::string file = R"({"schema": 1, "engine": {"engine": "resid", "dither": true,
        "clock": "ntsc", "stereo": false}})";
    const SettingsRead read = parse(file);
    CHECK(read.notes.empty());
    CHECK(read.settings == Settings{});
    CHECK_FALSE(read.hasClock);
    CHECK_FALSE(read.hasStereo);
    CHECK(contains(serializeSettings(read.settings, file), "\"dither\": true"));
}

TEST_CASE("settings: the clock and the stereo mix, global since profiles lost them")
{
    Settings settings;
    CHECK(settings.clock == ClockMode::Auto);
    CHECK(settings.stereo);
    std::string text = serializeSettings(settings);
    CHECK(contains(text, "\"clock\": \"auto\""));
    CHECK(contains(text, "\"stereo\": true"));
    settings.clock = ClockMode::Pal;
    settings.stereo = false;
    text = serializeSettings(settings);
    CHECK(contains(text, "\"clock\": \"pal\""));
    const SettingsRead read = parse(text);
    CHECK(read.settings.clock == ClockMode::Pal);
    CHECK_FALSE(read.settings.stereo);
    CHECK(read.hasClock);
    CHECK(read.hasStereo);

    const SettingsRead missing = parse(R"({"schema": 1, "output": {}, "playback": {}})");
    CHECK_FALSE(missing.hasClock);
    CHECK_FALSE(missing.hasStereo);

    const SettingsRead bad = parse(R"({"schema": 1, "output": {"stereo": "yes"},
        "playback": {"clock": "secam"}})");
    CHECK(bad.settings.clock == ClockMode::Auto);
    CHECK(bad.settings.stereo);
    CHECK(anyNoteMentions(bad.notes, "playback.clock:"));
    CHECK(anyNoteMentions(bad.notes, "output.stereo:"));
    // Present, though unusable: a conversion doesn't overwrite it either.
    CHECK(bad.hasClock);
    CHECK(bad.hasStereo);
}

TEST_CASE("settings: dual SID, off and hard left and right by default")
{
    Settings settings;
    CHECK_FALSE(settings.dualSid);
    CHECK(settings.dualSidSeparation == 1.0f);
    const std::string text = serializeSettings(settings);
    CHECK(contains(text, "\"dualSid\": false"));
    CHECK(contains(text, "\"dualSidSeparation\": 1"));

    const SettingsRead bad = parse(R"({"schema": 1, "output": {"dualSid": 1,
        "dualSidSeparation": 1.5}})");
    CHECK_FALSE(bad.settings.dualSid);
    CHECK(bad.settings.dualSidSeparation == 1.0f);
    CHECK(anyNoteMentions(bad.notes, "output.dualSid:"));
    CHECK(anyNoteMentions(bad.notes, "output.dualSidSeparation:"));
}

TEST_CASE("settings: another process's clock and stereo survive a save of other changes")
{
    Settings base;
    // The file as another flipSID left it: NTSC forced, mono.
    Settings theirs = base;
    theirs.clock = ClockMode::Ntsc;
    theirs.stereo = false;
    const std::string file = serializeSettings(theirs);
    Settings ours = base;
    ours.volume = 0.5f;
    const SettingsRead read = parse(serializeSettings(ours, file, &base));
    CHECK(read.settings.clock == ClockMode::Ntsc);
    CHECK_FALSE(read.settings.stereo);
    CHECK(read.settings.volume == 0.5f);
    // Ours win where we changed them.
    ours.clock = ClockMode::Pal;
    CHECK(parse(serializeSettings(ours, file, &base)).settings.clock == ClockMode::Pal);
}

TEST_CASE("settings: the open playlists are a JSON array; the old comma form is read (#363)")
{
    const SettingsRead none = parse(R"({"schema": 1})");
    CHECK_FALSE(none.settings.openPlaylists);

    const SettingsRead old = parse(R"({"schema": 1, "ui": {"openPlaylists": "3f09a1c2,liked", "activePlaylist": "liked"}})");
    REQUIRE(old.settings.openPlaylists);
    CHECK(*old.settings.openPlaylists == std::vector<std::string>{"3f09a1c2", "liked"});
    CHECK(parse(R"({"schema": 1, "ui": {"openPlaylists": ""}})").settings.openPlaylists ==
          std::vector<std::string>{});

    Settings s;
    s.openPlaylists = std::vector<std::string>{"Rock, Paper", "M\xC3\xB6rk\xC3\xB6", "liked"};
    s.activePlaylist = "Rock, Paper";
    const std::string text = serializeSettings(s, "");
    CHECK(text.find("\"Rock, Paper\",") != std::string::npos);
    const SettingsRead again = parse(text);
    CHECK(again.settings.openPlaylists == s.openPlaylists);
    CHECK(again.settings.activePlaylist == "Rock, Paper");
}

TEST_CASE("settings: the theme and its banner choice")
{
    const SettingsRead none = parse(R"({"schema": 1})");
    CHECK(none.settings.theme.empty());
    CHECK(none.settings.themeBanner == ThemeBanner::Ask);
    CHECK(none.settings.themeBannerAccepted.empty());

    const SettingsRead read = parse(
        R"({"schema": 1, "ui": {"theme": "alumni", "themeBanner": "never", "themeBannerAccepted": "zoo-2026"}})");
    CHECK(read.settings.theme == "alumni");
    CHECK(read.settings.themeBanner == ThemeBanner::Never);
    CHECK(read.settings.themeBannerAccepted == "zoo-2026");
    const SettingsRead again = parse(serializeSettings(read.settings, ""));
    CHECK(again.settings == read.settings);

    const SettingsRead bad = parse(R"({"schema": 1, "ui": {"themeBanner": "sometimes"}})");
    CHECK(bad.settings.themeBanner == ThemeBanner::Ask);
    CHECK_FALSE(bad.notes.empty());

    // Graphite is the built-in theme now: no folder of its own.
    CHECK(parse(R"({"schema": 1, "ui": {"theme": "graphite"}})").settings.theme.empty());
    CHECK(parse(R"({"schema": 1, "ui": {"theme": "paper"}})").settings.theme.empty());
    CHECK(parse(R"({"schema": 1, "ui": {"theme": "basic-blue"}})").settings.theme == "violet");
}

TEST_CASE("settings: text rendering (#139)")
{
    // Sharp (hinted) unless the file says otherwise: a 0.3.0 file has no say.
    CHECK(parse(R"({"schema": 1})").settings.textRendering == TextRendering::Sharp);
    const SettingsRead read = parse(R"({"schema": 1, "ui": {"textRendering": "smooth"}})");
    CHECK(read.settings.textRendering == TextRendering::Smooth);
    CHECK(read.notes.empty());
    const std::string json = serializeSettings(read.settings, "");
    CHECK(json.find("\"textRendering\": \"smooth\"") != std::string::npos);
    CHECK(parse(json).settings.textRendering == TextRendering::Smooth);
    const SettingsRead bad = parse(R"({"schema": 1, "ui": {"textRendering": "subpixel"}})");
    CHECK(bad.settings.textRendering == TextRendering::Sharp);
    CHECK_FALSE(bad.notes.empty());
}

TEST_CASE("settings: members this version doesn't know are kept when saving")
{
    const std::string file = R"({
        "schema": 1,
        "fromTheFuture": {"list": [1, 2, 3], "flag": true},
        "engine": {"engine": "resid", "someNewKnob": 0.25},
        "ui": {"panels": {"Browser": false, "Engine": true}, "skin": "light"}
    })";
    SettingsRead read = parse(file);
    read.settings.panels["Engine"] = false;

    const std::string saved = serializeSettings(read.settings, file);
    const SettingsRead again = parse(saved);
    CHECK(again.settings == read.settings);
    CHECK(contains(saved, "\"fromTheFuture\""));
    CHECK(contains(saved, "\"someNewKnob\": 0.25"));
    CHECK(contains(saved, "\"skin\": \"light\""));
    CHECK(again.settings.panels.at("Browser") == false);
    CHECK(again.settings.panels.at("Engine") == false);
    // The old engine group is no longer ours: kept as it was.
    CHECK(contains(saved, "\"engine\": \"resid\""));

    std::string error;
    const json::Doc doc = json::parse(saved, error);
    REQUIRE(doc);
    yyjson_val* future = yyjson_obj_get(yyjson_doc_get_root(doc.get()), "fromTheFuture");
    CHECK(yyjson_arr_size(yyjson_obj_get(future, "list")) == 3);
}

TEST_CASE("settings: a newer schema is read as far as it's known, and kept")
{
    const std::string file = R"({"schema": 7, "output": {"muted": true}, "newGroup": {}})";
    const SettingsRead read = parse(file);
    CHECK(read.schema == 7);
    CHECK(read.settings.muted);
    CHECK(anyNoteMentions(read.notes, "newer flipSID"));
    const std::string saved = serializeSettings(read.settings, file);
    CHECK(contains(saved, "\"schema\": 7"));
    CHECK(contains(saved, "\"newGroup\""));
    // Without a file to keep, it's ours.
    CHECK(contains(serializeSettings(read.settings), "\"schema\": 1"));
}

TEST_CASE("settings: values the file can't hold are made safe when writing")
{
    Settings settings;
    settings.volume = std::numeric_limits<float>::quiet_NaN();
    settings.silenceSeconds = 100000;
    settings.fadeOutMs = 100000;
    settings.defaultSongLengthMs = 0;
    const SettingsRead read = parse(serializeSettings(settings));
    CHECK(read.settings.volume == 1.0f);
    CHECK(read.settings.silenceSeconds == maxSilenceSeconds);
    CHECK(read.settings.fadeOutMs == maxFadeOutMs);
    CHECK(read.settings.defaultSongLengthMs == minSongLengthMs);
    CHECK(read.notes.empty());
}

TEST_CASE("settings store: missing file, save, load again")
{
    test::TempDir dir;
    // A directory that doesn't exist yet: the first save makes it.
    SettingsStore store(dir / "prefs" / "settings.json");
    SettingsStore::Status status{};
    const SettingsRead first = store.load(&status);
    CHECK(status == SettingsStore::Status::Missing);
    CHECK(first.settings == Settings{});

    std::string error;
    const Settings settings = unusualSettings();
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(filesIn(dir / "prefs") == std::vector<std::string>{"settings.json"});

    SettingsStore reopened(dir / "prefs" / "settings.json");
    const SettingsRead second = reopened.load(&status);
    CHECK(status == SettingsStore::Status::Loaded);
    CHECK(second.notes.empty());
    CHECK(second.settings == settings);
}

TEST_CASE("settings store: a corrupt file is kept as .bad and the defaults are used")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    const std::string garbage = "{\"schema\": 1, \"output\": {\"volume\": 0.5";
    writeText(file, garbage);

    SettingsStore store(file);
    SettingsStore::Status status{};
    const SettingsRead read = store.load(&status);
    CHECK(status == SettingsStore::Status::Corrupt);
    CHECK(read.settings == Settings{});
    CHECK(anyNoteMentions(read.notes, "not valid JSON"));
    CHECK(anyNoteMentions(read.notes, "settings.json.bad"));
    CHECK(readText(store.badCopyPath()) == garbage);
    CHECK(readText(file) == garbage); // replaced only by the next save

    std::string error;
    Settings settings;
    settings.muted = true;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    SettingsStore reopened(file);
    CHECK(reopened.load(&status).settings == settings);
    CHECK(status == SettingsStore::Status::Loaded);
    CHECK(readText(store.badCopyPath()) == garbage);
}

TEST_CASE("settings store: a file that can't be read isn't replaced")
{
    test::TempDir dir;
    // A folder where the file should be: there, but not readable as a file.
    fs::create_directories(dir / "settings.json" / "inside");
    SettingsStore store(dir / "settings.json");
    SettingsStore::Status status{};
    const SettingsRead read = store.load(&status);
    CHECK(status == SettingsStore::Status::Unreadable);
    CHECK(read.settings == Settings{});
    CHECK_FALSE(read.notes.empty());
    std::string error;
    CHECK_FALSE(store.save(Settings{}, error));
    CHECK_FALSE(error.empty());
    CHECK(fs::is_directory(dir / "settings.json" / "inside"));
}

TEST_CASE("settings store: unknown members survive a load and save through the file")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 1, "library": {"cache": "big"}, "output": {"volume": 0.5}})");
    SettingsStore store(file);
    SettingsRead read = store.load();
    CHECK(read.settings.volume == 0.5f);
    read.settings.volume = 0.75f;
    std::string error;
    REQUIRE(store.save(read.settings, error));
    // And again: what was preserved stays preserved over several saves.
    read.settings.muted = true;
    REQUIRE(store.save(read.settings, error));
    const std::string text = readText(file);
    CHECK(contains(text, "\"cache\": \"big\""));
    CHECK(contains(text, "\"volume\": 0.75"));
    CHECK(contains(text, "\"muted\": true"));
}

TEST_CASE("settings store: values a newer version wrote, which this one can't use, survive")
{
    // A newer flipSID's engine and preset names, and a range this version doesn't allow.
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 2,
        "engine": {"engine": "websid", "preset6581": "r2-future"},
        "playback": {"silenceSeconds": 1200},
        "ui": {"window": {"width": 1200, "height": 760}}})");
    SettingsStore store(file);
    SettingsRead read = store.load();
    CHECK(read.settings.silenceSeconds == Settings{}.silenceSeconds);

    // The window moved: that is saved, and the rest stays the newer version's.
    read.settings.window.width = 1000;
    std::string error;
    REQUIRE_MESSAGE(store.save(read.settings, error), error);
    std::string text = readText(file);
    CHECK(contains(text, "\"schema\": 2"));
    CHECK(contains(text, "\"engine\": \"websid\""));
    CHECK(contains(text, "\"preset6581\": \"r2-future\""));
    CHECK(contains(text, "\"silenceSeconds\": 1200"));
    CHECK(contains(text, "\"width\": 1000"));

    // Once the user sets the silence here, it's theirs.
    read.settings.silenceSeconds = 5;
    REQUIRE_MESSAGE(store.save(read.settings, error), error);
    text = readText(file);
    CHECK(contains(text, "\"silenceSeconds\": 5"));
    CHECK(contains(text, "\"engine\": \"websid\""));
}

TEST_CASE("settings store: two instances, and a hand edit, keep each other's changes")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    writeText(file, R"({"schema": 1, "output": {"volume": 1.0}})");
    SettingsStore first(file);
    SettingsStore second(file);
    Settings a = first.load().settings;
    Settings b = second.load().settings;
    std::string error;

    a.playForever = true;
    REQUIRE_MESSAGE(first.save(a, error), error);
    b.volume = 0.5f;
    REQUIRE_MESSAGE(second.save(b, error), error);
    SettingsRead both = SettingsStore(file).load();
    CHECK(both.settings.playForever);
    CHECK(both.settings.volume == 0.5f);

    // Edited by hand while the first one runs; its next save of something else keeps it.
    std::string text = readText(file);
    const std::string unmuted = "\"muted\": false";
    const std::size_t at = text.find(unmuted);
    REQUIRE(at != std::string::npos);
    text.replace(at, unmuted.size(), "\"muted\": true");
    writeText(file, text);
    a.fadeOutMs = 2000;
    REQUIRE_MESSAGE(first.save(a, error), error);
    const SettingsRead after = SettingsStore(file).load();
    CHECK(after.settings.muted);
    CHECK(after.settings.volume == 0.5f);
    CHECK(after.settings.fadeOutMs == 2000);
    CHECK(after.settings.playForever);

    // A setting both changed: the last save wins.
    a.volume = 0.25f;
    REQUIRE_MESSAGE(first.save(a, error), error);
    CHECK(SettingsStore(file).load().settings.volume == 0.25f);
}

TEST_CASE("settings: text that isn't UTF-8 is kept as its bytes, both ways")
{
    // A folder name in Latin-1 on Linux, as a dropped file or the command line gives it.
    Settings settings;
    settings.lastDirectory = "/tmp/M\xFCsik";
    settings.hvscPath = "/home/x/M\xFCsik/C64Music";
    const std::string text = serializeSettings(settings);
    REQUIRE_FALSE(text.empty());
    const SettingsRead read = parse(text);
    CHECK(read.settings == settings);

    // A hand edit saved in Latin-1: only that string is odd, the rest is read.
    const SettingsRead edited = parse("{\"schema\": 1, \"paths\": {\"hvsc\": "
                                      "\"/Users/x/M\xFCsik\"}, \"output\": {\"volume\": 0.3}}");
    CHECK(edited.settings.hvscPath == "/Users/x/M\xFCsik");
    CHECK(edited.settings.volume == 0.3f);

    test::TempDir dir;
    SettingsStore store(dir / "settings.json");
    std::string error;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    settings.volume = 0.5f; // saved again, still with the odd bytes
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(SettingsStore(dir / "settings.json").load().settings == settings);
}

TEST_CASE("settings: a document nested too deep isn't settings")
{
    // Written back pretty-printed, 10,000 levels would be 200 MB.
    std::string deep = "{\"schema\": 1, \"x\": ";
    for (int i = 0; i < 10000; ++i) {
        deep += "{\"a\": ";
    }
    deep += "1";
    deep += std::string(10000, '}');
    deep += "}";
    SettingsRead read;
    CHECK_FALSE(parseSettings(deep, read));
    CHECK(anyNoteMentions(read.notes, "nested"));

    // Settings' own depth, and some to spare, is fine.
    std::string fine = "{\"schema\": 1, \"x\": ";
    for (int i = 0; i < 20; ++i) {
        fine += "[";
    }
    fine += std::string(20, ']') + "}";
    SettingsRead ok;
    CHECK(parseSettings(fine, ok));
}

TEST_CASE("settings store: works in a directory with a non-ASCII name")
{
    test::TempDir dir;
    const fs::path prefs = dir.path() / fileio::pathFromUtf8("Käyttäjä ÅÖ 設定");
    SettingsStore store(prefs / "settings.json");
    Settings settings;
    settings.lastDirectory = fileio::utf8FromPath(prefs);
    std::string error;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(fs::is_regular_file(prefs / "settings.json"));
    SettingsStore reopened(prefs / "settings.json");
    CHECK(reopened.load().settings == settings);
}

TEST_CASE("file io: writeFileAtomically writes, replaces and leaves no temporary file")
{
    test::TempDir dir;
    const fs::path file = dir / "sub" / "data.json";
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "a longer first version\n", error), error);
    CHECK(readText(file) == "a longer first version\n");
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "short", error), error);
    CHECK(readText(file) == "short"); // nothing left over from the longer one
    REQUIRE(fileio::writeFileAtomically(file, "", error));
    CHECK(readText(file).empty());
    CHECK(filesIn(dir / "sub") == std::vector<std::string>{"data.json"});
    CHECK(fileio::temporaryPathFor(file).parent_path() == file.parent_path());
}

TEST_CASE("file io: a failed write leaves the old file as it was")
{
    test::TempDir dir;
    const fs::path file = dir / "data.json";
    writeText(file, "old");
    std::string error;

    // The temporary file can't be created.
    fs::create_directories(fileio::temporaryPathFor(file) / "blocker");
    CHECK_FALSE(fileio::writeFileAtomically(file, "new", error));
    CHECK_FALSE(error.empty());
    CHECK(readText(file) == "old");
    fs::remove_all(fileio::temporaryPathFor(file));

    // The target is a folder with something in it, which can't be replaced by a file.
    const fs::path folder = dir / "folder";
    fs::create_directories(folder / "inside");
    error.clear();
    CHECK_FALSE(fileio::writeFileAtomically(folder, "new", error));
    CHECK_FALSE(error.empty());
    CHECK(fs::is_directory(folder / "inside"));
    CHECK(filesIn(dir.path()) == std::vector<std::string>{"data.json", "folder"});
}

TEST_CASE("file io: non-ASCII names, and a leftover temporary file is overwritten")
{
    test::TempDir dir;
    const fs::path file = dir.path() / fileio::pathFromUtf8("Ärrä ñ 日本") / fileio::pathFromUtf8("sëttings.json");
    std::string error;
    fs::create_directories(file.parent_path());
    writeText(fileio::temporaryPathFor(file), "left over from a crash, and longer than the new data");
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "ü", error), error);
    CHECK(readText(file) == "ü");
    CHECK_FALSE(fs::exists(fileio::temporaryPathFor(file)));

    std::string data;
    REQUIRE(fileio::readWholeFile(file, data, error));
    CHECK(data == "ü");
    CHECK(fileio::utf8FromPath(file.filename()) == "sëttings.json");
}

TEST_CASE("file io: temporary files a crashed process left are removed when they're old")
{
    test::TempDir dir;
    const fs::path file = dir / "data.json";
    const auto old = fs::file_time_type::clock::now() - std::chrono::minutes(5);
    const auto leave = [&](const std::string& name, bool isOld) {
        writeText(dir / name, "left over");
        if (isOld) {
            fs::last_write_time(dir / name, old);
        }
    };
    leave("data.json.12345.tmp", true);  // a dead process's: removed
    leave("data.json.23456.tmp", false); // may be another instance writing now: kept
    leave("data.json.backup.tmp", true); // not ours
    leave("other.json.12345.tmp", true); // another file's
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(file, "new", error), error);
    CHECK(filesIn(dir.path()) == std::vector<std::string>{"data.json", "data.json.23456.tmp",
                                                          "data.json.backup.tmp",
                                                          "other.json.12345.tmp"});
}

TEST_CASE("file io: readWholeFile refuses files over the limit and reports missing ones")
{
    test::TempDir dir;
    writeText(dir / "big", std::string(100, 'x'));
    std::string data;
    std::string error;
    CHECK_FALSE(fileio::readWholeFile(dir / "big", data, error, 99));
    CHECK(contains(error, "too large"));
    CHECK(fileio::readWholeFile(dir / "big", data, error, 100));
    CHECK(data.size() == 100);
    error.clear();
    CHECK_FALSE(fileio::readWholeFile(dir / "missing", data, error));
    CHECK_FALSE(error.empty());
}

#ifndef _WIN32
TEST_CASE("file io: a replaced file keeps its permissions")
{
    test::TempDir dir;
    const fs::path file = dir / "private.json";
    writeText(file, "old");
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    std::string error;
    REQUIRE(fileio::writeFileAtomically(file, "new", error));
    CHECK(fs::status(file).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
}

TEST_CASE("settings store: a file with an Ultimate password is readable by its owner only")
{
    test::TempDir dir;
    const fs::path file = dir / "settings.json";
    SettingsStore store(file);
    store.load();
    Settings settings;
    settings.ultimateDevices.push_back({.id = "aaaa0001", .host = "u64"});
    std::string error;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    // Set here, so the user's umask doesn't decide what the file starts with.
    const fs::perms shared = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read |
                             fs::perms::others_read;
    fs::permissions(file, shared);
    REQUIRE_MESSAGE(store.save(settings, error), error);
    const fs::perms ownerOnly = fs::perms::owner_read | fs::perms::owner_write;
    CHECK(fs::status(file).permissions() == shared); // no password: left as it is

    settings.ultimateDevices[0].password = "secret";
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(fs::status(file).permissions() == ownerOnly);
    // Kept when the password goes: it may be back, and the user may have chosen it.
    settings.ultimateDevices[0].password.clear();
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(fs::status(file).permissions() == ownerOnly);

    // A password only the file has (another instance, a hand edit) counts too: it's written.
    fs::permissions(file, shared);
    Settings other = settings;
    other.ultimateDevices[0].password = "theirs";
    writeText(file, serializeSettings(other));
    settings.volume = 0.25f;
    REQUIRE_MESSAGE(store.save(settings, error), error);
    CHECK(SettingsStore(file).load().settings.ultimateDevices[0].password == "theirs");
    CHECK(fs::status(file).permissions() == ownerOnly);
}

TEST_CASE("file io: a file behind a symbolic link is replaced where it is, and the link kept")
{
    // As dotfile managers (stow, chezmoi) link settings.json into a folder of their own.
    test::TempDir dir;
    const fs::path real = dir / "dotfiles" / "settings.json";
    const fs::path link = dir / "prefs" / "settings.json";
    writeText(real, "old");
    fs::create_directories(link.parent_path());
    fs::create_symlink(fs::path("..") / "dotfiles" / "settings.json", link);
    std::string error;
    REQUIRE_MESSAGE(fileio::writeFileAtomically(link, "new", error), error);
    CHECK(fs::is_symlink(link));
    CHECK(readText(real) == "new");
    CHECK(filesIn(dir / "dotfiles") == std::vector<std::string>{"settings.json"});
    CHECK(filesIn(dir / "prefs") == std::vector<std::string>{"settings.json"});
}
#endif

} // namespace
} // namespace flipsid
