// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/player_frames.h>

#include <flipsid/ui/format.h>

#include <algorithm>

namespace flipsid::ui {

void PlayerFrames::schedule(FrameScheduler& scheduler, TimePoint now, const PlayerSnapshot& player,
                            bool outputOpen)
{
    std::optional<TimePoint> next;
    const bool transition = (player.busy || player.switchingEngine) && outputOpen;
    if (transition || player.activity != PlayerActivity::Idle) {
        next = now + busyPollInterval;
    }
    if (player.state == PlayState::Playing && outputOpen) {
        const TimePoint tick =
            now + std::chrono::milliseconds(msUntilNextSecond(player.positionMs)) + secondTickSlack;
        next = next ? std::min(*next, tick) : tick;
    }
    if (!next) {
        return;
    }
    // Asked for about then already, and still pending: a request stays until a frame that
    // started at or after it (FrameScheduler::frameRendered()).
    if (requested_ && *requested_ > now && *requested_ <= *next + secondTickSlack) {
        return;
    }
    scheduler.requestFrameAt(*next);
    requested_ = next;
}

} // namespace flipsid::ui
