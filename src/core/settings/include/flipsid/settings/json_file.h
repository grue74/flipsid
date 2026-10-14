// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Loading flipSID's own JSON files (settings.json, profiles.json) from the settings
// directory the same way: a file that isn't there is the defaults, one that isn't the
// file's kind of JSON is kept as <name>.bad, and one that is there but can't be read turns
// saving off, so it isn't replaced with the defaults.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::json {

enum class FileStatus : std::uint8_t {
    Loaded,     // read (see the notes for anything that was skipped)
    Missing,    // no file yet: the defaults
    Corrupt,    // not the file's kind of JSON: the defaults, and the file copied to <name>.bad
    Unreadable, // there, but couldn't be read: the defaults, and saving is off
};

// "<name>.bad" next to the file.
std::filesystem::path badCopyPath(const std::filesystem::path& file);

// Reads the file into `text` and hands it to `parse`, which returns whether it's usable
// (it adds its own notes). Files over maxBytes aren't read, and count as corrupt. `what`
// names the file's contents in the notes ("not saving settings this session"). Never
// fails; `text` is set only for Loaded.
FileStatus loadFile(const std::filesystem::path& file, std::uintmax_t maxBytes,
                    std::string_view what, const std::function<bool(const std::string&)>& parse,
                    std::string& text, std::vector<std::string>& notes);

// The file as it is now when it's a JSON object, for a save to keep what another process
// or a hand edit put there; empty otherwise.
std::string readObjectFile(const std::filesystem::path& file, std::uintmax_t maxBytes);

} // namespace flipsid::json
