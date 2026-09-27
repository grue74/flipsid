// SPDX-License-Identifier: GPL-2.0-or-later
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 2.16.1's
// src/builders/resid-builder/resid-emu.cpp:
//
// Copyright 2011-2019 Leandro Nini <drfiemost@users.sourceforge.net>
// Copyright 2007-2010 Antti Lankila
// Copyright 2001 Simon White
//
// The sampling loops in ReSIDEmu::Sid follow reSID's sid.cc:
//
// Copyright (C) 2010  Dag Lem <resid@nimrod.no>
//
// This program is free software; you can redistribute it and/or modify it under the terms
// of the GNU General Public License as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY
// WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
// PARTICULAR PURPOSE. See the GNU General Public License for more details.

#include "resid_emu.h"

#include <flipsid/engines/tpdf_dither.h>

#include <EventScheduler.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

// Last: reSID's siddefs.h defines likely() and unlikely() as macros.
#include <resid/sid.h>

namespace flipsid {

namespace {

// reSID's own clip() is local to sid.cc.
inline short clip16(int value)
{
    return static_cast<short>(value > 32767 ? 32767 : value < -32768 ? -32768 : value);
}

// reSID builds shared tables (waveforms, DACs, filter model) in the first constructor of
// each class, guarded by plain static flags. Building them once under a magic static
// means chips created later on other threads (the player's worker, a loudness scan) only
// ever read them.
void initReSidTables()
{
    static const bool ready = [] {
        const reSID::SID warmUp;
        return true;
    }();
    (void)ready;
}

} // namespace

// reSID::SID with our own output stage. The loops below are reSID's clock_fast,
// clock_interpolate, clock_resample and clock_resample_fastmem, clocking the chip exactly
// as they do, but producing the output samples differently:
// - reSID truncates twice on the way to 16 bits (dropping the interpolation's fraction
//   bits, then in amplify()); these keep the fraction bits and round once, with
//   optional dither.
// - clock_resample interpolates between two FIR tables as
//   unsigned(rmd) * unsigned(v2 - v1) >> 16, which wraps around when v2 < v1 or the
//   product passes 32 bits. On a plain 440 Hz sawtooth that's 39% of the samples, with
//   errors up to 33 LSB (6581) and 50 LSB (8580), about 63 dB below the signal
//   (measured 2026-09). These do it in 64 bits.
class ReSIDEmu::Sid final : public reSID::SID
{
public:
    explicit Sid(std::uint32_t ditherSeed) : m_dither(ditherSeed) {}

    // reSID's Filter constructor calls set_w0() before reset() has set fc, so it indexes
    // its cutoff table with whatever was in the memory: out of bounds on recycled heap
    // memory, which crashed under AddressSanitizer (it fills new blocks with garbage) and
    // could in the player, which creates and destroys chips all the time. Zeroed memory
    // makes fc 0 there, as reset() then sets it anyway.
    static void* operator new(std::size_t size)
    {
        void* memory = ::operator new(size);
        std::memset(memory, 0, size);
        return memory;
    }
    static void operator delete(void* memory) noexcept { ::operator delete(memory); }

    void setDither(bool enable) { m_ditherEnabled = enable; }

    // Like reSID::SID::clock(delta_t, buf, n): clocks up to delta_t cycles, writing at
    // most n samples, and leaves the cycles it didn't run in delta_t.
    int clockSamples(reSID::cycle_count& delta_t, short* buf, int n)
    {
        switch (sampling) {
        case reSID::SAMPLE_INTERPOLATE:
            return clockInterpolate(delta_t, buf, n);
        case reSID::SAMPLE_RESAMPLE:
            return clockResample(delta_t, buf, n);
        case reSID::SAMPLE_RESAMPLE_FASTMEM:
            return clockResampleFastmem(delta_t, buf, n);
        case reSID::SAMPLE_FAST:
            break;
        }
        return clockFast(delta_t, buf, n);
    }

private:
    static_assert(FIXP_SHIFT == TpdfDither::fractionBits);
    static_assert(FIR_SHIFT + 1 == TpdfDither::fractionBits);

    // Unity gain: value has fractionBits - 1 fraction bits, and the doubling makes that
    // fractionBits. VICE's reSID amplifies by scaleFactor / 2 instead (x1.5 on the 6581,
    // x2.5 on the 8580, VICE r45158), a gain chosen to go with filter8580new.cc, which
    // VICE and libsidplayfp 2.16 build. With Dag Lem's filter.cc, which we build
    // (lib/cmake/resid), that made reSID 3.5 dB (6581) and 8 dB (8580) louder than
    // reSIDfp and hard-clipped loud 8580 tunes. At unity it's the level reSID 1.0 itself
    // (and JSIDPlay2's port of it) has: within 0.7 LU of reSIDfp on eight HVSC tunes
    // (6581, 8580 and 2SID; EBU R128 over 30 s, measured 2026-09), none clipping.
    short amplify(std::int64_t value)
    {
        const std::int64_t scaled = value * 2;
        return m_ditherEnabled ? m_dither.quantise(scaled) : TpdfDither::roundTo16(scaled);
    }

