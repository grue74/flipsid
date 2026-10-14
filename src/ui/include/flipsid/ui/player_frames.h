// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The frames the UI draws for the player's sake (DESIGN §5.1), on top of the ones input
// asks for: while a tune plays, one when the position display reaches its next whole
// second and one every playing interval (the seek bar and a scrolling title), and a poll
// every busyPollInterval while the player is busy with a transition,
// which its render thread finishes without telling anyone (it mustn't take locks). Pure
// logic with the time passed in, so it's unit-tested without a window. UI thread only.

#pragma once

#include <flipsid/player/player.h>
#include <flipsid/ui/frame_scheduler.h>

#include <chrono>
#include <optional>

namespace flipsid::ui {

class PlayerFrames {
public:
    using TimePoint = FrameScheduler::TimePoint;

    static constexpr auto busyPollInterval = std::chrono::milliseconds(100);
    // The audible position moves in device periods (about 10 ms), and at the tick the
    // position may still be a period short of the second. Asking this long after the
    // second turns (a period plus a 60 Hz vsync, and some) makes the frame show it.
    static constexpr auto secondTickSlack = std::chrono::milliseconds(35);

    // Asks the scheduler for the next frame the player needs, given what the snapshot
    // says now. Call it on every loop pass and after every frame, with the snapshot the
    // frame showed. Without an output nothing is polled: there's no ring, so the render
    // thread can't finish a transition, and the worker's own work (loading, seeking)
    // wakes the UI when it's done.
    void schedule(FrameScheduler& scheduler, TimePoint now, const PlayerSnapshot& player,
                  bool outputOpen);

    // The time between frames while a tune plays (1 / Settings::playingFps); zero: only
    // the whole seconds.
    void setPlayingInterval(FrameScheduler::Duration interval) { playingInterval_ = interval; }

    // The latest time asked for, for tests.
    std::optional<TimePoint> requested() const { return requested_; }

private:
    std::optional<TimePoint> requested_;
    FrameScheduler::Duration playingInterval_{};
};

} // namespace flipsid::ui
