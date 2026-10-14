// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/engines: the Lankila engine (Antti Lankila's resid-fp from libsidplayfp 0.1.1,
// lankila_builder.h) renders the hand-made PSIDs in tests/fixtures/psid_fixture.h: the
// same every time, with its presets and filter values audibly applied, on every chip of a
// tune and every thread on its own (lib/cmake/residfp-2011 gives each chip its own tables),
// at every sample rate, and at the corners of the accepted value ranges.
//
// engines_render_test.cpp runs the tests every engine shares (tone, pitch, cyclesPerSample,
// filter switch, digi boost) on this one too.

#include "fixtures/engine_fixture.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_builder.h>
#include <flipsid/engines/lankila_presets.h>

#include <doctest/doctest.h>
#include <residfp2011/sid.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

constexpr unsigned sampleRate = 48000;
constexpr std::size_t halfSecond = sampleRate / 2;

std::span<const short> steady(const std::vector<short>& samples, unsigned rate = sampleRate)
{
    return std::span<const short>(samples).subspan(rate / 10);
}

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

EngineSettings lankilaSettings(ChipModel chip, Sampling sampling = Sampling::Resample)
{
    EngineSettings settings = monoSettings(Engine::Lankila, sampling);
    settings.chip = chip;
    return settings;
}

LankilaPreset presetFor(ChipModel model, std::string_view key)
{
    const std::optional<LankilaPreset> preset = lankilaPresetFromKey(model, key);
    REQUIRE(preset.has_value());
    return *preset;
}

std::string modelName(ChipModel chip)
{
    return chip == ChipModel::Mos8580 ? "8580" : "6581";
}

std::vector<std::uint8_t> filteredSawTone(std::uint16_t flags = palMos6581)
{
    PsidOptions options;
    options.init = filteredSawToneInit;
    options.flags = flags;
    return makePsid(options);
}

// The filter at its hardest: all three voices loud through it at full resonance, low-pass
// and band-pass, with the play routine sweeping the cutoff's high byte up by 5 a frame
// (all of it in a second on PAL).
//
//   1003  A5 FB      play:  lda $fb
//   1005  18                clc
//   1006  69 05             adc #$05
//   1008  85 FB             sta $fb
//   100A  8D 16 D4          sta $d416
//   100D  60                rts
constexpr PokeWrite filterStressInit[] = {
    {0x00FB, 0x00}, {0xD418, 0x3F}, {0xD417, 0xF7}, {0xD415, 0x07}, {0xD416, 0x00},
    {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
    {0xD407, 0x00}, {0xD408, 0x0B}, {0xD409, 0x00}, {0xD40A, 0x08}, {0xD40C, 0x00},
    {0xD40D, 0xF0}, {0xD40B, 0x41}, {0xD40E, 0x00}, {0xD40F, 0x05}, {0xD413, 0x00},
    {0xD414, 0xF0}, {0xD412, 0x11},
};
constexpr std::uint8_t filterStressPlay[] = {
    0xA5, 0xFB, 0x18, 0x69, 0x05, 0x85, 0xFB, 0x8D, 0x16, 0xD4, 0x60,
};

std::vector<std::uint8_t> filterStress(std::uint16_t flags = palMos6581)
{
    PsidOptions options;
    options.init = filterStressInit;
    options.play = filterStressPlay;
    options.flags = flags;
    return makePsid(options);
}

TEST_CASE("Lankila plays the saw tone on both models with both sampling methods")
{
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Sampling sampling : {Sampling::Resample, Sampling::Interpolate}) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = modelName(chip) +
                                     (sampling == Sampling::Resample ? " resample" : " interpolate");
            CAPTURE(name);
            const RenderResult result = renderPsid(file, lankilaSettings(chip, sampling), halfSecond);
            CHECK(result.sids == 1);
            const double rms = acRms(steady(result.samples));
            MESSAGE(name << ": RMS " << rms << ", " << result.seconds << " s");
            CHECK(rms > 1000.0);
            CHECK(estimateFrequency(steady(result.samples), sampleRate) ==
                  doctest::Approx(sawToneFrequency).epsilon(0.01));
        }
    }
}

