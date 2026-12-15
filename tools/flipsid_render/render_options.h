// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipsid-render's command line, apart from the tool so that the tests can parse it.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace flipsid::render {

struct Options {
    EngineSettings settings;
    std::uint32_t subtune = 0; // 0 = the start subtune
    double seconds = 60.0;
    std::uint32_t rate = 48000;
    std::uint32_t channels = 0; // 0 = 2 for multi-SID tunes and dual SID, else 1
    double separation = 1.0;    // dual SID (settings.dualSid): 0..1
    bool floatOutput = false;
    std::optional<double> targetLufs;
    double gainDb = 0.0;
    bool quiet = false;
    std::string input;
    std::string output;
    // Options that had no effect, for stderr: another engine's.
    std::vector<std::string> notes;
};

enum class Parsed { Ok, Help, ListPresets, Error };

// args: the arguments after the program name. On Error, `error` says why.
//
// The options make one sound, as a profile's (DESIGN §4.2): the --engine's, from its
// defaults. Another engine's options are ignored, each with a note in options.notes. A chip
// preset (--preset6581, --preset8580) applies before the settings given one by one,
// wherever it is on the line; a model whose settings then differ from its preset's
// becomes Custom, as a hand edit in the app does. Lankila's presets and values
// (--lankila-preset6581/8580, --lankila6581/8580) work the same way.
Parsed parseOptions(std::span<const char* const> args, Options& options, std::string& error);

void printUsage(std::FILE* stream);

// Every preset's key and name, and the Lankila presets' values.
void printPresets(std::FILE* stream);

} // namespace flipsid::render
