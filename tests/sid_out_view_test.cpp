// SPDX-License-Identifier: GPL-2.0-or-later
//
// What a HardSID entry's row on the Output tab says (apps/flipsid/sid_out_view.h), from
// the entry and a SID-out status made by hand. No service, no window.

#include "sid_out_view.h"

#include <doctest/doctest.h>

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

TEST_CASE("sid out view: the health line has the figures the service logs")
{
    SidOutStatus status = playing();
    CHECK(sidOutHealthLine(status, 1'000'000.0)
          == "Clock 999718.2 Hz over 42 s, queue 98 ms, drift -120 cycles, trim 4; writes 123456, "
             "late 2, underruns 1, busy 3, timeouts 5, aborts 6, dropped 8, lost 9");
    // The queue is in the unit's own milliseconds.
    CHECK(sidOutHealthLine(status, 980'000.0).find("queue 100 ms") != std::string::npos);
    // Under a second of playing there is no clock figure yet.
    status.measuredSeconds = 0.0;
    status.measuredHz = 0.0;
    CHECK(sidOutHealthLine(status, 1'000'000.0).starts_with("Clock not measured yet, queue 98 ms"));
    CHECK(sidOutHealthLine(SidOutStatus{}, 0.0).starts_with("Clock not measured yet, queue 0 ms"));
}

TEST_CASE("sid out view: the driven entry shows the state, the plan, its warnings and the health line")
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
    CHECK(row.health == sidOutHealthLine(status, 1'000'000.0));
    CHECK(row.test.empty());

    // A third chip that found no socket.
    status.scheduler.format.chips = 3;
    status.scheduler.plan.dropped = 1;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.plan.ends_with(", SID 3 (any model) not played"));
    REQUIRE(row.warnings.size() == 2);
    CHECK(row.warnings[1] == "SID 3 has no socket to play on and isn't heard.");

    // Open with a tune held: the plan stays, the health line goes.
    status.state = ServiceState::Ready;
    status.scheduler.state = SchedulerState::Held;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.state == "Ready");
    CHECK_FALSE(row.playing);
    CHECK_FALSE(row.plan.empty());
    CHECK(row.health.empty());
    // No tune: neither.
    status.scheduler.state = SchedulerState::Idle;
    row = describeUsbSidRow(device, UsbSidRole::Driven, "4U 6581", &status);
    CHECK(row.plan.empty());
    CHECK(row.warnings.empty());
    CHECK(sidOutPlanText(status.scheduler).empty());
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

TEST_CASE("sid out view: a second ticked entry waits and says who has the unit")
{
    const UsbSidDeviceSettings device = unit();
    const SidOutStatus status = playing();
    const UsbSidRowText row = describeUsbSidRow(device, UsbSidRole::Waiting, "4U 8580", &status);
    CHECK(row.state == "Waiting");
    CHECK_FALSE(row.problem);
    REQUIRE(row.warnings.size() == 1);
    CHECK(row.warnings[0]
          == "One unit plays at a time: 4U 8580 has it. Untick that one to play through this entry.");
    CHECK(row.health.empty());
    CHECK(row.plan.empty());
    // One unit: while it plays, no entry's sockets can be tested.
    CHECK(row.playing);
    CHECK(describeUsbSidRow(device, UsbSidRole::Off, {}, &status).playing);
}

TEST_CASE("sid out view: the last test shows on its own entry's row")
{
    const UsbSidDeviceSettings device = unit();
    SidOutStatus status;
    status.test = {1, SidOutTestState::Running, SidOutTestKind::Status, device.id, 0, {}, {}};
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

    status.test = {2, SidOutTestState::Running, SidOutTestKind::Tone, device.id, 3, {}, {}};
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
    CHECK_FALSE(row.testFailed);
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
