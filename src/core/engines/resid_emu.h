// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 2.16.1's
// src/builders/resid-builder/resid-emu.h:
//
// Copyright 2011-2019 Leandro Nini <drfiemost@users.sourceforge.net>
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
//
// Private to core/engines: it needs libsidplayfp's internal headers (ext::sidplayfp_internal)
// and reSID's, whose likely()/unlikely() macros shouldn't leak into other code.

#pragma once

#include <cstdint>
#include <memory>

#include <sidplayfp/SidConfig.h>

#include <sidemu.h>

namespace flipsid {

// One emulated SID chip on classic reSID. Created and owned by ReSIDBuilder.
//
// clock(), read() and write() run on the render path: they don't allocate, lock or throw.
class ReSIDEmu final : public libsidplayfp::sidemu
{
public:
    // seed makes the chip's random sequences (dither, reSID's input noise) repeatable;
    // ReSIDBuilder gives each chip in a tune its own.
    ReSIDEmu(sidbuilder* builder, std::uint32_t seed);
    ~ReSIDEmu() override;

    ReSIDEmu(const ReSIDEmu&) = delete;
    ReSIDEmu& operator=(const ReSIDEmu&) = delete;

    static const char* credits();

    bool getStatus() const { return m_status; }

    // c64sid
    std::uint8_t read(uint_least8_t addr) override;
    void write(uint_least8_t addr, std::uint8_t data) override;
    void reset(std::uint8_t volume) override;

    // sidemu
    void clock() override;
    void sampling(float systemClock, float frequency, SidConfig::sampling_method_t method) override;
    void model(SidConfig::sid_model_t model, bool digiBoost) override;

    // reSID specific
    void enableFilter(bool enable);
    // Filter bias for each chip model, in millivolts; the chip uses its own model's.
    void bias6581(double millivolts);
    void bias8580(double millivolts);
    // These take effect at the next sampling().
    void fastSampling(bool enable) { m_fastSampling = enable; }
    void passband(double hz) { m_passband = hz; }
    void resamplerGain(double percent) { m_resamplerGain = percent; }
    void dither(bool enable);
    // reSID's output stage model (extfilt.h); off passes the raw output, DC included.
    void externalFilter(bool enable);

private:
    class Sid;

    void applyBias();

    std::unique_ptr<Sid> m_sid;
    std::unique_ptr<short[]> m_bufferStorage; // sidemu::m_buffer points into it
    int m_bufferSize = 0;
    std::uint8_t m_voiceMask = 0x07;
    bool m_is6581 = true;
    double m_bias6581 = 0.0; // millivolts
    double m_bias8580 = 0.0; // millivolts
    bool m_fastSampling = false;
    double m_passband = 20000.0;     // Hz
    double m_resamplerGain = 97.0;   // percent
};

} // namespace flipsid
