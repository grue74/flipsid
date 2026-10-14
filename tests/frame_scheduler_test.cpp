// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// ui::FrameScheduler: when the event-driven UI renders and how long it may sleep.

#include <flipsid/ui/frame_scheduler.h>

#include <doctest/doctest.h>

#include <chrono>

namespace flipsid::ui {
namespace {

using namespace std::chrono_literals;
using Duration = FrameScheduler::Duration;
using TimePoint = FrameScheduler::TimePoint;

const TimePoint t0 = TimePoint() + 1000s;

// Renders every frame that's due at `now`, like the event loop does after handling events.
int renderDue(FrameScheduler& scheduler, TimePoint now)
{
    int frames = 0;
    while (scheduler.frameDue(now) && frames < 100) {
        scheduler.frameRendered(now);
        ++frames;
    }
    return frames;
}

TEST_CASE("frame scheduler: idle means no frames and an unbounded wait")
{
    FrameScheduler scheduler;
    CHECK_FALSE(scheduler.frameDue(t0));
    CHECK_FALSE(scheduler.timeUntilNextFrame(t0).has_value());
}

TEST_CASE("frame scheduler: input renders a few settle frames, then goes idle")
{
    FrameScheduler scheduler;
    scheduler.noteInput();
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration::zero());
    CHECK(renderDue(scheduler, t0) == FrameScheduler::settleFrames);
    CHECK_FALSE(scheduler.timeUntilNextFrame(t0).has_value());

    // More input while settling restarts the count instead of adding to it.
    scheduler.noteInput();
    scheduler.frameRendered(t0);
    scheduler.noteInput();
    CHECK(renderDue(scheduler, t0) == FrameScheduler::settleFrames);
}

TEST_CASE("frame scheduler: requestFrame asks for exactly one frame")
{
    FrameScheduler scheduler;
    scheduler.requestFrame();
    scheduler.requestFrame();
    CHECK(renderDue(scheduler, t0) == 1);
}

TEST_CASE("frame scheduler: timed requests wake the loop at the earliest one")
{
    FrameScheduler scheduler;
    scheduler.requestFrameAt(t0 + 1s);
    scheduler.requestFrameAt(t0 + 250ms);
    scheduler.requestFrameAt(t0 + 250ms); // duplicates collapse
    CHECK(scheduler.pendingDeadlines() == 2);

    CHECK_FALSE(scheduler.frameDue(t0));
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration(250ms));

    CHECK(renderDue(scheduler, t0 + 250ms) == 1);
    // The later request survives the earlier frame.
    CHECK(scheduler.timeUntilNextFrame(t0 + 250ms) == Duration(750ms));
    // A late wake-up renders once, not once per missed request.
    CHECK(renderDue(scheduler, t0 + 5s) == 1);
    CHECK_FALSE(scheduler.timeUntilNextFrame(t0 + 5s).has_value());
}

TEST_CASE("frame scheduler: a frame keeps the requests that fell due while it was drawn")
{
    // The position display asks for the frame of the next whole second; a frame that
    // started before that time and finished after it (waiting for vsync) showed the old
    // second, so the request must stay. Erasing it left the loop waiting for input with
    // the display frozen (seen in the app, 2026-09).
    FrameScheduler scheduler;
    scheduler.requestFrame();
    const TimePoint start = t0;
    scheduler.requestFrameAt(t0 + 25ms); // asked for during the frame
    scheduler.frameRendered(start);      // the swap returned at t0 + 28 ms
    CHECK(scheduler.pendingDeadlines() == 1);
    CHECK(scheduler.frameDue(t0 + 28ms));
    CHECK(renderDue(scheduler, t0 + 28ms) == 1);
    CHECK(scheduler.pendingDeadlines() == 0);
}

TEST_CASE("frame scheduler: a request in the past is due now")
{
    FrameScheduler scheduler;
    scheduler.requestFrameAt(t0 - 1s);
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration::zero());
    CHECK(renderDue(scheduler, t0) == 1);
}

TEST_CASE("frame scheduler: pending frames win over later deadlines")
{
    FrameScheduler scheduler;
    scheduler.requestFrameAt(t0 + 1s);
    scheduler.requestFrame();
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration::zero());
    CHECK(renderDue(scheduler, t0) == 1);
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration(1s));
}

TEST_CASE("frame scheduler: hidden windows get no frames until they're visible again")
{
    FrameScheduler scheduler;
    scheduler.setVisible(false);
    scheduler.noteInput();
    scheduler.requestFrameAt(t0 + 10ms);
    CHECK_FALSE(scheduler.frameDue(t0 + 1s));
    CHECK_FALSE(scheduler.timeUntilNextFrame(t0 + 1s).has_value());

    scheduler.setVisible(true);
    CHECK(scheduler.visible());
    CHECK(renderDue(scheduler, t0 + 1s) == FrameScheduler::settleFrames);
}

TEST_CASE("frame scheduler: becoming visible repaints, staying visible doesn't")
{
    FrameScheduler scheduler;
    scheduler.setVisible(true);
    CHECK_FALSE(scheduler.frameDue(t0));
    scheduler.setVisible(false);
    scheduler.setVisible(true);
    CHECK(renderDue(scheduler, t0) == FrameScheduler::settleFrames);
}

TEST_CASE("frame scheduler: animation frames are capped at the animation rate")
{
    FrameScheduler scheduler;
    scheduler.setAnimationInterval(33ms);

    // No previous frame: animate right away.
    scheduler.requestAnimationFrame(t0);
    CHECK(renderDue(scheduler, t0) == 1);

    // Asking again right after a frame waits for the interval.
    scheduler.requestAnimationFrame(t0 + 1ms);
    CHECK_FALSE(scheduler.frameDue(t0 + 1ms));
    CHECK(scheduler.timeUntilNextFrame(t0 + 1ms) == Duration(32ms));
    CHECK(renderDue(scheduler, t0 + 33ms) == 1);

    // A slow frame doesn't make the next one wait any longer.
    scheduler.requestAnimationFrame(t0 + 100ms);
    CHECK(scheduler.timeUntilNextFrame(t0 + 100ms) == Duration::zero());
}

TEST_CASE("frame scheduler: without an animation cap, animation frames follow vsync")
{
    FrameScheduler scheduler;
    scheduler.frameRendered(t0);
    scheduler.requestAnimationFrame(t0);
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration::zero());
}

TEST_CASE("frame scheduler: the minimum frame interval paces frames without vsync")
{
    FrameScheduler scheduler;
    scheduler.setMinFrameInterval(16ms);
    scheduler.noteInput();
    CHECK(renderDue(scheduler, t0) == 1);
    CHECK_FALSE(scheduler.frameDue(t0 + 5ms));
    CHECK(scheduler.timeUntilNextFrame(t0 + 5ms) == Duration(11ms));
    CHECK(renderDue(scheduler, t0 + 16ms) == 1);
}

TEST_CASE("frame scheduler: a runaway caller can't grow the request list without bound")
{
    FrameScheduler scheduler;
    for (int i = 0; i < 1000; ++i) {
        scheduler.requestFrameAt(t0 + std::chrono::milliseconds(1000 - i));
    }
    CHECK(scheduler.pendingDeadlines() == 64);
    // The earliest requests are the ones kept.
    CHECK(scheduler.timeUntilNextFrame(t0) == Duration(1ms));
}

} // namespace
} // namespace flipsid::ui
