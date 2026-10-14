// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Unpacking an HVSC release (DESIGN §8.1): a 7z archive into a folder. HVSC #85 is one
// solid archive of 85 MB that becomes 376 MB in 61,324 files, and decoding it takes about
// 430 MB of memory (its LZMA dictionary is 340 MB) and some seconds, so unpackArchive()
// blocks and belongs on a background thread, never the UI, audio or render thread.
//
// The archive comes over plain HTTP, so nothing in it is trusted: an entry is only written
// when safeEntryPath() accepts its name, and only plain files and folders are made (no
// links, no devices). 7z's CRC of every file is checked by the reader; a mismatch is a
// Format error.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::hvsc {

struct UnpackProgress {
    std::uint64_t files = 0;        // written so far
    std::uint64_t bytes = 0;        // their size
    std::uint64_t archiveRead = 0;  // how far into the archive the reader is
    std::uint64_t archiveSize = 0;  // 0 when it isn't known
};

enum class UnpackError : std::uint8_t {
    None,
    Open,      // the archive can't be read, or isn't a 7z archive
    Format,    // it is damaged, or packed in a way the reader doesn't know
    Path,      // an entry's name leads out of the folder
    Write,     // a file or folder can't be made (the disk is full, no permission)
    Cancelled, // the progress function said stop
};

struct UnpackResult {
    UnpackError error = UnpackError::None;
    std::string message;        // what failed, with the entry's name; empty when ok
    std::uint64_t files = 0;    // written
    std::uint64_t bytes = 0;
    std::uint64_t skipped = 0;  // entries that are neither files nor folders

    bool ok() const { return error == UnpackError::None; }
};

// Called after each file; returning false stops the unpacking (UnpackError::Cancelled).
// What is written by then stays: the caller unpacks into a folder it can throw away.
using UnpackProgressFn = std::function<bool(const UnpackProgress&)>;

// Unpacks `archive` into `into` (made when missing), keeping the archive's folders.
// Existing files of the same name are replaced.
UnpackResult unpackArchive(const std::filesystem::path& archive, const std::filesystem::path& into,
                           const UnpackProgressFn& progress = {});

// An entry's name (UTF-8, as the archive has it) as a path under the target folder, or
// nullopt when it must not be written: empty, absolute ("/x", "\x", "C:x"), with a ".."
// part, or with a control character or a ':' (a Windows drive or stream). '\' counts as
// '/', and "." parts and doubled slashes are dropped.
std::optional<std::filesystem::path> safeEntryPath(std::string_view name);

} // namespace flipsid::hvsc
