// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What Windows' configuration manager (CfgMgr32) knows of the HardSID units that libusb
// can't: a unit libusb doesn't list at all, and why, and the USB audio devices that share
// a unit's host controller (DESIGN §7.3, "The setup help as built" and "The dropout
// warning as built"). Read from the system's device tree: no device is opened. Empty on
// other systems, where libusb or IOKit lists every unit.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace flipsid::hardsid {

enum class UnusableReason : std::uint8_t {
    NoDriver,   // no WinUSB on it (none, or the vendor's)
    NoBandwidth // WinUSB, but it didn't start: the controller had too little bandwidth left
};

struct UnusableUnit {
    std::uint16_t productId = 0;
    UnusableReason reason = UnusableReason::NoDriver;
};

#if defined(_WIN32)
// The HardSID units plugged in that libusb can't open, and why.
std::vector<UnusableUnit> unusableUnits();
// The names of the USB audio devices ("Razer USB Sound Card") on the host controller of
// a HardSID unit that has started. Such a unit holds isochronous bandwidth from then on,
// opened or not, and Windows refuses a sound card that needs more than is left.
std::vector<std::string> usbAudioBesideHardSid();
#else
inline std::vector<UnusableUnit> unusableUnits() { return {}; }
inline std::vector<std::string> usbAudioBesideHardSid() { return {}; }
#endif

} // namespace flipsid::hardsid
