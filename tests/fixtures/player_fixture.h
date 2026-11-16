// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// For the player tests: a stand-in for the audio device that reads the ring on its own
// thread and keeps everything it read, and reference renders made the way the player
// makes its sessions.

#pragma once

#include "psid_fixture.h"
#include "sanitizers.h"

#include <flipsid/common/audio_ring.h>
#include <flipsid/player/player.h>
#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace flipsid::test {

// Reads the ring like a device would, in 10 ms periods at `speed` times real time, and
// keeps every frame it read. The test thread must not read the ring itself meanwhile.
class RingSink {
public:
    RingSink(AudioRing& ring, double speed, std::size_t reserveFrames = 48000 * 20)
        : ring_(ring), channels_(ring.channels()), period_(std::chrono::microseconds(
                                                        static_cast<std::int64_t>(10000 / speed)))
    {
        frames_.reserve(reserveFrames * channels_);
        thread_ = std::thread([this] { run(); });
    }

    ~RingSink() { stop(); }

    RingSink(const RingSink&) = delete;
    RingSink& operator=(const RingSink&) = delete;

    void stop()
    {
        stop_.store(true);
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void setRunning(bool running) { running_.store(running); }

    std::size_t framesRead() const { return count_.load(); }

    // Everything read so far, interleaved.
    std::vector<float> frames() const
    {
        std::lock_guard lock(mutex_);
        return frames_;
    }

    // Blocks until the sink has read at least `count` frames in total.
    bool waitForFrames(std::size_t count, std::chrono::milliseconds timeout = std::chrono::seconds(10))
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (framesRead() < count) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

private:
    void run()
    {
        constexpr std::size_t periodFrames = 480;
        std::vector<float> buffer(periodFrames * channels_);
        auto next = std::chrono::steady_clock::now();
        while (!stop_.load()) {
            if (running_.load()) {
                const std::size_t got = ring_.read(buffer.data(), periodFrames);
                if (got > 0) {
                    std::lock_guard lock(mutex_);
                    frames_.insert(frames_.end(), buffer.begin(),
                                   buffer.begin() + static_cast<std::ptrdiff_t>(got * channels_));
                    count_.store(frames_.size() / channels_);
                }
            }
            next += period_;
            std::this_thread::sleep_until(next);
        }
    }

    AudioRing& ring_;
    const std::uint32_t channels_;
    const std::chrono::steady_clock::duration period_;
    mutable std::mutex mutex_;
    std::vector<float> frames_;
    std::atomic<std::size_t> count_{0};
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{true};
    std::thread thread_;
};

// Renders `frames` frames of a subtune from its start, as the player's sessions do.
inline std::vector<float> referenceRender(std::span<const std::uint8_t> data,
                                          const EngineSettings& settings, std::uint32_t subtune,
                                          std::uint16_t powerOnDelay, std::size_t frames,
                                          std::uint32_t sampleRate = 48000, std::uint32_t channels = 2)
{
    TuneFiles files;
    files.name = "tune.sid";
    files.data.assign(data.begin(), data.end());
    SessionParams params;
    params.files = &files;
    params.subtune = subtune;
    params.settings = settings;
    params.sampleRate = sampleRate;
    params.channels = channels;
    params.powerOnDelay = powerOnDelay;
    std::string error;
    const std::unique_ptr<Session> session = Session::create(params, error);
    REQUIRE_MESSAGE(session != nullptr, error);
    std::vector<float> out;
    out.reserve(frames * channels);
    while (out.size() < frames * channels) {
        if (session->stagedFrames() == 0) {
            REQUIRE(session->refill());
        }
        const std::size_t n =
            std::min(session->stagedFrames(), frames - out.size() / channels);
        out.insert(out.end(), session->stagedData(), session->stagedData() + n * channels);
        session->consume(n);
    }
    return out;
}

// The sink's speed for a test with a live engine switch (#234, #464): the switch's new
// session catches up by emulating faster than the ring is consumed. In real time, as a
// device does, in an optimised build; a debug build's engines run at about real time, so
// the catch-up was marginal there and failed under load (and always on an i9 laptop);
// sanitizer builds emulate slower than real time still.
inline constexpr double switchSinkSpeed = sanitizedBuild ? 0.15 : debugBuild ? 0.5 : 1.0;

// Polls the player's snapshot until the condition holds.
inline bool waitForSnapshot(Player& player, const std::function<bool(const PlayerSnapshot&)>& condition,
                            std::chrono::milliseconds timeout = std::chrono::seconds(10))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition(player.snapshot())) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

inline bool waitUntilIdle(Player& player, std::chrono::milliseconds timeout = std::chrono::seconds(10))
{
    return waitForSnapshot(player, [](const PlayerSnapshot& s) { return !s.busy; }, timeout);
}

// Interleaved frames [first, first + count) of the left channel.
inline std::vector<float> leftChannel(const std::vector<float>& frames, std::uint32_t channels,
                                      std::size_t first, std::size_t count)
{
    std::vector<float> out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = frames[(first + i) * channels];
    }
    return out;
}

} // namespace flipsid::test
