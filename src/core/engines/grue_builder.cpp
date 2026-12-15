// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Modified for flipSID from libsidplayfp 3.1.1's
// builders/residfp-builder/residfp-builder.cpp:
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

#include <flipsid/engines/grue_builder.h>

#include "grue_emu.h"

#include <new>

namespace flipsid {

GrueBuilder::GrueBuilder(const char* name) : sidbuilder(name) {}

GrueBuilder::~GrueBuilder()
{
    // sidbuilder's destructor doesn't delete the chips; every 3.x builder does it here.
    remove();
}

libsidplayfp::sidemu* GrueBuilder::create()
{
    try {
        return new GrueEmu(this, m_6581, m_8580);
    } catch (const std::bad_alloc&) {
        m_errorBuffer.assign(name()).append(" ERROR: Unable to create reSIDfp-grue object");
        return nullptr;
    }
}

const char* GrueBuilder::getCredits() const
{
    return GrueEmu::credits();
}

} // namespace flipsid
