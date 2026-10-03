// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which profile and clock a tune plays with (DESIGN §4.2, "Resolution order"). The
// profile decides the chip; the tune's header only decides which profile a tune gets
// when nothing more specific (a playlist entry, an assignment) picks one. The clock is
// resolved beside the profile: the profile's forced clock, else the header's, else the
// user's preferred one.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/profiles/profile.h>
#include <flipsid/profiles/profile_store.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

// What a tune's header says: SID 1's chip and the clock, Auto when it says neither (or
// either, or both).
struct HeaderModels {
    ChipModel chip = ChipModel::Auto;
    ClockMode clock = ClockMode::Auto;

    bool operator==(const HeaderModels&) const = default;
};

// A profile picked for a playlist entry or a tune, with a few settings changed on top
// of it.
struct ProfileChoice {
    std::string profileId;
    // A JSON object in a profile's own spellings, e.g. {"engine":{"clock":"ntsc"}}; empty
    // for none.
    std::string overrides;

    bool operator==(const ProfileChoice&) const = default;
};

// Where the profile came from, steps 1 to 5 of the resolution.
enum class ProfileSource : std::uint8_t {
    PlaylistEntry,
    Subtune,   // an assignment for (md5, subtune)
    Tune,      // an assignment for the md5
    TuneChip,  // the header says 6581 or 8580: that chip's default
    UnknownChip, // the header says neither, or either: the global default
};

enum class ClockSource : std::uint8_t {
    Profile,   // the profile forces it
    Tune,      // the header says PAL or NTSC
    Preferred, // the header says neither, or both: the user's preferred clock
};

struct ResolveRequest {
    HeaderModels header;
    // The more specific choices, null where there's none (assignments come with #158).
    const ProfileChoice* playlistEntry = nullptr;
    const ProfileChoice* subtune = nullptr;
    const ProfileChoice* tune = nullptr;
};

struct ResolvedProfile {
    Profile profile; // with the choice's overrides applied
    bool overridden = false;
    ProfileSource source = ProfileSource::UnknownChip;
    ClockMode clock = ClockMode::Pal; // Pal or Ntsc
    ClockSource clockSource = ClockSource::Preferred;
    // What the player plays with: the profile's settings, its chip, and the clock as
    // resolved. A clock that is the header's stays Auto, so libsidplayfp follows the
    // header itself and says so ("from the tune").
    EngineSettings engine;
    // Overrides that couldn't be used ("engine.clock: expected one of ...").
    std::vector<std::string> notes;
};

// A choice whose profile doesn't exist is passed over for the next step, as if it
// weren't there.
ResolvedProfile resolveProfile(const ProfileSet& profiles, const ResolveRequest& request);

// The profile with `overrides` (a JSON object in a profile's spellings) applied, read the
// way a profile file is: what can't be used is noted and left as the profile has it. The
// id and name stay the profile's.
Profile withOverrides(const Profile& profile, std::string_view overrides,
                      std::vector<std::string>* notes = nullptr);

} // namespace flipsid
