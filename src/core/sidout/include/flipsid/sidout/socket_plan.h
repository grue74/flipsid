// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which socket each of a tune's SIDs plays on (DESIGN §7.3, "Sockets, chips and
// profiles"). Nothing detects the chips in a unit: the user says what each socket holds.
//
// The first step (the user, 2026-10-10: two SIDs at a time first): the plan for one
// cabled pair of sockets, which covers mono and 2SID tunes. The general plan (#313) adds
// all four sockets, the left/right preference of a pair, 3SID tunes and "Play on".
//
//     const SocketChips sockets = {SocketChip::Mos6581, SocketChip::Mos6581,
//                                  SocketChip::NotUsed, SocketChip::NotUsed};
//     const SocketPlan plan = planSockets(format.models, format.chips, sockets);
//     // plan.sockets[chip] is 0-3, or noSocket for a chip that doesn't play
//
// Pure; nothing here allocates.

#pragma once

#include <flipsid/sidout/sid_stream.h>
#include <flipsid/sidout/write_ops.h>

#include <array>
#include <cstdint>
#include <span>

namespace flipsid::sidout {

// What the user set a socket to.
enum class SocketChip : std::uint8_t {
    NotUsed,  // empty, or not cabled: never written
    Mos6581,
    Mos8580
};
using SocketChips = std::array<SocketChip, maxSockets>;

inline constexpr unsigned socketsPerPair = 2;

struct SocketPlan {
    // The socket of each of the tune's chips; noSocket for one that doesn't play.
    ChipSockets sockets{noSocket, noSocket, noSocket};
    // The chip plays on a socket of the other model.
    std::array<bool, maxChips> mismatch{};
    std::uint8_t placed = 0;   // chips that play
    std::uint8_t dropped = 0;  // chips that found no socket
    bool operator==(const SocketPlan&) const = default;

    bool plays() const noexcept { return placed != 0; }
    bool anyMismatch() const noexcept { return mismatch[0] || mismatch[1] || mismatch[2]; }
};

// The pair the first step plays on: the first of 1+2 and 3+4 (as 0 and 1) that has a
// socket set, or -1 when none has.
int plannedPair(const SocketChips& sockets) noexcept;

// Each chip, in creation order, takes the lowest unused socket of its model in that
// pair, then the other unused socket, with `mismatch` set. A chip of an unknown model
// takes the lowest unused socket and is no mismatch. Chips beyond the pair's sockets are
// dropped: the tune plays without them.
SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets) noexcept;

} // namespace flipsid::sidout
