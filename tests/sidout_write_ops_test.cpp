// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout: from a tune's writes to device ops (write_ops.h). The order across chips,
// the sockets, the chips that have none, and the filler at a chunk's end, which must never
// carry the timeline past a write that is still to come.

#include <flipsid/sidout/write_ops.h>

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace flipsid {
namespace {

using sidout::C64Clock;
using sidout::ChipSockets;
using sidout::ClockAdapter;
using sidout::Conversion;
using sidout::DeviceOp;
using sidout::PitchMode;
using sidout::TuneWrite;
using sidout::noSocket;

constexpr std::uint8_t regControl = 0x04;

// PAL cycles to device cycles at 1 MHz, rounded down: what the adapter must arrive at.
constexpr std::uint64_t deviceCycle(std::int64_t cycle)
{
    return static_cast<std::uint64_t>(cycle) * 720'000 / 709'379;
}

struct Converted {
    Conversion done;
    std::vector<DeviceOp> ops;
};

Converted convert(ClockAdapter& adapter, const ChipSockets& sockets,
                  const std::vector<TuneWrite>& writes, std::int64_t endCycle,
                  std::size_t room = 64)
{
    std::vector<DeviceOp> out(room);
    Converted result;
    result.done = sidout::writesToOps(adapter, sockets, writes, endCycle, out);
    REQUIRE(result.done.ops <= room);
    result.ops.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(result.done.ops));
    return result;
}

TEST_CASE("writes of several chips keep their order and go to their sockets")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Raw));
    const ChipSockets sockets = {0, 3, 1};
    const std::vector<TuneWrite> writes = {
        {100, 0, 0x18, 0x0F}, {106, 1, 0x18, 0x0F}, {112, 2, 0x18, 0x0F},
        {2000, 1, regControl, 0x11}, {2000, 0, regControl, 0x21}, {2020, 2, 0x00, 0x45},
    };
    const Converted got = convert(adapter, sockets, writes, 5000);

    CHECK(got.done.writes == writes.size());
    CHECK(got.done.dropped == 0);
    CHECK(got.done.filled);
    REQUIRE(got.ops.size() == writes.size() + 1);
    const std::array<std::uint8_t, 6> expectedSockets = {0, 3, 1, 3, 0, 1};
    std::uint64_t at = 0;
    for (std::size_t i = 0; i < writes.size(); ++i) {
        CAPTURE(i);
        CHECK(got.ops[i].write);
        CHECK(got.ops[i].socket == expectedSockets[i]);
        CHECK(got.ops[i].reg == writes[i].reg);
        CHECK(got.ops[i].value == writes[i].value);
        at += got.ops[i].delay;
        if (i != 4) {
            CHECK(at == deviceCycle(writes[i].cycle));
        }
    }
    // Two chips written in the same cycle: all sockets share one timeline, so the second
    // waits out the gap, and the write after it gives those cycles back.
    CHECK(got.ops[4].delay == sidout::minWriteGap);
    CHECK(got.ops[5].delay == deviceCycle(2020) - deviceCycle(2000) - sidout::minWriteGap);
    // The filler, to the end of the chunk.
    CHECK_FALSE(got.ops.back().write);
    CHECK(at + got.ops.back().delay == deviceCycle(5000));
    CHECK(sidout::totalDelay(got.ops) == deviceCycle(5000));
}

TEST_CASE("a chip without a socket is dropped and the others keep their times")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Corrected));
    const ChipSockets sockets = {2, noSocket, noSocket};
    const std::vector<TuneWrite> writes = {
        {1000, 0, regControl, 0x11},
        {1500, 1, regControl, 0x21},
        {1500, 1, 0x01, 0x1D},
        {2000, 0, regControl, 0x10},
        {2500, 2, 0x18, 0x0F},
        {2600, 0, 0x19, 0x00},  // not a write register
        {2700, 7, regControl, 0x01},  // no such chip
    };
    const Converted got = convert(adapter, sockets, writes, 3000);

    CHECK(got.done.writes == writes.size());
    CHECK(got.done.dropped == 5);
    REQUIRE(got.ops.size() == 3);
    CHECK(got.ops[0] == sidout::writeOp(static_cast<std::uint32_t>(deviceCycle(1000)), 2, regControl, 0x11));
    CHECK(got.ops[1] == sidout::writeOp(
              static_cast<std::uint32_t>(deviceCycle(2000) - deviceCycle(1000)), 2, regControl, 0x10));
    CHECK(got.ops[2] == sidout::delayOp(static_cast<std::uint32_t>(deviceCycle(3000) - deviceCycle(2000))));
    CHECK(adapter.cyclesBehind() == 0);
}

TEST_CASE("with no chip mapped only the filler is left")
{
    ClockAdapter adapter;
    const ChipSockets sockets = {noSocket, noSocket, noSocket};
    const Converted got = convert(adapter, sockets, {{10, 0, regControl, 1}}, 4000);
    CHECK(got.done.dropped == 1);
    REQUIRE(got.ops.size() == 1);
    CHECK(got.ops[0] == sidout::delayOp(static_cast<std::uint32_t>(deviceCycle(4000))));
}

