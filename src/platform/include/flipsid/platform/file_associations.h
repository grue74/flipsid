// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SID files and flipSID (#163, DESIGN §2.2): registerSidFiles() offers flipSID as an
// opener of .sid files (the system lists it under "Open with"), which the app does once
// per install; claimSidFiles() makes it the default, which only the user asks for
// (Settings > Library). The user decided (2026-11-16) that the default stays theirs.
//
//     platform::registerSidFiles();                       // at start, once
//     platform::FileAssociation result = platform::claimSidFiles(); // the Settings button
//     if (result.claimed) notice("flipSID now opens .sid files");

#pragma once

#include <string>

namespace flipsid::platform {

struct FileAssociation {
    // flipSID is the default for .sid now (macOS, Linux: set here; Windows: registered
    // as a handler, and the default when nothing else had it).
    bool claimed = false;
    // Where the system keeps the choice to the user (Windows 10/11): true when
    // openDefaultAppsForSid() can take them there.
    bool userMustChoose = false;
    std::string error; // why not, when neither
};

// Tells the system flipSID opens SID files, without touching the user's default: macOS
// registers this bundle with Launch Services (a build run from its folder isn't until
// something launches it that way), so Finder's "Open with" lists it; Windows registers
// flipsid.exe under HKCU\Software\Classes for .sid/.psid/.rsid and in Default Programs
// (the extension's default only where no program had it: Windows' "no owner" case);
// Linux has nothing to do here (the package's .desktop and MIME files are it). Returns
// false with `error` when the registration failed.
bool registerSidFiles(std::string& error);

// Makes flipSID the default opener of SID files for this user, on their request: macOS
// sets the default role handler for the SID type (registering first); Linux runs
// `xdg-mime default flipsid.desktop audio/prs.sid` when xdg-mime is there; Windows can't
// (the user's choice is theirs alone since Windows 8): it registers and says so
// (userMustChoose), and openDefaultAppsForSid() takes them to the page.
FileAssociation claimSidFiles();

// Windows: opens Settings > Default apps at .sid. Elsewhere does nothing and returns false.
bool openDefaultAppsForSid();

} // namespace flipsid::platform
