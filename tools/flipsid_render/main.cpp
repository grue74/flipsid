// SPDX-License-Identifier: GPL-2.0-or-later
//
// flipsid-render: renders a tune to a WAV file offline, through the same sessions the
// player plays (engines factory, fixed power-on delay per tune), and measures its EBU R128
// loudness. A developer tool for comparing engines and settings by ear and by numbers;
// not part of the app.
//
//   flipsid-render --engine resid --seconds 60 tune.sid tune-resid.wav
//   flipsid-render --lufs -20 tune.sid out.wav        normalised to -20 LUFS

#include "utf8_args.h"

#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/tpdf_dither.h>
#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>

#include <ebur128.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

struct Options {
    EngineSettings settings;
    std::uint32_t subtune = 0; // 0 = the start subtune
    double seconds = 60.0;
    std::uint32_t rate = 48000;
    std::uint32_t channels = 0; // 0 = 2 for multi-SID tunes, else 1
    bool floatOutput = false;
    std::optional<double> targetLufs;
    double gainDb = 0.0;
    bool quiet = false;
    std::string input;
    std::string output;
};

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
        "  --bias6581 MV, --bias8580 MV    reSID filter bias in millivolts (default 0)\n"
        "  --curve6581 X, --curve8580 X    reSIDfp filter curves, 0..1 (default 0.5)\n"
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
        "16-bit output that's scaled is rounded with triangular dither. The last line is\n"
        "machine-readable: loudness (LUFS) before scaling, gain (dB), true peak after\n"
        "scaling (dBTP) and clipped samples.\n",
        stream);
}

bool parseNumber(const char* text, double& value)
{
    char* end = nullptr;
    value = std::strtod(text, &end);
    return end != text && *end == '\0' && std::isfinite(value);
}

bool parse(int argc, char* argv[], Options& options)
{
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        const auto takeValue = [&](const char* what) -> const char* {
            if (value == nullptr) {
                std::fprintf(stderr, "flipsid-render: %s needs a value\n", what);
                return nullptr;
            }
            ++i;
            return value;
        };
        const auto takeNumber = [&](const char* what, double& number) {
            const char* text = takeValue(what);
            if (text == nullptr) {
                return false;
            }
            if (!parseNumber(text, number)) {
                std::fprintf(stderr, "flipsid-render: %s: '%s' isn't a number\n", what, text);
                return false;
            }
            return true;
        };
        double number = 0.0;
        EngineSettings& s = options.settings;
        if (arg == "-h" || arg == "--help") {
            printUsage(stdout);
            std::exit(0);
        } else if (arg == "--engine") {
            const char* v = takeValue("--engine");
            if (v == nullptr) {
                return false;
            }
            if (std::strcmp(v, "residfp") == 0) {
                s.engine = Engine::ReSidFp;
            } else if (std::strcmp(v, "resid") == 0) {
                s.engine = Engine::ReSid;
            } else {
                std::fprintf(stderr, "flipsid-render: unknown engine '%s'\n", v);
                return false;
            }
        } else if (arg == "--sampling") {
            const char* v = takeValue("--sampling");
            if (v == nullptr) {
                return false;
            }
            if (std::strcmp(v, "interpolate") == 0) {
                s.sampling = Sampling::Interpolate;
            } else if (std::strcmp(v, "resample") == 0) {
                s.sampling = Sampling::Resample;
            } else {
                std::fprintf(stderr, "flipsid-render: unknown sampling '%s'\n", v);
                return false;
            }
        } else if (arg == "--chip") {
            const char* v = takeValue("--chip");
            if (v == nullptr) {
                return false;
            }
            if (std::strcmp(v, "auto") == 0) {
                s.chip = ChipModel::Auto;
            } else if (std::strcmp(v, "6581") == 0) {
                s.chip = ChipModel::Mos6581;
            } else if (std::strcmp(v, "8580") == 0) {
                s.chip = ChipModel::Mos8580;
            } else {
                std::fprintf(stderr, "flipsid-render: unknown chip '%s'\n", v);
                return false;
            }
        } else if (arg == "--clock") {
            const char* v = takeValue("--clock");
            if (v == nullptr) {
                return false;
            }
            if (std::strcmp(v, "auto") == 0) {
                s.clock = ClockMode::Auto;
            } else if (std::strcmp(v, "pal") == 0) {
                s.clock = ClockMode::Pal;
            } else if (std::strcmp(v, "ntsc") == 0) {
                s.clock = ClockMode::Ntsc;
            } else {
                std::fprintf(stderr, "flipsid-render: unknown clock '%s'\n", v);
                return false;
            }
        } else if (arg == "--fast") {
            s.fastSampling = true;
        } else if (arg == "--dither") {
            s.dither = true;
        } else if (arg == "--no-filter") {
            s.filter = false;
        } else if (arg == "--digi-boost") {
            s.digiBoost = true;
        } else if (arg == "--bias6581" || arg == "--bias") { // --bias: the old name
            if (!takeNumber("--bias6581", s.residBias6581)) {
                return false;
            }
        } else if (arg == "--bias8580") {
            if (!takeNumber("--bias8580", s.residBias8580)) {
                return false;
            }
        } else if (arg == "--curve6581") {
            if (!takeNumber("--curve6581", s.filter6581Curve)) {
                return false;
            }
        } else if (arg == "--curve8580") {
            if (!takeNumber("--curve8580", s.filter8580Curve)) {
                return false;
            }
        } else if (arg == "--subtune") {
            if (!takeNumber("--subtune", number) || number < 1 || number > 256) {
                std::fprintf(stderr, "flipsid-render: --subtune must be 1..256\n");
                return false;
            }
            options.subtune = static_cast<std::uint32_t>(number);
        } else if (arg == "--seconds") {
            if (!takeNumber("--seconds", options.seconds) || options.seconds <= 0.0 ||
                options.seconds > 24 * 3600.0) {
                std::fprintf(stderr, "flipsid-render: --seconds must be above 0 (and a day at most)\n");
                return false;
            }
        } else if (arg == "--rate") {
            if (!takeNumber("--rate", number) || number < minSampleRate || number > maxSampleRate) {
                std::fprintf(stderr, "flipsid-render: --rate must be %u..%u\n", minSampleRate,
                             maxSampleRate);
                return false;
            }
            options.rate = static_cast<std::uint32_t>(number);
        } else if (arg == "--channels") {
            if (!takeNumber("--channels", number) || (number != 1.0 && number != 2.0)) {
                std::fprintf(stderr, "flipsid-render: --channels must be 1 or 2\n");
                return false;
            }
            options.channels = static_cast<std::uint32_t>(number);
        } else if (arg == "--float") {
            options.floatOutput = true;
        } else if (arg == "--lufs") {
            if (!takeNumber("--lufs", number) || number > 0.0 || number < -70.0) {
                std::fprintf(stderr, "flipsid-render: --lufs must be -70..0\n");
                return false;
            }
            options.targetLufs = number;
        } else if (arg == "--gain") {
            if (!takeNumber("--gain", options.gainDb)) {
                return false;
            }
        } else if (arg == "--quiet" || arg == "-q") {
            options.quiet = true;
        } else if (arg.starts_with("-") && arg.size() > 1) {
            std::fprintf(stderr, "flipsid-render: unknown option '%s'\n", argv[i]);
            return false;
        } else {
            files.emplace_back(arg);
        }
    }
    if (files.size() != 2) {
        std::fprintf(stderr, "flipsid-render: needs an input tune and an output file\n");
        return false;
    }
    options.input = files[0];
    options.output = files[1];
    return true;
}

