// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > Playback Priority Help... (Linux only; DESIGN §2.1, "Built for Linux", #200): what
// priority flipSID's audio threads get from this system's limits, and the one-time setup
// that allows them real time, per distribution, every command on a line of its own with
// a Copy button as in the HardSID USB Help. Only setup that gives the user's account the
// limits: never flipSID itself run as root.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace flipsid::ui {

enum class PriorityDistro : std::uint8_t { Arch, Debian, Fedora, OpenSuse, Other };

// From /etc/os-release's ID and ID_LIKE: the tab in front when the window opens.
PriorityDistro distroFromOsRelease(std::string_view osRelease);

// From platform::priorityLimits(), which the app reads while the window is open: the
// limits change only at a new login, but the window then says so without a restart.
struct PriorityHelpView {
    int realtime = 0; // the SCHED_FIFO priority the threads take; 0: real time not allowed
    int nice = 0;     // what they run at without real time
    bool realtimeRefused = false; // the limits allow it, the kernel refuses it
    PriorityDistro distro = PriorityDistro::Other;
};

// The generic setup, for distributions without a package for it: a group of its own (as
// Arch's realtime-privileges has), so nothing else's limits change; not "audio", which on
// systemd distributions also gives every session the sound devices. PipeWire's values
// (rtprio 95, nice -19): pam_limits applies a group's lines in file order, so a 99- file
// with a weaker nice would lower PipeWire's own for a user in both groups. Our threads
// take -11 of it.
inline constexpr const char* priorityGroup = "realtime";
inline constexpr const char* priorityLimitsFile = "/etc/security/limits.d/99-realtime.conf";
inline constexpr const char* priorityLimitsLines = "'@realtime - rtprio 95' '@realtime - nice -19'";

class PriorityHelpWindow {
public:
    void open();
    bool isOpen() const { return open_; }
    void draw(const PriorityHelpView& view);

private:
    bool open_ = false;
    bool focus_ = false;
    bool select_ = false; // open(): put the view's distribution in front at the next draw
    bool showVerify_ = false; // a setup's "Go to Verify": that tab in front at the next draw
    std::string copied_;    // the command last copied, said so beside it
    double copiedAt_ = 0.0; // when (ImGui's time)
};

inline constexpr const char* priorityHelpWindowName = "Playback Priority Help";

} // namespace flipsid::ui
