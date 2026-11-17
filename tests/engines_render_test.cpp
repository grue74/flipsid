// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: every engine, set up by the factory, renders the hand-made PSIDs in
// tests/fixtures/psid_fixture.h, and each setting audibly does what it says. The Lankila
// engine's own tests are in engines_lankila_test.cpp.
//
// reSIDfp's output isn't reproducible: it dithers with noise from a table all reSIDfp chips
// in the process share (tests/sanitizers/tsan.supp), so two identical renders differ by
// up to tens of LSB depending on what ran before (DESIGN §2.4). Its comparisons use
// thresholds. Classic reSID is deterministic.

#include "fixtures/engine_fixture.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/resid_builder.h>

#include <doctest/doctest.h>
#include <sidplayfp/builders/residfp.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

constexpr unsigned sampleRate = 48000;
constexpr std::size_t halfSecond = sampleRate / 2;

// Skips the first 0.1 s, where the tone starts and the output filter settles.
std::span<const short> steady(const std::vector<short>& samples)
{
    return std::span<const short>(samples).subspan(sampleRate / 10);
}

// RMS of the difference, relative to the RMS of a: 0 for the same sound.
double relativeDifference(std::span<const short> a, std::span<const short> b)
{
    REQUIRE(a.size() == b.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double d = static_cast<double>(a[i]) - b[i];
        sum += d * d;
    }
    return std::sqrt(sum / static_cast<double>(a.size())) / acRms(a);
}

struct Variant {
    std::string_view name;
    Engine engine;
    Sampling sampling;
    bool fast;
};

// Every sampling path the engines have. Fast Resample (reSID's SAMPLE_RESAMPLE_FASTMEM)
// builds a 6.4 MB table per chip at 48 kHz, so it gets a test of its own below.
constexpr Variant variants[] = {
    {"reSIDfp resample", Engine::ReSidFp, Sampling::Resample, false},
    {"reSIDfp interpolate", Engine::ReSidFp, Sampling::Interpolate, false},
    {"reSID resample", Engine::ReSid, Sampling::Resample, false},
    {"reSID interpolate", Engine::ReSid, Sampling::Interpolate, false},
    {"reSID fast interpolate", Engine::ReSid, Sampling::Interpolate, true},
    {"Lankila resample", Engine::Lankila, Sampling::Resample, false},
    {"Lankila interpolate", Engine::Lankila, Sampling::Interpolate, false},
};

std::string modelName(ChipModel chip)
{
    return chip == ChipModel::Mos8580 ? "8580" : "6581";
}

std::string samplingName(Sampling sampling, bool fast = false)
{
    const std::string name = sampling == Sampling::Resample ? "resample" : "interpolate";
    return fast ? name + " fast" : name;
}

EngineSettings settingsFor(const Variant& variant)
{
    EngineSettings settings = monoSettings(variant.engine, variant.sampling);
    test::setFastSampling(settings, variant.fast);
    return settings;
}

void checkTone(const std::vector<short>& samples)
{
    const double rms = acRms(steady(samples));
    CHECK(rms > 1000.0); // about -30 dBFS; silence is 0
    // See engine_smoke_test.cpp for why 1%: the DC offset is still settling.
    CHECK(estimateFrequency(steady(samples), sampleRate) ==
          doctest::Approx(sawToneFrequency).epsilon(0.01));
}

TEST_CASE("every engine plays the saw tone at 440 Hz")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Variant& variant : variants) {
        const std::string name(variant.name);
        CAPTURE(name);
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string chipName = modelName(chip);
            CAPTURE(chipName);
            EngineSettings settings = settingsFor(variant);
            settings.chip = chip;
            const RenderResult result = renderPsid(file, settings, halfSecond);
            CHECK(result.sids == 1);
            MESSAGE(name << " " << chipName << ": RMS " << acRms(steady(result.samples)));
            checkTone(result.samples);
        }
    }
}

// The saw tone's period in samples. Each period ends with the waveform's reset, a jump
// over its whole range, so the sample-to-sample difference spikes once a period; the
// spikes' positions, refined to a fraction of a sample, fitted by least squares against
// their count give the period. Crossings of the mean would do too if the level held
// still, but reSIDfp's DC offset is still settling for seconds, which moves them.
double sawPeriod(std::span<const short> samples)
{
    std::vector<double> step(samples.size(), 0.0);
    double peak = 0.0;
    for (std::size_t i = 1; i < samples.size(); ++i) {
        step[i] = std::abs(static_cast<double>(samples[i]) - samples[i - 1]);
        peak = std::max(peak, step[i]);
    }
    std::vector<double> spikes;
    for (std::size_t i = 2; i + 1 < step.size(); ++i) {
        const double a = step[i - 1];
        const double b = step[i];
        const double c = step[i + 1];
        if (b >= peak / 2.0 && b >= a && b > c) {
            const double curvature = a - 2.0 * b + c;
            spikes.push_back(static_cast<double>(i) + (curvature != 0.0 ? 0.5 * (a - c) / curvature : 0.0));
        }
    }
    REQUIRE(spikes.size() > 100);
    // Least squares of position against index.
    const double n = static_cast<double>(spikes.size());
    double sumK = 0.0;
    double sumP = 0.0;
    for (std::size_t k = 0; k < spikes.size(); ++k) {
        sumK += static_cast<double>(k);
        sumP += spikes[k];
    }
    const double meanK = sumK / n;
    const double meanP = sumP / n;
    double covariance = 0.0;
    double variance = 0.0;
    for (std::size_t k = 0; k < spikes.size(); ++k) {
        covariance += (static_cast<double>(k) - meanK) * (spikes[k] - meanP);
        variance += (static_cast<double>(k) - meanK) * (static_cast<double>(k) - meanK);
    }
    return covariance / variance;
}

