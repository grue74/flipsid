// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What an Ultimate says about itself: GET /v1/info as the U64 Elite and a cartridge answer
// it, the product table, firmware order and the last-page fix, and config item values.

#include <flipsid/ultimate/device_info.h>

#include <doctest/doctest.h>

#include <string>

namespace flipsid {
namespace {

using ultimate::DeviceClass;

TEST_CASE("ultimate: /v1/info of an Ultimate 64 Elite")
{
    // As firmware 3.15a answered on the U64 Elite (2026-10-07), the MACs shortened.
    const std::string json = R"({
        "product": "Ultimate 64 Elite",
        "firmware_version": "3.15a",
        "fpga_version": "122",
        "core_version": "1.50",
        "hostname": "Ultimate-64-Elite-1C9187",
        "unique_id": "1C9187",
        "git_commit_hash": "dddd29b2",
        "ethernet_mac": "00:00:00:00:00:00",
        "errors": []
    })";
    std::string error;
    const auto info = ultimate::parseInfo(json, error);
    REQUIRE(info);
    CHECK(info->product == "Ultimate 64 Elite");
    CHECK(info->firmware == "3.15a");
    CHECK(info->core == "1.50");
    CHECK(info->fpga == "122");
    CHECK(info->gitHash == "dddd29b2");
    CHECK(info->hostname == "Ultimate-64-Elite-1C9187");
    CHECK(info->deviceClass == DeviceClass::Machine);
}

TEST_CASE("ultimate: /v1/info of a cartridge on older firmware")
{
    std::string error;
    const auto info = ultimate::parseInfo(
        R"({"product":"Ultimate II+","firmware_version":"3.14e","fpga_version":"121",)"
        R"("hostname":"Ultimate-II-plus","errors":[]})",
        error);
    REQUIRE(info);
    CHECK(info->deviceClass == DeviceClass::Cartridge);
    CHECK(info->core.empty());
    CHECK(info->gitHash.empty());
}

TEST_CASE("ultimate: /v1/info that isn't one")
{
    std::string error;
    CHECK_FALSE(ultimate::parseInfo("", error));
    CHECK(error.find("not JSON") != std::string::npos);
    error.clear();
    CHECK_FALSE(ultimate::parseInfo("<html></html>", error));
    CHECK_FALSE(error.empty());
    error.clear();
    CHECK_FALSE(ultimate::parseInfo(R"(["Ultimate 64"])", error));
    CHECK(error == "not a JSON object");
    error.clear();
    CHECK_FALSE(ultimate::parseInfo(R"({"errors":["Forbidden."]})", error));
    CHECK(error == "no firmware_version");
    error.clear();
    CHECK_FALSE(ultimate::parseInfo(R"({"product":"Ultimate 64","firmware_version":3.15})", error));
    CHECK(error == "no firmware_version");
}

TEST_CASE("ultimate: cartridge or machine")
{
    CHECK(ultimate::classify("Ultimate II", false) == DeviceClass::Cartridge);
    CHECK(ultimate::classify("Ultimate II+", false) == DeviceClass::Cartridge);
    CHECK(ultimate::classify("Ultimate II+L", false) == DeviceClass::Cartridge);
    CHECK(ultimate::classify("Ultimate", false) == DeviceClass::Cartridge);
    CHECK(ultimate::classify("Ultimate 64", true) == DeviceClass::Machine);
    CHECK(ultimate::classify("Ultimate 64 Elite", true) == DeviceClass::Machine);
    CHECK(ultimate::classify("Ultimate 64-II", true) == DeviceClass::Machine);
    CHECK(ultimate::classify("C64 Ultimate", false) == DeviceClass::Machine);
    CHECK(ultimate::classify("C64 Ultimate (MK1)", false) == DeviceClass::Machine);
    // Names the firmware doesn't know: only U64 builds send core_version.
    CHECK(ultimate::classify("Ultimate 128", true) == DeviceClass::Machine);
    CHECK(ultimate::classify("Ultimate 128", false) == DeviceClass::Unknown);
    CHECK(ultimate::classify("Ultimate", true) == DeviceClass::Machine);
    CHECK(ultimate::classify("", false) == DeviceClass::Unknown);
    // A known cartridge name wins over a stray core_version.
    CHECK(ultimate::classify("Ultimate II+", true) == DeviceClass::Cartridge);
    CHECK(std::string(ultimate::describe(DeviceClass::Machine)) == "Machine");
}

TEST_CASE("ultimate: firmware versions")
{
    CHECK(ultimate::compareFirmware("3.15a", "3.15a") == 0);
    CHECK(ultimate::compareFirmware("3.14e", "3.15a") < 0);
    CHECK(ultimate::compareFirmware("3.15a", "3.14e") > 0);
    CHECK(ultimate::compareFirmware("3.15", "3.15a") < 0);
    CHECK(ultimate::compareFirmware("3.15b", "3.15a") > 0);
    CHECK(ultimate::compareFirmware("3.9", "3.15") < 0);
    CHECK(ultimate::compareFirmware("3.15.1", "3.15") > 0);
    CHECK(ultimate::compareFirmware("3.15", "3.15.0") == 0);
    CHECK(ultimate::compareFirmware("4.0", "3.15a") > 0);
    CHECK(ultimate::compareFirmware("3.15A", "3.15a") == 0);

    CHECK_FALSE(ultimate::hasLastPageFix("3.15a"));
    CHECK_FALSE(ultimate::hasLastPageFix("3.14e"));
    CHECK_FALSE(ultimate::hasLastPageFix("3.11"));
    CHECK_FALSE(ultimate::hasLastPageFix(""));
    CHECK_FALSE(ultimate::hasLastPageFix("unknown"));
    CHECK(ultimate::hasLastPageFix("3.15b"));
    CHECK(ultimate::hasLastPageFix("3.16"));
}

TEST_CASE("ultimate: a config item's current value")
{
    const std::string category = "U64 Specific Settings";
    std::string error;
    auto value = ultimate::parseConfigCurrent(
        R"({"U64 Specific Settings":{"System Mode":{"current":"PAL","values":["PAL","NTSC"],)"
        R"("default":"NTSC"}},"errors":[]})",
        category, "System Mode", error);
    REQUIRE(value);
    CHECK(*value == "PAL");

    // The leading space of the firmware's spelling survives.
    value = ultimate::parseConfigCurrent(
        R"({"Audio Mixer":{"Vol Master":{"current":" 0 dB"}},"errors":[]})", "Audio Mixer",
        "Vol Master", error);
    REQUIRE(value);
    CHECK(*value == " 0 dB");

    value = ultimate::parseConfigCurrent(
        R"({"U64 Specific Settings":{"Badline Timing":{"current":1,"min":0,"max":1}},"errors":[]})",
        category, "Badline Timing", error);
    REQUIRE(value);
    CHECK(*value == "1");

    CHECK_FALSE(ultimate::parseConfigCurrent(R"({"errors":["Function not found."]})", category,
                                             "System Mode", error));
    CHECK(error == "Function not found.");
    CHECK_FALSE(ultimate::parseConfigCurrent(R"({"U64 Specific Settings":{},"errors":[]})",
                                             category, "System Mode", error));
    CHECK(error.find("System Mode") != std::string::npos);
    CHECK_FALSE(ultimate::parseConfigCurrent(
        R"({"U64 Specific Settings":{"System Mode":{"current":null}}})", category,
        "System Mode", error));
    CHECK_FALSE(ultimate::parseConfigCurrent("", category, "System Mode", error));
}

} // namespace
} // namespace flipsid
