// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout: planSockets() (socket_plan.h), the default plan: the first installed SIDs
// of the tune's model on any socket, else chips of the other model; for models that
// differ each chip takes the lowest unused socket of its own, then any other, mismatched.
// What doesn't fit is dropped.

#include <flipsid/sidout/socket_plan.h>

#include <doctest/doctest.h>

#include <array>
#include <span>
#include <string>
#include <vector>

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

TEST_CASE("sidout: plan: two chips on one cabled pair, in creation order")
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

TEST_CASE("sidout: plan: the first installed SIDs of the tune's model, on any socket")
{
    // The user's unit with every socket set: 6581, 6581, 6581, 8580.
    const SocketChips unit = {old, old, old, neu};
    const SocketPlan mono = plan({SidModel::Mos8580}, unit);
    CHECK(mono.sockets[0] == 3);
    CHECK_FALSE(mono.anyMismatch());
    const SocketPlan two = plan({SidModel::Mos6581, SidModel::Mos6581}, unit);
    CHECK(two.sockets == sidout::ChipSockets{0, 1, noSocket});
    CHECK_FALSE(two.anyMismatch());
    const SocketPlan three =
        plan({SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581}, unit);
    CHECK(three.sockets == sidout::ChipSockets{0, 1, 2});
    CHECK(three.placed == 3);
    CHECK(three.dropped == 0);
    CHECK_FALSE(three.anyMismatch());

    // Not the lowest sockets when those hold the other model.
    const SocketPlan later = plan({SidModel::Mos8580, SidModel::Mos8580}, {old, neu, old, neu});
    CHECK(later.sockets == sidout::ChipSockets{1, 3, noSocket});
    CHECK_FALSE(later.anyMismatch());

    // Only the second jack cabled.
    const SocketChips second = {none, none, old, neu};
    CHECK(plan({SidModel::Mos6581}, second).sockets[0] == 2);
    CHECK(plan({SidModel::Mos8580}, second).sockets[0] == 3);
}

TEST_CASE("sidout: plan: too few of the tune's model: as many on it as there are")
{
    // Two 8580s wanted and one installed: SID 1 gets it, SID 2 a 6581.
    const SocketChips unit = {old, old, old, neu};
    const SocketPlan two = plan({SidModel::Mos8580, SidModel::Mos8580}, unit);
    CHECK(two.sockets == sidout::ChipSockets{3, 0, noSocket});
    CHECK_FALSE(two.mismatch[0]);
    CHECK(two.mismatch[1]);
    CHECK(two.placed == 2);
    CHECK(two.dropped == 0);

    const SocketPlan low = plan({SidModel::Mos8580, SidModel::Mos8580}, {neu, old, old, none});
    CHECK(low.sockets == sidout::ChipSockets{0, 1, noSocket});
    CHECK_FALSE(low.mismatch[0]);
    CHECK(low.mismatch[1]);

    // Too few of either: each chip takes what there is, its own model first.
    const SocketPlan either =
        plan({SidModel::Mos6581, SidModel::Mos6581, SidModel::Mos6581}, {old, neu, neu, old});
    CHECK(either.sockets == sidout::ChipSockets{0, 3, 1});
    CHECK_FALSE(either.mismatch[0]);
    CHECK_FALSE(either.mismatch[1]);
    CHECK(either.mismatch[2]);
}

TEST_CASE("sidout: plan: models that differ: each chip its own model, on any socket")
{
    const SocketChips unit = {old, old, old, neu};
    const SocketPlan mixed = plan({SidModel::Mos6581, SidModel::Mos8580}, unit);
    CHECK(mixed.sockets == sidout::ChipSockets{0, 3, noSocket});
    CHECK_FALSE(mixed.anyMismatch());

    const SocketPlan three =
        plan({SidModel::Mos8580, SidModel::Mos8580, SidModel::Mos6581}, unit);
    CHECK(three.sockets == sidout::ChipSockets{3, 0, 1});
    CHECK_FALSE(three.mismatch[0]);
    CHECK(three.mismatch[1]);
    CHECK_FALSE(three.mismatch[2]);
}

