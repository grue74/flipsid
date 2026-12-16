// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The emulation settings a SID profile carries (DESIGN §2.4, §4.2), independent of
// libsidplayfp's types so that profiles, playlists and the UI don't need its headers.
// engine_factory.h turns them into a libsidplayfp builder and SidConfig.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace flipsid {

enum class Engine {
    ReSidFp, // libresidfp (reSIDfp), libsidplayfp 3.x's engine
    ReSid,   // classic reSID 1.0 through our own builder (resid_builder.h)
    // Antti Lankila's original resid-fp (sidplay2-fp), from libsidplayfp 0.1.1, through our
    // own builder (lankila_builder.h). Takes resid-fp's community filter presets as they are
    // (lankila_presets.h).
    Lankila,
    // reSIDfp-grue: VICE's libresidfp 1.3.0a with Grue's 6581 and 8580 work (the VICE fork
    // vice-gsync), through our own builder (grue_builder.h), with the fork's chip profiles
    // of real 6581s as presets (grue_presets.h).
    Grue,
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

// Named sets of one chip model's values for reSIDfp and reSID (chip_presets.h), after the
// real chip they were fitted to. Custom: changed by hand since.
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

// reSIDfp's values for one chip model.
struct ReSidFpChip {
    // The filter's centre frequency, 0..1. On the 6581 0 is dark and 1 bright; on the 8580
    // it's the other way round, whatever libsidplayfp's header says (measured 2026-09:
    // 13.9 kHz at 0, 7.2 kHz at 0.5 and 0.64 kHz at 1 for FC 1024).
    double filterCurve = 0.5;
    // Its builder sets one strength on every chip of a tune, so a tune with a 6581 gets the
    // 6581's on all its chips, and only an all-8580 tune gets the 8580's
    // (combinedWaveformsFor()). One HVSC #85 tune mixes the models.
    CombinedWaveforms combinedWaveforms = CombinedWaveforms::Average;

    bool operator==(const ReSidFpChip&) const = default;
};

// Classic reSID's values for one chip model.
struct ReSidChip {
    // The filter bias in millivolts, the same numbers as VICE's reSID settings
    // (SidResidFilterBias, SidResid8580FilterBias). Positive values raise the cutoff for a
    // given FC register value. On the 6581 it's added to the cutoff DAC's output (VICE's
    // default is +500 mV); on the 8580 it moves the gate voltage of the filter's
    // integrators (VICE's default is 0).
    double bias = 0.0;

    bool operator==(const ReSidChip&) const = default;
};

// reSIDfp's experimental values (DESIGN §2.4): unlike the 6581 filter range they're per chip
// in libresidfp 1.2.2, so a profile can have them, but fitting SOASC's chips found no
// chip-specific difference in them (#202). So no preset sets them, and they're kept apart
// from the values a preset names. The defaults are libresidfp's own: a sound at them
// doesn't call the setters at all (engine_factory.cpp).
struct ReSidFpExperimental {
    // How much the bits of the waveform and envelope DACs leak, SID::setDacLeakage(), 0..1.
    // It scales each model's own measured leakage, so one value serves both models.
    double dacLeakage = 1.0;
    // 6581 only: the waveform DAC's zero level, SID::setOffset6581(), 0..1: DAC code
    // 0x380 + (1 - x) x 0x200, so 1 is libresidfp's 0x380 and 0 is 0x580.
    double offset6581 = 1.0;
    // The C64's DC blocker after the chip, SID::setDCBRes(), 0..1: its resistor from
    // 10 kohm at 0 to 1 kohm at 1, a high-pass with the board's 10 uF from 1.6 to 16 Hz.
    double dcbRes = 0.0;