// Little-endian writers for the WAV header.
void put16(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    put16(out, value & 0xFFFF);
    put16(out, value >> 16);
}

void putTag(std::vector<std::uint8_t>& out, const char* tag)
{
    out.insert(out.end(), tag, tag + 4);
}

// Writes interleaved samples as 16-bit PCM (rounded with TPDF dither when `dither`) or as
// 32-bit float. Returns the number of 16-bit samples that clipped.
bool writeWav(const std::string& path, const std::vector<float>& samples, std::uint32_t channels,
              std::uint32_t rate, bool floatOutput, bool dither, std::uint64_t& clipped)
{
    const std::uint32_t bytesPerSample = floatOutput ? 4 : 2;
    const auto dataBytes = static_cast<std::uint32_t>(samples.size() * bytesPerSample);
    std::vector<std::uint8_t> out;
    out.reserve(64 + dataBytes);
    putTag(out, "RIFF");
    put32(out, 0); // patched below
    putTag(out, "WAVE");
    putTag(out, "fmt ");
    put32(out, floatOutput ? 18 : 16);
    put16(out, floatOutput ? 3 : 1); // WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM
    put16(out, channels);
    put32(out, rate);
    put32(out, rate * channels * bytesPerSample);
    put16(out, channels * bytesPerSample);
    put16(out, bytesPerSample * 8);
    if (floatOutput) {
        put16(out, 0); // cbSize
        // Non-PCM formats carry a fact chunk with the length in frames.
        putTag(out, "fact");
        put32(out, 4);
        put32(out, static_cast<std::uint32_t>(samples.size() / channels));
    }
    putTag(out, "data");
    put32(out, dataBytes);

    clipped = 0;
    if (floatOutput) {
        for (const float sample : samples) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &sample, sizeof(bits));
            put32(out, bits);
        }
    } else {
        // One dither generator per channel, like the engines' own.
        std::vector<TpdfDither> dithers;
        for (std::uint32_t c = 0; c < channels; ++c) {
            dithers.emplace_back(0x9E3779B9u * (c + 1));
        }
        for (std::size_t i = 0; i < samples.size(); ++i) {
            // 16.16 fixed point, as TpdfDither takes it.
            const double scaled = static_cast<double>(samples[i]) * 32768.0 * 65536.0;
            const auto fixed = static_cast<std::int64_t>(std::llround(
                std::clamp(scaled, -1e15, 1e15)));
            const std::int16_t value = dither ? dithers[i % channels].quantise(fixed)
                                              : TpdfDither::roundTo16(fixed);
            if (value == INT16_MAX || value == INT16_MIN) {
                const double limit = value == INT16_MAX ? 32767.0 : -32768.0;
                if (std::abs(scaled / 65536.0) > std::abs(limit)) {
                    ++clipped;
                }
            }
            put16(out, static_cast<std::uint16_t>(value));
        }
    }
    const auto riffSize = static_cast<std::uint32_t>(out.size() - 8);
    for (int i = 0; i < 4; ++i) {
        out[4 + i] = static_cast<std::uint8_t>(riffSize >> (8 * i));
    }

    // Through a UTF-8 path: fopen() would read the name in the ANSI code page on Windows.
    // /dev/null (to print a tune's chips only) stays as it is.
    std::ofstream file(std::filesystem::path(std::u8string(path.begin(), path.end())),
                       std::ios::binary);
    if (!file) {
        return false;
    }
    file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    file.close();
    return !file.fail();
}