    int clockFast(reSID::cycle_count& delta_t, short* buf, int n)
    {
        int s = 0;
        for (; s < n; s++) {
            const reSID::cycle_count nextSampleOffset =
                sample_offset + cycles_per_sample + (1 << (FIXP_SHIFT - 1));
            reSID::cycle_count cycles = nextSampleOffset >> FIXP_SHIFT;
            if (cycles > delta_t) {
                cycles = delta_t;
            }

            clock(cycles);

            if ((delta_t -= cycles) == 0) {
                sample_offset -= cycles << FIXP_SHIFT;
                break;
            }
            sample_offset = (nextSampleOffset & FIXP_MASK) - (1 << (FIXP_SHIFT - 1));
            buf[s] = amplify(std::int64_t{output()} << (TpdfDither::fractionBits - 1));
        }
        return s;
    }

    int clockInterpolate(reSID::cycle_count& delta_t, short* buf, int n)
    {
        int s = 0;
        for (; s < n; s++) {
            const reSID::cycle_count nextSampleOffset = sample_offset + cycles_per_sample;
            reSID::cycle_count cycles = nextSampleOffset >> FIXP_SHIFT;
            if (cycles > delta_t) {
                cycles = delta_t;
            }

            for (int i = cycles; i > 0; i--) {
                clock();
                if (i <= 2) [[unlikely]] {
                    sample_prev = sample_now;
                    sample_now = clip16(output());
                }
            }

            if ((delta_t -= cycles) == 0) {
                sample_offset -= cycles << FIXP_SHIFT;
                break;
            }
            sample_offset = nextSampleOffset & FIXP_MASK;

            // FIXP_SHIFT fraction bits; reSID shifts them out here.
            const std::int64_t interpolated =
                (std::int64_t{sample_prev} << FIXP_SHIFT) +
                std::int64_t{sample_offset} * (sample_now - sample_prev);
            buf[s] = amplify(interpolated >> 1);
        }
        return s;
    }

    // Clocks the chip and feeds the resampler's ring buffer.
    void clockIntoRing(reSID::cycle_count cycles)
    {
        for (int i = 0; i < cycles; i++) {
            clock();
            sample[sample_index] = sample[sample_index + RINGSIZE] = clip16(output());
            ++sample_index &= RINGMASK;
        }
    }

    static int convolve(const short* samples, const short* coefficients, int length)
    {
        int sum = 0;
        for (int j = 0; j < length; j++) {
            sum += samples[j] * coefficients[j];
        }
        return sum;
    }

    int clockResample(reSID::cycle_count& delta_t, short* buf, int n)
    {
        int s = 0;
        for (; s < n; s++) {
            const reSID::cycle_count nextSampleOffset = sample_offset + cycles_per_sample;
            reSID::cycle_count cycles = nextSampleOffset >> FIXP_SHIFT;
            if (cycles > delta_t) {
                cycles = delta_t;
            }

            clockIntoRing(cycles);

            if ((delta_t -= cycles) == 0) {
                sample_offset -= cycles << FIXP_SHIFT;
                break;
            }
            sample_offset = nextSampleOffset & FIXP_MASK;

            int firOffset = sample_offset * fir_RES >> FIXP_SHIFT;
            const int firOffsetRmd = sample_offset * fir_RES & FIXP_MASK;
            const short* sampleStart = sample + sample_index - fir_N - 1 + RINGSIZE;
            const int v1 = convolve(sampleStart, fir + firOffset * fir_N, fir_N);

            // The next FIR table, wrapping around to the first one with the next sample.
            if (++firOffset == fir_RES) [[unlikely]] {
                firOffset = 0;
                ++sampleStart;
            }
            const int v2 = convolve(sampleStart, fir + firOffset * fir_N, fir_N);

            // Linear interpolation between the two tables, in 64 bits (see above).
            const std::int64_t v =
                v1 + ((std::int64_t{firOffsetRmd} * (v2 - v1)) >> FIXP_SHIFT);

            // FIR_SHIFT fraction bits, which reSID shifts out here.
            buf[s] = amplify(v);
        }
        return s;
    }

    int clockResampleFastmem(reSID::cycle_count& delta_t, short* buf, int n)
    {
        int s = 0;
        for (; s < n; s++) {
            const reSID::cycle_count nextSampleOffset = sample_offset + cycles_per_sample;
            reSID::cycle_count cycles = nextSampleOffset >> FIXP_SHIFT;
            if (cycles > delta_t) {
                cycles = delta_t;
            }

            clockIntoRing(cycles);

            if ((delta_t -= cycles) == 0) {
                sample_offset -= cycles << FIXP_SHIFT;
                break;
            }
            sample_offset = nextSampleOffset & FIXP_MASK;

            const int firOffset = sample_offset * fir_RES >> FIXP_SHIFT;
            const short* sampleStart = sample + sample_index - fir_N + RINGSIZE;
            buf[s] = amplify(convolve(sampleStart, fir + firOffset * fir_N, fir_N));
        }
        return s;
    }

