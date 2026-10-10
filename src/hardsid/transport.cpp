// SPDX-License-Identifier: GPL-2.0-or-later
//
// The parts of the USB seam that need no USB library: names and the location text.

#include <flipsid/hardsid/transport.h>

#include <flipsid/hardsid/protocol.h>

namespace flipsid::hardsid {

const char* usbResultName(UsbResult result) noexcept
{
    switch (result) {
    case UsbResult::Ok: return "ok";
    case UsbResult::Timeout: return "timeout";
    case UsbResult::Gone: return "gone";
    case UsbResult::Access: return "access denied";
    case UsbResult::Busy: return "busy";
    case UsbResult::NotFound: return "not found";
    case UsbResult::Stall: return "stall";
    case UsbResult::Error: return "error";
    }
    return "?";
}

const char* usbSpeedName(UsbSpeed speed) noexcept
{
    switch (speed) {
    case UsbSpeed::Unknown: return "unknown speed";
    case UsbSpeed::Low: return "low speed";
    case UsbSpeed::Full: return "full speed";
    case UsbSpeed::High: return "high speed";
    case UsbSpeed::Super: return "super speed";
    case UsbSpeed::SuperPlus: return "super speed plus";
    }
    return "?";
}

std::string UsbDeviceInfo::location() const
{
    std::string text = std::to_string(bus);
    for (std::size_t i = 0; i < portCount && i < ports.size(); ++i) {
        text += i == 0 ? '-' : '.';
        text += std::to_string(ports[i]);
    }
    return text;
}

const char* productName(std::uint16_t productId) noexcept
{
    switch (productId) {
    case productId4U: return "HardSID 4U";
    case productIdUPlay: return "HardSID UPlay";
    case productIdUno: return "HardSID Uno";
    default: return nullptr;
    }
}

bool isSupportedProduct(std::uint16_t productId) noexcept
{
    return productId == productId4U;
}

} // namespace flipsid::hardsid