TEST_CASE("cyclesPerSample says how the engines step through emulated time")
{
    // The oscillator adds $1D45 to its 24-bit phase every cycle, so a period of the saw
    // tone is 2^24 / $1D45 cycles, whatever the engine: its length in samples shows how
    // many cycles each sample stands for.
    const double periodCycles = 16777216.0 / 0x1D45;
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Variant& variant : variants) {
        for (const ClockMode clock : {ClockMode::Pal, ClockMode::Ntsc}) {
            const std::string name =
                std::string(variant.name) + (clock == ClockMode::Pal ? " PAL" : " NTSC");
            CAPTURE(name);
            EngineSettings settings = settingsFor(variant);
            settings.clock = clock;
            const RenderResult result = renderPsid(file, settings, sampleRate * 3 / 2);
            const double measured = periodCycles / sawPeriod(steady(result.samples));
            const double computed = cyclesPerSample(settings, clock, sampleRate);
            const double nominal = cpuClockHz(clock) / sampleRate;
            MESSAGE(name << ": " << measured << " cycles per sample, computed " << computed
                         << ", clock / rate " << nominal);
            CHECK(measured == doctest::Approx(computed).epsilon(5e-6));
            if (variant.engine == Engine::ReSidFp) {
                // Patched libresidfp (#440): the step is the quotient. Unpatched 1.2.2's
                // two-pass resampler was 0.022 % off at 48 kHz, Interpolate 0.003 %.
                // (computed goes through the float rates libsidplayfp hands the chips.)
                CHECK(computed == doctest::Approx(nominal).epsilon(1e-6));
                CHECK(measured == doctest::Approx(nominal).epsilon(5e-6));
            }
        }
    }
}

TEST_CASE("cyclesPerSample holds for Lankila at every sample rate")
{
    // resid-fp's step is the float quotient of clock and rate, and its phase (in double,
    // lib/cmake/residfp-2011) adds it exactly, which the period of the saw tone shows at
    // every rate, including those whose step is just below a power of two (32 kHz NTSC,
    // 64 kHz PAL, 128 kHz NTSC). From 32 kHz: below
    // that, sawPeriod() itself is up to 1 % off, on reSID too, as the saw's reset spreads
    // over few samples.
    const double periodCycles = 16777216.0 / 0x1D45;
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const std::uint32_t rate : {32000u, 44100u, 64000u, 96000u, 128000u, 192000u}) {
        for (const ClockMode clock : {ClockMode::Pal, ClockMode::Ntsc}) {
            const std::string name =
                std::to_string(rate) + (clock == ClockMode::Pal ? " Hz PAL" : " Hz NTSC");
            CAPTURE(name);
            EngineSettings settings = monoSettings(Engine::Lankila, Sampling::Interpolate);
            settings.clock = clock;
            settings.sampleRate = rate;
            const RenderResult result = renderPsid(file, settings, rate * 3 / 2);
            const auto tail = std::span<const short>(result.samples).subspan(rate / 10);
            const double measured = periodCycles / sawPeriod(tail);
            const double computed = cyclesPerSample(settings, clock, rate);
            MESSAGE(name << ": " << measured << " cycles per sample, computed " << computed
                         << ", off by " << (measured / computed - 1.0));
            CHECK(measured == doctest::Approx(computed).epsilon(5e-6));
        }
    }
}

TEST_CASE("reSID plays at about reSIDfp's level on both chips")
{
    // VICE's output gain (x1.5 on the 6581, x2.5 on the 8580) with filter8580new.cc; at unity
    // reSID was 3.5 and 8.4 dB below reSIDfp (resid_emu.cpp).
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string chipName = modelName(chip);
        CAPTURE(chipName);
        EngineSettings settings = monoSettings(Engine::ReSidFp);
        settings.chip = chip;
        const double residfp = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        settings.sound = defaultSound(Engine::ReSid);
        const double resid = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        const double db = 20.0 * std::log10(resid / residfp);
        MESSAGE(chipName << ": reSID is " << db << " dB against reSIDfp");
        CHECK(std::abs(db) < 2.0);
    }
}

