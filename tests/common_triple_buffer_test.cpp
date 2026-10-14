// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// TripleBuffer: the reader always gets the newest complete snapshot, never a torn one.

#include <flipsid/common/triple_buffer.h>

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <thread>

namespace flipsid {
namespace {

TEST_CASE("TripleBuffer starts with the initial value and nothing new")
{
    TripleBuffer<int> buffer(5);
    CHECK(buffer.read() == 5);
    CHECK_FALSE(buffer.update());
    CHECK(buffer.read() == 5);

    TripleBuffer<std::string> strings;
    CHECK(strings.read().empty());
}

TEST_CASE("TripleBuffer hands over the latest publish")
{
    TripleBuffer<int> buffer;
    buffer.publish(1);
    REQUIRE(buffer.update());
    CHECK(buffer.read() == 1);
    CHECK_FALSE(buffer.update());
    CHECK(buffer.read() == 1);

    buffer.publish(2);
    buffer.publish(3);
    buffer.writeBuffer() = 4;
    buffer.publish();
    REQUIRE(buffer.update());
    CHECK(buffer.read() == 4); // 2 and 3 were superseded
    CHECK_FALSE(buffer.update());

    // Many rounds, so each slot takes every role.
    for (int i = 10; i < 40; ++i) {
        buffer.publish(i);
        if (i % 3 == 0) {
            REQUIRE(buffer.update());
            CHECK(buffer.read() == i);
        }
    }
}

// Big enough that a torn copy would be likely to show if the handover were broken.
struct Snapshot {
    std::uint64_t sequence = 0;
    std::array<std::uint64_t, 31> derived{};
};

bool consistent(const Snapshot& s)
{
    for (std::size_t i = 0; i < s.derived.size(); ++i) {
        if (s.derived[i] != s.sequence * (i + 1)) {
            return false;
        }
    }
    return true;
}

TEST_CASE("TripleBuffer never tears a snapshot between two threads")
{
    constexpr std::uint64_t last = 1'000'000;
    TripleBuffer<Snapshot> buffer;

    std::thread writer([&buffer] {
        for (std::uint64_t sequence = 1; sequence <= last; ++sequence) {
            Snapshot& s = buffer.writeBuffer();
            s.sequence = sequence;
            for (std::size_t i = 0; i < s.derived.size(); ++i) {
                s.derived[i] = sequence * (i + 1);
            }
            buffer.publish();
        }
    });

    std::uint64_t seen = 0;
    std::uint64_t updates = 0;
    std::uint64_t torn = 0;
    std::uint64_t backwards = 0;
    while (seen != last) {
        if (!buffer.update()) {
            std::this_thread::yield();
            continue;
        }
        ++updates;
        const Snapshot& s = buffer.read();
        torn += !consistent(s);
        backwards += s.sequence <= seen;
        seen = s.sequence;
    }
    writer.join();

    CHECK(torn == 0);
    CHECK(backwards == 0);
    CHECK(updates >= 1);
    CHECK(updates <= last);
}

} // namespace
} // namespace flipsid
