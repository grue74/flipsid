// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "sid_out_view.h"

#include "sid_out_config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>

namespace flipsid {
namespace {

using sidout::SchedulerState;
using sidout::ServiceState;
using sidout::SidOutTestKind;
using sidout::SidOutTestState;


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

const char* deviceResultText(sidout::DeviceResult result)
{
    switch (result) {
    case sidout::DeviceResult::Ok: return "ok";
    case sidout::DeviceResult::Busy: return "busy";
    case sidout::DeviceResult::Timeout: return "timeout";
    case sidout::DeviceResult::Gone: return "gone";
    case sidout::DeviceResult::InUse: return "in use";
    case sidout::DeviceResult::Failed: return "failed";
    case sidout::DeviceResult::NotOpen: return "not open";
    }
    return "";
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
    const std::size_t count = usbSidSocketCount(device.kind);
    std::string text = count == 1 ? "socket" : "sockets";
    for (std::size_t socket = 0; socket < count; ++socket) {
        text += ' ';
        text += chipText(device.sockets[socket]);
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

std::vector<ui::NamedSid> namedSids(const std::vector<UsbSidDeviceSettings>& devices,
                                    const std::vector<UsbSidSpare>& spares)
{
    std::vector<ui::NamedSid> sids;
    const auto chipNumber = [](UsbSidChip chip) -> std::uint16_t { return chip == UsbSidChip::Mos8580 ? 8580 : 6581; };
    for (const UsbSidDeviceSettings& device : devices) {
        for (std::size_t socket = 0; socket < usbSidSocketCount(device.kind); ++socket) {
            const UsbSidInstalled& sid = device.sids[socket];
            if (device.sockets[socket] == UsbSidChip::None || sid.id.empty()) {
                continue;
            }
            ui::NamedSid named;
            named.id = sid.id;
            named.name = sid.name;
            named.chip = chipNumber(device.sockets[socket]);
            named.unitId = device.id;
            named.place = usbSidDisplayName(device) + ", socket " + std::to_string(socket + 1);
            named.label = sid.name.empty() ? std::to_string(named.chip) + " (" + named.place + ")" : sid.name;
            named.notes = sid.notes;
            sids.push_back(std::move(named));
        }
    }
    for (const UsbSidSpare& spare : spares) {
        ui::NamedSid named;
        named.id = spare.sid.id;
        named.name = spare.sid.name;
        named.chip = chipNumber(spare.chip);
        named.place = "Not fitted";
        named.label = spare.sid.name.empty() ? std::to_string(named.chip) + " (not fitted)" : spare.sid.name;
        named.notes = spare.sid.notes;
        sids.push_back(std::move(named));
    }
    return sids;
}

std::string usbSidSocketShort(UsbSidChip chip, std::size_t socket)
{
    return std::string(chip == UsbSidChip::None ? "no chip" : chipText(chip)) + " (Socket "
           + std::to_string(socket + 1) + ")";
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

UsbSidCalibrationText describeCalibration(const sidout::SidOutTestResult& test)
{
    UsbSidCalibrationText out;
    if (test.kind != SidOutTestKind::Calibrate || test.state == SidOutTestState::None) {
        return out;
    }
    const sidout::SidOutCalibration& run = test.calibration;
    const sidout::ClockEstimate& estimate = run.estimate;
    // A bound is a promise, so it is rounded up.
    const double bound = std::ceil(estimate.boundPpm);
    // "46 ppm slow" reads plainer than a signed figure.
    const long rounded = std::lround(estimate.ppm);
    char offset[48];
    std::snprintf(offset, sizeof(offset), "%ld ppm %s", std::labs(rounded),
                  rounded < 0 ? "slow" : rounded > 0 ? "fast" : "off");
    char text[320];
    if (test.state == SidOutTestState::Running) {
        out.running = true;
        out.progress = run.totalSeconds > 0.0
                           ? static_cast<float>(std::clamp(run.sentSeconds / run.totalSeconds, 0.0, 1.0))
                           : 0.0f;
        if (estimate.valid) {
            std::snprintf(text, sizeof(text),
                          "Measuring the clock: %.0f of %.0f s. So far: %s (±%.0f ppm).",
                          run.sentSeconds, run.totalSeconds, offset, bound);
        } else {
            std::snprintf(text, sizeof(text), "Measuring the clock: %.0f of %.0f s.",
                          run.sentSeconds, run.totalSeconds);
        }
        out.text = text;
        return out;
    }
    if (run.cancelled) {
        out.text = "Clock measurement cancelled: nothing to store.";
        return out;
    }
    if (test.state == SidOutTestState::Failed || !estimate.valid) {
        out.failed = true;
        out.text = "Clock measurement failed"
                   + (test.message.empty() ? std::string(".") : ": " + test.message + ".");
        return out;
    }
    const char* stalls = run.restarts != 0 ? " The computer fell behind during the run, and "
                                             "the timing started over from there."
                                           : "";
    if (std::fabs(estimate.ppm) + estimate.boundPpm > static_cast<double>(maxUsbSidClockPpm)) {
        // Not a crystal's offset: something else was measured.
        out.failed = true;
        std::snprintf(text, sizeof(text),
                      "The unit's clock measured %s (±%.0f ppm): outside the %d ppm a "
                      "clock offset can be, so it isn't offered.%s",
                      offset, bound, maxUsbSidClockPpm, stalls);
    } else if (!sidout::calibrationStorable(estimate)) {
        std::snprintf(text, sizeof(text),
                      "The unit's clock measured %s, but only to ±%.0f ppm: too rough "
                      "to store (±%.0f ppm or better is). Measure again.%s",
                      offset, bound, sidout::calibrationMaxBoundPpm, stalls);
    } else {
        out.offer = static_cast<std::int32_t>(std::lround(estimate.ppm));
        std::snprintf(text, sizeof(text),
                      "The unit's clock runs %s (±%.0f ppm), timed over %.0f s against "
                      "this computer's clock.%s",
                      offset, bound, estimate.seconds, stalls);
    }
    out.text = text;
    return out;
}

std::string sidOutLossNotice(const sidout::SidOutStatus& status, bool paused)
{
    std::string text;
    switch (status.state) {
    case ServiceState::NotConnected:
        text = "HardSID unplugged: plug it in again, or switch it off if a note still sounds.";
        break;
    case ServiceState::InUse:
        text = "HardSID lost: " + (status.message.empty() ? std::string("another program has the unit")
                                                          : status.message) + ".";
        break;
    case ServiceState::Failed:
        text = "HardSID failed: " + (status.message.empty() ? std::string("no reason given")
                                                            : status.message) + ".";
        break;
    case ServiceState::Inactive:
    case ServiceState::Opening:
    case ServiceState::Ready:
    case ServiceState::Playing:
        // The service was quicker than the status bar.
        return "HardSID: the unit dropped out and is being opened again.";
    }
    if (paused) {
        text += " Paused: nothing else plays the tune.";
    }
    return text;
}

std::string sidOutBackNotice(bool resumed)
{
    return resumed ? "HardSID connected again: playing on." : "HardSID connected again.";
}

bool pauseOnSidOutLoss(bool playing, bool localAudible, bool ultimateActive)
{
    return playing && !localAudible && !ultimateActive;
}

SidOutLossPolicy::Action SidOutLossPolicy::update(const sidout::SidOutStatus& status, bool active,
                                                  bool playing, bool paused, bool localAudible,
                                                  bool ultimateActive)
{
    Action action;
    // The player takes a pause a moment after it was asked for.
    if (pause_ == Pause::Asked && !playing) {
        pause_ = paused ? Pause::Held : Pause::None;
    } else if (pause_ == Pause::Held && !paused) {
        pause_ = Pause::None;
    }
    const bool open = status.state == ServiceState::Ready || status.state == ServiceState::Playing;
    if (status.losses != losses_) {
        losses_ = status.losses;
        lost_ = !open;
        // (A loss while this policy's pause holds: there is nothing more to pause.)
        action.pause = !open && pauseOnSidOutLoss(playing, localAudible, ultimateActive);
        if (action.pause) {
            pause_ = Pause::Asked;
        }
        action.notice = sidOutLossNotice(status, action.pause || pause_ == Pause::Held);
    } else if (!active) {
        lost_ = false;
        pause_ = Pause::None;
    } else if (lost_ && open) {
        lost_ = false;
        action.resume = pause_ == Pause::Held;
        pause_ = Pause::None;
        action.notice = sidOutBackNotice(action.resume);
    }
    return action;
}

UsbSidRowText describeUsbSidRow(const UsbSidDeviceSettings& device, UsbSidRole role,
                                std::string_view driver, const sidout::SidOutStatus* status,
                                std::chrono::nanoseconds sinceTest)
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
            row.setupHelp = row.testFailed && test.openRefused;
            row.bandwidthHelp = row.setupHelp && test.noBandwidth;
            // The row's note is the same without its full stop: more follows the state.
            std::string said;
            if (test.kind == SidOutTestKind::Calibrate) {
                // The editor has the progress bar and the offer; the row says the same.
                row.calibration = describeCalibration(test);
                row.test = row.calibration.text;
                row.testFailed = row.calibration.failed;
            } else if (row.testRunning) {
                said = what + (test.kind == SidOutTestKind::Tone ? ": playing a tone"
                                                                 : ": reading the status");
                row.test = said + "...";
                row.testNote = said + "\xE2\x80\xA6"; // ellipsis
            } else {
                if (row.testFailed) {
                    said = what + " failed" + (test.message.empty() ? "" : ": " + test.message);
                } else if (test.kind == SidOutTestKind::Tone) {
                    said = what + ": the tone was sent, and the silence after it";
                } else {
                    said = what + ": the unit answers";
                }
                row.test = said + ".";
                if (sinceTest < usbSidTestNoteTime) {
                    row.testNote = said;
                }
            }
        }
    }
    row.facts = unit.empty() ? std::string(usbSidKindLabel(device.kind)) : unit;
    row.facts += ", " + usbSidSocketsText(device);
    // (What "Play on" is set to is on the row's buttons.)
    if (device.playOn >= 1 && device.playOn <= device.sockets.size()
        && device.sockets[device.playOn - 1] == UsbSidChip::None) {
        row.warnings.push_back("Play on is set to socket " + std::to_string(device.playOn)
                               + ", which has no chip: the automatic choice plays.");
    }
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const UsbSidDefaultCheck check =
            checkUsbSidDefault(device, static_cast<UsbSidDefaultCase>(which));
        // A chosen SID that isn't fitted is the automatic choice, as SID Chips shows it
        // (#420): nothing to warn of.
        if (check.problem && !check.notFitted) {
            row.warnings.push_back("Default for " + check.note);
        }
    }

