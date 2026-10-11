// SPDX-License-Identifier: GPL-2.0-or-later

#include "sid_out_config.h"

#include <algorithm>

namespace flipsid {

std::string usbSidDisplayName(const UsbSidDeviceSettings& device)
{
    return device.name.empty() ? std::string("HardSID 4U") : device.name;
}

sidout::SidOutConfig sidOutConfigOf(const UsbSidDeviceSettings& device)
{
    sidout::SidOutConfig config;
    config.active = device.active;
    config.id = device.id;
    config.name = usbSidDisplayName(device);
    config.port = device.port;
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
    config.scheduler.playOn = device.playOn <= usbSidSockets ? device.playOn : std::uint8_t{0};
    config.scheduler.pitch = device.pitch == UsbSidPitch::Raw ? sidout::PitchMode::Raw
                                                              : sidout::PitchMode::Corrected;
    return config;
}

SidOutChoice chooseSidOut(const std::vector<UsbSidDeviceSettings>& devices)
{
    SidOutChoice choice;
    for (const UsbSidDeviceSettings& device : devices) {
        if (!device.active || device.kind != UsbSidKind::HardSid4U) {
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
