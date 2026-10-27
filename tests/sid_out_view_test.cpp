// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What a HardSID entry's row on the Output tab says (apps/flipsid/sid_out_view.h), from
// the entry and a SID-out status made by hand. No service, no window.

#include "sid_out_config.h"
#include "sid_out_view.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using sidout::SchedulerState;
using sidout::ServiceState;
using sidout::SidModel;
using sidout::SidOutStatus;
using sidout::SidOutTestKind;
using sidout::SidOutTestState;

UsbSidDeviceSettings unit()
{
    UsbSidDeviceSettings device;
    device.id = "cafe0001";
    device.name = "4U 6581";
    device.active = true;
    device.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    return device;
}

// The service playing a 2SID tune through unit(): a 6581 and an 8580 on sockets 1 and 2.
SidOutStatus playing()
{
    SidOutStatus status;
    status.state = ServiceState::Playing;
    status.id = "cafe0001";
    status.unit = "HardSID 4U, USB 0-1.2";
    status.scheduler.state = SchedulerState::Playing;
    status.scheduler.epoch = 3;
    status.scheduler.format.chips = 2;
    status.scheduler.format.models = {SidModel::Mos6581, SidModel::Mos8580, SidModel::Unknown};
    status.scheduler.plan.sockets = {0, 1, sidout::noSocket};
    status.scheduler.plan.mismatch = {false, true, false};
    status.scheduler.plan.placed = 2;
    status.scheduler.queuedCycles = 98'000;
    status.scheduler.driftCycles = -120;
    status.scheduler.trimCycles = 4;
    status.scheduler.writesSent = 123'456;
    status.scheduler.lateWrites = 2;
    status.scheduler.underruns = 1;
    status.scheduler.busy = 3;
    status.scheduler.timeouts = 5;
    status.scheduler.aborts = 6;
    status.scheduler.droppedRecords = 7;
    status.scheduler.backlogOverflows = 1;
    status.lostRecords = 9;
    status.measuredHz = 999'718.25;
    status.measuredSeconds = 42.4;
    return status;
}

TEST_CASE("sid out view: the facts line names the unit once it was found, and the sockets")
{
    UsbSidDeviceSettings device = unit();
    CHECK(usbSidSocketsText(device) == "sockets 6581 6581 - 8580");
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, nullptr).facts
          == "HardSID 4U, sockets 6581 6581 - 8580");
    const SidOutStatus status = playing();
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, {}, &status).facts
          == "HardSID 4U, USB 0-1.2, sockets 6581 6581 - 8580");
    // Another entry's unit isn't this one's to name.
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).facts
          == "HardSID 4U, sockets 6581 6581 - 8580");

    // A new entry: nothing set, and the row says what that means.
    UsbSidDeviceSettings fresh;
    fresh.id = "cafe0002";
    CHECK(usbSidSocketsText(fresh) == "no socket set");
    const UsbSidRowText row = describeUsbSidRow(fresh, UsbSidRole::Off, {}, nullptr);
    CHECK(row.facts == "HardSID 4U, no socket set");
    CHECK(row.state.empty());
    REQUIRE(row.warnings.size() == 1);
    CHECK(row.warnings[0] == "No socket has a chip set, so it can't play: Edit sets them.");
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, nullptr).warnings.empty());
}

TEST_CASE("sid out view: a SID goes by its name, or by its socket and chip")
{
    UsbSidDeviceSettings device = unit();
    device.sids[0].name = "R4AR 3789";
    CHECK(usbSidSocketLabel(device, 0) == "R4AR 3789");
    CHECK(usbSidSocketLabel(device, 1) == "Socket 2 (6581)");
    CHECK(usbSidSocketLabel(device, 2) == "Socket 3");
    CHECK(usbSidSocketLabel(device, 3) == "Socket 4 (8580)");
    CHECK(usbSidSocketLabel(device, 4).empty());
}

// A value of the Debug window by its name; "?" for a name it doesn't have.
std::string debugValue(const std::vector<UsbSidDebugValue>& values, std::string_view name)
{
    const auto found = std::ranges::find(values, name, &UsbSidDebugValue::name);
    return found != values.end() ? found->value : std::string("?");
}

// #315: the SID collection, every named SID once, fitted or spare.
TEST_CASE("sid out view: a SID moved, taken out or fitted stays in the collection once")
{
    UsbSidDeviceSettings a;
    a.id = "unit-a";
    a.name = "Hardsidi";
    a.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    a.sids[0] = {"sid-1", "R4AR 3789", "warm"};
    a.sids[1] = {"sid-2", "", ""};
    a.sids[3] = {"sid-4", "8580R5", ""};
    UsbSidDeviceSettings b;
    b.id = "unit-b";
    b.kind = UsbSidKind::HardSidUno;
    const std::vector<UsbSidDeviceSettings> before = {a, b};
    std::vector<UsbSidSpare> spares = {{{"sid-9", "Spare", ""}, UsbSidChip::Mos8580}};

    // sid-1 moves to unit B, sid-2's socket is set to "not used", and the spare is fitted
    // in socket 3 of unit A.
    std::vector<UsbSidDeviceSettings> devices = before;
    devices[1].sockets[0] = UsbSidChip::Mos6581;
    devices[1].sids[0] = a.sids[0];
    devices[0].sockets[1] = UsbSidChip::None;
    devices[0].sockets[2] = UsbSidChip::Mos8580;
    devices[0].sids[2] = spares[0].sid;
    keepUsbSidCollection(before, devices, spares);

    CHECK(devices[0].sockets[0] == UsbSidChip::None);  // it left where it was
    CHECK(devices[0].sids[0].id.empty());
    CHECK(devices[1].sids[0].id == "sid-1");
    CHECK(devices[0].sids[1].id.empty());              // "not used" keeps no SID
    CHECK(devices[0].sids[2].id == "sid-9");
    REQUIRE(spares.size() == 1);                       // sid-9 fitted, sid-2 out
    CHECK(spares[0].sid.id == "sid-2");
    CHECK(spares[0].chip == UsbSidChip::Mos6581);

    // A removed entry's SIDs become spares, with their names and notes.
    const std::vector<UsbSidDeviceSettings> was = devices;
    devices.erase(devices.begin() + 1);
    keepUsbSidCollection(was, devices, spares);
    REQUIRE(spares.size() == 2);
    CHECK(spares[1].sid == UsbSidInstalled{"sid-1", "R4AR 3789", "warm"});

    // The menus' list: the fitted SIDs, then the spares.
    const std::vector<ui::NamedSid> named = namedSids(devices, spares);
    REQUIRE(named.size() == 4);
    CHECK(named[0].id == "sid-9");
    CHECK(named[0].place == "Hardsidi, socket 3");
    CHECK(named[0].unitId == "unit-a");
    CHECK(named[1].label == "8580R5");
    CHECK(named[2].label == "6581 (not fitted)");
    CHECK(named[2].unitId.empty());
    CHECK(named[3].notes == "warm");
}

