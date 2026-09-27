// SPDX-License-Identifier: GPL-2.0-or-later
//
// Chip presets (DESIGN §2.4, "Chip presets"): named values for one chip model's own
// settings in both engines, fitted to real chips. Each is named after the one chip SOASC
// recorded for its revision: chips of one revision differ about as much as revisions do,
// so a preset describes that chip, not the revision.
//
// Only per-chip settings go into a preset. reSIDfp's 6581 filter range and old 6581 caps
// are shared by every chip in the process and read while rendering, so they can't be
// part of a session's settings at all.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <array>
#include <optional>
#include <string_view>

namespace flipsid {

// One chip model's own settings: what a preset sets.
struct ChipValues {
    double filterCurve = 0.5; // reSIDfp's filter6581Curve or filter8580Curve
    CombinedWaveforms combinedWaveforms = CombinedWaveforms::Average; // reSIDfp
    double residBias = 0.0; // reSID's residBias6581 or residBias8580, mV

    bool operator==(const ChipValues&) const = default;
};

struct ChipPreset {
    std::string_view name;  // as the UI shows it: "6581R3 (SOASC)"
    std::string_view key;   // flipsid-render's name for it: "r3"
    std::string_view about; // the chip it was fitted to, for a tooltip
    ChipValues values;
};

// In the order the UI offers them, Default first; Custom isn't a preset.
inline constexpr std::array<Preset6581, 4> presets6581{
    Preset6581::Default, Preset6581::R2Soasc, Preset6581::R3Soasc, Preset6581::R4Soasc};
inline constexpr std::array<Preset8580, 2> presets8580{Preset8580::Default, Preset8580::R5Soasc};

// Null for Custom (and anything out of range).
const ChipPreset* chipPreset(Preset6581 preset);
const ChipPreset* chipPreset(Preset8580 preset);

// The preset's name, or "Custom".
std::string_view presetName(Preset6581 preset);
std::string_view presetName(Preset8580 preset);

// By flipsid-render's key ("default", "r2", ..., "r5"), ignoring case.
std::optional<Preset6581> preset6581FromKey(std::string_view key);
std::optional<Preset8580> preset8580FromKey(std::string_view key);

// A model's settings (model is Mos6581 or Mos8580; Auto reads and writes nothing).
ChipValues chipValues(const EngineSettings& settings, ChipModel model);
void setChipValues(EngineSettings& settings, ChipModel model, const ChipValues& values);

// Picks a preset: sets its values for both engines and names it. Custom only renames.
void applyPreset(EngineSettings& settings, Preset6581 preset);
void applyPreset(EngineSettings& settings, Preset8580 preset);

// A hand edit of a model's settings: sets them and, if that changed them, makes the
// model's preset Custom.
void editChipValues(EngineSettings& settings, ChipModel model, const ChipValues& values);

std::string_view combinedWaveformsName(CombinedWaveforms strength); // "average", ...

} // namespace flipsid
