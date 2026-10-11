// SPDX-License-Identifier: GPL-2.0-or-later
//
// What a HardSID entry's row on the Output tab says (DESIGN §7.3, "The Output tab as
// built"): its state, the facts line, the socket plan, the health line and the last
// test, as text made from the entry and the SID-out service's status. No UI type is here,
// so the tests read the texts without a window.

#pragma once

#include <flipsid/settings/settings.h>
#include <flipsid/sidout/sid_out_service.h>

#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// The entry's part in the one-unit-at-a-time rule (chooseSidOut()).
enum class UsbSidRole : std::uint8_t {
    Off,      // not ticked
    Driven,   // the first ticked entry: the service plays through it
    Waiting   // ticked too, but another entry has the unit
};

struct UsbSidRowText {
    std::string state;                  // "Ready", "Playing", ...; empty when there is none
    bool problem = false;               // the state goes in the error colour
    std::string facts;                  // "HardSID 4U, USB 0-1.2, sockets 6581 6581 - -"
    std::string message;                // why it failed or is in use
    std::vector<std::string> warnings;
    std::string plan;                   // the tune's chips and their sockets
    std::string health;                 // while it plays
    std::string test;                   // the last test of this entry, or the one running
    bool testFailed = false;
    bool testRunning = false;
    bool playing = false;               // the unit plays a tune: no socket test
    bool operator==(const UsbSidRowText&) const = default;
};

// "sockets 6581 6581 - 8580", or "no socket set".
std::string usbSidSocketsText(const UsbSidDeviceSettings& device);

// What a socket's SID is called: its name, or "Socket 2 (6581)" without one ("Socket 2"
// when it has no chip either). `socket` counts from 0.
std::string usbSidSocketLabel(const UsbSidDeviceSettings& device, std::size_t socket);

// The figures the service logs every 5 s, for the row: the measured clock, the queue,
// drift and trim, and the counters. `deviceHz` is the entry's calibrated clock.
std::string sidOutHealthLine(const sidout::SidOutStatus& status, double deviceHz);

// "SID 1 (6581) on socket 1, SID 2 (8580) on socket 2"; empty with no tune. With the
// entry, a named SID is said too: "on socket 1: R4AR 3789".
std::string sidOutPlanText(const sidout::SchedulerStatus& scheduler,
                           const UsbSidDeviceSettings* device = nullptr);

// For the status bar when a tune starts on chips that aren't its own: "HardSID: SID 1
// (8580) plays on the 6581 in socket 1." and "SID 3 isn't played: no socket is left for
// it." Empty when every SID has a socket of its model, and with no tune.
std::string sidOutPlanWarning(const sidout::SchedulerStatus& scheduler);

// `status` is null before the service exists. `driver` names the entry that has the
// unit, for a Waiting one.
UsbSidRowText describeUsbSidRow(const UsbSidDeviceSettings& device, UsbSidRole role,
                                std::string_view driver, const sidout::SidOutStatus* status);

// The entries after the Output tab changed them: a new one (no id) gets an id that no
// entry of either list has, and so does the SID of every socket that has a chip and no id
// yet (a SID's id is given once and kept, also while its socket is set to "not used").
// Every clock offset is brought into range. `taken` holds the other list's ids; `random`
// gives the candidates. True when it changed anything.
bool finishUsbSidDevices(std::vector<UsbSidDeviceSettings>& devices,
                         const std::vector<std::string>& taken, unsigned (*random)());

} // namespace flipsid
