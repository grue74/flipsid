// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/device_list.h>

#include <algorithm>

namespace flipsid::ui {

std::optional<std::size_t> moveListSelection(std::size_t count, std::optional<std::size_t> selected,
                                             ListMove move, std::size_t page) noexcept
{
    if (count == 0) {
        return std::nullopt;
    }
    const std::size_t last = count - 1;
    if (!selected || *selected > last) {
        const bool fromTop = move == ListMove::Down || move == ListMove::PageDown
                             || move == ListMove::Home;
        return fromTop ? 0 : last;
    }
    const std::size_t at = *selected;
    const std::size_t step = std::max<std::size_t>(page, 1);
    switch (move) {
    case ListMove::Up: return at == 0 ? 0 : at - 1;
    case ListMove::Down: return std::min(at + 1, last);
    case ListMove::PageUp: return at > step ? at - step : 0;
    case ListMove::PageDown: return std::min(at + step, last);
    case ListMove::Home: return 0;
    case ListMove::End: return last;
    }
    return at;
}

std::optional<std::size_t> rowAfterRemove(std::size_t count, std::size_t removed) noexcept
{
    if (removed >= count) {
        return std::nullopt;
    }
    if (removed + 1 < count) {
        return removed + 1;
    }
    if (removed > 0) {
        return removed - 1;
    }
    return std::nullopt;
}

} // namespace flipsid::ui