    bool operator==(const ReSidFpExperimental&) const = default;
};

// reSID's resampler (Resample, fast or not; no effect on Interpolate): the passband in Hz
// and the gain in percent, VICE's SidResidGain. reSID's own defaults: 20 kHz, and 97 %.
// The passband stops at 90 % of half the sample rate, as reSID's default does (19.8 kHz at
// 44.1 kHz); below it the FIR gets shorter and the treble rolls off earlier, it doesn't
// grow. reSID refuses a gain outside 90..100 %: it's only there to leave headroom.
inline constexpr ValueRange residPassbandRange{0.0, 20000.0};
inline constexpr ValueRange residGainRange{90.0, 100.0};
inline constexpr ValueRange residFpExperimentalRange{0.0, 1.0};

// The passband reSID gets at this sample rate: capped at 90 % of half of it, the most
// reSID accepts (sid.cc), which is what its own default does too.
constexpr double effectiveResidPassband(double passband, double sampleRate)
{
    return passband < 0.45 * sampleRate ? passband : 0.45 * sampleRate;
}

// Each engine's own settings. Every one keeps a half per chip model, because sessions
// without a profile (flipsid-render's --chip auto, the one HVSC tune that mixes models)
// play both; a profile uses only its model's half (keepOnlyModel()). The presets name the
// values next to them: picking one sets them (applyPreset()), changing one by hand makes
// it Custom.
struct ReSidFpSettings {
    Preset6581 preset6581 = Preset6581::Default;
    Preset8580 preset8580 = Preset8580::Default;
    ReSidFpChip mos6581;
    ReSidFpChip mos8580;
    // Both models' but offset6581, which is the 6581's (keepOnlyModel()).
    ReSidFpExperimental experimental;

    bool operator==(const ReSidFpSettings&) const = default;
};

struct ReSidSettings {
    // Interpolate becomes reSID's SAMPLE_FAST (no per-cycle clocking, audible aliasing) and
    // Resample its SAMPLE_RESAMPLE_FASTMEM, as libsidplayfp 2.x did. Takes effect when the
    // chips are next created (sidplayfp::load() or config()).
    bool fastSampling = false;
    // High-pass triangular dither of +-1 LSB where the output is rounded to 16 bits
    // (tpdf_dither.h).
    bool dither = false;
    // The resampler's passband (Hz) and gain (%), residPassbandRange and residGainRange.
    double passband = 20000.0;
    double resamplerGain = 97.0;
    // reSID's model of the C64's output stage (extfilt.h: a ~16 kHz low-pass, then a
    // ~16 Hz high-pass), SID::enable_external_filter(). Off passes the chip's raw output,
    // its DC offset included, so starts, stops and seeks click and loud tunes clip sooner.
    // On is reSID's own default and how a C64 sounds.
    bool externalFilter = true;
    // The SOASC presets carry values for reSIDfp and reSID alike (chip_presets.h).
    Preset6581 preset6581 = Preset6581::Default;
    Preset8580 preset8580 = Preset8580::Default;
    ReSidChip mos6581{};
    ReSidChip mos8580{};

    bool operator==(const ReSidSettings&) const = default;
};

struct LankilaSettings {
    // resid-fp's community presets (lankila_presets.h), each model its own.
    LankilaPreset preset6581 = LankilaPreset::Default;
    LankilaPreset preset8580 = LankilaPreset::Default;
    Lankila6581 mos6581;
    Lankila8580 mos8580;

    bool operator==(const LankilaSettings&) const = default;
};

// reSIDfp-grue's 6581 values: the VICE fork's reSIDfp resources, in their own integer units
// (mostly thousandths), so its chip profiles carry over number for number. The names are
// the resources' without "SidResid" / "SidResid6581" (grue_presets.h has each one's
// resource, range and what the builder makes of it). Defaults are the resources'.
struct Grue6581 {
    int filterCurve = 500;    // SidResid6581FilterCurve, /1000: SID::setFilter6581Curve()
    int filterRange = 500;    // SidResid6581FilterRange, /1000
    int combinedStrength = 1; // SidResidCombinedWaveformStrength: 0 weak, 1 average, 2 strong
    int filterC1 = 0;         // SidResidFilterC1: capacitor C1 is 1 + x/1000 of nominal
    int filterC2 = 0;         // SidResidFilterC2
    int dacRatio = 2200;
    int dacSlope = 1000;
    int vthOffset = 0;        // millivolts
    int opampLoad = 0;
    int leakLevel = 0;
    int leakEnv0 = 1000;
    int snake = 1000;
    int resonanceQ = 1000;
    int waveOffset = 896;     // waveform DAC code
    int dacSaturation = 1;    // 0 or 1
    int voiceRange = 1000;
    int voiceDc = 0;          // millivolts
    int summerShift = 0;      // millivolts
    int summerSpread = 0;
    int mixerSpread = 0;
    // The cutoff curve's shape: nine knots, millivolts.
    int curveK0 = 0;
    int curveK1 = 0;
    int curveK2 = 0;
    int curveK3 = 0;
    int curveK4 = 0;
    int curveK5 = 0;
    int curveK6 = 0;
    int curveK7 = 0;
    int curveK8 = 0;
    int resonanceStrength = 1000; // SidResidResonanceStrength
    int opampGain = 1000;
    int volumeDiv = 1200;         // hundredths
    int outputStage = 0;          // SidResid6581OutputStage: the follower's kR
    int outputBody = 0;
    // SidResid6581OldCaps: 1 = the SX-64's 2200 pF filter caps (a C64 has 470 pF). Part of
    // a chip profile: the fork fits a chip recorded in an SX-64 with them held.
    int oldCaps = 0;

