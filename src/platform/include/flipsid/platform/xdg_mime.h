// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Which program opens a MIME type, read the way freedesktop's "Association between MIME
// types and applications" says (mimeapps.list in the config and data folders, then the
// installed desktop entries), for #163: whether flipSID opens SID files already, so it
// isn't asked. Our own because `xdg-mime query default` is wrong on KDE Plasma 6 (it said
// flipSID while GIO and mimeapps.list named another program, 2026-12-10).
//
//     const XdgMimeApps apps = xdgMimeApps(xdgDirsFromEnvironment(), "audio/prs.sid");
//     if (xdgOpensWith(apps, "com.dahliazone.flipsid.desktop")) ...
//
// Plain files and std::filesystem only, so it builds (and is tested) on every platform.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace flipsid::platform {

struct XdgDirs {
    std::string configHome;              // $XDG_CONFIG_HOME, ~/.config
    std::vector<std::string> configDirs; // $XDG_CONFIG_DIRS, /etc/xdg
    std::string dataHome;                // $XDG_DATA_HOME, ~/.local/share
    std::vector<std::string> dataDirs;   // $XDG_DATA_DIRS, /usr/local/share:/usr/share
    std::vector<std::string> desktops;   // $XDG_CURRENT_DESKTOP, lowercased ("kde")
};

// From the environment, with the specification's defaults where a variable is unset.
XdgDirs xdgDirsFromEnvironment();

struct XdgMimeApps {
    // The default an installed entry has in some mimeapps.list, the first by precedence;
    // empty when none is set.
    std::string defaultApp;
    // Installed entries that open the type, without a default: the lists' added
    // associations, then the entries naming the type, less the removed ones. Desktop ids
    // ("org.kde.dolphin.desktop"), each once.
    std::vector<std::string> associated;
};

XdgMimeApps xdgMimeApps(const XdgDirs& dirs, std::string_view mimeType);

// Sure that this entry opens the type: it's the default, or with no default set the only
// entry that opens it (with several, which one a desktop picks is its own business).
bool xdgOpensWith(const XdgMimeApps& apps, std::string_view desktopId);

} // namespace flipsid::platform