    if (role == UsbSidRole::Waiting) {
        // Ticked too (#315, part 2): it plays the tunes on its SIDs, one unit at a time.
        row.state = "Standing by";
        row.plan = "Plays the tunes set to its SIDs; " + std::string(driver) + " plays now.";
    } else if (role == UsbSidRole::Driven && status != nullptr && status->id == device.id) {
        // (Until the service has taken a change of entry, its status is the old one's.)
        // (Seen only if the sleep is called off, or by the debug action.)
        row.state = status->suspended ? "Asleep" : stateText(status->state);
        row.problem = status->state == ServiceState::Failed || status->state == ServiceState::InUse;
        row.message = sentence(status->message);
        if (status->state == ServiceState::Failed && status->openRefused) {
            row.setupHelp = true;
            row.bandwidthHelp = status->noBandwidth;
        }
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
    }
    if (noSocket && !(role == UsbSidRole::Driven && row.problem)) {
        row.warnings.push_back("No socket has a chip set, so it can't play: Edit sets them.");
    }
    if (row.setupHelp && row.state.empty()) {
        // An unticked entry's refused test (#419). Its reason stays after the Fix button
        // when the test's note is gone (user request, 2026-10-27: "Access refused" said
        // the wrong thing of a Windows unit with no driver).
        row.state = "Failed";
        if (row.message.empty() && status != nullptr) {
            row.message = sentence(status->test.message);
        }
    }
    return row;
}

std::vector<UsbSidDebugValue> describeUsbSidDebug(const UsbSidDeviceSettings& device,
                                                  UsbSidRole role, std::string_view driver,
                                                  const sidout::SidOutStatus* status)
{
    const UsbSidRowText row = describeUsbSidRow(device, role, driver, status);
    const sidout::SchedulerConfig config = sidOutConfigOf(device).scheduler;
    // (Until the service has taken a change of entry, its status is the old one's.)
    const bool mine = role == UsbSidRole::Driven && status != nullptr && status->id == device.id;
    const bool open = mine && (status->state == ServiceState::Ready
                               || status->state == ServiceState::Playing);
    const sidout::SchedulerStatus scheduler = mine ? status->scheduler : sidout::SchedulerStatus{};
    const bool tune = open && hasTune(scheduler);

    std::vector<UsbSidDebugValue> values;
    values.reserve(48);
    const auto add = [&](const char* name, std::string value) {
        values.push_back({name, value.empty() ? std::string(usbSidDebugNone) : std::move(value)});
    };
    const auto fixed = [](double value, int decimals, const char* unit) {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.*f %s", decimals, value, unit);
        return std::string(buffer);
    };
    const auto ppm = [](double value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%+.0f ppm", value);
        return std::string(buffer);
    };
    // Empty, and so "none", where the service has nothing to say of this entry.
    const auto count = [&](bool known, std::uint64_t value) {
        return known ? std::to_string(value) : std::string();
    };
    const auto yesNo = [&](bool known, bool value) {
        return known ? std::string(value ? "yes" : "no") : std::string();
    };

    add("State", row.state.empty() ? "Off" : row.state);
    add("Message", row.message);
    // As the row's facts have it: the driven unit, or the one a test of this entry found.
    add("Unit", mine && !status->unit.empty()                              ? status->unit
                : status != nullptr && status->test.state != SidOutTestState::None
                      && status->test.id == device.id                      ? status->test.unit
                                                                           : std::string());
    // "6581 6581 - 8580": the name says what they are.
    std::string sockets = usbSidSocketsText(device);
    if (sockets.starts_with("sockets ")) {
        sockets.erase(0, 8);
    }
    add("Sockets", std::move(sockets));
    add("Play on", device.playOn >= 1 && device.playOn <= device.sockets.size()
                       ? "socket " + std::to_string(device.playOn)
                       : std::string("automatic"));
    add("Pitch", config.pitch == sidout::PitchMode::Corrected ? "corrected" : "raw registers");
    add("Clock offset set", ppm(static_cast<double>(device.clockPpm)));
    add("Clock set", fixed(config.deviceHz, 1, "Hz"));
    const bool measured = open && status->measuredSeconds >= 1.0;
    add("Clock measured", measured ? fixed(status->measuredHz, 1, "Hz")
                          : open   ? std::string("not measured yet")
                                   : std::string());
    add("Measured over", measured ? fixed(status->measuredSeconds, 0, "s") : std::string());
    add("Measured offset",
        measured ? ppm((status->measuredHz / sidout::defaultDeviceHz - 1.0) * 1e6)
                 : std::string());

    add("Scheduler", mine ? schedulerStateName(scheduler.state) : "");
    add("Gate", open ? (scheduler.running ? "running" : "shut") : "");
    add("Epoch", count(open, scheduler.epoch));
    add("Tune clock", tune ? fixed(scheduler.format.clockMilliHz / 1000.0, 3, "Hz") : std::string());
    for (unsigned chip = 0; chip < sidout::maxChips; ++chip) {
        static constexpr const char* names[] = {"SID 1", "SID 2", "SID 3"};
        static_assert(std::size(names) == sidout::maxChips);
        std::string where;
        if (tune && chip < scheduler.format.chips) {
            const std::uint8_t socket = scheduler.plan.sockets[chip];
            where = modelText(scheduler.format.models[chip]);
            if (socket == sidout::noSocket) {
                where += ", not played";
            } else {
                where += " on socket " + std::to_string(socket + 1);
                if (socket < device.sids.size() && !device.sids[socket].name.empty()) {
                    where += ": " + device.sids[socket].name;
                }
            }
        }
        add(names[chip], std::move(where));
    }
    add("Queue", open && config.deviceHz > 0.0
                     ? fixed(static_cast<double>(scheduler.queuedCycles) * 1000.0 / config.deviceHz,
                             0, "ms")
                     : std::string());
    add("Backlog", open ? std::to_string(scheduler.backlog) + " records" : std::string());
    add("Unsent", open ? std::to_string(scheduler.unsentOps) + " ops" : std::string());
    add("Drift", open ? std::to_string(scheduler.driftCycles) + " cycles"
                      : std::string());
    add("Trim", open ? std::to_string(scheduler.trimCycles) + " cycles"
                     : std::string());
    add("Latency", open ? fixed(static_cast<double>(scheduler.latencyNs) / 1e6, 0, "ms")
                        : std::string());

    // The counters outlive the unit: after a loss they say what led to it.
    add("Writes", count(mine, scheduler.writesSent));
    add("Late", count(mine, scheduler.lateWrites));
    add("Underruns", count(mine, scheduler.underruns));
    add("Busy", count(mine, scheduler.busy));
    add("Timeouts", count(mine, scheduler.timeouts));
    add("Aborts", count(mine, scheduler.aborts));
    add("Dropped", count(mine, scheduler.droppedRecords));
    add("Backlog overflows", count(mine, scheduler.backlogOverflows));
    add("Lost", count(mine, mine ? status->lostRecords : 0));
    add("Silences", count(mine, scheduler.silences));
    add("Resets", count(mine, scheduler.resets));
    add("Resets skipped", count(mine, scheduler.resetsSkipped));
    add("Primes", count(mine, scheduler.primes));
    add("Device result", mine ? deviceResultText(scheduler.deviceResult) : "");
    add("Wedged", yesNo(mine, scheduler.wedged));
    add("Stale clock", yesNo(mine, scheduler.staleClock));
    add("Opens", count(mine, mine ? status->opens : 0));
    add("Losses", count(mine, mine ? status->losses : 0));
    add("Asleep", yesNo(mine, mine && status->suspended));
    add("Test", row.test);
    return values;
}

std::optional<UsbSidDebugRefresh::TimePoint> UsbSidDebugRefresh::update(bool stale, TimePoint now)
{
    if (at_ && now >= *at_) {
        at_.reset();
    }
    if (!stale || at_) {
        return std::nullopt;
    }
    at_ = now + usbSidDebugRefreshTime;
    return at_;
}

UsbSidStatusItem describeUsbSidStatus(const UsbSidDeviceSettings& device, UsbSidRole role,
                                      std::string_view driver,
                                      const sidout::SidOutStatus* status)
{
    UsbSidStatusItem item;
    if (role == UsbSidRole::Off) {
        return item;
    }
    const std::string name = usbSidDisplayName(device);
    constexpr const char* menuHint = "Click to choose the SID that plays.";
    const auto state = [&](const char* what, std::string why) {
        item.text = name + ": " + what;
        item.tooltip = std::move(why);
        item.tooltip += item.tooltip.empty() ? "" : "\n";
        item.tooltip += menuHint;
    };
    if (role == UsbSidRole::Waiting) {
        state("standing by", "Plays the tunes set to its SIDs; " + std::string(driver) + " plays now.");
        return item;
    }
    // (Until the service has taken a change of entry, its status is the old one's.)
    if (status == nullptr || status->id != device.id) {
        state("opening", {});
        return item;
    }
    if (status->suspended) {
        state("asleep", "The unit is closed for the computer's sleep.");
        return item;
    }
    switch (status->state) {
    case ServiceState::NotConnected:
        item.warning = true;
        state("not connected", sentence(status->message));
        return item;
    case ServiceState::Inactive:
    case ServiceState::Opening:
        state("opening", sentence(status->message));
        return item;
    case ServiceState::InUse:
        item.problem = true;
        state("in use", sentence(status->message));
        return item;
    case ServiceState::Failed:
        item.problem = true;
        state("failed", sentence(status->message));
        return item;
    case ServiceState::Ready:
    case ServiceState::Playing:
        break;
    }
    const sidout::SchedulerStatus& scheduler = status->scheduler;
    const unsigned chips = std::min<unsigned>(scheduler.format.chips, sidout::maxChips);
    if (!hasTune(scheduler) || chips == 0 || !scheduler.plan.plays()) {
        state("ready", "No tune plays on the unit.");
        return item;
    }

    // What is said is the chip that is really in the socket, not the tune's.
    const sidout::SocketPlan& plan = scheduler.plan;
    std::vector<std::string> models;
    std::string sockets;
    std::string notPlayed;
    unsigned placed = 0;
    std::uint8_t only = sidout::noSocket;
    for (unsigned chip = 0; chip < chips; ++chip) {
        const std::uint8_t socket = plan.sockets[chip];
        const std::string sid = chips > 1 ? "SID " + std::to_string(chip + 1) + ": " : std::string();
        item.tooltip += item.tooltip.empty() ? "" : "\n";
        if (socket >= device.sockets.size()) {
            notPlayed += ", SID " + std::to_string(chip + 1) + " not played";
            item.tooltip += "SID " + std::to_string(chip + 1)
                            + " isn't played: no socket is left for it.";
            item.warning = true;
            continue;
        }
        const char* fitted = chipText(device.sockets[socket]);
        models.emplace_back(fitted);
        sockets += (placed == 0 ? "" : "+") + std::to_string(socket + 1);
        only = socket;
        ++placed;
        item.tooltip += sid + fitted + " in socket " + std::to_string(socket + 1);
        if (!device.sids[socket].name.empty()) {
            item.tooltip += ", " + device.sids[socket].name;
        }
        const sidout::SidModel asked = scheduler.format.models[chip];
        const bool other = asked != sidout::SidModel::Unknown && modelText(asked) != std::string_view(fitted);
        const bool chosen = (chip == 0 && plan.playOn) || plan.chosen[chip];
        const bool byDefault = !chosen && plan.byDefault[chip];
        if (plan.chosen[chip]) {
            // Chosen for the tune (#315): the other model too is on purpose.
            item.tooltip += other ? std::string(" (chosen for the tune; its chip is the ") + modelText(asked) + ")"
                                  : std::string(" (chosen for the tune)");
        } else if (other && chosen) {
            // The user's own choice: said, and no warning.
            item.tooltip += std::string(" (your choice; the tune's chip is the ") + modelText(asked) + ")";
        } else if (other && byDefault) {
            // Likewise for a default of the other model: it was set on purpose.
            item.tooltip += std::string(" (your default; the tune's chip is the ") + modelText(asked) + ")";
        } else if (byDefault) {
            item.tooltip += " (your default)";
        } else if (other) {
            item.tooltip += std::string(" (the tune's chip is the ") + modelText(asked)
                            + ", and none is free)";
            item.warning = true;
        } else if (chosen) {
            item.tooltip += " (your choice)";
        }
    }
    const bool alike = std::ranges::all_of(models, [&](const std::string& m) { return m == models[0]; });
    for (std::size_t i = 0; i < models.size() && (i == 0 || !alike); ++i) {
        item.text += (i == 0 ? "" : " + ") + models[i];
    }
    item.text += " on " + name + (placed > 1 ? " sockets " : " socket ") + sockets;
    // One SID's name fits on the bar; several are the tooltip's.
    if (placed == 1 && chips == 1 && !device.sids[only].name.empty()) {
        item.text += " (" + device.sids[only].name + ")";
    }
    item.text += notPlayed;
    // The on-the-fly switch (#315): not saved, so the bar says it is in force.
    if (device.playOn >= 1 && plan.playOn) {
        item.text += " \xE2\x80\x94 switched";
        item.tooltip += "\nSwitched for this session: until changed or flipSID quits. The menu "
                        "can save it for the tune.";
    }
    if (plan.playOnIgnored && device.playOn >= 1) {
        item.tooltip += "\nPlay on is set to socket " + std::to_string(device.playOn)
                        + ", which has no chip: the automatic choice plays.";
    }
    item.tooltip += std::string("\n") + menuHint;
    item.plays = true;
    return item;
}

std::vector<UsbSidPlayOnChoice> usbSidPlayOnChoices(const UsbSidDeviceSettings& device)
{
    std::vector<UsbSidPlayOnChoice> choices;
    const bool automatic = device.playOn < 1 || device.playOn > device.sockets.size();
    choices.push_back({0, "Automatic", "Auto",
                       "Automatic: each SID of a tune plays on a chip of its own model when "
                       "one is free, or on the SIDs set as this device's defaults (Edit).",
                       automatic});
    for (std::size_t socket = 0; socket < device.sockets.size(); ++socket) {
        const auto playOn = static_cast<std::uint8_t>(socket + 1);
        const bool current = device.playOn == playOn;
        const std::string number = std::to_string(socket + 1);
        std::string label = "Socket " + number + ": ";
        std::string button = usbSidSocketShort(device.sockets[socket], socket);
        std::string tooltip;
        if (device.sockets[socket] == UsbSidChip::None) {
            if (!current) {
                continue;
            }
            label += "no chip (the automatic choice plays)";
            tooltip = "Socket " + number + " has no chip any more, so the automatic choice plays.";
        } else {
            const char* chip = chipText(device.sockets[socket]);
            label += chip;
            if (!device.sids[socket].name.empty()) {
                label += ", " + device.sids[socket].name;
                tooltip = device.sids[socket].name + "\n";
            }
            tooltip += std::string("Every tune plays on the ") + chip + " in socket " + number
                       + ", whatever the tune's chip. Of a 2SID or 3SID tune this is the first "
                         "SID.";
        }
        choices.push_back({playOn, std::move(label), std::move(button), std::move(tooltip), current});
    }
    return choices;
}

std::string usbSidDefaultsText(const UsbSidDeviceSettings& device)
{
    std::string text;
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        const auto kind = static_cast<UsbSidDefaultCase>(which);
        const UsbSidDefaultCheck check = checkUsbSidDefault(device, kind);
        if (!check.applies) {
            continue;
        }
        // "2SID 6581 tunes" without its last word.
        std::string label(usbSidDefaultLabel(kind));
        label.resize(label.size() - std::string_view(" tunes").size());
        const std::size_t count = usbSidDefaultCount(kind);
        text += text.empty() ? "defaults: " : "; ";
        text += label + (count > 1 ? " on sockets " : " on socket ");
        for (std::size_t sid = 0; sid < count; ++sid) {
            text += (sid == 0 ? "" : "+") + std::to_string(*check.sockets[sid] + 1);
        }
    }
    return text.empty() ? std::string("no defaults") : text;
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
        // A default set while its SID had no id yet names the socket: now by the id.
        for (UsbSidDefault& chosen : device.defaults) {
            for (std::string& sid : chosen) {
                if (sid.starts_with('#')) {
                    const std::optional<std::size_t> socket = usbSidDefaultSocket(device, sid);
                    sid = socket ? device.sids[*socket].id : std::string();
                    changed = true;
                }
            }
        }
    }
    return changed;
}

