// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Deleting a file the way the file manager does: into the Trash (the Recycle Bin on
// Windows), so it can be put back. SDL has no call for it, so it's per platform:
//  - macOS: NSFileManager's trashItemAtURL (macos/trash.cpp), Finder's Put Back works;
//  - Windows: SHFileOperationW with FOF_ALLOWUNDO, Explorer's Restore works;
//  - Linux and other freedesktop systems: the Trash specification 1.0 by hand: the home
//    trash ($XDG_DATA_HOME/Trash) for a file on the home's file system, else
//    "$topdir/.Trash-$uid" at the top of the file's own (a rename can't cross file
//    systems, and copying a tune to the home's would only waste a little room, but the
//    spec asks for this). The admin-made "$topdir/.Trash" isn't looked for.

#pragma once

#include <filesystem>
#include <string>

namespace flipsid {

// false, with the reason in error, when the file wasn't moved (it's left where it was).
bool moveToTrash(const std::filesystem::path& file, std::string& error);

#if !defined(_WIN32)
namespace detail {

// The freedesktop way, into a given trash folder (its files/ and info/ are made when
// missing): the file under its own name, or "name.2.sid" and so on when the trash has one,
// with a .trashinfo saying where it was and when. `now` is "YYYY-MM-DDThh:mm:ss", local time.
// It's here for the tests, which run it on any POSIX system.
bool moveToFreedesktopTrash(const std::filesystem::path& file, const std::filesystem::path& trash,
                            const std::string& now, std::string& error);

// The "Path=" value of a .trashinfo: the absolute path, its bytes other than unreserved
// characters and '/' as %XX.
std::string trashInfoPath(const std::filesystem::path& file);

} // namespace detail
#endif

} // namespace flipsid
