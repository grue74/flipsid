// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// AudioRing: geometry, wrap-around, flush and end-of-stream on one thread, then a render
// thread and a device thread passing a counting sequence.

#include <flipsid/common/audio_ring.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

// Frame n carries n in channel 0 and -n, n + 0.5, ... in the others, so a frame that comes
// back shuffled or torn between channels shows up. Floats hold integers exactly up to 2^24.
float sampleValue(std::size_t frame, std::uint32_t channel)
{
    const auto n = static_cast<float>(frame);
    switch (channel % 3) {
    case 0: return n;
    case 1: return -n;
    default: return n + 0.5f;
    }
}

std::vector<float> makeFrames(std::size_t first, std::size_t count, std::uint32_t channels)
{
    std::vector<float> data(count * channels);
    for (std::size_t i = 0; i < count; ++i) {
        for (std::uint32_t c = 0; c < channels; ++c) {
            data[i * channels + c] = sampleValue(first + i, c);
        }
    }
    return data;
}

// Returns the number of samples that don't match frames first, first + 1, ...
std::size_t countMismatches(const float* data, std::size_t first, std::size_t count,
                            std::uint32_t channels)
{
    std::size_t bad = 0;
    for (std::size_t i = 0; i < count; ++i) {
        for (std::uint32_t c = 0; c < channels; ++c) {
            bad += data[i * channels + c] != sampleValue(first + i, c);
        }
    }
    return bad;
}

TEST_CASE("AudioRing holds exactly its capacity")
{
    AudioRing ring(1000, 2); // stored in 1024 frames, but only 1000 usable
    CHECK(ring.capacity() == 1000);
    CHECK(ring.channels() == 2);
    CHECK(ring.framesWritable() == 1000);
    CHECK(ring.framesReadable() == 0);

    std::vector<float> out(2 * 1200, -7.0f);
    CHECK(ring.read(out.data(), 10) == 0);
    CHECK(out[0] == -7.0f); // untouched

    const auto in = makeFrames(0, 1200, 2);
    CHECK(ring.write(in.data(), 1200) == 1000);
    CHECK(ring.framesWritable() == 0);
    CHECK(ring.framesReadable() == 1000);
    CHECK(ring.write(in.data(), 1) == 0);

    REQUIRE(ring.read(out.data(), 300) == 300);
    CHECK(countMismatches(out.data(), 0, 300, 2) == 0);
    CHECK(ring.framesWritable() == 300);
    CHECK(ring.framesReadable() == 700);
    CHECK(ring.readPosition() == 300);
    CHECK(ring.writePosition() == 1000);

    REQUIRE(ring.read(out.data(), 2000) == 700);
    CHECK(countMismatches(out.data(), 300, 700, 2) == 0);
    CHECK(ring.framesReadable() == 0);
}

TEST_CASE("AudioRing keeps frames intact across the wrap")
{
    constexpr std::uint32_t channels = 3;
    AudioRing ring(100, channels);
    std::size_t written = 0;
    std::size_t read = 0;
    std::size_t bad = 0;
    std::vector<float> out(64 * channels);
    // Chunk sizes that don't divide the storage size (128) move the split point around.
    for (std::size_t round = 0; round < 2000; ++round) {
        const std::size_t toWrite = 1 + (round * 7) % 37;
        const auto in = makeFrames(written, toWrite, channels);
        written += ring.write(in.data(), toWrite);

        const std::size_t toRead = 1 + (round * 5) % 41;
        const std::size_t got = ring.read(out.data(), toRead);
        bad += countMismatches(out.data(), read, got, channels);
        read += got;
        REQUIRE(written - read == ring.framesReadable());
    }
    CHECK(bad == 0);
    CHECK(read > 20000); // many times around the 128-frame storage
}

