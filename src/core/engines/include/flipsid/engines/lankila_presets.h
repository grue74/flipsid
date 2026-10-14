// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// resid-fp's community filter presets (DESIGN §2.4, "The Lankila engine"): sidplay2-fp's
// sidplay2.ini [Filter...] sections by Grue, Trurl, LordNightmare, ZrX, Nata, KruLLo,
// Enigma and Alankila, each fitted to one real chip's measured cutoff curve. They're for
// Antti Lankila's original resid-fp model (Engine::Lankila) and are used as they are.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <optional>
#include <span>
#include <string_view>

namespace flipsid {

struct LankilaPresetInfo {
    std::string_view name;    // as the UI shows it: "6581R4AR 3488 (Grue)"
    std::string_view key;     // in files and flipsid-render: "grue-6581r4ar-3488"
    std::string_view section; // sidplay2.ini's section: "FilterGrue6581R4AR_3488"
    std::string_view about;   // the chip and who measured it, for a tooltip
};

struct LankilaPreset6581Info {
    LankilaPresetInfo info;
    Lankila6581 values;
};

struct LankilaPreset8580Info {
    LankilaPresetInfo info;
    Lankila8580 values;
};

// Each model's presets in the order the UI offers them, Default (the builder's own values,
// LankilaPreset::Default) first. A LankilaPreset other than Custom is an index into these.
std::span<const LankilaPreset6581Info> lankilaPresets6581();
std::span<const LankilaPreset8580Info> lankilaPresets8580();

// Null for Custom and for indexes out of range.
const LankilaPreset6581Info* lankilaPreset6581(LankilaPreset preset);
const LankilaPreset8580Info* lankilaPreset8580(LankilaPreset preset);

// The preset's name, or "Custom". model is Mos6581 or Mos8580.
std::string_view lankilaPresetName(ChipModel model, LankilaPreset preset);
std::string_view lankilaPresetKey(ChipModel model, LankilaPreset preset); // "custom" for Custom

// By key ("default", "grue-6581r4ar-3488", ...), ignoring case. Not "custom".
std::optional<LankilaPreset> lankilaPresetFromKey(ChipModel model, std::string_view key);

// Picks a preset for a model: sets its values and names it. Custom only renames.
void applyLankilaPreset(LankilaSettings& settings, ChipModel model, LankilaPreset preset);

// A hand edit: sets the values and, if that changed them, makes the model's preset Custom.
void editLankila6581(LankilaSettings& settings, const Lankila6581& values);
void editLankila8580(LankilaSettings& settings, const Lankila8580& values);

// The filter's cutoff in Hz for the FC register value fc (0..2047, clamped), as resid-fp
// computes it (filter.h, type3_w0() and type4_w0()), as the filter's natural frequency.
// For the 6581 that includes the attenuation (sqrt(attenuation) times 1 / (2 pi R C)) and
// is the small-signal cutoff: louder signals through the filter lower the FET's
// resistance, which raises it.
// It doesn't depend on the clock. The UI shows it next to the values, so that an edit has
// a number to go by.
double lankilaCutoffHz(const Lankila6581& values, unsigned fc);
double lankilaCutoffHz(const Lankila8580& values, unsigned fc);

// The 6581 filter's resistance in ohms for the FC value fc (0..2047, clamped) at a quiet
// filter, which with lankilaFilterCapacitance sets its integrators' rate.
double lankilaFilterResistance(const Lankila6581& values, unsigned fc);
inline constexpr double lankilaFilterCapacitance = 470e-12; // farads, resid-fp's sidcaps_6581

} // namespace flipsid