void keepUsbSidCollection(const std::vector<UsbSidDeviceSettings>& before,
                          std::vector<UsbSidDeviceSettings>& devices, std::vector<UsbSidSpare>& spares)
{
    const auto heldBefore = [&](const std::string& device, std::size_t socket, const std::string& id) {
        const auto old = std::ranges::find(before, device, &UsbSidDeviceSettings::id);
        return old != before.end() && old->sockets[socket] != UsbSidChip::None && old->sids[socket].id == id;
    };
    // A SID in two sockets: where it was just put wins.
    std::map<std::string, std::vector<std::pair<std::size_t, std::size_t>>> fitted;
    for (std::size_t d = 0; d < devices.size(); ++d) {
        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
            if (devices[d].sockets[socket] != UsbSidChip::None && !devices[d].sids[socket].id.empty()) {
                fitted[devices[d].sids[socket].id].emplace_back(d, socket);
            }
        }
    }
    for (auto& [id, places] : fitted) {
        if (places.size() < 2) {
            continue;
        }
        const auto fresh = std::ranges::find_if(places, [&](const auto& place) {
            return !heldBefore(devices[place.first].id, place.second, id);
        });
        const auto keep = fresh != places.end() ? *fresh : places.front();
        for (const auto& [d, socket] : places) {
            if (std::pair(d, socket) != keep) {
                devices[d].sockets[socket] = UsbSidChip::None;
                devices[d].sids[socket] = {};
            }
        }
        places = {keep};
    }
    // A SID kept in a socket that is "not used" now: out of it, to the spares below.
    std::vector<UsbSidSpare> out;
    for (UsbSidDeviceSettings& device : devices) {
        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
            if (device.sockets[socket] == UsbSidChip::None && !device.sids[socket].id.empty()) {
                out.push_back({device.sids[socket], UsbSidChip::Mos6581});
                device.sids[socket] = {};
            }
        }
    }
    std::erase_if(spares, [&](const UsbSidSpare& spare) { return fitted.contains(spare.sid.id); });
    const auto known = [&](const std::string& id) {
        return fitted.contains(id)
               || std::ranges::any_of(spares, [&](const UsbSidSpare& spare) { return spare.sid.id == id; });
    };
    for (const UsbSidDeviceSettings& device : before) {
        for (std::size_t socket = 0; socket < usbSidSockets; ++socket) {
            const UsbSidInstalled& sid = device.sids[socket];
            if (device.sockets[socket] != UsbSidChip::None && !sid.id.empty() && !known(sid.id)) {
                // Its name and notes as the change left them, when it had them.
                const auto now = std::ranges::find(out, sid.id, [](const UsbSidSpare& o) { return o.sid.id; });
                spares.push_back({now != out.end() ? now->sid : sid, device.sockets[socket]});
            }
        }
    }
    for (const UsbSidSpare& spare : out) {
        if (!known(spare.sid.id)) {
            spares.push_back(spare);
        }
    }
}

} // namespace flipsid
