// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which emulation settings the Engine panel offers. Only what the selected engine can do
// is shown (EngineCaps), so the basic player stays simple (CLAUDE.md: advanced settings
// stay out of the way): the chip presets are offered in both engines, and the settings
// they're made of sit under "Advanced". Plain logic, unit-tested.

#pragma once

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>

#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace flipsid::ui {

struct EngineControls {
    // Shown at all.
    bool fastSampling = false; // reSID
    bool dither = false;       // reSID
    bool filterCurves = false;      // reSIDfp's 6581 and 8580 filter curves
    bool combinedWaveforms = false; // reSIDfp's, per model
    bool filterBias = false;        // reSID's 6581 and 8580 filter biases
    // Lankila's own presets instead of the SOASC ones, and its filter values under Advanced.
    bool lankilaFilter = false;
    // The filter curves and biases only change anything with the filter on; they're
    // greyed out without it.
    bool filterTuning = false;
    // Whether the chip-specific settings (presets included) apply to what plays: with
    // chip Auto, to the chips the tune uses (both when nothing plays), otherwise to the
    // forced chip. The panel notes "not used by this tune" instead of hiding them.
    bool uses6581 = true;
    bool uses8580 = true;
};

// `playing` is the chips being emulated now (PlayerSnapshot::chips up to sidCount); empty
// when nothing plays.
EngineControls engineControls(const EngineSettings& settings, std::span<const ChipModel> playing);

// Every engine, in the order the Engine panel offers them.
inline constexpr std::array<Engine, 3> allEngines{Engine::ReSidFp, Engine::ReSid, Engine::Lankila};

// A/B (DESIGN §4.2): the engines a profile with `engine` can be compared with, in the
// panel's order. A comparison only swaps the engine; everything else is the profile's.
std::array<Engine, 2> compareEngines(Engine engine);

// The A/B shortcut (the debug action): not comparing, compare with the first of
// compareEngines(); comparing, back to the profile's engine (nullopt).
std::optional<Engine> toggledCompare(Engine profileEngine, std::optional<Engine> comparing);

// One of Lankila's filter values as the Engine panel's Advanced section edits it: typed
// into a field, checked against its range when the field is left.
template <typename Values>
struct LankilaField {
    const char* id;             // the field's ImGui id
    std::string_view label;     // the row's label: "Base resistance"
    std::string_view iniName;   // sidplay2.ini's key: "Type3BaseResistance"
    std::string_view unit;      // shown after the field: "ohm" (the fonts have no Greek), "Hz", or none
    std::string_view help;      // what it does, for the tooltip
    const char* format;         // printf format for the field; shows every preset exactly
    double Values::*value;
    ValueRange range;
};
std::span<const LankilaField<Lankila6581>> lankilaFields6581();
std::span<const LankilaField<Lankila8580>> lankilaFields8580();

// A value typed into a field: clamped to its range (a typed number can be anything), and
// set as a hand edit (editLankila6581/8580()), so that model's preset becomes Custom when
// the value changed. Not a number, or the current value as the field's format shows it
// (what ImGui hands back when the field is left untouched): ignored. Returns whether the
// settings changed.
bool commitLankilaValue(EngineSettings& settings, const LankilaField<Lankila6581>& field,
                        double typed);
bool commitLankilaValue(EngineSettings& settings, const LankilaField<Lankila8580>& field,
                        double typed);

// Who measured the chip a Lankila preset is fitted to, from its name: "Grue" for
// "6581R4AR 3488 (Grue)"; empty for Default. The preset list groups by it.
std::string_view lankilaContributor(std::string_view presetName);

// A slider's value for one of a model's settings (a curve or a bias; the slider works in
// float). A hand edit, so it makes the model's preset Custom, but only when the value
// moved: a preset's 0.37, which a float can't hold, mustn't become an edit just by being
// drawn. Returns whether the settings changed.
bool applySliderValue(EngineSettings& settings, ChipModel model, double ChipValues::*field,
                      float value);

} // namespace flipsid::ui
