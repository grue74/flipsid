// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SID files and flipSID (#163, DESIGN §2.2): registerSidFiles() offers flipSID as an
// opener of .sid files (the system lists it under "Open with"), which the app does once
// per install; claimSidFiles() makes it the default, which only the user asks for
// (Settings > System, or the question asked once). The user decided (2026-11-16) that the
// default stays theirs, (2026-12-09) that it's asked about once, and (2026-12-10) not at
// all where flipSID has it already (sidFilesDefault()).
//
//     platform::registerSidFiles();                       // at start, once
//     platform::FileAssociation result = platform::claimSidFiles(); // the Settings button
//     if (result.claimed) notice("flipSID now opens .sid files");

#pragma once

#include <string>

namespace flipsid::platform {

struct FileAssociation {
    // flipSID is the default for .sid now (macOS, Linux: set here; Windows: registered
    // as a handler, and the shell says flipSID opens all three extensions).
    bool claimed = false;
    // Where the system keeps the choice to the user (Windows 10/11): true when
    // openDefaultAppsForSid() can take them there.
    bool userMustChoose = false;
    std::string error; // why not, when neither
};

// Tells the system flipSID opens SID files, without touching the user's default: macOS
// registers this bundle with Launch Services (a build run from its folder isn't until
// something launches it that way), so Finder's "Open with" lists it; Windows registers
// flipsid.exe under HKCU\Software\Classes for .sid/.psid/.rsid and in Default Programs,
// never as an extension's default; Linux has nothing to do here (the package's .desktop and MIME files are it). Returns
// false with `error` when the registration failed.
bool registerSidFiles(std::string& error);

// Whether registerSidFiles()'s work is in place for this executable, so a start can redo
// it when it's gone: settings copied to another computer, a registration removed, a copy
// moved (user test, 2026-12-13: with settings saying it was done, it never was again).
// Windows reads its keys (the open command naming this exe, the three extensions' Open
// with entries, RegisteredApplications); macOS and Linux say true: Launch Services
// registers an app as it's launched, and Linux's are the package's files, not ours.
bool sidFilesRegistered();

// Makes flipSID the default opener of SID files for this user, on their request: macOS
// sets the default role handler for the SID type (registering first); Linux runs
// `xdg-mime default com.dahliazone.flipsid.desktop audio/prs.sid` when xdg-mime is
// there; Windows only registers it, as the user's choice is theirs alone since Windows 8,
// and then asks the shell (sidFilesDefault()): unless that says flipSID, it says so
// (userMustChoose), and openDefaultAppsForSid() takes them to the page.
FileAssociation claimSidFiles();

struct SidFilesDefault {
    // flipSID opens SID files already, for sure: the question has no point then.
    bool flipsid = false;
    // For the log: the program that has them, or why that isn't known.
    std::string holder;
};

// Who opens SID files now. macOS asks Launch Services for the SID type's handler; Linux
// reads the freedesktop lists for audio/prs.sid (xdg_mime.h), where with no default set
// flipSID counts only as the one program that opens the type; Windows asks the shell for
// each extension's ProgID (the user's choice included), and flipSID counts only with all
// three. macOS and Linux go by the type, which the three extensions map to.
SidFilesDefault sidFilesDefault();

// Windows: removes the default value earlier flipSIDs wrote (HKCU\Software\Classes\.sid's
// value, only when it's flipSID's): unasked at registration where an extension had no
// program, and on a claim until 2026-12-13. Called once, before sidFilesDefault() and the
// question, so that value isn't taken for the user's choice.
// True when one was taken back. Elsewhere does nothing.
bool undoUnaskedSidDefault();

// Windows: opens Settings > Default apps at flipSID's page (.sid, .psid, .rsid). Elsewhere does nothing and returns false.
bool openDefaultAppsForSid();

} // namespace flipsid::platform
