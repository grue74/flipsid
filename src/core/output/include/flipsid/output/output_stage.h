// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#pragma once

#include <flipsid/common/cache_line.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace flipsid {

class AudioRing;

FLIPSID_BEGIN_CACHE_ALIGNED

// The work AudioOutput's device callback does, without the device: take frames from the
// ring, apply volume, mute and pause, clip to [-1, 1], and count what was played and what
// was missing. It's a class of its own so that tests can drive it deterministically.
// process() is real-time safe: no allocation, locks, I/O or exceptions.
//
// Volume, mute and pause changes go through a linear gain ramp of rampMs, so none of them
// click. Pause fades out, taking from the ring only the frames the fade needs, and then
// outputs silence without consuming anything; resume fades in from the next frame. The
// gain starts at zero, so the very first audio fades in too. Mute keeps consuming, so
// playback time moves on while muted.
//
// Local output off is a second mute with another owner: while Ultimate devices play the
// tune (DESIGN §7.1), the emulation keeps running for the visuals and the time, but its
// audio stays off the speakers. A flag of its own leaves the user's mute as they set it.
//
// Underruns: when the ring can't fill the buffer, the rest is silence. That counts as an
// underrun unless the ring ran dry exactly at its end-of-stream mark or last flush
// (AudioRing::markEndOfStream()), where silence is intended. Consecutive short buffers are
// one underrun event.
//
// Flushes: a flush (AudioRing::requestFlush()) is applied as soon as the output is
// silent. While it's audible, the stage first fades out over the frames before the flush
// mark, exactly as for a pause, and reads nothing written after the mark until the flush
// is applied; the new audio then fades in (unless something else keeps it silent). So a
// flush can't cut the sound off or jump into the new audio at full gain, even when it
// comes without a hold, or with one this stage never got to see.
//
// Holds are a second pause that belongs to the producer rather than the user: the player
// takes one the moment the user asks for a new tune, subtune or position, so the old audio
// fades out at once, and releases it when the new audio is in the ring, which then fades
// in. A hold behaves exactly like pause. Holds are numbered: releasing a hold also
// releases every older one, and the stage stays held while any newer one is outstanding,
// so overlapping transitions end only when the last one does. Pause and holds are
// separate flags because they have different owners; with one flag, the player lifting
// its hold could undo a pause the user pressed a moment earlier.
class OutputStage {
public:
    static constexpr float rampMs = 5.0f;
    static constexpr float maxVolume = 4.0f; // +12 dB; anything above 1 relies on the clipper

    OutputStage() = default;
    OutputStage(const OutputStage&) = delete;
    OutputStage& operator=(const OutputStage&) = delete;

    // Only while process() can't run (before the device starts, or after it's closed).
    // The ring's channel count is the output's.
    void bind(AudioRing* ring, std::uint32_t sampleRate) noexcept;

    // Audio thread. Writes frames * channels floats to `out`.
    void process(float* out, std::uint32_t frames) noexcept;

    // Any thread. Volume is linear gain, clamped to [0, maxVolume].
    void setVolume(float linear) noexcept;
    void setMuted(bool muted) noexcept { muted_.store(muted, std::memory_order_relaxed); }
    void setPaused(bool paused) noexcept { paused_.store(paused, std::memory_order_relaxed); }
    void setLocalOutput(bool on) noexcept { localOutput_.store(on, std::memory_order_relaxed); }
    float volume() const noexcept { return volume_.load(std::memory_order_relaxed); }
    bool muted() const noexcept { return muted_.load(std::memory_order_relaxed); }
    bool paused() const noexcept { return paused_.load(std::memory_order_relaxed); }
    bool localOutput() const noexcept { return localOutput_.load(std::memory_order_relaxed); }

    // Any thread. Takes a new hold and returns its token for releaseHold().
    std::uint32_t hold() noexcept;
    // Any thread. Releases the hold with this token and all older ones; releasing an
    // already released token does nothing. Release only after the audio that should follow
    // the hold is in the ring (or has been flushed away): the release publishes it.
    void releaseHold(std::uint32_t token) noexcept;
    bool held() const noexcept;

    // Any thread. Counters over the stage's whole lifetime; framesPlayed counts frames taken
    // from the ring (not the silence inserted for underruns or pauses).
    std::uint64_t framesPlayed() const noexcept
    {
        return framesPlayed_.load(std::memory_order_relaxed);
    }
    std::uint64_t underrunFrames() const noexcept
    {
        return underrunFrames_.load(std::memory_order_relaxed);
    }
    std::uint32_t underrunEvents() const noexcept
    {
        return underrunEvents_.load(std::memory_order_relaxed);
    }

private:
    void applyGain(float* out, std::size_t frames) noexcept;

    // Set by bind().
    AudioRing* ring_ = nullptr;
    std::uint32_t channels_ = 0;
    std::uint32_t rampFrames_ = 1;

    // Audio thread only. A ramp always takes rampFrames_ and counts them down in whole
    // frames, so it ends exactly on its target, and a pause knows exactly how many frames
    // its fade-out takes from the ring.
    float gain_ = 0.0f;
    float rampTarget_ = 0.0f;
    float rampIncrement_ = 0.0f;
    std::uint32_t rampLeft_ = 0;
    bool starved_ = false;

    // Written by the audio thread. Only it writes them, so plain load + store (not an
    // atomic read-modify-write) is enough; relaxed because they're statistics that don't
    // publish other data.
    alignas(cacheLineSize) std::atomic<std::uint64_t> framesPlayed_{0};
    std::atomic<std::uint64_t> underrunFrames_{0};
    std::atomic<std::uint32_t> underrunEvents_{0};

    // Written by control threads, read by the audio thread once per buffer.
    alignas(cacheLineSize) std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> localOutput_{true};
    // Tokens are counters: held while the newest hold taken isn't the newest released.
    std::atomic<std::uint32_t> holdsTaken_{0};
    std::atomic<std::uint32_t> holdsReleased_{0};

    static_assert(std::atomic<float>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
};

FLIPSID_END_CACHE_ALIGNED

} // namespace flipsid
