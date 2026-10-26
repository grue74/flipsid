// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "sid_out_config.h"

#include <algorithm>

namespace flipsid {

std::string usbSidDisplayName(const UsbSidDeviceSettings& device)
{
    return device.name.empty() ? std::string(usbSidKindLabel(device.kind)) : device.name;
}

sidout::SidOutConfig sidOutConfigOf(const UsbSidDeviceSettings& device)
{
    sidout::SidOutConfig config;
    config.active = device.active;
    config.id = device.id;
    config.name = usbSidDisplayName(device);
    config.port = device.port;
    config.model = std::string(usbSidKindKey(device.kind));
    for (std::size_t socket = 0; socket < device.sockets.size(); ++socket) {
        const UsbSidChip chip = device.sockets[socket];
        config.scheduler.sockets[socket] = chip == UsbSidChip::Mos6581   ? sidout::SocketChip::Mos6581
                                           : chip == UsbSidChip::Mos8580 ? sidout::SocketChip::Mos8580
                                                                         : sidout::SocketChip::NotUsed;
    }
    // The unit's calibrated clock (DESIGN §7.3, "Clock, tempo, pitch and drift").
    const int ppm = std::clamp(device.clockPpm, -maxUsbSidClockPpm, maxUsbSidClockPpm);
    config.scheduler.deviceHz = sidout::defaultDeviceHz * (1.0 + ppm / 1e6);
    // An entry's "Play on" (#333): the socket the tune's first SID plays on.
    config.scheduler.playOn =
        device.playOn <= usbSidSocketCount(device.kind) ? device.playOn : std::uint8_t{0};
    // Its defaults (#334), each as sockets: only one that can play as it stands.
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const UsbSidDefaultCheck check = checkUsbSidDefault(device, kind);
        if (!check.applies) {
            continue;
        }
        const std::size_t count = usbSidDefaultCount(kind);
        sidout::ChipSockets& sockets = config.scheduler.defaults.of(
            usbSidDefaultChip(kind) == UsbSidChip::Mos8580 ? sidout::SidModel::Mos8580
                                                           : sidout::SidModel::Mos6581,
            count);
        for (std::size_t sid = 0; sid < count; ++sid) {
            sockets[sid] = static_cast<std::uint8_t>(*check.sockets[sid]);
        }
    }
    config.scheduler.pitch = device.pitch == UsbSidPitch::Raw ? sidout::PitchMode::Raw
                                                              : sidout::PitchMode::Corrected;
    return config;
}

SidOutChoice chooseSidOut(const std::vector<UsbSidDeviceSettings>& devices)
{
    SidOutChoice choice;
    for (const UsbSidDeviceSettings& device : devices) {
        if (!device.active) {
            continue;
        }
        if (!choice.config.active) {
            choice.config = sidOutConfigOf(device);
        } else {
            choice.notDriven.push_back(usbSidDisplayName(device));
        }
    }
    return choice;
}

} // namespace flipsid