TEST_CASE("Lankila plays at about reSIDfp's level on both models")
{
    // The output gain per model (lankila_emu.cpp): at unity Lankila was +1.2 dB (6581) and
    // +3.3 dB (8580) above reSIDfp on this tone, so the upper bound catches a lost gain.
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::string name = modelName(chip);
        CAPTURE(name);
        EngineSettings settings = lankilaSettings(chip);
        const double lankila = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        settings.sound = defaultSound(Engine::ReSidFp);
        const double residfp = acRms(steady(renderPsid(file, settings, halfSecond).samples));
        const double db = 20.0 * std::log10(lankila / residfp);
        MESSAGE(name << ": Lankila is " << db << " dB against reSIDfp");
        CHECK(db > -2.0);
        CHECK(db < 1.0);
    }
}

TEST_CASE("Lankila renders the same every time")
{
    const std::vector<std::uint8_t> file = filteredSawTone();
    for (const Sampling sampling : {Sampling::Resample, Sampling::Interpolate}) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const EngineSettings settings = lankilaSettings(chip, sampling);
            const RenderResult first = renderPsid(file, settings, halfSecond);
            const RenderResult second = renderPsid(file, settings, halfSecond);
            CHECK(first.samples == second.samples);
        }
    }
}

TEST_CASE("Lankila presets change their own model's sound only")
{
    struct Case {
        ChipModel model;
        std::string_view key;
    };
    const Case cases[] = {
        {ChipModel::Mos6581, "grue-6581r4ar-3488"},
        {ChipModel::Mos6581, "trurl-6581r3-4885"},
        {ChipModel::Mos8580, "trurl-8580r5-3691"},
    };
    for (const Case& preset : cases) {
        for (const ChipModel chip : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            const std::string name = std::string(preset.key) + " on a " + modelName(chip);
            CAPTURE(name);
            EngineSettings settings = lankilaSettings(chip);
            const std::vector<std::uint8_t> file = filterStress();
            const RenderResult plain = renderPsid(file, settings, halfSecond);
            applyLankilaPreset(test::lankilaOf(settings), preset.model, presetFor(preset.model, preset.key));
            const RenderResult withPreset = renderPsid(file, settings, halfSecond);
            const double difference = relativeDifference(steady(plain.samples), steady(withPreset.samples));
            MESSAGE(name << ": " << difference << " from Default");
            if (chip == preset.model) {
                CHECK(difference > 0.05);
            } else {
                CHECK(withPreset.samples == plain.samples);
            }
        }
    }
}

