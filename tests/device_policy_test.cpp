// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The app's audio device decisions (apps/flipsid/device_policy.h), with fake time.

#include "device_policy.h"

#include <doctest/doctest.h>

#include <chrono>

namespace flipsid {
namespace {

using namespace std::chrono_literals;
using Clock = DeviceIdlePolicy::Clock;
using Action = DeviceIdlePolicy::Action;

const Clock::time_point t0 = Clock::time_point() + 1000s;

TEST_CASE("DeviceIdlePolicy stops a running device after 5 s without playing, on battery")
{
    DeviceIdlePolicy policy;
    CHECK(policy.update(t0, true, true, false, true) == Action::None); // playing
    CHECK_FALSE(policy.stopDue());

    // Paused: the stop is due 5 s later, not before.
    CHECK(policy.update(t0 + 1s, true, false, false, true) == Action::None);
    REQUIRE(policy.stopDue());
    CHECK(*policy.stopDue() == t0 + 6s);
    CHECK(policy.update(t0 + 5s, true, false, false, true) == Action::None);
    CHECK(policy.update(t0 + 6s, true, false, false, true) == Action::Stop);
    CHECK(policy.stoppedIdle());
    CHECK_FALSE(policy.stopDue());

    SUBCASE("playing again in time cancels the stop")
    {
        DeviceIdlePolicy other;
        other.update(t0, true, false, false, true);
        other.update(t0 + 4s, true, true, false, true);
        CHECK_FALSE(other.stopDue());
        CHECK(other.update(t0 + 10s, true, true, false) == Action::None);
    }
    SUBCASE("a busy player keeps it running")
    {
        DeviceIdlePolicy other;
        other.update(t0, true, false, false, true);
        CHECK(other.update(t0 + 10s, true, false, true, true) == Action::None);
        CHECK_FALSE(other.stopDue());
    }
}

TEST_CASE("DeviceIdlePolicy waits 60 s on mains power, and the grace is set when the player falls silent (#357)")
{
    DeviceIdlePolicy policy;
    CHECK(policy.update(t0, true, false, false, false) == Action::None);
    REQUIRE(policy.stopDue());
    CHECK(*policy.stopDue() == t0 + 60s);
    CHECK(policy.update(t0 + 30s, true, false, false, false) == Action::None);
    // Unplugged meanwhile: this pause keeps its grace; the next one gets the short one.
    CHECK(policy.update(t0 + 59s, true, false, false, true) == Action::None);
    CHECK(policy.update(t0 + 60s, true, false, false, true) == Action::Stop);
    // Unknown power counts as mains: the default argument.
    DeviceIdlePolicy other;
    other.update(t0, true, false, false);
    CHECK(*other.stopDue() == t0 + 60s);
}

TEST_CASE("DeviceIdlePolicy starts the device it stopped for commands and transitions")
{
    DeviceIdlePolicy policy;
    policy.update(t0, true, false, false, true);
    REQUIRE(policy.update(t0 + 5s, true, false, false, true) == Action::Stop);

    SUBCASE("before a command that plays or makes a transition")
    {
        CHECK(policy.startBeforeCommand());
        CHECK_FALSE(policy.startBeforeCommand()); // once
    }
    SUBCASE("when the player turns busy by itself (a seek or switch in flight)")
    {
        CHECK(policy.update(t0 + 6s, false, false, false) == Action::None);
        CHECK(policy.update(t0 + 7s, false, false, true) == Action::Start);
        CHECK_FALSE(policy.stoppedIdle());
        CHECK_FALSE(policy.startBeforeCommand());
    }
}

TEST_CASE("DeviceIdlePolicy leaves a device it didn't stop alone")
{
    DeviceIdlePolicy policy;
    // Closed, lost or never started: not this policy's business.
    CHECK(policy.update(t0, false, false, true) == Action::None);
    CHECK(policy.update(t0 + 10s, false, true, true) == Action::None);
    CHECK_FALSE(policy.startBeforeCommand());

    // A fresh open forgets an idle stop.
    policy.update(t0, true, false, false, true);
    REQUIRE(policy.update(t0 + 5s, true, false, false, true) == Action::Stop);
    policy.deviceOpened();
    CHECK_FALSE(policy.startBeforeCommand());
}

TEST_CASE("ReopenPolicy reopens a lost device unless it was just reopened")
{
    ReopenPolicy policy;
    CHECK(policy.deviceLost(t0) == ReopenPolicy::Action::Reopen);
    CHECK(policy.deviceLost(t0 + 1s) == ReopenPolicy::Action::LeaveToUser);
    CHECK(policy.deviceLost(t0 + 1500ms) == ReopenPolicy::Action::LeaveToUser);
    // The backoff counts from the last reopen, not the last loss.
    CHECK(policy.deviceLost(t0 + 2s) == ReopenPolicy::Action::Reopen);
    CHECK(policy.deviceLost(t0 + 10s) == ReopenPolicy::Action::Reopen);
}

TEST_CASE("NullDevicePolicy opens the null device only for SID hardware, or when forced")
{
    CHECK_FALSE(NullDevicePolicy::wanted(false, false));
    CHECK(NullDevicePolicy::wanted(true, false));
    CHECK(NullDevicePolicy::wanted(false, true));
}

TEST_CASE("NullDevicePolicy looks for a real device every 2 s while the null device runs")
{
    NullDevicePolicy policy;
    CHECK_FALSE(policy.probeDue(true)); // no null device: nothing to look for

    policy.opened(t0, {"b", "a (default)"});
    REQUIRE(policy.probeDue(true));
    CHECK(*policy.probeDue(true) == t0 + 2s);
    // Stopped while nothing plays: the app doesn't wake for it.
    CHECK_FALSE(policy.probeDue(false));

    // The same list, in any order: the open would fail as it did.
    CHECK_FALSE(policy.probed(t0 + 2s, {"a (default)", "b"}));
    CHECK(*policy.probeDue(true) == t0 + 4s);

    SUBCASE("a new device is worth a try")
    {
        CHECK(policy.probed(t0 + 4s, {"a (default)", "b", "c"}));
        // Once: the app's open closes or reopens the policy, but if it didn't, the same
        // list again is no news.
        CHECK_FALSE(policy.probed(t0 + 6s, {"a (default)", "b", "c"}));
    }
    SUBCASE("so is another default")
    {
        CHECK(policy.probed(t0 + 4s, {"a", "b (default)"}));
    }
    SUBCASE("a device that went away isn't, nor an empty list")
    {
        CHECK_FALSE(policy.probed(t0 + 4s, {"a (default)"}));
        CHECK_FALSE(policy.probed(t0 + 6s, {}));
        // Back again: new against the list as it was last.
        CHECK(policy.probed(t0 + 8s, {"a (default)"}));
    }
    SUBCASE("a real device opened: no more looking")
    {
        policy.closed();
        CHECK_FALSE(policy.probeDue(true));
        CHECK_FALSE(policy.probed(t0 + 4s, {"c"}));
    }
}

TEST_CASE("NullDevicePolicy: nothing is due while the null device is the user's choice")
{
    // Local output off while a HardSID plays: a due time in the past made the main loop
    // spin a core for as long as the tune played.
    NullDevicePolicy policy;
    policy.setChosen(true);
    policy.opened(t0, {"a (default)"});
    CHECK_FALSE(policy.probeDue(true));
    CHECK_FALSE(policy.probed(t0 + 2s, {"a (default)", "b"}));
    policy.setChosen(false);
    CHECK(policy.probeDue(true));
}

TEST_CASE("NullDevicePolicy: no device at all at the open, then one appears")
{
    NullDevicePolicy policy;
    policy.opened(t0, {});
    CHECK_FALSE(policy.probed(t0 + 2s, {}));
    CHECK(policy.probed(t0 + 4s, {"usb (default)"}));
}

TEST_CASE("RatePolicy opens at the device's own rate when that interrupts nothing")
{
    CHECK(RatePolicy::openRate(48000, true) == 0);
    CHECK(RatePolicy::openRate(0, true) == 0);
    // A tune plays: keep the stream's rate, so the ring and the sessions stay.
    CHECK(RatePolicy::openRate(48000, false) == 48000);
    // No stream yet (the first open): the device's own rate whatever plays.
    CHECK(RatePolicy::openRate(0, false) == 0);
}

TEST_CASE("RatePolicy moves the stream to the device's rate at once or at the next transition")
{
    using RateAction = RatePolicy::Action;
    RatePolicy policy;
    CHECK(policy.deviceChanged(44100, 44100, false) == RateAction::None);
    CHECK_FALSE(policy.pending());
    CHECK_FALSE(policy.reopenBeforeTransition());

    SUBCASE("nothing plays: at once")
    {
        CHECK(policy.deviceChanged(48000, 44100, true) == RateAction::ReopenNow);
        CHECK_FALSE(policy.pending());
        CHECK_FALSE(policy.reopenBeforeTransition());
    }
    SUBCASE("a tune plays: at the next transition, once")
    {
        CHECK(policy.deviceChanged(48000, 44100, false) == RateAction::AtNextTransition);
        CHECK(policy.pending());
        CHECK(policy.reopenBeforeTransition());
        CHECK_FALSE(policy.pending());
        CHECK_FALSE(policy.reopenBeforeTransition());
    }
    SUBCASE("rerouted back to a device at the stream's rate: nothing left to do")
    {
        REQUIRE(policy.deviceChanged(48000, 44100, false) == RateAction::AtNextTransition);
        CHECK(policy.deviceChanged(48000, 48000, false) == RateAction::None);
        CHECK_FALSE(policy.reopenBeforeTransition());
    }
    SUBCASE("stopped by itself meanwhile (an emulation failure): at once, once")
    {
        REQUIRE(policy.deviceChanged(48000, 44100, false) == RateAction::AtNextTransition);
        CHECK_FALSE(policy.reopenOnceFree(false));
        CHECK(policy.pending());
        CHECK(policy.reopenOnceFree(true));
        CHECK_FALSE(policy.pending());
        CHECK_FALSE(policy.reopenOnceFree(true));
    }
    SUBCASE("stopped meanwhile: the next reroute moves it at once")
    {
        REQUIRE(policy.deviceChanged(48000, 44100, false) == RateAction::AtNextTransition);
        CHECK(policy.deviceChanged(48000, 96000, true) == RateAction::ReopenNow);
        CHECK_FALSE(policy.pending());
    }
}

TEST_CASE("DropoutWatch: reroutes a second warn, and the warning goes after 30 s of quiet (#421)")
{
    using Warning = DropoutWatch::Warning;
    DropoutWatch watch;
    // A reroute now and then (a headset plugged in) is no warning.
    watch.rerouted(t0);
    watch.rerouted(t0 + 20s);
    CHECK(watch.warning(t0 + 20s) == Warning::None);
    CHECK_FALSE(watch.changesAt());

    // The pairs a second of a sound card that can't get its bandwidth.
    const Clock::time_point bout = t0 + 60s;
    watch.rerouted(bout);
    watch.rerouted(bout + 15ms);
    watch.rerouted(bout + 1030ms);
    CHECK(watch.warning(bout + 1030ms) == Warning::None);
    watch.rerouted(bout + 1045ms);
    CHECK(watch.warning(bout + 1045ms) == Warning::AudioDropouts);
    CHECK(watch.recentReroutes(bout + 1045ms) == 5); // and the one 41 s before
    // It stays on between them, and goes 30 s after the last.
    CHECK(watch.warning(bout + 20s) == Warning::AudioDropouts);
    REQUIRE(watch.changesAt());
    CHECK(*watch.changesAt() == bout + 1045ms + DropoutWatch::quiet);
    CHECK(watch.warning(bout + 1045ms + DropoutWatch::quiet) == Warning::None);
    // One reroute after the quiet spell doesn't bring it back.
    watch.rerouted(bout + 40s);
    CHECK(watch.warning(bout + 40s) == Warning::None);
}

TEST_CASE("DropoutWatch: a SID device that keeps running dry warns, after the audio's warning (#421)")
{
    using Warning = DropoutWatch::Warning;
    DropoutWatch watch;
    watch.underruns(5, t0); // the count when first seen: nothing new
    CHECK(watch.warning(t0) == Warning::None);
    watch.underruns(6, t0 + 7s);
    watch.underruns(7, t0 + 14s);
    CHECK(watch.warning(t0 + 14s) == Warning::None);
    watch.underruns(8, t0 + 21s);
    CHECK(watch.warning(t0 + 21s) == Warning::SidStarved);
    // Both: the sound card is the cause, so its warning shows.
    for (int i = 0; i < 4; ++i) {
        watch.rerouted(t0 + 22s + i * 500ms);
    }
    CHECK(watch.warning(t0 + 24s) == Warning::AudioDropouts);
    // A new service counts from 0 again: no underruns made up.
    DropoutWatch fresh;
    fresh.underruns(3, t0);
    fresh.underruns(0, t0 + 1s);
    fresh.underruns(1, t0 + 2s);
    CHECK(fresh.warning(t0 + 2s) == Warning::None);
    // Three at once since the last look count as three.
    fresh.underruns(4, t0 + 3s);
    CHECK(fresh.warning(t0 + 3s) == Warning::SidStarved);
}

} // namespace
} // namespace flipsid
