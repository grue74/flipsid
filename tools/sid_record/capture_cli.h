// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What sid_record's subcommands share about the capture: its options on the command line
// and in a session file, and how it reports the device and the result.

#pragma once

#include <flipsid/recording/capture.h>

#include <cstddef>
#include <string>
#include <vector>

namespace flipsid::record {

// --device ID, --loopback, --rate HZ, --channels N, --format F, --exclusive. Returns
// whether args[i] was one of them (and moves i past its value); sets error on a bad value.
bool parseCaptureOption(const std::vector<std::string>& args, std::size_t& i,
                        recording::CaptureParams& params, std::string& error);
// The format to record when none was given: what the device delivers without conversion
// in that mode (the system mix's floats in shared mode, 24 bits in exclusive mode).
void defaultFormat(recording::CaptureParams& params, bool formatGiven);

extern const char* const captureOptionsHelp;

void printDevice(const recording::Capture& capture);

struct CaptureVerdict {
    bool ok = true;
    std::vector<std::string> problems;
};

// Judges a finished capture: write errors, frames lost in the ring, frames the device
// didn't deliver for the time it ran, clipping. Prints the figures.
CaptureVerdict reportCapture(const recording::CaptureStats& stats,
                             const recording::CaptureParams& params);

// One line, rewritten in place: time, frames, peak per channel, losses.
void printProgress(const recording::CaptureStats& stats, const recording::CaptureParams& params,
                   double seconds);

double dbfs(double level);

} // namespace flipsid::record
