// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// audio_probe: plays a sine through a real audio device with AudioOutput and reports what
// it saw (device, rates, frames played, underruns, device events). A manual check of the
// output path on each platform, not a unit test: it needs a sound device and makes sound.

#include <flipsid/output/audio_output.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

struct Options {
    bool listOnly = false;
    bool nullBackend = false;
    std::string deviceId;
    std::uint32_t sampleRate = 48000;
    double seconds = 1.0;
    double frequency = 440.0;
    double levelDb = -12.0;
};

void printUsage()
{
    std::puts("Usage: audio_probe [--list] [--device ID] [--rate HZ] [--seconds S]\n"
              "                   [--frequency HZ] [--level DBFS] [--null]\n"
              "Plays a sine (default 1 s, 440 Hz, -12 dBFS) through the default playback device.\n"
              "--rate 0 renders at the device's own rate. --null uses miniaudio's null device.");
}

bool parse(int argc, char* argv[], Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (std::strcmp(arg, "--list") == 0) {
            options.listOnly = true;
        } else if (std::strcmp(arg, "--null") == 0) {
            options.nullBackend = true;
        } else if (value && std::strcmp(arg, "--device") == 0) {
            options.deviceId = value;
            ++i;
        } else if (value && std::strcmp(arg, "--rate") == 0) {
            options.sampleRate = static_cast<std::uint32_t>(std::strtoul(value, nullptr, 10));
            ++i;
        } else if (value && std::strcmp(arg, "--seconds") == 0) {
            options.seconds = std::strtod(value, nullptr);
            ++i;
        } else if (value && std::strcmp(arg, "--frequency") == 0) {
            options.frequency = std::strtod(value, nullptr);
            ++i;
        } else if (value && std::strcmp(arg, "--level") == 0) {
            options.levelDb = std::strtod(value, nullptr);
            ++i;
        } else {
            return false;
        }
    }
    return options.seconds > 0.0 && options.seconds <= 60.0 && options.levelDb <= 0.0;
}

const char* stateName(AudioOutput::DeviceState state)
{
    switch (state) {
    case AudioOutput::DeviceState::Closed: return "closed";
    case AudioOutput::DeviceState::Stopped: return "stopped";
    case AudioOutput::DeviceState::Running: return "running";
    case AudioOutput::DeviceState::Lost: return "LOST";
    }
    return "?";
}

void printEvents(AudioOutput& output)
{
    for (const AudioOutput::Event event : output.pollEvents()) {
        switch (event) {
        case AudioOutput::Event::DeviceNotFound:
            std::puts("event: device not found, using the system default");
            break;
        case AudioOutput::Event::Rerouted:
            std::printf("event: rerouted to %s\n", output.activeDevice().name.c_str());
            break;
        case AudioOutput::Event::DeviceLost:
            std::puts("event: device LOST");
            break;
        case AudioOutput::Event::CallbackThread:
            std::printf("event: callback thread at %s\n", output.callbackThreadPriority().c_str());
            break;
        }
    }
}