TEST_CASE("reSID fast resampling plays the saw tone at 440 Hz")
{
    // One chip model: building the fast table takes most of a second in a Debug build.
    for (const ChipModel chip : {ChipModel::Mos8580}) {
        const std::string chipName = modelName(chip);
        CAPTURE(chipName);
        EngineSettings settings = monoSettings(Engine::ReSid, Sampling::Resample);
        settings.chip = chip;
        test::setFastSampling(settings, true);
        const RenderResult fast = renderPsid(makeSawTonePsid(), settings, halfSecond);
        checkTone(fast.samples);

        // The same filter as plain resampling, read from a finer table instead of
        // interpolated between two, and aligned one cycle apart: nearly the same output.
        test::setFastSampling(settings, false);
        const RenderResult plain = renderPsid(makeSawTonePsid(), settings, halfSecond);
        const double difference = relativeDifference(steady(plain.samples), steady(fast.samples));
        const double dcShift = mean(steady(plain.samples)) - mean(steady(fast.samples));
        MESSAGE(chipName << ": resample vs fast resample " << difference << ", DC " << dcShift
                         << " LSB");
        CHECK(difference < 0.03);
        // reSID's own interpolation between the tables overflows (resid_emu.cpp), which
        // also shifts the DC by +1.3 LSB (6581) or +2.1 LSB (8580) on this tone.
        CHECK(std::abs(dcShift) < 0.5);
    }
}

TEST_CASE("stereo output duplicates a single SID")
{
    EngineSettings settings = monoSettings(Engine::ReSid);
    settings.stereo = true;
    const RenderResult result = renderPsid(makeSawTonePsid(), settings, halfSecond);
    REQUIRE(result.samples.size() == 2 * halfSecond);
    for (std::size_t i = 0; i < result.samples.size(); i += 2) {
        REQUIRE(result.samples[i] == result.samples[i + 1]);
    }
}

TEST_CASE("forcing the chip model overrides the tune")
{
    // The tune says 6581, so Auto and a forced 6581 sound the same, and a forced 8580
    // doesn't. A combined waveform, because a plain sawtooth sounds much the same on both.
    PsidOptions options;
    options.init = combinedWaveInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        EngineSettings settings = monoSettings(engine);
        const RenderResult automatic = renderPsid(file, settings, halfSecond);
        settings.chip = ChipModel::Mos6581;
        const RenderResult forced6581 = renderPsid(file, settings, halfSecond);
        settings.chip = ChipModel::Mos8580;
        const RenderResult forced8580 = renderPsid(file, settings, halfSecond);

        const double same =
            relativeDifference(steady(automatic.samples), steady(forced6581.samples));
        const double different =
            relativeDifference(steady(automatic.samples), steady(forced8580.samples));
        MESSAGE(name << ": Auto vs 6581 " << same << ", Auto vs 8580 " << different);
        CHECK(same < 0.01);
        CHECK(different > 0.2);
    }
}

TEST_CASE("an 8580 tune plays on an 8580 unless a 6581 is forced")
{
    PsidOptions options;
    options.flags = palMos8580;
    options.init = combinedWaveInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        EngineSettings settings = monoSettings(engine);
        const RenderResult automatic = renderPsid(file, settings, halfSecond);
        settings.chip = ChipModel::Mos8580;
        const RenderResult forced8580 = renderPsid(file, settings, halfSecond);
        settings.chip = ChipModel::Mos6581;
        const RenderResult forced6581 = renderPsid(file, settings, halfSecond);
        const std::span<const short> reference = steady(automatic.samples);
        const double same = relativeDifference(reference, steady(forced8580.samples));
        const double different = relativeDifference(reference, steady(forced6581.samples));
        MESSAGE(name << ": Auto vs 8580 " << same << ", Auto vs 6581 " << different);
        CHECK(same < 0.01);
        CHECK(different > 0.2);
    }
}

TEST_CASE("turning the filter off lets the filtered tone through")
{
    PsidOptions options;
    options.init = filteredSawToneInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = std::string(engineName(engine)) + " " + modelName(chip);
            CAPTURE(name);
            EngineSettings settings = monoSettings(engine);
            settings.chip = chip;
            const RenderResult filtered = renderPsid(file, settings, halfSecond);
            settings.sound.filter = false;
            const RenderResult unfiltered = renderPsid(file, settings, halfSecond);

            const double filteredRms = acRms(steady(filtered.samples));
            const double unfilteredRms = acRms(steady(unfiltered.samples));
            MESSAGE(name << ": filter on " << filteredRms << ", off " << unfilteredRms);
            CHECK(relativeDifference(steady(filtered.samples), steady(unfiltered.samples)) > 0.2);
            // Unfiltered, it's the plain saw tone again, pitch and all.
            checkTone(unfiltered.samples);
        }
    }
}

TEST_CASE("turning the filter off keeps a voice 3 that 3OFF mutes silent")
{
    PsidOptions options;
    options.init = voice3OffInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        for (const bool filter : {true, false}) {
            const std::string name =
                std::string(engineName(engine)) + (filter ? ", filter on" : ", filter off");
            CAPTURE(name);
            EngineSettings settings = monoSettings(engine);
            settings.sound.filter = filter;
            const RenderResult result = renderPsid(file, settings, 2 * sampleRate);
            const auto tail = std::span<const short>(result.samples).subspan(sampleRate);
            const double rms = acRms(tail);
            MESSAGE(name << ": RMS " << rms);
            // After the first second, where the output filter's DC settles. reSID's own
            // filter switch played the voice at full level (an RMS in the thousands).
            CHECK(rms < 50.0);
        }
    }
}

