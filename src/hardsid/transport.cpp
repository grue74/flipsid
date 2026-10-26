// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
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

std::string exclusiveOwnerText(std::string_view registryValue)
{
    std::string text;
    for (const char c : registryValue) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F && text.size() < 64) {
            text += c;
        }
    }
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos) {
        return {};
    }
    text = text.substr(first, text.find_last_not_of(' ') - first + 1);
    // macOS: "pid <number>, <process name>".
    constexpr std::string_view prefix = "pid ";
    const auto comma = text.find(", ");
    if (text.starts_with(prefix) && comma != std::string::npos && comma > prefix.size()
        && comma + 2 < text.size()) {
        const std::string pid = text.substr(prefix.size(), comma - prefix.size());
        if (pid.find_first_not_of("0123456789") == std::string::npos) {
            return text.substr(comma + 2) + " (pid " + pid + ")";
        }
    }
    return text;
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
    return modelOf(productId).has_value();
}

} // namespace flipsid::hardsid