TEST_CASE("every Lankila value changes the sound of its model")
{
    // Each value on its own moved from the default towards the other end of its range.
    // The distortion acts on the 6581's mixed output above its point, which the filter's
    // outputs, pulled negative by the voices' DC level, hardly reach: it gets the same
    // three voices unfiltered, which sum to about 4e6 at full volume.
    struct Knob {
        std::string_view name;
        ChipModel chip;
        void (*apply)(EngineSettings&);
        bool unfiltered = false;
    };
    const Knob knobs[] = {
        {"attenuation", ChipModel::Mos6581, [](EngineSettings& s) { test::lankilaOf(s).mos6581.attenuation = 0.8; }},
        {"distortion nonlinearity", ChipModel::Mos6581,
         [](EngineSettings& s) { test::lankilaOf(s).mos6581.distortionNonlinearity = 1.0e6; }, true},
        {"voice nonlinearity", ChipModel::Mos6581,
         [](EngineSettings& s) { test::lankilaOf(s).mos6581.voiceNonlinearity = 0.92; }},
        {"base resistance", ChipModel::Mos6581,
         [](EngineSettings& s) { test::lankilaOf(s).mos6581.baseResistance = 5.0e5; }},
        {"offset", ChipModel::Mos6581, [](EngineSettings& s) { test::lankilaOf(s).mos6581.offset = 1.0e7; }},
        {"steepness", ChipModel::Mos6581, [](EngineSettings& s) { test::lankilaOf(s).mos6581.steepness = 1.01; }},
        {"minimum FET resistance", ChipModel::Mos6581,
         [](EngineSettings& s) { test::lankilaOf(s).mos6581.minimumFetResistance = 8.0e3; }},
        {"k", ChipModel::Mos8580, [](EngineSettings& s) { test::lankilaOf(s).mos8580.k = 10.0; }},
        {"b", ChipModel::Mos8580, [](EngineSettings& s) { test::lankilaOf(s).mos8580.b = 500.0; }},
    };
    std::vector<PokeWrite> unfilteredInit(std::begin(filterStressInit), std::end(filterStressInit));
    for (PokeWrite& write : unfilteredInit) {
        if (write.address == 0xD417) {
            write.value = 0xF0; // full resonance, no voice routed
        }
    }
    PsidOptions unfilteredOptions;
    unfilteredOptions.init = unfilteredInit;
    const std::vector<std::uint8_t> unfiltered = makePsid(unfilteredOptions);
    const std::vector<std::uint8_t> filtered = filterStress();
    for (const Knob& knob : knobs) {
        const std::string name(knob.name);
        CAPTURE(name);
        const std::vector<std::uint8_t>& file = knob.unfiltered ? unfiltered : filtered;
        EngineSettings settings = lankilaSettings(knob.chip);
        const RenderResult plain = renderPsid(file, settings, halfSecond);
        knob.apply(settings);
        REQUIRE(isValid(settings));
        const RenderResult changed = renderPsid(file, settings, halfSecond);
        const double difference = relativeDifference(steady(plain.samples), steady(changed.samples));
        MESSAGE(name << ": " << difference);
        CHECK(difference > 0.01);
    }
}

// Two engines, each with its own builder, played in turn on one thread, as an A/B
// comparison does: each must sound as it does alone. resid-fp's tables were process-wide,
// so the second chip's model and voice nonlinearity used to replace the first one's.
TEST_CASE("Lankila chips in two engines don't disturb each other")
{
    struct Side {
        EngineSettings settings;
        std::vector<std::uint8_t> file;
    };
    Side sides[2] = {
        {lankilaSettings(ChipModel::Mos6581), filterStress()},
        {lankilaSettings(ChipModel::Mos8580), filterStress(palMos8580)},
    };
    applyLankilaPreset(test::lankilaOf(sides[0].settings), ChipModel::Mos6581,
                       presetFor(ChipModel::Mos6581, "grue-6581r4ar-3488"));

    std::vector<short> alone[2];
    for (int i = 0; i < 2; ++i) {
        alone[i] = renderPsid(sides[i].file, sides[i].settings, halfSecond).samples;
    }

    // Both set up before either plays, then played in turn.
    std::unique_ptr<sidbuilder> builders[2];
    std::unique_ptr<SidTune> tunes[2];
    std::unique_ptr<sidplayfp> engines[2];
    for (int i = 0; i < 2; ++i) {
        std::string error;
        builders[i] = makeBuilder(sides[i].settings, error);
        REQUIRE_MESSAGE(builders[i] != nullptr, error);
        tunes[i] = std::make_unique<SidTune>(sides[i].file.data(),
                                             static_cast<uint_least32_t>(sides[i].file.size()));
        tunes[i]->selectSong(0);
        SidConfig config = makeSidConfig(sides[i].settings, builders[i].get());
        config.powerOnDelay = 0;
        engines[i] = std::make_unique<sidplayfp>();
        REQUIRE(engines[i]->config(config));
        REQUIRE(engines[i]->load(tunes[i].get()));
        applyAfterLoad(*engines[i], *builders[i], sides[i].settings);
    }
    // As render() does, but a play() call on each engine in turn.
    std::vector<short> together[2];
    std::vector<short> buffer(static_cast<std::size_t>(engines[0]->getBufSize(5000)));
    while (together[0].size() < halfSecond || together[1].size() < halfSecond) {
        for (int i = 0; i < 2; ++i) {
            const int produced = engines[i]->play(5000);
            REQUIRE(produced >= 0);
            REQUIRE(static_cast<std::size_t>(produced) <= buffer.size());
            const unsigned mixed = engines[i]->mix(buffer.data(), static_cast<unsigned>(produced));
            together[i].insert(together[i].end(), buffer.begin(), buffer.begin() + mixed);
        }
    }
    for (int i = 0; i < 2; ++i) {
        together[i].resize(halfSecond);
        CHECK(together[i] == alone[i]);
    }
}

