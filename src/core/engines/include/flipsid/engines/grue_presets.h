// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// reSIDfp-grue's chip profiles (DESIGN §2.4, "The reSIDfp-grue engine"): the VICE fork's
// fits of real 6581s (Grue's, Trurl's and Rixa's chips, and their average), each fitted
// with the fork's tools to the chip's recording of a frame-exact SID test program. They
// are VICE's "Resource=value;..." strings, copied by tools/grue_presets/
// update_grue_presets.py into grue_chip_profiles.inc, and mean exactly what they mean in
// VICE: every value a profile doesn't name is the resource's default.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <optional>
#include <span>
#include <string_view>

namespace flipsid {

// One of Grue6581's values: its name in files, VICE's resource, and the resource's range.
struct GrueField {
    std::string_view key;      // in files: "dacRatio"
    std::string_view resource; // VICE's: "SidResid6581DacRatio"
    int Grue6581::*value;
    int min;
    int max;
};

// Every Grue6581 value, in the order of the VICE fork's own table (residfp.cc).
std::span<const GrueField> grueFields6581();

struct GruePresetInfo {
    std::string_view name;     // as the UI shows it: "6581R4AR 3488 (Grue)"
    std::string_view key;      // in files and flipsid-render: "grue-6581r4ar-3488"
    std::string_view viceName; // the fork's: "6581R4AR 3488 grue"
    std::string_view about;    // the chip, for a tooltip
    Grue6581 values;           // a 6581 preset's
    Grue8580 values8580;       // an 8580 preset's
};

// One of Grue8580's values, as GrueField.
struct GrueField8580 {
    std::string_view key;
    std::string_view resource;
    int Grue8580::*value;
    int min;
    int max;
};

// Every Grue8580 value.
std::span<const GrueField8580> grueFields8580();

// Each model's presets in the order the UI offers them (VICE's), Default (the library's own
// values) first. A GruePreset other than Custom is an index into these.
std::span<const GruePresetInfo> gruePresets6581();
std::span<const GruePresetInfo> gruePresets8580();

// Null for Custom and for indexes out of the model's list.
const GruePresetInfo* gruePreset(ChipModel model, GruePreset preset);

// The preset's name, or "Custom"; its key, or "custom". model is Mos6581 or Mos8580.
std::string_view gruePresetName(ChipModel model, GruePreset preset);
std::string_view gruePresetKey(ChipModel model, GruePreset preset);

// By key ("default", "grue-6581r4ar-3488", ...), ignoring case. Not "custom".
std::optional<GruePreset> gruePresetFromKey(ChipModel model, std::string_view key);

// Picks a preset for a model: sets its values and names it. Custom only renames.
void applyGruePreset(GrueSettings& settings, ChipModel model, GruePreset preset);

// VICE's profile text into values: every resource it names (clamped to the resource's
// range, as VICE does), the rest at their defaults. Unknown names are skipped.
Grue6581 parseGrueProfile(std::string_view text);

} // namespace flipsid
