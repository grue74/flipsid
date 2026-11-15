// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SID files open with flipSID (#163, DESIGN §4.5): what each system needs to be told,
// beyond what the package declares (Info.plist's document types, the Linux .desktop and
// MIME files, the Windows registration under HKCU).
//
//     platform::FileAssociation result = platform::claimSidFiles();
//     if (result.claimed) notice("flipSID now opens .sid files");
//
// The user decided (2026-11-16) that flipSID takes the default without asking.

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

// Makes flipSID the handler of SID files for this user: macOS sets the default role
// handler for the SID type (and registers this bundle with Launch Services first, so a
// build run from its folder counts too); Linux runs `xdg-mime default flipsid.desktop
// audio/prs.sid` when xdg-mime is there; Windows registers flipsid.exe under
// HKCU\Software\Classes as the app for .sid/.psid/.rsid and in Default Programs, which
// makes it the default only where no other app is.
FileAssociation claimSidFiles();

// Windows: opens Settings > Default apps at .sid. Elsewhere does nothing and returns false.
bool openDefaultAppsForSid();

} // namespace flipsid::platform
