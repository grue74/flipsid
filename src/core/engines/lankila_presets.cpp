// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/engines/lankila_presets.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace flipsid {
namespace {

// The values are copied exactly, as written, from the [Filter...] sections of sidplay2.ini
// in Antti Lankila's resid-fp distribution (github.com/martinpiper/C64Public,
// MusicStudio2/RESID-FP/trunk/sidplay2.ini). JSIDPlay2's jsidplay2.ini has the same numbers
// (checked 2026-10-06). The ini's key names map onto ours as Lankila6581's comments say;
// every 6581 section also has DistortionCFThreshold = 1.5e-4, which the 0.1.1 code doesn't
// have, so it's left out.
//
// The chips' markings in the abouts are from the measurements next to the ini
// (fc-curves/: ZrX-oMs/chips.txt and the comment lines of Trurl's curve files). Date codes
// are MOS's week and year (3488: week 34, 1988). Where a curve file's name gives another
// revision than the ini's section (ZrX's 0384, 1984 and 3684 and Alankila's 3984 are "R2"
// there, Nata's is "r2"), the ini's name is kept, since that's what sidplay2-fp and
// JSIDPlay2 users know them by. Alankila's 3984_1 and _2 are taken to be two chips from a
// third file's name, 6581R2_3984_1_or_2_cwmk4.txt (not verified).
//
// In the ini's order, Default (the builder's own values) first: it already groups them by
// contributor, and it's the order sidplay2-fp's and JSIDPlay2's users have seen them in.
// Files name presets by key, so the order can change without breaking them.

constexpr Lankila6581 v6581(double baseResistance, double offset, double steepness,
                            double minimumFetResistance)
{
    // Every section has DistortionRate 0.50, DistortionPoint 3.3e6 and VoiceNonlinearity
    // 0.96, except Alankila's R4AR 3789, which overrides the last after construction.
    return {.attenuation = 0.50,
            .distortionNonlinearity = 3.3e6,
            .voiceNonlinearity = 0.96,
            .baseResistance = baseResistance,
            .offset = offset,
            .steepness = steepness,
            .minimumFetResistance = minimumFetResistance};
}

constexpr Lankila6581 alankila6581R4AR3789()
{
    Lankila6581 values = v6581(1147036.4394268463, 274228796.97550374, 1.0066634233403395,
                               16125.154840564108);
    values.voiceNonlinearity = 0.9613160610660189;
    return values;
}

constexpr std::array<LankilaPreset6581Info, 23> presets6581{{
    {{"Default", "default", "",
      "libsidplayfp 0.1.1's resid-fp builder's own values, which sidplay2-fp used when no "
      "filter section was given"},
     Lankila6581{}},
    {{"6581R4AR 3789 (Alankila)", "alankila-6581r4ar-3789", "FilterAlankila6581R4AR_3789",
      "Antti Lankila's 6581R4AR, date code 3789 (week 37, 1989). sidplay2.ini's default "
      "6581 filter"},
     alankila6581R4AR3789()},
    {{"6581R3 3984-1 (Alankila)", "alankila-6581r3-3984-1", "FilterAlankila6581R3_3984_1",
      "The first of Antti Lankila's two 6581s with date code 3984 (week 39, 1984)"},
     v6581(1522171.922983084, 21729926.667291082, 1.004994802537475, 14299.149638099827)},
    {{"6581R3 3984-2 (Alankila)", "alankila-6581r3-3984-2", "FilterAlankila6581R3_3984_2",
      "The second of Antti Lankila's two 6581s with date code 3984 (week 39, 1984)"},
     v6581(1613349.4942964897, 67122945.35403329, 1.005727808339829, 15462.006399118263)},
    {{"6581R3 4285 (LordNightmare)", "lordnightmare-6581r3-4285",
      "FilterLordNightmare6581R3_4285",
      "LordNightmare's 6581R3, date code 4285 (week 42, 1985)"},
     v6581(1.55e6, 2.5e8, 1.006, 1.9e4)},
    {{"6581R3 4485 (LordNightmare)", "lordnightmare-6581r3-4485",
      "FilterLordNightmare6581R3_4485",
      "LordNightmare's 6581R3, date code 4485 (week 44, 1985)"},
     v6581(1399768.3253307983, 553018906.8926692, 1.0051493199361266, 11961.908870403166)},
    {{"6581R4 1986S (LordNightmare)", "lordnightmare-6581r4-1986s",
      "FilterLordNightmare6581R4_1986S",
      "LordNightmare's 6581R4, date code 1986 S (week 19, 1986)"},
     v6581(1250736.2235895505, 1521187976.8735676, 1.005543646897986, 8581.78418415723)},
    {{"6581R3 0384 (ZrX)", "zrx-6581r3-0384", "FilterZrX6581R3_0384",
      "ZrX's MOS 6581 0384 KOREA AH513558 (week 3, 1984)"},
     v6581(1.9e6, 8.5e7, 1.0058, 2e4)},
    {{"6581R3 1984 (ZrX)", "zrx-6581r3-1984", "FilterZrX6581R3_1984",
      "ZrX's MOS 6581 1984 KOREA AH115102 (week 19, 1984)"},
     v6581(1.83e6, 2.6e9, 1.0064, 2.5e4)},
    {{"6581R3 3684 (ZrX)", "zrx-6581r3-3684", "FilterZrx6581R3_3684",
      "ZrX's MOS 6581 CBM 3684 TAIWAN GH335554 (week 36, 1984)"},
     v6581(1.65e6, 1.2e10, 1.006, 1e4)},
    {{"6581R3 3985 (ZrX)", "zrx-6581r3-3985", "FilterZrx6581R3_3985",
      "ZrX's MOS 6581R3 3985 KOREA AH383856 (week 39, 1985)"},
     v6581(1.5e6, 1.8e8, 1.0065, 1.8e4)},
    {{"6581R4AR 2286 (ZrX)", "zrx-6581r4ar-2286", "FilterZrx6581R4AR_2286",
      "ZrX's MOS 6581R4AR 2286 S HONG KONG HH205105 HC-30 (week 22, 1986)"},
     v6581(1.3e6, 1.9e8, 1.0066, 1.8e4)},
    {{"6581R3 0784 (Trurl)", "trurl-6581r3-0784", "FilterTrurl6581R3_0784",
      "Trurl's 6581, date code 0784 (week 7, 1984)"},
     v6581(1.3e6, 3.7e8, 1.0066, 1.8e4)},
    {{"6581R3 0486S (Trurl)", "trurl-6581r3-0486s", "FilterTrurl6581R3_0486S",
      "Trurl's 6581R3, date code 0486 S (week 4, 1986)"},
     v6581(1164920.4999651583, 12915042.165290257, 1.0058853753357735, 12914.5661141159)},
    {{"6581R3 3384 (Trurl)", "trurl-6581r3-3384", "FilterTrurl6581R3_3384",
      "Trurl's 6581, date code 3384 (week 33, 1984)"},
     v6581(1.16e6, 9.9e6, 1.0058, 1.48e4)},
    {{"6581R3 4885 (Trurl)", "trurl-6581r3-4885", "FilterTrurl6581R3_4885",
      "Trurl's 6581R3, date code 4885 (week 48, 1985)"},
     v6581(840577.4520801408, 1909158.8633669745, 1.0068865662510837, 14858.140079688419)},
    {{"6581R4AR 3789 (Trurl)", "trurl-6581r4ar-3789", "FilterTrurl6581R4AR_3789",
      "Trurl's CSG 6581R4AR 3789 14 HONG KONG HH342116 HC-30 (week 37, 1989)"},
     v6581(1.08e6, 1.8e6, 1.006, 1.0e4)},
    // Its curve file is named 6581R4AR_4486_unreliable.txt.
    {{"6581R4AR 4486 (Trurl)", "trurl-6581r4ar-4486", "FilterTrurl6581R4AR_4486",
      "Trurl's 6581R4AR, date code 4486 (week 44, 1986). Its measurement is marked "
      "unreliable"},
     v6581(1.1e6, 8e6, 1.0052, 1.7e4)},
    {{"6581R3 2083 (Nata)", "nata-6581r3-2083", "FilterNata6581R3_2083",
      "Nata's 6581, date code 2083 (week 20, 1983)"},
     v6581(1590881.4720854638, 32349044.218055427, 1.005583147929036, 16357.252396224501)},
    {{"6581R4AR 3488 (Grue)", "grue-6581r4ar-3488", "FilterGrue6581R4AR_3488",
      "Grue's 6581R4AR, date code 3488 (week 34, 1988)"},
     v6581(1.45e6, 1.75e8, 1.0055, 1e4)},
    {{"6581 (KruLLo)", "krullo-6581", "FilterKruLLo",
      "KruLLo's 6581; the ini doesn't name its revision or date code"},
     v6581(1585454.0607309118, 97702791.79673694, 1.0053036856077033, 14497.859765307807)},
    {{"6581R3 4885 (Enigma)", "enigma-6581r3-4885", "FilterEnigma6581R3_4885",
      "Enigma's 6581R3, date code 4885 (week 48, 1985)"},
     v6581(1090649.9265298771, 264401456.3944572, 1.0145069244334666, 19890.786352277173)},
    {{"6581R3 1585 (Enigma)", "enigma-6581r3-1585", "FilterEnigma6581R3_1585",
      "Enigma's 6581R3, date code 1585 (week 15, 1985)"},
     v6581(1119380.8539989102, 257709531.3343812, 1.0073881870085593, 20269.79137269368)},
}};

// The 8580 sections have only Type4K and Type4B; sidplay2-fp's builder kept its defaults
// for the rest (voice nonlinearity 1.0), which is what an 8580 gets here too.
constexpr std::array<LankilaPreset8580Info, 3> presets8580{{
    {{"Default", "default", "",
      "libsidplayfp 0.1.1's resid-fp builder's own values, which sidplay2-fp used when no "
      "filter section was given"},
     Lankila8580{}},
    {{"8580R5 1489 (Trurl)", "trurl-8580r5-1489", "FilterTrurl8580R5_1489",
      "Trurl's MOS 8580R5 1489 25 HONG KONG HH112217 HC-30 (week 14, 1989). sidplay2.ini's "
      "default 8580 filter"},
     Lankila8580{.k = 5.7, .b = 20}},
    {{"8580R5 3691 (Trurl)", "trurl-8580r5-3691", "FilterTrurl8580R5_3691",
      "Trurl's C= CSG 8580R4 3691 25 PHILIPPINES NH332G82 HC30 (week 36, 1991), as its "
      "markings read"},
     Lankila8580{.k = 6.55, .b = 20}},
}};

constexpr std::string_view customName = "Custom";
constexpr std::string_view customKey = "custom";

bool sameKey(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    const auto lower = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

// The info of either model's preset, or null.
const LankilaPresetInfo* presetInfo(ChipModel model, LankilaPreset preset)
{
    if (model == ChipModel::Mos8580) {
        const LankilaPreset8580Info* found = lankilaPreset8580(preset);
        return found != nullptr ? &found->info : nullptr;
    }
    const LankilaPreset6581Info* found = lankilaPreset6581(preset);
    return found != nullptr ? &found->info : nullptr;
}

template <typename Table>
std::optional<LankilaPreset> fromKey(const Table& table, std::string_view key)
{
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (sameKey(table[i].info.key, key)) {
            return static_cast<LankilaPreset>(i);
        }
    }
    return std::nullopt;
}

// Custom is the enum's top value, so no table may grow into it.
static_assert(presets6581.size() < static_cast<std::size_t>(LankilaPreset::Custom));
static_assert(presets8580.size() < static_cast<std::size_t>(LankilaPreset::Custom));

} // namespace

