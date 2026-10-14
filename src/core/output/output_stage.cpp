// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/output/output_stage.h>

#include <flipsid/common/audio_ring.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>

namespace flipsid {
namespace {

float clip(float sample) noexcept
{
    return std::clamp(sample, -1.0f, 1.0f);
}

template <typename T>
void add(std::atomic<T>& counter, T amount) noexcept
{
    counter.store(counter.load(std::memory_order_relaxed) + amount, std::memory_order_relaxed);
}

} // namespace

void OutputStage::bind(AudioRing* ring, std::uint32_t sampleRate) noexcept
{
    ring_ = ring;
    channels_ = ring ? ring->channels() : 0;
    rampFrames_ = static_cast<std::uint32_t>(
        std::max(1L, std::lround(static_cast<double>(sampleRate) * rampMs / 1000.0)));
    starved_ = false;
    // A ramp in progress would be measured in the old rate's frames; finish it.
    gain_ = rampTarget_;
    rampLeft_ = 0;
}

void OutputStage::setVolume(float linear) noexcept
{
    // !(x > 0) also catches NaN.
    const float volume = !(linear > 0.0f) ? 0.0f : std::min(linear, maxVolume);
    volume_.store(volume, std::memory_order_relaxed);
}

std::uint32_t OutputStage::hold() noexcept
{
    return holdsTaken_.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void OutputStage::releaseHold(std::uint32_t token) noexcept
{
    std::uint32_t released = holdsReleased_.load(std::memory_order_relaxed);
    // Only ever forward (in modular order), so a late release of an older token can't
    // re-arm a hold that a newer release has already lifted. Release: whatever the
    // producer wrote or flushed before releasing is visible to process() once it sees the
    // hold lifted.
    while (static_cast<std::int32_t>(token - released) > 0 &&
           !holdsReleased_.compare_exchange_weak(released, token, std::memory_order_release,
                                                 std::memory_order_relaxed)) {
    }
}

bool OutputStage::held() const noexcept
{
    return holdsTaken_.load(std::memory_order_acquire) !=
           holdsReleased_.load(std::memory_order_acquire);
}

void OutputStage::process(float* out, std::uint32_t frames) noexcept
{
    assert(ring_ != nullptr);
    if (ring_ == nullptr) {
        return;
    }
    const std::size_t channels = channels_;

    // A flush replaces the buffered audio. Silent already (paused, held, muted, or the fade
    // done): apply it now, so the producer can refill even while paused. Still audible:
    // fade out over the frames before the flush mark first, as if held, and apply it once
    // silent, so a flush never cuts the sound mid-waveform, whether or not this stage saw
    // the hold that came with it.
    if (gain_ == 0.0f) {
        ring_->applyPendingFlush();
    }
    const bool flushing = ring_->framesBeforeFlush() > 0;

    const bool paused = flushing || paused_.load(std::memory_order_relaxed) || held();
    const bool silent = paused || muted_.load(std::memory_order_relaxed) ||
                        !localOutput_.load(std::memory_order_relaxed);
    const float target = silent ? 0.0f : volume_.load(std::memory_order_relaxed);
    if (target != rampTarget_) {
        rampTarget_ = target;
        rampLeft_ = rampFrames_;
        rampIncrement_ = (target - gain_) / static_cast<float>(rampFrames_);
    }

    // While paused, only the fade-out takes frames; the rest stays for resume. Never past a
    // flush mark: frames after it are the new audio, which starts with a fade-in. At the
    // end of the stream there's nothing to fade: a flush of an empty ring (a load before
    // anything played, or after a tune ended) leaves no mark between the read position
    // and the next tune's first frames, which would otherwise be taken here.
    std::size_t wanted = frames;
    if (paused) {
        wanted = ring_->atEndOfStream() ? 0 : std::min<std::size_t>(frames, rampLeft_);
    }
    const std::size_t got = wanted > 0 ? ring_->readUpToFlush(out, wanted) : 0;
    if (got > 0) {
        add<std::uint64_t>(framesPlayed_, got);
    }

    // Running dry at a flush mark, like at the end of the stream, is intended.
    const bool starved = got < wanted && !flushing && !ring_->atEndOfStream();
    if (starved) {
        add<std::uint64_t>(underrunFrames_, wanted - got);
        if (!starved_) {
            add<std::uint32_t>(underrunEvents_, 1);
        }
    }
    starved_ = starved;

    std::fill(out + got * channels, out + std::size_t{frames} * channels, 0.0f);
    applyGain(out, frames);

    if (flushing && gain_ == 0.0f) {
        ring_->applyPendingFlush();
    }
}

void OutputStage::applyGain(float* out, std::size_t frames) noexcept
{
    const std::size_t channels = channels_;
    std::size_t frame = 0;

    for (; frame < frames && rampLeft_ > 0; ++frame) {
        --rampLeft_;
        gain_ = rampLeft_ == 0 ? rampTarget_ : gain_ + rampIncrement_;
        float* sample = out + frame * channels;
        for (std::size_t c = 0; c < channels; ++c) {
            sample[c] = clip(sample[c] * gain_);
        }
    }

    float* rest = out + frame * channels;
    const std::size_t samples = (frames - frame) * channels;
    if (gain_ == 0.0f) {
        std::fill_n(rest, samples, 0.0f);
    } else {
        const float gain = gain_;
        for (std::size_t i = 0; i < samples; ++i) {
            rest[i] = clip(rest[i] * gain);
        }
    }
}

} // namespace flipsid
