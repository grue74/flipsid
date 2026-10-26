// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// hardsid_probe: the bring-up tool for a HardSID 4U (DESIGN §7.3, "Bring-up checklist";
// docs/hardsid-usb.md). A manual check on real hardware, not a unit test: it makes sound,
// and its results are judged by ear or read off the status. Built with the tests so it
// keeps compiling; never installed or shipped.
//
// --dry-run runs any command against a simulated unit with no USB I/O at all.

#include "probe.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

namespace flipsid::probe {
namespace {

bool parseUnsigned(const char* text, unsigned long most, unsigned long& out)
{
    if (!text || *text == '\0' || *text == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(text, &end, 0);
    if (errno != 0 || *end != '\0' || value > most) {
        return false;
    }
    out = value;
    return true;
}

bool parseSeconds(const char* text, double& out)
{
    if (!text || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (*end != '\0' || !(value > 0.0) || value > 86'400.0) {
        return false;
    }
    out = value;
    return true;
}

bool parseShape(const std::string& text, hardsid::PackageShape& out)
{
    if (text == "a" || text == "A") {
        out = hardsid::PackageShape::A;
    } else if (text == "b" || text == "B") {
        out = hardsid::PackageShape::B;
    } else if (text == "vendor" || text == "stream") {
        out = hardsid::PackageShape::Stream;
    } else {
        return false;
    }
    return true;
}

// "6581,6581,6581,8580": four names, used in the texts only.
bool parseChips(const std::string& text, std::array<std::string, socketCount>& out)
{
    std::size_t start = 0;
    for (unsigned socket = 0; socket < socketCount; ++socket) {
        const std::size_t comma = text.find(',', start);
        const bool last = socket + 1 == socketCount;
        if ((comma == std::string::npos) != last) {
            return false;
        }
        out[socket] = text.substr(start, last ? std::string::npos : comma - start);
        if (out[socket].empty()) {
            return false;
        }
        start = comma + 1;
    }
    return true;
}

// False with a message when the command line doesn't parse.
bool parse(int argc, char* argv[], Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        unsigned long number = 0;
        bool took = true;  // the option used its value
        bool ok = true;

        if (arg == "--help" || arg == "-h" || arg == "help") {
            options.help = true;
            took = false;
        } else if (arg == "--dry-run") {
            options.dryRun = true;
            took = false;
        } else if (arg == "--verbose") {
            options.verbose = true;
            took = false;
        } else if (arg == "--shape") {
            ok = value && parseShape(value, options.shape);
        } else if (arg == "--chips") {
            ok = value && parseChips(value, options.chips);
        } else if (arg == "--model") {
            const std::string text = value != nullptr ? value : "";
            ok = text == "4u" || text == "uplay" || text == "uno";
            options.model = text == "uplay" ? hardsid::Model::UPlay
                            : text == "uno" ? hardsid::Model::Uno
                                            : hardsid::Model::FourU;
        } else if (arg == "--port") {
            ok = value != nullptr;
            if (ok) {
                options.port = value;
            }
        } else if (arg == "--socket") {
            ok = parseUnsigned(value, socketCount, number) && number >= 1;
            options.socket = static_cast<int>(number);
        } else if (arg == "--fn") {
            ok = parseUnsigned(value, 0xFFFF, number) && number >= 1;
            options.fn = static_cast<unsigned>(number);
        } else if (arg == "--wave") {
            ok = value != nullptr;
            if (ok) {
                options.wave = value;
            }
        } else if (arg == "--seconds") {
            ok = parseSeconds(value, options.seconds);
        } else if (arg == "--hold") {
            ok = parseSeconds(value, options.hold);
        } else if (arg == "--wait") {
            ok = parseSeconds(value, options.wait);
        } else if (arg == "--sim-unplug") {
            ok = parseSeconds(value, options.simulatedUnplug);
        } else if (arg == "--delay") {
            ok = parseUnsigned(value, 0xFFFFFFFFul, number) && number >= 1;
            options.delay = static_cast<std::uint32_t>(number);
        } else if (arg == "--packages") {
            ok = parseUnsigned(value, 10'000'000ul, number) && number >= 1;
            options.packages = static_cast<std::uint32_t>(number);
        } else if (arg == "--gap") {
            ok = parseUnsigned(value, 14996, number);  // each command checks its own range
            options.gap = static_cast<std::uint32_t>(number);
        } else if (arg == "--variant") {
            ok = value != nullptr;
            if (ok) {
                options.variant = value;
            }
        } else if (!arg.empty() && arg[0] != '-' && options.command.empty()) {
            options.command = arg;
            took = false;
        } else {
            std::fprintf(stderr, "Unknown argument '%s'.\n", arg.c_str());
            return false;
        }

        if (!ok) {
            std::fprintf(stderr, "Bad or missing value for %s.\n", arg.c_str());
            return false;
        }
        if (took) {
            ++i;
        }
    }
    return true;
}

} // namespace
} // namespace flipsid::probe

int main(int argc, char* argv[])
{
    using namespace flipsid::probe;

    Options options;
    if (!parse(argc, argv, options)) {
        std::fprintf(stderr, "Try 'hardsid_probe --help'.\n");
        return exitUsage;
    }
    if (options.help || options.command.empty()) {
        printUsage();
        return options.help ? exitPass : exitUsage;
    }
    // Line by line also into a pipe or a file, so a log of a session is complete up to the
    // moment something went wrong.
#if defined(_WIN32)
    // The Windows runtime has no line buffering (_IOLBF is full buffering there, and a
    // size of 0 with it is an invalid parameter, which ends the program): unbuffered.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    installStopHandler();
    try {
        return runCommand(options);
    } catch (const std::exception& error) {
        // The session's destructor has silenced the chips on the way here.
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return exitFail;
    }
}