TEST_CASE("sid out view: the Debug window has every figure of the service, one a line (#342)")
{
    UsbSidDeviceSettings device = unit();
    device.sids[0].name = "R4AR 3789";
    device.clockPpm = -2000;
    SidOutStatus status = playing();
    status.scheduler.queuedCycles = 499'000;
    status.opens = 2;
    status.losses = 1;
    status.scheduler.running = true;
    status.scheduler.format.clockMilliHz = 985'248'611;
    status.scheduler.backlog = 12;
    status.scheduler.unsentOps = 3;
    status.scheduler.silences = 4;
    status.scheduler.resets = 2;
    status.scheduler.primes = 5;
    status.scheduler.deviceResult = sidout::DeviceResult::Busy;
    std::vector<UsbSidDebugValue> values =
        describeUsbSidDebug(device, UsbSidRole::Driven, "4U 6581", &status);
    const auto value = [&](std::string_view name) { return debugValue(values, name); };
    // A name once each, and no line without a value.
    for (const UsbSidDebugValue& line : values) {
        CAPTURE(line.name);
        CHECK(std::ranges::count(values, line.name, &UsbSidDebugValue::name) == 1);
        CHECK_FALSE(line.value.empty());
    }
    CHECK(values.front() == UsbSidDebugValue{"State", "Playing"});
    CHECK(value("Message") == usbSidDebugNone);
    CHECK(value("Unit") == "HardSID 4U, USB 0-1.2");
    CHECK(value("Sockets") == "6581 6581 - 8580");
    CHECK(value("Play on") == "automatic");
    CHECK(value("Pitch") == "corrected");
    CHECK(value("Clock offset set") == "-2000 ppm");
    CHECK(value("Clock set") == "998000.0 Hz");
    CHECK(value("Clock measured") == "999718.2 Hz");
    CHECK(value("Measured over") == "42 s");
    CHECK(value("Measured offset") == "-282 ppm");
    CHECK(value("Scheduler") == sidout::schedulerStateName(SchedulerState::Playing));
    CHECK(value("Gate") == "running");
    CHECK(value("Epoch") == "3");
    CHECK(value("Tune clock") == "985248.611 Hz");
    CHECK(value("SID 1") == "6581 on socket 1: R4AR 3789");
    CHECK(value("SID 2") == "8580 on socket 2");
    CHECK(value("SID 3") == usbSidDebugNone);
    // The queue is in the unit's own milliseconds.
    CHECK(value("Queue") == "500 ms");
    CHECK(value("Backlog") == "12 records");
    CHECK(value("Unsent") == "3 ops");
    CHECK(value("Drift") == "-120 cycles");
    CHECK(value("Trim") == "4 cycles");
    CHECK(value("Latency") == "30 ms");
    CHECK(value("Writes") == "123456");
    CHECK(value("Late") == "2");
    CHECK(value("Underruns") == "1");
    CHECK(value("Busy") == "3");
    CHECK(value("Timeouts") == "5");
    CHECK(value("Aborts") == "6");
    CHECK(value("Dropped") == "7");
    CHECK(value("Backlog overflows") == "1");
    CHECK(value("Lost") == "9");
    CHECK(value("Silences") == "4");
    CHECK(value("Resets") == "2");
    CHECK(value("Resets skipped") == "0");
    CHECK(value("Primes") == "5");
    CHECK(value("Device result") == "busy");
    CHECK(value("Wedged") == "no");
    CHECK(value("Stale clock") == "no");
    CHECK(value("Opens") == "2");
    CHECK(value("Losses") == "1");
    CHECK(value("Asleep") == "no");
    CHECK(value("Test") == usbSidDebugNone);
    const std::size_t lines = values.size();

    // Under a second of playing there is no clock figure yet.
    status.measuredSeconds = 0.0;
    status.measuredHz = 0.0;
    values = describeUsbSidDebug(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(value("Clock measured") == "not measured yet");
    CHECK(value("Measured over") == usbSidDebugNone);
    CHECK(value("Measured offset") == usbSidDebugNone);
    // A third SID that found no socket; "Play on" as it is set.
    status.scheduler.format.chips = 3;
    device.playOn = 4;
    values = describeUsbSidDebug(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(value("SID 3") == "any model, not played");
    CHECK(value("Play on") == "socket 4");

    // A lost unit: what only an open one has is gone, and the counters stay to say what
    // led to it. The lines are the same ones.
    status.state = ServiceState::Failed;
    status.message = "the unit stopped answering";
    status.scheduler.state = SchedulerState::NoDevice;
    status.scheduler.deviceResult = sidout::DeviceResult::Timeout;
    status.scheduler.wedged = true;
    values = describeUsbSidDebug(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(values.size() == lines);
    CHECK(value("State") == "Failed");
    CHECK(value("Message") == "The unit stopped answering.");
    for (const char* name : {"Clock measured", "Gate", "Epoch", "Tune clock", "SID 1", "SID 2",
                             "SID 3", "Queue", "Backlog", "Unsent", "Drift", "Trim", "Latency"}) {
        CAPTURE(name);
        CHECK(value(name) == usbSidDebugNone);
    }
    CHECK(value("Scheduler") == sidout::schedulerStateName(SchedulerState::NoDevice));
    CHECK(value("Writes") == "123456");
    CHECK(value("Timeouts") == "5");
    CHECK(value("Device result") == "timeout");
    CHECK(value("Wedged") == "yes");
    CHECK(value("Losses") == "1");
    CHECK(value("Clock set") == "998000.0 Hz");

    // An entry the service doesn't drive has the settings' values and its own test only:
    // not the other entry's counters.
    status = playing();
    status.test = {1, SidOutTestState::Failed, SidOutTestKind::Status, device.id, 0, {}, "not connected", {}};
    for (const UsbSidRole role : {UsbSidRole::Off, UsbSidRole::Waiting}) {
        CAPTURE(static_cast<int>(role));
        UsbSidDeviceSettings other = device;
        status.id = "cafe0009";
        values = describeUsbSidDebug(other, role, "4U 8580", &status);
        CHECK(values.size() == lines);
        CHECK(value("State") == (role == UsbSidRole::Off ? "Off" : "Standing by"));
        CHECK(value("Sockets") == "6581 6581 - 8580");
        CHECK(value("Clock set") == "998000.0 Hz");
        for (const char* name : {"Unit", "Scheduler", "Queue", "SID 1", "Writes", "Lost",
                                 "Device result", "Wedged", "Opens", "Losses", "Asleep"}) {
            CAPTURE(name);
            CHECK(value(name) == usbSidDebugNone);
        }
        CHECK(value("Test") == "Test failed: not connected.");
    }
    // Before the service exists.
    values = describeUsbSidDebug(device, UsbSidRole::Off, {}, nullptr);
    CHECK(values.size() == lines);
    CHECK(value("State") == "Off");
    CHECK(value("Writes") == usbSidDebugNone);
    CHECK(value("Test") == usbSidDebugNone);
}

TEST_CASE("sid out view: the driven entry shows the state, the plan and its warnings")
{
    UsbSidDeviceSettings device = unit();
    device.sids[0].name = "R4AR 3789";
    SidOutStatus status = playing();
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.state == "Playing");
    CHECK_FALSE(row.problem);
    CHECK(row.playing);
    CHECK(row.message.empty());
    CHECK(row.plan == "SID 1 (6581) on socket 1: R4AR 3789, SID 2 (8580) on socket 2");
    CHECK(sidOutPlanText(status.scheduler) == "SID 1 (6581) on socket 1, SID 2 (8580) on socket 2");
    REQUIRE(row.warnings.size() == 1);
    CHECK(row.warnings[0] == "SID 2 is a 8580 in the tune, and plays on the 6581 in socket 2.");
    CHECK(row.test.empty());
    CHECK(row.testNote.empty());

    // A third chip that found no socket.
    status.scheduler.format.chips = 3;
    status.scheduler.plan.dropped = 1;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.plan.ends_with(", SID 3 (any model) not played"));
    REQUIRE(row.warnings.size() == 2);
    CHECK(row.warnings[1] == "SID 3 has no socket to play on and isn't heard.");

    // Open with a tune held: the plan stays.
    status.state = ServiceState::Ready;
    status.scheduler.state = SchedulerState::Held;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.state == "Ready");
    CHECK_FALSE(row.playing);
    CHECK_FALSE(row.plan.empty());
    // No tune: neither.
    status.scheduler.state = SchedulerState::Idle;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.plan.empty());
    CHECK(row.warnings.empty());
    CHECK(sidOutPlanText(status.scheduler).empty());
}

