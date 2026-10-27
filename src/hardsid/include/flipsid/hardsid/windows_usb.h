// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What Windows' configuration manager (CfgMgr32) knows of the HardSID units that libusb
// can't: a unit libusb doesn't list at all, and why, and the USB audio devices that share
// a unit's host controller (DESIGN §7.3, "The setup help as built" and "The dropout
// warning as built"). Read from the system's device tree: no device is opened. Empty on
// other systems, where libusb or IOKit lists every unit. Also the timer resolution a unit
// needs while it is open.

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
// Windows rounds every sleep and wait up to its timer's resolution, 15.6 ms by default,
// and the scheduler ticks and the driver polls every 2 ms (#361). Held at 1 ms while a
// unit is open (counted: each begin needs its end). The app has 1 ms from SDL already
// (SDL_HINT_TIMER_RESOLUTION); what this adds is that Windows 11 keeps it for a process
// whose windows are all minimized or hidden, which it drops otherwise, and a HardSID plays
// on with the window minimized. And the tools, which have no SDL, get it too.
void beginFineTimer() noexcept;
void endFineTimer() noexcept;
// The HardSID units plugged in that libusb can't open, and why.
std::vector<UnusableUnit> unusableUnits();
// The names of the USB audio devices ("Razer USB Sound Card") on the host controller of
// a HardSID unit that has started. Such a unit holds isochronous bandwidth from then on,
// opened or not, and Windows refuses a sound card that needs more than is left.
std::vector<std::string> usbAudioBesideHardSid();
#else
inline void beginFineTimer() noexcept {}
inline void endFineTimer() noexcept {}
inline std::vector<UnusableUnit> unusableUnits() { return {}; }
inline std::vector<std::string> usbAudioBesideHardSid() { return {}; }
#endif

} // namespace flipsid::hardsid
