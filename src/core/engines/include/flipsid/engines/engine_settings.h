// SPDX-License-Identifier: GPL-2.0-or-later
//
// The emulation settings a SID profile carries (DESIGN §2.4, §4.2), independent of
// libsidplayfp's types so that profiles, playlists and the UI don't need its headers.
// engine_factory.h turns them into a libsidplayfp builder and SidConfig.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace flipsid {

enum class Engine {
    ReSidFp, // libresidfp (reSIDfp), libsidplayfp 3.x's engine
    ReSid,   // classic reSID 1.0 through our own builder (resid_builder.h)
    // Antti Lankila's original resid-fp (sidplay2-fp), from libsidplayfp 0.1.1, through our
    // own builder (lankila_builder.h). Takes resid-fp's community filter presets as they are
    // (lankila_presets.h).
    Lankila,
};

enum class Sampling {
    Interpolate, // linear interpolation, no anti-alias filter (JSIDPlay2/DeepSID's choice)
    Resample,    // windowed-sinc resampling
};

enum class ChipModel { Auto, Mos6581, Mos8580 };
enum class ClockMode { Auto, Pal, Ntsc };

// reSIDfp's combined waveforms: how strongly the bits of two waveforms played together pull
// each other down. libresidfp fits each strength to one sampled chip per model; upstream
// found no pattern across revisions (libsidplayfp#97).
enum class CombinedWaveforms : std::uint8_t { Average, Weak, Strong };

// Named sets of one chip model's settings in both engines (chip_presets.h), after the real
// chip they were fitted to. Custom: changed by hand since.
enum class Preset6581 : std::uint8_t { Default, R2Soasc, R3Soasc, R4Soasc, Custom };
enum class Preset8580 : std::uint8_t { Default, R5Soasc, Custom };

// Lankila's resid-fp: the 6581's filter and distortion parameters, with sidplay2.ini's names
// (its [Filter...] sections) in the comments. The defaults are libsidplayfp 0.1.1's builder's,
// used when no preset is given. The cutoff for FC register value fc is
// 1 / (2 pi 470 pF (baseResistance || (minimumFetResistance + offset / steepness^dac(fc)))).
struct Lankila6581 {
    double attenuation = 0.5;               // DistortionRate
    double distortionNonlinearity = 3.3e6;  // DistortionPoint
    double voiceNonlinearity = 1.0;         // VoiceNonlinearity
    double baseResistance = 1.37e6;         // Type3BaseResistance, ohms
    double offset = 1.70e8;                 // Type3Offset, ohms
    double steepness = 1.006;               // Type3Steepness
    double minimumFetResistance = 1.55e4;   // Type3MinimumFETResistance, ohms

    bool operator==(const Lankila6581&) const = default;
};

// Lankila's resid-fp: the 8580's filter, a line: cutoff = k * fc + b Hz.
struct Lankila8580 {
    double k = 5.5;  // Type4K, Hz per FC step
    double b = 20.0; // Type4B, Hz

    bool operator==(const Lankila8580&) const = default;
};

// Which of resid-fp's presets (lankila_presets.h) a model's Lankila values come from: an
// index into that model's table, Default (0) first, or Custom: changed by hand since.
enum class LankilaPreset : std::uint8_t { Default = 0, Custom = 255 };

// The accepted ranges of the Lankila values (isValid()): every preset fits with room to
// spare, and the model stays stable and finite at every corner (engines_lankila_test.cpp
// renders them). From the model's arithmetic (filter.h):
// - The 6581's integrators step by w = 1 / (470 pF x clock x R) a cycle, where R is
//   baseResistance in parallel with minimumFetResistance + the FET's resistance, which large
//   filter states shrink towards 0. Its loop goes unstable above w = 0.76 at any
//   attenuation up to 1.5 and any resonance (simulated 2026-10-06), and at the lower bounds
//   below w is at most 2160 x (1 / 1e5 + 1 / 5e3) = 0.45 (PAL; NTSC is lower).
// - steepness above 1 lowers the cutoff as FC rises from 0; 1 would make FC do nothing. The
//   presets have 1.005..1.0145.
// - voiceNonlinearity is the DACs' bit-weight ratio over 2: 1 is a linear DAC (the 8580's),
//   0.96 the measured 6581. Below 0.9 the bits under each DAC's top bit together outweigh
//   it by over a quarter, which no chip does.
// - The 8580's integrators step by w = 2 pi (k x FC + b) / clock: unstable for any w < 0, so
//   b >= 0, and above w = 0.59 (92 kHz); k = 20 and b = 1000 reach 42 kHz at FC 2047.
struct ValueRange {
    double min;
    double max;
};
struct LankilaRanges6581 {
    ValueRange attenuation{0.1, 1.0};
    ValueRange distortionNonlinearity{1.0e5, 1.0e8};
    ValueRange voiceNonlinearity{0.9, 1.0};
    ValueRange baseResistance{1.0e5, 1.0e7};
    ValueRange offset{1.0e5, 1.0e11};
    ValueRange steepness{1.001, 1.05};
    ValueRange minimumFetResistance{5.0e3, 1.0e5};
};
struct LankilaRanges8580 {
    ValueRange k{0.5, 20.0};
    ValueRange b{0.0, 1000.0};
};
inline constexpr LankilaRanges6581 lankilaRanges6581{};
inline constexpr LankilaRanges8580 lankilaRanges8580{};

