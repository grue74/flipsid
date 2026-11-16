// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "command_line.h"

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <string>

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

bool parseSeconds(std::string_view text, double& seconds)
{
    // strtod, not from_chars: the double overload needs macOS 26 and we target 11.
    // It wants a terminated string and skips leading spaces, which from_chars didn't.
    if (text.empty() || std::isspace(static_cast<unsigned char>(text.front()))) {
        return false;
    }
    const std::string terminated(text);
    char* end = nullptr;
    const double value = std::strtod(terminated.c_str(), &end);
    // Up to a day: a recording session's longest take is minutes.
    if (*end != '\0' || !(value > 0) || value > 86400) {
        return false;
    }
    seconds = value;
    return true;
}

// "--name value" or "--name=value" into value; false when arg isn't this option.
bool optionValue(std::string_view name, std::string_view arg, int argc, const char* const* argv,
                 int& i, std::string_view& value, std::string& error)
{
    if (arg == name) {
        if (i + 1 >= argc) {
            error = std::string(name) + " needs a value";
            return true;
        }
        value = argv[++i];
        return true;
    }
    if (arg.size() > name.size() && arg.starts_with(name) && arg[name.size()] == '=') {
        value = arg.substr(name.size() + 1);
        return true;
    }
    return false;
}

} // namespace

CommandLine parseCommandLine(int argc, const char* const* argv)
{
    CommandLine result;
    bool optionsEnded = false;
    ScriptedRun scripted;
    bool scriptedOption = false;
    bool playSeconds = false;
    std::string_view optionText;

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
            } else if (arg == "--new-instance") {
                result.newInstance = true;
            } else if (optionValue("--settings-dir", arg, argc, argv, i, optionText, result.error)) {
                if (!result.error.empty()) {
                    return result;
                }
                if (optionText.empty()) {
                    result.error = "--settings-dir needs a folder";
                    return result;
                }
                result.settingsDir = std::string(optionText);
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
            } else if (optionValue("--play-seconds", arg, argc, argv, i, optionText, result.error)) {
                if (!result.error.empty()) {
                    return result;
                }
                if (!parseSeconds(optionText, scripted.seconds)) {
                    result.error = "--play-seconds needs a number of seconds, got '" +
                                   std::string(optionText) + "'";
                    return result;
                }
                playSeconds = true;
            } else if (optionValue("--output", arg, argc, argv, i, optionText, result.error)) {
                if (!result.error.empty()) {
                    return result;
                }
                if (optionText.empty()) {
                    result.error = "--output needs a HardSID entry's name or id, or 'emulation'";
                    return result;
                }
                scripted.output = optionText;
                scriptedOption = true;
            } else if (optionValue("--socket", arg, argc, argv, i, optionText, result.error)) {
                if (!result.error.empty()) {
                    return result;
                }
                if (optionText.size() != 1 || optionText[0] < '1' || optionText[0] > '4') {
                    result.error = "--socket needs a socket from 1 to 4, got '" + std::string(optionText) + "'";
                    return result;
                }
                scripted.socket = static_cast<std::uint8_t>(optionText[0] - '0');
                scriptedOption = true;
            } else if (optionValue("--pitch", arg, argc, argv, i, optionText, result.error)) {
                if (!result.error.empty()) {
                    return result;
                }
                if (optionText != "raw" && optionText != "corrected") {
                    result.error = "--pitch is raw or corrected, got '" + std::string(optionText) + "'";
                    return result;
                }
                scripted.rawPitch = optionText == "raw";
                scriptedOption = true;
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
    if (scriptedOption && !playSeconds) {
        result.error = "--output, --socket and --pitch are for a scripted run, with --play-seconds";
        return result;
    }
    if (playSeconds) {
        if (result.file.empty()) {
            result.error = "--play-seconds needs a file to play";
            return result;
        }
        if (scripted.socket != 0 && (scripted.output.empty() || scripted.output == "emulation")) {
            result.error = "--socket needs --output with a HardSID entry";
            return result;
        }
        result.scripted = scripted;
    }
    return result;
}

std::string_view usageText()
{
    return "Usage: flipsid [--subtune N] [--new-instance] [--settings-dir DIR] [file.sid]\n"
           "       flipsid --play-seconds S [--output NAME] [--socket N] [--pitch P]\n"
           "               [--subtune N] file.sid\n"
           "       flipsid --version | --help | --self-test\n"
           "\n"
           "  --subtune N   play subtune N (1-256) instead of the tune's start song, or\n"
           "                the one its file name gives (Tune.3.sid plays subtune 3)\n"
           "  --new-instance\n"
           "                a player of its own, even when one already runs with these\n"
           "                settings (otherwise the file goes to the running one)\n"
           "  --settings-dir DIR\n"
           "                keep the settings, playlists, window layout and log in DIR\n"
           "                (made if needed): a second instance with settings of its own,\n"
           "                or a portable setup\n"
           "  --version     print the version and exit\n"
           "  --self-test   draw the UI in a hidden window, list audio devices, and exit\n"
           "  -h, --help    show this help\n"
           "\n"
           "A scripted run (for recordings) plays the file for S seconds of its own time and\n"
           "quits, with no fades and no song ends, and saves no settings:\n"
           "  --play-seconds S        play S seconds, then quit\n"
           "  --output NAME           play only on this HardSID entry (its name or id), or only\n"
           "                          on 'emulation'\n"
           "  --socket N              the HardSID socket (1-4) the tune's first SID plays on\n"
           "  --pitch raw|corrected   the HardSID's pitch correction\n";
}

} // namespace flipsid