TEST_CASE("digi boost makes 8580 volume digis audible")
{
    PsidOptions options;
    options.init = volumeDigiInit;
    options.play = volumeDigiPlay;
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        EngineSettings settings = monoSettings(engine);
        settings.chip = ChipModel::Mos6581;
        const double on6581 = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        settings.chip = ChipModel::Mos8580;
        const double on8580 = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        settings.sound.digiBoost = true;
        const double boosted8580 = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        // Digi boost is 8580 only.
        settings.chip = ChipModel::Mos6581;
        const double boosted6581 = acRms(steady(renderPsid(file, settings, halfSecond).samples));

        MESSAGE(name << ": 6581 " << on6581 << ", 8580 " << on8580 << ", 8580 boosted "
                     << boosted8580 << ", 6581 boosted " << boosted6581);
        CHECK(on6581 > 1000.0);
        CHECK(boosted8580 > 1000.0);
        // Both engines' 8580s play volume digis at about a sixth of the 6581's level
        // without the boost (reSID's filter.cc, which we built before, hardly at all).
        CHECK(boosted8580 > 2.0 * on8580);
        CHECK(boosted6581 == doctest::Approx(on6581).epsilon(0.02));
    }
}

TEST_CASE("a 2SID tune gets two chips")
{
    PsidOptions options;
    options.secondSid = 0x42; // $D420
    const std::vector<std::uint8_t> file = makePsid(options);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila}) {
        const std::string name(engineName(engine));
        CAPTURE(name);
        EngineSettings settings = monoSettings(engine);
        test::setDither(settings, engineCaps(engine).dither); // each chip its own dither sequence
        const RenderResult result = renderPsid(file, settings, halfSecond);
        CHECK(result.sids == 2);
        // The tone is on the first SID; the mixer scales two chips by 1/sqrt(2).
        checkTone(result.samples);
    }
}

TEST_CASE("reSID renders the same every time")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const bool dither : {false, true}) {
        for (const Sampling sampling : {Sampling::Interpolate, Sampling::Resample}) {
            const std::string name = samplingName(sampling);
            CAPTURE(dither);
            CAPTURE(name);
            EngineSettings settings = monoSettings(Engine::ReSid, sampling);
            test::setDither(settings, dither);
            const RenderResult first = renderPsid(file, settings, halfSecond);
            const RenderResult second = renderPsid(file, settings, halfSecond);
            CHECK(first.samples == second.samples);
        }
    }
}

TEST_CASE("reSID renders the same on any thread, whatever called rand() before")
{
    // filter8580new.cc fills each chip's input-noise table with rand(); flipSID gives it a
    // seeded per-thread generator instead of the C library's (lib/cmake/resid/resid_rand.h).
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    const EngineSettings settings = monoSettings(Engine::ReSid);
    const RenderResult reference = renderPsid(file, settings, halfSecond);

    // reSID neither reads nor moves the C library's sequence.
    std::srand(1234);
    const int expected = std::rand();
    std::srand(1234);
    const RenderResult afterSrand = renderPsid(file, settings, halfSecond);
    CHECK(std::rand() == expected);
    CHECK(afterSrand.samples == reference.samples);

    // Chips built on several threads at once get the same noise.
    std::vector<RenderResult> results(3);
    {
        std::vector<std::thread> threads;
        for (RenderResult& result : results) {
            threads.emplace_back(
                [&file, &settings, &result] { result = renderPsid(file, settings, halfSecond); });
        }
        for (std::thread& thread : threads) {
            thread.join();
        }
    }
    for (const RenderResult& result : results) {
        CHECK(result.samples == reference.samples);
    }
}

TEST_CASE("reSID dither changes the low bits, not the level")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Sampling sampling : {Sampling::Interpolate, Sampling::Resample}) {
        for (const bool fast : {false, true}) {
            if (fast && sampling == Sampling::Resample) {
                continue; // tested above, and slow to set up
            }
            const std::string name = samplingName(sampling, fast);
            CAPTURE(name);
            EngineSettings settings = monoSettings(Engine::ReSid, sampling);
            test::setFastSampling(settings, fast);
            const RenderResult plain = renderPsid(file, settings, halfSecond);
            test::setDither(settings, true);
            const RenderResult dithered = renderPsid(file, settings, halfSecond);

            const std::span<const short> a = steady(plain.samples);
            const std::span<const short> b = steady(dithered.samples);
            int differing = 0;
            int largest = 0;
            for (std::size_t i = 0; i < a.size(); ++i) {
                const int d = std::abs(a[i] - b[i]);
                differing += d != 0 ? 1 : 0;
                largest = std::max(largest, d);
            }
            MESSAGE(name << ": " << differing << " of " << a.size()
                         << " samples differ, by up to " << largest << " LSB");
            // Dither decides the rounding of every sample that isn't a whole number
            // already, and moves it by one LSB at most.
            CHECK(differing > static_cast<int>(a.size() / 4));
            CHECK(largest <= 1);
            CHECK(acRms(b) == doctest::Approx(acRms(a)).epsilon(0.001));
            // Undithered rounding goes up from exactly .5, which fast sampling's values
            // often are (scaleFactor / 2): a quarter LSB of DC.
            CHECK(std::abs(mean(b) - mean(a)) < 0.3);
        }
    }
}