// Plays the sine the way the player's render thread will: keep the ring topped up from
// another thread, sleeping briefly whenever it's full.
int play(const Options& options)
{
    AudioOutput output(options.nullBackend ? AudioOutput::Backend::Null
                                           : AudioOutput::Backend::System);
    std::atomic<int> wakes{0};
    output.setWakeCallback([&wakes] { wakes.fetch_add(1, std::memory_order_relaxed); });

    const auto devices = output.enumerateDevices();
    if (devices.empty()) {
        std::fprintf(stderr, "no playback devices: %s\n", output.lastError().c_str());
    }
    std::puts("Playback devices (* = default):");
    for (const AudioDeviceInfo& device : devices) {
        std::printf("  %c %s\n      id: %s\n", device.isDefault ? '*' : ' ', device.name.c_str(),
                    device.id.c_str());
    }
    if (options.listOnly) {
        return 0;
    }

    AudioOutput::OpenParams params;
    params.deviceId = options.deviceId;
    params.sampleRate = options.sampleRate;
    if (!output.open(params)) {
        std::fprintf(stderr, "open failed: %s\n", output.lastError().c_str());
        return 1;
    }
    printEvents(output);

    const AudioOutput::ActiveDevice device = output.activeDevice();
    const std::uint32_t rate = output.sampleRate();
    const std::uint32_t channels = output.channels();
    AudioRing& ring = output.ring();
    std::printf("Opened %s via %s%s\n", device.name.c_str(), device.backend.c_str(),
                device.followsDefault ? " (following the system default)" : "");
    std::printf("  rendering %u Hz x %u ch; device runs %u Hz x %u ch%s\n", rate, channels,
                device.deviceSampleRate, device.deviceChannels,
                device.deviceSampleRate != rate ? " (miniaudio resamples)" : "");
    std::printf("  ring %zu frames (%.1f ms); device buffering ~%u frames (%.1f ms)\n",
                ring.capacity(), 1000.0 * static_cast<double>(ring.capacity()) / rate,
                device.latencyFrames, 1000.0 * device.latencyFrames / rate);

    const auto total = static_cast<std::uint64_t>(options.seconds * rate);
    const double amplitude = std::pow(10.0, options.levelDb / 20.0);
    const double step = 2.0 * std::numbers::pi * options.frequency / rate;
    std::atomic<bool> quit{false};

    std::thread render([&] {
        std::vector<float> chunk(std::size_t{256} * channels);
        double phase = 0.0;
        std::uint64_t written = 0;
        while (written < total && !quit.load(std::memory_order_relaxed)) {
            const std::size_t count = std::min<std::uint64_t>(
                {std::uint64_t{256}, total - written, std::uint64_t{ring.framesWritable()}});
            if (count == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            for (std::size_t i = 0; i < count; ++i) {
                const auto sample = static_cast<float>(amplitude * std::sin(phase));
                phase = std::fmod(phase + step, 2.0 * std::numbers::pi);
                std::fill_n(chunk.data() + i * channels, channels, sample);
            }
            written += ring.write(chunk.data(), count);
        }
        // The silence after the last frame is intended, not an underrun.
        ring.markEndOfStream();
    });

    // Let the render thread fill the ring first, as the player will before it unpauses.
    while (ring.framesWritable() > 0 && ring.writePosition() < total) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const auto started = std::chrono::steady_clock::now();
    const auto secondsSinceStart = [started] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    };
    if (!output.start()) {
        std::fprintf(stderr, "start failed: %s\n", output.lastError().c_str());
        quit = true;
        render.join();
        return 1;
    }

    const auto deadline = started + std::chrono::duration<double>(options.seconds + 2.0);
    AudioOutput::Stats stats = output.stats();
    std::uint64_t lastPrinted = 0;
    while (stats.framesPlayed < total && std::chrono::steady_clock::now() < deadline &&
           stats.state == AudioOutput::DeviceState::Running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        printEvents(output);
        stats = output.stats();
        if (stats.framesPlayed - lastPrinted >= rate / 4 || stats.framesPlayed >= total) {
            std::printf("  %6.3f s: played %8llu frames, ring %5zu, underruns %llu frames / %u "
                        "events, %s\n",
                        secondsSinceStart(), static_cast<unsigned long long>(stats.framesPlayed),
                        ring.framesReadable(),
                        static_cast<unsigned long long>(stats.underrunFrames),
                        stats.underrunEvents, stateName(stats.state));
            lastPrinted = stats.framesPlayed;
        }
    }
    const double elapsed = secondsSinceStart();
    // Let the device play out what it already took from the ring.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    quit = true;
    render.join();
    output.stop();
    printEvents(output);
    stats = output.stats();
    output.close();

    const bool complete = stats.framesPlayed == total;
    const bool clean = stats.underrunEvents == 0;
    std::printf("Result: %s, %llu/%llu frames in %.3f s (%.0f frames/s), %llu underrun frames "
                "in %u events, %d wake calls\n",
                complete && clean ? "OK" : "FAILED",
                static_cast<unsigned long long>(stats.framesPlayed),
                static_cast<unsigned long long>(total), elapsed,
                static_cast<double>(stats.framesPlayed) / elapsed,
                static_cast<unsigned long long>(stats.underrunFrames), stats.underrunEvents,
                wakes.load(std::memory_order_relaxed));
    return complete && clean ? 0 : 1;
}

} // namespace
} // namespace flipsid

int main(int argc, char* argv[])
{
    flipsid::Options options;
    if (!flipsid::parse(argc, argv, options)) {
        flipsid::printUsage();
        return 2;
    }
    return flipsid::play(options);
}
