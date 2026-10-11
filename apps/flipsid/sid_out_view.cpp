// SPDX-License-Identifier: GPL-2.0-or-later

#include "sid_out_view.h"

#include "sid_out_config.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace flipsid {
namespace {

using sidout::SchedulerState;
using sidout::ServiceState;
using sidout::SidOutTestKind;
using sidout::SidOutTestState;

const char* kindName(UsbSidKind kind)
{
    switch (kind) {
    case UsbSidKind::HardSid4U: return "HardSID 4U";
    }
    return "USB SID";
}

const char* stateText(ServiceState state)
{
    switch (state) {
    case ServiceState::Inactive: return "";
    case ServiceState::NotConnected: return "Not connected";
    case ServiceState::Opening: return "Opening";
    case ServiceState::Ready: return "Ready";
    case ServiceState::Playing: return "Playing";
    case ServiceState::InUse: return "In use";
    case ServiceState::Failed: return "Failed";
    }
    return "";
}

// The service's reasons are fragments for its log ("another program has the unit").
std::string sentence(std::string text)
{
    if (!text.empty()) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
        if (text.back() != '.' && text.back() != '!' && text.back() != '?') {
            text += '.';
        }
    }
    return text;
}

const char* modelText(sidout::SidModel model)
{
    return model == sidout::SidModel::Mos6581   ? "6581"
           : model == sidout::SidModel::Mos8580 ? "8580"
                                                : "any model";
}

const char* chipText(UsbSidChip chip)
{
    return chip == UsbSidChip::Mos6581 ? "6581" : chip == UsbSidChip::Mos8580 ? "8580" : "-";
}

bool hasTune(const sidout::SchedulerStatus& scheduler)
{
    return scheduler.epoch != 0 && scheduler.state != SchedulerState::NoDevice
           && scheduler.state != SchedulerState::Idle;
}

} // namespace

std::string usbSidSocketsText(const UsbSidDeviceSettings& device)
{
    if (std::ranges::all_of(device.sockets, [](UsbSidChip chip) { return chip == UsbSidChip::None; })) {
        return "no socket set";
    }
    std::string text = "sockets";
    for (const UsbSidChip chip : device.sockets) {
        text += ' ';
        text += chipText(chip);
    }
    return text;
}

std::string usbSidSocketLabel(const UsbSidDeviceSettings& device, std::size_t socket)
{
    if (socket >= device.sockets.size()) {
        return {};
    }
    if (!device.sids[socket].name.empty()) {
        return device.sids[socket].name;
    }
    std::string label = "Socket " + std::to_string(socket + 1);
    if (device.sockets[socket] != UsbSidChip::None) {
        label += std::string(" (") + chipText(device.sockets[socket]) + ")";
    }
    return label;
}

std::string sidOutHealthLine(const sidout::SidOutStatus& status, double deviceHz)
{
    const sidout::SchedulerStatus& s = status.scheduler;
    char clock[80] = "Clock not measured yet";
    if (status.measuredSeconds >= 1.0) {
        std::snprintf(clock, sizeof(clock), "Clock %.1f Hz over %.0f s", status.measuredHz,
                      status.measuredSeconds);
    }
    const double queueMs =
        deviceHz > 0.0 ? static_cast<double>(s.queuedCycles) * 1000.0 / deviceHz : 0.0;
    char line[400];
    std::snprintf(line, sizeof(line),
                  "%s, queue %.0f ms, drift %lld cycles, trim %lld; writes %llu, late %llu, "
                  "underruns %llu, busy %llu, timeouts %llu, aborts %llu, dropped %llu, lost %llu",
                  clock, queueMs, static_cast<long long>(s.driftCycles),
                  static_cast<long long>(s.trimCycles),
                  static_cast<unsigned long long>(s.writesSent),
                  static_cast<unsigned long long>(s.lateWrites),
                  static_cast<unsigned long long>(s.underruns),
                  static_cast<unsigned long long>(s.busy),
                  static_cast<unsigned long long>(s.timeouts),
                  static_cast<unsigned long long>(s.aborts),
                  static_cast<unsigned long long>(s.droppedRecords + s.backlogOverflows),
                  static_cast<unsigned long long>(status.lostRecords));
    return line;
}

std::string sidOutPlanText(const sidout::SchedulerStatus& scheduler,
                           const UsbSidDeviceSettings* device)
{
    std::string text;
    if (!hasTune(scheduler)) {
        return text;
    }
    for (unsigned chip = 0; chip < scheduler.format.chips && chip < sidout::maxChips; ++chip) {
        const std::uint8_t socket = scheduler.plan.sockets[chip];
        text += chip == 0 ? "" : ", ";
        text += "SID " + std::to_string(chip + 1) + " (" + modelText(scheduler.format.models[chip]) + ") ";
        if (socket == sidout::noSocket) {
            text += "not played";
            continue;
        }
        text += "on socket " + std::to_string(socket + 1);
        if (device != nullptr && socket < device->sids.size() && !device->sids[socket].name.empty()) {
            text += ": " + device->sids[socket].name;
        }
    }
    return text;
}

std::string sidOutPlanWarning(const sidout::SchedulerStatus& scheduler)
{
    std::string text;
    if (!hasTune(scheduler)) {
        return text;
    }
    for (unsigned chip = 0; chip < scheduler.format.chips && chip < sidout::maxChips; ++chip) {
        const std::uint8_t socket = scheduler.plan.sockets[chip];
        const sidout::SidModel model = scheduler.format.models[chip];
        const std::string sid = "SID " + std::to_string(chip + 1);
        std::string part;
        if (socket == sidout::noSocket) {
            part = sid + " isn't played: no socket is left for it.";
        } else if (scheduler.plan.mismatch[chip]) {
            // A mismatch is between the two known models, so the socket holds the other.
            part = sid + " (" + modelText(model) + ") plays on the "
                   + (model == sidout::SidModel::Mos6581 ? "8580" : "6581") + " in socket "
                   + std::to_string(socket + 1) + ".";
        } else {
            continue;
        }
        text += text.empty() ? "HardSID: " : " ";
        text += part;
    }
    return text;
}

