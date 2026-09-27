// Checks that ext::sidplayfp and ext::residfp load and play a tune, using a hand-made
// PSID built in memory so the test needs neither HVSC nor a fixture file on disk.

#include <doctest/doctest.h>
#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

// The tune's 6502 code, loaded at $1000. Init starts a steady tone on voice 1; play does
// nothing, so every frame after init sounds the same.
//
//   1000  4C 04 10   init:  jmp start
//   1003  60         play:  rts
//   1004  A9 0F      start: lda #$0f
//   1006  8D 18 D4          sta $d418   ; volume 15, filter off
//   1009  A9 45             lda #$45
//   100B  8D 00 D4          sta $d400   ; voice 1 frequency, low byte
//   100E  A9 1D             lda #$1d
//   1010  8D 01 D4          sta $d401   ; high byte: $1d45 is 440.03 Hz at the PAL clock
//   1013  A9 00             lda #$00
//   1015  8D 05 D4          sta $d405   ; attack 2 ms, decay 6 ms
//   1018  A9 F0             lda #$f0
//   101A  8D 06 D4          sta $d406   ; sustain 15, release 6 ms
//   101D  A9 21             lda #$21
//   101F  8D 04 D4          sta $d404   ; sawtooth, gate on
//   1022  60                rts
constexpr std::uint8_t sawToneCode[] = {
    0x4C, 0x04, 0x10, 0x60, 0xA9, 0x0F, 0x8D, 0x18, 0xD4, 0xA9, 0x45, 0x8D,
    0x00, 0xD4, 0xA9, 0x1D, 0x8D, 0x01, 0xD4, 0xA9, 0x00, 0x8D, 0x05, 0xD4,
    0xA9, 0xF0, 0x8D, 0x06, 0xD4, 0xA9, 0x21, 0x8D, 0x04, 0xD4, 0x60,
};
constexpr std::uint16_t sawToneLoad = 0x1000;
constexpr std::uint16_t sawToneInit = 0x1000;
constexpr std::uint16_t sawTonePlay = 0x1003;
constexpr double sawToneFrequency = 0x1D45 * 985248.0 / 16777216.0; // PAL CPU clock / 2^24

// MD5 of the whole file (HVSC's hash since #68, the one Songlengths.md5 uses), worked
// out independently with Python's hashlib. Update it whenever the fixture changes.
constexpr std::string_view sawToneMd5 = "e41e07753bbc33a290ff16263dffc3c9";

// A PSID v2 file for the code above. Layout from HVSC's DOCUMENTS/SID_file_format.txt,
// all words big-endian:
//
//   +00 'PSID'        +04 version 2      +06 data offset $7C (the v2 header size)
//   +08 load address, 0: the data's first two bytes hold it, little-endian
//   +0A init address  +0C play address   +0E songs        +10 start song (1-based)
//   +12 speed, 32 bits: bit n clear times song n+1 by the video interrupt (50 Hz on PAL)
//   +16 name, +36 author, +56 released: 32 bytes each, zero-padded
//   +76 flags: bits 2-3 clock (01 = PAL), bits 4-5 SID model (01 = 6581)
//   +78 relocation start page, +79 relocation page count, +7A-7B reserved in v2
std::vector<std::uint8_t> makeSawTonePsid()
{
    constexpr std::size_t headerSize = 0x7C;
    std::vector<std::uint8_t> file(headerSize, 0);

    const auto put16 = [&file](std::size_t offset, unsigned value) {
        file[offset] = static_cast<std::uint8_t>(value >> 8);
        file[offset + 1] = static_cast<std::uint8_t>(value & 0xFF);
    };
    const auto putText = [&file](std::size_t offset, std::string_view text) {
        std::memcpy(file.data() + offset, text.data(), text.size());
    };

    putText(0x00, "PSID");
    put16(0x04, 2);
    put16(0x06, headerSize);
    put16(0x08, 0);
    put16(0x0A, sawToneInit);
    put16(0x0C, sawTonePlay);
    put16(0x0E, 1);
    put16(0x10, 1);
    put16(0x12, 0); // speed, high word
    put16(0x14, 0); // speed, low word
    putText(0x16, "Saw Tone");
    putText(0x36, "flipSID tests");
    putText(0x56, "2026 flipSID");
    put16(0x76, 0x0014); // PAL, 6581

    file.push_back(static_cast<std::uint8_t>(sawToneLoad & 0xFF));
    file.push_back(static_cast<std::uint8_t>(sawToneLoad >> 8));
    file.insert(file.end(), std::begin(sawToneCode), std::end(sawToneCode));
    return file;
}

