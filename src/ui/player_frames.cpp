// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/player_frames.h>

#include <flipsid/ui/format.h>

#include <algorithm>

namespace flipsid::ui {

void PlayerFrames::schedule(FrameScheduler& scheduler, TimePoint now, const PlayerSnapshot& player,
                            bool outputOpen)
{
    std::optional<TimePoint> next;
    // busy covers an engine switch too, except one that waits for a paused player to play
    // again: nothing changes until then, so nothing to poll for.
    const bool transition = player.busy && outputOpen;
    if (transition || player.activity != PlayerActivity::Idle) {
        next = now + busyPollInterval;
    }
    if (player.state == PlayState::Playing && outputOpen) {
        TimePoint tick =
            now + std::chrono::milliseconds(msUntilNextSecond(player.positionMs)) + secondTickSlack;
        if (playingInterval_ > FrameScheduler::Duration::zero()) {
            tick = std::min(tick, now + playingInterval_);
        }
        next = next ? std::min(*next, tick) : tick;
    }
    if (!next) {
        return;
    }
    // Asked for about then already, and still pending: a request stays until a frame that
    // started at or after it (FrameScheduler::frameRendered()). At a frame rate, "about"
    // is less than a frame.
    const auto slack = playingInterval_ > FrameScheduler::Duration::zero()
                           ? std::min<FrameScheduler::Duration>(secondTickSlack, playingInterval_ / 2)
                           : FrameScheduler::Duration(secondTickSlack);
    if (requested_ && *requested_ > now && *requested_ <= *next + slack) {
        return;
    }
    scheduler.requestFrameAt(*next);
    requested_ = next;
}

} // namespace flipsid::ui
