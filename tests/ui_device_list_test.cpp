// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The Output panel's device list as a model: the keys and the selection after a removal.

#include <flipsid/ui/device_list.h>

#include <doctest/doctest.h>

namespace flipsid::ui {
namespace {

using Row = std::optional<std::size_t>;

TEST_CASE("ui: device list: the keys move the one selected row and stop at the ends")
{
    CHECK(moveListSelection(5, 2, ListMove::Up, 3) == Row(1));
    CHECK(moveListSelection(5, 2, ListMove::Down, 3) == Row(3));
    CHECK(moveListSelection(5, 0, ListMove::Up, 3) == Row(0));
    CHECK(moveListSelection(5, 4, ListMove::Down, 3) == Row(4));
    CHECK(moveListSelection(9, 4, ListMove::PageUp, 3) == Row(1));
    CHECK(moveListSelection(9, 4, ListMove::PageDown, 3) == Row(7));
    CHECK(moveListSelection(9, 2, ListMove::PageUp, 3) == Row(0));
    CHECK(moveListSelection(9, 3, ListMove::PageUp, 3) == Row(0));
    CHECK(moveListSelection(9, 7, ListMove::PageDown, 3) == Row(8));
    CHECK(moveListSelection(9, 4, ListMove::Home, 3) == Row(0));
    CHECK(moveListSelection(9, 4, ListMove::End, 3) == Row(8));
    // A page of nothing still moves a row.
    CHECK(moveListSelection(9, 4, ListMove::PageDown, 0) == Row(5));
    CHECK(moveListSelection(9, 4, ListMove::PageUp, 0) == Row(3));
    // One row: every key keeps it.
    for (const ListMove move : {ListMove::Up, ListMove::Down, ListMove::PageUp, ListMove::PageDown,
                                ListMove::Home, ListMove::End}) {
        CHECK(moveListSelection(1, 0, move, 4) == Row(0));
    }
}

TEST_CASE("ui: device list: without a selection the keys start at an end; an empty list has none")
{
    for (const ListMove move : {ListMove::Down, ListMove::PageDown, ListMove::Home}) {
        CHECK(moveListSelection(4, std::nullopt, move, 2) == Row(0));
        CHECK(moveListSelection(4, 9, move, 2) == Row(0));  // a row that is gone
    }
    for (const ListMove move : {ListMove::Up, ListMove::PageUp, ListMove::End}) {
        CHECK(moveListSelection(4, std::nullopt, move, 2) == Row(3));
    }
    CHECK_FALSE(moveListSelection(0, std::nullopt, ListMove::Down, 2));
    CHECK_FALSE(moveListSelection(0, 0, ListMove::End, 2));
}

TEST_CASE("ui: device list: after a removal the next row is selected, else the previous, else none")
{
    CHECK(rowAfterRemove(4, 0) == Row(1));
    CHECK(rowAfterRemove(4, 2) == Row(3));
    CHECK(rowAfterRemove(4, 3) == Row(2));
    CHECK(rowAfterRemove(2, 1) == Row(0));
    CHECK_FALSE(rowAfterRemove(1, 0));
    CHECK_FALSE(rowAfterRemove(0, 0));
    CHECK_FALSE(rowAfterRemove(3, 3));
}

} // namespace
} // namespace flipsid::ui
