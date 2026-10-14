// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Checks that ext::sidplayfp and ext::residfp load and play a tune, using a hand-made
// PSID built in memory so the test needs neither HVSC nor a fixture file on disk.

#include "fixtures/psid_fixture.h"

#include <doctest/doctest.h>
#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

using test::acRms;
using test::estimateFrequency;
using test::makeSawTonePsid;
using test::render;
using test::sawToneFrequency;

// The saw tone's 6502 code, as tests/fixtures/psid_fixture.h documents it. Spelled out
// here so that a change to the fixture's code generator can't go unnoticed (the MD5 below
// would change too).
constexpr std::uint8_t sawToneCode[] = {
    0x4C, 0x04, 0x10, 0x60, 0xA9, 0x0F, 0x8D, 0x18, 0xD4, 0xA9, 0x45, 0x8D,
    0x00, 0xD4, 0xA9, 0x1D, 0x8D, 0x01, 0xD4, 0xA9, 0x00, 0x8D, 0x05, 0xD4,
    0xA9, 0xF0, 0x8D, 0x06, 0xD4, 0xA9, 0x21, 0x8D, 0x04, 0xD4, 0x60,
};

// MD5 of the whole file (HVSC's hash since #68, the one Songlengths.md5 uses), worked
// out independently with Python's hashlib. Update it whenever the fixture changes.
constexpr std::string_view sawToneMd5 = "e41e07753bbc33a290ff16263dffc3c9";

bool isLowerHexMd5(std::string_view md5)
{
    return md5.size() == SidTune::MD5_LENGTH &&
           std::all_of(md5.begin(), md5.end(), [](char c) {
               return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'a' && c <= 'f');
           });
}

TEST_CASE("libsidplayfp reads a hand-made PSID from memory")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    REQUIRE(file.size() == 0x7C + 2 + sizeof(sawToneCode));
    const auto code = file.end() - sizeof(sawToneCode);
    CHECK(std::equal(std::begin(sawToneCode), std::end(sawToneCode), code));

    SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
    REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));

    const SidTuneInfo* info = tune.getInfo();
    REQUIRE(info != nullptr);
    CHECK(info->songs() == 1);
    CHECK(info->startSong() == 1);
    CHECK(info->loadAddr() == test::fixtureLoad);
    CHECK(info->initAddr() == test::fixtureInit);
    CHECK(info->playAddr() == test::fixturePlay);
    CHECK(info->c64dataLen() == sizeof(sawToneCode));
    CHECK(info->sidChips() == 1);
    CHECK(info->sidModel(0) == SidTuneInfo::SIDMODEL_6581);
    CHECK(info->clockSpeed() == SidTuneInfo::CLOCK_PAL);
    CHECK(info->compatibility() == SidTuneInfo::COMPATIBILITY_C64);
    REQUIRE(info->numberOfInfoStrings() == 3);
    CHECK(std::string(info->infoString(0)) == "Saw Tone");
    CHECK(std::string(info->infoString(1)) == "flipSID tests");
    CHECK(std::string(info->infoString(2)) == "2026 flipSID");

    char md5[SidTune::MD5_LENGTH + 1] = {};
    REQUIRE(tune.createMD5New(md5) != nullptr);
    CHECK(isLowerHexMd5(md5));
    CHECK(std::string_view(md5) == sawToneMd5);
}

TEST_CASE("reSIDfp plays the hand-made PSID as a 440 Hz tone")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
    REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));
    tune.selectSong(0);

    constexpr unsigned sampleRate = 48000;
    ReSIDfpBuilder builder("flipSID tests");
    SidConfig config;
    config.frequency = sampleRate;
    config.sidEmulation = &builder;
    config.defaultC64Model = SidConfig::PAL;
    config.defaultSidModel = SidConfig::MOS6581;
    // The default is a random delay; a fixed one keeps the render the same every run.
    config.powerOnDelay = 0;

    sidplayfp engine;
    REQUIRE_MESSAGE(engine.config(config), std::string(engine.error()));
    REQUIRE_MESSAGE(engine.load(&tune), std::string(engine.error()));
    CHECK(engine.installedSIDs() == 1);
    // load() recreates the chips, and the mixer holds on to their buffers.
    engine.initMixer(false);

    const std::vector<short> samples = render(engine, sampleRate / 2);

    // Skip the first 0.1 s, where the tone starts.
    const auto steady = std::span<const short>(samples).subspan(sampleRate / 10);
    const double rms = acRms(steady);
    MESSAGE("steady-state RMS " << rms);
    CHECK(rms > 1000.0); // about -30 dBFS; silence is 0
    // The output's DC offset is still decaying in this window, which moves the crossings
    // and reads about 0.1% low (6581) or high (8580). Measured over 1-5 s, the pitch is
    // within 0.02% of the register value (M2, reSIDfp 1.2.2).
    CHECK(estimateFrequency(steady, sampleRate) ==
          doctest::Approx(sawToneFrequency).epsilon(0.01));
}

} // namespace
} // namespace flipsid