// Why a session emulates the chip model or clock it does, which the UI shows next to it
// ("Emulated as"): what the settings and the tune's header made of it together.
enum class ModelOrigin : std::uint8_t {
    Tune,    // Auto, and the tune's header names it
    Forced,  // the settings chose it, whatever the header says
    Unknown, // Auto, and the header doesn't say: 6581 or PAL (SID 2 and 3 copy SID 1)
    Either,  // Auto, and the header says either will do: the same as for Unknown
};

struct EngineSettings {
    Engine engine = Engine::ReSidFp;
    Sampling sampling = Sampling::Resample;
    // reSID only: Interpolate becomes reSID's SAMPLE_FAST (no per-cycle clocking, audible
    // aliasing) and Resample its SAMPLE_RESAMPLE_FASTMEM, as libsidplayfp 2.x did.
    // Takes effect when the chips are next created (sidplayfp::load() or config()).
    bool fastSampling = false;
    // reSID only: high-pass triangular dither of +-1 LSB where the output is rounded to
    // 16 bits (tpdf_dither.h).
    bool dither = false;
    bool filter = true;
    // Auto follows the tune's header, with 6581 and PAL when it doesn't say.
    ChipModel chip = ChipModel::Auto;
    ClockMode clock = ClockMode::Auto;
    // 8580 only: feeds a DC level into EXT IN so volume-register digis are audible, as the
    // common hardware mod does.
    bool digiBoost = false;
    // The presets the per-chip settings below come from. Picking one sets its model's
    // settings for both engines (applyPreset()); changing one of them by hand makes it
    // Custom. The settings are what the engines use, the preset only names them.
    Preset6581 preset6581 = Preset6581::Default;
    Preset8580 preset8580 = Preset8580::Default;
    // reSIDfp only: filter centre frequency, 0..1. On the 6581 0 is dark and 1 bright; on
    // the 8580 it's the other way round, whatever libsidplayfp's header says (measured
    // 2026-09: 13.9 kHz at 0, 7.2 kHz at 0.5 and 0.64 kHz at 1 for FC 1024).
    double filter6581Curve = 0.5;
    double filter8580Curve = 0.5;
    // reSIDfp only. Its builder sets one strength on every chip of a tune, so a tune with
    // a 6581 gets the 6581's on all its chips, and only an all-8580 tune gets the 8580's
    // (combinedWaveformsFor()). One HVSC #85 tune mixes the models.
    CombinedWaveforms combinedWaveforms6581 = CombinedWaveforms::Average;
    CombinedWaveforms combinedWaveforms8580 = CombinedWaveforms::Average;
    // reSID only: filter bias in millivolts, the same numbers as VICE's reSID settings
    // (SidResidFilterBias, SidResid8580FilterBias). Positive values raise the cutoff for
    // a given FC register value. On the 6581 it's added to the cutoff DAC's output (VICE's
    // default is +500 mV); on the 8580 it moves the gate voltage of the filter's
    // integrators (VICE's default is 0).
    double residBias6581 = 0.0;
    double residBias8580 = 0.0;
    // Lankila only: each model's filter values and the preset they come from. Picking a
    // preset sets the values (applyLankilaPreset()); changing one by hand makes it Custom.
    LankilaPreset lankilaPreset6581 = LankilaPreset::Default;
    LankilaPreset lankilaPreset8580 = LankilaPreset::Default;
    Lankila6581 lankila6581;
    Lankila8580 lankila8580;
    // libsidplayfp accepts 8000..192000 Hz.
    std::uint32_t sampleRate = 48000;
    bool stereo = true;