TEST_CASE("AudioRing flush drops what was written before it")
{
    AudioRing ring(1000, 2);
    const auto in = makeFrames(0, 600, 2);
    REQUIRE(ring.write(in.data(), 500) == 500);

    std::vector<float> out(2 * 1000);
    REQUIRE(ring.read(out.data(), 100) == 100);

    ring.requestFlush();
    CHECK(ring.framesReadable() == 0);
    // The consumer hasn't applied the flush yet, so the dropped frames still take space.
    CHECK(ring.framesWritable() == 600);
    CHECK(ring.readPosition() == 100);

    REQUIRE(ring.write(in.data() + 2 * 500, 100) == 100); // frames 500..599
    CHECK(ring.framesReadable() == 100);

    REQUIRE(ring.read(out.data(), 1000) == 100);
    CHECK(countMismatches(out.data(), 500, 100, 2) == 0);
    CHECK(ring.readPosition() == 600);
    CHECK(ring.framesWritable() == 1000);
    CHECK_FALSE(ring.applyPendingFlush()); // already applied, and stays applied

    SUBCASE("applyPendingFlush without reading")
    {
        REQUIRE(ring.write(in.data(), 300) == 300);
        ring.requestFlush();
        CHECK(ring.applyPendingFlush());
        CHECK_FALSE(ring.applyPendingFlush());
        CHECK(ring.readPosition() == 900);
        CHECK(ring.framesReadable() == 0);
        CHECK(ring.framesWritable() == 1000);
    }

    SUBCASE("an old flush target never pulls the read position back")
    {
        std::size_t next = 600;
        for (int round = 0; round < 50; ++round) {
            const auto more = makeFrames(next, 700, 2);
            REQUIRE(ring.write(more.data(), 700) == 700);
            REQUIRE(ring.read(out.data(), 700) == 700);
            REQUIRE(countMismatches(out.data(), next, 700, 2) == 0);
            next += 700;
        }
        CHECK(ring.readPosition() == next);
    }
}

TEST_CASE("AudioRing readUpToFlush stops at a pending flush and leaves it pending")
{
    AudioRing ring(1000, 2);
    const auto in = makeFrames(0, 900, 2);
    std::vector<float> out(2 * 1000);
    REQUIRE(ring.write(in.data(), 300) == 300);
    CHECK_FALSE(ring.flushPending());
    CHECK(ring.framesBeforeFlush() == 0);

    // Without a flush it reads like read().
    REQUIRE(ring.readUpToFlush(out.data(), 100) == 100);
    CHECK(countMismatches(out.data(), 0, 100, 2) == 0);

    ring.requestFlush(); // at 300: frames 100..299 are dropped
    REQUIRE(ring.write(in.data() + 2 * 300, 200) == 200); // frames 300..499, after the mark
    CHECK(ring.flushPending());
    CHECK(ring.framesBeforeFlush() == 200);

    // The old frames first, and never a new one, however many are asked for.
    REQUIRE(ring.readUpToFlush(out.data(), 150) == 150);
    CHECK(countMismatches(out.data(), 100, 150, 2) == 0);
    REQUIRE(ring.readUpToFlush(out.data(), 1000) == 50);
    CHECK(countMismatches(out.data(), 250, 50, 2) == 0);
    // At the mark nothing is left to drop: the flush counts as applied.
    CHECK(ring.framesBeforeFlush() == 0);
    CHECK_FALSE(ring.flushPending());
    CHECK(ring.atEndOfStream()); // running dry at a flush mark is intended

    // Then the new audio.
    REQUIRE(ring.readUpToFlush(out.data(), 1000) == 200);
    CHECK(countMismatches(out.data(), 300, 200, 2) == 0);

    SUBCASE("applyPendingFlush skips what's left before the mark")
    {
        REQUIRE(ring.write(in.data() + 2 * 500, 100) == 100);
        ring.requestFlush();
        CHECK(ring.flushPending());
        REQUIRE(ring.readUpToFlush(out.data(), 10) == 10);
        CHECK(ring.applyPendingFlush());
        CHECK_FALSE(ring.flushPending());
        CHECK(ring.framesReadable() == 0);
        CHECK(ring.framesWritable() == 1000);
    }
}

TEST_CASE("AudioRing tells an end of stream from running dry")
{
    AudioRing ring(256, 1);
    std::vector<float> out(256);
    const auto in = makeFrames(0, 256, 1);

    CHECK(ring.atEndOfStream()); // nothing written yet: silence is expected

    REQUIRE(ring.write(in.data(), 10) == 10);
    ring.markEndOfStream();
    CHECK(ring.read(out.data(), 16) == 10);
    CHECK(ring.atEndOfStream());

    REQUIRE(ring.write(in.data(), 10) == 10); // a new stream, not marked
    CHECK(ring.read(out.data(), 16) == 10);
    CHECK_FALSE(ring.atEndOfStream());

    REQUIRE(ring.write(in.data(), 10) == 10);
    ring.requestFlush(); // a flush marks the end too
    CHECK(ring.read(out.data(), 16) == 0);
    CHECK(ring.atEndOfStream());
}