TEST_CASE("sidout: plan: no socket set, or no chip")
{
    const SocketChips empty = {none, none, none, none};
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

TEST_CASE("sidout: plan: Play on puts the first SID on the user's socket, whatever its model (#333)")
{
    constexpr SidModel m65 = SidModel::Mos6581;
    constexpr SidModel m85 = SidModel::Mos8580;
    constexpr std::uint8_t x = noSocket;
    struct Row {
        std::vector<SidModel> tune;
        SocketChips sockets;
        std::uint8_t playOn;                  // 0 automatic, 1-4
        sidout::ChipSockets expected;         // each SID's socket, from 0
        std::array<bool, 3> mismatch;
        bool fixed;                           // SocketPlan::playOn
        bool ignored;                         // SocketPlan::playOnIgnored
        std::uint8_t dropped;
    };
    const SocketChips users = {old, old, old, neu};  // the user's unit
    const SocketChips pair = {old, old, none, none};
    const std::vector<Row> rows = {
        // Automatic: the plan as it was.
        {{m65}, users, 0, {0, x, x}, {false, false, false}, false, false, 0},
        {{m85}, users, 0, {3, x, x}, {false, false, false}, false, false, 0},
        // One SID on each socket in turn, of its model or not: never a mismatch.
        {{m65}, users, 1, {0, x, x}, {false, false, false}, true, false, 0},
        {{m65}, users, 2, {1, x, x}, {false, false, false}, true, false, 0},
        {{m65}, users, 3, {2, x, x}, {false, false, false}, true, false, 0},
        {{m65}, users, 4, {3, x, x}, {false, false, false}, true, false, 0},
        {{m85}, users, 1, {0, x, x}, {false, false, false}, true, false, 0},
        {{m85}, users, 4, {3, x, x}, {false, false, false}, true, false, 0},
        {{SidModel::Unknown}, users, 2, {1, x, x}, {false, false, false}, true, false, 0},
        // A socket with no chip is no choice: the automatic plan, and the note.
        {{m65}, pair, 3, {0, x, x}, {false, false, false}, false, true, 0},
        {{m85}, pair, 4, {0, x, x}, {true, false, false}, false, true, 0},
        {{m65, m65}, pair, 4, {0, 1, x}, {false, false, false}, false, true, 0},
        // Out of range is automatic, with nothing to note.
        {{m65}, users, 5, {0, x, x}, {false, false, false}, false, false, 0},
        {{m65}, users, 255, {0, x, x}, {false, false, false}, false, false, 0},
        // 2SID: the second SID gets the normal plan on the sockets that are left.
        {{m65, m65}, users, 2, {1, 0, x}, {false, false, false}, true, false, 0},
        {{m65, m65}, users, 4, {3, 0, x}, {false, false, false}, true, false, 0},
        {{m85, m85}, users, 4, {3, 0, x}, {false, true, false}, true, false, 0},
        {{m85, m85}, users, 1, {0, 3, x}, {false, false, false}, true, false, 0},
        {{m65, m85}, users, 4, {3, 0, x}, {false, true, false}, true, false, 0},
        {{m65, m65}, pair, 2, {1, 0, x}, {false, false, false}, true, false, 0},
        // 3SID: the two others are one model when the sockets allow.
        {{m65, m65, m65}, users, 4, {3, 0, 1}, {false, false, false}, true, false, 0},
        {{m65, m65, m65}, users, 1, {0, 1, 2}, {false, false, false}, true, false, 0},
        {{m85, m85, m85}, users, 4, {3, 0, 1}, {false, true, true}, true, false, 0},
        // More SIDs than sockets: the first has its socket, the last is dropped.
        {{m65, m65, m65}, pair, 2, {1, 0, x}, {false, false, false}, true, false, 1},
        {{m65, m65}, {none, old, none, none}, 2, {1, x, x}, {false, false, false}, true, false, 1},
    };
    for (const Row& row : rows) {
        CAPTURE(row.tune.size());
        CAPTURE(static_cast<int>(row.tune[0]));
        CAPTURE(static_cast<int>(row.playOn));
        CAPTURE(static_cast<int>(row.sockets[2]));
        const SocketPlan made = planSockets(row.tune, row.sockets, row.playOn);
        CHECK(made.sockets == row.expected);
        CHECK(made.mismatch == row.mismatch);
        CHECK(made.playOn == row.fixed);
        CHECK(made.playOnIgnored == row.ignored);
        CHECK(made.dropped == row.dropped);
        CHECK(made.placed == row.tune.size() - row.dropped);
        if (row.playOn == 0) {
            CHECK(made == planSockets(row.tune, row.sockets));
        }
    }
}

TEST_CASE("sidout: plan: the user's defaults go before the automatic plan (#334)")
{
    constexpr SidModel m65 = SidModel::Mos6581;
    constexpr SidModel m85 = SidModel::Mos8580;
    constexpr SidModel any = SidModel::Unknown;
    constexpr std::uint8_t x = noSocket;
    using sidout::ChipSockets;
    using sidout::SocketDefaults;
    const SocketChips users = {old, old, old, neu};  // the user's unit
    const SocketChips pair = {old, old, none, none};

    // One default at a time, for the tune's own kind unless a row says otherwise.
    struct Row {
        std::string what;
        std::vector<SidModel> tune;
        SocketChips sockets;
        SidModel kind;                        // whose default is set
        std::size_t count;
        ChipSockets chosen;
        std::uint8_t playOn;                  // 0 automatic, 1-4
        ChipSockets expected;
        std::array<bool, 3> byDefault;
        std::array<bool, 3> mismatch;
        bool fixed = false;                   // SocketPlan::playOn
        bool ignored = false;                 // SocketPlan::playOnIgnored
        std::uint8_t dropped = 0;
    };
    const std::array<bool, 3> no = {false, false, false};
    const std::vector<Row> rows = {
        // Mono tunes: another socket of the model, and the other model on purpose.
        {"6581 on socket 3", {m65}, users, m65, 1, {2, x, x}, 0, {2, x, x}, {true, false, false}, no},
        {"6581 on the 8580", {m65}, users, m65, 1, {3, x, x}, 0, {3, x, x}, {true, false, false}, no},
        {"8580 on a 6581", {m85}, users, m85, 1, {1, x, x}, 0, {1, x, x}, {true, false, false}, no},
        // The other model's default doesn't touch this tune.
        {"8580's default, a 6581 tune", {m65}, users, m85, 1, {1, x, x}, 0, {0, x, x}, no, no},
        {"6581's default, an 8580 tune", {m85}, users, m65, 1, {2, x, x}, 0, {3, x, x}, no, no},
        // Nor does another count's.
        {"2SID default, a mono tune", {m65}, users, m65, 2, {2, 1, x}, 0, {0, x, x}, no, no},
        {"mono default, a 2SID tune", {m65, m65}, users, m65, 1, {2, x, x}, 0, {0, 1, x}, no, no},
        {"3SID default, a 2SID tune", {m65, m65}, users, m65, 3, {2, 1, 0}, 0, {0, 1, x}, no, no},
        // 2SID and 3SID: the default's SIDs in its order.
        {"2SID 6581 on 3+2", {m65, m65}, users, m65, 2, {2, 1, x}, 0, {2, 1, x}, {true, true, false}, no},
        {"2SID 8580 on 4+1", {m85, m85}, users, m85, 2, {3, 0, x}, 0, {3, 0, x}, {true, true, false}, no},
        {"3SID 6581 on 3+2+1", {m65, m65, m65}, users, m65, 3, {2, 1, 0}, 0, {2, 1, 0},
         {true, true, true}, no},
        {"3SID 8580 on 4+2+3", {m85, m85, m85}, users, m85, 3, {3, 1, 2}, 0, {3, 1, 2},
         {true, true, true}, no},
        // Without it the automatic plan stands, with its mismatches.
        {"2SID 8580, no default", {m85, m85}, users, m65, 2, {2, 1, x}, 0, {3, 0, x}, no,
         {false, true, false}},
        // Mixed models and an unknown model have no default: automatic.
        {"6581 + 8580", {m65, m85}, users, m65, 2, {2, 1, x}, 0, {0, 3, x}, no, no},
        {"8580 + 6581", {m85, m65}, users, m85, 2, {0, 1, x}, 0, {3, 0, x}, no, no},
        {"unknown model", {any}, users, m65, 1, {2, x, x}, 0, {0, x, x}, no, no},
        {"unknown + 6581", {any, m65}, users, m65, 2, {2, 1, x}, 0, {0, 1, x}, no, no},
        // A default that can't play as it stands is none: a socket with no chip, too few
        // sockets, one socket twice, a socket that doesn't exist.
        {"a socket not fitted", {m65}, pair, m65, 1, {2, x, x}, 0, {0, x, x}, no, no},
        {"one of two not fitted", {m65, m65}, pair, m65, 2, {1, 3, x}, 0, {0, 1, x}, no, no},
        {"incomplete", {m65, m65}, users, m65, 2, {2, x, x}, 0, {0, 1, x}, no, no},
        {"incomplete in front", {m65, m65}, users, m65, 2, {x, 2, x}, 0, {0, 1, x}, no, no},
        {"twice", {m65, m65}, users, m65, 2, {2, 2, x}, 0, {0, 1, x}, no, no},
        {"twice of three", {m65, m65, m65}, users, m65, 3, {2, 1, 2}, 0, {0, 1, 2}, no, no},
        {"out of range", {m65}, users, m65, 1, {4, x, x}, 0, {0, x, x}, no, no},
        // "Play on" goes first: a mono tune ignores its default.
        {"Play on over a mono default", {m65}, users, m65, 1, {2, x, x}, 2, {1, x, x}, no, no, true},
        // 2SID with "Play on": the first SID there, the second on what is left of the default.
        {"Play on in the default, first", {m65, m65}, users, m65, 2, {2, 1, x}, 3, {2, 1, x},
         {false, true, false}, no, true},
        {"Play on in the default, second", {m65, m65}, users, m65, 2, {2, 1, x}, 2, {1, 2, x},
         {false, true, false}, no, true},
        {"Play on outside the default", {m65, m65}, users, m65, 2, {2, 1, x}, 4, {3, 1, x},
         {false, true, false}, no, true},
        {"Play on outside a 2SID 8580 default", {m85, m85}, users, m85, 2, {3, 0, x}, 2,
         {1, 0, x}, {false, true, false}, no, true},
        // 3SID with "Play on": the default without that socket, in order.
        {"3SID, Play on its middle", {m65, m65, m65}, users, m65, 3, {2, 1, 0}, 2, {1, 2, 0},
         {false, true, true}, no, true},
        {"3SID, Play on outside", {m65, m65, m65}, users, m65, 3, {2, 1, 0}, 4, {3, 1, 0},
         {false, true, true}, no, true},
        // "Play on" without a default for the tune: the automatic plan for the rest.
        {"Play on, another kind's default", {m65, m65}, users, m85, 2, {3, 0, x}, 2, {1, 0, x}, no,
         no, true},
        {"Play on, a default that can't play", {m65, m65}, pair, m65, 2, {1, 3, x}, 2, {1, 0, x},
         no, no, true},
        // "Play on" a socket with no chip is no choice: the default plays, with the note.
        {"Play on ignored, the default plays", {m65, m65}, pair, m65, 2, {1, 0, x}, 4, {1, 0, x},
         {true, true, false}, no, false, true},
    };
    for (const Row& row : rows) {
        CAPTURE(row.what);
        SocketDefaults defaults;
        defaults.of(row.kind, row.count) = row.chosen;
        const SocketPlan made = planSockets(row.tune, row.sockets, row.playOn, defaults);
        CHECK(made.sockets == row.expected);
        CHECK(made.byDefault == row.byDefault);
        CHECK(made.mismatch == row.mismatch);
        CHECK(made.playOn == row.fixed);
        CHECK(made.playOnIgnored == row.ignored);
        CHECK(made.dropped == row.dropped);
        std::uint8_t placed = 0;
        for (const std::uint8_t socket : made.sockets) {
            placed = static_cast<std::uint8_t>(placed + (socket != noSocket ? 1 : 0));
        }
        CHECK(made.placed == placed);
        // No socket twice, and none that has no chip.
        for (std::size_t chip = 0; chip < 3; ++chip) {
            if (made.sockets[chip] == noSocket) {
                continue;
            }
            CHECK(row.sockets[made.sockets[chip]] != none);
            for (std::size_t other = 0; other < chip; ++other) {
                CHECK(made.sockets[other] != made.sockets[chip]);
            }
        }
    }

    // No default at all is the plan as it was, for every tune and "Play on".
    const std::vector<std::vector<SidModel>> tunes = {
        {m65}, {m85}, {any}, {m65, m65}, {m85, m85}, {m65, m85}, {m65, m65, m65}, {m85, m85, m85}};
    for (const std::vector<SidModel>& tune : tunes) {
        for (std::uint8_t playOn = 0; playOn <= 4; ++playOn) {
            CHECK(planSockets(tune, users, playOn, SocketDefaults{}) == planSockets(tune, users, playOn));
            CHECK(planSockets(tune, users, playOn).byDefault == std::array<bool, 3>{});
        }
    }

    // The user's unit with every default set at once: each kind of tune gets its own.
    SocketDefaults all;
    all.of(m65, 1) = {1, x, x};
    all.of(m85, 1) = {3, x, x};
    all.of(m65, 2) = {0, 1, x};
    all.of(m65, 3) = {2, 1, 0};
    all.of(m85, 2) = {3, 2, x};
    all.of(m85, 3) = {3, 0, 1};
    CHECK(planSockets(std::vector<SidModel>{m65}, users, 0, all).sockets == ChipSockets{1, x, x});
    CHECK(planSockets(std::vector<SidModel>{m85}, users, 0, all).sockets == ChipSockets{3, x, x});
    CHECK(planSockets(std::vector<SidModel>{m65, m65}, users, 0, all).sockets == ChipSockets{0, 1, x});
    CHECK(planSockets(std::vector<SidModel>{m65, m65, m65}, users, 0, all).sockets == ChipSockets{2, 1, 0});
    CHECK(planSockets(std::vector<SidModel>{m85, m85}, users, 0, all).sockets == ChipSockets{3, 2, x});
    CHECK(planSockets(std::vector<SidModel>{m85, m85, m85}, users, 0, all).sockets == ChipSockets{3, 0, 1});
    CHECK(planSockets(std::vector<SidModel>{m65, m85}, users, 0, all).sockets == ChipSockets{0, 3, x});
    CHECK_FALSE(planSockets(std::vector<SidModel>{m85, m85, m85}, users, 0, all).anyMismatch());
}

} // namespace
} // namespace flipsid
