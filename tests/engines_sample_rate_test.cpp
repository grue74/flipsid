// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Every engine's resampler turns C64 cycles into output samples at exactly the asked
// rate (#440). libresidfp 1.2.2 kept the cycles per sample as a truncated 10-bit
// fraction, twice over for Resample, and so made 218 fewer samples per million at 48 kHz
// (478 at 96 kHz): the tune played flat and slow by that ratio. lib/cmake/libresidfp
// patches it to a rounded 30-bit fraction. These tests clock each bare chip for a minute
// of C64 time and count the samples: the patched reSIDfp must come out like reSID and
// resid-fp 2011, which were exact all along.

#include <doctest/doctest.h>

#include <SID.h>
#include <resid/sid.h>
#include <residfp2011/sid.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace flipsid {
namespace {

constexpr double palClock = 985248.0;
constexpr double ntscClock = 1022727.0;

// Ten seconds of C64 time: a debug build emulates at about real time, and the bug
// shows as about 100 samples short of the ten seconds at 48 kHz (218 ppm), where the
// resampler's own start-up holds back a handful.
constexpr double seconds = 10.0;

// Clocks in chunks of a frame or so (as a player does, so a ratio error can't hide in
// one long call) and returns the samples made.
template <typename Clock>
long samplesMade(double clock, Clock&& clockChunk)
{
    const auto cycles = static_cast<long>(clock * seconds);
    constexpr unsigned chunk = 19656; // one PAL frame
    long samples = 0;
    for (long done = 0; done < cycles;) {
        const auto n = static_cast<unsigned>(std::min<long>(chunk, cycles - done));
        samples += clockChunk(n);
        done += n;
    }
    return samples;
}

// How many samples short of (negative) or beyond the asked rate's count.
long samplesOff(long samples, double rate)
{
    return samples - static_cast<long>(rate * seconds);
}

// A resampler may hold back its filter's delay, a handful of samples, and may round the
// last one either way; the bug is 10 to 100 times that.
constexpr long startUp = 8;

void checkRate(long samples, double rate)
{
    const long off = samplesOff(samples, rate);
    CAPTURE(samples);
    CHECK(off <= 1);
    CHECK(off >= -startUp);
}

long residfpSamples(double clock, double rate, reSIDfp::SamplingMethod method)
{
    reSIDfp::SID sid;
    sid.setChipModel(reSIDfp::MOS6581);
    sid.setSamplingParameters(clock, method, rate);
    std::vector<int16_t> buffer(static_cast<std::size_t>(rate)); // a second: plenty for a frame
    return samplesMade(clock, [&](unsigned cycles) { return sid.clock(cycles, buffer.data()); });
}

long residSamples(double clock, double rate, reSID::sampling_method method)
{
    reSID::SID sid;
    REQUIRE(sid.set_sampling_parameters(clock, method, rate));
    std::vector<short> buffer(static_cast<std::size_t>(rate));
    return samplesMade(clock, [&](unsigned cycles) {
        reSID::cycle_count delta = static_cast<reSID::cycle_count>(cycles);
        return sid.clock(delta, buffer.data(), static_cast<int>(buffer.size()));
    });
}

long lankilaSamples(double clock, double rate, residfp2011::sampling_method method)
{
    residfp2011::SIDFP sid;
    REQUIRE(sid.set_sampling_parameters(static_cast<float>(clock), method, static_cast<float>(rate)));
    std::vector<short> buffer(static_cast<std::size_t>(rate));
    return samplesMade(clock, [&](unsigned cycles) {
        residfp2011::cycle_count delta = static_cast<residfp2011::cycle_count>(cycles);
        return sid.clock(delta, buffer.data(), static_cast<int>(buffer.size()));
    });
}

const double rates[] = {44100.0, 48000.0, 88200.0, 96000.0, 192000.0};

} // namespace