TEST_CASE("AudioRing reset empties it and restarts the positions")
{
    AudioRing ring(64, 2);
    const auto in = makeFrames(0, 50, 2);
    REQUIRE(ring.write(in.data(), 50) == 50);
    ring.requestFlush();
    ring.reset();
    CHECK(ring.framesReadable() == 0);
    CHECK(ring.framesWritable() == 64);
    CHECK(ring.readPosition() == 0);
    CHECK(ring.writePosition() == 0);
    CHECK_FALSE(ring.applyPendingFlush());

    REQUIRE(ring.write(in.data(), 50) == 50);
    std::vector<float> out(2 * 50);
    REQUIRE(ring.read(out.data(), 50) == 50);
    CHECK(countMismatches(out.data(), 0, 50, 2) == 0);
}

TEST_CASE("AudioRing passes a counting sequence between two threads")
{
    constexpr std::uint32_t channels = 2;
    constexpr std::size_t total = std::size_t{1} << 22; // ~4.2 million frames, ~87 s at 48 kHz
    AudioRing ring(1000, channels);

    std::thread producer([&ring] {
        std::vector<float> chunk(300 * channels);
        std::size_t next = 0;
        std::size_t round = 0;
        while (next < total) {
            const std::size_t size = std::min<std::size_t>(1 + (round++ * 13) % 300, total - next);
            for (std::size_t i = 0; i < size; ++i) {
                for (std::uint32_t c = 0; c < channels; ++c) {
                    chunk[i * channels + c] = sampleValue(next + i, c);
                }
            }
            std::size_t done = 0;
            while (done < size) {
                const std::size_t n = ring.write(chunk.data() + done * channels, size - done);
                if (n == 0) {
                    std::this_thread::yield();
                }
                done += n;
            }
            next += size;
        }
    });

    std::vector<float> out(256 * channels);
    std::size_t received = 0;
    std::size_t bad = 0;
    std::size_t round = 0;
    while (received < total) {
        const std::size_t got = ring.read(out.data(), 1 + (round++ * 11) % 256);
        if (got == 0) {
            std::this_thread::yield();
            continue;
        }
        bad += countMismatches(out.data(), received, got, channels);
        received += got;
    }
    producer.join();

    CHECK(bad == 0);
    CHECK(ring.framesReadable() == 0);
}

TEST_CASE("AudioRing flushes from the render thread while the device thread reads")
{
    constexpr std::uint32_t channels = 2;
    constexpr std::size_t total = std::size_t{1} << 20;
    constexpr std::size_t tail = 5000; // written after the last flush, so all of it must arrive
    AudioRing ring(1000, channels);

    std::thread producer([&ring] {
        std::vector<float> chunk(128 * channels);
        std::size_t next = 0;
        while (next < total) {
            const std::size_t size = std::min<std::size_t>(128, total - next);
            for (std::size_t i = 0; i < size; ++i) {
                for (std::uint32_t c = 0; c < channels; ++c) {
                    chunk[i * channels + c] = sampleValue(next + i, c);
                }
            }
            std::size_t done = 0;
            while (done < size) {
                const std::size_t n = ring.write(chunk.data() + done * channels, size - done);
                if (n == 0) {
                    std::this_thread::yield();
                }
                done += n;
            }
            next += size;
            if (next % 8192 == 0 && next < total - tail) {
                ring.requestFlush();
            }
        }
    });

    // Frames may be dropped, but whatever arrives must be whole, in order and unique, and
    // the stream must end with the last frame.
    std::vector<float> out(200 * channels);
    float last = -1.0f;
    std::size_t bad = 0;
    std::size_t received = 0;
    while (last != static_cast<float>(total - 1)) {
        const std::size_t got = ring.read(out.data(), 200);
        if (got == 0) {
            std::this_thread::yield();
            continue;
        }
        for (std::size_t i = 0; i < got; ++i) {
            const float value = out[i * channels];
            bad += !(value > last) || out[i * channels + 1] != -value;
            last = value;
        }
        received += got;
    }
    producer.join();

    CHECK(bad == 0);
    CHECK(received >= tail);
}

} // namespace
} // namespace flipsid
