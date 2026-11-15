// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Text the player panels show, and parsing what the user types into them. Plain
// functions without ImGui, so they're unit-tested.

#pragma once

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/player/player.h>
#include <flipsid/profiles/resolve.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace flipsid::ui {

// What the file manager's "show this file" and "open this folder", and the trash, are
// called on each platform.
#if defined(__APPLE__)
inline constexpr const char* revealLabel = "Reveal in Finder";
inline constexpr const char* openFolderLabel = "Open in Finder";
inline constexpr const char* trashName = "Trash";
#elif defined(_WIN32)
inline constexpr const char* revealLabel = "Show in Explorer";
inline constexpr const char* openFolderLabel = "Open in Explorer";
inline constexpr const char* trashName = "Recycle Bin";
#else
inline constexpr const char* revealLabel = "Show in File Manager";
inline constexpr const char* openFolderLabel = "Open in File Manager";
inline constexpr const char* trashName = "Trash";
#endif

// "m:ss". Minutes don't roll over into hours ("75:03"), the way HVSC's Songlengths.md5
// writes lengths. Rounds down, so a position shows the second it's in.
std::string formatTime(std::uint64_t ms);

// A long duration, a playlist's length (#348): from the biggest unit that applies down to
// seconds, every one given ("1 d 0 h 0 min 5 s", "13 min 5 s", "45 s", "0 s"). A month
// is 30 days and a year 365: a duration has no calendar. Rounds down.
std::string formatDuration(std::uint64_t ms);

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
// Auto", plus whatever is switched on or differs from the defaults: "reSID interpolate
// fast, dither, filter on, 6581R3 (SOASC), 6581 bias 700 mV, chip 6581, clock PAL, mono".
// For a forced chip only its model's presets and values; for Auto both. A preset other
// than Default is named ("8580 custom" when edited by hand). Lankila names its own presets,
// and spells out a custom model's values. reSID's passband, resampler gain and external
// filter and reSIDfp's experimental values appear only when changed ("passband 15000 Hz",
// "no external filter", "DAC leakage 0.50").
std::string engineSummary(const EngineSettings& settings);

// A profile's sound in a line, as engineSummary() says it for the profile's model, without
// the chip and clock: "reSIDfp resample, filter on, 6581R3 (SOASC)".
std::string soundSummary(const SidSound& sound, ChipModel model);

// A chip model with its preset from the sound's engine: "6581" for Default,
// "6581R3 (SOASC)", "6581 custom"; with Lankila, its own preset: "6581R4AR 3488 (Grue)".
// model is Mos6581 or Mos8580.
std::string chipWithPreset(const SidSound& sound, ChipModel model);

// The values of a model that the engine uses: "curve 0.60, average combined waveforms"
// (reSIDfp), "bias +700 mV" (reSID). Lankila's: lankilaValuesText().
std::string chipValuesText(const ReSidFpChip& values);
std::string chipValuesText(const ReSidChip& values);

// A number as short as it stays exact to six digits, exponents as sidplay2.ini writes
// them: "0.5", "3.3e6", "1.0055", "1.2e10".
std::string compactNumber(double value);

// Lankila's values for a model, in sidplay2.ini's order and groups: "distortion 0.5 / 3.3e6,
// voice nonlinearity 0.96, Type3 1.45e6 / 1.75e8 / 1.0055 / 10000"; "Type4 k 5.5, b 20".
std::string lankilaValuesText(const Lankila6581& values);
std::string lankilaValuesText(const Lankila8580& values);

// A frequency, three digits: "249 Hz", "2.84 kHz", "21.0 kHz".
std::string cutoffText(double hz);

// Where Lankila's filter cuts off for a model at the FC values the Engine panel shows
// (lankilaCutoffHz()): "176 Hz, 793 Hz, 14.8 kHz". model is Mos6581 or Mos8580.
inline constexpr unsigned lankilaCutoffFcs[] = {0, 1024, 2047};
std::string lankilaCutoffsText(const LankilaSettings& settings, ChipModel model);

// The chips a tune's header asks for, e.g. "6581", "8580 + 8580".
std::string headerChips(const TuneInfo& tune);
// The chips being emulated, e.g. "6581", "6581 + 8580".
std::string playingChips(const PlayerSnapshot& snapshot);

// "48 kHz", "44.1 kHz", "22.05 kHz": no trailing zeros, nothing rounded.
std::string sampleRateText(std::uint32_t rate);

// Why a chip or the clock is emulated as it is: "from the tune", "forced", "default; the
// tune says unknown", "default; the tune says either" (a clock: "PAL/NTSC"). SID 2 and 3
// copy SID 1's model where their header doesn't say: "as SID 1; ...". chip is the SID's
// index; the clock has none.
std::string chipOriginText(ModelOrigin origin, std::uint32_t chip);
std::string clockOriginText(ModelOrigin origin);

