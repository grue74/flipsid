// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The user's own song lengths (DESIGN §4.3, #143): a subtune's length everywhere it
// plays, in front of HVSC's Songlengths.md5. songlengths.user.md5 in the settings
// directory, in Songlengths.md5's format, so another player can use it as its database:
//
//   [Database]
//   ; /MUSICIANS/H/Hubbard_Rob/Commando.sid
//   ; user 0123456789abcdef0123456789abcdef=2 5
//   0123456789abcdef0123456789abcdef=3:12 1:05.5 0:30 0:45 2:00
//
// The format has a length for every subtune up to the last one set, so the ones the user
// didn't set are filled in when the file is written, with HVSC's length or the default.
// The "; user" comment (ours) says which subtunes are the user's; the rest are filler and
// aren't read back. An entry without that comment (a file written by hand or by another
// player) is the user's in every length.
//
// Thread-safety: none; the app hands the player an immutable copy.

#pragma once

#include <flipsid/library/md5.h>
#include <flipsid/library/song_lengths.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::library {

class UserSongLengths {
public:
    struct Tune {
        std::vector<std::uint32_t> ms; // subtune 1 first; 0: not set
        std::string path;              // HVSC's, a hint for whoever reads the file

        bool operator==(const Tune&) const = default;
    };

    // The user's length for a subtune (1-based), or nullopt when there's none.
    std::optional<std::uint32_t> lengthMs(const Md5& md5, std::uint32_t subtune) const;
    // Sets it (1 ms or more), or takes it back with nullopt. A tune with none left is
    // gone. Subtunes above 256 are ignored. A path replaces the hint.
    void set(const Md5& md5, std::uint32_t subtune, std::optional<std::uint32_t> ms,
             std::string_view path = {});
    const std::map<Md5, Tune>& tunes() const { return tunes_; }

    bool operator==(const UserSongLengths&) const = default;

private:
    std::map<Md5, Tune> tunes_;
};

// Reads the file's text. Never fails: what can't be read is left out.
UserSongLengths parseUserSongLengths(std::string_view text);
// The file's text. The subtunes that aren't set, before one that is, get HVSC's length
// (hvsc may be null) or defaultLengthMs.
std::string serializeUserSongLengths(const UserSongLengths& lengths, const SongLengths* hvsc,
                                     std::uint32_t defaultLengthMs);

} // namespace flipsid::library
