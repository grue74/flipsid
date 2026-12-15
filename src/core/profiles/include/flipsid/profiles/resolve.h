// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Which profile and clock a tune plays with (DESIGN §4.2, "Resolution order"). The
// profile decides the chip; the tune's header only decides which profile a tune gets
// when nothing more specific (a playlist entry, an assignment) picks one. The clock is
// resolved beside the profile: the app's forced clock, else the header's, else the user's
// preferred one. A profile's draft plays instead of it (profile_store.h).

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
    // A JSON object in a profile's own spellings, e.g. {"engine":{"filter":false}};
    // empty for none.
    std::string overrides;
    // The chip the tune is played as (Mos6581 or Mos8580) when no profile is chosen: that
    // chip's default profile, as if the header said so (#158). Auto: the header's.
    ChipModel chip = ChipModel::Auto;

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
    Forced,    // the app's settings force it (Defaults' Clock)
    Tune,      // the header says PAL or NTSC
    Preferred, // the header says neither, or both: the user's preferred clock
};

// The app's settings that decide how a tune plays besides its profile (DESIGN §4.2): they
// were a profile's before #241.
struct PlaybackOptions {
    ClockMode clock = ClockMode::Auto; // forced on every tune; Auto follows the header
    bool stereo = true;                // multi-SID tunes mixed in stereo
    bool dualSid = false;              // 1-SID tunes on two chips at once (dual SID)
    // The second chip's profile; empty, or one that's gone: the other model's default.
    std::string dualSidProfile;

    bool operator==(const PlaybackOptions&) const = default;
};

struct ResolveRequest {
    HeaderModels header;
    PlaybackOptions playback;
    // The more specific choices, null where there's none (assignments come with #158).
    const ProfileChoice* playlistEntry = nullptr;
    const ProfileChoice* subtune = nullptr;
    const ProfileChoice* tune = nullptr;
};

struct ResolvedProfile {
    // What plays: the profile's draft when it has one, with the choice's overrides
    // applied. Its hash keys the loudness cache (DESIGN §4.2, "Loudness").
    Profile profile;
    bool modified = false; // a draft plays
    bool overridden = false;
    ProfileSource source = ProfileSource::UnknownChip;
    ClockMode clock = ClockMode::Pal; // Pal or Ntsc
    ClockSource clockSource = ClockSource::Preferred;
    // What the player plays with: the profile's sound, its chip, the clock as resolved
    // and the stereo mix. A clock that is the header's stays Auto, so libsidplayfp follows
    // the header itself and says so ("from the tune").
    EngineSettings engine;
    // Overrides that couldn't be used ("engine.sampling: expected one of ...").
    std::vector<std::string> notes;
};

// The clock a session gets for a header and the app's forced clock, and why (Pal or Ntsc
// in `clock`); the returned mode is what EngineSettings::clock gets.
ClockMode resolveClock(const HeaderModels& header, ClockMode forced, ClockMode preferred,
                       ClockMode& clock, ClockSource& source);

// A choice whose profile doesn't exist is passed over for the next step, as if it
// weren't there.
ResolvedProfile resolveProfile(const ProfileSet& profiles, const ResolveRequest& request);

// Dual SID's second chip for a session whose first plays `first`'s model (DESIGN §2.4):
// the profile `playback.dualSidProfile`, or the default profile of the other model. Sets
// settings' dualSound and dualChip; nothing when playback.dualSid is off.
const Profile* applyDualSid(EngineSettings& settings, const ProfileSet& profiles,
                            const PlaybackOptions& playback, ChipModel first);

// The profile with `overrides` (a JSON object in a profile's spellings) applied, read the
// way a profile file is: what can't be used is noted and left as the profile has it. The
// id and name stay the profile's. A changed model or engine follows changeModel() and
// switchEngine(), the Engine panel's rules, so an override and a hand edit sound the same.
Profile withOverrides(const Profile& profile, std::string_view overrides,
                      std::vector<std::string>* notes = nullptr);

} // namespace flipsid