    bool operator==(const EngineSettings&) const = default;
};

inline constexpr std::uint32_t minSampleRate = 8000;
inline constexpr std::uint32_t maxSampleRate = 192000;
// +-millivolts. That covers the whole useful 6581 range: below about -2000 mV the filter
// is closed at every FC value, and at +2500 mV it's open even at FC 0 (14 kHz). From
// +1600 mV reSID's cutoff arithmetic folds back at the top FC values, audibly from about
// +3000 mV (measured 2026-09).
inline constexpr double maxResidBias6581 = 2500.0;
// VICE's range for the 8580 bias. The cutoff moves monotonically over all of it: at
// FC 1024 from 2.9 kHz (-5000 mV) through 10 kHz (0) to 15.4 kHz (+5000 mV).
inline constexpr double maxResidBias8580 = 5000.0;

// What an engine can do, so the UI can hide the settings that have no effect.
struct EngineCaps {
    bool dither;
    bool fastSampling;
    bool bias;
    bool filterCurves;
    bool combinedWaveforms;
    bool lankilaFilter; // Lankila's per-model filter values and presets
};

constexpr std::string_view engineName(Engine engine)
{
    // String literals, so data() is null-terminated (sidbuilder keeps the pointer).
    switch (engine) {
    case Engine::ReSidFp:
        return "reSIDfp";
    case Engine::ReSid:
        return "reSID";
    case Engine::Lankila:
        return "Lankila";
    }
    return "unknown";
}

constexpr EngineCaps engineCaps(Engine engine)
{
    switch (engine) {
    case Engine::ReSidFp:
        // libresidfp rounds to 16 bits inside its resampler and only hands out the
        // rounded samples, and libsidplayfp 3.x has no fast sampling mode for it.
        return {.dither = false,
                .fastSampling = false,
                .bias = false,
                .filterCurves = true,
                .combinedWaveforms = true,
                .lankilaFilter = false};
    case Engine::ReSid:
        return {.dither = true,
                .fastSampling = true,
                .bias = true,
                .filterCurves = false,
                .combinedWaveforms = false,
                .lankilaFilter = false};
    case Engine::Lankila:
        return {.dither = false,
                .fastSampling = false,
                .bias = false,
                .filterCurves = false,
                .combinedWaveforms = false,
                .lankilaFilter = true};
    }
    return {};
}

// Checks the numeric ranges and the enums. On failure returns false and, if why isn't
// null, says which setting is out of range.
bool isValid(const EngineSettings& settings, std::string* why = nullptr);

// The combined waveforms strength reSIDfp gets for a tune whose chips are `chips`
// (Mos6581 or Mos8580 each): the 8580's when they're all 8580s, else the 6581's.
CombinedWaveforms combinedWaveformsFor(const EngineSettings& settings,
                                       std::span<const ChipModel> chips);

// Whether two settings make the same sound, so switching from one to the other is a no-op.
// The sample rate doesn't count: the player renders at the output's rate whatever the
// settings say. Stereo does: it changes how multi-SID tunes are mixed. So do the shared
// presets' names (reSIDfp's and reSID's), although they change nothing by themselves: the
// UI shows the playing session's. Members only another engine uses don't count: a profile
// carries them while A/B plays this engine, and editing them mustn't restart it.
inline bool sameSound(EngineSettings a, const EngineSettings& b)
{
    a.sampleRate = b.sampleRate;
    if (a.engine == b.engine) {
        const EngineCaps caps = engineCaps(a.engine);
        if (!caps.fastSampling) {
            a.fastSampling = b.fastSampling;
        }
        if (!caps.dither) {
            a.dither = b.dither;
        }
        if (!caps.filterCurves) {
            a.filter6581Curve = b.filter6581Curve;
            a.filter8580Curve = b.filter8580Curve;
        }
        if (!caps.combinedWaveforms) {
            a.combinedWaveforms6581 = b.combinedWaveforms6581;
            a.combinedWaveforms8580 = b.combinedWaveforms8580;
        }
        if (!caps.bias) {
            a.residBias6581 = b.residBias6581;
            a.residBias8580 = b.residBias8580;
        }
        if (!caps.lankilaFilter) {
            a.lankilaPreset6581 = b.lankilaPreset6581;
            a.lankilaPreset8580 = b.lankilaPreset8580;
            a.lankila6581 = b.lankila6581;
            a.lankila8580 = b.lankila8580;
        }
    }
    return a == b;
}

} // namespace flipsid