TEST_CASE("sid out view: an open the system refused leads to the setup help (#419)")
{
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    status.id = device.id;
    status.state = ServiceState::Failed;
    status.message = "the system refused to open the unit (USB: access denied)";
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.problem);
    CHECK_FALSE(row.setupHelp); // another failure
    status.openRefused = true;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.setupHelp);
    CHECK_FALSE(row.bandwidthHelp);
    CHECK(row.message == "The system refused to open the unit (USB: access denied).");
    // A sound card has the bandwidth (Windows): the dropout help instead.
    status.noBandwidth = true;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.setupHelp);
    CHECK(row.bandwidthHelp);
    status.noBandwidth = false;

    // The test's, with the entry not ticked.
    SidOutStatus idle;
    idle.test.id = device.id;
    idle.test.state = SidOutTestState::Failed;
    idle.test.message = "the system refused to open the unit (USB: access denied)";
    idle.test.openRefused = true;
    row = describeUsbSidRow(device, UsbSidRole::Off, "", &idle);
    CHECK(row.testFailed);
    CHECK(row.setupHelp);
    // A state and the reason of its own, which stays after the test's note is gone.
    CHECK(row.state == "Failed");
    CHECK(row.message == "The system refused to open the unit (USB: access denied).");
    idle.test.message = sidout::noDriverMessage;
    row = describeUsbSidRow(device, UsbSidRole::Off, "", &idle);
    CHECK(row.message == "The unit has no WinUSB driver.");
    CHECK_FALSE(row.bandwidthHelp);
    idle.test.noBandwidth = true;
    row = describeUsbSidRow(device, UsbSidRole::Off, "", &idle);
    CHECK(row.bandwidthHelp);
    idle.test.noBandwidth = false;
    idle.test.state = SidOutTestState::Passed;
    row = describeUsbSidRow(device, UsbSidRole::Off, "", &idle);
    CHECK_FALSE(row.setupHelp);
    CHECK(row.state.empty());
    CHECK(row.message.empty());
}

TEST_CASE("sid out view: the status bar's warning for a tune on the wrong chips")
{
    // One of two on the other model.
    SidOutStatus status = playing();
    CHECK(sidOutPlanWarning(status.scheduler)
          == "HardSID: SID 2 (8580) plays on the 6581 in socket 2.");
    // Both, as a 2SID 8580 tune on a unit of 6581s; and a third chip with no socket.
    status.scheduler.format.models = {SidModel::Mos8580, SidModel::Mos8580, SidModel::Mos8580};
    status.scheduler.format.chips = 3;
    status.scheduler.plan.mismatch = {true, true, false};
    status.scheduler.plan.dropped = 1;
    CHECK(sidOutPlanWarning(status.scheduler)
          == "HardSID: SID 1 (8580) plays on the 6581 in socket 1. SID 2 (8580) plays on the "
             "6581 in socket 2. SID 3 isn't played: no socket is left for it.");
    // A 6581 tune on an 8580.
    status = playing();
    status.scheduler.format.chips = 1;
    status.scheduler.plan.sockets = {3, sidout::noSocket, sidout::noSocket};
    status.scheduler.plan.mismatch = {true, false, false};
    CHECK(sidOutPlanWarning(status.scheduler)
          == "HardSID: SID 1 (6581) plays on the 8580 in socket 4.");
    // Every chip on its own model, or no tune: nothing.
    status.scheduler.plan.mismatch = {};
    CHECK(sidOutPlanWarning(status.scheduler).empty());
    status = playing();
    status.scheduler.state = SchedulerState::Idle;
    CHECK(sidOutPlanWarning(status.scheduler).empty());
}

TEST_CASE("sid out view: every service state has its word, and a reason reads as a sentence")
{
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    status.id = device.id;
    const std::pair<ServiceState, const char*> states[] = {
        {ServiceState::Inactive, ""},        {ServiceState::NotConnected, "Not connected"},
        {ServiceState::Opening, "Opening"},  {ServiceState::Ready, "Ready"},
        {ServiceState::Playing, "Playing"},  {ServiceState::InUse, "In use"},
        {ServiceState::Failed, "Failed"},
    };
    for (const auto& [state, word] : states) {
        status.state = state;
        const UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Driven, {}, &status);
        CHECK(row.state == word);
        CHECK(row.problem == (state == ServiceState::Failed || state == ServiceState::InUse));
    }
    status.state = ServiceState::InUse;
    status.message = "another program has the unit";
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, {}, &status).message
          == "Another program has the unit.");

    // With no socket set the service says why it failed: once is enough.
    UsbSidDeviceSettings fresh;
    fresh.id = device.id;
    fresh.active = true;
    status.state = ServiceState::Failed;
    status.message = "no socket has a chip set";
    const UsbSidRowText row = describeUsbSidRow(fresh, UsbSidRole::Driven, {}, &status);
    CHECK(row.message == "No socket has a chip set.");
    CHECK(row.warnings.empty());

    // Until the service has taken a newly ticked entry, its status is the old one's.
    status.id = "someone-else";
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, {}, &status).state.empty());
    // Before the service exists there is nothing to say.
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, {}, nullptr).state.empty());
}

TEST_CASE("sid out view: a lost unit's notice says what to do, and the pause rule (#312)")
{
    SidOutStatus status;
    status.state = ServiceState::NotConnected;
    CHECK(sidOutLossNotice(status, false)
          == "HardSID unplugged: plug it in again, or switch it off if a note still sounds.");
    CHECK(sidOutLossNotice(status, true)
          == "HardSID unplugged: plug it in again, or switch it off if a note still sounds. "
             "Paused: nothing else plays the tune.");
    status.state = ServiceState::Failed;
    status.message = "not responding: switch the HardSID off and on";
    CHECK(sidOutLossNotice(status, false)
          == "HardSID failed: not responding: switch the HardSID off and on.");
    status.state = ServiceState::InUse;
    status.message = "in use by flipSID (pid 71004)";
    CHECK(sidOutLossNotice(status, true)
          == "HardSID lost: in use by flipSID (pid 71004). Paused: nothing else plays the tune.");
    // The service had it open again before the status bar looked.
    status.state = ServiceState::Opening;
    CHECK(sidOutLossNotice(status, false) == "HardSID: the unit dropped out and is being opened again.");
    CHECK(sidOutBackNotice(false) == "HardSID connected again.");
    CHECK(sidOutBackNotice(true) == "HardSID connected again: playing on.");

    // Only a playing tune, and only when nothing else is heard.
    CHECK(pauseOnSidOutLoss(true, false, false));
    CHECK_FALSE(pauseOnSidOutLoss(true, true, false));   // this computer plays it too
    CHECK_FALSE(pauseOnSidOutLoss(true, false, true));   // an Ultimate does
    CHECK_FALSE(pauseOnSidOutLoss(false, false, false)); // paused or stopped already

    // While the computer sleeps the row doesn't read as switched off.
    const UsbSidDeviceSettings device = unit();
    status = SidOutStatus{};
    status.id = device.id;
    status.suspended = true;
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, {}, &status).state == "Asleep");
}

TEST_CASE("sid out view: a lost unit pauses a tune nothing else plays, and its return plays on (#312)")
{
    using Action = SidOutLossPolicy::Action;
    const std::string unplugged =
        "HardSID unplugged: plug it in again, or switch it off if a note still sounds.";
    const std::string pausedToo = unplugged + " Paused: nothing else plays the tune.";
    SidOutStatus status;
    status.state = ServiceState::Playing;
    SidOutLossPolicy policy;
    // (status, an entry ticked, playing, paused, this computer audible, an Ultimate active)
    CHECK(policy.update(status, true, true, false, false, false) == Action{});

    SUBCASE("nothing else is audible: paused, and resumed when the unit is back")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false) == Action{true, false, pausedToo});
        // The player hasn't taken the pause yet; then it has. Nothing more is said.
        CHECK(policy.update(status, true, true, false, false, false) == Action{});
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        status.state = ServiceState::Opening;
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        status.state = ServiceState::Ready;
        CHECK(policy.update(status, true, false, true, false, false)
              == Action{false, true, "HardSID connected again: playing on."});
        CHECK(policy.update(status, true, true, false, false, false) == Action{});
    }
    SUBCASE("the user took over meanwhile: no resume")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false).pause);
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        // Play pressed (it plays to nothing), then paused again by hand.
        CHECK(policy.update(status, true, true, false, false, false) == Action{});
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        status.state = ServiceState::Playing;
        CHECK(policy.update(status, true, false, true, false, false)
              == Action{false, false, "HardSID connected again."});
    }
    SUBCASE("stopped while the pause was still on its way: no resume")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false).pause);
        CHECK(policy.update(status, true, false, false, false, false) == Action{});
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        status.state = ServiceState::Ready;
        CHECK_FALSE(policy.update(status, true, false, true, false, false).resume);
    }
    SUBCASE("this computer or an Ultimate plays it too: the tune goes on")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, true, false) == Action{false, false, unplugged});
        status.losses = 2;
        CHECK(policy.update(status, true, true, false, false, true) == Action{false, false, unplugged});
        status.state = ServiceState::Playing;
        CHECK(policy.update(status, true, true, false, true, false)
              == Action{false, false, "HardSID connected again."});
    }
    SUBCASE("a second failure while paused keeps the pause its own")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false).pause);
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        // Plugged in, opened, and wedged at once.
        status.state = ServiceState::Failed;
        status.message = "not responding: switch the HardSID off and on";
        status.losses = 2;
        CHECK(policy.update(status, true, false, true, false, false)
              == Action{false, false,
                        "HardSID failed: not responding: switch the HardSID off and on. Paused: "
                        "nothing else plays the tune."});
        status.state = ServiceState::Ready;
        CHECK(policy.update(status, true, false, true, false, false).resume);
    }
    SUBCASE("unticked meanwhile: nothing is waited for")
    {
        status.state = ServiceState::NotConnected;
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false).pause);
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
        status.state = ServiceState::Inactive;
        CHECK(policy.update(status, false, false, true, false, false) == Action{});
        status.state = ServiceState::Ready;
        CHECK(policy.update(status, true, false, true, false, false) == Action{});
    }
    SUBCASE("lost and back before the app looked")
    {
        status.losses = 1;
        CHECK(policy.update(status, true, true, false, false, false)
              == Action{false, false, "HardSID: the unit dropped out and is being opened again."});
        CHECK(policy.update(status, true, true, false, false, false) == Action{});
    }
}

