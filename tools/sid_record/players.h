// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The sides of a recording session (README.md): what plays a tune for a take.
//
//   flipsid   flipSID's scripted run (#436) on a HardSID entry; it ends the take itself
//   ultimate  a C64 with an Ultimate, over its REST API: runners:sidplay, machine:reset
//   acid64c   ACID64's console player (Windows), stopped with Escape in its console
//   manual    the user starts and stops the tune by hand, prompted in the terminal

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::record {

struct Take {
    std::filesystem::path tune;
    std::string tuneLabel; // for prompts
    std::uint32_t subtune = 0; // 0: the start song
    double seconds = 0;
    std::filesystem::path playerLog; // where a player process's output goes
};

struct SideConfig {
    std::string name;   // as the session names it: "hardsid", "c64", ...
    std::string player; // flipsid, ultimate, acid64c, manual
    std::string exe;    // flipsid, acid64c
    std::vector<std::string> args; // more arguments for the program
    // flipsid
    std::string output;
    std::uint8_t socket = 0;
    std::string pitch;
    // ultimate
    std::string host;
    std::string password;
    // acid64c: "-d" device numbers, e.g. "1" or "1,2"
    std::string device;
};

class Player {
public:
    virtual ~Player() = default;
    // Before the first take: the program is there, the device answers. Prints what it found.
    virtual bool check(std::string& error) = 0;
    virtual bool start(const Take& take, std::string& error) = 0;
    // flipsid ends its own take; the others play until stop().
    virtual bool endsItself() const { return false; }
    // For one that ends itself: true once it has, false on a timeout or a failed take.
    virtual bool waitForEnd(std::chrono::milliseconds, std::string&) { return true; }
    virtual bool stop(std::string& error) = 0;
    // What start() ran, for the manifest.
    const std::string& command() const { return command_; }
    std::optional<int> exitCode() const { return exitCode_; }

protected:
    std::string command_;
    std::optional<int> exitCode_;
};

// nullptr with error set for an unknown player or a missing setting.
std::unique_ptr<Player> makePlayer(const SideConfig& config, std::string& error);

} // namespace flipsid::record
