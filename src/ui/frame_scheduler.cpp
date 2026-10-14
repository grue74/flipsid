// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/frame_scheduler.h>

#include <algorithm>

namespace flipsid::ui {

void FrameScheduler::noteInput()
{
    pendingFrames_ = std::max(pendingFrames_, settleFrames);
}

void FrameScheduler::requestFrame()
{
    pendingFrames_ = std::max(pendingFrames_, 1);
}

void FrameScheduler::requestFrameAt(TimePoint when)
{
    auto it = std::lower_bound(deadlines_.begin(), deadlines_.end(), when);
    if (it != deadlines_.end() && *it == when) {
        return;
    }
    if (deadlines_.size() >= maxDeadlines) {
        if (it == deadlines_.end()) {
            return;
        }
        deadlines_.pop_back();
        it = std::lower_bound(deadlines_.begin(), deadlines_.end(), when);
    }
    deadlines_.insert(it, when);
}

void FrameScheduler::requestAnimationFrame(TimePoint now)
{
    if (animationInterval_ <= Duration::zero() || !lastFrame_) {
        requestFrame();
        return;
    }
    requestFrameAt(std::max(now, *lastFrame_ + animationInterval_));
}

void FrameScheduler::setAnimationInterval(Duration interval)
{
    animationInterval_ = std::max(interval, Duration::zero());
}

void FrameScheduler::setMinFrameInterval(Duration interval)
{
    minFrameInterval_ = std::max(interval, Duration::zero());
}

void FrameScheduler::setVisible(bool visible)
{
    if (visible && !visible_) {
        noteInput();
    }
    visible_ = visible;
}

FrameScheduler::TimePoint FrameScheduler::earliestFrameTime() const
{
    return lastFrame_ ? *lastFrame_ + minFrameInterval_ : TimePoint::min();
}

bool FrameScheduler::frameDue(TimePoint now) const
{
    if (!visible_) {
        return false;
    }
    const bool wanted = pendingFrames_ > 0 || (!deadlines_.empty() && deadlines_.front() <= now);
    return wanted && now >= earliestFrameTime();
}

std::optional<FrameScheduler::Duration> FrameScheduler::timeUntilNextFrame(TimePoint now) const
{
    if (!visible_) {
        return std::nullopt;
    }
    TimePoint next;
    if (pendingFrames_ > 0) {
        next = now;
    } else if (!deadlines_.empty()) {
        next = deadlines_.front();
    } else {
        return std::nullopt;
    }
    next = std::max(next, earliestFrameTime());
    return next <= now ? Duration::zero() : next - now;
}

void FrameScheduler::frameRendered(TimePoint frameStart)
{
    lastFrame_ = frameStart;
    if (pendingFrames_ > 0) {
        --pendingFrames_;
    }
    const auto firstLater = std::upper_bound(deadlines_.begin(), deadlines_.end(), frameStart);
    deadlines_.erase(deadlines_.begin(), firstLater);
}

} // namespace flipsid::ui
