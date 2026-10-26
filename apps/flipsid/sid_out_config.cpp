// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "sid_out_config.h"

#include <algorithm>
#include <map>
#include <utility>

namespace flipsid {

std::string usbSidDisplayName(const UsbSidDeviceSettings& device)
{
    return device.name.empty() ? std::string(usbSidKindLabel(device.kind)) : device.name;
}

sidout::SidOutConfig sidOutConfigOf(const UsbSidDeviceSettings& device)
{
    sidout::SidOutConfig config;
    config.active = device.active;
    config.id = device.id;
    config.name = usbSidDisplayName(device);
    config.port = device.port;
    config.model = std::string(usbSidKindKey(device.kind));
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
    config.scheduler.playOn =
        device.playOn <= usbSidSocketCount(device.kind) ? device.playOn : std::uint8_t{0};
    // Its defaults (#334), each as sockets: only one that can play as it stands.
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const UsbSidDefaultCheck check = checkUsbSidDefault(device, kind);
        if (!check.applies) {
            continue;
        }
        const std::size_t count = usbSidDefaultCount(kind);
        sidout::ChipSockets& sockets = config.scheduler.defaults.of(
            usbSidDefaultChip(kind) == UsbSidChip::Mos8580 ? sidout::SidModel::Mos8580
                                                           : sidout::SidModel::Mos6581,
            count);
        for (std::size_t sid = 0; sid < count; ++sid) {
            sockets[sid] = static_cast<std::uint8_t>(*check.sockets[sid]);
        }
    }
    config.scheduler.pitch = device.pitch == UsbSidPitch::Raw ? sidout::PitchMode::Raw
                                                              : sidout::PitchMode::Corrected;
    return config;
}

SidOutChoice chooseSidOut(const std::vector<UsbSidDeviceSettings>& devices, std::string_view preferred)
{
    SidOutChoice choice;
    const auto first = std::ranges::find_if(devices, &UsbSidDeviceSettings::active);
    if (first == devices.end()) {
        return choice;
    }
    auto driven = std::ranges::find_if(devices, [&](const UsbSidDeviceSettings& d) {
        return d.active && !preferred.empty() && d.id == preferred;
    });
    if (driven == devices.end()) {
        driven = first;
    }
    choice.config = sidOutConfigOf(*driven);
    // One entry per unit: the others' ports aren't this one's to take.
    for (const UsbSidDeviceSettings& device : devices) {
        if (device.id != driven->id && !device.port.empty()) {
            choice.config.taken.push_back(device.port);
        }
    }
    for (const UsbSidDeviceSettings& device : devices) {
        if (device.active && device.id != driven->id) {
            choice.notDriven.push_back(usbSidDisplayName(device));
        }
    }
    // The other ticked units' share: tunes with no choice go to the first ticked, and a
    // kind of tune to the unit of its default's first SID.
    sidout::SchedulerConfig& scheduler = choice.config.scheduler;
    scheduler.automaticUnit = first->id != driven->id ? first->id : std::string();
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const std::string& sid = driven->defaults[which][0];
        if (sid.empty() || usbSidDefaultSocket(*driven, sid)) {
            continue;
        }
        for (const UsbSidDeviceSettings& other : devices) {
            if (other.active && other.id != driven->id && usbSidDefaultSocket(other, sid)) {
                scheduler.defaultUnits[usbSidDefaultChip(kind) == UsbSidChip::Mos8580 ? 1 : 0]
                                      [usbSidDefaultCount(kind) - 1] = other.id;
                break;
            }
        }
    }
    return choice;
}

sidout::ChipSockets socketsOfChoice(const UsbSidDeviceSettings& device, std::span<const std::string> sids)
{
    sidout::ChipSockets sockets{sidout::noSocket, sidout::noSocket, sidout::noSocket};
    const std::size_t fitted = usbSidSocketCount(device.kind);
    const auto socketOf = [&](const std::string& id) -> std::uint8_t {
        for (std::size_t socket = 0; socket < fitted && !id.empty(); ++socket) {
            if (device.sids[socket].id == id && device.sockets[socket] != UsbSidChip::None) {
                return static_cast<std::uint8_t>(socket);
            }
        }
        return sidout::noSocket;
    };
    for (std::size_t chip = 0; chip < sids.size() && chip < sockets.size(); ++chip) {
        sockets[chip] = socketOf(sids[chip]);
    }
    if (sockets[0] == sidout::noSocket) {
        sockets.fill(sidout::noSocket);
    }
    return sockets;
}

std::vector<sidout::TuneChoice> sidOutTuneChoices(const UsbSidDeviceSettings& device,
                                                  const TuneOverrides* library, const Playlist* playlist,
                                                  std::optional<std::size_t> playingEntry)
{
    return sidOutTuneChoices(device, {}, library, playlist, playingEntry);
}

std::vector<sidout::TuneChoice> sidOutTuneChoices(const UsbSidDeviceSettings& device,
                                                  std::span<const UsbSidDeviceSettings> others,
                                                  const TuneOverrides* library, const Playlist* playlist,
                                                  std::optional<std::size_t> playingEntry)
{
    // By tune and subtune. The scheduler looks for its subtune first, then for 0, so a
    // choice for every subtune clears the less important ones of single subtunes.
    std::map<std::pair<std::uint32_t, std::uint32_t>, sidout::TuneChoice> chosen;
    const auto put = [&](std::uint32_t tune, std::uint32_t subtune, std::span<const std::string> sids) {
        if (sids.empty()) {
            return;
        }
        sidout::TuneChoice choice{tune, subtune, socketsOfChoice(device, sids), {}};
        if (choice.sockets[0] == sidout::noSocket) {
            // On another ticked unit, the tune goes there; on none, it falls back.
            const auto other = std::ranges::find_if(others, [&](const UsbSidDeviceSettings& d) {
                return socketsOfChoice(d, sids)[0] != sidout::noSocket;
            });
            if (other == others.end()) {
                return;
            }
            choice.unit = other->id;
        }
        if (subtune == 0) {
            std::erase_if(chosen, [&](const auto& item) { return item.first.first == tune; });
        }
        chosen[{tune, subtune}] = std::move(choice);
    };
    if (library != nullptr) {
        for (const auto& [md5, override] : library->tunes()) {
            const std::uint32_t tune = sidout::tuneTag(md5.hex());
            put(tune, 0, override.sids);
            for (const auto& [subtune, sids] : override.subtuneSids) {
                put(tune, subtune, sids);
            }
        }
    }
    if (playlist != nullptr) {
        const auto putEntry = [&](const PlaylistEntry& entry) {
            put(sidout::tuneTag(entry.md5.hex()), entry.subtune, entry.sids);
        };
        // Whole tunes first: an entry of one subtune goes before an entry of the whole tune.
        for (const bool whole : {true, false}) {
            for (const PlaylistEntry& entry : playlist->entries) {
                if ((entry.subtune == 0) == whole) {
                    putEntry(entry);
                }
            }
        }
        if (playingEntry && *playingEntry < playlist->entries.size()) {
            putEntry(playlist->entries[*playingEntry]);
        }
    }
    std::vector<sidout::TuneChoice> choices;
    choices.reserve(chosen.size());
    for (auto& [key, choice] : chosen) {
        choices.push_back(std::move(choice));
    }
    return choices;
}

} // namespace flipsid
