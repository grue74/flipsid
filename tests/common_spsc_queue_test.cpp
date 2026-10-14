// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// SpscQueue: edge cases on one thread, then a producer and a consumer thread that check
// nothing is lost, duplicated or reordered.

#include <flipsid/common/spsc_queue.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <thread>
#include <utility>

namespace flipsid {
namespace {

TEST_CASE("SpscQueue fills to capacity and empties in order")
{
    SpscQueue<int, 4> queue;
    CHECK(queue.capacity() == 4);
    CHECK(queue.emptyApprox());

    int out = -1;
    CHECK_FALSE(queue.tryPop(out));
    CHECK(out == -1);

    for (int i = 0; i < 4; ++i) {
        CHECK(queue.tryPush(i));
    }
    CHECK_FALSE(queue.tryPush(99));
    CHECK(queue.sizeApprox() == 4);

    for (int i = 0; i < 4; ++i) {
        REQUIRE(queue.tryPop(out));
        CHECK(out == i);
    }
    CHECK_FALSE(queue.tryPop(out));
    CHECK(queue.emptyApprox());
}

TEST_CASE("SpscQueue wraps around its storage")
{
    SpscQueue<int, 8> queue;
    int pushed = 0;
    int popped = 0;
    // Uneven push and pop counts walk the indices across the end of the storage many times
    // and hit both the full and the empty state.
    for (int round = 0; round < 500; ++round) {
        const int pushes = 1 + round % 7;
        const int pops = 1 + (round * 3) % 8;
        for (int i = 0; i < pushes; ++i) {
            if (queue.tryPush(pushed)) {
                ++pushed;
            }
        }
        CHECK(queue.sizeApprox() <= 8);
        for (int i = 0; i < pops; ++i) {
            int value = -1;
            if (!queue.tryPop(value)) {
                break;
            }
            REQUIRE(value == popped);
            ++popped;
        }
    }
    CHECK(pushed > 1000);
    CHECK(pushed - popped == static_cast<int>(queue.sizeApprox()));
}

TEST_CASE("SpscQueue moves unique_ptr through and leaves it alone when full")
{
    SpscQueue<std::unique_ptr<int>, 2> queue;
    auto first = std::make_unique<int>(42);
    REQUIRE(queue.tryPush(std::move(first)));
    CHECK(first == nullptr);
    REQUIRE(queue.tryPush(std::make_unique<int>(43)));

    auto kept = std::make_unique<int>(7);
    CHECK_FALSE(queue.tryPush(std::move(kept)));
    REQUIRE(kept != nullptr);
    CHECK(*kept == 7);

    std::unique_ptr<int> out;
    REQUIRE(queue.tryPop(out));
    CHECK(*out == 42);
    out.reset();
    REQUIRE(queue.tryPop(out));
    CHECK(*out == 43);
}

// Not default-constructible, and counts live objects, so the test can see that the queue
// constructs and destroys elements exactly once.
struct Tracked {
    static inline int alive = 0;

    explicit Tracked(int v) : value(v) { ++alive; }
    Tracked(Tracked&& other) noexcept : value(other.value) { ++alive; }
    Tracked& operator=(Tracked&& other) noexcept
    {
        value = other.value;
        return *this;
    }
    ~Tracked() { --alive; }

    int value;
};

TEST_CASE("SpscQueue destroys popped and leftover elements")
{
    Tracked::alive = 0;
    {
        SpscQueue<Tracked, 4> queue;
        CHECK(Tracked::alive == 0); // no slot is constructed up front
        CHECK(queue.tryEmplace(1));
        CHECK(queue.tryEmplace(2));
        CHECK(queue.tryPush(Tracked(3)));
        CHECK(Tracked::alive == 3);

        Tracked out(0);
        REQUIRE(queue.tryPop(out));
        CHECK(out.value == 1);
        CHECK(Tracked::alive == 3); // two left in the queue, plus out
    }
    CHECK(Tracked::alive == 0);
}

template <std::size_t Capacity>
void runCountingStress(std::uint64_t count)
{
    auto queue = std::make_unique<SpscQueue<std::uint64_t, Capacity>>();
    std::thread producer([&queue, count] {
        for (std::uint64_t i = 0; i < count;) {
            if (queue->tryPush(i)) {
                ++i;
            } else {
                std::this_thread::yield();
            }
        }
    });

    // Keep popping until everything arrived even after a mismatch, so the producer can't
    // be left waiting on a full queue.
    std::uint64_t received = 0;
    std::uint64_t mismatches = 0;
    while (received < count) {
        std::uint64_t value = 0;
        if (queue->tryPop(value)) {
            mismatches += value != received;
            ++received;
        } else {
            std::this_thread::yield();
        }
    }
    producer.join();

    CHECK(mismatches == 0);
    std::uint64_t extra = 0;
    CHECK_FALSE(queue->tryPop(extra));
}

TEST_CASE("SpscQueue passes a counting sequence between two threads")
{
    SUBCASE("large queue") { runCountingStress<1024>(std::uint64_t{1} << 22); }
    SUBCASE("tiny queue, mostly full or empty") { runCountingStress<4>(std::uint64_t{1} << 18); }
}

} // namespace
} // namespace flipsid