TEST_CASE("sid out view: a second ticked entry waits and says who has the unit")
{
    const UsbSidDeviceSettings device = unit();
    const SidOutStatus status = playing();
    const UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Waiting, "4U 8580", &status);
    // Ticked too: it plays the tunes on its SIDs (#315, part 2).
    CHECK(row.state == "Standing by");
    CHECK_FALSE(row.problem);
    CHECK(row.warnings.empty());
    CHECK(row.plan == "Plays the tunes set to its SIDs; 4U 8580 plays now.");
    // One unit: while it plays, no entry's sockets can be tested.
    CHECK(row.playing);
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).playing);
}

TEST_CASE("sid out view: the last test shows on its own entry's row")
{
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    status.test = {1, SidOutTestState::Running, SidOutTestKind::Status, device.id, 0, {}, {}, {}};
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status);
    CHECK(row.test == "Test: reading the status...");
    CHECK(row.testRunning);
    CHECK_FALSE(row.testFailed);

    status.test.state = SidOutTestState::Passed;
    status.test.unit = "HardSID 4U, USB 0-1.2";
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status);
    CHECK(row.test == "Test: the unit answers.");
    CHECK_FALSE(row.testRunning);
    // The test found the unit, so an entry that isn't ticked can say where it is.
    CHECK(row.facts == "HardSID 4U, USB 0-1.2, sockets 6581 6581 - 8580");

    status.test.state = SidOutTestState::Failed;
    status.test.unit.clear();
    status.test.message = "not connected";
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status);
    CHECK(row.test == "Test failed: not connected.");
    CHECK(row.testFailed);
    status.test.message.clear();
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).test == "Test failed.");

    status.test = {2, SidOutTestState::Running, SidOutTestKind::Tone, device.id, 3, {}, {}, {}};
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).test
          == "Socket 4 test: playing a tone...");
    status.test.state = SidOutTestState::Passed;
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).test
          == "Socket 4 test: the tone was sent, and the silence after it.");
    status.test.state = SidOutTestState::Failed;
    status.test.message = "a tune is playing: stop it first";
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).test
          == "Socket 4 test failed: a tune is playing: stop it first.");

    // Another entry's test isn't this row's.
    UsbSidDeviceSettings other = unit();
    other.id = "cafe0009";
    row = describeUsbSidRow(other, UsbSidRole::Off, {}, &status);
    CHECK(row.test.empty());
    CHECK(row.testNote.empty());
    CHECK_FALSE(row.testFailed);
}

TEST_CASE("sid out view: an open Debug window is drawn again while its values move (#342)")
{
    using std::chrono::milliseconds;
    CHECK(usbSidDebugRefreshTime == milliseconds(250));
    UsbSidDebugRefresh refresh;
    const UsbSidDebugRefresh::TimePoint start{};
    // Closed, or showing what the unit has: no frame, however often the loop comes by.
    CHECK_FALSE(refresh.update(false, start));
    CHECK_FALSE(refresh.update(false, start + milliseconds(5000)));

    // Other values now: one frame, a little later, and no second one before it is due.
    const auto at = start + milliseconds(6000);
    CHECK(refresh.update(true, at) == at + milliseconds(250));
    CHECK_FALSE(refresh.update(true, at + milliseconds(20)));
    CHECK_FALSE(refresh.update(true, at + milliseconds(249)));
    // Still moving when it is due (a tune plays, a queue drains): the next one.
    CHECK(refresh.update(true, at + milliseconds(250)) == at + milliseconds(500));
    CHECK_FALSE(refresh.update(true, at + milliseconds(260)));
    // The values stand still: that was the last frame.
    CHECK_FALSE(refresh.update(false, at + milliseconds(500)));
    CHECK_FALSE(refresh.update(false, at + milliseconds(9000)));
    // And they move again.
    CHECK(refresh.update(true, at + milliseconds(9000)) == at + milliseconds(9250));
    // Closed with a frame outstanding: it comes, and nothing follows it.
    CHECK_FALSE(refresh.update(false, at + milliseconds(9100)));
    CHECK_FALSE(refresh.update(false, at + milliseconds(9250)));
}

TEST_CASE("sid out view: a test's result follows the row's state for 30 s (#342)")
{
    using std::chrono::milliseconds;
    using std::chrono::seconds;
    CHECK(usbSidTestNoteTime == seconds(30));
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    const auto note = [&](std::chrono::nanoseconds since) {
        return describeUsbSidRow(device, UsbSidRole::Off, {}, &status, since).testNote;
    };
    // While it runs, whatever the time says: that is the last result's.
    status.test = {1, SidOutTestState::Running, SidOutTestKind::Status, device.id, 0, {}, {}, {}};
    CHECK(note(seconds(0)) == "Test: reading the status\xE2\x80\xA6");
    CHECK(note(seconds(3600)) == "Test: reading the status\xE2\x80\xA6");
    CHECK(note(std::chrono::nanoseconds::max()) == "Test: reading the status\xE2\x80\xA6");

    // The result, without the full stop of the editor's line, and then nothing.
    status.test.state = SidOutTestState::Passed;
    CHECK(note(seconds(0)) == "Test: the unit answers");
    CHECK(note(milliseconds(29'999)) == "Test: the unit answers");
    CHECK(note(seconds(30)).empty());
    CHECK(note(std::chrono::nanoseconds::max()).empty());
    // The editor's line stays, and so does what the row's Test button goes by.
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status, seconds(31));
    CHECK(row.test == "Test: the unit answers.");
    CHECK_FALSE(row.testRunning);

    // A failure is in the error colour for as long as it shows.
    status.test.state = SidOutTestState::Failed;
    status.test.message = "not connected";
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status, seconds(1));
    CHECK(row.testNote == "Test failed: not connected");
    CHECK(row.testFailed);
    status.test.message.clear();
    CHECK(note(seconds(1)) == "Test failed");
    CHECK(note(seconds(30)).empty());

    // The editor's socket test says its socket.
    status.test = {2, SidOutTestState::Running, SidOutTestKind::Tone, device.id, 1, {}, {}, {}};
    CHECK(note(seconds(40)) == "Socket 2 test: playing a tone\xE2\x80\xA6");
    status.test.state = SidOutTestState::Passed;
    CHECK(note(seconds(0)) == "Socket 2 test: the tone was sent, and the silence after it");
    CHECK(note(seconds(30)).empty());
    status.test.state = SidOutTestState::Failed;
    status.test.message = "a tune is playing: stop it first";
    CHECK(note(seconds(29)) == "Socket 2 test failed: a tune is playing: stop it first");

    // A clock measurement has its own line and its offer: no note, at any time.
    status.test = {3, SidOutTestState::Running, SidOutTestKind::Calibrate, device.id, 0, {}, {}, {}};
    status.test.calibration.totalSeconds = 180.0;
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status, seconds(0));
    CHECK(row.testNote.empty());
    CHECK_FALSE(row.calibration.text.empty());
    status.test.state = SidOutTestState::Failed;
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status, seconds(0));
    CHECK(row.testNote.empty());
    CHECK(row.test == row.calibration.text);
}

