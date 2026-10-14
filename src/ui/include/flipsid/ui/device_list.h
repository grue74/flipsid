// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Output panel's device list as a model: where the keys move its one selected row,
// and which row is selected after one is removed. Plain indices, so the tests need no
// window.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace flipsid::ui {

enum class ListMove : std::uint8_t { Up, Down, PageUp, PageDown, Home, End };

// The row the key moves the selection to, in a list of `count` rows where a page is
// `page` rows. Without a selection, the keys that go down or to the top pick the first
// row and the others the last. None in an empty list.
std::optional<std::size_t> moveListSelection(std::size_t count, std::optional<std::size_t> selected,
                                             ListMove move, std::size_t page) noexcept;

// The row, counted before the removal, that is selected once row `removed` of `count` is
// gone: the next one, else the previous one, else none.
std::optional<std::size_t> rowAfterRemove(std::size_t count, std::size_t removed) noexcept;

} // namespace flipsid::ui
