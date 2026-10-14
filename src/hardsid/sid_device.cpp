// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hardsid/sid_device.h>

namespace flipsid::hardsid {

DeviceResult HardSidOutput::open(const sidout::SocketMask& sockets)
{
    params_.sockets = sockets;
    return device_.open(params_);
}

DeviceResult HardSidOutput::poll()
{
    Status status;
    return device_.readStatus(status);
}

} // namespace flipsid::hardsid