TEST_CASE("sid out view: a clock measurement says how far it is, then the figure with its bound")
{
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    sidout::SidOutTestResult& test = status.test;
    test = {1, SidOutTestState::Running, SidOutTestKind::Calibrate, device.id, 0, {}, {}, {}};
    test.calibration.totalSeconds = 180.0;
    test.calibration.sentSeconds = 0.6;
    UsbSidCalibrationText text = describeCalibration(test);
    CHECK(text.text == "Measuring the clock: 1 of 180 s.");
    CHECK(text.running);
    CHECK_FALSE(text.failed);
    CHECK_FALSE(text.offer);
    CHECK(text.progress == doctest::Approx(0.6 / 180.0));

    test.calibration.sentSeconds = 45.0;
    test.calibration.estimate = {true, 999'954.2, -45.8, 71.2, 44.9, 44'900'000};
    text = describeCalibration(test);
    CHECK(text.text == "Measuring the clock: 45 of 180 s. So far: 46 ppm slow (±72 ppm).");
    CHECK(text.progress == doctest::Approx(0.25));
    CHECK_FALSE(text.offer);  // nothing is offered before the end
    // The row says the same, and counts as a running test.
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status);
    CHECK(row.test == text.text);
    CHECK(row.testRunning);
    CHECK(row.calibration == text);

    // Done: the figure, rounded to a whole ppm, and its bound rounded up.
    test.state = SidOutTestState::Passed;
    test.calibration.sentSeconds = 180.0;
    test.calibration.estimate = {true, 999'954.2, -45.8, 17.1, 179.93, 179'925'000};
    text = describeCalibration(test);
    CHECK(text.text == "The unit's clock runs 46 ppm slow (±18 ppm), timed over 180 s against "
                       "this computer's clock.");
    CHECK(text.offer == std::optional<std::int32_t>(-46));
    CHECK_FALSE(text.running);
    CHECK_FALSE(text.failed);
    row = describeUsbSidRow(device, UsbSidRole::Off, {}, &status);
    CHECK(row.test == text.text);
    CHECK_FALSE(row.testFailed);
    CHECK_FALSE(row.testRunning);

    // A bound worse than 50 ppm: shown, not offered.
    test.calibration.estimate.boundPpm = 50.0;
    CHECK(describeCalibration(test).offer == std::optional<std::int32_t>(-46));
    test.calibration.estimate.boundPpm = 50.01;
    test.calibration.estimate.ppm = 560.4;
    text = describeCalibration(test);
    CHECK(text.text == "The unit's clock measured 560 ppm fast, but only to ±51 ppm: too "
                       "rough to store (±50 ppm or better is). Measure again.");
    CHECK_FALSE(text.offer);
    CHECK_FALSE(text.failed);
    test.calibration.restarts = 2;
    CHECK(describeCalibration(test).text.ends_with(
        "Measure again. The computer fell behind during the run, and the timing started over "
        "from there."));
    test.calibration.restarts = 0;

    // Nothing a crystal does: not offered, whatever its bound.
    test.calibration.estimate.ppm = -1995.0;
    test.calibration.estimate.boundPpm = 4.0;
    CHECK(describeCalibration(test).offer == std::optional<std::int32_t>(-1995));
    test.calibration.estimate.boundPpm = 6.0;
    text = describeCalibration(test);
    CHECK(text.text == "The unit's clock measured 1995 ppm slow (±6 ppm): outside the 2000 ppm "
                       "a clock offset can be, so it isn't offered.");
    CHECK_FALSE(text.offer);
    CHECK(text.failed);

    // Cancelled, refused, failed.
    test.state = SidOutTestState::Failed;
    test.message = "cancelled";
    test.calibration.cancelled = true;
    text = describeCalibration(test);
    CHECK(text.text == "Clock measurement cancelled: nothing to store.");
    CHECK_FALSE(text.failed);
    CHECK_FALSE(text.offer);
    CHECK_FALSE(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).testFailed);
    test.calibration = {};
    test.message = "a tune is playing: stop it first";
    text = describeCalibration(test);
    CHECK(text.text == "Clock measurement failed: a tune is playing: stop it first.");
    CHECK(text.failed);
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).testFailed);
    test.message.clear();
    CHECK(describeCalibration(test).text == "Clock measurement failed.");

    // Another kind of test is no measurement, and another entry's isn't this row's.
    test.kind = SidOutTestKind::Status;
    CHECK(describeCalibration(test) == UsbSidCalibrationText{});
    test.kind = SidOutTestKind::Calibrate;
    UsbSidDeviceSettings other = unit();
    other.id = "cafe0009";
    CHECK(describeUsbSidRow(other, UsbSidRole::Off, {}, &status).calibration == UsbSidCalibrationText{});
}

// The service playing a tune of `models` through `device`, each SID on `sockets`.
SidOutStatus playingOn(const UsbSidDeviceSettings& device, std::vector<SidModel> models,
                       std::vector<std::uint8_t> sockets)
{
    SidOutStatus status;
    status.state = ServiceState::Playing;
    status.id = device.id;
    status.scheduler.state = SchedulerState::Playing;
    status.scheduler.epoch = 1;
    // No more than a tune can have (GCC 13 can't tell the callers keep to it).
    const std::size_t chips = std::min<std::size_t>(models.size(), sidout::maxChips);
    status.scheduler.format.chips = static_cast<std::uint8_t>(chips);
    for (std::size_t chip = 0; chip < chips; ++chip) {
        status.scheduler.format.models[chip] = models[chip];
        status.scheduler.plan.sockets[chip] = sockets[chip];
        if (sockets[chip] == sidout::noSocket) {
            ++status.scheduler.plan.dropped;
        } else {
            ++status.scheduler.plan.placed;
        }
    }
    return status;
}

TEST_CASE("sid out view: the status bar item: the chip, the entry and the socket (#333)")
{
    UsbSidDeviceSettings device = unit();
    device.name = "4U";

    // Not ticked: no item. Ticked before the service knows of it: its state.
    CHECK(describeUsbSidStatus(device, UsbSidRole::Off, "", nullptr) == UsbSidStatusItem{});
    CHECK(describeUsbSidStatus(device, UsbSidRole::Driven, "4U", nullptr).text == "4U: opening");

    // A mono tune on a socket of its model.
    SidOutStatus status = playingOn(device, {SidModel::Mos6581}, {0});
    UsbSidStatusItem item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1");
    CHECK(item.tooltip == "6581 in socket 1\nClick to choose the SID that plays.");
    CHECK_FALSE(item.warning);
    CHECK_FALSE(item.problem);

    // The SID's name: on the bar for one SID, and in the tooltip.
    device.sids[0].name = "R4AR 3789";
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1 (R4AR 3789)");
    CHECK(item.tooltip.starts_with("6581 in socket 1, R4AR 3789\n"));

    // An entry without a name goes by the kind's.
    device.name.clear();
    CHECK(describeUsbSidStatus(device, UsbSidRole::Driven, "", &status).text
          == "6581 on HardSID 4U socket 1 (R4AR 3789)");
    device.name = "4U";

    // Paused, the tune still has its socket.
    status.state = ServiceState::Ready;
    status.scheduler.state = SchedulerState::Held;
    CHECK(describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status).text
          == "6581 on 4U socket 1 (R4AR 3789)");

    // The other model, because none of the tune's is fitted: the chip that is there, in
    // the warning colour, and why.
    status = playingOn(device, {SidModel::Mos8580}, {0});
    status.scheduler.plan.mismatch[0] = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1 (R4AR 3789)");
    CHECK(item.warning);
    CHECK(item.tooltip.starts_with(
        "6581 in socket 1, R4AR 3789 (the tune's chip is the 8580, and none is free)\n"));

    // The same by the user's own "Play on": said, and no warning.
    device.playOn = 1;
    status.scheduler.plan.mismatch[0] = false;
    status.scheduler.plan.playOn = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1 (R4AR 3789) \xE2\x80\x94 switched");
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip.starts_with(
        "6581 in socket 1, R4AR 3789 (your choice; the tune's chip is the 8580)\n"));
    // "Play on" a socket of the tune's own model.
    device.playOn = 4;
    status = playingOn(device, {SidModel::Mos8580}, {3});
    status.scheduler.plan.playOn = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "8580 on 4U socket 4 \xE2\x80\x94 switched");
    CHECK(item.tooltip.starts_with("8580 in socket 4 (your choice)\n"));
    CHECK_FALSE(item.warning);

    // "Play on" a socket with no chip: the automatic plan plays, and the tooltip says so.
    device.playOn = 3;
    status = playingOn(device, {SidModel::Mos6581}, {0});
    status.scheduler.plan.playOnIgnored = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1 (R4AR 3789)");
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip.find("\nPlay on is set to socket 3, which has no chip: the automatic "
                            "choice plays.\n") != std::string::npos);
    // The row says it too, playing or not.
    const UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Off, "", nullptr);
    // (What is set is on the row's buttons since #334, not in the facts.)
    CHECK(row.facts == "HardSID 4U, sockets 6581 6581 - 8580");
    REQUIRE(row.warnings.size() == 1);
    CHECK(row.warnings[0] == "Play on is set to socket 3, which has no chip: the automatic "
                             "choice plays.");
    device.playOn = 2;
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, "", nullptr).warnings.empty());
}

