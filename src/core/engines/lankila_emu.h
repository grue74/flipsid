// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 0.1.1's
// builders/residfp-builder/residfp-emu.h:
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
//
// Private to core/engines: it needs libsidplayfp's internal headers (ext::sidplayfp_internal)
// and resid-fp's, whose macros (RESID_INLINE, M_PI...) shouldn't leak into other code.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <cstdint>
#include <memory>

#include <sidplayfp/SidConfig.h>

#include <sidemu.h>

namespace flipsid {

// One emulated SID chip on Lankila's resid-fp (libsidplayfp 0.1.1). Created and owned by
// LankilaBuilder.
//
// clock(), read() and write() run on the render path: they don't allocate, lock or throw.
class LankilaEmu final : public libsidplayfp::sidemu
{
public:
    LankilaEmu(sidbuilder* builder, const Lankila6581& values6581, const Lankila8580& values8580);
    ~LankilaEmu() override;

    LankilaEmu(const LankilaEmu&) = delete;
    LankilaEmu& operator=(const LankilaEmu&) = delete;

    static const char* credits();

    // c64sid
    std::uint8_t read(uint_least8_t addr) override;
    void write(uint_least8_t addr, std::uint8_t data) override;
    void reset(std::uint8_t volume) override;

    // sidemu
    void clock() override;
    void sampling(float systemClock, float frequency, SidConfig::sampling_method_t method) override;
    void model(SidConfig::sid_model_t model, bool digiBoost) override;

    // Lankila specific: each model's values; the chip uses its own model's. Changing the
    // voice nonlinearity rebuilds the chip's waveform tables (a few milliseconds).
    void filter6581(const Lankila6581& values);
    void filter8580(const Lankila8580& values);

private:
    class Sid;

    void applyFilter();

    std::unique_ptr<Sid> m_sid;
    std::unique_ptr<short[]> m_bufferStorage; // sidemu::m_buffer points into it
    int m_bufferSize = 0;
    bool m_is6581 = true;
    // The voice nonlinearity the waveform tables were last built with.
    bool m_tablesBuilt = false;
    float m_nonlinearity = 1.0f;
    Lankila6581 m_6581;
    Lankila8580 m_8580;
};

} // namespace flipsid
