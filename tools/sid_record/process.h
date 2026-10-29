// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The players a session starts as processes of their own: flipSID's scripted run, and
// acid64c. CreateProcessW on Windows, posix_spawn elsewhere.
//
// acid64c has no time limit and quits on Escape, read from its console. sendEscape()
// types it there: Windows lets a process attach to one console only, so a helper (this
// executable again, `sid_record send-escape PID`, without a console of its own) attaches
// to the player's console and writes the key into its input. Windows only, as is acid64c.

#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::record {

class Process {
public:
    struct Options {
        // Where stdout and stderr go (created, replaced); empty: inherited.
        std::filesystem::path outputFile;
        // A console of its own (Windows), for a console program that reads keys from it.
        bool newConsole = false;
    };

    Process();
    ~Process(); // terminates a process still running
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // argv[0] is the program's path. On failure returns false and sets error.
    bool start(const std::vector<std::string>& argv, const Options& options, std::string& error);
    // Its exit code once it has ended within `timeout`; nullopt while it still runs.
    std::optional<int> wait(std::chrono::milliseconds timeout);
    bool running();
    // Asks it to quit as a user would: WM_CLOSE to its windows on Windows, SIGTERM
    // elsewhere. flipSID then silences the SID hardware on its way out; terminate() can't.
    void requestQuit();
    void terminate();
    // Windows: Escape into its console (Options::newConsole); false where that can't be done.
    bool sendEscape(std::string& error);
    long pid() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The command line as one string, for the log and the manifest.
std::string describeCommand(const std::vector<std::string>& argv);

// `sid_record send-escape PID`: the helper sendEscape() runs. Returns the exit code.
int sendEscapeToConsoleOf(long pid);

// This executable's own path, for the helper.
std::filesystem::path ownExecutable();

} // namespace flipsid::record
