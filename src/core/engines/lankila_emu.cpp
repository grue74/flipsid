// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 0.1.1's
// builders/residfp-builder/residfp.cpp:
//
// Copyright 2007-2010 Antti Lankila
// Copyright 2001 Simon White
//
// This program is free software; you can redistribute it and/or modify it under the terms
// of the GNU General Public License as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY
// WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
// PARTICULAR PURPOSE. See the GNU General Public License for more details.

#include "lankila_emu.h"

#include <EventScheduler.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

// Last: resid-fp's siddefs-fp.h defines RESID_INLINE, M_PI and friends as macros.
#include <residfp2011/sid.h>

namespace flipsid {

namespace {

// An 8580's voice nonlinearity: the 0.1.1 builder's default, a linear DAC (lankila_builder.h).
constexpr float linearVoices = 1.0f;

// Output gain per model, so Lankila plays at reSIDfp's level, as reSID gets VICE's gain
// (resid_emu.cpp). At unity resid-fp was +2.55 LU (6581) and +3.03 LU (8580) louder than
// reSIDfp on 29 HVSC #85 tunes, 60 s each, and clipped 34-66 samples in 180 s on DRAX's
// Expand_Side_2 and Jammer's Drum_Fool. With these it's within 0.03 LU on average and
// nothing clips (2026-10-06, DESIGN §2.4). The presets move loudness by 0.1 LU at most, so
// one gain per model fits them all. Applied inside resid-fp, before its 16-bit clamp.
constexpr float outputGain6581 = 0.7455f; // -2.55 dB
constexpr float outputGain8580 = 0.7055f; // -3.03 dB

} // namespace

// SIDFP with access to what the emu needs of its protected state.
class LankilaEmu::Sid final : public residfp2011::SIDFP
{
public:
    Sid()
    {
        // The voices and the filter construct themselves as 6581s, but SIDFP leaves its
        // own model unset until set_chip_model(), which would also rebuild the waveform
        // tables. LankilaEmu::model() sets the real one before any clocking.
        model = residfp2011::MOS6581FP;
    }

    float cyclesPerSample() const { return cycles_per_sample; }
    bool is6581() const { return model == residfp2011::MOS6581FP; }
    void setOutputGain(float gain) { output_gain = gain; }
};

const char* LankilaEmu::credits()
{
    static const std::string text =
        std::string("Lankila engine (libsidplayfp 0.1.1 resid-fp builder, ported by flipSID):\n"
                    "\t(C) 1999-2002 Simon White\n"
                    "MOS6581 (SID) Emulation (resid-fp V") +
        residfp2011::resid_version_string +
        "):\n\t(C) 1999-2002 Dag Lem\n\t(C) 2007-2010 Antti Lankila\n";
    return text.c_str();
}

LankilaEmu::LankilaEmu(sidbuilder* builder, const Lankila6581& values6581,
                       const Lankila8580& values8580)
    : sidemu(builder), m_sid(std::make_unique<Sid>()), m_6581(values6581), m_8580(values8580)
{
    // The tables are built in model(), which libsidplayfp calls as soon as it locks the chip.
    reset(0);
}

LankilaEmu::~LankilaEmu() = default;

void LankilaEmu::reset(std::uint8_t volume)
{
    m_accessClk = 0;
    m_sid->reset();
    m_sid->write(0x18, volume);
}

std::uint8_t LankilaEmu::read(uint_least8_t addr)
{
    clock();
    return m_sid->read(static_cast<residfp2011::reg8>(addr));
}

void LankilaEmu::write(uint_least8_t addr, std::uint8_t data)
{
    clock();
    m_sid->write(static_cast<residfp2011::reg8>(addr), data);
}

void LankilaEmu::clock()
{
    // The gap since the last access is at most one play() call, far inside an int.
    const libsidplayfp::event_clock_t now = eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1);
    const auto cycles = static_cast<residfp2011::cycle_count>(now - m_accessClk);
    // resid-fp's resampling loop goes on clocking past a full buffer without making
    // samples, which would drop them. So clock only as many cycles as the room left can
    // take, and leave the rest for the next call, as its interpolation does by itself.
    // (room - 1) * cycles per sample cycles make at most room - 1 + 1 / cycles per sample
    // samples, since the sample phase is below 1.
    const int room = m_bufferSize - m_bufferpos;
    const auto fit = static_cast<residfp2011::cycle_count>(
        static_cast<float>(std::max(room - 1, 0)) * m_sid->cyclesPerSample());
    residfp2011::cycle_count run = std::min(cycles, fit);
    m_accessClk += run;
    m_bufferpos += m_sid->clock(run, m_buffer + m_bufferpos, room, 1);
    // With the buffer full, interpolation leaves the rest in run for the next call.
    m_accessClk -= run;
}

