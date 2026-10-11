// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which socket each of a tune's SIDs plays on (DESIGN §7.3, "Sockets, chips and
// profiles"). Nothing detects the chips in a unit: the user says what each socket holds.
//
// The default plan (#310; the user's decision of 2026-10-11, DESIGN "Planned for #329"):
// the first installed SIDs whose model matches the tune's, on any of the four sockets,
// else chips of the other model, which the caller warns about. "Play on" (#333) is the
// user's own choice for the tune's first SID and goes before that. Still to come: the
// left/right preference of a pair (#313), a unit's own preferences and named SIDs as
// override targets (#329).
//
//     const SocketChips sockets = {SocketChip::Mos6581, SocketChip::Mos6581,
//                                  SocketChip::NotUsed, SocketChip::NotUsed};
//     const SocketPlan plan = planSockets(models, sockets);     // the automatic plan
//     const SocketPlan fixed = planSockets(models, sockets, 2); // SID 1 on socket 2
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

struct SocketPlan {
    // The socket of each of the tune's chips; noSocket for one that doesn't play.
    ChipSockets sockets{noSocket, noSocket, noSocket};
    // The chip plays on a socket of the other model.
    std::array<bool, maxChips> mismatch{};
    std::uint8_t placed = 0;   // chips that play
    std::uint8_t dropped = 0;  // chips that found no socket
    // The first chip is on the "Play on" socket: the user's choice, whatever the models
    // say, so it is no mismatch.
    bool playOn = false;
    // "Play on" names a socket with no chip: the automatic plan stands, and the caller
    // says so.
    bool playOnIgnored = false;
    bool operator==(const SocketPlan&) const = default;

    bool plays() const noexcept { return placed != 0; }
    bool anyMismatch() const noexcept { return mismatch[0] || mismatch[1] || mismatch[2]; }
};

// For a tune whose SIDs are all one model: the lowest sockets of that model when there
// are enough of them; else the lowest sockets of the other model when there are enough of
// those, every chip with `mismatch` set. Otherwise (models that differ, or too few of
// either) each chip, in creation order, takes the lowest unused socket of its model, then
// any other unused socket, with `mismatch` set. A chip of an unknown model takes the
// lowest unused socket and is no mismatch. Chips beyond the set sockets are dropped: the
// tune plays without them.
//
// `playOn` (0: automatic; 1-4: that socket) puts the first chip on a socket of the user's
// choosing, of either model and with no mismatch; the further chips get the plan above on
// the sockets that are left. A socket that isn't set is no choice: the plan is the
// automatic one, with `playOnIgnored`.
SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets,
                       std::uint8_t playOn = 0) noexcept;

} // namespace flipsid::sidout
