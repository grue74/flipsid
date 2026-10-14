// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// When the app runs, stops and reopens the audio device: pure decisions with the time
// passed in, so they're unit-tested without a device. The app carries them out.

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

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

// The null audio device (DESIGN §7.3, #297): AudioOutput's device that takes the audio in
// real time and plays nothing. It stands in when no real device opens while SID hardware
// plays the tune, since the audio ring is what paces the player and so the hardware. The
// real device is tried again when the system's list of devices has changed: an open that
// fails again costs the hardware a gap, so it isn't tried on a timer. The list is asked
// for every probeInterval, and only while the null device runs (that is, while a tune
// plays), so a paused app doesn't wake for it.
class NullDevicePolicy {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto probeInterval = std::chrono::seconds(2);

    // After an open that left no real device: whether the null device opens. forced: the
    // debug action, which needs no hardware.
    static bool wanted(bool sidHardwareTicked, bool forced) { return sidHardwareTicked || forced; }

    // The null device was opened. devices: the real devices listed just then, one string
    // each (an id, marked if it's the default; any order).
    void opened(Clock::time_point now, std::vector<std::string> devices);
    // A real device is open again, or nothing is.
    void closed();

    // When to list the real devices next, while the null device runs.
    std::optional<Clock::time_point> probeDue(bool deviceRunning) const;
    // The list as it is now: whether to try the real device again. A list that only lost
    // devices, or is empty, isn't worth a try.
    bool probed(Clock::time_point now, std::vector<std::string> devices);

private:
    bool open_ = false;
    Clock::time_point nextProbe_;
    std::vector<std::string> devices_; // sorted
};

// The stream's sample rate (DESIGN §2.1): the device's own, so the engines resample straight
// to it (their resamplers beat miniaudio's linear one) and nothing converts. But a new rate
// makes the player recreate what plays, which re-emulates the subtune from its start: a
// minute into a tune that's a gap of about 3 s (reSIDfp). So while a tune plays, or is
// paused in it, a device with another rate gets the stream's rate and miniaudio converts;
// the stream moves to the device's rate at the next transition that starts over anyway (a
// load, subtune change, stop or seek). With nothing loaded, or stopped at the start of a
// subtune, it moves at once.
class RatePolicy {
public:
    // The rate to open a device at (AudioOutput::OpenParams::sampleRate): 0, its own rate,
    // when a change costs nothing or there's no stream yet, otherwise the stream's rate.
    static std::uint32_t openRate(std::uint32_t streamRate, bool changeIsFree)
    {
        return changeIsFree ? 0 : streamRate;
    }

    enum class Action {
        None,             // the stream runs at the device's rate (or the fallback for it)
        ReopenNow,        // reopen at the device's rate
        AtNextTransition, // miniaudio converts until then (reopenBeforeTransition())
    };

    // After every open and reroute. streamRate: what the stream runs at; ownRate: what it
    // would run at when opened at the device's own rate (AudioOutput::streamRateFor()).
    Action deviceChanged(std::uint32_t streamRate, std::uint32_t ownRate, bool changeIsFree);

    // The app is about to send the player a transition: whether to reopen at the device's
    // rate first. True once per change.
    bool reopenBeforeTransition();
    // Every frame: whether to reopen now that a change is free although no transition came
    // (the tune stopped by itself, after an emulation failure). True once per change.
    bool reopenOnceFree(bool changeIsFree) { return changeIsFree && reopenBeforeTransition(); }
    bool pending() const { return pending_; }

private:
    bool pending_ = false;
};

} // namespace flipsid
