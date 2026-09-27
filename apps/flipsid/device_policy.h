// SPDX-License-Identifier: GPL-2.0-or-later
//
// When the app runs, stops and reopens the audio device: pure decisions with the time
// passed in, so they're unit-tested without a device. The app carries them out.

#pragma once

#include <chrono>
#include <optional>

namespace flipsid {

// The audio device runs only while something plays or is about to (DESIGN §5.1). A
// running output keeps the machine from idle sleep (macOS: coreaudiod's
// PreventUserIdleSystemSleep) and wakes its audio thread every period, so after idleStop
// without playing it's stopped. It must run again before anything plays, and also while a
// transition is in flight: the device callback applies the flush a seek, stop, subtune
// change or engine switch makes, and until it does the player stays busy.
class DeviceIdlePolicy {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto idleStop = std::chrono::seconds(5);

    enum class Action { None, Stop, Start };

    // deviceRunning: the output's state is Running. playing: the player's state is
    // Playing. busy: PlayerSnapshot::busy.
    Action update(Clock::time_point now, bool deviceRunning, bool playing, bool busy);

    // The app is about to give the player a command that plays or makes a transition:
    // whether to start the device first (it was stopped by this policy).
    bool startBeforeCommand();

    // The device was opened afresh, or started by other means.
    void deviceOpened();

    // When update() must run next to stop the device, if a stop is pending.
    std::optional<Clock::time_point> stopDue() const { return stopAt_; }
    bool stoppedIdle() const { return stoppedIdle_; }

private:
    std::optional<Clock::time_point> stopAt_;
    bool stoppedIdle_ = false;
};

// What to do when the device is lost (unplugged, driver reset): reopen it at once, unless
// it was lost again within reopenBackoff of the last reopen, which a device that keeps
// failing would otherwise turn into a loop; then it's left to the user (Output > Try
// again). The app falls back to the system default when reopening the chosen device fails.
class ReopenPolicy {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto reopenBackoff = std::chrono::seconds(2);

    enum class Action { Reopen, LeaveToUser };

    Action deviceLost(Clock::time_point now);

private:
    std::optional<Clock::time_point> lastReopen_;
};

} // namespace flipsid
