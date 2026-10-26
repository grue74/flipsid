// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the filter curve graphs' data and maths: the measured curves, the Lankila
// presets' fitted cutoff and the Lankila filter's frequency response.

#include <flipsid/engines/filter_curves.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <ostream>
#include <set>
#include <string>
#include <utility>

namespace flipsid {
namespace {

// The frequency where the gain first falls `db` below `reference`, searching up (bisection
// on a log scale between lo and hi).
double frequencyAt(const LankilaFilterState& state, double db, double lo, double hi)
{
    for (int i = 0; i < 60; ++i) {
        const double mid = std::sqrt(lo * hi);
        (lankilaFilterGainDb(state, mid) > db ? lo : hi) = mid;
    }
    return std::sqrt(lo * hi);
}

TEST_CASE("filter curves: a curve file's points")
{
    const std::vector<FcPoint> points = parseFcCurve("# a comment\r\n"
                                                     "8 223\r\n"
                                                     "0 215\n"
                                                     "\n"
                                                     "  16\t242  \n"
                                                     "24 0\n"     // failed: left out
                                                     "#32 250\n"  // commented out
                                                     "4000 999\n" // no such FC
                                                     "40 abc\n"
                                                     "2040 19282");
    REQUIRE(points.size() == 4);
    CHECK(points[0].fc == 0);
    CHECK(points[0].hz == 215.0f);
    CHECK(points[1].fc == 8);
    CHECK(points[2].fc == 16);
    CHECK(points[2].hz == 242.0f);
    CHECK(points[3].fc == 2040);
    CHECK(points[3].hz == 19282.0f);
    CHECK(parseFcCurve("").empty());
}

TEST_CASE("filter curves: a measured cutoff between points")
{
    const std::vector<FcPoint> points{{8, 200.0f}, {16, 800.0f}, {16, 900.0f}, {24, 1000.0f}};
    CHECK(!measuredHzAt(points, 7.9).has_value());
    CHECK(!measuredHzAt(points, 24.1).has_value());
    CHECK(!measuredHzAt({}, 10.0).has_value());
    CHECK(*measuredHzAt(points, 8.0) == doctest::Approx(200.0));
    CHECK(*measuredHzAt(points, 12.0) == doctest::Approx(400.0)); // halfway on a log scale
    CHECK(*measuredHzAt(points, 24.0) == doctest::Approx(1000.0));
    // A twice-measured FC: from the second reading on.
    CHECK(*measuredHzAt(points, 16.0) == doctest::Approx(900.0));
}

TEST_CASE("filter curves: every measured curve is there and plausible")
{
    const auto curves = measuredCurves();
    CHECK(curves.size() == 24);
    std::set<std::string> files;
    int mos8580 = 0;
    for (const MeasuredCurve& curve : curves) {
        CAPTURE(curve.file);
        CHECK(files.insert(std::string(curve.file)).second);
        CHECK(curve.points.size() >= 15);
        CHECK(!curve.measuredBy.empty());
        mos8580 += curve.model == ChipModel::Mos8580 ? 1 : 0;
        for (std::size_t i = 0; i < curve.points.size(); ++i) {
            CHECK(curve.points[i].hz >= 100.0f);
            CHECK(curve.points[i].hz <= 30000.0f);
            if (i > 0) {
                // Trurl's 8580R5 3691 measured some FCs twice.
                CHECK(curve.points[i].fc >= curve.points[i - 1].fc);
            }
        }
        // Each fitted preset exists for the curve's model.
        if (!curve.presetKey.empty()) {
            CHECK(lankilaPresetFromKey(curve.model, curve.presetKey).has_value());
        }
        CHECK(curve.reference == curve.presetKey.empty());
    }
    CHECK(mos8580 == 3);
}

TEST_CASE("filter curves: the presets' fitted cutoff is the played one without sqrt(attenuation)")
{
    const Lankila6581 values;
    for (const unsigned fc : {0u, 256u, 1024u, 2047u}) {
        CHECK(lankilaCutoffHz(values, fc) ==
              doctest::Approx(lankilaFittedCutoffHz(values, fc) * std::sqrt(values.attenuation)));
    }
}

TEST_CASE("filter curves: the Lankila 6581 low-pass is -3 dB at the played cutoff")
{
    LankilaFilterState state;
    state.model = ChipModel::Mos6581;
    // Q 0.71 at resonance 0 and attenuation 0.5: Butterworth, -3 dB at the natural
    // frequency, the formula's. That's the continuous-time filter: the per-cycle loop puts
    // it a little higher as the cutoff nears the clock (+3.5 % at 7.5 kHz).
    for (const auto& [fc, tolerance] : {std::pair{256u, 0.005}, {1024u, 0.01}, {1536u, 0.05}}) {
        CAPTURE(fc);
        state.fc = fc;
        CHECK(lankilaFilterGainDb(state, 10.0) == doctest::Approx(0.0).epsilon(0.001));
        const double cutoff = lankilaCutoffHz(state.mos6581, fc);
        CHECK(frequencyAt(state, -3.0103, 10.0, 100000.0) ==
              doctest::Approx(cutoff).epsilon(tolerance));
    }
}

TEST_CASE("filter curves: the Lankila 8580 low-pass is -3 dB at k FC + b")
{
    LankilaFilterState state;
    state.model = ChipModel::Mos8580;
    for (const auto& [fc, tolerance] : {std::pair{256u, 0.01}, {1024u, 0.04}}) {
        CAPTURE(fc);
        state.fc = fc;
        const double cutoff = lankilaCutoffHz(state.mos8580, fc);
        CHECK(frequencyAt(state, -3.0103, 10.0, 100000.0) ==
              doctest::Approx(cutoff).epsilon(tolerance));
    }
}

// FilterFP::clock()'s loop, run on a sine: the peak of the output once it has settled, in
// dB. The ground truth lankilaFilterGainDb() solves for.
double simulatedGainDb(const LankilaFilterState& state, double hz)
{
    const bool mos8580 = state.model == ChipModel::Mos8580;
    const double res = state.resonance;
    const double q = mos8580 ? 1.0 / (0.707 + res / 15.0) : 1.0 / (0.5 + res / 18.0);
    const double w = mos8580 ? 2.0 * std::numbers::pi * lankilaCutoffHz(state.mos8580, state.fc) /
                                   state.clockHz
                             : 1.0 / (lankilaFilterCapacitance * state.clockHz *
                                      lankilaFilterResistance(state.mos6581, state.fc));
    const double att = state.mos6581.attenuation;
    double lp = 0.0;
    double bp = 0.0;
    double hp = 0.0;
    double peak = 0.0;
    const auto cycles = static_cast<long>(state.clockHz / hz * 200.0);
    for (long i = 0; i < cycles; ++i) {
        const double in = std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) /
                                   state.clockHz);
        const double out = ((state.mode & FilterLowPass) ? lp : 0.0) +
                           ((state.mode & FilterBandPass) ? bp : 0.0) +
                           ((state.mode & FilterHighPass) ? hp : 0.0);
        if (mos8580) {
            lp += bp * w;
            bp += hp * w;
            hp = -bp * q - lp - in;
        } else {
            lp -= bp * w;
            bp -= hp * w;
            hp = (bp * q - lp - in) * att;
        }
        if (i > cycles * 3 / 4) {
            peak = std::max(peak, std::abs(out));
        }
    }
    return 20.0 * std::log10(peak);
}

