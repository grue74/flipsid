// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ported to libsidplayfp 3.x and modified for flipSID from libsidplayfp 0.1.1's
// builders/residfp-builder/residfp-builder.cpp:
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

#include <flipsid/engines/lankila_builder.h>

#include "lankila_emu.h"

#include <new>

namespace flipsid {

LankilaBuilder::LankilaBuilder(const char* name) : sidbuilder(name) {}

LankilaBuilder::~LankilaBuilder()
{
    // sidbuilder's destructor doesn't delete the chips; every 3.x builder does it here.
    remove();
}

libsidplayfp::sidemu* LankilaBuilder::create()
{
    try {
        return new LankilaEmu(this, m_6581, m_8580);
    } catch (const std::bad_alloc&) {
        m_errorBuffer.assign(name()).append(" ERROR: Unable to create Lankila resid-fp object");
        return nullptr;
    }
}

const char* LankilaBuilder::getCredits() const
{
    return LankilaEmu::credits();
}

void LankilaBuilder::filter6581(const Lankila6581& values)
{
    m_6581 = values;
    for (libsidplayfp::sidemu* chip : sidobjs) {
        static_cast<LankilaEmu*>(chip)->filter6581(values);
    }
}

void LankilaBuilder::filter8580(const Lankila8580& values)
{
    m_8580 = values;
    for (libsidplayfp::sidemu* chip : sidobjs) {
        static_cast<LankilaEmu*>(chip)->filter8580(values);
    }
}

} // namespace flipsid
