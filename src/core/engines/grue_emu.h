// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Modified for flipSID from libsidplayfp 3.1.1's builders/residfp-builder/residfp-emu.h:
//
// Copyright 2011-2026 Leandro Nini <drfiemost@users.sourceforge.net>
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
// Private to core/engines: it needs libsidplayfp's internal headers (ext::sidplayfp_internal),
// and its .cpp reSIDfp-grue's, which must stay out of every file that sees the stock
// libresidfp's (lib/cmake/residfp-grue).

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <cstdint>
#include <memory>

#include <sidplayfp/SidConfig.h>

#include <sidemu.h>

namespace flipsid {

// One emulated SID chip on reSIDfp-grue. Created and owned by GrueBuilder.
//
// A 6581 gets its own filter model (SID(true)), as the VICE fork gives a chip with its own
// profile: its values then touch nothing shared, so chips of different profiles and engines
// on other threads (a loudness scan) never meet. An 8580 uses the library's shared tables
// and only reads them.
//
// clock(), read() and write() run on the render path: they don't allocate, lock or throw.
class GrueEmu final : public libsidplayfp::sidemu
{
public:
    GrueEmu(sidbuilder* builder, const Grue6581& values6581, const Grue8580& values8580);
    ~GrueEmu() override;

    GrueEmu(const GrueEmu&) = delete;
    GrueEmu& operator=(const GrueEmu&) = delete;

    static const char* credits();

    // c64sid
    std::uint8_t read(uint_least8_t addr) override;
    void write(uint_least8_t addr, std::uint8_t data) override;
    void reset(std::uint8_t volume) override;

    // sidemu
    void clock() override;
    void sampling(float systemClock, float frequency, SidConfig::sampling_method_t method) override;
    void model(SidConfig::sid_model_t model, bool digiBoost) override;

private:
    class Sid;

    // Makes the chip again when it needs the other kind of filter model, before the model
    // and values are applied.
    void makeChip(bool own6581);
    void applyValues();
    bool applySampling();

    std::unique_ptr<Sid> m_sid;
    std::unique_ptr<short[]> m_bufferStorage; // sidemu::m_buffer points into it
    int m_bufferSize = 0;
    bool m_is6581 = true;
    bool m_digiBoost = false;
    bool m_haveSampling = false;
    float m_systemClock = 0.0f;
    float m_frequency = 0.0f;
    bool m_resample = true;
    Grue6581 m_6581;
    Grue8580 m_8580;
};

} // namespace flipsid
