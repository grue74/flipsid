// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The parts of the app's file dialogs (File > Open and the Settings window's pickers) that
// don't need SDL, so they're unit-tested without a window.

#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace flipsid {

// Lets one file dialog show at a time. On macOS they're sheets on the one window, and a
// second sheet waits unseen until the first one closes; elsewhere a second dialog would
// only confuse.
//
// The gate must never stay shut: a dialog that never reports back would make every later
// request do nothing. That happened on macOS 26 (#207): when AppKit can't show the panel
// (its out-of-process panel service exits), beginSheetModalForWindow: attaches nothing and
// never calls its completion handler, so SDL never calls back. The app releases a ticket
// when the result comes, and also when it finds that its dialog isn't showing.
class FileDialogGate {
public:
    using Ticket = std::uint32_t;
    static constexpr Ticket none = 0;
    // Tickets travel in SDL's pointer-sized userdata next to a byte, so they wrap in 24 bits.
    static constexpr Ticket maxTicket = 0xFFFFFF;

    // A new dialog's ticket, or none while another dialog holds the gate. UI thread only.
    Ticket open();

    // The dialog's result came, or the dialog is known not to be showing: the gate opens for
    // the next one. Any thread (SDL calls back on the dialog's thread on Windows and Linux).
    // False when the ticket doesn't hold the gate, e.g. a late result from a dialog given up
    // on, which mustn't release a newer one.
    bool release(Ticket ticket);

    // The ticket holding the gate, or none.
    Ticket holder() const { return holder_.load(); }
    bool holds(Ticket ticket) const { return ticket != none && holder() == ticket; }

private:
    std::atomic<Ticket> holder_ = none;
    Ticket last_ = none;
};

// A dialog's ticket and what it's for (a small number the app defines), packed into the
// userdata SDL hands to the dialog's callback.
void* packDialogUserdata(FileDialogGate::Ticket ticket, std::uint8_t purpose);
FileDialogGate::Ticket dialogTicket(void* userdata);
std::uint8_t dialogPurpose(void* userdata);

// A folder (UTF-8) as a dialog's start location. SDL takes a location without a trailing
// separator as a file, and the dialog starts in its parent with the folder's name filled
// in (macOS, Windows, zenity). Windows gets backslashes throughout. Empty stays empty:
// the system picks.
std::string dialogFolder(std::string folder);

} // namespace flipsid
