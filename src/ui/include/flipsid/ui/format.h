// SPDX-License-Identifier: GPL-2.0-or-later
//
// Text the player panels show, and parsing what the user types into them. Plain
// functions without ImGui, so they're unit-tested.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/player/player.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::ui {

// "m:ss". Minutes don't roll over into hours ("75:03"), the way HVSC's Songlengths.md5
// writes lengths. Rounds down, so a position shows the second it's in.
std::string formatTime(std::uint64_t ms);

// A time typed for "go to": "1:30", "90" (seconds), "1:30.250", "1:02:03", with spaces
// around it allowed. The first number may be any size; the ones after a colon must be
// below 60. Up to three fraction digits after '.' or ','. Returns milliseconds, or
// nullopt for anything else.
std::optional<std::uint64_t> parseTime(std::string_view text);

// "PSID v2" or "RSID v3" from the header, or the short tag in libsidplayfp's format
// description for other formats ("MUS", "MUS+STR", "PRG").
std::string shortFormatName(const TuneInfo& tune);

std::string_view chipName(TuneInfo::Chip chip);    // "6581", "8580", "either", "unknown"
std::string_view chipName(ChipModel chip);         // "Auto", "6581", "8580"
std::string_view clockName(TuneInfo::Clock clock); // "PAL", "NTSC", "PAL/NTSC", "unknown"
std::string_view clockName(ClockMode clock);       // "Auto", "PAL", "NTSC"
std::string_view samplingName(Sampling sampling);  // "interpolate", "resample"
std::string_view stateName(PlayState state);       // "Playing", ...

// The settings in a line, for the log: "reSID resample, filter on, chip Auto, clock
// Auto", plus whatever is switched on or differs from the defaults and applies to the
// engine: "reSID interpolate fast, dither, filter on, 6581 bias 200 mV, ...".
std::string engineSummary(const EngineSettings& settings);

// The chips a tune's header asks for, e.g. "6581", "8580 + 8580".
std::string headerChips(const TuneInfo& tune);
// The chips being emulated, e.g. "6581", "6581 + 8580".
std::string playingChips(const PlayerSnapshot& snapshot);

// Where a relative seek (-10 s / +10 s) goes: from the target of a seek that hasn't been
// heard yet, so that repeated presses add up, otherwise from the audible position. Never
// before the start of the subtune.
std::uint64_t relativeSeekTarget(std::uint64_t positionMs,
                                 std::optional<std::uint64_t> pendingTargetMs,
                                 std::int64_t deltaMs);

// Time until the audible position reaches its next whole second, which is when the "m:ss"
// display changes (DESIGN §5.1: it updates once a second). 1..1000 ms.
std::uint64_t msUntilNextSecond(std::uint64_t positionMs);

// The volume slider works in decibels; the output takes linear gain.
inline constexpr float minVolumeDb = -40.0f;
inline constexpr float maxVolumeDb = 0.0f;
float gainFromDb(float db);
// Clamped to [minVolumeDb, maxVolumeDb]; zero gain gives minVolumeDb.
float dbFromGain(float gain);

} // namespace flipsid::ui
