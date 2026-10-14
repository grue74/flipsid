// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Windows and Linux: nothing yet (not verified on either). A sleep shows to the SID-out
// service as a host that stood still, where the clock counts it.

#include <flipsid/platform/power.h>

namespace flipsid::platform {

struct SystemPower::Impl {};

SystemPower::SystemPower(Handlers) {}
SystemPower::~SystemPower() = default;

bool SystemPower::watching() const noexcept
{
    return false;
}

ActivityHold::~ActivityHold() = default;

bool ActivityHold::set(bool, const char*)
{
    return false;
}

} // namespace flipsid::platform
