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
};

constexpr std::string_view engineName(Engine engine)
{
    // String literals, so data() is null-terminated (sidbuilder keeps the pointer).
    switch (engine) {
    case Engine::ReSidFp:
        return "reSIDfp";
    case Engine::ReSid:
        return "reSID";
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
                .combinedWaveforms = true};
    case Engine::ReSid:
        return {.dither = true,
                .fastSampling = true,
                .bias = true,
                .filterCurves = false,
                .combinedWaveforms = false};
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
// settings say. Stereo does: it changes how multi-SID tunes are mixed. So do the presets'
// names, although they change nothing by themselves: the UI shows the playing session's.
inline bool sameSound(EngineSettings a, const EngineSettings& b)
{
    a.sampleRate = b.sampleRate;
    return a == b;
}

} // namespace flipsid
