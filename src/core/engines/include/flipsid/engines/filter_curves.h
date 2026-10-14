// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the filter curve graphs draw (DESIGN §5, "Filter curves"; #248): real chips'
// measured cutoff curves, the cutoff the Lankila engine's 6581 presets were fitted with,
// and the Lankila filter's frequency response. Plain maths and data, unit-tested.

#pragma once

#include <flipsid/engines/engine_settings.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace flipsid {

struct FcPoint {
    std::uint16_t fc = 0; // 0..2047
    float hz = 0.0f;
};

// One chip's cutoff curve as measured, or one of reSID's own curves (reference) that the
// measurements were plotted against. From assets/fc-curves/ (its README: source, credits).
struct MeasuredCurve {
    std::string_view chip;       // "6581R4AR 3789": as the file names it
    std::string_view measuredBy; // "Trurl"; "reSID 0.16" for a reference
    std::string_view file;       // "Trurl_Ext/6581R4AR_3789.txt"
    ChipModel model = ChipModel::Mos6581;
    bool reference = false;
    std::string_view note;       // "" or a warning: "marked unreliable by its measurer"
    std::string_view presetKey;  // the Lankila preset fitted to it ("" when none)
    std::vector<FcPoint> points; // ascending FC, without the points that failed (0 Hz)
};

// Every curve, in render-all.gnuplot's order, then the rest; parsed on first use. Safe to
// call from any thread.
std::span<const MeasuredCurve> measuredCurves();

// A curve file's points: lines of "<FC> <Hz>" in whole numbers, '#' comments and blank
// lines skipped, as are points of 0 Hz (failed measurements) and FC beyond 2047. Sorted by
// FC.
std::vector<FcPoint> parseFcCurve(std::string_view text);

// A curve's cutoff at `fc`, between its points on a log scale (as the graphs draw it):
// nullopt outside the FC range it was measured over.
std::optional<double> measuredHzAt(std::span<const FcPoint> points, double fc);

// render-all.gnuplot's labels for the families of 6581 curves, at the FC where each
// family crosses 2 kHz.
struct FilterStyleLabel {
    std::string_view text; // "Galway-style"
    double fc;
    double hz;
};
std::span<const FilterStyleLabel> filterStyleLabels();

// The cutoff a Lankila 6581 preset was fitted to the measurements with: the plain
// 1 / (2 pi R C) of the FET network, without the attenuation's sqrt(attenuation) that the
// engine plays (lankilaCutoffHz()).
double lankilaFittedCutoffHz(const Lankila6581& values, unsigned fc);

// The SID filter's mode bits ($D418 bits 4-6).
enum FilterMode : std::uint8_t {
    FilterLowPass = 1,
    FilterBandPass = 2,
    FilterHighPass = 4,
};

// One state of the Lankila filter: its model's values, the FC and resonance registers and
// the mode bits, at a clock.
struct LankilaFilterState {
    ChipModel model = ChipModel::Mos6581; // Mos6581 or Mos8580
    Lankila6581 mos6581;
    Lankila8580 mos8580;
    unsigned fc = 1024;  // 0..2047
    unsigned resonance = 0; // 0..15
    std::uint8_t mode = FilterLowPass;
    double clockHz = 985248.0; // PAL
};

// The filter's gain in dB at `hz` for a quiet signal routed through it, from resid-fp's
// per-cycle difference equations (FilterFP::clock()) solved exactly in the z domain. The
// output volume and the 6581's output distortion are left out, as is the louder signals'
// rise of the 6581's cutoff. No mode bits: the filter's output is silent, -inf. The 6581's
// high-pass is the attenuation lower than its other outputs (-6 dB at 0.5), as resid-fp
// has it.
double lankilaFilterGainDb(const LankilaFilterState& state, double hz);

} // namespace flipsid
