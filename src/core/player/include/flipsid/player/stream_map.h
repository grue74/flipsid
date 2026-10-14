// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Maps positions in the AudioRing's stream (its free-running frame counters) to positions
// in the sessions that rendered them. The render thread starts a segment wherever the
// stream changes session: after a flush (load, seek, subtune, stop) and where an engine
// switch hands over. The UI then turns the ring's read position into the audible position
// in the tune, however much audio is still buffered.
//
// Part of the player's internals; public for tests.

#pragma once

#include <flipsid/player/session.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace flipsid {

struct StreamSegment {
    std::size_t streamStart = 0;    // ring position of the segment's first frame
    std::uint64_t sessionFrame = 0; // the session's position at streamStart
    // Starts after a flush, so it doesn't continue the segment before it: the stream jumps
    // there (a load, seek, subtune change or stop) rather than switching engines.
    bool afterFlush = false;
    SessionInfo session;
};

// The last few segments, oldest first. Plain data, so it can be published to the UI
// through a TripleBuffer without allocating.
class StreamMap {
public:
    // More than enough: once the ring's read position has passed a segment's successor,
    // the segment is never needed again, and the ring holds at most a few hundred ms.
    static constexpr std::size_t capacity = 8;

    void clear() noexcept { count_ = 0; }
    bool empty() const noexcept { return count_ == 0; }
    std::size_t size() const noexcept { return count_; }
    const StreamSegment& operator[](std::size_t i) const noexcept { return segments_[i]; }
    const StreamSegment& newest() const noexcept { return segments_[count_ - 1]; }

    // Segments start in stream order. A segment starting where the newest one does
    // replaces it (nothing was written for that one).
    void add(const StreamSegment& segment) noexcept
    {
        if (count_ > 0 && segments_[count_ - 1].streamStart == segment.streamStart) {
            segments_[count_ - 1] = segment;
            return;
        }
        if (count_ == capacity) {
            for (std::size_t i = 1; i < capacity; ++i) {
                segments_[i - 1] = segments_[i];
            }
            --count_;
        }
        segments_[count_++] = segment;
    }

    struct Position {
        const StreamSegment* segment;
        std::uint64_t sessionFrame;
    };

    // The segment holding stream position `stream`, and the session position there. A
    // position before the oldest segment maps to that segment's start. Positions compare
    // in modular order, like the ring's.
    std::optional<Position> locate(std::size_t stream) const noexcept
    {
        if (count_ == 0) {
            return std::nullopt;
        }
        for (std::size_t i = count_; i-- > 0;) {
            const StreamSegment& segment = segments_[i];
            const auto offset = static_cast<std::ptrdiff_t>(stream - segment.streamStart);
            if (offset >= 0) {
                return Position{&segment, segment.sessionFrame + static_cast<std::uint64_t>(offset)};
            }
        }
        return Position{&segments_[0], segments_[0].sessionFrame};
    }

    // The position the listener hears when the device has read up to `readPosition` and
    // holds `latency` more frames in its own buffers. That's `latency` frames back, but
    // never back across a flush: the old audio still in the device was faded out by the
    // hold that came with the flush, and a stopped or paused player would otherwise show
    // the old position until it plays again.
    std::optional<Position> locateAudible(std::size_t readPosition, std::size_t latency) const noexcept
    {
        const auto head = locate(readPosition);
        if (!head) {
            return head;
        }
        const StreamSegment& segment = *head->segment;
        const auto intoSegment = static_cast<std::ptrdiff_t>(readPosition - segment.streamStart);
        if (segment.afterFlush && intoSegment >= 0 &&
            static_cast<std::size_t>(intoSegment) <= latency) {
            return Position{&segment, segment.sessionFrame};
        }
        return locate(readPosition - latency);
    }

private:
    std::array<StreamSegment, capacity> segments_{};
    std::size_t count_ = 0;
};
static_assert(std::is_trivially_copyable_v<StreamMap>);

} // namespace flipsid
