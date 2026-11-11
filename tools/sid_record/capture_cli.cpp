// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "capture_cli.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace flipsid::record {
namespace {

// A device that drops buffers delivers fewer frames than its time says. Clocks differ by
// tens of ppm; one lost 10 ms period in a 5-minute take is 33 ppm, so this catches only
// big losses. The sine check finds the small ones.
constexpr double maxClockPpm = 500.0;

bool readNumber(const std::string& text, double& value)
{
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return end != text.c_str() && *end == '\0';
}

} // namespace

const char* const captureOptionsHelp =
    "  --device ID      the capture device (sid_record devices lists them); default: the\n"
    "                   system's default input\n"
    "  --loopback       record what a playback device plays (WASAPI, for testing without\n"
    "                   an interface); --device is then a playback device\n"
    "  --rate HZ        the rate the device must run at (default 48000)\n"
    "  --channels N     the device's channel count (default 2)\n"
    "  --format F       s16, s24, s32 or f32 in the file; default f32 in shared mode (the\n"
    "                   system mix), s24 with --exclusive\n"
    "  --exclusive      WASAPI exclusive mode: the device's own samples, nothing mixed\n";

double dbfs(double level)
{
    return level > 0 ? 20.0 * std::log10(level) : -200.0;
}

bool parseCaptureOption(const std::vector<std::string>& args, std::size_t& i,
                        recording::CaptureParams& params, std::string& error)
{
    const std::string& arg = args[i];
    const bool hasValue = i + 1 < args.size();
    double number = 0;
    if (arg == "--loopback") {
        params.loopback = true;
        return true;
    }
    if (arg == "--exclusive") {
        params.exclusive = true;
        return true;
    }
    if (arg != "--device" && arg != "--rate" && arg != "--channels" && arg != "--format") {
        return false;
    }
    if (!hasValue) {
        error = arg + " needs a value";
        return true;
    }
    const std::string& value = args[++i];
    if (arg == "--device") {
        params.deviceId = value == "default" ? std::string() : value;
    } else if (arg == "--format") {
        const auto format = recording::parseFormat(value);
        if (!format) {
            error = "--format is s16, s24, s32 or f32";
        } else {
            params.format = *format;
        }
    } else if (!readNumber(value, number) || number < 1 || number > 384000) {
        error = arg + " needs a number";
    } else if (arg == "--rate") {
        params.sampleRate = static_cast<std::uint32_t>(number);
    } else {
        params.channels = static_cast<std::uint32_t>(number);
    }
    return true;
}

void defaultFormat(recording::CaptureParams& params, bool formatGiven)
{
    if (!formatGiven) {
        params.format = params.exclusive ? recording::SampleFormat::S24 : recording::SampleFormat::F32;
    }
}

void printDevice(const recording::Capture& capture)
{
    const recording::CaptureDevice& d = capture.device();
    std::printf("Device: %s (%s%s%s)\n", d.name.c_str(), d.backend.c_str(),
                d.exclusive ? ", exclusive" : ", shared", d.loopback ? ", loopback" : "");
    std::printf("  runs at %u Hz, %u channels, %s; period %u frames (%.1f ms)\n", d.sampleRate,
                d.channels, d.format.c_str(), d.periodFrames,
                d.sampleRate ? 1000.0 * d.periodFrames / d.sampleRate : 0.0);
}

void printProgress(const recording::CaptureStats& stats, const recording::CaptureParams& params,
                   double seconds)
{
    std::printf("\r  %7.1f s  %10llu frames  peak", seconds,
                static_cast<unsigned long long>(stats.framesWritten));
    // One line, rewritten in place: beyond a few channels (Core Audio's one device for a
    // whole interface) only the loudest, or it wraps. The report at the end has them all.
    if (stats.peak.size() <= 4) {
        for (const float peak : stats.peak) {
            std::printf(" %6.1f", dbfs(peak));
        }
    } else {
        std::size_t loudest = 0;
        for (std::size_t c = 1; c < stats.peak.size(); ++c) {
            if (stats.peak[c] > stats.peak[loudest]) {
                loudest = c;
            }
        }
        std::printf(" %6.1f (channel %zu of %zu)", dbfs(stats.peak[loudest]), loudest + 1,
                    stats.peak.size());
    }
    std::printf(" dBFS");
    if (stats.overflowFrames > 0) {
        std::printf("  LOST %llu frames", static_cast<unsigned long long>(stats.overflowFrames));
    }
    (void)params;
    std::fflush(stdout);
}

CaptureVerdict reportCapture(const recording::CaptureStats& stats,
                             const recording::CaptureParams& params)
{
    CaptureVerdict verdict;
    const double rate = stats.measuredRate();
    const double ppm = stats.ppmAgainst(params.sampleRate);
    std::printf("Captured %llu frames (%.3f s), wrote %llu, in %u callbacks\n",
                static_cast<unsigned long long>(stats.framesCaptured),
                static_cast<double>(stats.framesCaptured) / params.sampleRate,
                static_cast<unsigned long long>(stats.framesWritten), stats.callbacks);
    if (rate > 0) {
        std::printf("  the device delivered %.2f frames/s by the system clock (%+.1f ppm) over "
                    "%.1f s\n",
                    rate, ppm, stats.callbackSeconds);
    }
    for (std::size_t c = 0; c < stats.peak.size(); ++c) {
        std::printf("  channel %zu: peak %.2f dBFS, %llu clipped samples\n", c + 1,
                    dbfs(stats.peak[c]), static_cast<unsigned long long>(stats.clipped[c]));
        if (stats.clipped[c] > 0) {
            verdict.problems.push_back("channel " + std::to_string(c + 1) +
                                       " clipped: turn the input gain down");
        }
        if (stats.peak[c] == 0.0f && stats.framesWritten > 0) {
            verdict.problems.push_back("channel " + std::to_string(c + 1) +
                                       " is digital silence: check the cable and the input");
        }
    }
    if (!stats.writeError.empty()) {
        verdict.ok = false;
        verdict.problems.push_back("the file: " + stats.writeError);
    }
    if (stats.overflowFrames > 0) {
        verdict.ok = false;
        verdict.problems.push_back(std::to_string(stats.overflowFrames) + " frames lost in " +
                                   std::to_string(stats.overflowEvents) +
                                   " places: the disk didn't keep up");
    }
    if (stats.callbackSeconds > 10.0 && std::fabs(ppm) > maxClockPpm) {
        verdict.ok = false;
        verdict.problems.push_back("the device delivered " + std::to_string(ppm) +
                                   " ppm off the time it ran: it dropped or repeated buffers");
    }
    if (stats.framesWritten != stats.framesCaptured - stats.overflowFrames &&
        stats.writeError.empty()) {
        verdict.ok = false;
        verdict.problems.push_back("frames captured and written differ");
    }
    return verdict;
}

} // namespace flipsid::record