TEST_CASE("sid out view: the status bar item for 2SID and 3SID tunes (#333)")
{
    UsbSidDeviceSettings device = unit();
    device.name = "4U";
    device.sids[0].name = "R4AR 3789";

    // Two of one model: the chip once, the sockets together; names are the tooltip's.
    SidOutStatus status = playingOn(device, {SidModel::Mos6581, SidModel::Mos6581}, {0, 1});
    UsbSidStatusItem item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U sockets 1+2");
    CHECK(item.tooltip == "SID 1: 6581 in socket 1, R4AR 3789\nSID 2: 6581 in socket 2\n"
                          "Click to choose the SID that plays.");
    CHECK_FALSE(item.warning);

    // Chips that differ: each SID's.
    status = playingOn(device, {SidModel::Mos6581, SidModel::Mos8580}, {0, 3});
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 + 8580 on 4U sockets 1+4");
    CHECK_FALSE(item.warning);

    // A SID on the other model: the warning colour, and which one in the tooltip.
    status = playingOn(device, {SidModel::Mos6581, SidModel::Mos8580}, {0, 1});
    status.scheduler.plan.mismatch[1] = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U sockets 1+2");
    CHECK(item.warning);
    CHECK(item.tooltip.find("SID 2: 6581 in socket 2 (the tune's chip is the 8580, and none "
                            "is free)") != std::string::npos);

    // Three SIDs on three sockets; a chip of any model is no mismatch.
    status = playingOn(device, {SidModel::Mos6581, SidModel::Mos6581, SidModel::Unknown}, {0, 1, 3});
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 + 6581 + 8580 on 4U sockets 1+2+4");
    CHECK_FALSE(item.warning);

    // A SID with no socket left.
    device.sockets[3] = UsbSidChip::None;
    status = playingOn(device, {SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581},
                       {0, 1, sidout::noSocket});
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U sockets 1+2, SID 3 not played");
    CHECK(item.warning);
    CHECK(item.tooltip.find("SID 3 isn't played: no socket is left for it.") != std::string::npos);

    // "Play on" places the first SID; the second follows the plan.
    device = unit();
    device.name = "4U";
    device.playOn = 4;
    status = playingOn(device, {SidModel::Mos6581, SidModel::Mos6581}, {3, 0});
    status.scheduler.plan.playOn = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "8580 + 6581 on 4U sockets 4+1 \xE2\x80\x94 switched");
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip.starts_with("SID 1: 8580 in socket 4 (your choice; the tune's chip is "
                                   "the 6581)\nSID 2: 6581 in socket 1\n"));
}

TEST_CASE("sid out view: the status bar item says the state when the entry doesn't play (#333)")
{
    UsbSidDeviceSettings device = unit();
    device.name = "4U";
    SidOutStatus status;
    status.id = device.id;
    const auto item = [&] { return describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status); };

    status.state = ServiceState::NotConnected;
    CHECK(item().text == "4U: not connected");
    CHECK(item().warning);
    CHECK_FALSE(item().problem);
    status.state = ServiceState::Opening;
    CHECK(item().text == "4U: opening");
    status.state = ServiceState::InUse;
    status.message = "another program has the unit";
    CHECK(item().text == "4U: in use");
    CHECK(item().problem);
    CHECK(item().tooltip == "Another program has the unit.\nClick to choose the SID that plays.");
    status.state = ServiceState::Failed;
    status.message = "no socket has a chip set";
    CHECK(item().text == "4U: failed");
    CHECK(item().problem);
    CHECK(item().tooltip.starts_with("No socket has a chip set.\n"));
    status.message.clear();

    // Open with no tune.
    status.state = ServiceState::Ready;
    CHECK(item().text == "4U: ready");
    CHECK(item().tooltip == "No tune plays on the unit.\nClick to choose the SID that plays.");
    CHECK_FALSE(item().warning);
    // A stopped tune's plan is no longer what plays.
    status = playingOn(device, {SidModel::Mos6581}, {0});
    status.state = ServiceState::Ready;
    status.scheduler.state = SchedulerState::Idle;
    CHECK(item().text == "4U: ready");

    // Closed for the computer's sleep.
    status.suspended = true;
    CHECK(item().text == "4U: asleep");
    status.suspended = false;

    // The service still has another entry's status.
    status.id = "someone else";
    CHECK(item().text == "4U: opening");

    // Ticked, but another entry has the unit.
    const UsbSidStatusItem waiting =
        describeUsbSidStatus(device, UsbSidRole::Waiting, "4U 8580", nullptr);
    CHECK(waiting.text == "4U: standing by");
    CHECK(waiting.tooltip.starts_with("Plays the tunes set to its SIDs; 4U 8580 plays now.\n"));
}

TEST_CASE("sid out view: the Play on choices: Automatic and every fitted socket (#333, #334)")
{
    UsbSidDeviceSettings device = unit();
    device.sids[0].name = "R4AR 3789";
    // The menu's label, the row's button, and which is set.
    struct Short {
        std::uint8_t playOn;
        std::string label;
        std::string button;
        bool current;
        bool operator==(const Short&) const = default;
    };
    const auto shortOf = [](const UsbSidDeviceSettings& of) {
        std::vector<Short> rows;
        for (const UsbSidPlayOnChoice& choice : usbSidPlayOnChoices(of)) {
            rows.push_back({choice.playOn, choice.label, choice.button, choice.current});
            CHECK_FALSE(choice.tooltip.empty());
        }
        return rows;
    };
    CHECK(shortOf(device)
          == std::vector<Short>{{0, "Automatic", "Auto", true},
                                {1, "Socket 1: 6581, R4AR 3789", "6581 (Socket 1)", false},
                                {2, "Socket 2: 6581", "6581 (Socket 2)", false},
                                {4, "Socket 4: 8580", "8580 (Socket 4)", false}});
    CHECK(usbSidSocketShort(UsbSidChip::Mos8580, 3) == "8580 (Socket 4)");
    CHECK(usbSidSocketShort(UsbSidChip::None, 1) == "no chip (Socket 2)");
    // A button's tooltip: the SID's name first, when it has one, then what the choice does.
    std::vector<UsbSidPlayOnChoice> choices = usbSidPlayOnChoices(device);
    CHECK(choices[0].tooltip.starts_with("Automatic: each SID of a tune plays on a chip of its "
                                         "own model"));
    CHECK(choices[0].tooltip.find("defaults (Edit)") != std::string::npos);
    CHECK(choices[1].tooltip == "R4AR 3789\nEvery tune plays on the 6581 in socket 1, whatever "
                                "the tune's chip. Of a 2SID or 3SID tune this is the first SID.");
    CHECK(choices[3].tooltip.starts_with("Every tune plays on the 8580 in socket 4,"));

    device.playOn = 4;
    std::vector<Short> rows = shortOf(device);
    REQUIRE(rows.size() == 4);
    CHECK_FALSE(rows[0].current);
    CHECK(rows[3] == Short{4, "Socket 4: 8580", "8580 (Socket 4)", true});

    // What is set shows even when its socket has no chip.
    device.playOn = 3;
    rows = shortOf(device);
    REQUIRE(rows.size() == 5);
    CHECK(rows[3] == Short{3, "Socket 3: no chip (the automatic choice plays)", "no chip (Socket 3)",
                           true});
    CHECK_FALSE(rows[0].current);
    CHECK(usbSidPlayOnChoices(device)[3].tooltip
          == "Socket 3 has no chip any more, so the automatic choice plays.");

    // A value out of range is Automatic.
    device.playOn = 9;
    CHECK(usbSidPlayOnChoices(device)[0].current);
    // No socket set: only Automatic (and the row then shows no buttons).
    device = UsbSidDeviceSettings{};
    CHECK(shortOf(device) == std::vector<Short>{{0, "Automatic", "Auto", true}});
}

