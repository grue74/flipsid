// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <flipsid/common/cache_line.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace flipsid {

FLIPSID_BEGIN_CACHE_ALIGNED

// A single-producer, single-consumer ring of interleaved float frames: the player's
// render thread writes, the audio device callback reads. The constructor is the only
// allocation; read() and write() are wait-free and never block, lock or allocate.
//
// Positions are free-running frame counters (they wrap at SIZE_MAX, and all arithmetic
// is modular), so they also serve as a timeline: readPosition() is the stream position of
// the next frame the device will take, which the player maps to its audible position.
//
// Two producer-side markers change what the consumer does without the producer ever
// touching the read position itself:
//
//  - requestFlush() drops everything written so far. The consumer applies it on its next
//    read() or applyPendingFlush(), by moving its read position to where the flush was
//    requested. Until then the dropped frames still count as used space, so a producer
//    that refills right after a flush may see a nearly full ring for up to one device
//    period. The device callback applies flushes even while paused.
//  - markEndOfStream() says that no more frames follow the ones written so far (the tune
//    ended). When the consumer runs dry exactly there, atEndOfStream() is true and the
//    silence is intended, not an underrun. A flush sets the same mark.
//
// Memory ordering: the producer copies frames in and then publishes them with a release
// store of its write position; the consumer's acquire load of that position makes the
// frames visible before it copies them out. The consumer's release store of its read
// position likewise tells the producer (acquire) that it has finished reading those slots.
// The flush target and end mark are stored with release after the write position, so a
// consumer that sees them (acquire) also sees a write position at least that far along.
class AudioRing {
public:
    // Rounds the storage up to a power of two for cheap index masking, but never holds
    // more than capacityFrames, so the ring adds exactly the latency asked for.
    AudioRing(std::size_t capacityFrames, std::uint32_t channels);
    ~AudioRing();

    AudioRing(const AudioRing&) = delete;
    AudioRing& operator=(const AudioRing&) = delete;

    std::size_t capacity() const noexcept { return capacity_; }
    std::uint32_t channels() const noexcept { return channels_; }

    // Producer. Copies up to `frames` frames (frames * channels() floats) and returns how
    // many fitted.
    std::size_t write(const float* data, std::size_t frames) noexcept;
    std::size_t framesWritable() const noexcept;
    void requestFlush() noexcept;
    void markEndOfStream() noexcept;

    // Consumer. Copies up to `frames` frames and returns how many were available, after
    // applying any pending flush.
    std::size_t read(float* data, std::size_t frames) noexcept;
    std::size_t framesReadable() const noexcept;
    // Applies a pending flush without reading; returns whether there was one.
    bool applyPendingFlush() noexcept;
    // True when the consumer has read everything up to the latest end-of-stream mark (or
    // flush) and nothing has been written after it.
    bool atEndOfStream() const noexcept;

    // Any thread, as a snapshot. See the class comment.
    std::size_t readPosition() const noexcept { return read_.load(std::memory_order_acquire); }
    std::size_t writePosition() const noexcept { return write_.load(std::memory_order_acquire); }

    // Empties the ring and restarts the positions at zero. Only while neither side is
    // running (e.g. the device is closed and the render thread is parked).
    void reset() noexcept;

private:
    // Frames between the consumer's read position and a pending flush target, or zero when
    // there's none. A target that's already behind the read position wraps around to a
    // huge difference, which the capacity check rejects.
    std::size_t flushDistance(std::size_t readPos) const noexcept;

    // Written by the producer.
    alignas(cacheLineSize) std::atomic<std::size_t> write_{0};
    std::size_t cachedRead_ = 0;

    // Written by the consumer.
    alignas(cacheLineSize) std::atomic<std::size_t> read_{0};
    std::size_t cachedWrite_ = 0;

    // Written rarely by the producer, read by the consumer on every read().
    alignas(cacheLineSize) std::atomic<std::size_t> flushTarget_{0};
    std::atomic<std::size_t> endMark_{0};

    // Immutable after construction.
    alignas(cacheLineSize) const std::size_t capacity_;
    const std::size_t mask_;
    const std::uint32_t channels_;
    const std::unique_ptr<float[]> data_;
};

FLIPSID_END_CACHE_ALIGNED

} // namespace flipsid