    bool operator==(const Grue6581&) const = default;
};

struct Grue8580 {
    int filterCurve = 500;    // SidResid8580FilterCurve, /1000: SID::setFilter8580Curve()
    int combinedStrength = 1; // as Grue6581's
    // The fork's per-chip 8580 values (its 8580 chip profiles); these defaults give the
    // library's own 8580. The resonance is shared by every 8580 in the process, as the
    // cutoff curve is (one 8580 filter config); the other two are the chip's own.
    int resonance = 1000;     // SidResid8580Resonance, /1000: SID::setFilter8580Resonance()
    int switchDc = -205;      // SidResid8580SwitchDC: the DC step of a voice routed to the filter
    int sampleLevel = 0;      // SidResid8580SampleLevel: DC per volume step (volume-register samples)

    bool operator==(const Grue8580&) const = default;
};

// A chip profile of grue_presets.h (an index into the model's list, Default first: the
// library's own values) or Custom.
enum class GruePreset : std::uint8_t { Default = 0, Custom = 255 };

struct GrueSettings {
    GruePreset preset6581 = GruePreset::Default;
    GruePreset preset8580 = GruePreset::Default;
    Grue6581 mos6581;
    Grue8580 mos8580;

    bool operator==(const GrueSettings&) const = default;
};

// One engine's settings: only the engine in use has any (DESIGN §4.2, a profile is one
// sound). In Engine's order, so index() is the Engine.
using EngineValues = std::variant<ReSidFpSettings, ReSidSettings, LankilaSettings, GrueSettings>;
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(Engine::ReSidFp),
                                                        EngineValues>,
                             ReSidFpSettings>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(Engine::ReSid),
                                                        EngineValues>,
                             ReSidSettings>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(Engine::Lankila),
                                                        EngineValues>,
                             LankilaSettings>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(Engine::Grue),
                                                        EngineValues>,
                             GrueSettings>);

// One complete sound: what a SID profile plays (DESIGN §4.2), without the profile's id,
// name and gain, and without what belongs to the tune or the output (the clock, the stereo
// mix, the sample rate: EngineSettings).
struct SidSound {
    EngineValues values; // reSIDfp's defaults unless set
    Sampling sampling = Sampling::Resample;
    bool filter = true;
    // 8580 only: feeds a DC level into EXT IN so volume-register digis are audible, as the
    // common hardware mod does.
    bool digiBoost = false;

    Engine engine() const { return static_cast<Engine>(values.index()); }
    bool operator==(const SidSound&) const = default;
};

// What a session is made from: a sound, and how the tune is played.
struct EngineSettings {
    SidSound sound;
    // A profile's model, forced on every chip; or Auto: the tune's header decides, with
    // the 6581 when it doesn't say (flipsid-render, the player without a profile lookup).
    ChipModel chip = ChipModel::Auto;
    // Auto follows the tune's header (PAL when it doesn't say); the app's global setting
    // or its preferred clock for unknown headers forces one.
    ClockMode clock = ClockMode::Auto;
    // How multi-SID tunes are mixed: SID 1 leaning left and the last SID right (the Output
    // panel's setting, ChipMix::make()), or all in the middle.
    bool stereo = true;
    // Dual SID (DESIGN §2.4): a 1-SID tune plays on two chips at once, both at $D400 with
    // the same writes (the Output panel's setting): the first as without it, the second
    // with dualSound on dualChip. dualChip Auto: the other model than the first's, with
    // `sound` (that engine's defaults for it). Tunes with more SIDs play as without it.
    bool dualSid = false;
    SidSound dualSound;
    ChipModel dualChip = ChipModel::Auto;
    // libsidplayfp accepts 8000..192000 Hz.
    std::uint32_t sampleRate = 48000;

