// SPDX-License-Identifier: GPL-2.0-or-later
//
// core/sidout: planSockets(), the first step (socket_plan.h): one cabled pair of sockets,
// mono and 2SID tunes. A chip takes the lowest unused socket of its model, then the other
// one with a mismatch; what doesn't fit is dropped.

#include <flipsid/sidout/socket_plan.h>

#include <doctest/doctest.h>

#include <array>
#include <span>

namespace flipsid {
namespace {

using sidout::noSocket;
using sidout::planSockets;
using sidout::SidModel;
using sidout::SocketChip;
using sidout::SocketChips;
using sidout::SocketPlan;

constexpr SocketChip none = SocketChip::NotUsed;
constexpr SocketChip old = SocketChip::Mos6581;
constexpr SocketChip neu = SocketChip::Mos8580;

SocketPlan plan(std::initializer_list<SidModel> chips, const SocketChips& sockets)
{
    return planSockets(std::span<const SidModel>(chips.begin(), chips.size()), sockets);
}

TEST_CASE("sidout: plan: one chip takes the lowest socket of its model")
{
    const SocketPlan a = plan({SidModel::Mos6581}, {old, old, none, none});
    CHECK(a.sockets == sidout::ChipSockets{0, noSocket, noSocket});
    CHECK(a.placed == 1);
    CHECK(a.dropped == 0);
    CHECK_FALSE(a.anyMismatch());
    CHECK(a.plays());

    const SocketPlan b = plan({SidModel::Mos8580}, {old, neu, none, none});
    CHECK(b.sockets[0] == 1);
    CHECK_FALSE(b.mismatch[0]);

    const SocketPlan c = plan({SidModel::Mos6581}, {none, old, none, none});
    CHECK(c.sockets[0] == 1);
}

TEST_CASE("sidout: plan: with none of its model a chip takes the lowest set socket, mismatched")
{
    // The user's unit as cabled now: 6581s in sockets 1 and 2, the other jack unplugged.
    const SocketPlan a = plan({SidModel::Mos8580}, {old, old, none, none});
    CHECK(a.sockets[0] == 0);
    CHECK(a.mismatch[0]);
    CHECK(a.anyMismatch());
    CHECK(a.placed == 1);

    const SocketPlan b = plan({SidModel::Mos6581}, {none, neu, none, none});
    CHECK(b.sockets[0] == 1);
    CHECK(b.mismatch[0]);
}

TEST_CASE("sidout: plan: an unknown model takes the lowest socket and is no mismatch")
{
    const SocketPlan a = plan({SidModel::Unknown}, {neu, old, none, none});
    CHECK(a.sockets[0] == 0);
    CHECK_FALSE(a.anyMismatch());
}

TEST_CASE("sidout: plan: two chips take both sockets of the pair, in creation order")
{
    const SocketPlan same = plan({SidModel::Mos6581, SidModel::Mos6581}, {old, old, none, none});
    CHECK(same.sockets == sidout::ChipSockets{0, 1, noSocket});
    CHECK(same.placed == 2);
    CHECK_FALSE(same.anyMismatch());

    // Each finds its own model, whatever the order of the sockets.
    const SocketPlan crossed = plan({SidModel::Mos8580, SidModel::Mos6581}, {old, neu, none, none});
    CHECK(crossed.sockets == sidout::ChipSockets{1, 0, noSocket});
    CHECK_FALSE(crossed.anyMismatch());

    // The other jack of the user's unit (6581, 8580): a 2SID 8580 tune's first chip gets
    // the socket of its model and the second is mismatched.
    const SocketPlan mixed = plan({SidModel::Mos8580, SidModel::Mos8580}, {none, none, old, neu});
    CHECK(mixed.sockets == sidout::ChipSockets{3, 2, noSocket});
    CHECK_FALSE(mixed.mismatch[0]);
    CHECK(mixed.mismatch[1]);

    // The first chip is served first, even when that costs the second its match.
    const SocketPlan first = plan({SidModel::Mos8580, SidModel::Mos6581}, {old, old, none, none});
    CHECK(first.sockets == sidout::ChipSockets{0, 1, noSocket});
    CHECK(first.mismatch[0]);
    CHECK_FALSE(first.mismatch[1]);
}

TEST_CASE("sidout: plan: more chips than sockets: the rest is dropped")
{
    const SocketPlan three =
        plan({SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581}, {old, old, none, none});
    CHECK(three.sockets == sidout::ChipSockets{0, 1, noSocket});
    CHECK(three.placed == 2);
    CHECK(three.dropped == 1);

    const SocketPlan one = plan({SidModel::Mos6581, SidModel::Mos8580}, {none, old, none, none});
    CHECK(one.sockets == sidout::ChipSockets{1, noSocket, noSocket});
    CHECK(one.placed == 1);
    CHECK(one.dropped == 1);
}

TEST_CASE("sidout: plan: the first step stays on one pair")
{
    // All four set, as the unit will be with both jacks cabled: the general plan (#313)
    // uses them; this step plays on sockets 1 and 2.
    const SocketChips unit = {old, old, old, neu};
    CHECK(sidout::plannedPair(unit) == 0);
    const SocketPlan mono = plan({SidModel::Mos8580}, unit);
    CHECK(mono.sockets[0] == 0);
    CHECK(mono.mismatch[0]);
    const SocketPlan three =
        plan({SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581}, unit);
    CHECK(three.placed == 2);
    CHECK(three.dropped == 1);

    // Only the second jack cabled.
    const SocketChips second = {none, none, old, neu};
    CHECK(sidout::plannedPair(second) == 1);
    CHECK(plan({SidModel::Mos6581}, second).sockets[0] == 2);
    CHECK(plan({SidModel::Mos8580}, second).sockets[0] == 3);
}

TEST_CASE("sidout: plan: no socket set, or no chip")
{
    const SocketChips empty = {none, none, none, none};
    CHECK(sidout::plannedPair(empty) == -1);
    const SocketPlan nothing = plan({SidModel::Mos6581, SidModel::Mos6581}, empty);
    CHECK_FALSE(nothing.plays());
    CHECK(nothing.dropped == 2);
    CHECK(nothing.sockets == sidout::ChipSockets{noSocket, noSocket, noSocket});

    const SocketPlan noChips = plan({}, {old, old, none, none});
    CHECK_FALSE(noChips.plays());
    CHECK(noChips.dropped == 0);

    // More chips than a tune has are ignored.
    const std::array<SidModel, 4> many = {SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581,
                                          SidModel::Mos6581};
    const SocketPlan capped = planSockets(many, {old, old, none, none});
    CHECK(capped.placed == 2);
    CHECK(capped.dropped == 1);
}

} // namespace
} // namespace flipsid
