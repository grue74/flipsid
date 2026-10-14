// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What an Ultimate tells about itself (DESIGN §7.1, docs/ultimate-rest-api.md): GET /v1/info
// names the product and firmware, which decide whether it is a cartridge in a real C64 or a
// whole machine (Ultimate 64 class, whose timing flipSID can set), and whether its SID player
// has the last-page fix. Pure parsing, no I/O, so it's tested without a device.
//
//     std::string error;
//     const auto info = parseInfo(response.body, error);
//     if (info && info->deviceClass == DeviceClass::Machine) forceTiming();

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::ultimate {

enum class DeviceClass : std::uint8_t { Unknown, Cartridge, Machine };
const char* describe(DeviceClass deviceClass);

struct DeviceInfo {
    // From GET /v1/info: product, firmware_version, core_version (U64 class only),
    // fpga_version, git_commit_hash (3.15+), hostname.
    std::string product;
    std::string firmware;
    std::string core;
    std::string fpga;
    std::string gitHash;
    std::string hostname;
    DeviceClass deviceClass = DeviceClass::Unknown;
    bool operator==(const DeviceInfo&) const = default;
};

// Parses the answer to GET /v1/info. Needs a JSON object with a firmware_version string;
// the other members are optional. On failure returns nullopt and says why in error.
std::optional<DeviceInfo> parseInfo(std::string_view json, std::string& error);

// The product names of firmware 3.15a decide; a name it doesn't know is a machine when the
// device sent core_version (only the U64 builds do), else Unknown.
DeviceClass classify(std::string_view product, bool hasCoreVersion);

// Compares firmware versions like "3.15a" and "3.14e": the numbers first, then the letter
// suffix (none sorts before "a"). Returns <0, 0 or >0.
int compareFirmware(std::string_view a, std::string_view b);

// The release flipSID is developed against; older firmware works, with a warning.
inline constexpr std::string_view targetFirmware = "3.15a";

// Whether the firmware's SID player can play tunes that reach $FF00 (PR #960). The fix is
// in no release yet and every release up to 3.15a lacks it, so firmware newer than 3.15a
// is assumed fixed [PROPOSED]. An unofficial build of master may still say 3.15a.
bool hasLastPageFix(std::string_view firmware);

// GET /v1/configs/<category>/<item> answers {"<category>": {"<item>": {"current": ...}},
// "errors": []}, with current a string or a number. Returns the current value as text
// (strings exactly as sent, leading spaces included: " 0 dB").
std::optional<std::string> parseConfigCurrent(std::string_view json, std::string_view category,
                                              std::string_view item, std::string& error);

} // namespace flipsid::ultimate
