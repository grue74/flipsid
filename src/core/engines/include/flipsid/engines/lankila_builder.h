// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Modified for flipSID from libsidplayfp 0.1.1's builders/residfp-builder (residfp.h,
// residfp-emu.h):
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

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <sidplayfp/sidbuilder.h>

namespace flipsid {

// A libsidplayfp 3.x builder for Antti Lankila's original resid-fp, the one in
// libsidplayfp 0.1.1 (DESIGN §2.4, "The Lankila engine"). Use it like ReSIDfpBuilder: point
// SidConfig::sidEmulation at it. engine_factory.h sets it up from EngineSettings.
//
// Each chip gets its model's values: a 6581 the Lankila6581 ones, an 8580 the Lankila8580
// ones (with the rest at the 0.1.1 builder's defaults, as sidplay2-fp did). Settings apply
// to the chips that exist and to the ones lock() creates later.
//
// The builder isn't thread-safe; use one per engine, from one thread at a time. Different
// builders may be used on different threads.
class LankilaBuilder final : public sidbuilder
{
public:
    // name must outlive the builder (sidbuilder keeps the pointer).
    explicit LankilaBuilder(const char* name);
    ~LankilaBuilder() override;

    LankilaBuilder(const LankilaBuilder&) = delete;
    LankilaBuilder& operator=(const LankilaBuilder&) = delete;

    void filter6581(const Lankila6581& values);
    void filter8580(const Lankila8580& values);

protected:
    libsidplayfp::sidemu* create() override;
    const char* getCredits() const override;

private:
    Lankila6581 m_6581;
    Lankila8580 m_8580;
};

} // namespace flipsid
