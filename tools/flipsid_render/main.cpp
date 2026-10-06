// SPDX-License-Identifier: GPL-2.0-or-later
//
// flipsid-render: renders a tune to a WAV file offline, through the same sessions the
// player plays (engines factory, fixed power-on delay per tune), and measures its EBU R128
// loudness. A developer tool for comparing engines and settings by ear and by numbers;
// not part of the app.
//
//   flipsid-render --engine resid --seconds 60 tune.sid tune-resid.wav
//   flipsid-render --lufs -20 tune.sid out.wav        normalised to -20 LUFS

#include "render_options.h"
#include "utf8_args.h"

#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_presets.h>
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
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

using render::Options;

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
        const auto printChip = [&s](ChipModel model, std::string_view preset) {
            const ChipValues values = chipValues(s.settings, model);
            std::printf("%s:     %.*s: reSIDfp curve %.2f, %s combined waveforms; reSID bias "
                        "%+.0f mV\n",
                        model == ChipModel::Mos8580 ? "8580" : "6581",
                        static_cast<int>(preset.size()), preset.data(), values.filterCurve,
                        combinedWaveformsName(values.combinedWaveforms).data(), values.residBias);
        };
        if (s.settings.engine == Engine::Lankila) {
            // Lankila takes none of the values above: its own instead.
            const Lankila6581& v = s.settings.lankila6581;
            const std::string_view p6581 =
                lankilaPresetName(ChipModel::Mos6581, s.settings.lankilaPreset6581);
            std::printf("6581:     %.*s: attenuation %g, distortion nonlinearity %g, voice "
                        "nonlinearity %g,\n          base resistance %g, offset %g, steepness "
                        "%g, minimum FET resistance %g\n",
                        static_cast<int>(p6581.size()), p6581.data(), v.attenuation,
                        v.distortionNonlinearity, v.voiceNonlinearity, v.baseResistance,
                        v.offset, v.steepness, v.minimumFetResistance);
            const std::string_view p8580 =
                lankilaPresetName(ChipModel::Mos8580, s.settings.lankilaPreset8580);
            std::printf("8580:     %.*s: k %g, b %g\n", static_cast<int>(p8580.size()),
                        p8580.data(), s.settings.lankila8580.k, s.settings.lankila8580.b);
        } else {
            printChip(ChipModel::Mos6581, presetName(s.settings.preset6581));
            printChip(ChipModel::Mos8580, presetName(s.settings.preset8580));
        }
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
    using namespace flipsid::render;
    flipsid::tools::Utf8Args args(argc, argv);
    const std::span<const char* const> arguments(args.argv() + 1,
                                                 static_cast<std::size_t>(args.argc() - 1));
    Options options;
    std::string error;
    switch (parseOptions(arguments, options, error)) {
    case Parsed::Help:
        printUsage(stdout);
        return 0;
    case Parsed::ListPresets:
        printPresets(stdout);
        return 0;
    case Parsed::Error:
        std::fprintf(stderr, "flipsid-render: %s\n\n", error.c_str());
        printUsage(stderr);
        return 2;
    case Parsed::Ok:
        break;
    }
    return flipsid::run(options);
}