TEST_CASE("reSIDfp's combined waveforms change their own chip model only")
{
    // Triangle and sawtooth together, on each model with each model's setting at its
    // weakest and strongest. The strength decides how far the bits pull each other down,
    // so it changes the tone of its own model; the other model plays as before, up to
    // reSIDfp's noise. reSID has no such setting.
    PsidOptions options;
    options.init = combinedWaveInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    struct Knob {
        std::string_view name;
        ChipModel chip;
    };
    const Knob knobs[] = {
        {"6581 combined waveforms", ChipModel::Mos6581},
        {"8580 combined waveforms", ChipModel::Mos8580},
    };
    const auto strength = [](EngineSettings& settings, ChipModel model) -> CombinedWaveforms& {
        auto& values = std::get<ReSidFpSettings>(settings.sound.values);
        return (model == ChipModel::Mos8580 ? values.mos8580 : values.mos6581).combinedWaveforms;
    };
    for (const Knob& knob : knobs) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = std::string(knob.name) + " on a " + modelName(chip);
            CAPTURE(name);
            EngineSettings settings = monoSettings(Engine::ReSidFp);
            settings.chip = chip;
            const RenderResult average = renderPsid(file, settings, halfSecond);
            strength(settings, knob.chip) = CombinedWaveforms::Weak;
            const RenderResult weak = renderPsid(file, settings, halfSecond);
            strength(settings, knob.chip) = CombinedWaveforms::Strong;
            const RenderResult strong = renderPsid(file, settings, halfSecond);
            const double toWeak = relativeDifference(steady(average.samples), steady(weak.samples));
            const double toStrong =
                relativeDifference(steady(average.samples), steady(strong.samples));
            MESSAGE(name << ": average vs weak " << toWeak << ", vs strong " << toStrong);
            if (chip == knob.chip) {
                CHECK(toWeak > 0.05);
                CHECK(toStrong > 0.05);
            } else {
                CHECK(toWeak < 0.01);
                CHECK(toStrong < 0.01);
            }
        }
    }

    // reSID's sound has no such setting at all (a profile is one engine's settings).
    CHECK_FALSE(engineCaps(Engine::ReSid).combinedWaveforms);
}

// filteredSawToneInit without resonance and with a lower cutoff register, $030, below the
// tone on an 8580. At full resonance the 8580's filter peak moves across the saw's
// harmonics as the cutoff rises, so the level goes down and up again.
constexpr PokeWrite filteredSawToneNoResonanceInit[] = {
    {0xD418, 0x1F}, {0xD417, 0x01}, {0xD415, 0x00}, {0xD416, 0x06}, {0xD400, 0x45},
    {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
};

TEST_CASE("reSIDfp's filter curve moves the filter of its own chip model only")
{
    const auto curveOf = [](EngineSettings& s, ChipModel model) -> double& {
        auto& values = std::get<ReSidFpSettings>(s.sound.values);
        return (model == ChipModel::Mos8580 ? values.mos8580 : values.mos6581).filterCurve;
    };
    struct Knob {
        std::string_view name;
        ChipModel chip;
        std::span<const PokeWrite> init;
    };
    const Knob knobs[] = {
        {"6581 curve", ChipModel::Mos6581, filteredSawToneInit},
        {"8580 curve", ChipModel::Mos8580, filteredSawToneNoResonanceInit},
    };
    for (const Knob& knob : knobs) {
        PsidOptions options;
        options.init = knob.init;
        const std::vector<std::uint8_t> file = makePsid(options);
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = std::string(knob.name) + " on a " + modelName(chip);
            CAPTURE(name);
            EngineSettings settings = monoSettings(Engine::ReSidFp);
            settings.chip = chip;
            curveOf(settings, knob.chip) = 0.2;
            const RenderResult low = renderPsid(file, settings, halfSecond);
            curveOf(settings, knob.chip) = 0.8;
            const RenderResult high = renderPsid(file, settings, halfSecond);

            const double lowRms = acRms(steady(low.samples));
            const double highRms = acRms(steady(high.samples));
            const double difference = relativeDifference(steady(low.samples), steady(high.samples));
            MESSAGE(name << ": RMS at curve 0.2 / 0.8 " << lowRms << " / " << highRms
                         << ", difference " << difference);
            if (chip == knob.chip) {
                // The 6581's curve brightens upwards, the 8580's darkens (engine_settings.h).
                if (chip == ChipModel::Mos6581) {
                    CHECK(highRms > 1.1 * lowRms);
                } else {
                    CHECK(lowRms > 1.1 * highRms);
                }
            } else {
                // Up to reSIDfp's noise, as with the combined waveforms.
                CHECK(difference < 0.01);
            }
        }
    }
}

