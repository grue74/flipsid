// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What Windows' configuration manager (CfgMgr32) knows of the HardSID units that libusb
// can't: a unit libusb doesn't list at all, and why, and the USB audio devices that share
// a unit's host controller (DESIGN §7.3, "The setup help as built" and "The dropout
// warning as built"). Read from the system's device tree: no device is opened. Empty on
// other systems, where libusb or IOKit lists every unit. Also the timer resolution a unit
// needs while it is open, and the priority of libusb's own thread.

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
// libusb completes every transfer on a thread of its own (windows_common.c,
// windows_iocp_thread), at normal priority and out of our reach: a machine busy with
// threads of the same priority or higher starved it, and the unit's queue ran dry whatever
// priority the service thread had (#448, DESIGN §2.1). Take this process's thread ids
// before libusb_init_context(); after it, raiseNewCompletionPortThreads() lifts the
// threads that weren't there before and wait on an I/O completion port, which libusb's
// does and our own threads don't (the system's thread-pool workers, which do too, are told
// apart by starting in ntdll), to THREAD_PRIORITY_TIME_CRITICAL (MMCSS registers only
// the calling thread). It waits up to `patienceMs` for such a thread to reach its wait,
// and returns how many it raised.
std::vector<unsigned long> processThreadIds();
int raiseNewCompletionPortThreads(const std::vector<unsigned long>& before, int patienceMs = 200);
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
