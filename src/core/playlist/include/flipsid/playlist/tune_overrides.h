// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the user has chosen for a tune everywhere it plays (DESIGN §4.2's tune assignments,
// §4.4 "Overrides", #158): the chip it's played as, or one profile. Known by the tune's
// HVSC MD5, like everything else about a tune. A playlist entry's own choice goes in
// front of it (playlist.h); a song's length everywhere is the user's Songlengths overlay
// (§4.3), not here.
//
// overrides.json in the settings directory:
//   { "schema": 1,
//     "tunes": [ { "md5": "<32 hex digits>", "path": "/MUSICIANS/H/Hubbard_Rob/Commando.sid",
//                  "chip": "8580", "profile": "<id>",
//                  "sids": ["<SID id>"], "subtuneSids": {"3": ["<SID id>"]} } ] }
// "path" is for whoever reads the file. "sids" are the named SIDs it plays on (#315), in
// the tune's SID order, for the whole tune; "subtuneSids" the same for one subtune, which
// wins. A tune that chooses nothing isn't written. Members this version doesn't know are kept, with their tune or at the top.
//
// Thread-safety: none; the app hands the player an immutable copy.

#pragma once

#include <flipsid/library/library_index.h>
#include <flipsid/library/md5.h>
#include <flipsid/settings/json_file.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct TuneOverride {
    std::uint16_t chip = 0; // 6581 or 8580; 0: as the tune's header says
    std::string profile;    // a profile's id; empty: none. It wins over the chip.
    std::string hvscPath;   // where the tune was when this was set; a hint
    // Members this version doesn't know, as compact JSON with sorted keys; empty for none.
    std::string extra;
    // The named SIDs it plays on (#315): ids, in the tune's SID order (DESIGN §7.3 "Named
    // SIDs, per-tune choices and several units"). Kept whether this computer knows them
    // or not.
    std::vector<std::string> sids{};
    std::map<std::uint32_t, std::vector<std::string>> subtuneSids{};

    bool any() const { return chip != 0 || !profile.empty() || !sids.empty() || !subtuneSids.empty(); }
    // The SIDs chosen for `subtune` (1-based): its own, else the whole tune's; null for none.
    const std::vector<std::string>* sidsFor(std::uint32_t subtune) const
    {
        if (const auto it = subtuneSids.find(subtune); it != subtuneSids.end() && !it->second.empty()) {
            return &it->second;
        }
        return sids.empty() ? nullptr : &sids;
    }
    bool operator==(const TuneOverride&) const = default;
};

class TuneOverrides {
public:
    // The tune's, or null when it has none.
    const TuneOverride* find(const library::Md5& md5) const;
    // Sets it; one that chooses nothing (any() is false) takes the tune out.
    void set(const library::Md5& md5, TuneOverride override);
    const std::map<library::Md5, TuneOverride>& tunes() const { return tunes_; }

    bool operator==(const TuneOverrides&) const = default;

private:
    std::map<library::Md5, TuneOverride> tunes_;
};

// An override that changes nothing isn't one (user decision 2026-10-11): a 6581 tune
// "played as a 6581", or a length set to the one it has anyway. These say what a choice is
// measured against; the menus leave such a choice out and the app doesn't store it.
//
// The chip a tune's header asks for when it's one of the two for every SID: 6581 or 8580.
// 0 when it says either or nothing, or its SIDs differ: there a chip is a real choice.
std::uint16_t headerChip(const library::LibraryTune& tune);
// The chip an entry of the tune plays as without a chip of its own: the tune's chip
// everywhere, else its header's. 0 when the tune has a profile everywhere (a chip on the
// entry then plays that chip's default instead, a real change) or the header names none.
std::uint16_t entryBaseChip(std::uint16_t headerChip, const TuneOverride* everywhere);
// The chip to store for a choice: 0 when it's the base's.
inline std::uint16_t chipOverride(std::uint16_t chip, std::uint16_t base)
{
    return chip == base ? std::uint16_t{0} : chip;
}

inline constexpr int tuneOverridesSchemaVersion = 1;

// Reads the document; false, with nothing read, when the text isn't a JSON object. What
// couldn't be used is noted ("tunes[3].md5: ...").
bool parseTuneOverrides(std::string_view json, TuneOverrides& overrides,
                        std::vector<std::string>& notes);
// With `preserve`, top-level members this version doesn't know are carried over, as is a
// newer schema number.
std::string serializeTuneOverrides(const TuneOverrides& overrides, std::string_view preserve = {});

// overrides.json: loaded once, saved whole when it changes.
class TuneOverridesStore {
public:
    using Status = json::FileStatus;

    explicit TuneOverridesStore(std::filesystem::path file);

    const std::filesystem::path& path() const { return path_; }
    // Never fails: without a usable file, none.
    TuneOverrides load(std::vector<std::string>& notes, Status* status = nullptr);
    // Refused after an Unreadable load. On failure returns false with the reason in error.
    bool save(const TuneOverrides& overrides, std::string& error);

private:
    std::filesystem::path path_;
    std::string preserved_;
    bool saveRefused_ = false;
};

} // namespace flipsid
