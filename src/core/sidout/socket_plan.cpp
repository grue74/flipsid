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

SocketPlan planSockets(std::span<const SidModel> chips, const SocketChips& sockets) noexcept
{
    SocketPlan plan;
    const std::size_t count = std::min<std::size_t>(chips.size(), maxChips);
    if (count == 0) {
        return plan;
    }

    // A tune whose SIDs are all one model plays on chips of one model: its own when enough
    // are installed, else the other when enough of those are. One 8580 beside a 6581
    // would be neither the tune nor a pair that sounds alike.
    bool otherModel = false;
    const bool uniform = chips[0] != SidModel::Unknown
                         && std::all_of(chips.begin(), chips.begin() + static_cast<std::ptrdiff_t>(count),
                                        [&](SidModel model) { return model == chips[0]; });
    if (uniform) {
        std::size_t own = 0;
        std::size_t other = 0;
        for (const SocketChip socket : sockets) {
            own += matches(chips[0], socket) ? 1 : 0;
            other += socket != SocketChip::NotUsed && !matches(chips[0], socket) ? 1 : 0;
        }
        otherModel = own < count && other >= count;
    }

    std::array<bool, maxSockets> used{};
    for (std::size_t chip = 0; chip < count; ++chip) {
        std::uint8_t chosen = noSocket;
        // Its own model first; an unknown model has none to look for.
        for (unsigned s = 0; s < maxSockets && chosen == noSocket && !otherModel; ++s) {
            if (!used[s] && matches(chips[chip], sockets[s])) {
                chosen = static_cast<std::uint8_t>(s);
            }
        }
        bool mismatch = false;
        for (unsigned s = 0; s < maxSockets && chosen == noSocket; ++s) {
            if (!used[s] && sockets[s] != SocketChip::NotUsed
                && !(otherModel && matches(chips[chip], sockets[s]))) {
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