TEST_CASE("the filler never carries the timeline past the next chunk's writes")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Raw));
    const ChipSockets sockets = {0, noSocket, noSocket};

    // Chunks of about 5,000 cycles: some silent, some with a write in their first cycle,
    // right after the chunk before ended.
    std::uint64_t at = 0;
    std::int64_t end = 0;
    std::uint32_t random = 99;
    for (int chunk = 0; chunk < 400; ++chunk) {
        random = random * 1664525u + 1013904223u;
        const std::int64_t start = end;
        end = start + 4000 + (random >> 10) % 2000;
        std::vector<TuneWrite> writes;
        if (chunk % 3 != 0) {
            writes.push_back({start, 0, regControl, 0x11});
            writes.push_back({start + 1 + (random >> 20) % 3000, 0, regControl, 0x10});
            writes.push_back({end - 1, 0, 0x18, 0x0F});
        }
        const Converted got = convert(adapter, sockets, writes, end);
        REQUIRE(got.done.filled);
        std::size_t next = 0;
        for (const DeviceOp& op : got.ops) {
            at += op.delay;
            if (op.write) {
                // Never before its own time, and late only by the write gap's padding.
                const std::uint64_t due = deviceCycle(writes[next++].cycle);
                CHECK(at >= due);
                CHECK(at <= due + 2 * sidout::minWriteGap);
            }
        }
        CHECK(next == writes.size());
        // After the filler the timeline is at the chunk's end, short by less than the gap
        // or ahead by what a late write still owes.
        CHECK(at + sidout::minWriteGap > deviceCycle(end));
        CHECK(at <= deviceCycle(end) + sidout::minWriteGap);
    }
    CHECK(adapter.cyclesBehind() == 0);
}

TEST_CASE("an end cycle given too late shows as writes behind")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Raw));
    const ChipSockets sockets = {0, noSocket, noSocket};
    Converted got = convert(adapter, sockets, {}, 5000);
    REQUIRE(got.ops.size() == 1);
    // The emulation was only at 4,900.
    got = convert(adapter, sockets, {{4900, 0, regControl, 1}}, 10'000);
    CHECK(adapter.cyclesBehind() == 1);
    CHECK(adapter.worstBehind() == 100);
    REQUIRE(got.ops.size() == 2);
    CHECK(got.ops[0].delay == 0);
    CHECK(sidout::totalDelay(got.ops) == deviceCycle(10'000) - deviceCycle(5000));
}

TEST_CASE("a pitch-corrected write may take two ops")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Corrected));
    const ChipSockets sockets = {1, noSocket, noSocket};
    const Converted got =
        convert(adapter, sockets, {{100, 0, 0x00, 0x45}, {106, 0, 0x01, 0x1D}}, 200);
    REQUIRE(got.ops.size() == 4);
    CHECK(got.ops[0] == sidout::writeOp(101, 1, 0x00, 68));
    CHECK(got.ops[1] == sidout::writeOp(6, 1, 0x01, 0x1C));
    CHECK(got.ops[2] == sidout::writeOp(sidout::minWriteGap, 1, 0x00, 0xD6));
    CHECK_FALSE(got.ops[3].write);
    CHECK(sidout::totalDelay(got.ops) == deviceCycle(200));
}

TEST_CASE("a full output stops the conversion where the caller can go on")
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Raw));
    const ChipSockets sockets = {0, noSocket, noSocket};
    std::vector<TuneWrite> writes;
    for (int i = 0; i < 10; ++i) {
        writes.push_back({100 * (i + 1), 0, regControl, static_cast<std::uint8_t>(i)});
    }

    std::vector<DeviceOp> all;
    std::size_t taken = 0;
    int calls = 0;
    for (;;) {
        std::array<DeviceOp, 5> out;
        const Conversion done = sidout::writesToOps(
            adapter, sockets, std::span<const TuneWrite>(writes).subspan(taken), 2000, out);
        ++calls;
        taken += done.writes;
        all.insert(all.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(done.ops));
        if (done.filled) {
            break;
        }
        // Room for a two-op write and the filler is kept free: three writes a call.
        CHECK(done.writes == 3);
        REQUIRE(calls < 10);
    }
    CHECK(taken == writes.size());
    REQUIRE(all.size() == 11);
    for (int i = 0; i < 10; ++i) {
        CHECK(all[static_cast<std::size_t>(i)].value == i);
    }
    CHECK(sidout::totalDelay(all) == deviceCycle(2000));

    // No room at all: nothing happens.
    const Conversion none = sidout::writesToOps(adapter, sockets, writes, 3000, {});
    CHECK(none == Conversion{});
}

} // namespace
} // namespace flipsid