// A 2SID tune with a 6581 and an 8580 (the PSID header's second-SID model bits): each
// chip must sound as it does next to a chip of its own model. Stereo puts
// left = first + second / 2 and right = first / 2 + second, so 2 x left - right is
// 1.5 x the first chip's output, and 2 x right - left the second's, up to the mixer's
// rounding.
TEST_CASE("Lankila plays a mixed 6581 + 8580 2SID tune with each chip on its own")
{
    // The filtered saw on the first SID, the filter stress on the second.
    std::vector<PokeWrite> init(std::begin(filteredSawToneInit), std::end(filteredSawToneInit));
    for (const PokeWrite& write : filterStressInit) {
        init.push_back(write.address >= 0xD400 ? PokeWrite{static_cast<std::uint16_t>(write.address + 0x20), write.value}
                                               : write);
    }
    const auto tune = [&init](std::uint16_t flags) {
        PsidOptions options;
        options.init = init;
        options.secondSid = 0x42; // $D420
        options.flags = flags;
        return makePsid(options);
    };
    constexpr std::uint16_t second6581 = 0x0040;
    constexpr std::uint16_t second8580 = 0x0080;
    const std::vector<std::uint8_t> mixed = tune(palMos6581 | second8580);
    const std::vector<std::uint8_t> all6581 = tune(palMos6581 | second6581);
    const std::vector<std::uint8_t> all8580 = tune(palMos8580 | second8580);

    EngineSettings settings = lankilaSettings(ChipModel::Auto);
    settings.stereo = true;
    // A 6581 voice nonlinearity of its own, so the models' tables differ in that too.
    applyLankilaPreset(test::lankilaOf(settings), ChipModel::Mos6581, presetFor(ChipModel::Mos6581, "grue-6581r4ar-3488"));

    const RenderResult mixedResult = renderPsid(mixed, settings, halfSecond);
    const RenderResult result6581 = renderPsid(all6581, settings, halfSecond);
    const RenderResult result8580 = renderPsid(all8580, settings, halfSecond);
    REQUIRE(mixedResult.sids == 2);

    // chip 0 or 1 of a stereo render, times 1.5 and the mixer's scale.
    const auto chip = [](const std::vector<short>& stereo, int index) {
        std::vector<int> out(stereo.size() / 2);
        for (std::size_t i = 0; i < out.size(); ++i) {
            const int left = stereo[2 * i];
            const int right = stereo[2 * i + 1];
            out[i] = index == 0 ? 2 * left - right : 2 * right - left;
        }
        return out;
    };
    const auto compare = [](const std::vector<int>& a, const std::vector<int>& b) {
        REQUIRE(a.size() == b.size());
        int largest = 0;
        double sum = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            largest = std::max(largest, std::abs(a[i] - b[i]));
            sum += static_cast<double>(a[i]) * a[i];
        }
        return std::pair{largest, std::sqrt(sum / static_cast<double>(a.size()))};
    };
    const auto [first, firstRms] = compare(chip(mixedResult.samples, 0), chip(result6581.samples, 0));
    const auto [second, secondRms] = compare(chip(mixedResult.samples, 1), chip(result8580.samples, 1));
    MESSAGE("6581 differs by up to " << first << " (RMS " << firstRms << "), 8580 by up to "
                                     << second << " (RMS " << secondRms << ")");
    CHECK(firstRms > 1000.0);
    CHECK(secondRms > 1000.0);
    // The mixer truncates each channel, by less than 1 either way, so 2 x left - right is
    // off by less than 3 in each render, and two renders differ by 5 at most.
    CHECK(first <= 5);
    CHECK(second <= 5);
}

