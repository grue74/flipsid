// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Which socket each of a tune's SIDs plays on (DESIGN §7.3, "Sockets, chips and
// profiles"). Nothing detects the chips in a unit: the user says what each socket holds.
//
// The default plan (#310; the user's decision of 2026-10-11, DESIGN "Planned for #329"):
// the first installed SIDs whose model matches the tune's, on any of the four sockets,
// else chips of the other model, which the caller warns about. "Play on" (#333) is the
// user's own choice for the tune's first SID and goes before that; the user's defaults
// (#334) say which sockets a 6581 or 8580 tune of one, two or three SIDs plays on while
// "Play on" is automatic. Still to come: the left/right preference of a pair (#313) and
// named SIDs as override targets (#329).
//
//     const SocketChips sockets = {SocketChip::Mos6581, SocketChip::Mos6581,
//                                  SocketChip::NotUsed, SocketChip::NotUsed};
//     const SocketPlan plan = planSockets(models, sockets);     // the automatic plan
//     const SocketPlan fixed = planSockets(models, sockets, 2); // SID 1 on socket 2
//     SocketDefaults defaults;
//     defaults.of(SidModel::Mos6581, 2) = {1, 0, noSocket};     // 2SID 6581: sockets 2, 1
//     const SocketPlan chosen = planSockets(models, sockets, 0, defaults);
//     // plan.sockets[chip] is 0-3, or noSocket for a chip that doesn't play
//
// Pure; nothing here allocates.

#pragma once

#include <flipsid/sidout/sid_stream.h>
#include <flipsid/sidout/write_ops.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace flipsid::sidout {

// What the user set a socket to.
enum class SocketChip : std::uint8_t {
    NotUsed,  // empty, or not cabled: never written
    Mos6581,
    Mos8580
};
using SocketChips = std::array<SocketChip, maxSockets>;

// The user's defaults (#334): the sockets a tune plays on while "Play on" is automatic, by
// the tune's kind. A kind is one model for all of the tune's SIDs, and their number.
struct SocketDefaults {
    static constexpr ChipSockets unset{noSocket, noSocket, noSocket};
    // [0 the 6581, 1 the 8580][SIDs - 1]: the socket (0-3) of each of the tune's SIDs, in
    // their order. A kind with fewer sockets than SIDs has no default.
    std::array<std::array<ChipSockets, maxChips>, 2> sockets{
        {{unset, unset, unset}, {unset, unset, unset}}};
    bool operator==(const SocketDefaults&) const = default;

    // `model` is Mos6581 or Mos8580, `chips` 1 to maxChips.
    ChipSockets& of(SidModel model, std::size_t chips) noexcept
    {
        return sockets[model == SidModel::Mos8580 ? 1 : 0][chips - 1];
    }
    const ChipSockets& of(SidModel model, std::size_t chips) const noexcept
    {
        return sockets[model == SidModel::Mos8580 ? 1 : 0][chips - 1];
    }
};

struct SocketPlan {
    // The socket of each of the tune's chips; noSocket for one that doesn't play.
    ChipSockets sockets{noSocket, noSocket, noSocket};
    // The chip plays on a socket of the other model.
    std::array<bool, maxChips> mismatch{};
    std::uint8_t placed = 0;   // chips that play
    std::uint8_t dropped = 0;  // chips that found no socket
    // The unit can't sound this many SIDs at once (a HardSID UPlay or Uno and a 2SID
    // tune, #304): nothing plays, and the app skips the tune (user decision 2026-10-26).
    bool tooMany = false;
    // The tune plays on another unit (#315, part 2): that entry's id; nothing plays here.
    std::string elsewhere;
    // The first chip is on the "Play on" socket: the user's choice, whatever the models
    // say, so it is no mismatch.
    bool playOn = false;
    // "Play on" names a socket with no chip: the automatic plan stands, and the caller
    // says so.
    bool playOnIgnored = false;
    // The chip is on a socket of the user's default for this kind of tune: a choice too,
    // so no mismatch either.
    std::array<bool, maxChips> byDefault{};
    // The chip is on the SID chosen for this tune (#315, Scheduler's TuneChoice): a
    // choice, so no mismatch.
    std::array<bool, maxChips> chosen{};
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
//
// `defaults` go before the automatic plan: a tune whose SIDs are all 6581s or all 8580s,
// and whose kind has a default that names a different set socket for each of them, plays
// on those, in order, with `byDefault` set and no mismatch. Any other default (too few
// sockets, one that isn't set, one twice) is none. With `playOn` the first chip is on that
// socket and the further chips take the default's other sockets in order: the default
// without the "Play on" socket, or without its first socket when that one isn't in it.
SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets,
                       std::uint8_t playOn = 0, const SocketDefaults& defaults = {}) noexcept;

} // namespace flipsid::sidout
