// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Chip presets (DESIGN §2.4, "Chip presets"): named values for one chip model's own
// settings in reSIDfp and in reSID, fitted to real chips. Each is named after the one chip SOASC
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

// What a preset sets for one chip model, in each engine that has it. A profile uses the
// half of its own engine.
struct SoascValues {
    ReSidFpChip residFp;
    ReSidChip resid;

    bool operator==(const SoascValues&) const = default;
};

struct ChipPreset {
    std::string_view name;  // as the UI shows it: "6581R3 (SOASC)"
    std::string_view key;   // in files and flipsid-render: "r3"
    std::string_view about; // the chip it was fitted to, for a tooltip
    SoascValues values;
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

// A model's values (model is Mos6581 or Mos8580; Auto is the 6581).
const ReSidFpChip& chipValues(const ReSidFpSettings& settings, ChipModel model);
const ReSidChip& chipValues(const ReSidSettings& settings, ChipModel model);

// Picks a preset for its model: sets its values for the engine and names it. Custom only
// renames.
void applyPreset(ReSidFpSettings& settings, Preset6581 preset);
void applyPreset(ReSidFpSettings& settings, Preset8580 preset);
void applyPreset(ReSidSettings& settings, Preset6581 preset);
void applyPreset(ReSidSettings& settings, Preset8580 preset);

// A hand edit of a model's values (Mos6581 or Mos8580): sets them and, if that changed
// them, makes the model's preset Custom.
void editChip(ReSidFpSettings& settings, ChipModel model, const ReSidFpChip& values);
void editChip(ReSidSettings& settings, ChipModel model, const ReSidChip& values);

std::string_view combinedWaveformsName(CombinedWaveforms strength); // "average", ...

} // namespace flipsid
