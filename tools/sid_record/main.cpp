// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// sid_record: records SID playback through an audio interface for the playback
// comparisons (DESIGN §7.3, "Playback comparisons" and "The recording tool"): flipSID on a
// HardSID, a real C64 through an Ultimate, ACID64. It runs as a process of its own, so a
// stall in a player can't disturb the capture.
//
//   sid_record devices                       the capture devices and loopback sources
//   sid_record capture --out F.wav ...       records an input for a time or until Ctrl-C
//   sid_record check-sine F.wav              the dropout check on a recorded sine
//   sid_record validate ...                  plays a sine, records it, checks it
//   sid_record run session.json              a whole recording session (session.h)
//
// A developer tool: built with the tests, never shipped. Its capture code is the core
// library flipsid::recording, which the app will use too (#165, #433).

#include "capture_cli.h"
#include "process.h"
#include "session.h"
#include "stop.h"
#include "utf8_args.h"

#include <flipsid/common/file_io.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/recording/capture.h>
#include <flipsid/recording/sine_check.h>
#include <flipsid/recording/wav_file.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

namespace flipsid::record {
namespace {

constexpr int exitOk = 0;
constexpr int exitFail = 1;
constexpr int exitUsage = 2;

void printUsage()
{
    std::printf(
        "Usage:\n"
        "  sid_record devices\n"
        "  sid_record capture --out FILE.wav [--seconds S] [capture options]\n"
        "  sid_record check-sine FILE.wav [--frequency HZ]\n"
        "  sid_record validate [--seconds S] [--out FILE.wav] [--play-device ID | --no-play]\n"
        "                      [--frequency HZ] [--level DBFS] [capture options]\n"
        "  sid_record run SESSION.json [--dry-run] [--only TEXT] [--side NAME] [--redo]\n"
        "\n"
        "Capture options:\n%s"
        "\n"
        "capture records until --seconds pass or Ctrl-C. validate plays a sine (997 Hz,\n"
        "-12 dBFS) on --play-device (default: the system's default output), records it for\n"
        "--seconds (default 1800) and runs the dropout check on the file; wire the output to\n"
        "the input, or use --loopback. With --no-play the sine comes from elsewhere (a\n"
        "generator). run is described in tools/sid_record/README.md.\n",
        captureOptionsHelp);
}

bool readDouble(const std::vector<std::string>& args, std::size_t& i, double& value)
{
    if (i + 1 >= args.size()) {
        return false;
    }
    char* end = nullptr;
    value = std::strtod(args[i + 1].c_str(), &end);
    ++i;
    return end != args[i].c_str() && *end == '\0';
}

std::string timestamp()
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

int listDevices()
{
    recording::Capture capture;
    const auto devices = capture.enumerateDevices();
    if (devices.empty()) {
        std::fprintf(stderr, "no capture devices: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    bool loopbackHeader = false;
    std::printf("Capture devices (* = default):\n");
    for (const recording::CaptureDeviceInfo& d : devices) {
        if (d.loopback && !loopbackHeader) {
            std::printf("\nLoopback sources (playback devices, with --loopback):\n");
            loopbackHeader = true;
        }
        std::printf("  %c %s\n      --device \"%s\"\n", d.isDefault ? '*' : ' ', d.name.c_str(),
                    d.id.c_str());
    }
    return exitOk;
}

// Records while `keepGoing` says so, printing the progress twice a second.
template <typename KeepGoing>
recording::CaptureStats recordWhile(recording::Capture& capture,
                                    const recording::CaptureParams& params, KeepGoing keepGoing)
{
    const auto started = std::chrono::steady_clock::now();
    auto lastPrint = started;
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - started).count();
        if (!keepGoing(seconds) || stopRequested()) {
            break;
        }
        if (now - lastPrint >= std::chrono::milliseconds(500)) {
            printProgress(capture.stats(), params, seconds);
            lastPrint = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const recording::CaptureStats stats = capture.stop();
    printProgress(stats, params,
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    std::printf("\n");
    return stats;
}

int capture(const std::vector<std::string>& args)
{
    recording::CaptureParams params;
    std::string out;
    double seconds = -1;
    bool formatGiven = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        const std::string arg = args[i];
        if (parseCaptureOption(args, i, params, error)) {
            formatGiven |= arg == "--format";
            if (!error.empty()) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return exitUsage;
            }
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out = args[++i];
        } else if (args[i] == "--seconds" && readDouble(args, i, seconds) && seconds > 0) {
        } else {
            printUsage();
            return exitUsage;
        }
    }
    if (out.empty()) {
        std::fprintf(stderr, "capture needs --out FILE.wav\n");
        return exitUsage;
    }
    defaultFormat(params, formatGiven);

    recording::Capture capture;
    if (!capture.open(params)) {
        std::fprintf(stderr, "Refused: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    printDevice(capture);
    std::printf("Recording %s to %s%s\n", std::string(recording::formatName(params.format)).c_str(),
                out.c_str(), seconds > 0 ? "" : " until Ctrl-C");
    if (!capture.start(fileio::pathFromUtf8(out))) {
        std::fprintf(stderr, "can't start: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    const recording::CaptureStats stats =
        recordWhile(capture, params, [seconds](double t) { return seconds < 0 || t < seconds; });
    capture.close();
    const CaptureVerdict verdict = reportCapture(stats, params);
    for (const std::string& problem : verdict.problems) {
        std::printf("  %s: %s\n", verdict.ok ? "note" : "PROBLEM", problem.c_str());
    }
    std::printf("Result: %s\n", verdict.ok ? "OK" : "FAILED");
    return verdict.ok ? exitOk : exitFail;
}

recording::SineReport checkFile(const std::string& path, double frequency, std::string& error)
{
    recording::WavReader reader;
    if (!reader.open(fileio::pathFromUtf8(path))) {
        error = reader.error();
        return {};
    }
    const recording::WavInfo& info = reader.info();
    recording::SineChecker checker(info.sampleRate, info.channels, frequency);
    std::vector<float> buffer(std::size_t{65536} * info.channels);
    while (const std::size_t frames = reader.read(buffer.data(), 65536)) {
        checker.feed(buffer.data(), frames);
    }
    if (!reader.error().empty()) {
        error = reader.error();
    }
    return checker.finish();
}

int checkSine(const std::vector<std::string>& args)
{
    std::string path;
    double frequency = 997.0;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--frequency" && readDouble(args, i, frequency) && frequency > 0) {
        } else if (path.empty() && !args[i].starts_with("--")) {
            path = args[i];
        } else {
            printUsage();
            return exitUsage;
        }
    }
    if (path.empty()) {
        printUsage();
        return exitUsage;
    }
    std::string error;
    const recording::SineReport report = checkFile(path, frequency, error);
    if (!error.empty()) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
        return exitFail;
    }
    std::printf("%s", report.describe().c_str());
    std::printf("Result: %s\n", report.passed() ? "OK" : "FAILED");
    return report.passed() ? exitOk : exitFail;
}

// Plays a sine on an output device until `quit`, keeping AudioOutput's ring topped up as
// the player's render thread does.
class SinePlayer {
public:
    bool start(const std::string& deviceId, std::uint32_t rate, double frequency, double levelDb)
    {
        AudioOutput::OpenParams params;
        params.deviceId = deviceId;
        params.sampleRate = rate;
        if (!output_.open(params)) {
            error_ = output_.lastError();
            return false;
        }
        const AudioOutput::ActiveDevice device = output_.activeDevice();
        std::printf("Sine: %.3f Hz at %.1f dBFS on %s (%s, device at %u Hz%s)\n", frequency, levelDb,
                    device.name.c_str(), device.backend.c_str(), device.deviceSampleRate,
                    device.deviceSampleRate != output_.sampleRate() ? ", resampled" : "");
        const std::uint32_t channels = output_.channels();
        const double amplitude = std::pow(10.0, levelDb / 20.0);
        const double step = frequency / output_.sampleRate();
        render_ = std::thread([this, channels, amplitude, step] {
            AudioRing& ring = output_.ring();
            std::vector<float> chunk(std::size_t{256} * channels);
            std::uint64_t n = 0;
            while (!quit_.load(std::memory_order_relaxed)) {
                const std::size_t count = std::min<std::size_t>(256, ring.framesWritable());
                if (count == 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                for (std::size_t i = 0; i < count; ++i) {
                    const double t = step * static_cast<double>(n + i);
                    const auto sample = static_cast<float>(
                        amplitude * std::sin(2.0 * std::numbers::pi * (t - std::floor(t))));
                    std::fill_n(chunk.data() + i * channels, channels, sample);
                }
                n += ring.write(chunk.data(), count);
            }
        });
        while (output_.ring().framesWritable() > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!output_.start()) {
            error_ = output_.lastError();
            stop();
            return false;
        }
        return true;
    }

    AudioOutput::Stats stop()
    {
        quit_ = true;
        if (render_.joinable()) {
            render_.join();
        }
        const AudioOutput::Stats stats = output_.stats();
        output_.stop();
        output_.close();
        return stats;
    }

    const std::string& error() const { return error_; }

private:
    AudioOutput output_;
    std::thread render_;
    std::atomic<bool> quit_{false};
    std::string error_;
};

int validate(const std::vector<std::string>& args)
{
    recording::CaptureParams params;
    std::string out;
    std::string playDevice;
    bool play = true;
    bool formatGiven = false;
    double seconds = 1800;
    double frequency = 997.0;
    double levelDb = -12.0;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string error;
        const std::string arg = args[i];
        if (parseCaptureOption(args, i, params, error)) {
            formatGiven |= arg == "--format";
            if (!error.empty()) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return exitUsage;
            }
        } else if (arg == "--out" && i + 1 < args.size()) {
            out = args[++i];
        } else if (arg == "--play-device" && i + 1 < args.size()) {
            playDevice = args[++i] == "default" ? std::string() : args[i];
        } else if (arg == "--no-play") {
            play = false;
        } else if (arg == "--seconds" && readDouble(args, i, seconds) && seconds > 0) {
        } else if (arg == "--frequency" && readDouble(args, i, frequency) && frequency > 0) {
        } else if (arg == "--level" && readDouble(args, i, levelDb) && levelDb <= 0) {
        } else {
            printUsage();
            return exitUsage;
        }
    }
    defaultFormat(params, formatGiven);
    if (out.empty()) {
        out = "validate-" + timestamp() + ".wav";
    }

    recording::Capture capture;
    if (!capture.open(params)) {
        std::fprintf(stderr, "Refused: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    printDevice(capture);

    SinePlayer sine;
    if (play) {
        if (!sine.start(playDevice, params.sampleRate, frequency, levelDb)) {
            std::fprintf(stderr, "can't play the sine: %s\n", sine.error().c_str());
            return exitFail;
        }
        // The sine is steady before the recording starts, so the check sees no lead-in.
        sleepUnlessStopped(std::chrono::milliseconds(1000));
    }
    std::printf("Recording %.0f s to %s\n", seconds, out.c_str());
    if (!capture.start(fileio::pathFromUtf8(out))) {
        std::fprintf(stderr, "can't start: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    const recording::CaptureStats stats =
        recordWhile(capture, params, [seconds](double t) { return t < seconds; });
    capture.close();
    if (play) {
        const AudioOutput::Stats played = sine.stop();
        std::printf("The sine played %llu frames with %u underruns\n",
                    static_cast<unsigned long long>(played.framesPlayed), played.underrunEvents);
        if (played.underrunEvents > 0) {
            std::printf("  PROBLEM: the sine itself had gaps: a failed check may be the "
                        "playback's, not the capture's\n");
        }
    }
    CaptureVerdict verdict = reportCapture(stats, params);

    std::printf("Dropout check of %s:\n", out.c_str());
    std::string error;
    const recording::SineReport report = checkFile(out, frequency, error);
    if (!error.empty()) {
        std::fprintf(stderr, "can't read it back: %s\n", error.c_str());
        return exitFail;
    }
    std::printf("%s", report.describe().c_str());
    if (!report.passed()) {
        verdict.ok = false;
    }
    for (const std::string& problem : verdict.problems) {
        std::printf("  %s: %s\n", verdict.ok ? "note" : "PROBLEM", problem.c_str());
    }
    std::printf("Result: %s\n", verdict.ok ? "OK" : "FAILED");
    return verdict.ok ? exitOk : exitFail;
}

} // namespace
} // namespace flipsid::record

int main(int argc, char* argv[])
{
    using namespace flipsid::record;
    flipsid::tools::Utf8Args utf8(argc, argv);
    std::vector<std::string> args(utf8.argv(), utf8.argv() + utf8.argc());
    installStopHandler();
    if (args.size() < 2 || args[1] == "--help" || args[1] == "-h") {
        printUsage();
        return args.size() < 2 ? exitUsage : exitOk;
    }
    const std::string command = args[1];
    args.erase(args.begin(), args.begin() + 2);
    if (command == "devices") {
        return listDevices();
    }
    if (command == "capture") {
        return capture(args);
    }
    if (command == "check-sine") {
        return checkSine(args);
    }
    if (command == "validate") {
        return validate(args);
    }
    if (command == "run") {
        return runSession(args);
    }
    // The helper Process::sendEscape() starts: not for typing in.
    if (command == "send-escape" && args.size() == 1) {
        return sendEscapeToConsoleOf(std::strtol(args[0].c_str(), nullptr, 10));
    }
    printUsage();
    return exitUsage;
}
