// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// From the settings' USB SID entries to what the SID-out service drives (DESIGN §7.3,
// "Device model and the Output tab"). One unit at a time: the one the playing tune is on
// (#315, part 2), the first ticked entry until a tune asks for another.

#pragma once

#include <flipsid/playlist/playlist.h>
#include <flipsid/playlist/tune_overrides.h>
#include <flipsid/settings/settings.h>
#include <flipsid/sidout/sid_out_service.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct SidOutChoice {
    // Inactive when no entry is ticked.
    sidout::SidOutConfig config;
    // The other ticked entries, by the name the log uses: they play the tunes on their
    // SIDs, one unit at a time.
    std::vector<std::string> notDriven;
};

// The entry's name, or what stands in for an empty one.
std::string usbSidDisplayName(const UsbSidDeviceSettings& device);

sidout::SidOutConfig sidOutConfigOf(const UsbSidDeviceSettings& device);

// The ticked entry `preferred` (empty, or not ticked: the first ticked one), with the
// other ticked units as the scheduler's elsewhere: where a kind of tune's default is, and
// the first ticked entry for tunes with no choice (SchedulerConfig::defaultUnits,
// automaticUnit).
SidOutChoice chooseSidOut(const std::vector<UsbSidDeviceSettings>& devices, std::string_view preferred = {});

// A choice of SIDs (#315, by id in the tune's SID order) as sockets of `device`: nothing
// unless its first SID is fitted there (the choice then falls back as a whole); a later
// SID that isn't fitted there is left to the plan.
sidout::ChipSockets socketsOfChoice(const UsbSidDeviceSettings& device, std::span<const std::string> sids);

// The scheduler's tune choices (#315) for `device`, in the order of DESIGN §7.3's list:
// the playing playlist entry, the playlist's other entries, the library's per subtune,
// then per tune (subtune 0 in a TuneChoice: every subtune). `playlist` is the one playing,
// or null when the tune isn't played from a playlist.
std::vector<sidout::TuneChoice> sidOutTuneChoices(const UsbSidDeviceSettings& device,
                                                  const TuneOverrides* library, const Playlist* playlist,
                                                  std::optional<std::size_t> playingEntry);
// The same with the other ticked units (#315, part 2): a choice whose first SID is on one
// of them names that entry (TuneChoice::unit).
std::vector<sidout::TuneChoice> sidOutTuneChoices(const UsbSidDeviceSettings& device,
                                                  std::span<const UsbSidDeviceSettings> others,
                                                  const TuneOverrides* library, const Playlist* playlist,
                                                  std::optional<std::size_t> playingEntry);

} // namespace flipsid
