// SPDX-License-Identifier: GPL-2.0-or-later

#include "render_options.h"

#include <flipsid/engines/chip_presets.h>

#include <cmath>
#include <cstdlib>
#include <string_view>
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

    void applyTo(ChipValues& values) const
    {
        values.filterCurve = curve.value_or(values.filterCurve);
        values.combinedWaveforms = waveforms.value_or(values.combinedWaveforms);
        values.residBias = bias.value_or(values.residBias);
    }
};

// Applies a model's overrides after its preset, and names it Custom if they changed it.
template <typename Preset>
void applyChip(EngineSettings& settings, ChipModel model, Preset preset,
               const ChipOverrides& overrides)
{
    applyPreset(settings, preset);
    ChipValues values = chipValues(settings, model);
    overrides.applyTo(values);
    if (values != chipValues(settings, model)) {
        setChipValues(settings, model, values);
        applyPreset(settings, Preset::Custom);
    }
}

} // namespace

void printUsage(std::FILE* stream)
{
    std::fputs(
        "Usage: flipsid-render [options] in.sid out.wav\n"
        "Renders a tune offline through flipSID's engines and prints its EBU R128 loudness.\n"
        "\n"
        "  --engine residfp|resid          emulation (default residfp)\n"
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
        "  --digi-boost                    8580 digi boost\n"
        "  --subtune N                     (default: the tune's start subtune)\n"
        "  --seconds S                     length (default 60)\n"
        "  --rate HZ                       sample rate (default 48000)\n"
        "  --channels 1|2                  (default: 2 for multi-SID tunes, else 1)\n"
        "  --float                         32-bit float WAV (default 16-bit PCM)\n"
        "  --lufs TARGET                   scale to this integrated loudness\n"
        "  --gain DB                       extra gain (after --lufs)\n"
        "  --quiet                         print only the result line\n"
        "\n"
        "A preset sets both engines' values for its chip model; the curve, waveforms and\n"
        "bias options then change them, wherever they are on the line (the preset is then\n"
        "Custom). 16-bit output that's scaled is rounded with triangular dither. The last\n"
        "line is machine-readable: loudness (LUFS) before scaling, gain (dB), true peak\n"
        "after scaling (dBTP) and clipped samples.\n",
        stream);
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
    EngineSettings& s = options.settings;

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
                s.engine = Engine::ReSidFp;
            } else if (v == "resid") {
                s.engine = Engine::ReSid;
            } else {
                return fail("unknown engine '" + std::string(v) + "'");
            }
        } else if (arg == "--sampling") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const std::string_view v = text;
            if (v == "interpolate") {
                s.sampling = Sampling::Interpolate;
            } else if (v == "resample") {
                s.sampling = Sampling::Resample;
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
            s.fastSampling = true;
        } else if (arg == "--dither") {
            s.dither = true;
        } else if (arg == "--no-filter") {
            s.filter = false;
        } else if (arg == "--digi-boost") {
            s.digiBoost = true;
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
        } else if (arg == "--preset8580") {
            if (!take(text)) {
                return Parsed::Error;
            }
            const auto preset = preset8580FromKey(text);
            if (!preset) {
                return fail("unknown 8580 preset '" + std::string(text) + "' (default or r5)");
            }
            preset8580 = *preset;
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

    applyChip(s, ChipModel::Mos6581, preset6581, chip6581);
    applyChip(s, ChipModel::Mos8580, preset8580, chip8580);
    if (std::string why; !isValid(s, &why)) {
        return fail(why);
    }
    return Parsed::Ok;
}

} // namespace flipsid::render