TEST_CASE("Lankila renders the same on concurrent threads as alone")
{
    // Different voice nonlinearities rebuild each chip's waveform tables differently; with
    // resid-fp's process-wide tables the threads overwrote each other's.
    const std::vector<std::uint8_t> file = filterStress();
    EngineSettings settings[2] = {lankilaSettings(ChipModel::Mos6581), lankilaSettings(ChipModel::Mos6581)};
    test::lankilaOf(settings[0]).mos6581.voiceNonlinearity = 0.9;
    test::lankilaOf(settings[1]).mos6581.voiceNonlinearity = 1.0;
    std::vector<short> alone[2];
    for (int i = 0; i < 2; ++i) {
        alone[i] = renderPsid(file, settings[i], halfSecond).samples;
    }
    CHECK(alone[0] != alone[1]);

    for (int round = 0; round < 2; ++round) {
        std::vector<short> concurrent[2];
        {
            std::vector<std::thread> threads;
            for (int i = 0; i < 2; ++i) {
                threads.emplace_back([&file, &settings, &concurrent, i] {
                    concurrent[i] = renderPsid(file, settings[i], halfSecond).samples;
                });
            }
            for (std::thread& thread : threads) {
                thread.join();
            }
        }
        for (int i = 0; i < 2; ++i) {
            CHECK(concurrent[i] == alone[i]);
        }
    }
}

TEST_CASE("Lankila works at every sample rate")
{
    // libsidplayfp's whole range and the rates audio devices use. Resampling's FIR doesn't
    // fit resid-fp's ring buffer below about 15 kHz, so the emu interpolates there.
    const std::uint32_t rates[] = {8000,  11025, 16000, 22050,  32000,  44100,
                                   48000, 64000, 88200, 96000, 176400, 192000};
    const std::vector<std::uint8_t> file = makeSawTonePsid();
    for (const Sampling sampling : {Sampling::Resample, Sampling::Interpolate}) {
        for (const std::uint32_t rate : rates) {
            const std::string name = std::to_string(rate) +
                                     (sampling == Sampling::Resample ? " Hz resample" : " Hz interpolate");
            CAPTURE(name);
            EngineSettings settings = lankilaSettings(ChipModel::Mos6581, sampling);
            settings.sampleRate = rate;
            const RenderResult result = renderPsid(file, settings, rate / 4);
            const std::span<const short> tail = steady(result.samples, rate);
            const double rms = acRms(tail);
            MESSAGE(name << ": RMS " << rms << ", " << result.setupSeconds << " s to set up");
            CHECK(rms > 1000.0);
            CHECK(estimateFrequency(tail, rate) == doctest::Approx(sawToneFrequency).epsilon(0.01));
        }
    }
}

// Whether a render still makes sound to the end, without being stuck at a level: a NaN in
// the filter would silence the chip for good (the output converts it to 0 or -32768).
void checkAlive(const std::vector<short>& samples, const std::string& name)
{
    const std::span<const short> tail = std::span<const short>(samples).last(sampleRate / 10);
    const auto [low, high] = std::ranges::minmax(tail);
    const double rms = acRms(tail);
    int clipped = 0;
    for (const short s : samples) {
        clipped += (s == 32767 || s == -32768) ? 1 : 0;
    }
    MESSAGE(name << ": RMS of the last 0.1 s " << rms << ", " << low << ".." << high << ", "
                 << clipped << " clipped");
    CHECK(rms > 100.0);
    CHECK(high > low);
    CHECK(clipped < static_cast<int>(samples.size() / 100));
}