std::span<const LankilaPreset6581Info> lankilaPresets6581()
{
    return presets6581;
}

std::span<const LankilaPreset8580Info> lankilaPresets8580()
{
    return presets8580;
}

const LankilaPreset6581Info* lankilaPreset6581(LankilaPreset preset)
{
    const auto index = static_cast<std::size_t>(preset);
    return index < presets6581.size() ? &presets6581[index] : nullptr;
}

const LankilaPreset8580Info* lankilaPreset8580(LankilaPreset preset)
{
    const auto index = static_cast<std::size_t>(preset);
    return index < presets8580.size() ? &presets8580[index] : nullptr;
}

std::string_view lankilaPresetName(ChipModel model, LankilaPreset preset)
{
    const LankilaPresetInfo* info = presetInfo(model, preset);
    return info != nullptr ? info->name : customName;
}

std::string_view lankilaPresetKey(ChipModel model, LankilaPreset preset)
{
    const LankilaPresetInfo* info = presetInfo(model, preset);
    return info != nullptr ? info->key : customKey;
}

std::optional<LankilaPreset> lankilaPresetFromKey(ChipModel model, std::string_view key)
{
    return model == ChipModel::Mos8580 ? fromKey(presets8580, key) : fromKey(presets6581, key);
}

void applyLankilaPreset(LankilaSettings& settings, ChipModel model, LankilaPreset preset)
{
    switch (model) {
    case ChipModel::Mos6581:
        if (const LankilaPreset6581Info* found = lankilaPreset6581(preset)) {
            settings.mos6581 = found->values;
            settings.preset6581 = preset;
        } else {
            // Custom, or an index no table has: the values stay, and nothing names them.
            settings.preset6581 = LankilaPreset::Custom;
        }
        break;
    case ChipModel::Mos8580:
        if (const LankilaPreset8580Info* found = lankilaPreset8580(preset)) {
            settings.mos8580 = found->values;
            settings.preset8580 = preset;
        } else {
            settings.preset8580 = LankilaPreset::Custom;
        }
        break;
    case ChipModel::Auto:
        break;
    }
}

