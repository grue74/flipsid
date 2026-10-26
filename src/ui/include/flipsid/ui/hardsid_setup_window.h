// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Help > HardSID USB Help... (DESIGN §7.3 "USB transport and per-platform setup"), on two
// pages:
//  - Access (#419), from a row whose open was refused: what this system needs before
//    flipSID may open the unit (Linux's udev rule, Windows' WinUSB driver; macOS none),
//    every command on a line of its own with a Copy button. README.md and the packages'
//    README.txt carry every system's, the same rule among them (a test keeps them so).
//  - Dropouts (#421), from the status bar's warning: a USB sound card on the HardSID's
//    controller that can't get its bandwidth, and where to plug things instead.

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace flipsid::ui {

// The rule that gives the logged-in user the HardSID USB units (4U 6581:8580, UPlay 8581,
// Uno 8582). "uaccess" is systemd-logind's: the seat's user, without a group to join. The
// file is numbered under 73, where systemd's own rules act on the tag.
inline constexpr const char* hardsidUdevRule =
    R"(SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]", TAG+="uaccess")";
inline constexpr const char* hardsidUdevRuleFile = "/etc/udev/rules.d/70-hardsid.rules";
// Without systemd-logind the tag does nothing: every user may open the units instead.
inline constexpr const char* hardsidUdevRuleNoLogind =
    R"(SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]", MODE="0666")";

enum class HardSidHelpTopic : std::uint8_t { Access, Dropouts };

class HardSidSetupWindow {
public:
    // Opens it with that page in front.
    void open(HardSidHelpTopic topic = HardSidHelpTopic::Access);
    bool isOpen() const { return open_; }
    void draw();

private:
    bool open_ = false;
    bool focus_ = false;
    std::optional<HardSidHelpTopic> select_; // open()'s page, put in front at the next draw
    std::string copied_;    // the command last copied, said so beside it
    double copiedAt_ = 0.0; // when (ImGui's time)
};

inline constexpr const char* hardsidSetupWindowName = "HardSID USB Help";

} // namespace flipsid::ui
