// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "render_options.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/grue_presets.h>
#include <flipsid/engines/lankila_presets.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <string_view>
#include <variant>
#include <vector>

namespace flipsid::render {
namespace {

bool parseNumber(const char* text, double& value)
{
    char* end = nullptr;
    value = std::strtod(text, &end);
    return end != text && *end == '\0' && std::isfinite(value);
}

std::optional<CombinedWaveforms> parseWaveforms(std::string_view text)
{
    for (const CombinedWaveforms strength :
         {CombinedWaveforms::Average, CombinedWaveforms::Weak, CombinedWaveforms::Strong}) {
        if (text == combinedWaveformsName(strength)) {
            return strength;
        }
    }
    return std::nullopt;
}

// One model's settings as given one by one, applied after its preset.
struct ChipOverrides {
    std::optional<double> curve;
    std::optional<CombinedWaveforms> waveforms;
    std::optional<double> bias;

    void applyTo(ReSidFpChip& values) const
    {
        values.filterCurve = curve.value_or(values.filterCurve);
        values.combinedWaveforms = waveforms.value_or(values.combinedWaveforms);
    }
    void applyTo(ReSidChip& values) const { values.bias = bias.value_or(values.bias); }
};

// Lankila's values by the names settings files give them, so a value from a profile can be
// pasted onto the command line as it is.
struct LankilaField6581 {
    std::string_view name;
    double Lankila6581::*member;
};
constexpr LankilaField6581 lankilaFields6581[] = {
    {"attenuation", &Lankila6581::attenuation},
    {"distortionNonlinearity", &Lankila6581::distortionNonlinearity},
    {"voiceNonlinearity", &Lankila6581::voiceNonlinearity},
    {"baseResistance", &Lankila6581::baseResistance},
    {"offset", &Lankila6581::offset},
    {"steepness", &Lankila6581::steepness},
    {"minimumFetResistance", &Lankila6581::minimumFetResistance},
};

struct LankilaField8580 {
    std::string_view name;
    double Lankila8580::*member;
};
constexpr LankilaField8580 lankilaFields8580[] = {
    {"k", &Lankila8580::k},
    {"b", &Lankila8580::b},
};

// One model's Lankila values as given by name, applied after its Lankila preset. Indexed
// like that model's field table.
template <std::size_t N>
using LankilaOverrides = std::array<std::optional<double>, N>;

// Parses "name=value[,name=value...]" into overrides, later names winning. On failure
// returns false and says why.
template <typename Field, std::size_t N>
bool parseLankilaValues(std::string_view option, std::string_view text,
                        const Field (&fields)[N], LankilaOverrides<N>& overrides,
                        std::string& error)
{
    while (true) {
        const std::size_t comma = text.find(',');
        const std::string_view item = text.substr(0, comma);
        const std::size_t equals = item.find('=');
        if (equals == std::string_view::npos) {
            error = std::string(option) + ": '" + std::string(item) + "' isn't name=value";
            return false;
        }
        const std::string_view name = item.substr(0, equals);
        const std::string value(item.substr(equals + 1));
        std::size_t index = 0;
        while (index < N && fields[index].name != name) {
            ++index;
        }
        if (index == N) {
            std::string names;
            for (const Field& field : fields) {
                names += (names.empty() ? "" : ", ") + std::string(field.name);
            }
            error = std::string(option) + ": unknown value '" + std::string(name) + "' (" +
                    names + ")";
            return false;
        }
        double number = 0.0;
        if (!parseNumber(value.c_str(), number)) {
            error = std::string(option) + ": " + std::string(name) + ": '" + value +
                    "' isn't a number";
            return false;
        }
        overrides[index] = number;
        if (comma == std::string_view::npos) {
            return true;
        }
        text.remove_prefix(comma + 1);
    }
}

// Applies a model's Lankila preset and then its values given by name, as a hand edit.
void applyLankila(LankilaSettings& settings, LankilaPreset preset6581, LankilaPreset preset8580,
                  const LankilaOverrides<std::size(lankilaFields6581)>& values6581,
                  const LankilaOverrides<std::size(lankilaFields8580)>& values8580)
{
    applyLankilaPreset(settings, ChipModel::Mos6581, preset6581);
    applyLankilaPreset(settings, ChipModel::Mos8580, preset8580);
    Lankila6581 v6581 = settings.mos6581;
    for (std::size_t i = 0; i < values6581.size(); ++i) {
        v6581.*lankilaFields6581[i].member =
            values6581[i].value_or(v6581.*lankilaFields6581[i].member);
    }
    editLankila6581(settings, v6581);
    Lankila8580 v8580 = settings.mos8580;
    for (std::size_t i = 0; i < values8580.size(); ++i) {
        v8580.*lankilaFields8580[i].member =
            values8580[i].value_or(v8580.*lankilaFields8580[i].member);
    }
    editLankila8580(settings, v8580);
}

// Applies a model's overrides after its preset, as a hand edit.
template <typename Settings, typename Preset>
void applyChip(Settings& settings, ChipModel model, Preset preset, const ChipOverrides& overrides)
{
    applyPreset(settings, preset);
    auto values = chipValues(settings, model);
    overrides.applyTo(values);
    editChip(settings, model, values);
}

// The shortest of %.15g and %.17g that reads back as the same double: the ini's own 0.96
// rather than 0.95999999999999996, yet a value pasted back is exactly the preset's. (Not
// std::to_chars: macOS's libc++ has it for doubles only from 13.3, and we support 11.)
std::string exactText(double value)
{
    std::array<char, 32> text{};
    for (const int digits : {15, 16, 17}) {
        std::snprintf(text.data(), text.size(), "%.*g", digits, value);
        if (std::strtod(text.data(), nullptr) == value) {
            break;
        }
    }
    return text.data();
}

} // namespace

void printUsage(std::FILE* stream)
{
    std::fputs(
        "Usage: flipsid-render [options] in.sid out.wav\n"
        "Renders a tune offline through flipSID's engines and prints its EBU R128 loudness.\n"
        "\n"
        "  --engine residfp|resid|lankila|residfp-grue\n"
        "                                  emulation (default residfp); lankila is Antti\n"
        "                                  Lankila's original resid-fp (2011), residfp-grue\n"
        "                                  the VICE fork's reSIDfp with Grue's chip work\n"
        "  --sampling interpolate|resample (default resample)\n"
        "  --fast                          reSID fast sampling\n"
        "  --dither                        reSID dither where the output is rounded\n"
        "  --no-filter                     no filter emulation\n"
        "  --chip auto|6581|8580           (default auto: the tune's header)\n"
        "  --clock auto|pal|ntsc           (default auto)\n"
        "  --preset6581 default|r2|r3|r4   6581 chip preset: SOASC's R2, R3 or R4\n"
        "  --preset8580 default|r5         8580 chip preset: SOASC's 8580R5\n"
        "  --curve6581 X, --curve8580 X    reSIDfp filter curves, 0..1 (default 0.5)\n"
        "  --waveforms6581 W, --waveforms8580 W\n"
        "                                  reSIDfp combined waveforms: average (default),\n"
        "                                  weak or strong\n"
        "  --bias6581 MV, --bias8580 MV    reSID filter bias in millivolts (default 0)\n"
        "  --passband HZ                   reSID resampler passband, 0..20000 Hz (default\n"
        "                                  20000; at most 90% of half the rate)\n"
        "  --resid-gain PCT                reSID resampler gain, 90..100 % (default 97)\n"
        "  --resid-ext-filter on|off       reSID's C64 output stage (default on); off\n"
        "                                  passes the chip's raw output, DC offset too\n"
        "  --dac-leakage X                 reSIDfp DAC leakage, 0..1 (default 1)\n"
        "  --offset6581 X                  reSIDfp 6581 wave offset, 0..1 (default 1)\n"
        "  --dcb-res X                     reSIDfp DC blocker resistance, 0..1: 10 to\n"
        "                                  1 kohm, 1.6 to 16 Hz (default 0)\n"
        "  --lankila-preset6581 KEY, --lankila-preset8580 KEY\n"
        "                                  Lankila: resid-fp's community filter preset for\n"
        "                                  the model, e.g. grue-6581r4ar-3488 (default:\n"
        "                                  the builder's own values; see --list-presets)\n"
        "  --lankila6581 NAME=V[,NAME=V...]\n"
        "                                  Lankila 6581 values: attenuation,\n"
        "                                  distortionNonlinearity, voiceNonlinearity,\n"
        "                                  baseResistance, offset, steepness,\n"
        "                                  minimumFetResistance\n"
        "  --lankila8580 k=V,b=V           Lankila 8580 cutoff line: k x FC + b Hz\n"
        "  --grue-preset8580 KEY           reSIDfp-grue 8580 chip profile, e.g.\n"
        "                                  grue-8580r5-5092 (default: the library's own\n"
        "                                  8580; see --list-presets)\n"
        "  --grue-preset6581 KEY           reSIDfp-grue: the VICE fork's chip profile, e.g.\n"
        "                                  grue-6581r4ar-3488 (default: the library's own\n"
        "                                  6581; see --list-presets)\n"
        "  --list-presets                  print every preset's key and values, and exit\n"
        "  --digi-boost                    8580 digi boost\n"
        "  --dual-sid                      1-SID tunes on two chips at once, both at\n"
        "                                  $D400: the chip (left) and the other model\n"
        "                                  with the same sound (right)\n"
        "  --separation PCT                dual SID: 0 (both in the middle)..100 (hard\n"
        "                                  left and right, the default)\n"
        "  --subtune N                     (default: the tune's start subtune)\n"
        "  --seconds S                     length (default 60)\n"
        "  --rate HZ                       sample rate (default 48000)\n"
        "  --channels 1|2                  (default: 2 for multi-SID tunes and dual\n"
        "                                  SID, else 1)\n"
        "  --float                         32-bit float WAV (default 16-bit PCM)\n"
        "  --lufs TARGET                   scale to this integrated loudness\n"
        "  --gain DB                       extra gain (after --lufs)\n"
        "  --quiet                         print only the result line\n"
        "\n"
        "The options make one sound, as a profile is (DESIGN 4.2): those for another\n"
        "engine are ignored, with a note. A preset (reSIDfp and reSID) sets the engine's\n"
        "values for its chip model; the curve, waveforms and bias options then change\n"
        "them, wherever they are on the line (the preset is then Custom); the passband,\n"
        "gain, external filter and reSIDfp's experimental values aren't a preset's.\n"
        "Lankila's presets and values work the same way; the names are those of\n"
        "profiles.json, and the values must be in their ranges. --clock and the channels\n"
        "are the render's, not the sound's.\n"
        "16-bit output that's scaled is rounded with triangular dither. The last line is\n"
        "machine-readable: loudness (LUFS) before scaling, gain (dB), true peak after\n"
        "scaling (dBTP) and clipped samples.\n",
        stream);
}

void printPresets(std::FILE* stream)
{
    // Keys first: they're what the options take.
    std::fputs("reSIDfp and reSID chip presets (--preset6581, --preset8580):\n", stream);
    const auto printChipPreset = [stream](const char* model, const ChipPreset* preset) {
        std::fprintf(stream, "  %s %-8s %.*s\n", model, std::string(preset->key).c_str(),
                     static_cast<int>(preset->name.size()), preset->name.data());
    };
    for (const Preset6581 preset : presets6581) {
        printChipPreset("6581", chipPreset(preset));
    }
    for (const Preset8580 preset : presets8580) {
        printChipPreset("8580", chipPreset(preset));
    }
    std::fputs("\nLankila 6581 presets (--lankila-preset6581):\n", stream);
    for (const LankilaPreset6581Info& preset : lankilaPresets6581()) {
        const std::string key(preset.info.key);
        const std::string name(preset.info.name);
        std::fprintf(stream, "  %-30s %s\n   ", key.c_str(), name.c_str());
        for (const LankilaField6581& field : lankilaFields6581) {
            std::fprintf(stream, " %.*s=%s", static_cast<int>(field.name.size()),
                         field.name.data(), exactText(preset.values.*field.member).c_str());
        }
        std::fputc('\n', stream);
    }
    std::fputs("\nreSIDfp-grue 6581 chip profiles (--grue-preset6581):\n", stream);
    for (const GruePresetInfo& preset : gruePresets6581()) {
        const std::string key(preset.key);
        const std::string name(preset.name);
        std::fprintf(stream, "  %-30s %s\n   ", key.c_str(), name.c_str());
        for (const GrueField& field : grueFields6581()) {
            std::fprintf(stream, " %.*s=%d", static_cast<int>(field.key.size()), field.key.data(),
                         preset.values.*(field.value));
        }
        std::fputc('\n', stream);
    }
    std::fputs("\nreSIDfp-grue 8580 chip profiles (--grue-preset8580):\n", stream);
    for (const GruePresetInfo& preset : gruePresets8580()) {
        const std::string key(preset.key);
        const std::string name(preset.name);
        std::fprintf(stream, "  %-30s %s\n   ", key.c_str(), name.c_str());
        for (const GrueField8580& field : grueFields8580()) {
            std::fprintf(stream, " %.*s=%d", static_cast<int>(field.key.size()), field.key.data(),
                         preset.values8580.*(field.value));
        }
        std::fputc('\n', stream);
    }
    std::fputs("\nLankila 8580 presets (--lankila-preset8580):\n", stream);
    for (const LankilaPreset8580Info& preset : lankilaPresets8580()) {
        const std::string key(preset.info.key);
        const std::string name(preset.info.name);
        std::fprintf(stream, "  %-30s %s\n   ", key.c_str(), name.c_str());
        for (const LankilaField8580& field : lankilaFields8580) {
            std::fprintf(stream, " %.*s=%s", static_cast<int>(field.name.size()),
                         field.name.data(), exactText(preset.values.*field.member).c_str());
        }
        std::fputc('\n', stream);
    }
}

Parsed parseOptions(std::span<const char* const> args, Options& options, std::string& error)
{
    const auto fail = [&error](std::string reason) {
        error = std::move(reason);
        return Parsed::Error;
    };
    std::vector<std::string> files;
    Preset6581 preset6581 = Preset6581::Default;
    Preset8580 preset8580 = Preset8580::Default;
    ChipOverrides chip6581;
    ChipOverrides chip8580;
    LankilaPreset lankilaPreset6581 = LankilaPreset::Default;
    LankilaPreset lankilaPreset8580 = LankilaPreset::Default;
    LankilaOverrides<std::size(lankilaFields6581)> lankila6581;
    LankilaOverrides<std::size(lankilaFields8580)> lankila8580;
    GruePreset gruePreset6581 = GruePreset::Default;
    GruePreset gruePreset8580 = GruePreset::Default;
    bool grueGiven = false;
    EngineSettings& s = options.settings;
    Engine engine = Engine::ReSidFp;
    Sampling sampling = Sampling::Resample;
    bool fast = false;
    bool dither = false;
    bool filter = true;
    bool digiBoost = false;
    bool soascPreset = false;
    bool lankilaGiven = false;
    std::optional<double> passband;
    std::optional<double> residGain;
    std::optional<bool> residExtFilter;
    std::optional<double> dacLeakage;
    std::optional<double> offset6581;
    std::optional<double> dcbRes;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const char* value = i + 1 < args.size() ? args[i + 1] : nullptr;
        // Takes the option's value, or says it's missing.
        const auto take = [&](const char*& text) {
            if (value == nullptr) {
                error = std::string(arg) + " needs a value";
                return false;
            }
            ++i;
            text = value;
            return true;
        };
        const auto takeNumber = [&](double& number) {
            const char* text = nullptr;
            if (!take(text)) {
                return false;
            }
            if (!parseNumber(text, number)) {
                error = std::string(arg) + ": '" + text + "' isn't a number";
                return false;
            }
            return true;
        };
        const auto takeOptionalNumber = [&](std::optional<double>& number) {
            double parsed = 0.0;
            if (!takeNumber(parsed)) {
                return false;
            }
            number = parsed;
            return true;
        };
        const auto takeWaveforms = [&](std::optional<CombinedWaveforms>& strength) {
            const char* text = nullptr;
            if (!take(text)) {
                return false;
            }
            strength = parseWaveforms(text);
            if (!strength) {
                error = std::string(arg) + ": '" + text + "' isn't average, weak or strong";
                return false;
            }
            return true;
        };
        const char* text = nullptr;
        double number = 0.0;

        if (arg == "-h" || arg == "--help") {
            return Parsed::Help;
        } else if (arg == "--engine") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v == "residfp") {
                engine = Engine::ReSidFp;
            } else if (v == "resid") {
                engine = Engine::ReSid;
            } else if (v == "lankila") {
                engine = Engine::Lankila;
            } else if (v == "residfp-grue") {
                engine = Engine::Grue;
            } else {
                return fail("unknown engine '" + std::string(v) + "'");
            }
        } else if (arg == "--sampling") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v == "interpolate") {
                sampling = Sampling::Interpolate;
            } else if (v == "resample") {
                sampling = Sampling::Resample;
            } else {
                return fail("unknown sampling '" + std::string(v) + "'");
            }
        } else if (arg == "--chip") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v == "auto") {
                s.chip = ChipModel::Auto;
            } else if (v == "6581") {
                s.chip = ChipModel::Mos6581;
            } else if (v == "8580") {
                s.chip = ChipModel::Mos8580;
            } else {
                return fail("unknown chip '" + std::string(v) + "'");
            }
        } else if (arg == "--clock") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v == "auto") {
                s.clock = ClockMode::Auto;
            } else if (v == "pal") {
                s.clock = ClockMode::Pal;
            } else if (v == "ntsc") {
                s.clock = ClockMode::Ntsc;
            } else {
                return fail("unknown clock '" + std::string(v) + "'");
            }
        } else if (arg == "--fast") {
            fast = true;
        } else if (arg == "--dither") {
            dither = true;
        } else if (arg == "--no-filter") {
            filter = false;
        } else if (arg == "--digi-boost") {
            digiBoost = true;
        } else if (arg == "--preset6581") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const auto preset = preset6581FromKey(text);
            if (!preset) {
                return fail("unknown 6581 preset '" + std::string(text) +
                            "' (default, r2, r3 or r4)");
            }
            preset6581 = *preset;
            soascPreset = true;
        } else if (arg == "--preset8580") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const auto preset = preset8580FromKey(text);
            if (!preset) {
                return fail("unknown 8580 preset '" + std::string(text) + "' (default or r5)");
            }
            preset8580 = *preset;
            soascPreset = true;
        } else if (arg == "--lankila-preset6581" || arg == "--lankila-preset8580") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const bool is6581 = arg == "--lankila-preset6581";
            const auto preset = lankilaPresetFromKey(
                is6581 ? ChipModel::Mos6581 : ChipModel::Mos8580, text);
            if (!preset) {
                return fail("unknown Lankila " + std::string(is6581 ? "6581" : "8580") +
                            " preset '" + std::string(text) + "' (see --list-presets)");
            }
            (is6581 ? lankilaPreset6581 : lankilaPreset8580) = *preset;
            lankilaGiven = true;
        } else if (arg == "--grue-preset6581" || arg == "--grue-preset8580") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const bool is6581 = arg == "--grue-preset6581";
            const ChipModel model = is6581 ? ChipModel::Mos6581 : ChipModel::Mos8580;
            const auto preset = gruePresetFromKey(model, text);
            if (!preset) {
                return fail(std::string("unknown reSIDfp-grue ") + (is6581 ? "6581" : "8580") +
                            " preset '" + std::string(text) + "' (see --list-presets)");
            }
            (is6581 ? gruePreset6581 : gruePreset8580) = *preset;
            grueGiven = true;
        } else if (arg == "--lankila6581") {
            if (!take(text) || !parseLankilaValues(arg, text, lankilaFields6581, lankila6581, error)) {
                return Parsed::Error;
            }
            lankilaGiven = true;
        } else if (arg == "--lankila8580") {
            if (!take(text) || !parseLankilaValues(arg, text, lankilaFields8580, lankila8580, error)) {
                return Parsed::Error;
            }
            lankilaGiven = true;
        } else if (arg == "--list-presets") {
            return Parsed::ListPresets;
        } else if (arg == "--bias6581" || arg == "--bias") { // --bias: the old name
            if (!takeOptionalNumber(chip6581.bias)) {
                return Parsed::Error;
            }
        } else if (arg == "--bias8580") {
            if (!takeOptionalNumber(chip8580.bias)) {
                return Parsed::Error;
            }
        } else if (arg == "--curve6581") {
            if (!takeOptionalNumber(chip6581.curve)) {
                return Parsed::Error;
            }
        } else if (arg == "--curve8580") {
            if (!takeOptionalNumber(chip8580.curve)) {
                return Parsed::Error;
            }
        } else if (arg == "--waveforms6581") {
            if (!takeWaveforms(chip6581.waveforms)) {
                return Parsed::Error;
            }
        } else if (arg == "--waveforms8580") {
            if (!takeWaveforms(chip8580.waveforms)) {
                return Parsed::Error;
            }
        } else if (arg == "--passband") {
            if (!takeOptionalNumber(passband)) {
                return Parsed::Error;
            }
        } else if (arg == "--resid-gain") {
            if (!takeOptionalNumber(residGain)) {
                return Parsed::Error;
            }
        } else if (arg == "--resid-ext-filter") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v != "on" && v != "off") {
                return fail("--resid-ext-filter: '" + std::string(v) + "' isn't on or off");
            }
            residExtFilter = v == "on";
        } else if (arg == "--dac-leakage") {
            if (!takeOptionalNumber(dacLeakage)) {
                return Parsed::Error;
            }
        } else if (arg == "--offset6581") {
            if (!takeOptionalNumber(offset6581)) {
                return Parsed::Error;
            }
        } else if (arg == "--dcb-res") {
            if (!takeOptionalNumber(dcbRes)) {
                return Parsed::Error;
            }
        } else if (arg == "--subtune") {
            if (!takeNumber(number) || number < 1 || number > 256) {
                return fail("--subtune must be 1..256");
            }
            options.subtune = static_cast<std::uint32_t>(number);
        } else if (arg == "--seconds") {
            if (!takeNumber(options.seconds) || options.seconds <= 0.0 ||
                options.seconds > 24 * 3600.0) {
                return fail("--seconds must be above 0 (and a day at most)");
            }
        } else if (arg == "--rate") {
            if (!takeNumber(number) || number < minSampleRate || number > maxSampleRate) {
                return fail("--rate must be " + std::to_string(minSampleRate) + ".." +
                            std::to_string(maxSampleRate));
            }
            options.rate = static_cast<std::uint32_t>(number);
        } else if (arg == "--channels") {
            if (!takeNumber(number) || (number != 1.0 && number != 2.0)) {
                return fail("--channels must be 1 or 2");
            }
            options.channels = static_cast<std::uint32_t>(number);
        } else if (arg == "--dual-sid") {
            options.settings.dualSid = true;
        } else if (arg == "--separation") {
            if (!takeNumber(number) || number < 0.0 || number > 100.0) {
                return fail("--separation must be 0..100");
            }
            options.separation = number / 100.0;
        } else if (arg == "--float") {
            options.floatOutput = true;
        } else if (arg == "--lufs") {
            if (!takeNumber(number) || number > 0.0 || number < -70.0) {
                return fail("--lufs must be -70..0");
            }
            options.targetLufs = number;
        } else if (arg == "--gain") {
            if (!takeNumber(options.gainDb)) {
                return Parsed::Error;
            }
        } else if (arg == "--quiet" || arg == "-q") {
            options.quiet = true;
        } else if (arg.starts_with("-") && arg.size() > 1) {
            return fail("unknown option '" + std::string(arg) + "'");
        } else {
            files.emplace_back(arg);
        }
    }
    if (files.size() != 2) {
        return fail("needs an input tune and an output file");
    }
    options.input = files[0];
    options.output = files[1];

    // One sound, as a profile has (DESIGN §4.2): the chosen engine's options make it, and
    // another engine's are ignored rather than refused, so that render_ab.sh can pass the
    // same options to every engine. [PROPOSED]
    s.sound = defaultSound(engine);
    s.sound.sampling = sampling;
    s.sound.filter = filter;
    s.sound.digiBoost = digiBoost;
    const std::string name(engineName(engine));
    const auto ignored = [&](std::string_view what) {
        options.notes.push_back(std::string(what) + " ignored: not " + name + "'s");
    };
    const bool curves = chip6581.curve || chip6581.waveforms || chip8580.curve || chip8580.waveforms;
    const bool biases = chip6581.bias || chip8580.bias;
    const bool experimental = dacLeakage || offset6581 || dcbRes;
    if (auto* v = std::get_if<ReSidFpSettings>(&s.sound.values)) {
        applyChip(*v, ChipModel::Mos6581, preset6581, chip6581);
        applyChip(*v, ChipModel::Mos8580, preset8580, chip8580);
        ReSidFpExperimental& x = v->experimental;
        x.dacLeakage = dacLeakage.value_or(x.dacLeakage);
        x.offset6581 = offset6581.value_or(x.offset6581);
        x.dcbRes = dcbRes.value_or(x.dcbRes);
    } else if (auto* r = std::get_if<ReSidSettings>(&s.sound.values)) {
        r->fastSampling = fast;
        r->dither = dither;
        r->passband = passband.value_or(r->passband);
        r->resamplerGain = residGain.value_or(r->resamplerGain);
        r->externalFilter = residExtFilter.value_or(r->externalFilter);
        applyChip(*r, ChipModel::Mos6581, preset6581, chip6581);
        applyChip(*r, ChipModel::Mos8580, preset8580, chip8580);
    } else if (auto* l = std::get_if<LankilaSettings>(&s.sound.values)) {
        applyLankila(*l, lankilaPreset6581, lankilaPreset8580, lankila6581, lankila8580);
    } else if (auto* g = std::get_if<GrueSettings>(&s.sound.values)) {
        applyGruePreset(*g, ChipModel::Mos6581, gruePreset6581);
        applyGruePreset(*g, ChipModel::Mos8580, gruePreset8580);
    }
    if (engine != Engine::ReSid && (fast || dither)) {
        ignored(fast && dither ? "--fast and --dither" : fast ? "--fast" : "--dither");
    }
    if (engine != Engine::ReSidFp && curves) {
        ignored("--curve and --waveforms");
    }
    if (engine != Engine::ReSid && biases) {
        ignored("--bias");
    }
    if (engine != Engine::ReSid && (passband || residGain)) {
        ignored(passband && residGain ? "--passband and --resid-gain"
                : passband            ? "--passband"
                                      : "--resid-gain");
    }
    if (engine != Engine::ReSid && residExtFilter) {
        ignored("--resid-ext-filter");
    }
    if (engine != Engine::ReSidFp && experimental) {
        ignored("--dac-leakage, --offset6581 and --dcb-res");
    }
    if (engine != Engine::Grue && grueGiven) {
        ignored("--grue-preset6581 and --grue-preset8580");
    }
    if ((engine == Engine::Lankila || engine == Engine::Grue) && soascPreset) {
        ignored("--preset6581/8580");
    }
    if (engine != Engine::Lankila && lankilaGiven) {
        ignored("--lankila options");
    }
    if (std::string why; !isValid(s, &why)) {
        return fail(why);
    }
    return Parsed::Ok;
}

} // namespace flipsid::render
