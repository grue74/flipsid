// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipsid [--subtune N] [file.sid] | --version | --help | --self-test

#pragma once

#include <string>
#include <string_view>

namespace flipsid {

struct CommandLine {
    enum class Action { Run, Version, Help, SelfTest };

    Action action = Action::Run;
    std::string file;  // UTF-8; empty = none
    int subtune = 0;   // 0 = the tune's start song (or its file name's, "Tune.3.sid")
    std::string error; // set when the command line is invalid (exit code 2)
};

// PSID allows up to 256 subtunes.
inline constexpr int maxSubtune = 256;

// argv is UTF-8 (SDL_main converts it on Windows). --version, --help and --self-test end
// parsing; "--" ends the options, so a file name may start with "-".
CommandLine parseCommandLine(int argc, const char* const* argv);

std::string_view usageText();

} // namespace flipsid
