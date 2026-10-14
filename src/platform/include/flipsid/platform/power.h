// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The operating system's power side (DESIGN §7.3, "Failures as built"), for SID hardware
// that the host drives: the unit has a power supply of its own, so a note left on sounds
// for as long as the computer sleeps, and a service thread that the system throttles
// starves the unit's 100 ms queue.
//
//     platform::SystemPower power({[&] { service.suspend(); }, [&] { service.resume(); }});
//     platform::ActivityHold hold;
//     hold.set(tunePlaysOnTheUnit, "Playing on SID hardware");
//
// macOS only so far. On Windows and Linux both classes do nothing (SystemPower::watching()
// is false): the service's own guard against a host that stood still covers the wake.

#pragma once

#include <functional>
#include <memory>

namespace flipsid::platform {

// Tells when the computer is about to sleep and when it woke.
//
// macOS: IORegisterForSystemPower on the main run loop, so make it on the main thread;
// the handlers run there, from inside the event pump. The system waits for `willSleep` to
// return (it gives 30 s; take far less), then sleeps. A sleep the user or the lid forces
// can't be refused, and isn't.
class SystemPower {
public:
    struct Handlers {
        std::function<void()> willSleep;
        std::function<void()> didWake;
    };

    explicit SystemPower(Handlers handlers);
    ~SystemPower();
    SystemPower(const SystemPower&) = delete;
    SystemPower& operator=(const SystemPower&) = delete;

    // False where there is no implementation, or the registration failed.
    bool watching() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// While held, the system doesn't put the app into App Nap (timers coalesced, threads
// throttled while its window is hidden or covered) and doesn't sleep the computer for
// idleness; the display may still sleep. What a running audio stream gets for free, and a
// stream of USB packages doesn't.
//
// macOS: -[NSProcessInfo beginActivityWithOptions:reason:] with NSActivityUserInitiated
// and NSActivityLatencyCritical. One thread uses an object.
class ActivityHold {
public:
    ActivityHold() = default;
    ~ActivityHold();
    ActivityHold(const ActivityHold&) = delete;
    ActivityHold& operator=(const ActivityHold&) = delete;

    // `reason` shows in `pmset -g assertions`. True when the hold changed.
    bool set(bool on, const char* reason);
    bool held() const noexcept { return token_ != nullptr; }

private:
    void* token_ = nullptr;  // the activity object, retained
};

} // namespace flipsid::platform
