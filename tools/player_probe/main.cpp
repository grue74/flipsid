// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// player_probe: drives the Player on a real audio device (or the null one) and prints its
// snapshots, or measures what seeks and engine switches cost on real tunes. A manual check
// of the player on each platform, not a unit test: it needs tunes and makes sound.
//
//   player_probe --seconds 5 --seek 60000 --switch 2 tune.sid   play, seek, A/B every 2 s
//   player_probe --seconds 20 --seek 60000,120000 tune.sid      seek on from where it plays
//   player_probe --bench tune.sid ...                           fast-forward speeds

#include "utf8_args.h"

#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>
#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>

#include <sidplayfp/SidTune.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace flipsid {
namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    bool nullBackend = false;
    bool bench = false;
    std::string deviceId;
    double seconds = 5.0;
    std::vector<std::uint64_t> seeksMs;
    double switchEvery = 0.0; // seconds between engine switches, 0 = none
    double volume = 0.1;      // -20 dB: this runs unattended
    std::uint32_t subtune = 0;
    std::vector<std::string> files;
};

void printUsage()
{
    std::puts(
        "Usage: player_probe [--null] [--device ID] [--seconds S] [--seek MS[,MS...]]\n"
        "                    [--switch S] [--volume LINEAR] [--subtune N] tune.sid\n"
        "       player_probe --bench [--seconds S] tune.sid...\n"
        "Plays the tune (default 5 s at volume 0.1) and prints the player's snapshot every\n"
        "0.5 s. --seek jumps there after 1 s, and to each further position 1 s after the\n"
        "last seek is done; --switch moves on to the next engine (reSIDfp, reSID, Lankila)\n"
        "every S seconds.\n"
        "--bench measures session setup and fast-forward speed for each engine instead\n"
        "(--seconds is then how far to fast-forward, default 60).");
}

bool parse(int argc, char* argv[], Options& options)
{
    bool secondsGiven = false;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (std::strcmp(arg, "--null") == 0) {
            options.nullBackend = true;
        } else if (std::strcmp(arg, "--bench") == 0) {
            options.bench = true;
        } else if (value && std::strcmp(arg, "--device") == 0) {
            options.deviceId = value;
            ++i;
        } else if (value && std::strcmp(arg, "--seconds") == 0) {
            options.seconds = std::strtod(value, nullptr);
            secondsGiven = true;
            ++i;
        } else if (value && std::strcmp(arg, "--seek") == 0) {
            for (const char* p = value; *p != '\0';) {
                char* end = nullptr;
                options.seeksMs.push_back(std::strtoull(p, &end, 10));
                if (end == p) {
                    return false;
                }
                p = *end == ',' ? end + 1 : end;
            }
            ++i;
        } else if (value && std::strcmp(arg, "--switch") == 0) {
            options.switchEvery = std::strtod(value, nullptr);
            ++i;
        } else if (value && std::strcmp(arg, "--volume") == 0) {
            options.volume = std::strtod(value, nullptr);
            ++i;
        } else if (value && std::strcmp(arg, "--subtune") == 0) {
            options.subtune = static_cast<std::uint32_t>(std::strtoul(value, nullptr, 10));
            ++i;
        } else if (arg[0] == '-') {
            return false;
        } else {
            options.files.emplace_back(arg);
        }
    }
    if (options.bench && !secondsGiven) {
        options.seconds = 60.0;
    }
    return !options.files.empty();
}

const char* stateName(PlayState state)
{
    switch (state) {
    case PlayState::Empty: return "empty";
    case PlayState::Playing: return "playing";
    case PlayState::Paused: return "paused";
    case PlayState::Stopped: return "stopped";
    }
    return "?";
}

void print(double t, const PlayerSnapshot& s)
{
    std::printf("%6.2f s  %-7s %s%s pos %7.3f s  subtune %u  %s %s  buffered %4u  load %.3f  "
                "underruns %u (%llu frames)%s%s\n",
                t, stateName(s.state), s.busy ? "busy " : "", s.switchingEngine ? "switching " : "",
                static_cast<double>(s.positionFrames) / std::max(s.sampleRate, 1u), s.subtune,
                std::string(engineName(s.engine.sound.engine())).c_str(),
                s.chips[0] == ChipModel::Mos8580 ? "8580" : "6581", s.bufferedFrames,
                static_cast<double>(s.renderLoad), s.underrunEvents,
                static_cast<unsigned long long>(s.underrunFrames), s.lastError.empty() ? "" : "  error: ",
                s.lastError.c_str());
}

