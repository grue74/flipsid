// SPDX-License-Identifier: GPL-2.0-or-later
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

TEST_CASE("DeviceIdlePolicy stops a running device after 5 s without playing")
{
    DeviceIdlePolicy policy;
    CHECK(policy.update(t0, true, true, false) == Action::None); // playing
    CHECK_FALSE(policy.stopDue());

    // Paused: the stop is due 5 s later, not before.
    CHECK(policy.update(t0 + 1s, true, false, false) == Action::None);
    REQUIRE(policy.stopDue());
    CHECK(*policy.stopDue() == t0 + 6s);
    CHECK(policy.update(t0 + 5s, true, false, false) == Action::None);
    CHECK(policy.update(t0 + 6s, true, false, false) == Action::Stop);
    CHECK(policy.stoppedIdle());
    CHECK_FALSE(policy.stopDue());

    SUBCASE("playing again in time cancels the stop")
    {
        DeviceIdlePolicy other;
        other.update(t0, true, false, false);
        other.update(t0 + 4s, true, true, false);
        CHECK_FALSE(other.stopDue());
        CHECK(other.update(t0 + 10s, true, true, false) == Action::None);
    }
    SUBCASE("a busy player keeps it running")
    {
        DeviceIdlePolicy other;
        other.update(t0, true, false, false);
        CHECK(other.update(t0 + 10s, true, false, true) == Action::None);
        CHECK_FALSE(other.stopDue());
    }
}

TEST_CASE("DeviceIdlePolicy starts the device it stopped for commands and transitions")
{
    DeviceIdlePolicy policy;
    policy.update(t0, true, false, false);
    REQUIRE(policy.update(t0 + 5s, true, false, false) == Action::Stop);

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
    policy.update(t0, true, false, false);
    REQUIRE(policy.update(t0 + 5s, true, false, false) == Action::Stop);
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

} // namespace
} // namespace flipsid