TEST_CASE("reSIDfp makes samples at the asked rate with Resample (#440)")
{
    for (const double clock : {palClock, ntscClock}) {
        for (const double rate : rates) {
            CAPTURE(clock);
            CAPTURE(rate);
            const long samples = residfpSamples(clock, rate, reSIDfp::RESAMPLE);
            // Unpatched: -204 ppm at 44.1 kHz, -218 at 48, -478 at 96: 90 to 460 samples
            // short of the ten seconds.
            checkRate(samples, rate);
        }
    }
}

TEST_CASE("reSIDfp makes samples at the asked rate with Interpolate (#440)")
{
    for (const double clock : {palClock, ntscClock}) {
        for (const double rate : rates) {
            CAPTURE(clock);
            CAPTURE(rate);
            const long samples = residfpSamples(clock, rate, reSIDfp::DECIMATE);
            // Unpatched: -30 ppm at 48 kHz (14 samples short of the ten seconds).
            checkRate(samples, rate);
        }
    }
}

TEST_CASE("reSID makes samples at the asked rate (a 16-bit fraction, rounded)")
{
    for (const double clock : {palClock, ntscClock}) {
        for (const double rate : rates) {
            CAPTURE(clock);
            CAPTURE(rate);
            checkRate(residSamples(clock, rate, reSID::SAMPLE_RESAMPLE), rate);
            checkRate(residSamples(clock, rate, reSID::SAMPLE_INTERPOLATE), rate);
        }
    }
}

TEST_CASE("resid-fp 2011 makes samples at the asked rate (a float ratio)")
{
    for (const double clock : {palClock, ntscClock}) {
        for (const double rate : rates) {
            CAPTURE(clock);
            CAPTURE(rate);
            checkRate(lankilaSamples(clock, rate, residfp2011::SAMPLE_RESAMPLE_INTERPOLATE), rate);
            checkRate(lankilaSamples(clock, rate, residfp2011::SAMPLE_INTERPOLATE), rate);
        }
    }
}

// The resampler's phase must stay the same whether the chip is clocked in one piece or
// in many: a player clocks between register writes, and a ratio kept per call would
// drift with the write pattern.
TEST_CASE("reSIDfp makes the same samples however the cycles are split (#440)")
{
    for (const double rate : {48000.0, 96000.0}) {
        CAPTURE(rate);
        reSIDfp::SID one;
        one.setChipModel(reSIDfp::CSG8580);
        one.setSamplingParameters(palClock, reSIDfp::RESAMPLE, rate);
        reSIDfp::SID many;
        many.setChipModel(reSIDfp::CSG8580);
        many.setSamplingParameters(palClock, reSIDfp::RESAMPLE, rate);
        // A tone, so the samples compared aren't all zero.
        for (auto* sid : {&one, &many}) {
            sid->write(0x18, 0x0f);
            sid->write(0x01, 0x20);
            sid->write(0x05, 0x00);
            sid->write(0x06, 0xf0);
            sid->write(0x04, 0x11);
        }
        std::vector<int16_t> a(static_cast<std::size_t>(rate) + 1024), b(a.size());
        constexpr unsigned total = 985248; // a second
        long fromOne = 0, fromMany = 0;
        for (unsigned done = 0; done < total; done += 19656) {
            const unsigned n = std::min(19656u, total - done);
            fromOne += one.clock(n, a.data() + fromOne);
            // Odd pieces, as writes in a tune fall.
            for (unsigned left = n, piece = 7; left != 0; piece = piece * 3 % 61 + 1) {
                const unsigned m = std::min(piece, left);
                fromMany += many.clock(m, b.data() + fromMany);
                left -= m;
            }
        }
        // The counts, not the values: libresidfp dithers every sample from one shared noise
        // sequence, so two chips never match bit for bit (engines_dither_test.cpp).
        CHECK(fromOne == fromMany);
        CHECK(std::abs(fromOne - static_cast<long>(rate)) <= startUp);
    }
}

} // namespace flipsid
