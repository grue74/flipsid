// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hardsid/sid_device.h>

#include <cstdio>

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

std::string HardSidOutput::stateText() const
{
    const Status& status = device_.lastStatus();
    char text[192];
    std::snprintf(text, sizeof(text),
                  "pkgCount 0x%04X, play 0x%04X, circ 0x%04X, sysMode 0x%04X: %u in the unit, "
                  "%u pending by the reckoning, %s",
                  status.pkgCount, status.playCursor, status.circBuffCursor, status.sysMode,
                  device_.packagesInUnit(), device_.reckonedPending(),
                  device_.hasUnsent() ? "a package unsent" : "nothing unsent");
    return text;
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
