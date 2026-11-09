// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The raised priority of a thread that feeds audio or SID hardware on a deadline: the
// player's render thread (150 ms of ring) and the SID-out service thread (the unit's
// 100 ms queue). DESIGN §2.1, "Underruns under full CPU load". Always on, no setting.
//
//     void run()
//     {
//         platform::TimeCriticalThread priority;
//         priority.setMmcss(true);   // a first try, to log what the thread can get
//         logInfo("render thread at %s", priority.describe());
//         priority.setMmcss(false);
//         ...                        // setMmcss(playing) as playback starts and stops
//     }
//
// Windows: THREAD_PRIORITY_HIGHEST for the thread's life, and MMCSS "Pro Audio" (avrt, no
// admin) while it plays, which lifts the thread into the real-time range and leaves the
// rest of the system its share (SystemResponsiveness, 20 % by default). Only while it
// plays, because a registered task has effects on the whole system: Windows may throttle
// other network traffic (NetworkThrottlingIndex) and raise the timer resolution (the
// task's Clock Rate). macOS: QoS user-interactive (a time-constraint policy is #427).
// Linux: the default, since raising it needs privileges (#200).

#pragma once

namespace flipsid::platform {

// Make, use and destroy it on the thread it raises. One per thread.
class TimeCriticalThread {
public:
    TimeCriticalThread() noexcept;
    ~TimeCriticalThread();
    TimeCriticalThread(const TimeCriticalThread&) = delete;
    TimeCriticalThread& operator=(const TimeCriticalThread&) = delete;

    // Registers the thread with MMCSS or lets it go; no-op when it's already so, and
    // elsewhere than Windows. Neither allocates nor locks, so a real-time thread may call
    // it. After one refusal it doesn't try again: the thread keeps what it has.
    void setMmcss(bool on) noexcept;
    bool mmcss() const noexcept { return mmcss_ != nullptr; }

    // For the log: "THREAD_PRIORITY_HIGHEST, MMCSS Pro Audio", "THREAD_PRIORITY_HIGHEST
    // (MMCSS refused, error 1552)", "QoS user-interactive", "default priority".
    const char* describe() const noexcept { return mmcss() ? withMmcss_ : without_; }

private:
    void* mmcss_ = nullptr;  // the AvSetMmThreadCharacteristicsW handle
    bool refused_ = false;
    // Both made before they're needed: formatting may take the C runtime's locale.
    char without_[80] = "default priority";
    char withMmcss_[sizeof(without_) + sizeof(", MMCSS Pro Audio")] = "default priority";
};

} // namespace flipsid::platform