TEST_CASE("reSID's filter bias moves the filter of its own chip model only")
{
    EngineSettings settings = monoSettings(Engine::ReSid);
    const auto biasOf = [](EngineSettings& s, ChipModel model) -> double& {
        auto& values = std::get<ReSidSettings>(s.sound.values);
        return (model == ChipModel::Mos8580 ? values.mos8580 : values.mos6581).bias;
    };

    // Each model's bias in turn, on both models: it moves the low-pass cutoff of its own
    // model (up lets more of the saw through, down less) and leaves the other alone.
    struct Knob {
        std::string_view name;
        ChipModel chip;
        double step; // mV
        std::span<const PokeWrite> init;
    };
    const Knob knobs[] = {
        {"6581 bias", ChipModel::Mos6581, 500.0, filteredSawToneInit},
        {"8580 bias", ChipModel::Mos8580, 1000.0, filteredSawToneNoResonanceInit},
    };
    for (const Knob& knob : knobs) {
        PsidOptions options;
        options.init = knob.init;
        const std::vector<std::uint8_t> file = makePsid(options);
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = std::string(knob.name) + " on a " + modelName(chip);
            CAPTURE(name);
            settings = monoSettings(Engine::ReSid);
            settings.chip = chip;
            const RenderResult neutral = renderPsid(file, settings, halfSecond);
            biasOf(settings, knob.chip) = -knob.step;
            const RenderResult lower = renderPsid(file, settings, halfSecond);
            biasOf(settings, knob.chip) = knob.step;
            const RenderResult higher = renderPsid(file, settings, halfSecond);

            const double lowerRms = acRms(steady(lower.samples));
            const double neutralRms = acRms(steady(neutral.samples));
            const double higherRms = acRms(steady(higher.samples));
            MESSAGE(name << ": RMS at -/0/+" << knob.step << " mV " << lowerRms << " / "
                         << neutralRms << " / " << higherRms);
            if (chip == knob.chip) {
                CHECK(relativeDifference(steady(neutral.samples), steady(lower.samples)) > 0.05);
                CHECK(lowerRms < neutralRms);
                CHECK(higherRms > 1.1 * neutralRms);
            } else {
                CHECK(lower.samples == neutral.samples);
                CHECK(higher.samples == neutral.samples);
            }
        }
    }

    // The ends of the accepted ranges still make sound.
    PsidOptions options;
    options.init = filteredSawToneInit;
    const std::vector<std::uint8_t> file = makePsid(options);
    const struct {
        ChipModel chip;
        double max;
    } ranges[] = {
        {ChipModel::Mos6581, maxResidBias6581},
        {ChipModel::Mos8580, maxResidBias8580},
    };
    for (const auto& range : ranges) {
        for (const double bias : {-range.max, range.max}) {
            const std::string chipName = modelName(range.chip);
            CAPTURE(chipName);
            CAPTURE(bias);
            settings = monoSettings(Engine::ReSid);
            settings.chip = range.chip;
            biasOf(settings, range.chip) = bias;
            const RenderResult extreme = renderPsid(file, settings, halfSecond);
            const double rms = acRms(steady(extreme.samples));
            MESSAGE(chipName << " bias " << bias << " mV: RMS " << rms);
            CHECK(rms > 100.0);
        }
    }
}


// RMS of the first difference: the treble, weighted up 6 dB an octave.
double trebleRms(std::span<const short> samples)
{
    double sum = 0.0;
    for (std::size_t i = 1; i < samples.size(); ++i) {
        const double d = static_cast<double>(samples[i]) - samples[i - 1];
        sum += d * d;
    }
    return std::sqrt(sum / static_cast<double>(samples.size() - 1));
}

ReSidSettings& residOf(EngineSettings& settings)
{
    return std::get<ReSidSettings>(settings.sound.values);
}

TEST_CASE("reSID's passband and gain change Resample only")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string chipName = modelName(chip);
        CAPTURE(chipName);
        EngineSettings settings = monoSettings(Engine::ReSid, Sampling::Interpolate);
        settings.chip = chip;
        const RenderResult interpolated = renderPsid(file, settings, halfSecond);
        residOf(settings).passband = 2000.0;
        residOf(settings).resamplerGain = 90.0;
        CHECK(renderPsid(file, settings, halfSecond).samples == interpolated.samples);
        test::setFastSampling(settings, true);
        const RenderResult fast = renderPsid(file, settings, halfSecond);
        residOf(settings) = {.fastSampling = true};
        CHECK(renderPsid(file, settings, halfSecond).samples == fast.samples);

        settings = monoSettings(Engine::ReSid, Sampling::Resample);
        settings.chip = chip;
        const RenderResult reference = renderPsid(file, settings, halfSecond);
        const double referenceRms = acRms(steady(reference.samples));

        // The gain scales the resampler's filter, so the whole output.
        for (const double gain : {90.0, 100.0}) {
            CAPTURE(gain);
            residOf(settings) = {.resamplerGain = gain};
            const double rms = acRms(steady(renderPsid(file, settings, halfSecond).samples));
            MESSAGE(chipName << " gain " << gain << " %: RMS ratio " << rms / referenceRms);
            CHECK(rms / referenceRms == doctest::Approx(gain / 97.0).epsilon(0.002));
        }

        // A lower passband rolls the saw's treble off earlier: the level hardly moves (the
        // low harmonics carry it), the slope between samples does. The FIR gets shorter, so
        // the output also comes a little earlier.
        residOf(settings) = {.passband = 4000.0};
        const RenderResult dull = renderPsid(file, settings, halfSecond);
        const double treble = trebleRms(steady(dull.samples)) / trebleRms(steady(reference.samples));
        MESSAGE(chipName << " passband 4000 Hz: RMS ratio "
                         << acRms(steady(dull.samples)) / referenceRms << ", treble ratio "
                         << treble);
        CHECK(treble < 0.98); // 0.97 on both models: reSID is deterministic
        checkTone(dull.samples);
    }
}