    TpdfDither m_dither;
    bool m_ditherEnabled = false;
};

const char* ReSIDEmu::credits()
{
    static const std::string text =
        std::string("reSID engine (libsidplayfp 2.16 builder, ported by flipSID):\n"
                    "\t(C) 1999-2002 Simon White\n"
                    "MOS6581 (SID) Emulation (reSID V") +
        resid_version_string + "):\n\t(C) 1999-2010 Dag Lem\n";
    return text.c_str();
}

ReSIDEmu::ReSIDEmu(sidbuilder* builder, std::uint32_t seed) : sidemu(builder)
{
    initReSidTables();
    // filter8580new.h's Filter constructor fills the chip's input-noise table from
    // reSID::rand(), which is ours (lib/cmake/resid/resid_rand.h): seeded here, it's the
    // same table every time this chip is built, whatever else ran before. A different
    // sequence from the dither's.
    reSID::seed_rand(seed ^ 0x6A09E667u);
    m_sid = std::make_unique<Sid>(seed);
    reset(0);
}

ReSIDEmu::~ReSIDEmu() = default;

void ReSIDEmu::reset(std::uint8_t volume)
{
    m_accessClk = 0;
    m_sid->reset();
    m_sid->write(0x18, volume);
}

std::uint8_t ReSIDEmu::read(uint_least8_t addr)
{
    clock();
    return static_cast<std::uint8_t>(m_sid->read(addr));
}

void ReSIDEmu::write(uint_least8_t addr, std::uint8_t data)
{
    clock();
    m_sid->write(addr, data);
}

void ReSIDEmu::clock()
{
    // The gap since the last access is at most one play() call, far inside an int.
    const libsidplayfp::event_clock_t now = eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1);
    auto cycles = static_cast<reSID::cycle_count>(now - m_accessClk);
    m_accessClk += cycles;
    m_bufferpos +=
        m_sid->clockSamples(cycles, m_buffer + m_bufferpos, m_bufferSize - m_bufferpos);
    // With the buffer full, reSID leaves the rest in cycles for the next call.
    m_accessClk -= cycles;
}

void ReSIDEmu::enableFilter(bool enable)
{
    m_sid->enable_filter(enable);
}

void ReSIDEmu::bias6581(double millivolts)
{
    m_bias6581 = millivolts;
    applyBias();
}

void ReSIDEmu::dither(bool enable)
{
    m_sid->setDither(enable);
}

void ReSIDEmu::applyBias()
{
    // reSID takes volts and scales them by the current model's op-amp range, so this has
    // to follow set_chip_model(). The 8580's linear filter ignores the bias.
    m_sid->adjust_filter_bias(m_is6581 ? m_bias6581 / 1000.0 : 0.0);
}

void ReSIDEmu::sampling(float systemClock, float frequency, SidConfig::sampling_method_t method)
{
    reSID::sampling_method sampleMethod;
    switch (method) {
    case SidConfig::INTERPOLATE:
        sampleMethod = m_fastSampling ? reSID::SAMPLE_FAST : reSID::SAMPLE_INTERPOLATE;
        break;
    case SidConfig::RESAMPLE_INTERPOLATE:
        sampleMethod = m_fastSampling ? reSID::SAMPLE_RESAMPLE_FASTMEM : reSID::SAMPLE_RESAMPLE;
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_SAMPLING;
        return;
    }

    if (!m_sid->set_sampling_parameters(systemClock, sampleMethod, frequency)) {
        m_status = false;
        m_error = ERR_UNSUPPORTED_FREQ;
        return;
    }

    // Upstream allocates 20 ms, the most play() runs between the chip clocks that empty
    // the buffer (20000 events). But while the VIC-II stalls the CPU an event can span
    // several cycles, so leave room: a full buffer would hold back the emulation, and
    // with it the timing of register writes.
    m_bufferSize = static_cast<int>(std::ceil(frequency / 1000.f * 50.f));
    m_bufferStorage = std::make_unique<short[]>(static_cast<std::size_t>(m_bufferSize));
    m_buffer = m_bufferStorage.get();
    m_bufferpos = 0;
    m_status = true;
}

void ReSIDEmu::model(SidConfig::sid_model_t model, bool digiBoost)
{
    reSID::chip_model chipModel;
    short input = 0;
    m_voiceMask &= 0x07;
    switch (model) {
    case SidConfig::MOS6581:
        chipModel = reSID::MOS6581;
        break;
    case SidConfig::MOS8580:
        chipModel = reSID::MOS8580;
        if (digiBoost) {
            // Connect EXT IN and put a DC level on it, so writes to the volume register
            // move the output as they do on a 6581.
            m_voiceMask |= 0x08;
            input = -32768;
        }
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_CHIP;
        return;
    }

    m_is6581 = chipModel == reSID::MOS6581;
    m_sid->set_chip_model(chipModel);
    m_sid->set_voice_mask(m_voiceMask);
    m_sid->input(input);
    applyBias();
    m_status = true;
}

} // namespace flipsid
