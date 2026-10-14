// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// ui::PlayerFrames: the frames the position display and busy polling ask for.

#include <flipsid/ui/frame_scheduler.h>
#include <flipsid/ui/player_frames.h>

#include <doctest/doctest.h>

#include <chrono>

namespace flipsid::ui {
namespace {

using namespace std::chrono_literals;
using TimePoint = FrameScheduler::TimePoint;

const TimePoint t0 = TimePoint() + 1000s;

PlayerSnapshot playingAt(std::uint64_t positionMs)
{
    PlayerSnapshot s;
    s.state = PlayState::Playing;
    s.positionMs = positionMs;
    return s;
}

TEST_CASE("PlayerFrames asks for the next whole second while playing")
{
    FrameScheduler scheduler;
    PlayerFrames frames;
    frames.schedule(scheduler, t0, playingAt(129'990), true);
    REQUIRE(frames.requested());
    CHECK(*frames.requested() == t0 + 10ms + PlayerFrames::secondTickSlack);
    CHECK(scheduler.pendingDeadlines() == 1);

    // Asked again before then: once is enough.
    frames.schedule(scheduler, t0 + 5ms, playingAt(129'995), true);
    CHECK(scheduler.pendingDeadlines() == 1);
}

TEST_CASE("PlayerFrames draws at the playing rate, and still at the second")
{
    FrameScheduler scheduler;
    PlayerFrames frames;
    frames.setPlayingInterval(std::chrono::duration_cast<FrameScheduler::Duration>(1000ms / 15));
    // Mid-second: a frame a fifteenth of a second on.
    frames.schedule(scheduler, t0, playingAt(129'500), true);
    REQUIRE(frames.requested());
    CHECK(*frames.requested() == t0 + std::chrono::duration_cast<FrameScheduler::Duration>(1000ms / 15));
    // Just before the second turns, the second's own frame comes sooner.
    PlayerFrames late;
    late.setPlayingInterval(std::chrono::duration_cast<FrameScheduler::Duration>(1000ms / 15));
    late.schedule(scheduler, t0, playingAt(129'990), true);
    CHECK(*late.requested() == t0 + 10ms + PlayerFrames::secondTickSlack);
    // Paused: nothing.
    PlayerFrames paused;
    paused.setPlayingInterval(10ms);
    PlayerSnapshot snapshot = playingAt(1'000);
    snapshot.state = PlayState::Paused;
    paused.schedule(scheduler, t0, snapshot, true);
    CHECK_FALSE(paused.requested());
}

TEST_CASE("PlayerFrames never loses the next second to a slow frame")
{
    // The freeze seen in the app: the tick frame started just before its deadline and its
    // swap ended after it. The deadline must survive that frame, and the frame's own
    // snapshot schedules the next second.
    FrameScheduler scheduler;
    PlayerFrames frames;
    frames.schedule(scheduler, t0, playingAt(129'990), true);
    const TimePoint deadline = *frames.requested();

    const TimePoint frameStart = deadline - 1ms;
    const PlayerSnapshot shown = playingAt(129'990); // the position hadn't moved yet
    const TimePoint swapped = deadline + 3ms;
    scheduler.frameRendered(frameStart);
    frames.schedule(scheduler, swapped, shown, true);
    CHECK(scheduler.frameDue(swapped)); // the old deadline is still there

    // Whatever frames follow, a deadline stays pending while it plays.
    for (int i = 0; i < 5; ++i) {
        const TimePoint now = swapped + std::chrono::milliseconds(20 * i);
        if (scheduler.frameDue(now)) {
            scheduler.frameRendered(now);
        }
        frames.schedule(scheduler, now, playingAt(130'000 + 20 * static_cast<std::uint64_t>(i)), true);
        CHECK(scheduler.timeUntilNextFrame(now).has_value());
    }
}

TEST_CASE("PlayerFrames polls while busy, but not without an output")
{
    FrameScheduler scheduler;
    PlayerFrames frames;
    PlayerSnapshot s;
    s.state = PlayState::Paused;
    s.busy = true;
    frames.schedule(scheduler, t0, s, false);
    CHECK_FALSE(frames.requested());
    frames.schedule(scheduler, t0, s, true);
    REQUIRE(frames.requested());
    CHECK(*frames.requested() == t0 + PlayerFrames::busyPollInterval);

    // Paused and idle: nothing to draw, also with an engine switch that completes only
    // once it plays again (the snapshot doesn't count that as busy).
    FrameScheduler idle;
    PlayerFrames none;
    s.busy = false;
    s.switchingEngine = true;
    none.schedule(idle, t0, s, true);
    CHECK_FALSE(idle.timeUntilNextFrame(t0).has_value());
}

} // namespace
} // namespace flipsid::ui
