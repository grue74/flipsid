// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// "Reveal in Finder" and its equivalents: shows a file or folder in the system's file
// manager. SDL has no call for it (SDL_OpenURL() opens a folder but can't select a file in
// it), so it's per platform:
//  - macOS: `open -R`, which selects it in a Finder window;
//  - Windows: `explorer /select,`, the same in Explorer;
//  - Linux: opens the folder (the file's, or the folder itself) with SDL_OpenURL(), since
//    selecting a file needs the FileManager1 D-Bus interface, which not every file
//    manager has.
// Returns at once; the file manager starts on its own.

#pragma once

#include <filesystem>
#include <string>

namespace flipsid {

// false, with the reason in error, when the file manager couldn't be started.
bool revealInFileManager(const std::filesystem::path& path, std::string& error);

// A folder opened in the file manager: its contents, not the folder selected in its
// parent's window as revealInFileManager() shows it.
bool openInFileManager(const std::filesystem::path& folder, std::string& error);

} // namespace flipsid