int play(const Options& options)
{
    AudioOutput output(options.nullBackend ? AudioOutput::Backend::Null : AudioOutput::Backend::System);
    Player player(output);
    AudioOutput::OpenParams params;
    params.deviceId = options.deviceId;
    if (!player.openOutput(params)) {
        std::fprintf(stderr, "player_probe: %s\n", output.lastError().c_str());
        return 1;
    }
    const AudioOutput::ActiveDevice device = output.activeDevice();
    std::printf("device: %s (%s), %u Hz, latency %u frames\n", device.name.c_str(),
                device.backend.c_str(), output.sampleRate(), device.latencyFrames);
    player.setVolume(static_cast<float>(options.volume));
    player.load(options.files.front(), options.subtune);

    const auto start = Clock::now();
    const auto seconds = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    double nextPrint = 0.0;
    double nextSwitch = options.switchEvery > 0.0 ? options.switchEvery : 1e9;
    std::size_t seeks = 0;
    double nextSeek = 1.0;
    bool seeking = false;
    auto seekAsked = Clock::now();
    constexpr Engine engines[] = {Engine::ReSidFp, Engine::ReSid, Engine::Lankila};
    std::size_t engineIndex = 0;
    auto switchAsked = Clock::now();
    bool switching = false;
    while (seconds() < options.seconds) {
        const PlayerSnapshot& s = player.snapshot();
        const double t = seconds();
        if (seeking && !s.busy) {
            std::printf("-- seek done in %.0f ms\n",
                        std::chrono::duration<double, std::milli>(Clock::now() - seekAsked).count());
            seeking = false;
            nextSeek = t + 1.0;
        }
        if (!seeking && seeks < options.seeksMs.size() && t >= nextSeek) {
            std::printf("-- seek to %llu ms\n", static_cast<unsigned long long>(options.seeksMs[seeks]));
            player.seek(options.seeksMs[seeks++]);
            seekAsked = Clock::now();
            seeking = true;
        }
        if (t >= nextSwitch) {
            engineIndex = (engineIndex + 1) % std::size(engines);
            EngineSettings settings;
            settings.sound = defaultSound(engines[engineIndex]);
            std::printf("-- switch to %s\n",
                        std::string(engineName(settings.sound.engine())).c_str());
            player.setEngineSettings(settings);
            switchAsked = Clock::now();
            switching = true;
            nextSwitch += options.switchEvery;
        }
        if (switching && s.engine.sound.engine() == engines[engineIndex]) {
            std::printf("-- heard the switch %.0f ms after asking\n",
                        std::chrono::duration<double, std::milli>(Clock::now() - switchAsked).count());
            switching = false;
        }
        if (t >= nextPrint) {
            print(t, s);
            nextPrint += 0.5;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    print(seconds(), player.snapshot());
    return player.snapshot().underrunEvents == 0 ? 0 : 2;
}

int bench(const Options& options)
{
    struct Variant {
        const char* name;
        Engine engine;
        Sampling sampling;
        bool fast;
    };
    const Variant variants[] = {
        {"reSIDfp resample", Engine::ReSidFp, Sampling::Resample, false},
        {"reSIDfp interpolate", Engine::ReSidFp, Sampling::Interpolate, false},
        {"reSID resample", Engine::ReSid, Sampling::Resample, false},
        {"reSID interpolate", Engine::ReSid, Sampling::Interpolate, false},
        {"reSID fast interpolate", Engine::ReSid, Sampling::Interpolate, true},
        {"Lankila resample", Engine::Lankila, Sampling::Resample, false},
        {"Lankila interpolate", Engine::Lankila, Sampling::Interpolate, false},
    };
    for (const std::string& path : options.files) {
        TuneFiles files;
        std::string error;
        if (!readTuneFile(path, files, error)) {
            std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
            continue;
        }
        const auto tune = parseTune(files, error);
        if (!tune) {
            std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
            continue;
        }
        char md5[SidTune::MD5_LENGTH + 1] = {};
        tune->createMD5New(md5);
        std::printf("%s\n", path.c_str());
        for (const Variant& variant : variants) {
            SessionParams params;
            params.files = &files;
            params.settings.sound = defaultSound(variant.engine);
            params.settings.sound.sampling = variant.sampling;
            if (auto* resid = std::get_if<ReSidSettings>(&params.settings.sound.values)) {
                resid->fastSampling = variant.fast;
            }
            params.powerOnDelay = powerOnDelayFor(md5);
            // The first session of each engine in the process builds shared tables; time a
            // warm one.
            (void)Session::create(params, error);
            const auto setupStart = Clock::now();
            const auto session = Session::create(params, error);
            const double setup = std::chrono::duration<double, std::milli>(Clock::now() - setupStart).count();
            if (!session) {
                std::fprintf(stderr, "  %s: %s\n", variant.name, error.c_str());
                continue;
            }
            const auto target = static_cast<std::uint64_t>(options.seconds * params.sampleRate);
            const auto start = Clock::now();
            session->fastForward(target, {});
            const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
            std::printf("  %-24s setup %6.1f ms   fast-forward %5.1fx real time (%.0f s in %.2f s)\n",
                        variant.name, setup, options.seconds / elapsed, options.seconds, elapsed);
        }
    }
    return 0;
}

} // namespace
} // namespace flipsid

int main(int argc, char* argv[])
{
    flipsid::tools::Utf8Args args(argc, argv);
    flipsid::Options options;
    if (!flipsid::parse(args.argc(), args.argv(), options)) {
        flipsid::printUsage();
        return 2;
    }
    return options.bench ? flipsid::bench(options) : flipsid::play(options);
}