UsbSidRowText describeUsbSidRow(const UsbSidDeviceSettings& device, UsbSidRole role,
                                std::string_view driver, const sidout::SidOutStatus* status)
{
    UsbSidRowText row;
    const bool noSocket =
        std::ranges::all_of(device.sockets, [](UsbSidChip chip) { return chip == UsbSidChip::None; });
    std::string unit;
    if (status != nullptr) {
        // One unit at a time, so a unit that plays is busy for every entry.
        row.playing = status->state == ServiceState::Playing;
        if (role == UsbSidRole::Driven && status->id == device.id) {
            unit = status->unit;
        }
        const sidout::SidOutTestResult& test = status->test;
        if (test.state != SidOutTestState::None && test.id == device.id) {
            if (unit.empty()) {
                unit = test.unit;
            }
            const std::string what = test.kind == SidOutTestKind::Tone
                                         ? "Socket " + std::to_string(test.socket + 1) + " test"
                                         : std::string("Test");
            row.testRunning = test.state == SidOutTestState::Running;
            row.testFailed = test.state == SidOutTestState::Failed;
            if (row.testRunning) {
                row.test = what + (test.kind == SidOutTestKind::Tone ? ": playing a tone..."
                                                                     : ": reading the status...");
            } else if (row.testFailed) {
                row.test = what + " failed" + (test.message.empty() ? "." : ": " + test.message + ".");
            } else if (test.kind == SidOutTestKind::Tone) {
                row.test = what + ": the tone was sent, and the silence after it.";
            } else {
                row.test = what + ": the unit answers.";
            }
        }
    }
    row.facts = unit.empty() ? std::string(kindName(device.kind)) : unit;
    row.facts += ", " + usbSidSocketsText(device);

    if (role == UsbSidRole::Waiting) {
        row.state = "Waiting";
        row.warnings.push_back("One unit plays at a time: " + std::string(driver)
                               + " has it. Untick that one to play through this entry.");
    } else if (role == UsbSidRole::Driven && status != nullptr && status->id == device.id) {
        // (Until the service has taken a change of entry, its status is the old one's.)
        row.state = stateText(status->state);
        row.problem = status->state == ServiceState::Failed || status->state == ServiceState::InUse;
        row.message = sentence(status->message);
        const sidout::SchedulerStatus& scheduler = status->scheduler;
        const bool open = status->state == ServiceState::Ready
                          || status->state == ServiceState::Playing;
        if (open && hasTune(scheduler)) {
            row.plan = sidOutPlanText(scheduler, &device);
            for (unsigned chip = 0; chip < scheduler.format.chips && chip < sidout::maxChips; ++chip) {
                const std::uint8_t socket = scheduler.plan.sockets[chip];
                if (socket == sidout::noSocket) {
                    row.warnings.push_back("SID " + std::to_string(chip + 1)
                                           + " has no socket to play on and isn't heard.");
                } else if (scheduler.plan.mismatch[chip] && socket < device.sockets.size()) {
                    row.warnings.push_back("SID " + std::to_string(chip + 1) + " is a "
                                           + modelText(scheduler.format.models[chip])
                                           + " in the tune, and plays on the "
                                           + chipText(device.sockets[socket]) + " in socket "
                                           + std::to_string(socket + 1) + ".");
                }
            }
        }
        if (status->state == ServiceState::Playing) {
            row.health = sidOutHealthLine(*status, sidOutConfigOf(device).scheduler.deviceHz);
        }
    }
    if (noSocket && !(role == UsbSidRole::Driven && row.problem)) {
        row.warnings.push_back("No socket has a chip set, so it can't play: Edit sets them.");
    }
    return row;
}

bool finishUsbSidDevices(std::vector<UsbSidDeviceSettings>& devices,
                         const std::vector<std::string>& taken, unsigned (*random)())
{
    // Entries and installed SIDs share one space of ids, with the other list's.
    const auto used = [&](std::string_view id) {
        return std::ranges::find(taken, id) != taken.end()
               || std::ranges::any_of(devices, [&](const UsbSidDeviceSettings& other) {
                      return other.id == id
                             || std::ranges::find(other.sids, id, &UsbSidInstalled::id)
                                    != other.sids.end();
                  });
    };
    const auto give = [&](std::string& id) {
        while (id.empty()) {
            char candidate[9];
            std::snprintf(candidate, sizeof(candidate), "%08x", random());
            if (!used(candidate)) {
                id = candidate;
            }
        }
    };
    bool changed = false;
    for (UsbSidDeviceSettings& device : devices) {
        const std::int32_t ppm = std::clamp(device.clockPpm, -maxUsbSidClockPpm, maxUsbSidClockPpm);
        changed = changed || ppm != device.clockPpm || device.id.empty();
        device.clockPpm = ppm;
        give(device.id);
        for (std::size_t socket = 0; socket < device.sockets.size(); ++socket) {
            if (device.sockets[socket] != UsbSidChip::None && device.sids[socket].id.empty()) {
                give(device.sids[socket].id);
                changed = true;
            }
        }
    }
    return changed;
}

} // namespace flipsid
