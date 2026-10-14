// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// How the playlist plays (DESIGN §5.2): a setting (settings.h keeps it) that the playlist's
// play order follows (playlist.h).

#pragma once

#include <cstdint>

namespace flipsid {

enum class RepeatMode : std::uint8_t {
    Off, // stop after the last entry
    All, // start over after the last entry
    One, // play the same entry again
};

struct PlayModes {
    bool shuffle = false;
    RepeatMode repeat = RepeatMode::Off;
    bool stopAfterCurrent = false; // "play single": stop when this entry ends
    bool allSubtunes = true;       // a whole tune plays all its subtunes, else its start one
    // Going through a tune's subtunes passes over its sound effects and jingles, the ones
    // shorter than Settings::skipShorterSeconds (DESIGN §4.3, "Short subtunes").
    bool justSongs = true;

    bool operator==(const PlayModes&) const = default;
};

} // namespace flipsid