struct Loudness {
    double integratedLufs = -HUGE_VAL;
    double truePeak = 0.0; // linear, the largest over the channels
};

bool measure(const std::vector<float>& samples, std::uint32_t channels, std::uint32_t rate,
             Loudness& result)
{
    ebur128_state* state =
        ebur128_init(channels, rate, EBUR128_MODE_I | EBUR128_MODE_TRUE_PEAK);
    if (state == nullptr) {
        return false;
    }
    if (channels == 1) {
        // A mono file plays on both speakers: count it as such, so mono and stereo renders
        // of the same tune measure alike (BS.1770 would otherwise read mono 3 dB lower).
        ebur128_set_channel(state, 0, EBUR128_DUAL_MONO);
    }
    bool ok = ebur128_add_frames_float(state, samples.data(), samples.size() / channels) ==
                  EBUR128_SUCCESS &&
              ebur128_loudness_global(state, &result.integratedLufs) == EBUR128_SUCCESS;
    result.truePeak = 0.0;
    for (std::uint32_t c = 0; ok && c < channels; ++c) {
        double peak = 0.0;
        ok = ebur128_true_peak(state, c, &peak) == EBUR128_SUCCESS;
        result.truePeak = std::max(result.truePeak, peak);
    }
    ebur128_destroy(&state);
    return ok;
}

double toDb(double linear)
{
    return linear > 0.0 ? 20.0 * std::log10(linear) : -HUGE_VAL;
}

