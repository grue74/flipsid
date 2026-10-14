// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Decides when the UI renders (DESIGN §5.1). The event loop sleeps in
// SDL_WaitEventTimeout() for as long as timeUntilNextFrame() allows and renders only when
// frameDue() says so:
//
// - after input, a few frames so ImGui settles: a click needs one frame to register and
//   one to show, and an auto-sized popup measures itself on its first frame;
// - at requested times, e.g. the next whole second of the playback position;
// - at a capped rate while something animates (requestAnimationFrame());
// - never while the window is hidden, minimized or fully covered.
//
// With nothing to do the loop waits for the next event with no timeout: zero frames and
// zero wake-ups when idle. Pure logic with the time passed in, so it's unit-tested
// without a window. UI thread only.

#pragma once

#include <chrono>
#include <optional>
#include <vector>

namespace flipsid::ui {

class FrameScheduler {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;

    // Frames rendered after each input event. ImGui needs 2-3 for some interactions.
    static constexpr int settleFrames = 3;

    // Input or a window event arrived: render settleFrames frames.
    void noteInput();

    // Render one more frame as soon as possible (e.g. a worker thread's state changed).
    void requestFrame();

    // Render a frame at (or right after) the given time. Requests stay until they're due,
    // so the earliest one wins without losing later ones.
    void requestFrameAt(TimePoint when);

    // The next frame of an animation: as soon as possible, but no sooner than the
    // animation interval after the previous frame. Call it again from each frame while
    // the animation runs.
    void requestAnimationFrame(TimePoint now);

    // The shortest time between animation frames (the animation rate cap, lower on
    // battery). Zero leaves pacing to vsync.
    void setAnimationInterval(Duration interval);

    // The shortest time between any two frames. Only needed when vsync isn't available,
    // so continuous rendering can't spin the CPU. Zero (the default) = no limit.
    void setMinFrameInterval(Duration interval);

    // Hidden, minimized or occluded windows get no frames; becoming visible again renders
    // settleFrames frames.
    void setVisible(bool visible);
    bool visible() const { return visible_; }

    bool frameDue(TimePoint now) const;

    // How long the event loop may sleep before the next frame is due: std::nullopt means
    // "until the next event", zero means "render now".
    std::optional<Duration> timeUntilNextFrame(TimePoint now) const;

    // Call after each rendered frame, with the time the frame started: before it read the
    // state it shows. It satisfies the requests due by then, and only those: one that fell
    // due while the frame was being built or waited for vsync (which can take tens of ms)
    // asked for something the frame may not show yet, so it stays.
    void frameRendered(TimePoint frameStart);

    // Outstanding timed requests, for tests and diagnostics.
    std::size_t pendingDeadlines() const { return deadlines_.size(); }

private:
    TimePoint earliestFrameTime() const;

    // Timed requests beyond this many are dropped (latest first). Immediate-mode UI code
    // re-requests every frame, so this only guards against a runaway caller.
    static constexpr std::size_t maxDeadlines = 64;

    int pendingFrames_ = 0;
    std::vector<TimePoint> deadlines_; // sorted, earliest first
    std::optional<TimePoint> lastFrame_;
    Duration animationInterval_{};
    Duration minFrameInterval_{};
    bool visible_ = true;
};

} // namespace flipsid::ui
