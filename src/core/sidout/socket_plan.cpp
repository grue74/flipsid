// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/sidout/socket_plan.h>

#include <algorithm>

namespace flipsid::sidout {

namespace {

bool matches(SidModel chip, SocketChip socket) noexcept
{
    return (chip == SidModel::Mos6581 && socket == SocketChip::Mos6581)
           || (chip == SidModel::Mos8580 && socket == SocketChip::Mos8580);
}

} // namespace

int plannedPair(const SocketChips& sockets) noexcept
{
    for (unsigned pair = 0; pair < maxSockets / socketsPerPair; ++pair) {
        for (unsigned i = 0; i < socketsPerPair; ++i) {
            if (sockets[pair * socketsPerPair + i] != SocketChip::NotUsed) {
                return static_cast<int>(pair);
            }
        }
    }
    return -1;
}

SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets) noexcept
{
    SocketPlan plan;
    const std::size_t count = std::min<std::size_t>(chips.size(), maxChips);
    const int pair = plannedPair(sockets);
    if (pair < 0) {
        plan.dropped = static_cast<std::uint8_t>(count);
        return plan;
    }
    const unsigned first = static_cast<unsigned>(pair) * socketsPerPair;
    std::array<bool, maxSockets> used{};

    for (std::size_t chip = 0; chip < count; ++chip) {
        std::uint8_t chosen = noSocket;
        // Its own model first; an unknown model has none to look for.
        for (unsigned s = first; s < first + socketsPerPair && chosen == noSocket; ++s) {
            if (!used[s] && matches(chips[chip], sockets[s])) {
                chosen = static_cast<std::uint8_t>(s);
            }
        }
        bool mismatch = false;
        for (unsigned s = first; s < first + socketsPerPair && chosen == noSocket; ++s) {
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