    bool operator==(const EngineSettings&) const = default;
};

// SessionInfo carries the settings to the render thread, which may neither allocate nor
// lock: every alternative of the variant must be plain data.
static_assert(std::is_trivially_copyable_v<EngineSettings>);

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
    // Values for experimenting, which the Engine panel keeps in a section of their own:
    // reSIDfp's ReSidFpExperimental; reSID's resampler and external filter.
    bool experimental;
    bool resampler;      // reSID's resampler passband and gain
    bool externalFilter; // reSID's external filter switch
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
    case Engine::Grue:
        return "reSIDfp-grue";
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
                .lankilaFilter = false,
                .experimental = true,
                .resampler = false,
                .externalFilter = false};
    case Engine::ReSid:
        return {.dither = true,
                .fastSampling = true,
                .bias = true,
                .filterCurves = false,
                .combinedWaveforms = false,
                .lankilaFilter = false,
                .experimental = true,
                .resampler = true,
                .externalFilter = true};
    case Engine::Lankila:
        return {.dither = false,
                .fastSampling = false,
                .bias = false,
                .filterCurves = false,
                .combinedWaveforms = false,
                .lankilaFilter = true,
                .experimental = false,
                .resampler = false,
                .externalFilter = false};
    case Engine::Grue:
        // [PROPOSED] Chip profiles only for now: their values are VICE's sliders, which
        // flipSID doesn't show yet (DESIGN §2.4).
        return {.dither = false,
                .fastSampling = false,
                .bias = false,
                .filterCurves = false,
                .combinedWaveforms = false,
                .lankilaFilter = false,
                .experimental = false,
                .resampler = false,
                .externalFilter = false};
    }
    return {};
}

// The engine's own defaults: every preset Default, sampling Resample, filter on.
SidSound defaultSound(Engine engine);

// reSID's fast sampling; false for the other engines, which have none.
bool fastSampling(const SidSound& sound);

// The Engine panel's engine segment (DESIGN §4.2) [PROPOSED]: the sound becomes `to`'s,
// keeping the sampling, the filter and the digi boost. Each model's preset carries over
// when `to` has the same one (a SOASC preset has values for reSIDfp and reSID), with `to`'s
// values for it; anything else (Custom, into or out of Lankila) starts from `to`'s
// Default, as do reSID's fast sampling and dither. Nothing changes when `to` is the
// sound's engine already.
void switchEngine(SidSound& sound, Engine to);

// Resets the half of the engine's values that isn't `model`'s to the engine's Default,
// the digi boost on a 6581 and reSIDfp's offset6581 on an 8580: what a profile of that
// model can't use. model is Mos6581
// or Mos8580; Auto changes nothing.
void keepOnlyModel(SidSound& sound, ChipModel model);

// The sound's preset for a model, by its engine: "6581R3 (SOASC)", "6581R4AR 3488 (Grue)",
// "Default", "Custom"; and its key in files ("r3", "grue-6581r4ar-3488", "default",
// "custom"). model Auto is the 6581.
std::string_view presetName(const SidSound& sound, ChipModel model);
std::string_view presetKey(const SidSound& sound, ChipModel model);

// Checks the engine's values (both models' halves) and the enums. On failure returns false
// and, if why isn't null, says which setting is out of range. Other engines' values don't
// exist, so there is nothing else to check.
bool isValid(const SidSound& sound, std::string* why = nullptr);
// The sample rate too.
bool isValid(const EngineSettings& settings, std::string* why = nullptr);

// The combined waveforms strength reSIDfp gets for a tune whose chips are `chips`
// (Mos6581 or Mos8580 each): the 8580's when they're all 8580s, else the 6581's.
CombinedWaveforms combinedWaveformsFor(const ReSidFpSettings& settings,
                                       std::span<const ChipModel> chips);

// Whether two settings make the same sound, so switching from one to the other is a no-op.
// The sample rate doesn't count: the player renders at the output's rate whatever the
// settings say. Everything else does, the stereo mix and the presets' names included (they
// change nothing by themselves, but the UI shows the playing session's). A profile's name
// isn't in the settings, so renaming one restarts nothing.
inline bool sameSound(EngineSettings a, const EngineSettings& b)
{
    a.sampleRate = b.sampleRate;
    return a == b;
}

} // namespace flipsid
