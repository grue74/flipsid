// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Hand-made PSID tunes built in memory, and helpers to render and measure them, so the
// engine tests need neither HVSC nor fixture files on disk.

#pragma once

#include <doctest/doctest.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::test {

// A write the tune's init routine makes, as lda #value / sta address.
struct PokeWrite {
    std::uint16_t address;
    std::uint8_t value;
};

// The saw tone: a steady tone on voice 1, and a play routine that does nothing, so every
// frame after init sounds the same. Its code, loaded at $1000:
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
inline constexpr PokeWrite sawToneInit[] = {
    {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
};

// The same tone through the low-pass filter, cutoff register $080 (a few hundred Hz on
// either chip), full resonance.
inline constexpr PokeWrite filteredSawToneInit[] = {
    {0xD418, 0x1F}, {0xD417, 0xF1}, {0xD415, 0x00}, {0xD416, 0x10}, {0xD400, 0x45},
    {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
};

// The same tone as the combined sawtooth + triangle waveform, whose level tells the chip
// models apart: the 6581's combined waveforms are much quieter than the 8580's.
inline constexpr PokeWrite combinedWaveInit[] = {
    {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x31},
};

// The saw tone on voice 3, which the 3OFF bit ($D418 bit 7) keeps out of the output, as
// tunes do when voice 3 is a modulation or random source: silent on a real SID.
inline constexpr PokeWrite voice3OffInit[] = {
    {0xD418, 0x8F}, {0xD40E, 0x45}, {0xD40F, 0x1D}, {0xD413, 0x00}, {0xD414, 0xF0}, {0xD412, 0x21},
};

// A volume-register "digi": the play routine flips the volume between 0 and 15 every
// frame, a 25 Hz square wave on PAL. A 6581 plays it; an 8580 barely, unless digi boost
// puts a DC level on EXT IN.
//
//   1003  A5 FB      play:  lda $fb
//   1005  49 0F             eor #$0f
//   1007  85 FB             sta $fb
//   1009  8D 18 D4          sta $d418
//   100C  60                rts
inline constexpr PokeWrite volumeDigiInit[] = {{0x00FB, 0x00}, {0xD418, 0x00}};
inline constexpr std::uint8_t volumeDigiPlay[] = {
    0xA5, 0xFB, 0x49, 0x0F, 0x85, 0xFB, 0x8D, 0x18, 0xD4, 0x60,
};

// An emulation failure, as a broken tune has: the play routine counts down from 25 in
// $FC and then runs a JAM opcode ($02), which stops the CPU half a second in (PAL).
//
//   1003  C6 FC      play:  dec $fc
//   1005  D0 01             bne done
//   1007  02                jam
//   1008  60         done:  rts
inline constexpr std::uint32_t jamAfterCalls = 25;
inline constexpr PokeWrite jamInit[] = {
    {0x00FC, jamAfterCalls}, {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D},
    {0xD405, 0x00},          {0xD406, 0xF0}, {0xD404, 0x21},
};
inline constexpr std::uint8_t jamPlay[] = {0xC6, 0xFC, 0xD0, 0x01, 0x02, 0x60};

// Jams on an 8580 only. Voice 3 runs the combined pulse + sawtooth + triangle waveform,
// which reads back from OSC3 ($D41B) as values of $80 and up for the top eighth of the
// oscillator's cycle on reSID's 8580, and never above $7F on its 6581. The play routine
// jams on the first such read.
//
//   1003  AD 1B D4   play:  lda $d41b
//   1006  30 01             bmi jam
//   1008  60                rts
//   1009  02         jam:   jam
inline constexpr PokeWrite osc3Init[] = {
    {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0},
    {0xD404, 0x21}, {0xD40E, 0x45}, {0xD40F, 0x1D}, {0xD410, 0x00}, {0xD411, 0x00},
    {0xD412, 0x70},
};
inline constexpr std::uint8_t jamOn8580Play[] = {0xAD, 0x1B, 0xD4, 0x30, 0x01, 0x60, 0x02};

inline constexpr std::uint8_t returnOnly[] = {0x60};

inline constexpr std::uint16_t fixtureLoad = 0x1000;
inline constexpr std::uint16_t fixtureInit = 0x1000;
inline constexpr std::uint16_t fixturePlay = 0x1003;
inline constexpr double sawToneFrequency = 0x1D45 * 985248.0 / 16777216.0; // PAL CPU clock / 2^24

// PSID header flags (+76): bits 2-3 clock, bits 4-5 SID model, bits 6-7 the second SID's.
inline constexpr std::uint16_t palMos6581 = 0x0014;
inline constexpr std::uint16_t palMos8580 = 0x0024;

struct PsidOptions {
    // Runs first in init, with the song number - 1 in A (PSID's convention).
    std::span<const std::uint8_t> initCode = {};
    std::span<const PokeWrite> init = sawToneInit;
    std::span<const std::uint8_t> play = returnOnly;
    std::uint16_t songs = 1;
    std::uint16_t startSong = 1;
    std::uint16_t flags = palMos6581;
    // Middle byte of the second SID's address ($42 is $D420), 0 for none. Makes a PSID v3.
    std::uint8_t secondSid = 0;
    std::string_view name = "Saw Tone";
    std::string_view author = "flipSID tests";
};

// A PSID file for the options. Layout from HVSC's DOCUMENTS/SID_file_format.txt, all
// words big-endian:
//
//   +00 'PSID'        +04 version (2, or 3 with a second SID)   +06 data offset $7C
//   +08 load address, 0: the data's first two bytes hold it, little-endian
//   +0A init address  +0C play address   +0E songs        +10 start song (1-based)
//   +12 speed, 32 bits: bit n clear times song n+1 by the video interrupt (50 Hz on PAL)
//   +16 name, +36 author, +56 released: 32 bytes each, zero-padded
//   +76 flags  +78 relocation start page, +79 relocation page count
//   +7A second SID address (v3), +7B third SID address (v4)
inline std::vector<std::uint8_t> makePsid(const PsidOptions& options = {})
{
    constexpr std::size_t headerSize = 0x7C;
    std::vector<std::uint8_t> file(headerSize, 0);

    const auto put16 = [&file](std::size_t offset, unsigned value) {
        file[offset] = static_cast<std::uint8_t>(value >> 8);
        file[offset + 1] = static_cast<std::uint8_t>(value & 0xFF);
    };
    const auto putText = [&file](std::size_t offset, std::string_view text) {
        std::memcpy(file.data() + offset, text.data(), std::min<std::size_t>(text.size(), 32));
    };

    putText(0x00, "PSID");
    put16(0x04, options.secondSid != 0 ? 3 : 2);
    put16(0x06, headerSize);
    put16(0x08, 0);
    put16(0x0A, fixtureInit);
    put16(0x0C, fixturePlay);
    put16(0x0E, options.songs);
    put16(0x10, options.startSong);
    put16(0x12, 0); // speed, high word
    put16(0x14, 0); // speed, low word
    putText(0x16, options.name);
    putText(0x36, options.author);
    putText(0x56, "2026 flipSID");
    put16(0x76, options.flags);
    file[0x7A] = options.secondSid;

    // init: jmp start; play: the play code; start: the init code, the writes, then rts.
    const unsigned start = fixturePlay + static_cast<unsigned>(options.play.size());
    std::vector<std::uint8_t> code = {0x4C, static_cast<std::uint8_t>(start & 0xFF),
                                      static_cast<std::uint8_t>(start >> 8)};
    code.insert(code.end(), options.play.begin(), options.play.end());
    code.insert(code.end(), options.initCode.begin(), options.initCode.end());
    for (const PokeWrite& write : options.init) {
        const auto low = static_cast<std::uint8_t>(write.address & 0xFF);
        const auto high = static_cast<std::uint8_t>(write.address >> 8);
        code.insert(code.end(), {0xA9, write.value, 0x8D, low, high});
    }
    code.push_back(0x60);

    file.push_back(static_cast<std::uint8_t>(fixtureLoad & 0xFF));
    file.push_back(static_cast<std::uint8_t>(fixtureLoad >> 8));
    file.insert(file.end(), code.begin(), code.end());
    return file;
}

// The smallest Compute!'s Sidplayer (MUS) tune: a load address, three voice lengths of 2
// and each voice's data a HALT command (01 4F). libsidplayfp detects MUS by content and
// then looks for the companion .str next to it.
inline constexpr std::uint8_t musTuneData[] = {
    0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x01, 0x4F, 0x01, 0x4F, 0x01, 0x4F,
};

inline std::vector<std::uint8_t> makeSawTonePsid()
{
    return makePsid();
}

// Three subtunes of a sawtooth sweep. Init sets the frequency's high byte from the subtune
// (8, 16, 24: about 120, 240 and 360 Hz) and the play routine steps the low byte every
// frame, so the pitch rises a little each 20 ms and repeats only every 5.12 s.
//
//   play:  inc $fb        E6 FB
//          lda $fb        A5 FB
//          sta $d400      8D 00 D4
//          rts            60
//   init:  asl a; asl a; asl a; clc; adc #$08; sta $d401     (A = subtune - 1)
//          lda #$00; sta $fb
//          then volume 15, ADSR, sawtooth + gate as in the saw tone
inline constexpr std::uint8_t sweepPlay[] = {0xE6, 0xFB, 0xA5, 0xFB, 0x8D, 0x00, 0xD4, 0x60};
inline constexpr std::uint8_t sweepInitCode[] = {
    0x0A, 0x0A, 0x0A, 0x18, 0x69, 0x08, 0x8D, 0x01, 0xD4, 0xA9, 0x00, 0x85, 0xFB,
};
inline constexpr PokeWrite sweepInit[] = {
    {0xD418, 0x0F}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
};

inline std::vector<std::uint8_t> makeSweepPsid(std::uint16_t songs = 3, std::uint16_t startSong = 1)
{
    PsidOptions options;
    options.initCode = sweepInitCode;
    options.init = sweepInit;
    options.play = sweepPlay;
    options.songs = songs;
    options.startSong = startSong;
    options.name = "Sweep";
    return makePsid(options);
}

// Base frequency of a subtune of the sweep (PAL), before the sweep adds to it.
inline double sweepBaseFrequency(std::uint32_t subtune)
{
    return (8.0 + 8.0 * (subtune - 1)) * 256.0 * 985248.0 / 16777216.0;
}

// Runs the engine until it has produced frameCount frames (samples per channel);
// channels must match initMixer().
inline std::vector<short> render(sidplayfp& engine, std::size_t frameCount, unsigned channels = 1)
{
    // play()'s argument counts scheduler events, not cycles, although upstream calls it
    // cycles (and caps it at 20000). A running CPU has an event every cycle, so this is
    // about 5000 cycles, and getBufSize() of the same count should hold the output. It
    // isn't a hard bound: while the VIC-II stalls the CPU, one event can span dozens of
    // cycles. Hence the size check before mix().
    constexpr unsigned events = 5000;
    // getBufSize() returns a count of shorts for all channels, although its comment says
    // bytes.
    std::vector<short> buffer(static_cast<std::size_t>(engine.getBufSize(events)));
    REQUIRE(!buffer.empty());

    const std::size_t sampleCount = frameCount * channels;
    std::vector<short> samples;
    samples.reserve(sampleCount + buffer.size());
    while (samples.size() < sampleCount) {
        const int produced = engine.play(events);
        REQUIRE_MESSAGE(produced >= 0, std::string(engine.error()));
        // mix() writes one short per channel per frame: check before it writes.
        REQUIRE(static_cast<std::size_t>(produced) * channels <= buffer.size());
        const unsigned mixed = engine.mix(buffer.data(), static_cast<unsigned>(produced));
        REQUIRE(mixed <= buffer.size());
        samples.insert(samples.end(), buffer.begin(), buffer.begin() + mixed);
    }
    samples.resize(sampleCount);
    return samples;
}

inline double mean(std::span<const short> samples)
{
    double sum = 0.0;
    for (short s : samples) {
        sum += s;
    }
    return sum / static_cast<double>(samples.size());
}

// About the mean, so a DC offset still settling in the output filter can't pass for
// sound.
inline double acRms(std::span<const short> samples)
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
inline double estimateFrequency(std::span<const short> samples, double sampleRate)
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

} // namespace flipsid::test