TEST_CASE("reSID's passband stops at 90 % of half the sample rate, as its default does")
{
    // At 44.1 kHz reSID's default is 19845 Hz, not 20 kHz (sid.cc): 20000 and 19845 make the
    // same FIR, and the default the same output as both (the default is today's sound,
    // checked bit for bit against flipsid-render from before the setting, 2026-10-07).
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    EngineSettings settings = monoSettings(Engine::ReSid);
    settings.sampleRate = 44100;
    const RenderResult reference = renderPsid(file, settings, halfSecond);
    residOf(settings).passband = 0.9 * 44100 / 2;
    CHECK(renderPsid(file, settings, halfSecond).samples == reference.samples);
    residOf(settings).passband = 19000.0;
    CHECK(renderPsid(file, settings, halfSecond).samples != reference.samples);
}

TEST_CASE("reSID's resampler plays at the ends of its ranges at every common rate")
{
    // Low passbands make short FIRs, not long ones (sid.cc: the order follows the
    // transition band), so the ends are about sound, not memory.
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const unsigned rate : {44100u, 48000u, 96000u}) {
        for (const double passband : {residPassbandRange.min, residPassbandRange.max}) {
            for (const double gain : {residGainRange.min, residGainRange.max}) {
                CAPTURE(rate);
                CAPTURE(passband);
                CAPTURE(gain);
                EngineSettings settings = monoSettings(Engine::ReSid);
                settings.sampleRate = rate;
                residOf(settings) = {.passband = passband, .resamplerGain = gain};
                const RenderResult result = renderPsid(file, settings, rate / 2);
                const std::span<const short> tone =
                    std::span<const short>(result.samples).subspan(rate / 10);
                const double rms = acRms(tone);
                CHECK(rms > 1000.0);
                CHECK(rms < 20000.0);
                CHECK(estimateFrequency(tone, rate) ==
                      doctest::Approx(sawToneFrequency).epsilon(0.01));
            }
        }
    }
    // Fast resampling builds its table from the same parameters; one corner, it's slow.
    EngineSettings settings = monoSettings(Engine::ReSid);
    residOf(settings) = {.fastSampling = true, .passband = 0.0, .resamplerGain = 100.0};
    checkTone(renderPsid(file, settings, halfSecond).samples);
}

TEST_CASE("reSID's external filter: on is reSID's own sound, off keeps the chip's DC")
{
    // On is reSID's constructor's default (extfilt.cc), so a sound at the default renders
    // what it did before the switch existed (checked bit for bit against flipsid-render
    // from before it, 2026-10-07). Off passes the chip's raw output, Vo = Vi: the ~16 Hz
    // high-pass no longer takes the DC away, and the ~16 kHz low-pass is gone.
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        for (const Variant& variant : variants) {
            if (variant.engine != Engine::ReSid) {
                continue;
            }
            const std::string chipName = modelName(chip);
            CAPTURE(chipName);
            CAPTURE(variant.name);
            EngineSettings settings = settingsFor(variant);
            settings.chip = chip;
            CHECK(residOf(settings).externalFilter);
            const RenderResult reference = renderPsid(file, settings, halfSecond);
            // makeBuilder() always sets it: switching it on again changes nothing.
            CHECK(renderPsid(file, settings, halfSecond,
                             [](sidbuilder& builder) {
                                 dynamic_cast<ReSIDBuilder&>(builder).externalFilter(true);
                             })
                      .samples == reference.samples);

            residOf(settings).externalFilter = false;
            const RenderResult off = renderPsid(file, settings, halfSecond);
            CHECK(off.samples != reference.samples);
            checkTone(off.samples);
            // Off, the output starts at the chip's DC, a step up from silence (and back down
            // when it stops): on the 6581 the silent chip's level, which this tone happens to
            // sit around 0 from; on the 8580 a quarter of full scale, kept all through. On,
            // the low-pass starts from 0 and the high-pass takes the DC away.
            const double dcOn = mean(steady(reference.samples));
            const double dcOff = mean(steady(off.samples));
            const double acOn = acRms(steady(reference.samples));
            const double acOff = acRms(steady(off.samples));
            MESSAGE(chipName << " " << variant.name << ": first sample "
                             << reference.samples.front() << " -> " << off.samples.front()
                             << ", DC " << dcOn << " -> " << dcOff << ", AC RMS " << acOn
                             << " -> " << acOff);
            CHECK(std::abs(reference.samples.front()) < 100);
            CHECK(std::abs(off.samples.front()) > 2000);
            CHECK(std::abs(dcOn) < 0.01 * acOn);
            if (chip == ChipModel::Mos8580) {
                CHECK(std::abs(dcOff) > 3.0 * acOff);
            }
            // The tone itself hardly changes: its level stays within a few percent.
            CHECK(acOff == doctest::Approx(acOn).epsilon(0.05));
        }
    }
}

