// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/common/audio_ring.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>

namespace flipsid {

AudioRing::AudioRing(std::size_t capacityFrames, std::uint32_t channels)
    : capacity_(std::max<std::size_t>(capacityFrames, 1)),
      mask_(std::bit_ceil(capacity_) - 1),
      channels_(std::max<std::uint32_t>(channels, 1)),
      data_(new float[(mask_ + 1) * channels_]())
{
    assert(capacityFrames > 0 && channels > 0);
}

AudioRing::~AudioRing() = default;

std::size_t AudioRing::write(const float* data, std::size_t frames) noexcept
{
    const std::size_t writePos = write_.load(std::memory_order_relaxed);
    std::size_t free = capacity_ - (writePos - cachedRead_);
    if (free < frames) {
        cachedRead_ = read_.load(std::memory_order_acquire);
        free = capacity_ - (writePos - cachedRead_);
    }
    const std::size_t count = std::min(frames, free);
    if (count == 0) {
        return 0;
    }

    // At most two copies: up to the end of the storage, then from its start.
    const std::size_t start = writePos & mask_;
    const std::size_t first = std::min(count, mask_ + 1 - start);
    const std::size_t frameBytes = channels_ * sizeof(float);
    std::memcpy(data_.get() + start * channels_, data, first * frameBytes);
    if (first < count) {
        std::memcpy(data_.get(), data + first * channels_, (count - first) * frameBytes);
    }
    write_.store(writePos + count, std::memory_order_release);
    return count;
}

std::size_t AudioRing::framesWritable() const noexcept
{
    // Read position first: it never passes the write position, so the difference can't
    // wrap below zero even when another thread asks.
    const std::size_t readPos = read_.load(std::memory_order_acquire);
    const std::size_t writePos = write_.load(std::memory_order_acquire);
    return capacity_ - std::min(writePos - readPos, capacity_);
}

void AudioRing::requestFlush() noexcept
{
    const std::size_t writePos = write_.load(std::memory_order_relaxed);
    // The end mark goes first, so a consumer that sees the flush also sees the mark.
    endMark_.store(writePos, std::memory_order_release);
    flushTarget_.store(writePos, std::memory_order_release);
}

void AudioRing::markEndOfStream() noexcept
{
    endMark_.store(write_.load(std::memory_order_relaxed), std::memory_order_release);
}

std::size_t AudioRing::flushDistance(std::size_t readPos) const noexcept
{
    const std::size_t distance = flushTarget_.load(std::memory_order_acquire) - readPos;
    return distance <= capacity_ ? distance : 0;
}

bool AudioRing::applyPendingFlush() noexcept
{
    const std::size_t readPos = read_.load(std::memory_order_relaxed);
    const std::size_t skip = flushDistance(readPos);
    if (skip == 0) {
        return false;
    }
    read_.store(readPos + skip, std::memory_order_release);
    // The cached write position may be older than the flush target; the acquire above
    // guarantees this load returns at least the target.
    cachedWrite_ = write_.load(std::memory_order_acquire);
    return true;
}

std::size_t AudioRing::read(float* data, std::size_t frames) noexcept
{
    applyPendingFlush();

    const std::size_t readPos = read_.load(std::memory_order_relaxed);
    std::size_t available = cachedWrite_ - readPos;
    if (available < frames) {
        cachedWrite_ = write_.load(std::memory_order_acquire);
        available = cachedWrite_ - readPos;
    }
    const std::size_t count = std::min(frames, available);
    if (count > 0) {
        copyOut(readPos, data, count);
    }
    return count;
}

std::size_t AudioRing::readUpToFlush(float* data, std::size_t frames) noexcept
{
    const std::size_t readPos = read_.load(std::memory_order_relaxed);
    // The write position before the flush target: a write position that includes frames
    // written after a flush request also makes that request's target visible (the producer
    // stores the target first), so those frames are never mistaken for old ones.
    cachedWrite_ = write_.load(std::memory_order_acquire);
    std::size_t available = cachedWrite_ - readPos;
    const std::size_t beforeFlush = flushDistance(readPos);
    if (beforeFlush > 0) {
        available = std::min(available, beforeFlush);
    }
    const std::size_t count = std::min(frames, available);
    if (count > 0) {
        copyOut(readPos, data, count);
    }
    return count;
}

void AudioRing::copyOut(std::size_t readPos, float* data, std::size_t count) noexcept
{
    const std::size_t start = readPos & mask_;
    const std::size_t first = std::min(count, mask_ + 1 - start);
    const std::size_t frameBytes = channels_ * sizeof(float);
    std::memcpy(data, data_.get() + start * channels_, first * frameBytes);
    if (first < count) {
        std::memcpy(data + first * channels_, data_.get(), (count - first) * frameBytes);
    }
    read_.store(readPos + count, std::memory_order_release);
}

std::size_t AudioRing::framesBeforeFlush() const noexcept
{
    return flushDistance(read_.load(std::memory_order_relaxed));
}

bool AudioRing::flushPending() const noexcept
{
    return flushDistance(read_.load(std::memory_order_acquire)) != 0;
}

std::size_t AudioRing::framesReadable() const noexcept
{
    std::size_t readPos = read_.load(std::memory_order_acquire);
    readPos += flushDistance(readPos);
    const std::size_t writePos = write_.load(std::memory_order_acquire);
    return std::min(writePos - readPos, capacity_);
}

bool AudioRing::atEndOfStream() const noexcept
{
    return read_.load(std::memory_order_relaxed) == endMark_.load(std::memory_order_acquire);
}

void AudioRing::reset() noexcept
{
    write_.store(0, std::memory_order_relaxed);
    read_.store(0, std::memory_order_relaxed);
    flushTarget_.store(0, std::memory_order_relaxed);
    endMark_.store(0, std::memory_order_relaxed);
    cachedRead_ = 0;
    cachedWrite_ = 0;
}

} // namespace flipsid