void LankilaEmu::sampling(float systemClock, float frequency, SidConfig::sampling_method_t method)
{
    residfp2011::sampling_method sampleMethod;
    switch (method) {
    case SidConfig::INTERPOLATE:
        sampleMethod = residfp2011::SAMPLE_INTERPOLATE;
        break;
    case SidConfig::RESAMPLE_INTERPOLATE:
        sampleMethod = residfp2011::SAMPLE_RESAMPLE_INTERPOLATE;
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_SAMPLING;
        return;
    }

    if (!m_sid->set_sampling_parameters(systemClock, sampleMethod, frequency)) {
        // Resampling's FIR doesn't fit resid-fp's 4096-sample ring buffer below about
        // 15 kHz (PAL; 15.5 kHz NTSC). Interpolation works at every rate, and below 15 kHz
        // nothing is left to keep apart anyway.
        if (sampleMethod == residfp2011::SAMPLE_INTERPOLATE ||
            !m_sid->set_sampling_parameters(systemClock, residfp2011::SAMPLE_INTERPOLATE,
                                            frequency)) {
            m_status = false;
            m_error = ERR_UNSUPPORTED_FREQ;
            return;
        }
    }

    // Upstream allocated 32768 samples; ours holds 50 ms, as ReSIDEmu's does (see there).
    m_bufferSize = static_cast<int>(std::ceil(frequency / 1000.f * 50.f));
    m_bufferStorage = std::make_unique<short[]>(static_cast<std::size_t>(m_bufferSize));
    m_buffer = m_bufferStorage.get();
    m_bufferpos = 0;
    m_status = true;
}

void LankilaEmu::model(SidConfig::sid_model_t model, bool digiBoost)
{
    bool is6581 = true;
    switch (model) {
    case SidConfig::MOS6581:
        break;
    case SidConfig::MOS8580:
        is6581 = false;
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_CHIP;
        return;
    }

    // set_chip_model() rebuilds the waveform tables, so only when the model changes; the
    // chip starts out as a 6581 (Sid's constructor).
    if (is6581 != m_sid->is6581()) {
        m_sid->set_chip_model(is6581 ? residfp2011::MOS6581FP : residfp2011::MOS8580FP);
    }
    m_is6581 = is6581;
    m_sid->setOutputGain(is6581 ? outputGain6581 : outputGain8580);
    // EXT IN is always mixed in (resid-fp has no voice mask); a DC level on it makes writes
    // to the volume register move the output as they do on a 6581, as the 8580 digi boost
    // mod does.
    m_sid->input(!is6581 && digiBoost ? -32768 : 0);
    applyFilter();
    m_status = true;
}

void LankilaEmu::filter6581(const Lankila6581& values)
{
    m_6581 = values;
    applyFilter();
}

void LankilaEmu::filter8580(const Lankila8580& values)
{
    m_8580 = values;
    applyFilter();
}

void LankilaEmu::applyFilter()
{
    // Each model's filter reads only its own values (type 3 is the 6581's, type 4 the
    // 8580's, and the distortion only acts on the 6581), so both sets can always be set.
    residfp2011::FilterFP& filter = m_sid->get_filter();
    filter.set_distortion_properties(static_cast<float>(m_6581.attenuation),
                                     static_cast<float>(m_6581.distortionNonlinearity));
    filter.set_type3_properties(static_cast<float>(m_6581.baseResistance),
                                static_cast<float>(m_6581.offset),
                                static_cast<float>(m_6581.steepness),
                                static_cast<float>(m_6581.minimumFetResistance));
    filter.set_type4_properties(static_cast<float>(m_8580.k), static_cast<float>(m_8580.b));

    // The voice nonlinearity also bends the 6581's cutoff DAC. Setting it rebuilds the
    // waveform tables, so only when it changes.
    const float nonlinearity =
        m_is6581 ? static_cast<float>(m_6581.voiceNonlinearity) : linearVoices;
    if (!m_tablesBuilt || nonlinearity != m_nonlinearity) {
        m_sid->set_voice_nonlinearity(nonlinearity);
        m_nonlinearity = nonlinearity;
        m_tablesBuilt = true;
    }
}

} // namespace flipsid
