// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 2.16.1's
// src/builders/resid-builder/resid.h:
//
// Copyright 2011-2013 Leandro Nini <drfiemost@users.sourceforge.net>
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

#pragma once

#include <sidplayfp/sidbuilder.h>

#include <cstdint>

namespace flipsid {

// A libsidplayfp 3.x builder for classic reSID 1.0 (Dag Lem's, as VICE keeps it), which
// libsidplayfp dropped in 3.0 (DESIGN §2.4). Use it like ReSIDfpBuilder: point
// SidConfig::sidEmulation at it. engine_factory.h sets it up from EngineSettings.
//
// Differences from libsidplayfp 2.16's ReSIDBuilder:
// - 3.x creates chips on demand in lock(), so there's no create(count).
// - Fast sampling is a builder setting, since 3.x's SidConfig no longer has one.
// - A filter bias per chip model, in millivolts. 2.16 had one bias() for every chip,
//   passed to reSID, which takes volts, unchanged.
// - Our own output stage (resid_emu.cpp): one rounding to 16 bits instead of reSID's two
//   truncations, optional dither (tpdf_dither.h), and resampling without reSID's 32-bit
//   overflow, which put errors of up to 50 LSB into SAMPLE_RESAMPLE's output.
// - reSID's input-noise table comes from a seeded generator (lib/cmake/resid/resid_rand.h)
//   rather than the C library's rand(), so renders repeat.
//
// Settings apply to the chips that exist and to the ones lock() creates later, except
// fastSampling(), passband() and resamplerGain(), which reSID applies when libsidplayfp
// next sets up sampling (in sidplayfp::config() and load()).
//
// The builder isn't thread-safe; use one per engine, from one thread at a time. Different
// builders may be used on different threads.
class ReSIDBuilder final : public sidbuilder
{
public:
    // name must outlive the builder (sidbuilder keeps the pointer).
    explicit ReSIDBuilder(const char* name);
    ~ReSIDBuilder() override;

    ReSIDBuilder(const ReSIDBuilder&) = delete;
    ReSIDBuilder& operator=(const ReSIDBuilder&) = delete;

    // Filter emulation on or off: reSID's own switch, as in 2.16. Off, the voices bypass
    // the filter, and the 3OFF bit ($D418 bit 7) is ignored, so a muted voice 3 becomes
    // audible. engine_factory.h uses libsidplayfp 3.x's sidplayfp::filter() instead, for
    // both engines, which masks the filter routing bits in register writes.
    void filter(bool enable);

    // Filter bias in millivolts for the 6581 and the 8580 chips; see ReSidChip::bias
    // (ReSidSettings::mos6581 and mos8580) in engine_settings.h.
    void bias6581(double millivolts);
    void bias8580(double millivolts);

    // Interpolate becomes SAMPLE_FAST and Resample SAMPLE_RESAMPLE_FASTMEM.
    void fastSampling(bool enable);

    // The resampler's passband in Hz and gain in percent (ReSidSettings::passband and
    // resamplerGain): set_sampling_parameters()' pass_freq and filter_scale x 100. Only
    // Resample uses them, fast or not.
    void passband(double hz);
    void resamplerGain(double percent);

    // High-pass TPDF dither when rounding to 16 bits. Each chip gets its own
    // deterministic sequence, seeded by its position in the tune (first SID, second...).
    void dither(bool enable);

    // reSID's model of the C64's output stage (ReSidSettings::externalFilter), on unless
    // set: SID::enable_external_filter().
    void externalFilter(bool enable);

protected:
    libsidplayfp::sidemu* create() override;
    const char* getCredits() const override;

private:
    template <typename Apply>
    void forEachChip(Apply apply);

    bool m_filter = true;
    double m_bias6581 = 0.0;
    double m_bias8580 = 0.0;
    bool m_fastSampling = false;
    bool m_dither = false;
    double m_passband = 20000.0;
    double m_resamplerGain = 97.0;
    bool m_externalFilter = true;
};

} // namespace flipsid
