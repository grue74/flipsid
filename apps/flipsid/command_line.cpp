// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "command_line.h"

#include <charconv>

namespace flipsid {
namespace {

bool parseSubtune(std::string_view text, int& subtune)
{
    int value = 0;
    const char* end = text.data() + text.size();
    const auto [ptr, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc() || ptr != end || value < 1 || value > maxSubtune) {
        return false;
    }
    subtune = value;
    return true;
}

} // namespace

CommandLine parseCommandLine(int argc, const char* const* argv)
{
    CommandLine result;
    bool optionsEnded = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];

        if (!optionsEnded && arg.size() > 1 && arg[0] == '-') {
            if (arg == "--") {
                optionsEnded = true;
            } else if (arg == "--version") {
                result.action = CommandLine::Action::Version;
                return result;
            } else if (arg == "--help" || arg == "-h") {
                result.action = CommandLine::Action::Help;
                return result;
            } else if (arg == "--self-test") {
                result.action = CommandLine::Action::SelfTest;
                return result;
            } else if (arg == "--subtune" || arg.starts_with("--subtune=")) {
                std::string_view value;
                if (arg == "--subtune") {
                    if (i + 1 >= argc) {
                        result.error = "--subtune needs a number";
                        return result;
                    }
                    value = argv[++i];
                } else {
                    value = arg.substr(std::string_view("--subtune=").size());
                }
                if (!parseSubtune(value, result.subtune)) {
                    result.error = "--subtune needs a number from 1 to " +
                                   std::to_string(maxSubtune) + ", got '" + std::string(value) +
                                   "'";
                    return result;
                }
            } else if (arg.starts_with("-psn_")) {
                // Older macOS passes a process serial number to apps started from Finder.
            } else {
                result.error = "unknown option '" + std::string(arg) + "'";
                return result;
            }
            continue;
        }

        if (!result.file.empty()) {
            result.error = "only one file can be given, got '" + result.file + "' and '" +
                           std::string(arg) + "'";
            return result;
        }
        result.file = arg;
    }
    return result;
}

std::string_view usageText()
{
    return "Usage: flipsid [--subtune N] [file.sid]\n"
           "       flipsid --version | --help | --self-test\n"
           "\n"
           "  --subtune N   play subtune N (1-256) instead of the tune's start song, or\n"
           "                the one its file name gives (Tune.3.sid plays subtune 3)\n"
           "  --version     print the version and exit\n"
           "  --self-test   draw the UI in a hidden window, list audio devices, and exit\n"
           "  -h, --help    show this help\n";
}

} // namespace flipsid