TEST_CASE("filter curves: the response is what resid-fp's loop does to a sine")
{
    LankilaFilterState state;
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        state.model = model;
        for (const std::uint8_t mode : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{4},
                                        std::uint8_t{5}, std::uint8_t{7}}) {
            state.mode = mode;
            state.resonance = mode == 2 ? 15u : 4u;
            for (const double hz : {300.0, 2000.0, 9000.0}) {
                CAPTURE(static_cast<int>(model));
                CAPTURE(static_cast<int>(mode));
                CAPTURE(hz);
                // The peak of a sampled sine reads up to a hair low.
                CHECK(lankilaFilterGainDb(state, hz) ==
                      doctest::Approx(simulatedGainDb(state, hz)).epsilon(0.002).scale(1.0));
            }
        }
    }
}

TEST_CASE("filter curves: the modes, resonance and silence")
{
    LankilaFilterState state;
    state.fc = 1024;
    const double cutoff = lankilaCutoffHz(state.mos6581, state.fc);

    state.mode = 0;
    CHECK(std::isinf(lankilaFilterGainDb(state, 1000.0)));

    // The 6581's high-pass passes high frequencies at the attenuation (-6 dB at 0.5) and
    // stops low ones.
    state.mode = FilterHighPass;
    CHECK(lankilaFilterGainDb(state, 40000.0) ==
          doctest::Approx(20.0 * std::log10(state.mos6581.attenuation)).epsilon(0.05));
    CHECK(lankilaFilterGainDb(state, cutoff / 20.0) < -40.0);

    // The band-pass peaks near the cutoff and falls away on both sides.
    state.mode = FilterBandPass;
    const double peak = lankilaFilterGainDb(state, cutoff);
    CHECK(peak > lankilaFilterGainDb(state, cutoff / 8.0) + 12.0);
    CHECK(peak > lankilaFilterGainDb(state, cutoff * 8.0) + 12.0);

    // Resonance raises the low-pass at the cutoff.
    state.mode = FilterLowPass;
    const double flat = lankilaFilterGainDb(state, cutoff);
    state.resonance = 15;
    CHECK(lankilaFilterGainDb(state, cutoff) > flat + 6.0);

    // LP + HP makes a notch.
    state.resonance = 0;
    state.mode = FilterLowPass | FilterHighPass;
    CHECK(lankilaFilterGainDb(state, cutoff) < lankilaFilterGainDb(state, cutoff / 10.0) - 3.0);
}

TEST_CASE("filter curves: the style labels sit on the 6581 range")
{
    double fc = -1.0;
    for (const FilterStyleLabel& label : filterStyleLabels()) {
        CHECK(label.fc > fc);
        fc = label.fc;
        CHECK(label.hz == 2000.0);
    }
    CHECK(filterStyleLabels().size() == 5);
}

} // namespace
} // namespace flipsid
