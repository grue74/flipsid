// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// From a tune's register writes to device ops (DESIGN §7.3, "Modules and data flow"): the
// step between whatever collects the writes (the write tee's sink) and a driver's
// submit(). Each write goes through the clock adapter to the socket its chip is mapped to,
// and a delay at the end carries the device's timeline on to where the emulation stopped,
// so that it never idles through a silence in the music.
//
// Pure, and nothing here allocates.
//
//     const ChipSockets sockets = {0, noSocket, noSocket};      // chip 1 on socket 1
//     std::array<DeviceOp, 64> ops;
//     Conversion done = writesToOps(adapter, sockets, writes, endCycle, ops);
//     device.submit(std::span(ops).first(done.ops));
//     // done.writes < writes.size(): `ops` was full; call again with the rest.

#pragma once

#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace flipsid::sidout {

// One register write of a tune, as the write tee's sink gets it.
struct TuneWrite {
    std::int64_t cycle = 0;  // the emulated CPU cycle
    std::uint8_t chip = 0;   // 0 for the tune's first SID, 1 and 2 for the others
    std::uint8_t reg = 0;    // $00-$18
    std::uint8_t value = 0;
    bool operator==(const TuneWrite&) const = default;
};

// A chip that plays nowhere: its writes are dropped.
inline constexpr std::uint8_t noSocket = 0xFF;
// The socket (0-3) of each of the tune's chips.
using ChipSockets = std::array<std::uint8_t, maxChips>;

struct Conversion {
    std::size_t writes = 0;   // taken from the front of the span, the dropped ones included
    std::size_t ops = 0;      // put into `out`
    std::size_t dropped = 0;  // writes of a chip without a socket, or out of range
    bool filled = false;      // the last op is the delay up to endCycle
    bool operator==(const Conversion&) const = default;
};

// Converts `writes`, which are in the order the emulation made them (so by cycle, across
// chips), into ops in that same order, then adds the delay that brings the timeline to
// `endCycle`: the cycle the emulation has reached, which no later write can be before.
// Give a cycle that is too late and the next write comes out late by the difference
// (ClockAdapter::cyclesBehind() counts those); one that is too early only costs lead.
//
// Stops early when `out` has no room for a write's ops (maxOpsPerWrite) plus the filler:
// then `writes` says how far it got, nothing was filled, and the caller goes on from there.
Conversion writesToOps(ClockAdapter& adapter, const ChipSockets& sockets,
                       std::span<const TuneWrite> writes, std::int64_t endCycle,
                       std::span<DeviceOp> out) noexcept;

} // namespace flipsid::sidout