// The user's unit: three 6581s and an 8580, each SID with its id.
UsbSidDeviceSettings usersUnit()
{
    UsbSidDeviceSettings device;
    device.id = "cafe0001";
    device.name = "4U";
    device.active = true;
    device.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::Mos8580};
    device.sids = {{{"51d00001", "R4AR 3789"}, {"51d00002", ""}, {"51d00003", "R2 dark"},
                    {"51d00004", "R5 3691"}}};
    return device;
}

UsbSidDefault& defaultOf(UsbSidDeviceSettings& device, UsbSidDefaultCase which)
{
    return device.defaults[static_cast<std::size_t>(which)];
}

TEST_CASE("sid out view: a default is checked: fitted, complete, once each, and its chip (#334)")
{
    using Case = UsbSidDefaultCase;
    UsbSidDeviceSettings device = usersUnit();
    // Nothing set: nothing to say.
    for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
        CHECK(checkUsbSidDefault(device, static_cast<Case>(which)) == UsbSidDefaultCheck{});
    }
    CHECK(usbSidDefaultCount(Case::Sid6581) == 1);
    CHECK(usbSidDefaultCount(Case::Triple6581) == 3);
    CHECK(usbSidDefaultCount(Case::Dual8580) == 2);
    CHECK(usbSidDefaultChip(Case::Triple6581) == UsbSidChip::Mos6581);
    CHECK(usbSidDefaultChip(Case::Sid8580) == UsbSidChip::Mos8580);
    CHECK(usbSidDefaultLabel(Case::Dual8580) == "2SID 8580 tunes");
    CHECK(usbSidDefaultKey(Case::Dual8580) == "2sid8580");

    // A SID of the case's model, by its id.
    defaultOf(device, Case::Sid6581) = {"51d00003"};
    UsbSidDefaultCheck check = checkUsbSidDefault(device, Case::Sid6581);
    CHECK(check.set);
    CHECK(check.applies);
    CHECK_FALSE(check.problem);
    CHECK(check.sockets[0] == std::optional<std::size_t>(2));
    CHECK(check.note.empty());
    // The id is the SID's: a rename changes nothing, a move to another socket is followed.
    device.sids[2].name = "Another name";
    CHECK(checkUsbSidDefault(device, Case::Sid6581) == check);
    std::swap(device.sids[2], device.sids[1]);
    CHECK(checkUsbSidDefault(device, Case::Sid6581).sockets[0] == std::optional<std::size_t>(1));
    std::swap(device.sids[2], device.sids[1]);

    // The other model is allowed, and said.
    defaultOf(device, Case::Sid6581) = {"51d00004"};
    check = checkUsbSidDefault(device, Case::Sid6581);
    CHECK(check.applies);
    CHECK(check.otherModel);
    CHECK_FALSE(check.problem);
    CHECK(check.note == "6581 tunes: socket 4 holds an 8580.");
    defaultOf(device, Case::Dual8580) = {"51d00004", "51d00001"};
    check = checkUsbSidDefault(device, Case::Dual8580);
    CHECK(check.applies);
    CHECK(check.note == "2SID 8580 tunes: socket 1 holds a 6581.");
    defaultOf(device, Case::Triple8580) = {"51d00001", "51d00002", "51d00003"};
    CHECK(checkUsbSidDefault(device, Case::Triple8580).note
          == "3SID 8580 tunes: sockets 1, 2 and 3 hold 6581s.");

    // Not every SID chosen: not used.
    defaultOf(device, Case::Triple6581) = {"51d00001", "", ""};
    check = checkUsbSidDefault(device, Case::Triple6581);
    CHECK(check.set);
    CHECK_FALSE(check.applies);
    CHECK(check.incomplete);
    CHECK(check.problem);
    CHECK(check.note == "3SID 6581 tunes: SIDs 2 and 3 have no choice yet, so the automatic "
                        "choice plays.");
    defaultOf(device, Case::Triple6581) = {"51d00001", "51d00002", ""};
    CHECK(checkUsbSidDefault(device, Case::Triple6581).note
          == "3SID 6581 tunes: SID 3 has no choice yet, so the automatic choice plays.");

    // One SID twice: not used.
    defaultOf(device, Case::Dual6581) = {"51d00002", "51d00002"};
    check = checkUsbSidDefault(device, Case::Dual6581);
    CHECK(check.repeated);
    CHECK_FALSE(check.applies);
    CHECK(check.note == "2SID 6581 tunes: one SID is chosen twice, so the automatic choice plays.");

    // A SID that is gone, and one whose socket was set to "not used": not used; the
    // choice comes back with the chip.
    defaultOf(device, Case::Dual6581) = {"51d00002", "51d0ffff"};
    check = checkUsbSidDefault(device, Case::Dual6581);
    CHECK(check.notFitted);
    CHECK_FALSE(check.applies);
    CHECK(check.note == "2SID 6581 tunes: the SID chosen for SID 2 isn't fitted any more, so the "
                        "automatic choice plays.");
    defaultOf(device, Case::Sid8580) = {"51d00004"};
    CHECK(checkUsbSidDefault(device, Case::Sid8580).applies);
    device.sockets[3] = UsbSidChip::None;
    check = checkUsbSidDefault(device, Case::Sid8580);
    CHECK_FALSE(check.applies);
    CHECK(check.note == "8580 tunes: the chosen SID isn't fitted any more, so the automatic "
                        "choice plays.");
    // The row says what isn't used; a default of the other model is the editor's to say,
    // and one whose SID isn't fitted is simply automatic (#420).
    device.sockets[3] = UsbSidChip::Mos8580;
    defaultOf(device, Case::Triple6581) = {};
    UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Off, "", nullptr);
    CHECK(row.warnings.empty());
    defaultOf(device, Case::Dual6581) = {"51d00002", "51d00002"};
    row = describeUsbSidRow(device, UsbSidRole::Off, "", nullptr);
    REQUIRE(row.warnings.size() == 1);
    CHECK(row.warnings[0] == "Default for 2SID 6581 tunes: one SID is chosen twice, so the automatic choice plays.");
    CHECK(row.facts == "HardSID 4U, sockets 6581 6581 6581 8580");

    // "#2" is the SID in socket 2, for one that has no id yet.
    CHECK(usbSidDefaultSocket(device, "#2") == std::optional<std::size_t>(1));
    CHECK_FALSE(usbSidDefaultSocket(device, "#5"));
    CHECK_FALSE(usbSidDefaultSocket(device, "#0"));
    CHECK_FALSE(usbSidDefaultSocket(device, ""));
    device.sockets[1] = UsbSidChip::None;
    CHECK_FALSE(usbSidDefaultSocket(device, "#2"));
    CHECK_FALSE(usbSidDefaultSocket(device, "51d00002"));
}