// The SID profile what plays was resolved to (resolve.h), and the profile it's compared
// with (the Engine panel's "Compare with", DESIGN §4.2), which is heard instead.
struct PlayingProfile {
    std::string_view id; // empty: none known (nothing heard yet, or no profiles)
    std::string_view name;
    ProfileSource source = ProfileSource::UnknownChip;
    ClockSource clockSource = ClockSource::Preferred;
    bool modified = false; // its draft plays (not saved)
    // While comparing, the profile heard instead; empty when not comparing.
    std::string_view comparingId;
    std::string_view comparingName;
    bool comparingModified = false;
};

// Where a tune's profile came from: "the default for 6581 tunes", "the default for an
// unknown chip", "the tune's"... The tune's header says which chip it was picked for.
std::string profileSourceText(ProfileSource source, const TuneInfo* tune);
// Where the clock came from: "forced (Defaults)", "from the tune", "default; the tune says
// unknown" (or "PAL/NTSC").
std::string clockSourceText(ClockSource source, const TuneInfo* tune);

// Whether the lists mark what plays (▶ and the playing colour): while it plays or is
// paused, not once it has stopped, by Stop or at the end of the playlist.
inline bool marksPlaying(const PlayerSnapshot& player)
{
    return player.state == PlayState::Playing || player.state == PlayState::Paused;
}

// What the audible session emulates and why, in a line (the log, and the status bar's
// tooltip): "reSIDfp, resample · 6581 (from the tune) · PAL (from the tune) · 44.1 kHz".
// Each chip shows with its preset ("6581R3 (SOASC) (from the tune)", chipWithPreset()).
// Chips with the same reason share it ("8580 + 8580 (forced)"); a filter switched off
// and a digi boost that applies are mentioned. With a profile, the reasons are the
// profile's: its chip ("the profile's") and the clock's source. Empty until the
// snapshot's tune has been heard (a new one's header would otherwise show with the last
// tune's chips).
std::string emulatedAs(const PlayerSnapshot& snapshot, const PlayingProfile& profile = {});

// The emulation's item on the status bar (DESIGN §5, #333): the profile's name, with
// "(modified)" for a draft, or the compared profile's while comparing; and the details for
// its tooltip, one per line (the chips, the clock, the engine and why). Before a tune is
// heard, and without a profile, the engine.
struct PlayingStatus {
    std::string line;
    std::string details;
};
PlayingStatus playingStatus(const PlayerSnapshot& snapshot, const PlayingProfile& profile);

// An active Ultimate's item on the status bar: its name, and its state when that isn't
// "it plays" ("U64 Elite: sending"). `state` is the Output tab row's ("Playing",
// "Failed", ...), `message` its error or skip reason. Which of the device's SIDs play
// isn't known to flipSID, and the tooltip says so.
struct StatusItem {
    std::string text;
    std::string tooltip;
};
StatusItem ultimateStatusItem(std::string_view name, std::string_view state,
                              std::string_view message, std::uint32_t tuneSids);

// Where a relative seek (-10 s / +10 s) goes: from the target of a seek that hasn't been
// heard yet, so that repeated presses add up, otherwise from the audible position. Never
// before the start of the subtune.
std::uint64_t relativeSeekTarget(std::uint64_t positionMs,
                                 std::optional<std::uint64_t> pendingTargetMs,
                                 std::int64_t deltaMs);

// Where a subtune's length comes from, for a tooltip: "from HVSC's Songlengths.md5",
// "the default length: Songlengths.md5 doesn't have this tune"; "" for None.
std::string lengthSourceText(LengthSource source);

// What Now Playing says after "3 / 19" when the file name picked the subtune (#208): a
// dim note and its tooltip, both empty unless `subtune` is the one the load started with.
// "(from the file name)" for the file name's subtune; "(not the file name's 30)" for the
// start subtune played instead of one the tune hasn't got.
struct SubtuneNote {
    std::string note;
    std::string tooltip;
};
SubtuneNote fileNameSubtuneNote(const TuneInfo& tune, std::uint32_t subtune);

// Time until the audible position reaches its next whole second, which is when the "m:ss"
// display changes (DESIGN §5.1: it updates once a second). 1..1000 ms.
std::uint64_t msUntilNextSecond(std::uint64_t positionMs);

// The volume is shown as 0–100 % (#452); the output takes linear gain. 100 % is 0 dB and
// the law is square (gain = (p/100)²), so 50 % is about -12 dB: about half as loud.
int percentFromGain(float gain);  // 0..100
float gainFromPercent(int percent); // 0 at 0 %, 1 at 100 %
// Decibels, for the tooltip and the mixer faders.
inline constexpr float minVolumeDb = -40.0f;
inline constexpr float maxVolumeDb = 0.0f;
float gainFromDb(float db);
// Clamped to [minVolumeDb, maxVolumeDb]; zero gain gives minVolumeDb.
float dbFromGain(float gain);

} // namespace flipsid::ui
