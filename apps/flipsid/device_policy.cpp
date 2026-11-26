// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "device_policy.h"

#include <algorithm>
#include <utility>

namespace flipsid {

DeviceIdlePolicy::Action DeviceIdlePolicy::update(Clock::time_point now, bool deviceRunning,
                                                  bool playing, bool busy, bool onBattery)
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
        stopAt_ = now + (onBattery ? idleStopOnBattery : idleStopOnMains);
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

void NullDevicePolicy::opened(Clock::time_point now, std::vector<std::string> devices)
{
    std::ranges::sort(devices);
    devices_ = std::move(devices);
    nextProbe_ = now + probeInterval;
    open_ = true;
}

void NullDevicePolicy::closed()
{
    open_ = false;
    devices_.clear();
}

std::optional<NullDevicePolicy::Clock::time_point> NullDevicePolicy::probeDue(bool deviceRunning) const
{
    // Chosen, a due time would stay in the past, and the main loop would never wait.
    return open_ && deviceRunning && !chosen_ ? std::optional(nextProbe_) : std::nullopt;
}

bool NullDevicePolicy::probed(Clock::time_point now, std::vector<std::string> devices)
{
    if (!open_ || chosen_) {
        return false;
    }
    nextProbe_ = now + probeInterval;
    std::ranges::sort(devices);
    if (devices == devices_) {
        return false;
    }
    // Something new (a device, or another default) is worth an open; a device that only
    // went away can't be what makes the open work.
    const bool gained = !std::ranges::includes(devices_, devices);
    devices_ = std::move(devices);
    return gained;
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

void DropoutWatch::Events::add(Clock::time_point now, Clock::duration window, std::size_t toWarn)
{
    if (!times.empty() && now - times.back() >= quiet) {
        on = false; // a quiet spell ended the last bout
    }
    times.push_back(now);
    while (now - times.front() > std::chrono::minutes(1)) {
        times.pop_front();
    }
    const auto inWindow = std::ranges::count_if(times, [&](Clock::time_point t) { return now - t <= window; });
    on = on || static_cast<std::size_t>(inWindow) >= toWarn;
}

void DropoutWatch::rerouted(Clock::time_point now)
{
    reroutes_.add(now, rerouteWindow, reroutesToWarn);
}

void DropoutWatch::underruns(std::uint64_t total, Clock::time_point now)
{
    if (lastUnderruns_ && total > *lastUnderruns_) {
        // Several since the last look count as several.
        for (std::uint64_t i = *lastUnderruns_; i < total && i - *lastUnderruns_ < underrunsToWarn; ++i) {
            underruns_.add(now, underrunWindow, underrunsToWarn);
        }
    }
    lastUnderruns_ = total;
}

DropoutWatch::Warning DropoutWatch::warning(Clock::time_point now) const
{
    if (reroutes_.active(now)) {
        return Warning::AudioDropouts;
    }
    return underruns_.active(now) ? Warning::SidStarved : Warning::None;
}

std::size_t DropoutWatch::recentReroutes(Clock::time_point now) const
{
    return static_cast<std::size_t>(std::ranges::count_if(
        reroutes_.times, [&](Clock::time_point t) { return now - t <= std::chrono::minutes(1); }));
}

std::optional<DropoutWatch::Clock::time_point> DropoutWatch::changesAt() const
{
    std::optional<Clock::time_point> at;
    for (const Events* events : {&reroutes_, &underruns_}) {
        if (events->on && !events->times.empty()) {
            const Clock::time_point off = events->times.back() + quiet;
            at = at ? std::min(*at, off) : off;
        }
    }
    return at;
}

} // namespace flipsid
