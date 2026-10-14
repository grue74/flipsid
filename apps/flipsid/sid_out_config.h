// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// From the settings' USB SID entries to what the SID-out service drives (DESIGN §7.3,
// "Device model and the Output tab"). One unit at a time: the first ticked entry.

#pragma once

#include <flipsid/settings/settings.h>
#include <flipsid/sidout/sid_out_service.h>

#include <string>
#include <vector>

namespace flipsid {

struct SidOutChoice {
    // Inactive when no entry is ticked.
    sidout::SidOutConfig config;
    // The other ticked entries, by the name the log uses: they don't play.
    std::vector<std::string> notDriven;
};

// The entry's name, or what stands in for an empty one.
std::string usbSidDisplayName(const UsbSidDeviceSettings& device);

sidout::SidOutConfig sidOutConfigOf(const UsbSidDeviceSettings& device);

SidOutChoice chooseSidOut(const std::vector<UsbSidDeviceSettings>& devices);

} // namespace flipsid