TEST_CASE("sid out view: the defaults become the scheduler's sockets, and the log's text (#334)")
{
    using Case = UsbSidDefaultCase;
    UsbSidDeviceSettings device = usersUnit();
    CHECK(sidOutConfigOf(device).scheduler.defaults == sidout::SocketDefaults{});
    CHECK(usbSidDefaultsText(device) == "no defaults");

    defaultOf(device, Case::Sid6581) = {"51d00003"};
    defaultOf(device, Case::Sid8580) = {"51d00001"};               // the other model: allowed
    defaultOf(device, Case::Dual6581) = {"51d00002", "51d00001"};
    defaultOf(device, Case::Triple6581) = {"51d00001", "51d00002"}; // incomplete: none
    defaultOf(device, Case::Dual8580) = {"51d00004", "51d0ffff"};   // a SID that is gone: none
    defaultOf(device, Case::Triple8580) = {"51d00004", "51d00001", "51d00003"};
    sidout::SocketDefaults expected;
    constexpr std::uint8_t x = sidout::noSocket;
    expected.of(SidModel::Mos6581, 1) = {2, x, x};
    expected.of(SidModel::Mos8580, 1) = {0, x, x};
    expected.of(SidModel::Mos6581, 2) = {1, 0, x};
    expected.of(SidModel::Mos8580, 3) = {3, 0, 2};
    CHECK(sidOutConfigOf(device).scheduler.defaults == expected);
    CHECK(usbSidDefaultsText(device)
          == "defaults: 6581 on socket 3; 2SID 6581 on sockets 2+1; 8580 on socket 1; "
             "3SID 8580 on sockets 4+1+3");
    // "Play on" is beside them, not instead.
    device.playOn = 4;
    CHECK(sidOutConfigOf(device).scheduler.playOn == 4);
    CHECK(sidOutConfigOf(device).scheduler.defaults == expected);
}

TEST_CASE("sid out view: the status bar item says a default is the user's, without a warning (#334)")
{
    UsbSidDeviceSettings device = usersUnit();
    // An 8580 tune on a 6581 by the user's default: the chip that is there, no warning.
    SidOutStatus status = playingOn(device, {SidModel::Mos8580}, {0});
    status.scheduler.plan.byDefault[0] = true;
    UsbSidStatusItem item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 1 (R4AR 3789)");
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip == "6581 in socket 1, R4AR 3789 (your default; the tune's chip is the "
                          "8580)\nClick to choose the SID that plays.");
    CHECK(sidOutPlanWarning(status.scheduler).empty());
    CHECK(describeUsbSidRow(device, UsbSidRole::Driven, "4U", &status).warnings.empty());

    // A default of the tune's own model.
    status = playingOn(device, {SidModel::Mos6581}, {2});
    status.scheduler.plan.byDefault[0] = true;
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "6581 on 4U socket 3 (R2 dark)");
    CHECK(item.tooltip.starts_with("6581 in socket 3, R2 dark (your default)\n"));

    // 2SID 8580 on the 8580 and a 6581 by default; then with "Play on" for the first SID.
    status = playingOn(device, {SidModel::Mos8580, SidModel::Mos8580}, {3, 0});
    status.scheduler.plan.byDefault = {true, true, false};
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK(item.text == "8580 + 6581 on 4U sockets 4+1");
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip.starts_with("SID 1: 8580 in socket 4, R5 3691 (your default)\n"
                                   "SID 2: 6581 in socket 1, R4AR 3789 (your default; the tune's "
                                   "chip is the 8580)\n"));
    status = playingOn(device, {SidModel::Mos8580, SidModel::Mos8580}, {1, 3});
    status.scheduler.plan.playOn = true;
    status.scheduler.plan.byDefault = {false, true, false};
    item = describeUsbSidStatus(device, UsbSidRole::Driven, "4U", &status);
    CHECK_FALSE(item.warning);
    CHECK(item.tooltip.starts_with("SID 1: 6581 in socket 2 (your choice; the tune's chip is the "
                                   "8580)\nSID 2: 8580 in socket 4, R5 3691 (your default)\n"));
}

TEST_CASE("sid out view: a default set by socket gets the SID's id when the entry is saved (#334)")
{
    static unsigned next;
    next = 0x51d00010;
    std::vector<UsbSidDeviceSettings> devices(1);
    devices[0].id = "cafe0001";
    devices[0].sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    devices[0].sids[0].id = "51d00001";  // saved before; sockets 2 and 4 were fitted just now
    defaultOf(devices[0], UsbSidDefaultCase::Dual6581) = {"#2", "51d00001"};
    defaultOf(devices[0], UsbSidDefaultCase::Sid8580) = {"#4"};
    defaultOf(devices[0], UsbSidDefaultCase::Sid6581) = {"#3"};  // no chip there: no choice
    CHECK(finishUsbSidDevices(devices, {}, []() -> unsigned { return next++; }));
    CHECK(devices[0].sids[1].id == "51d00010");
    CHECK(devices[0].sids[3].id == "51d00011");
    CHECK(defaultOf(devices[0], UsbSidDefaultCase::Dual6581) == UsbSidDefault{"51d00010", "51d00001", ""});
    CHECK(defaultOf(devices[0], UsbSidDefaultCase::Sid8580) == UsbSidDefault{"51d00011", "", ""});
    CHECK(defaultOf(devices[0], UsbSidDefaultCase::Sid6581) == UsbSidDefault{});
    CHECK_FALSE(finishUsbSidDevices(devices, {}, []() -> unsigned { return next++; }));
}

TEST_CASE("sid out view: new entries and newly fitted SIDs get ids nobody has")
{
    // The candidates, in order: three that are taken, then fresh ones.
    static std::vector<unsigned> queue;
    queue = {0x0000000a, 0x0000000b, 0x0000000c, 0x00000001, 0x00000002, 0x00000003, 0x00000004};
    const auto next = []() -> unsigned {
        const unsigned value = queue.front();
        queue.erase(queue.begin());
        return value;
    };
    std::vector<UsbSidDeviceSettings> devices(2);
    devices[0].id = "0000000b";
    devices[0].sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos8580, UsbSidChip::None, UsbSidChip::None};
    devices[0].sids[0] = {"0000000c", "R4AR 3789"};  // has its id: kept
    devices[0].sids[2].name = "Spare";               // no chip: no id yet
    devices[0].clockPpm = 99'999;
    devices[1].sockets = {UsbSidChip::None, UsbSidChip::None, UsbSidChip::None, UsbSidChip::Mos6581};
    devices[1].clockPpm = -99'999;

    CHECK(finishUsbSidDevices(devices, {"0000000a"}, next));
    CHECK(devices[0].id == "0000000b");
    CHECK(devices[0].sids[0] == UsbSidInstalled{"0000000c", "R4AR 3789"});
    CHECK(devices[0].sids[1].id == "00000001");
    CHECK(devices[0].sids[2] == UsbSidInstalled{"", "Spare"});
    CHECK(devices[0].sids[3].id.empty());
    CHECK(devices[0].clockPpm == maxUsbSidClockPpm);
    CHECK(devices[1].id == "00000002");
    CHECK(devices[1].sids[3].id == "00000003");
    CHECK(devices[1].clockPpm == -maxUsbSidClockPpm);
    CHECK(queue == std::vector<unsigned>{0x00000004});

    // Nothing left to do: nothing changes, and no candidate is taken.
    const std::vector<UsbSidDeviceSettings> before = devices;
    CHECK_FALSE(finishUsbSidDevices(devices, {"0000000a"}, next));
    CHECK(devices == before);
    CHECK(queue.size() == 1);

    // A socket set to "not used" keeps its SID's id and name; set again, it is the same SID.
    devices[1].sockets[3] = UsbSidChip::None;
    CHECK_FALSE(finishUsbSidDevices(devices, {}, next));
    devices[1].sockets[3] = UsbSidChip::Mos8580;
    CHECK_FALSE(finishUsbSidDevices(devices, {}, next));
    CHECK(devices[1].sids[3].id == "00000003");
}

} // namespace
} // namespace flipsid
