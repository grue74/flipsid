// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Modified for flipSID from libsidplayfp 3.1.1's builders/residfp-builder/residfp-emu.cpp
// and the VICE fork's vice/src/sid/residfp.cc (which order the values go in):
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

#include "grue_emu.h"

#include <EventScheduler.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

// Last: siddefs-fp.h defines likely()/unlikely() and friends as macros. reSIDfp is
// reSIDfpGrue here (a compile definition of ext::residfp_grue).
#include <residfp_grue/SID.h>

namespace flipsid {

namespace {

constexpr std::array<reSIDfp::CombinedWaveforms, 3> combinedTable{
    reSIDfp::WEAK, reSIDfp::AVERAGE, reSIDfp::STRONG};

reSIDfp::CombinedWaveforms combined(int strength)
{
    // Grue6581/Grue8580 are range-checked (isValid()), but the render path mustn't index out.
    return combinedTable[static_cast<std::size_t>(strength < 0 ? 0 : strength > 2 ? 2 : strength)];
}

double thousandths(int value)
{
    return value / 1000.0;
}

} // namespace

class GrueEmu::Sid final : public reSIDfp::SID
{
public:
    explicit Sid(bool own6581) : SID(own6581) {}
};

const char* GrueEmu::credits()
{
    static const std::string text =
        std::string("reSIDfp-grue engine (libsidplayfp 3.1.1 reSIDfp builder, ported by flipSID):\n"
                    "\t(C) 1999-2002 Simon White\n"
                    "reSIDfp-grue V") +
        FLIPSID_RESIDFP_GRUE_VERSION +
        " (libresidfp from the VICE fork vice-gsync):\n"
        "\t(C) 1999-2002 Dag Lem\n"
        "\t(C) 2005-2011 Antti S. Lankila\n"
        "\t(C) 2010-2026 Leandro Nini\n"
        "\t(C) 2026 Grue (chip profiles and the 6581/8580 model work)\n";
    return text.c_str();
}

GrueEmu::GrueEmu(sidbuilder* builder, const Grue6581& values6581, const Grue8580& values8580)
    : sidemu(builder), m_6581(values6581), m_8580(values8580)
{
    // An 8580-style chip to start with (the shared tables, cheap); model() makes the one
    // the tune needs before anything is clocked.
    makeChip(false);
}

GrueEmu::~GrueEmu() = default;

void GrueEmu::makeChip(bool own6581)
{
    if (m_sid && m_sid->hasOwnFilterConfig6581() == own6581) {
        return;
    }
    m_sid = std::make_unique<Sid>(own6581);
    reset(0);
}

void GrueEmu::reset(std::uint8_t volume)
{
    m_accessClk = 0;
    m_sid->reset();
    m_sid->write(0x18, volume);
}

std::uint8_t GrueEmu::read(uint_least8_t addr)
{
    clock();
    return m_sid->read(addr);
}

void GrueEmu::write(uint_least8_t addr, std::uint8_t data)
{
    clock();
    m_sid->write(addr, data);
}

void GrueEmu::clock()
{
    const libsidplayfp::event_clock_t cycles =
        eventScheduler->getTime(libsidplayfp::EVENT_CLOCK_PHI1) - m_accessClk;
    m_accessClk += cycles;
    m_bufferpos += m_sid->clock(static_cast<unsigned int>(cycles), m_buffer + m_bufferpos);
}

void GrueEmu::sampling(float systemClock, float frequency, SidConfig::sampling_method_t method)
{
    switch (method) {
    case SidConfig::INTERPOLATE:
        m_resample = false;
        break;
    case SidConfig::RESAMPLE_INTERPOLATE:
        m_resample = true;
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_SAMPLING;
        return;
    }
    m_systemClock = systemClock;
    m_frequency = frequency;
    m_haveSampling = true;
    if (!applySampling()) {
        m_status = false;
        m_error = ERR_UNSUPPORTED_FREQ;
        return;
    }

    // 50 ms, as ReSIDEmu's and LankilaEmu's (libsidplayfp's reSIDfp builder has 20).
    m_bufferSize = static_cast<int>(std::ceil(frequency / 1000.f * 50.f));
    m_bufferStorage = std::make_unique<short[]>(static_cast<std::size_t>(m_bufferSize));
    m_buffer = m_bufferStorage.get();
    m_bufferpos = 0;
    m_status = true;
}

bool GrueEmu::applySampling()
{
    try {
        m_sid->setSamplingParameters(m_systemClock,
                                     m_resample ? reSIDfp::RESAMPLE : reSIDfp::DECIMATE,
                                     m_frequency);
        return true;
    } catch (const reSIDfp::SIDError&) {
        return false;
    }
}

void GrueEmu::model(SidConfig::sid_model_t model, bool digiBoost)
{
    switch (model) {
    case SidConfig::MOS6581:
        m_is6581 = true;
        break;
    case SidConfig::MOS8580:
        m_is6581 = false;
        break;
    default:
        m_status = false;
        m_error = ERR_INVALID_CHIP;
        return;
    }
    m_digiBoost = digiBoost;

    const bool remade = !m_sid || m_sid->hasOwnFilterConfig6581() != m_is6581;
    makeChip(m_is6581);
    applyValues();
    // A new chip has no sampling yet; libsidplayfp sets it after model(), but a config()
    // that changes the model may come later.
    if (remade && m_haveSampling && !applySampling()) {
        m_status = false;
        m_error = ERR_UNSUPPORTED_FREQ;
        return;
    }
    m_status = true;
}

void GrueEmu::applyValues()
{
    // residfp_init() and residfp_apply_own_profile() / residfp_apply_params() of the VICE
    // fork, in their order: the model and its curve, the combined waveforms, then (a 6581,
    // with its own filter model) the tables, then the per-chip values. The order matters:
    // the DAC ratio and slope re-apply the stored filter curve, and the envelope leak
    // rebuilds the DACs.
    if (!m_is6581) {
        m_sid->setChipModel(reSIDfp::CSG8580);
        m_sid->input(m_digiBoost ? -32768 : 0);
        m_sid->setFilter8580Curve(thousandths(m_8580.filterCurve));
        m_sid->setCombinedWaveforms(combined(m_8580.combinedStrength));
        // The fork's 8580 chip settings, in residfp_init()'s order. The resonance, like the
        // cutoff curve, is the one 8580 filter config's: the last 8580 made sets it for all.
        m_sid->setFilter8580Resonance(thousandths(m_8580.resonance));
        m_sid->setFilter8580SwitchDC(m_8580.switchDc);
        m_sid->setFilter8580SampleLevel(m_8580.sampleLevel);
        return;
    }

    const Grue6581& p = m_6581;
    m_sid->setChipModel(reSIDfp::MOS6581);
    m_sid->input(0);
    m_sid->setFilter6581Curve(thousandths(p.filterCurve));
    m_sid->setFilter6581Range(thousandths(p.filterRange));
    // The caps rebuild the filter model, so every value after them lands on the new one.
    m_sid->set6581caps(p.oldCaps != 0 ? reSIDfp::CAPS2200 : reSIDfp::CAPS470);
    m_sid->setCombinedWaveforms(combined(p.combinedStrength));

    m_sid->setFilterResonanceStrength(thousandths(p.resonanceStrength));
    m_sid->setFilter6581OpampGain(thousandths(p.opampGain));
    m_sid->setFilter6581OutputStage(p.volumeDiv / 100.0, thousandths(p.outputStage),
                                    thousandths(p.outputBody));

    m_sid->setFilterCapacitors(1.0 + thousandths(p.filterC1), 1.0 + thousandths(p.filterC2));
    m_sid->setFilter6581DacSlope(thousandths(p.dacSlope));
    m_sid->setFilter6581DacRatio(thousandths(p.dacRatio));
    m_sid->setFilter6581SnakeScale(thousandths(p.snake));
    m_sid->setFilter6581VthOffset(thousandths(p.vthOffset));
    m_sid->setFilter6581OpampLoad(thousandths(p.opampLoad));
    m_sid->setEnvLeak6581(thousandths(p.leakEnv0)); // first: rebuilds the DACs
    m_sid->setLeak6581(thousandths(p.leakLevel));
    m_sid->setFilter6581ResonanceQ(thousandths(p.resonanceQ));
    m_sid->setOffset6581Value(static_cast<unsigned int>(p.waveOffset));
    m_sid->setWaveDacSaturation(p.dacSaturation != 0);
    m_sid->setFilter6581VoiceRange(thousandths(p.voiceRange));
    m_sid->setFilter6581VoiceDC(thousandths(p.voiceDc));
    m_sid->setFilter6581SummerShift(thousandths(p.summerShift));
    m_sid->setFilter6581SummerSpread(thousandths(p.summerSpread));
    m_sid->setFilter6581MixerSpread(thousandths(p.mixerSpread));
    const double shape[9] = {double(p.curveK0), double(p.curveK1), double(p.curveK2),
                             double(p.curveK3), double(p.curveK4), double(p.curveK5),
                             double(p.curveK6), double(p.curveK7), double(p.curveK8)};
    m_sid->setFilter6581CurveShape(shape);
}

} // namespace flipsid
