// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A subtune in a tune's file name (DESIGN §5, #208): "Commando.3.sid" asks for subtune 3.
// Users make "playlists" of copies of one tune this way, one file per subtune, and the
// copies keep the tune's MD5 (the name isn't part of it).

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace flipsid {

// The subtune a file's name asks for (1-based, as the UI shows it), or nullopt when it
// asks for none. The name is the path's last part, after '/' or '\' (either, on every
// platform). It must be "<name>.<N>.sid":
//  - "sid" in any case, and nothing after it ("Tune.3.sid 2" is no match);
//  - N is 1 to 3 ASCII digits, leading zeros allowed ("Commando.03.SID" is 3). PSID tunes
//    have at most 256 subtunes, so a longer number, such as a year in "Tune.2024.sid",
//    isn't taken for one;
//  - <name> isn't empty: "3.sid" is a tune called 3.
// N isn't checked against anything: 0 and 999 come back as they are, for the player to
// pass over (it knows how many subtunes the tune has) and say why.
std::optional<std::uint32_t> subtuneFromFileName(std::string_view path);

} // namespace flipsid
