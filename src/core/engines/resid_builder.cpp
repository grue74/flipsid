// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 2.16.1's
// src/builders/resid-builder/resid-builder.cpp:
//
// Copyright 2011-2024 Leandro Nini <drfiemost@users.sourceforge.net>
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

#include <flipsid/engines/resid_builder.h>

#include "resid_emu.h"

#include <cstdint>
#include <new>

namespace flipsid {

ReSIDBuilder::ReSIDBuilder(const char* name) : sidbuilder(name) {}

ReSIDBuilder::~ReSIDBuilder()
{
    // sidbuilder's destructor doesn't delete the chips; every 3.x builder does it here.
    remove();
}

template <typename Apply>
void ReSIDBuilder::forEachChip(Apply apply)
{
    for (libsidplayfp::sidemu* chip : sidobjs) {
        apply(*static_cast<ReSIDEmu*>(chip));
    }
}

libsidplayfp::sidemu* ReSIDBuilder::create()
{
    // lock() calls this once per SID the tune uses, before it adds the chip to sidobjs, so
    // the count numbers them from 0 on every load: the same dither and input noise each
    // time a tune plays, and different ones for each chip in multi-SID tunes.
    const auto chipIndex = static_cast<std::uint32_t>(usedDevices());
    try {
        auto* chip = new ReSIDEmu(this, 0x9E3779B9u * (chipIndex + 1));
        chip->enableFilter(m_filter);
        chip->bias6581(m_bias6581);
        chip->bias8580(m_bias8580);
        chip->fastSampling(m_fastSampling);
        chip->dither(m_dither);
        chip->passband(m_passband);
        chip->resamplerGain(m_resamplerGain);
        chip->externalFilter(m_externalFilter);
        return chip;
    } catch (const std::bad_alloc&) {
        m_errorBuffer.assign(name()).append(" ERROR: Unable to create ReSID object");
        return nullptr;
    }
}

const char* ReSIDBuilder::getCredits() const
{
    return ReSIDEmu::credits();
}

void ReSIDBuilder::filter(bool enable)
{
    m_filter = enable;
    forEachChip([enable](ReSIDEmu& chip) { chip.enableFilter(enable); });
}

void ReSIDBuilder::bias6581(double millivolts)
{
    m_bias6581 = millivolts;
    forEachChip([millivolts](ReSIDEmu& chip) { chip.bias6581(millivolts); });
}

void ReSIDBuilder::bias8580(double millivolts)
{
    m_bias8580 = millivolts;
    forEachChip([millivolts](ReSIDEmu& chip) { chip.bias8580(millivolts); });
}

void ReSIDBuilder::fastSampling(bool enable)
{
    m_fastSampling = enable;
    forEachChip([enable](ReSIDEmu& chip) { chip.fastSampling(enable); });
}

void ReSIDBuilder::passband(double hz)
{
    m_passband = hz;
    forEachChip([hz](ReSIDEmu& chip) { chip.passband(hz); });
}

void ReSIDBuilder::resamplerGain(double percent)
{
    m_resamplerGain = percent;
    forEachChip([percent](ReSIDEmu& chip) { chip.resamplerGain(percent); });
}

void ReSIDBuilder::dither(bool enable)
{
    m_dither = enable;
    forEachChip([enable](ReSIDEmu& chip) { chip.dither(enable); });
}

void ReSIDBuilder::externalFilter(bool enable)
{
    m_externalFilter = enable;
    forEachChip([enable](ReSIDEmu& chip) { chip.externalFilter(enable); });
}

} // namespace flipsid
