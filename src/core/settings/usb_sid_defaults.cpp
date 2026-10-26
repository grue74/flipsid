// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A USB SID entry's defaults (#334, DESIGN §7.3 "Play on in the row and the defaults as
// built"): which installed SIDs a 6581 or 8580 tune of one, two or three SIDs plays on,
// and what is wrong with a choice. Pure, so the editor, the row and the plan agree.

#include <flipsid/settings/settings.h>

#include <algorithm>

namespace flipsid {
namespace {

// In UsbSidDefaultCase's order.
constexpr std::array<std::string_view, usbSidDefaultCases> keys{
    "6581", "2sid6581", "3sid6581", "8580", "2sid8580", "3sid8580"};
constexpr std::array<std::string_view, usbSidDefaultCases> labels{
    "6581 tunes", "2SID 6581 tunes", "3SID 6581 tunes",
    "8580 tunes", "2SID 8580 tunes", "3SID 8580 tunes"};

// "1", "1 and 2", "1, 2 and 3".
std::string listed(const std::vector<std::size_t>& numbers)
{
    std::string text;
    for (std::size_t i = 0; i < numbers.size(); ++i) {
        text += i == 0 ? "" : i + 1 == numbers.size() ? " and " : ", ";
        text += std::to_string(numbers[i]);
    }
    return text;
}

} // namespace

void syncUsbSidDefaults(std::vector<UsbSidDeviceSettings>& devices,
                        const std::array<UsbSidDefault, usbSidDefaultCases>& defaults)
{
    for (UsbSidDeviceSettings& device : devices) {
        device.defaults = defaults;
    }
}

std::size_t pruneUsbSidDefaults(std::array<UsbSidDefault, usbSidDefaultCases>& defaults,
                                const std::vector<UsbSidDeviceSettings>& devices,
                                const std::vector<UsbSidSpare>& spares)
{
    const auto known = [&](const std::string& id) {
        return std::ranges::any_of(devices, [&](const UsbSidDeviceSettings& device) {
                   return std::ranges::find(device.sids, id, &UsbSidInstalled::id) != device.sids.end();
               })
               || std::ranges::any_of(spares, [&](const UsbSidSpare& spare) { return spare.sid.id == id; });
    };
    std::size_t cleared = 0;
    for (UsbSidDefault& chosen : defaults) {
        for (std::string& id : chosen) {
            if (!id.empty() && !id.starts_with('#') && !known(id)) {
                id.clear();
                ++cleared;
            }
        }
    }
    return cleared;
}

std::string_view usbSidDefaultKey(UsbSidDefaultCase which) noexcept
{
    return keys[static_cast<std::size_t>(which)];
}

std::string_view usbSidDefaultLabel(UsbSidDefaultCase which) noexcept
{
    return labels[static_cast<std::size_t>(which)];
}

std::optional<std::size_t> usbSidDefaultSocket(const UsbSidDeviceSettings& device,
                                               std::string_view sid)
{
    if (sid.empty()) {
        return std::nullopt;
    }
    std::optional<std::size_t> socket;
    if (sid.size() == 2 && sid[0] == '#' && sid[1] >= '1'
        && sid[1] < static_cast<char>('1' + usbSidSockets)) {
        socket = static_cast<std::size_t>(sid[1] - '1');
    } else {
        const auto found = std::ranges::find(device.sids, sid, &UsbSidInstalled::id);
        if (found != device.sids.end()) {
            socket = static_cast<std::size_t>(found - device.sids.begin());
        }
    }
    if (socket && device.sockets[*socket] == UsbSidChip::None) {
        socket.reset();
    }
    return socket;
}

UsbSidDefaultCheck checkUsbSidDefault(const UsbSidDeviceSettings& device, UsbSidDefaultCase which)
{
    UsbSidDefaultCheck check;
    const UsbSidDefault& chosen = device.defaults[static_cast<std::size_t>(which)];
    const std::size_t count = usbSidDefaultCount(which);
    const UsbSidChip model = usbSidDefaultChip(which);
    std::vector<std::size_t> unset;    // the tune's SIDs, from 1
    std::vector<std::size_t> gone;
    std::vector<std::size_t> others;   // sockets, from 1
    for (std::size_t sid = 0; sid < count; ++sid) {
        if (chosen[sid].empty()) {
            unset.push_back(sid + 1);
            continue;
        }
        check.set = true;
        const std::optional<std::size_t> socket = usbSidDefaultSocket(device, chosen[sid]);
        if (!socket) {
            gone.push_back(sid + 1);
            continue;
        }
        check.repeated = check.repeated
                         || std::find(check.sockets.begin(), check.sockets.begin() + sid, socket)
                                != check.sockets.begin() + sid;
        check.sockets[sid] = socket;
        if (device.sockets[*socket] != model) {
            others.push_back(*socket + 1);
        }
    }
    if (!check.set) {
        return check;
    }
    check.incomplete = !unset.empty();
    check.notFitted = !gone.empty();
    check.otherModel = !others.empty();
    check.applies = !check.incomplete && !check.notFitted && !check.repeated;
    check.problem = !check.applies;

    const std::string label = std::string(usbSidDefaultLabel(which)) + ": ";
    constexpr const char* automatic = ", so the automatic choice plays.";
    if (check.notFitted) {
        check.note = label + (count == 1 ? std::string("the chosen SID isn't")
                              : gone.size() == 1
                                  ? "the SID chosen for SID " + listed(gone) + " isn't"
                                  : "the SIDs chosen for SIDs " + listed(gone) + " aren't")
                     + " fitted any more" + automatic;
    } else if (check.repeated) {
        check.note = label + "one SID is chosen twice" + automatic;
    } else if (check.incomplete) {
        check.note = label + (unset.size() == 1 ? "SID " + listed(unset) + " has"
                                                : "SIDs " + listed(unset) + " have")
                     + " no choice yet" + automatic;
    } else if (check.otherModel) {
        const char* chip = model == UsbSidChip::Mos6581 ? "8580" : "6581";
        check.note = label + (others.size() == 1
                                  ? "socket " + listed(others) + " holds "
                                        + (model == UsbSidChip::Mos6581 ? "an " : "a ") + chip + "."
                                  : "sockets " + listed(others) + " hold " + chip + "s.");
    }
    return check;
}

} // namespace flipsid