int run(const Options& options)
{
    std::string error;
    TuneFiles files;
    if (!readTuneFile(options.input, files, error)) {
        std::fprintf(stderr, "flipsid-render: %s: %s\n", options.input.c_str(), error.c_str());
        return 1;
    }
    files.readCompanionsFromDisk = true;
    std::unique_ptr<SidTune> tune = parseTune(files, error);
    if (!tune) {
        std::fprintf(stderr, "flipsid-render: %s: %s\n", options.input.c_str(), error.c_str());
        return 1;
    }
    files.readCompanionsFromDisk = false;
    char md5[SidTune::MD5_LENGTH + 1] = {};
    tune->createMD5New(md5);
    const SidTuneInfo& info = *tune->getInfo();
    const std::uint32_t sidCount = static_cast<std::uint32_t>(std::max(info.sidChips(), 1));
    const std::uint32_t channels = options.channels != 0 ? options.channels : (sidCount > 1 ? 2 : 1);

    SessionParams params;
    params.files = &files;
    params.subtune = options.subtune;
    params.settings = options.settings;
    params.settings.stereo = channels == 2;
    params.sampleRate = options.rate;
    params.channels = channels;
    params.powerOnDelay = powerOnDelayFor(md5);
    const auto start = std::chrono::steady_clock::now();
    std::unique_ptr<Session> session = Session::create(params, error);
    if (!session) {
        std::fprintf(stderr, "flipsid-render: %s: %s\n", options.input.c_str(), error.c_str());
        return 1;
    }

    const auto frames = static_cast<std::uint64_t>(std::llround(options.seconds * options.rate));
    std::vector<float> samples;
    samples.reserve(static_cast<std::size_t>(frames * channels));
    while (samples.size() < frames * channels) {
        if (session->stagedFrames() == 0 && !session->refill()) {
            std::fprintf(stderr, "flipsid-render: the emulation stopped after %.1f s: %s\n",
                         static_cast<double>(samples.size() / channels) / options.rate,
                         session->failure().c_str());
            break;
        }
        const std::size_t wanted = static_cast<std::size_t>(frames - samples.size() / channels);
        const std::size_t take = std::min(wanted, session->stagedFrames());
        samples.insert(samples.end(), session->stagedData(), session->stagedData() + take * channels);
        session->consume(take);
    }
    const double renderSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    // At full scale before any gain: the engine clipped (or multi-SID chips added up past
    // it), which a gain applied afterwards only hides. The WAV writer's count below is its
    // own 16-bit conversion only.
    std::uint64_t fullScale = 0;
    for (const float sample : samples) {
        fullScale += std::abs(sample) >= 32767.0f / 32768.0f ? 1 : 0;
    }

    Loudness before;
    if (!measure(samples, channels, options.rate, before)) {
        std::fprintf(stderr, "flipsid-render: loudness measurement failed\n");
        return 1;
    }
    double gainDb = options.gainDb;
    if (options.targetLufs && std::isfinite(before.integratedLufs)) {
        gainDb += *options.targetLufs - before.integratedLufs;
    }
    const auto gain = static_cast<float>(std::pow(10.0, gainDb / 20.0));
    if (gainDb != 0.0) {
        for (float& sample : samples) {
            sample *= gain;
        }
    }
    const double peakAfter = before.truePeak * gain;

    std::uint64_t clipped = 0;
    if (!writeWav(options.output, samples, channels, options.rate, options.floatOutput,
                  gainDb != 0.0, clipped)) {
        std::fprintf(stderr, "flipsid-render: can't write %s\n", options.output.c_str());
        return 1;
    }

    if (!options.quiet) {
        const SessionInfo& s = session->info();
        std::printf("tune:     %s - %s (%s), subtune %u/%u, md5 %s\n",
                    info.numberOfInfoStrings() > 1 ? info.infoString(1) : "?",
                    info.numberOfInfoStrings() > 0 ? info.infoString(0) : "?",
                    info.numberOfInfoStrings() > 2 ? info.infoString(2) : "?", s.subtune,
                    info.songs(), md5);
        std::printf("engine:   %s %s%s%s%s, %u Hz, %u channel%s\n",
                    engineName(s.settings.engine).data(),
                    s.settings.sampling == Sampling::Interpolate ? "interpolate" : "resample",
                    s.settings.fastSampling && engineCaps(s.settings.engine).fastSampling ? " fast" : "",
                    s.settings.dither && engineCaps(s.settings.engine).dither ? ", dither" : "",
                    s.settings.filter ? "" : ", no filter", options.rate, channels,
                    channels == 1 ? "" : "s");
        std::printf("chips:    ");
        for (std::uint32_t i = 0; i < s.sidCount; ++i) {
            std::printf("%s%s", i > 0 ? " + " : "", s.chips[i] == ChipModel::Mos8580 ? "8580" : "6581");
        }
        std::printf(", %s\n", s.clock == ClockMode::Ntsc ? "NTSC" : "PAL");
        const double seconds = static_cast<double>(samples.size() / channels) / options.rate;
        std::printf("rendered: %.1f s in %.2f s (%.0fx real time) to %s (%s)\n", seconds,
                    renderSeconds, renderSeconds > 0.0 ? seconds / renderSeconds : 0.0,
                    options.output.c_str(), options.floatOutput ? "32-bit float" : "16-bit");
    }
    std::printf("loudness %.2f LUFS, gain %+.2f dB, true peak %.2f dBTP, clipped %llu, "
                "engine full scale %llu\n",
                before.integratedLufs, gainDb, toDb(peakAfter),
                static_cast<unsigned long long>(clipped), static_cast<unsigned long long>(fullScale));
    if (fullScale > 0) {
        std::fprintf(stderr, "flipsid-render: warning: %llu samples at full scale in the engine's "
                             "output: it clipped before any gain\n",
                     static_cast<unsigned long long>(fullScale));
    }
    if (clipped > 0) {
        std::fprintf(stderr, "flipsid-render: warning: %llu samples clipped; use --float or a "
                             "lower --lufs\n",
                     static_cast<unsigned long long>(clipped));
    }
    return 0;
}

} // namespace
} // namespace flipsid

int main(int argc, char* argv[])
{
    flipsid::tools::Utf8Args args(argc, argv);
    flipsid::Options options;
    if (!flipsid::parse(args.argc(), args.argv(), options)) {
        std::fputc('\n', stderr);
        flipsid::printUsage(stderr);
        return 2;
    }
    return flipsid::run(options);
}