bool isLowerHexMd5(std::string_view md5)
{
    return md5.size() == SidTune::MD5_LENGTH &&
           std::all_of(md5.begin(), md5.end(), [](char c) {
               return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'a' && c <= 'f');
           });
}

// Runs the engine until it has produced sampleCount mono samples.
std::vector<short> render(sidplayfp& engine, std::size_t sampleCount)
{
    // play()'s argument counts scheduler events, not cycles, although upstream calls it
    // cycles (and caps it at 20000). A running CPU has an event every cycle, so this is
    // about 5000 cycles, and getBufSize() of the same count should hold the output. It
    // isn't a hard bound: while the VIC-II stalls the CPU, one event can span dozens of
    // cycles. Hence the size check before mix().
    constexpr unsigned events = 5000;
    // getBufSize() returns a count of shorts, although its comment says bytes.
    std::vector<short> buffer(static_cast<std::size_t>(engine.getBufSize(events)));
    REQUIRE(!buffer.empty());

    std::vector<short> samples;
    samples.reserve(sampleCount + buffer.size());
    while (samples.size() < sampleCount) {
        const int produced = engine.play(events);
        REQUIRE_MESSAGE(produced >= 0, std::string(engine.error()));
        // Mono, so mix() writes one short per sample: check before it writes.
        REQUIRE(static_cast<std::size_t>(produced) <= buffer.size());
        const unsigned mixed = engine.mix(buffer.data(), static_cast<unsigned>(produced));
        REQUIRE(mixed <= buffer.size());
        samples.insert(samples.end(), buffer.begin(), buffer.begin() + mixed);
    }
    samples.resize(sampleCount);
    return samples;
}

double mean(std::span<const short> samples)
{
    double sum = 0.0;
    for (short s : samples) {
        sum += s;
    }
    return sum / static_cast<double>(samples.size());
}

// About the mean, so a DC offset still settling in the output filter can't pass for
// sound.
double acRms(std::span<const short> samples)
{
    const double dc = mean(samples);
    double sum = 0.0;
    for (short s : samples) {
        sum += (s - dc) * (s - dc);
    }
    return std::sqrt(sum / static_cast<double>(samples.size()));
}

// Times the rising crossings of the mean, with hysteresis. A sawtooth crosses its mean
// once going up and once going down per period (one on the ramp, one at the reset), so
// counting one direction gives one crossing per period whichever polarity the output
// has.
double estimateFrequency(std::span<const short> samples, double sampleRate)
{
    const double dc = mean(samples);
    double peak = 0.0;
    for (short s : samples) {
        peak = std::max(peak, std::abs(s - dc));
    }
    const double threshold = peak / 4.0;

    bool below = false;
    std::optional<std::size_t> first;
    std::size_t last = 0;
    int periods = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double v = samples[i] - dc;
        if (v < -threshold) {
            below = true;
        } else if (below && v > threshold) {
            below = false;
            if (first) {
                ++periods;
            } else {
                first = i;
            }
            last = i;
        }
    }
    if (!first || periods == 0) {
        return 0.0;
    }
    return periods * sampleRate / static_cast<double>(last - *first);
}

TEST_CASE("libsidplayfp reads a hand-made PSID from memory")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    REQUIRE(file.size() == 0x7C + 2 + sizeof(sawToneCode));

    SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
    REQUIRE_MESSAGE(tune.getStatus(), std::string(tune.statusString()));

    const SidTuneInfo* info = tune.getInfo();
    REQUIRE(info != nullptr);
    CHECK(info->songs() == 1);
    CHECK(info->startSong() == 1);
    CHECK(info->loadAddr() == sawToneLoad);
    CHECK(info->initAddr() == sawToneInit);
    CHECK(info->playAddr() == sawTonePlay);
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
