// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hardsid/sid_device.h>

namespace flipsid::hardsid {

DeviceResult HardSidOutput::open(const sidout::SocketMask& sockets)
{
    params_.sockets = sockets;
    return device_.open(params_);
}

std::size_t HardSidOutput::connectOps(std::uint8_t socket,
                                      std::span<sidout::DeviceOp, sidout::maxConnectOps> out) const noexcept
{
    static_assert(sidout::maxConnectOps >= maxControlOps);
    if (device_.model() != Model::UPlay) {
        return 0;
    }
    return relayOps(socket, out.first<maxControlOps>());
}

void HardSidOutput::close() noexcept
{
    device_.powerOff();
    device_.close();
}

DeviceResult HardSidOutput::poll()
{
    Status status;
    return device_.readStatus(status);
}

} // namespace flipsid::hardsid
