// SPDX-License-Identifier: GPL-2.0-or-later
//
// The C64's KERNAL, BASIC and character ROMs (DESIGN §4.6). libsidplayfp plays most tunes
// without them, with a minimal KERNAL of its own, but BASIC tunes need the real BASIC and
// KERNAL, and a few RSIDs call into the KERNAL. They're copyrighted, so flipSID never ships
// them: the user points it at a folder, usually VICE's.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct C64Rom {
    std::vector<std::uint8_t> data; // empty when there's none
    std::string file;               // UTF-8 path it was read from
    // libsidplayfp's name for the image by its MD5: "C64 KERNAL third revision",
    // "C64 BASIC V2", ...; "Unknown Rom" for an image it doesn't know (still used).
    std::string description;

    bool present() const { return !data.empty(); }
};

struct C64Roms {
    std::string directory; // UTF-8, as given
    C64Rom kernal;
    C64Rom basic;
    C64Rom chargen;
    // Why a ROM is missing: files found but not usable (wrong size, unreadable), a folder
    // that isn't there. Empty when all three were found.
    std::vector<std::string> problems;

    bool any() const { return kernal.present() || basic.present() || chargen.present(); }
};

// Which ROMs a session was given (SessionInfo, PlayerSnapshot).
struct RomsInUse {
    bool kernal = false;
    bool basic = false;
    bool chargen = false;

    bool any() const { return kernal || basic || chargen; }
    bool operator==(const RomsInUse&) const = default;
};

inline constexpr std::size_t kernalRomSize = 8192;
inline constexpr std::size_t basicRomSize = 8192;
inline constexpr std::size_t chargenRomSize = 4096;

// Finds and reads the ROMs in `directory` (UTF-8): in its C64/ subfolder (VICE's data
// folder) or in the folder itself. Names are matched ignoring case, preferring the C64's
// own revisions: VICE 3.6+'s kernal-901227-03.bin, basic-901226-01.bin and
// chargen-901225-01.bin, then the older revisions, VICE's old names (kernal, basic,
// chargen), the same with .bin or .rom, and bare part numbers (901227-03.bin). A file of
// the wrong size is skipped for the next candidate. Reads files, so call it on a worker
// thread; allocates.
C64Roms loadC64Roms(std::string_view directory);

// "KERNAL, BASIC and CHARGEN", "KERNAL and BASIC", "none": for the log and the UI.
std::string romsText(const RomsInUse& roms);

} // namespace flipsid
