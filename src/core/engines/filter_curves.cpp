// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/engines/filter_curves.h>

#include <flipsid/engines/embedded_fc_curves.h>
#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace flipsid {
namespace {

struct CurveSource {
    MeasuredCurve info; // without points
    std::span<const unsigned char> text;
};

// render-all.gnuplot's curves in its order, then the ones it leaves out (Grue's, KruLLo's,
// the 8580s, reSID's 8580). The chips are named as their files name them, which for some
// differs from the preset fitted to them (lankila_presets.cpp says why).
std::vector<MeasuredCurve> parseAll()
{
    using namespace embedded;
    constexpr ChipModel m6581 = ChipModel::Mos6581;
    constexpr ChipModel m8580 = ChipModel::Mos8580;
    const std::array<CurveSource, 24> sources{{
        {{"6581R3 4885", "Trurl", "Trurl_Ext/6581R3_4885.txt", m6581, false, "",
          "trurl-6581r3-4885", {}},
         trurl6581R34885},
        {{"6581R3 0486S", "Trurl", "Trurl_Ext/6581R3_0486S.txt", m6581, false, "",
          "trurl-6581r3-0486s", {}},
         trurl6581R30486S},
        {{"6581R4AR 4486", "Trurl", "Trurl_Ext/6581R4AR_4486_unreliable.txt", m6581, false,
          "Marked unreliable by its measurer.", "trurl-6581r4ar-4486", {}},
         trurl6581R4AR4486},
        {{"6581 (reSID 0.16's curve)", "reSID 0.16", "resid/r2.txt", m6581, true, "",
          "", {}},
         resid6581},
        {{"6581R2 2083", "Nata", "nata/r2.txt", m6581, false, "", "nata-6581r3-2083", {}},
         nata6581R2},
        {{"6581 3384", "Trurl", "Trurl_Ext/6581_3384.txt", m6581, false, "",
          "trurl-6581r3-3384", {}},
         trurl65813384},
        {{"6581R2 3984 (2)", "Alankila", "alankila/6581R2_3984_2.txt", m6581, false, "",
          "alankila-6581r3-3984-2", {}},
         alankila6581R239842},
        {{"6581R2 3984 (1)", "Alankila", "alankila/6581R2_3984_1.txt", m6581, false, "",
          "alankila-6581r3-3984-1", {}},
         alankila6581R239841},
        {{"6581R4AR 2286", "ZrX", "ZrX-oMs/6581R4AR_2286.txt", m6581, false, "",
          "zrx-6581r4ar-2286", {}},
         zrx6581R4AR2286},
        {{"6581R4AR 3789", "Trurl", "Trurl_Ext/6581R4AR_3789.txt", m6581, false, "",
          "trurl-6581r4ar-3789", {}},
         trurl6581R4AR3789},
        {{"6581R3 3985", "ZrX", "ZrX-oMs/6581R3_3985.txt", m6581, false, "",
          "zrx-6581r3-3985", {}},
         zrx6581R33985},
        {{"6581R2 0384", "ZrX", "ZrX-oMs/6581R2_0384.txt", m6581, false, "",
          "zrx-6581r3-0384", {}},
         zrx6581R20384},
        {{"6581 0784", "Trurl", "Trurl_Ext/6581_0784.txt", m6581, false, "",
          "trurl-6581r3-0784", {}},
         trurl65810784},
        {{"6581R4AR 3789", "Alankila", "alankila/6581R4AR_3789.txt", m6581, false, "",
          "alankila-6581r4ar-3789", {}},
         alankila6581R4AR3789},
        {{"6581R3 4285", "Lord Nightmare", "lord_nightmare/r3-4285.txt", m6581, false, "",
          "lordnightmare-6581r3-4285", {}},
         lordNightmare6581R34285},
        {{"6581R3 4485", "Lord Nightmare", "lord_nightmare/r3-6581r3-4485-redone.txt", m6581,
          false, "", "lordnightmare-6581r3-4485", {}},
         lordNightmare6581R34485},
        {{"6581R4 1986S", "Lord Nightmare", "lord_nightmare/r4-1986s.txt", m6581, false, "",
          "lordnightmare-6581r4-1986s", {}},
         lordNightmare6581R41986S},
        {{"6581R2 1984", "ZrX", "ZrX-oMs/6581R2_1984.txt", m6581, false, "",
          "zrx-6581r3-1984", {}},
         zrx6581R21984},
        {{"6581R2 3684", "ZrX", "ZrX-oMs/6581R2_3684.txt", m6581, false, "",
          "zrx-6581r3-3684", {}},
         zrx6581R23684},
        {{"6581R4AR", "Grue", "grue/6581r4ar.txt", m6581, false, "", "grue-6581r4ar-3488", {}},
         grue6581R4AR},
        {{"6581", "KruLLo", "KruLLo/krullo.txt", m6581, false, "", "krullo-6581", {}},
         krullo6581},
        {{"8580R5 1489", "Trurl", "Trurl_Ext/8580R5_1489.txt", m8580, false, "",
          "trurl-8580r5-1489", {}},
         trurl8580R51489},
        {{"8580R5 3691", "Trurl", "Trurl_Ext/8580R5_3691.txt", m8580, false, "",
          "trurl-8580r5-3691", {}},
         trurl8580R53691},
        {{"8580 (reSID 0.16's curve)", "reSID 0.16", "resid/r5.txt", m8580, true, "", "", {}},
         resid8580},
    }};
    std::vector<MeasuredCurve> curves;
    curves.reserve(sources.size());
    for (const CurveSource& source : sources) {
        MeasuredCurve curve = source.info;
        curve.points = parseFcCurve(std::string_view(
            reinterpret_cast<const char*>(source.text.data()), source.text.size()));
        curves.push_back(std::move(curve));
    }
    return curves;
}

std::string_view trimmed(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!text.empty() && space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

std::span<const MeasuredCurve> measuredCurves()
{
    static const std::vector<MeasuredCurve> curves = parseAll();
    return curves;
}

std::vector<FcPoint> parseFcCurve(std::string_view text)
{
    std::vector<FcPoint> points;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = trimmed(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        unsigned fc = 0;
        const char* const last = line.data() + line.size();
        auto [next, error] = std::from_chars(line.data(), last, fc);
        if (error != std::errc{}) {
            continue;
        }
        while (next != last && (*next == ' ' || *next == '\t')) {
            ++next;
        }
        // Every measurement is in whole Hz (and floating-point from_chars needs macOS 26).
        unsigned hz = 0;
        const auto [rest, hzError] = std::from_chars(next, last, hz);
        if (hzError != std::errc{} || rest != last || fc > 2047 || hz == 0) {
            continue;
        }
        points.push_back({static_cast<std::uint16_t>(fc), static_cast<float>(hz)});
    }
    std::ranges::stable_sort(points, {}, &FcPoint::fc);
    return points;
}

std::optional<double> measuredHzAt(std::span<const FcPoint> points, double fc)
{
    if (points.empty() || fc < points.front().fc || fc > points.back().fc) {
        return std::nullopt;
    }
    const auto after = std::ranges::upper_bound(points, fc, {}, [](const FcPoint& point) {
        return static_cast<double>(point.fc);
    });
    if (after == points.end()) {
        return points.back().hz;
    }
    const FcPoint& b = *after;
    const FcPoint& a = *(after - 1);
    const double t = (fc - a.fc) / static_cast<double>(b.fc - a.fc);
    return std::exp(std::lerp(std::log(static_cast<double>(a.hz)), std::log(static_cast<double>(b.hz)), t));
}

std::span<const FilterStyleLabel> filterStyleLabels()
{
    static constexpr FilterStyleLabel labels[] = {
        {"Follin-style", 160.0, 2000.0},  {"Galway-style", 590.0, 2000.0},
        {"Average 6581", 1050.0, 2000.0}, {"Strong filter", 1500.0, 2000.0},
        {"Extreme filter", 1800.0, 2000.0},
    };
    return labels;
}

double lankilaFittedCutoffHz(const Lankila6581& values, unsigned fc)
{
    return 1.0 / (2.0 * std::numbers::pi * lankilaFilterResistance(values, fc) *
                  lankilaFilterCapacitance);
}

double lankilaFilterGainDb(const LankilaFilterState& state, double hz)
{
    using Complex = std::complex<double>;
    const std::uint8_t mode = state.mode & 7u;
    if (mode == 0 || !(state.clockHz > 0.0)) {
        return -std::numeric_limits<double>::infinity();
    }
    // The state is (Vlp, Vbp, Vhp) and each cycle maps it to A x + b Vi
    // (FilterFP::clock()); the output adds the old values of the selected modes, c x. So
    // H(z) = c (zI - A)^-1 b. FilterFP::set_Q()'s _1_div_Q:
    const auto res = static_cast<double>(std::min(state.resonance, 15u));
    double a[3][3];
    double b[3];
    if (state.model == ChipModel::Mos8580) {
        // Vlp += Vbp w; Vbp += Vhp w; Vhp = -Vbp q - Vlp - Vi.
        const double q = 1.0 / (0.707 + res / 15.0);
        const double w = 2.0 * std::numbers::pi * lankilaCutoffHz(state.mos8580, state.fc) /
                         state.clockHz;
        const double rows[3][3] = {{1.0, w, 0.0}, {0.0, 1.0, w}, {-1.0, -(q + w), -q * w}};
        std::copy(&rows[0][0], &rows[0][0] + 9, &a[0][0]);
        b[0] = b[1] = 0.0;
        b[2] = -1.0;
    } else {
        // Vlp -= Vbp w; Vbp -= Vhp w; Vhp = (Vbp q - Vlp - Vi) attenuation.
        const double q = 1.0 / (0.5 + res / 18.0);
        const double w = 1.0 / (lankilaFilterCapacitance * state.clockHz *
                                lankilaFilterResistance(state.mos6581, state.fc));
        const double att = state.mos6581.attenuation;
        const double rows[3][3] = {
            {1.0, -w, 0.0}, {0.0, 1.0, -w}, {-att, att * (q + w), -att * q * w}};
        std::copy(&rows[0][0], &rows[0][0] + 9, &a[0][0]);
        b[0] = b[1] = 0.0;
        b[2] = -att;
    }
    const Complex z = std::polar(1.0, 2.0 * std::numbers::pi * hz / state.clockHz);
    // (zI - A) x = b by Cramer's rule.
    Complex m[3][3];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            m[i][j] = (i == j ? z : Complex(0.0)) - a[i][j];
        }
    }
    const auto det = [](const Complex (&k)[3][3]) {
        return k[0][0] * (k[1][1] * k[2][2] - k[1][2] * k[2][1]) -
               k[0][1] * (k[1][0] * k[2][2] - k[1][2] * k[2][0]) +
               k[0][2] * (k[1][0] * k[2][1] - k[1][1] * k[2][0]);
    };
    const Complex d = det(m);
    Complex out(0.0);
    for (int column = 0; column < 3; ++column) {
        if ((mode & (1u << column)) == 0) {
            continue; // bit 0 is LP = x[0], bit 1 BP = x[1], bit 2 HP = x[2]
        }
        Complex k[3][3];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                k[i][j] = j == column ? Complex(b[i]) : m[i][j];
            }
        }
        out += det(k) / d;
    }
    return 20.0 * std::log10(std::max(std::abs(out), 1e-12));
}

} // namespace flipsid