TEST_CASE("Lankila stays finite at the ends of its value ranges")
{
    // Each value at each end, the others at their defaults; then the corners that make the
    // 6581's filter fastest and slowest, with the cutoff swept over everything.
    const LankilaRanges6581& r = lankilaRanges6581;
    struct Knob {
        std::string_view name;
        double Lankila6581::*value;
        ValueRange range;
    };
    const Knob knobs[] = {
        {"attenuation", &Lankila6581::attenuation, r.attenuation},
        {"distortion nonlinearity", &Lankila6581::distortionNonlinearity, r.distortionNonlinearity},
        {"voice nonlinearity", &Lankila6581::voiceNonlinearity, r.voiceNonlinearity},
        {"base resistance", &Lankila6581::baseResistance, r.baseResistance},
        {"offset", &Lankila6581::offset, r.offset},
        {"steepness", &Lankila6581::steepness, r.steepness},
        {"minimum FET resistance", &Lankila6581::minimumFetResistance, r.minimumFetResistance},
    };
    const std::vector<std::uint8_t> file6581 = filterStress();
    const std::size_t oneSecond = sampleRate;
    for (const Knob& knob : knobs) {
        for (const double value : {knob.range.min, knob.range.max}) {
            const std::string name = std::string(knob.name) + " " + std::to_string(value);
            CAPTURE(name);
            EngineSettings settings = lankilaSettings(ChipModel::Mos6581);
            test::lankilaOf(settings).mos6581.*knob.value = value;
            REQUIRE(isValid(settings));
            checkAlive(renderPsid(file6581, settings, oneSecond).samples, name);
        }
    }

    // Fastest: every resistance at its lowest and the FET curve at its steepest, so that
    // large filter states drive fastexp() far below its range; and the loudest feedback.
    EngineSettings fastest = lankilaSettings(ChipModel::Mos6581);
    test::lankilaOf(fastest).mos6581 = {.attenuation = r.attenuation.max,
                           .distortionNonlinearity = r.distortionNonlinearity.min,
                           .voiceNonlinearity = r.voiceNonlinearity.min,
                           .baseResistance = r.baseResistance.min,
                           .offset = r.offset.min,
                           .steepness = r.steepness.max,
                           .minimumFetResistance = r.minimumFetResistance.min};
    EngineSettings slowest = lankilaSettings(ChipModel::Mos6581);
    test::lankilaOf(slowest).mos6581 = {.attenuation = r.attenuation.min,
                           .distortionNonlinearity = r.distortionNonlinearity.max,
                           .voiceNonlinearity = r.voiceNonlinearity.max,
                           .baseResistance = r.baseResistance.max,
                           .offset = r.offset.max,
                           .steepness = r.steepness.min,
                           .minimumFetResistance = r.minimumFetResistance.max};
    // The steepest FET curve with the presets' resistances.
    EngineSettings steep = lankilaSettings(ChipModel::Mos6581);
    test::lankilaOf(steep).mos6581.steepness = r.steepness.max;
    for (const auto& [name, settings] :
         {std::pair{std::string("fastest 6581"), fastest}, std::pair{std::string("slowest 6581"), slowest},
          std::pair{std::string("steepest 6581"), steep}}) {
        CAPTURE(name);
        REQUIRE(isValid(settings));
        checkAlive(renderPsid(file6581, settings, oneSecond).samples, name);
    }

    const std::vector<std::uint8_t> file8580 = filterStress(palMos8580);
    const LankilaRanges8580& r8580 = lankilaRanges8580;
    for (const double k : {r8580.k.min, r8580.k.max}) {
        for (const double b : {r8580.b.min, r8580.b.max}) {
            const std::string name = "8580 k " + std::to_string(k) + ", b " + std::to_string(b);
            CAPTURE(name);
            EngineSettings settings = lankilaSettings(ChipModel::Mos8580);
            test::lankilaOf(settings).mos8580 = {.k = k, .b = b};
            REQUIRE(isValid(settings));
            checkAlive(renderPsid(file8580, settings, oneSecond).samples, name);
        }
    }
}

TEST_CASE("every Lankila preset stays finite under the filter stress")
{
    for (const ChipModel model : {ChipModel::Mos6581, ChipModel::Mos8580}) {
        const std::size_t count = model == ChipModel::Mos6581 ? lankilaPresets6581().size()
                                                              : lankilaPresets8580().size();
        const std::vector<std::uint8_t> file =
            filterStress(model == ChipModel::Mos6581 ? palMos6581 : palMos8580);
        for (std::size_t i = 0; i < count; ++i) {
            const auto preset = static_cast<LankilaPreset>(i);
            const std::string name(lankilaPresetName(model, preset));
            CAPTURE(name);
            EngineSettings settings = lankilaSettings(model);
            applyLankilaPreset(test::lankilaOf(settings), model, preset);
            checkAlive(renderPsid(file, settings, sampleRate).samples, name);
        }
    }
}

