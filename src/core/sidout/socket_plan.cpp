// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/socket_plan.h>

#include <algorithm>

namespace flipsid::sidout {

namespace {

bool matches(SidModel chip, SocketChip socket) noexcept
{
    return (chip == SidModel::Mos6581 && socket == SocketChip::Mos6581)
           || (chip == SidModel::Mos8580 && socket == SocketChip::Mos8580);
}

// The default for this tune, when it can be played as it stands: one known model for
// every chip, and a different set socket for each.
const ChipSockets* defaultFor(std::span<const SidModel> chips, std::size_t count,
                              const SocketChips& sockets, const SocketDefaults& defaults) noexcept
{
    const SidModel model = chips[0];
    if (model != SidModel::Mos6581 && model != SidModel::Mos8580) {
        return nullptr;
    }
    const ChipSockets& chosen = defaults.of(model, count);
    for (std::size_t chip = 0; chip < count; ++chip) {
        const std::uint8_t socket = chosen[chip];
        if (chips[chip] != model || socket >= maxSockets || sockets[socket] == SocketChip::NotUsed
            || std::find(chosen.begin(), chosen.begin() + chip, socket) != chosen.begin() + chip) {
            return nullptr;
        }
    }
    return &chosen;
}

} // namespace

SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets,
                       std::uint8_t playOn, const SocketDefaults& defaults) noexcept
{
    SocketPlan plan;
    const std::size_t count = std::min<std::size_t>(chips.size(), maxChips);
    if (count == 0) {
        return plan;
    }
    const ChipSockets* preferred = defaultFor(chips, count, sockets, defaults);
    if (playOn >= 1 && playOn <= maxSockets) {
        const auto fixed = static_cast<std::uint8_t>(playOn - 1);
        if (sockets[fixed] == SocketChip::NotUsed) {
            plan = planSockets(chips, sockets, 0, defaults);
            plan.playOnIgnored = true;
            return plan;
        }
        if (preferred != nullptr) {
            // The default's other sockets, in its order: the set of chips the user picked
            // for this kind of tune stays together as far as it can.
            const auto in = std::find(preferred->begin(), preferred->begin() + count, fixed);
            const std::size_t skipped =
                in != preferred->begin() + count ? static_cast<std::size_t>(in - preferred->begin()) : 0;
            plan.sockets[0] = fixed;
            plan.playOn = true;
            std::size_t chip = 1;
            for (std::size_t from = 0; from < count; ++from) {
                if (from != skipped) {
                    plan.sockets[chip] = (*preferred)[from];
                    plan.byDefault[chip] = true;
                    ++chip;
                }
            }
            plan.placed = static_cast<std::uint8_t>(count);
            return plan;
        }
        // The other chips are planned as a tune of their own on what is left: a pair of
        // one model still gets chips that sound alike.
        SocketChips left = sockets;
        left[fixed] = SocketChip::NotUsed;
        const SocketPlan rest = planSockets(chips.subspan(1, count - 1), left);
        plan.sockets[0] = fixed;
        plan.playOn = true;
        for (std::size_t chip = 1; chip < count; ++chip) {
            plan.sockets[chip] = rest.sockets[chip - 1];
            plan.mismatch[chip] = rest.mismatch[chip - 1];
        }
        plan.placed = static_cast<std::uint8_t>(1 + rest.placed);
        plan.dropped = rest.dropped;
        return plan;
    }
    if (preferred != nullptr) {
        for (std::size_t chip = 0; chip < count; ++chip) {
            plan.sockets[chip] = (*preferred)[chip];
            plan.byDefault[chip] = true;
        }
        plan.placed = static_cast<std::uint8_t>(count);
        return plan;
    }

    // Each SID takes the first free socket of its own model, else any free socket: as
    // many of the tune's SIDs as can be are on the right chip (user decision, 2026-10-11:
    // a dual-8580 tune on a unit with one 8580 uses it for SID 1).
    std::array<bool, maxSockets> used{};
    for (std::size_t chip = 0; chip < count; ++chip) {
        std::uint8_t chosen = noSocket;
        // Its own model first; an unknown model has none to look for.
        for (unsigned s = 0; s < maxSockets && chosen == noSocket; ++s) {
            if (!used[s] && matches(chips[chip], sockets[s])) {
                chosen = static_cast<std::uint8_t>(s);
            }
        }
        bool mismatch = false;
        for (unsigned s = 0; s < maxSockets && chosen == noSocket; ++s) {
            if (!used[s] && sockets[s] != SocketChip::NotUsed) {
                chosen = static_cast<std::uint8_t>(s);
                mismatch = chips[chip] != SidModel::Unknown;
            }
        }
        if (chosen == noSocket) {
            ++plan.dropped;
            continue;
        }
        used[chosen] = true;
        plan.sockets[chip] = chosen;
        plan.mismatch[chip] = mismatch;
        ++plan.placed;
    }
    return plan;
}

} // namespace flipsid::sidout
