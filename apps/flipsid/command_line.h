// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipsid [--subtune N] [file.sid] | --version | --help | --self-test
//
// A scripted run (#436, DESIGN §7.3, "The recording tool") plays one tune for a set time
// and quits, for sid_record's sessions:
//
//   flipsid --play-seconds S [--output NAME] [--socket N] [--pitch raw|corrected]
//           [--subtune N] file.sid
//
// It reads the settings but never writes them, so the run's choices (the output, no
// fades, no song ends) last only as long as it does.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid {

struct ScriptedRun {
    double seconds = 0; // of the tune's own time, then quit
    // A HardSID entry's name or id: only it plays (every other HardSID and Ultimate is
    // unticked for the run, and the local output is off); "emulation": none plays, and the
    // local output is on. Empty: as the settings have it.
    std::string output;
    std::uint8_t socket = 0;      // "Play on" for the output, 1-4; 0: the automatic plan
    std::optional<bool> rawPitch; // the output's pitch; nullopt: as set

    bool operator==(const ScriptedRun&) const = default;
};

struct CommandLine {
    enum class Action { Run, Version, Help, SelfTest };

    Action action = Action::Run;
    std::string file;  // UTF-8; empty = none
    int subtune = 0;   // 0 = the tune's start song (or its file name's, "Tune.3.sid")
    std::optional<ScriptedRun> scripted; // --play-seconds and the options that need it
    bool newInstance = false; // --new-instance: a player of its own beside a running one (#475)
    std::string settingsDir;  // --settings-dir DIR: settings, playlists, layout and log there
    std::string error; // set when the command line is invalid (exit code 2)
};

// PSID allows up to 256 subtunes.
inline constexpr int maxSubtune = 256;

// argv is UTF-8 (SDL_main converts it on Windows). --version, --help and --self-test end
// parsing; "--" ends the options, so a file name may start with "-".
CommandLine parseCommandLine(int argc, const char* const* argv);

std::string_view usageText();

} // namespace flipsid