void editLankila6581(LankilaSettings& settings, const Lankila6581& values)
{
    if (values == settings.mos6581) {
        return;
    }
    settings.mos6581 = values;
    settings.preset6581 = LankilaPreset::Custom;
}

void editLankila8580(LankilaSettings& settings, const Lankila8580& values)
{
    if (values == settings.mos8580) {
        return;
    }
    settings.mos8580 = values;
    settings.preset8580 = LankilaPreset::Custom;
}

double lankilaFilterResistance(const Lankila6581& values, unsigned fc)
{
    // SIDFP::kinked_dac(fc, nonlinearity, 11): the FC DAC's bits weigh 2 x nonlinearity
    // times the bit below, normalised so that a linear DAC gives fc itself. The filter gets
    // the voice nonlinearity (SIDFP::set_voice_nonlinearity()).
    constexpr int bits = 11;
    const unsigned x = std::min(fc, (1u << bits) - 1);
    const double nonlinearity = values.voiceNonlinearity;
    double kink = 0.0;
    double weight = 1.0;
    for (int i = 0; i < bits; ++i) {
        if ((x >> i) & 1u) {
            kink += weight;
        }
        weight *= 2.0 * nonlinearity;
    }
    kink = kink / (weight / nonlinearity / nonlinearity) * (1 << bits);

    // FilterFP::set_w0() and type3_w0() at a quiet filter: the FET's resistance is
    // offset / steepness^kink, in series with the minimum, and that in parallel with the
    // base resistance.
    const double fet = values.offset * std::pow(values.steepness, -kink);
    const double dynamic = values.minimumFetResistance + fet;
    return values.baseResistance * dynamic / (values.baseResistance + dynamic);
}

double lankilaCutoffHz(const Lankila6581& values, unsigned fc)
{
    // With the 470 pF capacitors the integrators run at 1 / (2 pi R C). FilterFP::clock()
    // scales the high-pass by the attenuation before it feeds them, so the loop gain is
    // w^2 x attenuation: the filter's natural frequency is sqrt(attenuation) times that
    // (and Q 1/sqrt(attenuation) times _1_div_Q's), which at resonance 0 and the usual 0.5
    // is the low-pass's -3 dB point (a Q of 0.71).
    return std::sqrt(values.attenuation) /
           (2.0 * std::numbers::pi * lankilaFilterResistance(values, fc) * lankilaFilterCapacitance);
}

double lankilaCutoffHz(const Lankila8580& values, unsigned fc)
{
    // FilterFP::type4_w0(): a straight line in Hz.
    return values.k * static_cast<double>(std::min(fc, 2047u)) + values.b;
}

} // namespace flipsid
