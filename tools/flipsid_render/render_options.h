// SPDX-License-Identifier: GPL-2.0-or-later
//
// flipsid-render's command line, apart from the tool so that the tests can parse it.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>

namespace flipsid::render {

struct Options {
    EngineSettings settings;
    std::uint32_t subtune = 0; // 0 = the start subtune
    double seconds = 60.0;
    std::uint32_t rate = 48000;
    std::uint32_t channels = 0; // 0 = 2 for multi-SID tunes, else 1
    bool floatOutput = false;
    std::optional<double> targetLufs;
    double gainDb = 0.0;
    bool quiet = false;
    std::string input;
    std::string output;
};

enum class Parsed { Ok, Help, ListPresets, Error };

// args: the arguments after the program name. On Error, `error` says why.
//
// A chip preset (--preset6581, --preset8580) applies before the settings given one by
// one, wherever it is on the line; a model whose settings then differ from its preset's
// becomes Custom, as a hand edit in the app does. Lankila's presets and values
// (--lankila-preset6581/8580, --lankila6581/8580) work the same way.
Parsed parseOptions(std::span<const char* const> args, Options& options, std::string& error);

void printUsage(std::FILE* stream);

// Every preset's key and name, and the Lankila presets' values.
void printPresets(std::FILE* stream);

} // namespace flipsid::render
