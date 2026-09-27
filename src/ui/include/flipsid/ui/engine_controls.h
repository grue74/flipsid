// SPDX-License-Identifier: GPL-2.0-or-later
//
// Which emulation settings the Engine panel offers. Only what the selected engine can do
// is shown (EngineCaps), so the basic player stays simple (CLAUDE.md: advanced settings
// stay out of the way): the chip presets are offered in both engines, and the settings
// they're made of sit under "Advanced". Plain logic, unit-tested.

#pragma once

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>

#include <span>

namespace flipsid::ui {

struct EngineControls {
    // Shown at all.
    bool fastSampling = false; // reSID
    bool dither = false;       // reSID
    bool filterCurves = false;      // reSIDfp's 6581 and 8580 filter curves
    bool combinedWaveforms = false; // reSIDfp's, per model
    bool filterBias = false;        // reSID's 6581 and 8580 filter biases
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

// The A/B toggle: the other engine with everything else kept, so settings only one engine
// has survive a round trip.
EngineSettings toggledEngine(EngineSettings settings);

// A slider's value for one of a model's settings (a curve or a bias; the slider works in
// float). A hand edit, so it makes the model's preset Custom, but only when the value
// moved: a preset's 0.37, which a float can't hold, mustn't become an edit just by being
// drawn. Returns whether the settings changed.
bool applySliderValue(EngineSettings& settings, ChipModel model, double ChipValues::*field,
                      float value);

} // namespace flipsid::ui
