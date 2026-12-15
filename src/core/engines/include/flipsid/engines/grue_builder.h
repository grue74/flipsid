// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Modified for flipSID from libsidplayfp 3.1.1's builders/residfp-builder (residfp.h):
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

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <sidplayfp/sidbuilder.h>

namespace flipsid {

// A libsidplayfp 3.x builder for reSIDfp-grue (DESIGN §2.4, "The reSIDfp-grue engine"). Use
// it like ReSIDfpBuilder: point SidConfig::sidEmulation at it. engine_factory.h sets it up
// from EngineSettings.
//
// Each chip gets its model's values: a 6581 the Grue6581 ones (a chip profile's), an 8580
// the Grue8580 ones. They're applied when libsidplayfp sets a chip's model, so set them
// before load().
//
// The builder isn't thread-safe; use one per engine, from one thread at a time. Different
// builders may be used on different threads.
class GrueBuilder final : public sidbuilder
{
public:
    // name must outlive the builder (sidbuilder keeps the pointer).
    explicit GrueBuilder(const char* name);
    ~GrueBuilder() override;

    GrueBuilder(const GrueBuilder&) = delete;
    GrueBuilder& operator=(const GrueBuilder&) = delete;

    void values6581(const Grue6581& values) { m_6581 = values; }
    void values8580(const Grue8580& values) { m_8580 = values; }

protected:
    libsidplayfp::sidemu* create() override;
    const char* getCredits() const override;

private:
    Grue6581 m_6581;
    Grue8580 m_8580;
};

} // namespace flipsid
