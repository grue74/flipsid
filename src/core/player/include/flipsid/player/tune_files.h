// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The bytes a tune is played from. The player reads a tune's files once, when it's
// loaded, and builds every later session of it (subtune change, seek, engine switch) from
// memory, so those never wait for the disk and keep working if the file goes away.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class SidTune;

namespace flipsid {

struct TuneFiles {
    // UTF-8. For a file: its path. For a tune loaded from memory: a name whose extension
    // tells libsidplayfp the format (e.g. "tune.sid"), which it also uses to look for a
    // companion file.
    std::string name;
    std::vector<std::uint8_t> data;
    // Other files libsidplayfp asked for while parsing, by the name it asked for: the .str
    // that goes with a .mus (Compute's Sidplayer stereo pairs). A name that wasn't found
    // is kept with no data, so it isn't looked for again.
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> companions;
    // Whether companions may still be read from disk (true for files, false for tunes
    // loaded from memory). Set to false once the first parse has recorded them.
    bool readCompanionsFromDisk = false;
};

// Reads a file into files.data. On failure returns false and describes it in error.
bool readTuneFile(std::string_view path, TuneFiles& files, std::string& error);

// Parses the tune (and records its companions while readCompanionsFromDisk is set, which
// is why files isn't const). Allocates; any thread, but not two at once on the same files.
// On failure returns null and puts libsidplayfp's reason in error.
std::unique_ptr<SidTune> parseTune(TuneFiles& files, std::string& error);

// The same, for a TuneFiles that has already been parsed once (companions recorded).
// Several threads may do this at once.
std::unique_ptr<SidTune> parseTune(const TuneFiles& files, std::string& error);

} // namespace flipsid
