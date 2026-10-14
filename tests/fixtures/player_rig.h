// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// For the player tests: a Player on miniaudio's null backend, and helpers to compare what
// it rendered with reference renders.

#pragma once

#include "player_fixture.h"
#include "sanitizers.h"

#include <flipsid/log/log.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace flipsid::test {

inline constexpr std::uint32_t rate = 48000;

// The player logs loads, seeks and errors; keep that out of the test output.
struct QuietLog {
    QuietLog() { log::setStderrEcho(false); }
    ~QuietLog() { log::setStderrEcho(true); }
};

inline AudioOutput::OpenParams outputParams(std::uint32_t sampleRate = rate)
{
    AudioOutput::OpenParams params;
    params.sampleRate = sampleRate;
    params.channels = 2;
    params.bufferMs = 150;
    return params;
}

// An output on the null backend and a player on it. With startDevice the null device
// consumes the ring in real time; without, the test does (RingSink).
struct Rig {
    explicit Rig(bool startDevice = false)
    {
        REQUIRE(output.open(outputParams()));
        if (startDevice) {
            REQUIRE(output.start());
        }
        player = std::make_unique<Player>(output);
    }
    ~Rig() { player.reset(); }

    QuietLog quiet;
    AudioOutput output{AudioOutput::Backend::Null};
    std::unique_ptr<Player> player;
};

// No new underruns since `before`, where the machine can be expected to keep up.
inline void checkNoUnderruns(AudioOutput& output, std::uint32_t before)
{
    const std::uint32_t now = output.stats().underrunEvents;
    if (realtimeChecks()) {
        CHECK(now == before);
    } else if (now != before) {
        MESSAGE((now - before) << " underruns (not checked)");
    }
}

inline EngineSettings resid()
{
    EngineSettings settings;
    settings.sound = defaultSound(Engine::ReSid);
    return settings;
}

inline std::vector<short> toShorts(const std::vector<float>& frames, std::size_t first, std::size_t count)
{
    std::vector<short> out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = static_cast<short>(std::lround(frames[(first + i) * 2] * 32767.0f));
    }
    return out;
}

// Where `pattern` (interleaved stereo) starts in `frames`, searching from `from`.
inline std::optional<std::size_t> find(const std::vector<float>& frames, const std::vector<float>& pattern,
                                std::size_t from = 0)
{
    const std::size_t total = frames.size() / 2;
    const std::size_t length = pattern.size() / 2;
    for (std::size_t i = from; i + length <= total; ++i) {
        if (std::equal(pattern.begin(), pattern.end(), frames.begin() + static_cast<std::ptrdiff_t>(i * 2))) {
            return i;
        }
    }
    return std::nullopt;
}

inline std::optional<std::size_t> findLast(const std::vector<float>& frames, const std::vector<float>& pattern)
{
    const std::size_t total = frames.size() / 2;
    const std::size_t length = pattern.size() / 2;
    for (std::size_t i = total >= length ? total - length + 1 : 0; i-- > 0;) {
        if (std::equal(pattern.begin(), pattern.end(), frames.begin() + static_cast<std::ptrdiff_t>(i * 2))) {
            return i;
        }
    }
    return std::nullopt;
}

inline std::vector<float> slice(const std::vector<float>& frames, std::size_t first, std::size_t count)
{
    return {frames.begin() + static_cast<std::ptrdiff_t>(first * 2),
            frames.begin() + static_cast<std::ptrdiff_t>((first + count) * 2)};
}

// The first frame where two runs of stereo frames differ, or -1 if they're the same (a
// readable failure message instead of two dumped vectors).
inline long firstDifference(const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size()) {
        return -2;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] != b[i]) {
            return static_cast<long>(i / 2);
        }
    }
    return -1;
}

} // namespace flipsid::test