TEST_CASE("Lankila's filter values reach chips that already exist")
{
    // The player keeps the builder across tunes, and libsidplayfp keeps its chips: new
    // values must reach those too, not only chips created later.
    const std::vector<std::uint8_t> file = filterStress();
    EngineSettings settings = lankilaSettings(ChipModel::Mos6581);
    applyLankilaPreset(test::lankilaOf(settings), ChipModel::Mos6581, presetFor(ChipModel::Mos6581, "grue-6581r4ar-3488"));
    const std::vector<short> expected = renderPsid(file, settings, halfSecond).samples;

    std::string error;
    const EngineSettings defaults = lankilaSettings(ChipModel::Mos6581);
    std::unique_ptr<sidbuilder> builder = makeBuilder(defaults, error);
    REQUIRE(builder != nullptr);
    SidTune tune(file.data(), static_cast<uint_least32_t>(file.size()));
    tune.selectSong(0);
    SidConfig config = makeSidConfig(defaults, builder.get());
    config.powerOnDelay = 0;
    sidplayfp engine;
    REQUIRE(engine.config(config));
    REQUIRE(engine.load(&tune));
    REQUIRE(builder->usedDevices() == 1);
    // As a profile change does it: on the existing builder, then reload.
    auto* lankila = dynamic_cast<LankilaBuilder*>(builder.get());
    REQUIRE(lankila != nullptr);
    lankila->filter6581(test::lankilaOf(settings).mos6581);
    REQUIRE(engine.load(&tune));
    applyAfterLoad(engine, *builder, settings);
    CHECK(render(engine, halfSecond) == expected);
}

TEST_CASE("Lankila chips clocked in different pieces return the same sample counts")
{
    // libsidplayfp's Player::play() takes the sample count from the last chip only and
    // mixes that many from every chip's buffer, so the chips of a 2SID tune must agree
    // however their register accesses split the cycles. With resid-fp's float sample
    // phase they didn't at NTSC 32 and 64 kHz (a step just below a power of two):
    // lib/cmake/residfp-2011 keeps the phase in double.
    constexpr float ntscClock = 1022727.f;
    constexpr residfp2011::cycle_count cyclesPerCall = 20000;
    for (const float rate : {32000.f, 64000.f}) {
        CAPTURE(rate);
        auto whole = std::make_unique<residfp2011::SIDFP>();
        auto pieces = std::make_unique<residfp2011::SIDFP>();
        REQUIRE(whole->set_sampling_parameters(ntscClock, residfp2011::SAMPLE_INTERPOLATE, rate));
        REQUIRE(pieces->set_sampling_parameters(ntscClock, residfp2011::SAMPLE_INTERPOLATE, rate));
        std::vector<short> buffer(8192);
        std::minstd_rand random(1);
        std::uniform_int_distribution<residfp2011::cycle_count> piece(1, 400);
        int mismatches = 0;
        for (int call = 0; call < 1000; ++call) {
            residfp2011::cycle_count left = cyclesPerCall;
            const int wholeCount =
                whole->clock(left, buffer.data(), static_cast<int>(buffer.size()));
            REQUIRE(left == 0);
            int piecesCount = 0;
            residfp2011::cycle_count remaining = cyclesPerCall;
            while (remaining > 0) {
                const residfp2011::cycle_count run = std::min(piece(random), remaining);
                residfp2011::cycle_count runLeft = run;
                piecesCount += pieces->clock(runLeft, buffer.data() + piecesCount,
                                             static_cast<int>(buffer.size()) - piecesCount);
                REQUIRE(runLeft == 0);
                remaining -= run;
            }
            mismatches += wholeCount != piecesCount ? 1 : 0;
        }
        CHECK(mismatches == 0);
    }
}

} // namespace
} // namespace flipsid
