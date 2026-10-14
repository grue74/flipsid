// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The file dialogs' gate, callback userdata and start folders (apps/flipsid/file_dialogs.h).

#include "file_dialogs.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <thread>

namespace flipsid {
namespace {

using Ticket = FileDialogGate::Ticket;

TEST_CASE("FileDialogGate lets one dialog show at a time")
{
    FileDialogGate gate;
    const Ticket first = gate.open();
    REQUIRE(first != FileDialogGate::none);
    CHECK(gate.holds(first));
    CHECK(gate.open() == FileDialogGate::none); // a second request while it shows

    CHECK(gate.release(first)); // its result came
    CHECK_FALSE(gate.holds(first));
    const Ticket second = gate.open();
    CHECK(second != FileDialogGate::none);
    CHECK(second != first);
}

// #207: macOS never reported back from a panel it couldn't show, and File > Open did
// nothing for the rest of the session.
TEST_CASE("FileDialogGate opens again for a dialog that never reports back")
{
    FileDialogGate gate;
    const Ticket lost = gate.open();
    REQUIRE(lost != FileDialogGate::none);
    REQUIRE(gate.open() == FileDialogGate::none);

    // The app finds the dialog isn't showing and gives up on it.
    CHECK(gate.release(gate.holder()));
    const Ticket next = gate.open();
    REQUIRE(next != FileDialogGate::none);

    SUBCASE("a late result from the lost dialog leaves the new one alone")
    {
        CHECK_FALSE(gate.release(lost));
        CHECK(gate.holds(next));
        CHECK(gate.open() == FileDialogGate::none);
    }
    SUBCASE("releasing twice does nothing the second time")
    {
        CHECK(gate.release(next));
        CHECK_FALSE(gate.release(next));
        CHECK(gate.holder() == FileDialogGate::none);
    }
}

TEST_CASE("FileDialogGate never hands out or releases the empty ticket")
{
    FileDialogGate gate;
    CHECK_FALSE(gate.release(FileDialogGate::none));
    CHECK_FALSE(gate.holds(FileDialogGate::none));
    // Tickets wrap within 24 bits, past the empty one. Counted rather than checked one by
    // one: 16 million doctest checks take seconds.
    Ticket bad = 0;
    Ticket last = FileDialogGate::none;
    for (Ticket i = 0; i < FileDialogGate::maxTicket + 1; ++i) {
        const Ticket ticket = gate.open();
        if (ticket == FileDialogGate::none || ticket > FileDialogGate::maxTicket ||
            ticket == last || !gate.release(ticket)) {
            ++bad;
        }
        last = ticket;
    }
    CHECK(bad == 0);
    CHECK(last == 1); // wrapped
}

TEST_CASE("FileDialogGate takes the result on another thread")
{
    // Windows and Linux call back on the dialog's thread.
    FileDialogGate gate;
    const Ticket ticket = gate.open();
    bool released = false;
    std::thread dialog([&] { released = gate.release(ticket); });
    dialog.join();
    CHECK(released);
    CHECK(gate.open() != FileDialogGate::none);
}

TEST_CASE("A dialog's ticket and purpose survive the trip through SDL's userdata")
{
    for (const Ticket ticket : {Ticket{1}, Ticket{0x1234}, FileDialogGate::maxTicket}) {
        for (const std::uint8_t purpose : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{255}}) {
            void* userdata = packDialogUserdata(ticket, purpose);
            CHECK(dialogTicket(userdata) == ticket);
            CHECK(dialogPurpose(userdata) == purpose);
        }
    }
}

// SDL takes a start location without a trailing separator as a file: File > Open started
// in the parent of the folder it remembered.
TEST_CASE("dialogFolder marks a folder as one for SDL")
{
    CHECK(dialogFolder("") == "");
#ifdef _WIN32
    CHECK(dialogFolder("C:\\Music\\C64Music") == "C:\\Music\\C64Music\\");
    CHECK(dialogFolder("C:\\Music\\") == "C:\\Music\\");
    CHECK(dialogFolder("C:/Music/C64Music") == "C:\\Music\\C64Music\\");
    CHECK(dialogFolder("\\\\server\\share") == "\\\\server\\share\\");
    CHECK(dialogFolder("C:\\") == "C:\\");
#else
    CHECK(dialogFolder("/Users/me/C64Music") == "/Users/me/C64Music/");
    CHECK(dialogFolder("/Users/me/C64Music/") == "/Users/me/C64Music/");
    CHECK(dialogFolder("/") == "/");
    CHECK(dialogFolder("/Users/me/M\xC3\xBCsik") == "/Users/me/M\xC3\xBCsik/"); // UTF-8
#endif
}

} // namespace
} // namespace flipsid
