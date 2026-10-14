// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The playlists' tab strip: where its scroll arrows move it.

#include <flipsid/ui/playlist_panel.h>

#include <doctest/doctest.h>

#include <array>

namespace flipsid::ui {
namespace {

// Five tabs of 100 with 4 between them, 250 of the strip shown.
constexpr std::array<TabExtent, 5> tabs{{{0, 100}, {104, 100}, {208, 100}, {312, 100}, {416, 100}}};
constexpr float visible = 250.0f;

TEST_CASE("ui tab strip: the right arrow brings the next cut-off tab wholly in")
{
    // Shown: 0..250, the third tab (208..308) cut off.
    CHECK(tabStripStep(tabs, 0.0f, visible, +1) == doctest::Approx(58.0f));
    // Its right edge lined up: the fourth next.
    CHECK(tabStripStep(tabs, 58.0f, visible, +1) == doctest::Approx(162.0f));
    // Halfway into a tab counts as cut off too.
    CHECK(tabStripStep(tabs, 100.0f, visible, +1) == doctest::Approx(162.0f));
    // The last tab shown: nowhere further to go.
    CHECK(tabStripStep(tabs, 266.0f, visible, +1) == doctest::Approx(266.0f));
}

TEST_CASE("ui tab strip: the left arrow lines the previous cut-off tab up with the left edge")
{
    CHECK(tabStripStep(tabs, 266.0f, visible, -1) == doctest::Approx(208.0f));
    CHECK(tabStripStep(tabs, 208.0f, visible, -1) == doctest::Approx(104.0f));
    // Within half a pixel counts as lined up already.
    CHECK(tabStripStep(tabs, 104.3f, visible, -1) == doctest::Approx(0.0f));
    CHECK(tabStripStep(tabs, 50.0f, visible, -1) == doctest::Approx(0.0f));
    CHECK(tabStripStep(tabs, 0.0f, visible, -1) == doctest::Approx(0.0f));
}

TEST_CASE("ui tab strip: no tabs, no move")
{
    CHECK(tabStripStep({}, 0.0f, visible, +1) == 0.0f);
    CHECK(tabStripStep({}, 0.0f, visible, -1) == 0.0f);
}

} // namespace
} // namespace flipsid::ui
