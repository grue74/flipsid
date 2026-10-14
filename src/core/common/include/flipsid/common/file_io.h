// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Reading and replacing the files flipSID keeps in its settings directory (DESIGN §4.5):
// settings and the library's index cache now, profiles and playlists later. Paths are
// std::filesystem::path; make them from UTF-8 with pathFromUtf8(), since a narrow string
// would be read in the ANSI code page on Windows.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace flipsid::fileio {

// UTF-8 <-> path, through char8_t so Windows doesn't use the ANSI code page. pathFromUtf8()
// throws on Windows for text that isn't valid UTF-8 (std::system_error).
std::filesystem::path pathFromUtf8(std::string_view utf8);
std::string utf8FromPath(const std::filesystem::path& path);

// Reads a whole file. Files over maxSize bytes aren't read: they can't be ours. On failure
// returns false and describes why in error.
bool readWholeFile(const std::filesystem::path& path, std::string& data, std::string& error,
                   std::uintmax_t maxSize = 16 * 1024 * 1024);

// Replaces `path` with `data` so that the file is always either the old or the new
// content, never a mix or a truncated file, even after a crash or power loss (as far as
// the drive keeps its promises; on macOS F_BARRIERFSYNC asks it to write in order):
//  - when path is a symbolic link, the file it leads to is replaced, and the link kept;
//  - the data goes to a temporary file next to it (temporaryPathFor()), which is flushed
//    to the disk,
//  - then renamed over the target: rename(2) on POSIX systems, which is atomic;
//    ReplaceFileW() on Windows, which also keeps the target's attributes, with
//    MoveFileExW() when there's no target yet. Both are retried for a moment when another
//    process (a virus scanner, the search indexer) holds the file open. std::filesystem's
//    rename isn't used for this: MinGW's older versions fail when the target exists.
// Creates the parent directories, and removes temporary files that a process that died
// mid-write left there (older than a minute). Fails when path is a folder. On failure
// returns false, describes why in error, removes the temporary file and leaves the target
// as it was.
bool writeFileAtomically(const std::filesystem::path& path, std::string_view data,
                         std::string& error);

// Where writeFileAtomically() puts the new content before the rename: "<name>.<pid>.tmp"
// in the same directory (the same file system, so the rename can't turn into a copy), with
// the process id so that two running instances don't write into each other's.
std::filesystem::path temporaryPathFor(const std::filesystem::path& path);

} // namespace flipsid::fileio