ReSidFpExperimental& experimentalOf(EngineSettings& settings)
{
    return std::get<ReSidFpSettings>(settings.sound.values).experimental;
}

TEST_CASE("reSIDfp's experimental values default to libresidfp's own")
{
    // The same render with libresidfp's setters called at flipSID's defaults: up to
    // reSIDfp's noise (below 0.001), nothing changes. Each setter alone, as DAC leakage
    // moves this tone by only 0.004..0.009 at 0: all three together would hide it behind
    // the DC blocker's 0.3.
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    using Setter = void (ReSIDfpBuilder::*)(double);
    struct Value {
        std::string_view name;
        Setter setter;
        double flipsidDefault;
        double elsewhere;
        ChipModel chip;
        double atLeast; // the difference "elsewhere" makes
    };
    const ReSidFpExperimental d;
    const Value values[] = {
        {"DAC leakage on a 6581", &ReSIDfpBuilder::dacLeakage, d.dacLeakage, 0.0,
         ChipModel::Mos6581, 0.005},
        {"DAC leakage on an 8580", &ReSIDfpBuilder::dacLeakage, d.dacLeakage, 0.0,
         ChipModel::Mos8580, 0.002},
        {"6581 offset on a 6581", &ReSIDfpBuilder::offset6581, d.offset6581, 0.0,
         ChipModel::Mos6581, 0.05},
        {"DC blocker on a 6581", &ReSIDfpBuilder::dcbRes, d.dcbRes, 1.0, ChipModel::Mos6581,
         0.1},
        {"DC blocker on an 8580", &ReSIDfpBuilder::dcbRes, d.dcbRes, 1.0, ChipModel::Mos8580,
         0.1},
    };
    const auto call = [](Setter setter, double value) {
        return [=](sidbuilder& builder) {
            (dynamic_cast<ReSIDfpBuilder&>(builder).*setter)(value);
        };
    };
    for (const Value& value : values) {
        CAPTURE(value.name);
        EngineSettings settings = monoSettings(Engine::ReSidFp);
        settings.chip = value.chip;
        const RenderResult untouched = renderPsid(file, settings, halfSecond);
        const RenderResult atDefault =
            renderPsid(file, settings, halfSecond, call(value.setter, value.flipsidDefault));
        const RenderResult elsewhere =
            renderPsid(file, settings, halfSecond, call(value.setter, value.elsewhere));
        const double same = relativeDifference(untouched.samples, atDefault.samples);
        const double other = relativeDifference(untouched.samples, elsewhere.samples);
        MESSAGE(value.name << ": at the default " << same << ", elsewhere " << other);
        CHECK(same < 0.002);
        CHECK(other > value.atLeast);
    }
}

TEST_CASE("reSIDfp's experimental values change the sound")
{
    // From the start, not steady(): the offset and the DC blocker mostly move the DC step
    // the gate makes, which the DC blocker then takes away.
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    struct Knob {
        std::string_view name;
        double ReSidFpExperimental::*value;
        double to;
        ChipModel chip;
        double atLeast; // 0: no change, up to reSIDfp's noise
    };
    const Knob knobs[] = {
        // Small, as the preset fits found (DESIGN §2.4): about 0.009 (6581) and 0.004 (8580)
        // on this tone, where reSIDfp's noise between two renders is below 0.001.
        {"DAC leakage on a 6581", &ReSidFpExperimental::dacLeakage, 0.0, ChipModel::Mos6581, 0.005},
        {"DAC leakage on an 8580", &ReSidFpExperimental::dacLeakage, 0.0, ChipModel::Mos8580, 0.002},
        // The gate's DC step drops by a third.
        {"6581 offset on a 6581", &ReSidFpExperimental::offset6581, 0.0, ChipModel::Mos6581, 0.05},
        {"6581 offset on an 8580", &ReSidFpExperimental::offset6581, 0.0, ChipModel::Mos8580, 0.0},
        // The DC step decays ten times faster.
        {"DC blocker on a 6581", &ReSidFpExperimental::dcbRes, 1.0, ChipModel::Mos6581, 0.1},
        {"DC blocker on an 8580", &ReSidFpExperimental::dcbRes, 1.0, ChipModel::Mos8580, 0.1},
    };
    for (const Knob& knob : knobs) {
        CAPTURE(knob.name);
        EngineSettings settings = monoSettings(Engine::ReSidFp);
        settings.chip = knob.chip;
        const RenderResult reference = renderPsid(file, settings, halfSecond);
        experimentalOf(settings).*knob.value = knob.to;
        const RenderResult changed = renderPsid(file, settings, halfSecond);
        const double difference = relativeDifference(reference.samples, changed.samples);
        MESSAGE(knob.name << ": difference " << difference << ", DC "
                          << mean(reference.samples) << " -> " << mean(changed.samples));
        if (knob.atLeast > 0.0) {
            CHECK(difference > knob.atLeast);
        } else {
            CHECK(difference < 0.002);
        }
    }
}

} // namespace
} // namespace flipsid
