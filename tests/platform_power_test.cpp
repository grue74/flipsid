// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The power side of src/platform (DESIGN §7.3, "Failures as built"): that the hold and the
// sleep watch can be taken and given back. Whether the system then keeps its hands off the
// app, and that a sleep calls the handlers, needs the real thing: not tested here.

#include <flipsid/platform/power.h>

#include <doctest/doctest.h>

namespace flipsid {
namespace {

TEST_CASE("platform: the activity hold is taken once and given back")
{
    platform::ActivityHold hold;
    CHECK_FALSE(hold.held());
    CHECK_FALSE(hold.set(false, nullptr));
#ifdef __APPLE__
    CHECK(hold.set(true, "flipSID test"));
    CHECK(hold.held());
    CHECK_FALSE(hold.set(true, "flipSID test"));
    CHECK(hold.set(false, nullptr));
    CHECK_FALSE(hold.held());
    // And its destructor gives back one that is still held.
    CHECK(hold.set(true, "flipSID test"));
#else
    CHECK_FALSE(hold.set(true, "flipSID test"));
    CHECK_FALSE(hold.held());
#endif
}

TEST_CASE("platform: the sleep watch registers and lets go")
{
    int calls = 0;
    {
        platform::SystemPower power({[&] { ++calls; }, [&] { ++calls; }});
#ifdef __APPLE__
        CHECK(power.watching());
#else
        CHECK_FALSE(power.watching());
#endif
    }
    CHECK(calls == 0);
}

} // namespace
} // namespace flipsid
