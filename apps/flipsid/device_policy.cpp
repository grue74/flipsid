// SPDX-License-Identifier: GPL-2.0-or-later

#include "device_policy.h"

namespace flipsid {

DeviceIdlePolicy::Action DeviceIdlePolicy::update(Clock::time_point now, bool deviceRunning,
                                                  bool playing, bool busy)
{
    if (!deviceRunning) {
        stopAt_.reset();
        if (stoppedIdle_ && busy) {
            // Something the player can't finish without the device (see the class comment),
            // e.g. a transition the worker started by itself.
            stoppedIdle_ = false;
            return Action::Start;
        }
        return Action::None;
    }
    stoppedIdle_ = false;
    if (playing || busy) {
        stopAt_.reset();
        return Action::None;
    }
    if (!stopAt_) {
        stopAt_ = now + idleStop;
        return Action::None;
    }
    if (now < *stopAt_) {
        return Action::None;
    }
    stopAt_.reset();
    stoppedIdle_ = true;
    return Action::Stop;
}

bool DeviceIdlePolicy::startBeforeCommand()
{
    if (!stoppedIdle_) {
        return false;
    }
    stoppedIdle_ = false;
    return true;
}

void DeviceIdlePolicy::deviceOpened()
{
    stopAt_.reset();
    stoppedIdle_ = false;
}

ReopenPolicy::Action ReopenPolicy::deviceLost(Clock::time_point now)
{
    if (lastReopen_ && now - *lastReopen_ < reopenBackoff) {
        return Action::LeaveToUser;
    }
    lastReopen_ = now;
    return Action::Reopen;
}

RatePolicy::Action RatePolicy::deviceChanged(std::uint32_t streamRate, std::uint32_t ownRate,
                                             bool changeIsFree)
{
    if (ownRate == streamRate) {
        pending_ = false;
        return Action::None;
    }
    pending_ = !changeIsFree;
    return changeIsFree ? Action::ReopenNow : Action::AtNextTransition;
}

bool RatePolicy::reopenBeforeTransition()
{
    const bool due = pending_;
    pending_ = false;
    return due;
}

} // namespace flipsid
