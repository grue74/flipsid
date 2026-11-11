// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// OutputStage (what the device callback does) driven by hand, and AudioOutput on
// miniaudio's null backend, which consumes audio in real time without any hardware.

#include <flipsid/common/audio_ring.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/output/output_stage.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

// The device's events, without the callback thread's report (Linux, #200; the null device
// on macOS, #427), which a started device makes once.
std::vector<AudioOutput::Event> deviceEvents(AudioOutput& output)
{
    std::vector<AudioOutput::Event> events = output.pollEvents();
    std::erase(events, AudioOutput::Event::CallbackThread);
    return events;
}

constexpr std::uint32_t testRate = 48000;
constexpr std::size_t rampFrames = 240; // OutputStage::rampMs at 48 kHz

// Mono frames i = first, first + 1, ... with values that stay well inside [-1, 1].
std::vector<float> ramp(std::size_t first, std::size_t count)
{
    std::vector<float> data(count);
    for (std::size_t i = 0; i < count; ++i) {
        data[i] = static_cast<float>((first + i) % 1024) / 2048.0f - 0.25f;
    }
    return data;
}

float rampValue(std::size_t frame)
{
    return ramp(frame, 1)[0];
}

// Runs the stage over an empty ring until the initial fade-in has finished, so later
// buffers come out exact. The ring must be at its end-of-stream mark (e.g. fresh).
void settle(OutputStage& stage)
{
    std::vector<float> out(1024 * 2);
    stage.process(out.data(), 1024);
}

std::vector<float> process(OutputStage& stage, std::uint32_t frames, std::uint32_t channels = 1)
{
    std::vector<float> out(std::size_t{frames} * channels, 123.0f);
    stage.process(out.data(), frames);
    return out;
}

TEST_CASE("OutputStage passes frames through at unity gain")
{
    AudioRing ring(1024, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    const auto in = ramp(0, 300);
    REQUIRE(ring.write(in.data(), 300) == 300);
    const auto out = process(stage, 300);
    CHECK(out == in);
    CHECK(stage.framesPlayed() == 300);
    CHECK(stage.underrunFrames() == 0);
    CHECK(stage.underrunEvents() == 0);
    CHECK(ring.framesReadable() == 0);
}

TEST_CASE("OutputStage fades in the first audio")
{
    AudioRing ring(1024, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);

    const std::vector<float> in(512, 0.5f);
    REQUIRE(ring.write(in.data(), 512) == 512);
    const auto out = process(stage, 512);
    CHECK(out[0] > 0.0f);
    CHECK(out[0] < 0.01f);
    for (std::size_t i = 1; i < rampFrames; ++i) {
        REQUIRE(out[i] > out[i - 1]);
    }
    for (std::size_t i = rampFrames - 1; i < 512; ++i) {
        REQUIRE(out[i] == 0.5f);
    }
}

TEST_CASE("OutputStage scales by the volume and clips")
{
    AudioRing ring(4096, 2);
    OutputStage stage;
    stage.bind(&ring, testRate);
    stage.setVolume(0.5f);
    settle(stage);

    const std::vector<float> in = {0.8f, -0.8f, 0.25f, -1.0f};
    REQUIRE(ring.write(in.data(), 2) == 2);
    auto out = process(stage, 2, 2);
    CHECK(out == std::vector<float>{0.4f, -0.4f, 0.125f, -0.5f});

    stage.setVolume(2.0f);
    std::vector<float> loud(2 * 1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        loud[2 * i] = 0.8f;
        loud[2 * i + 1] = -0.3f;
    }
    REQUIRE(ring.write(loud.data(), 1000) == 1000);
    out = process(stage, 1000, 2);
    // The ramp from 0.5 to 2 goes through without a jump...
    for (std::size_t i = 1; i < rampFrames; ++i) {
        REQUIRE(out[2 * i + 1] <= out[2 * (i - 1) + 1]);
    }
    // ...and then 1.6 clips while -0.6 doesn't.
    CHECK(out[2 * 999] == 1.0f);
    CHECK(out[2 * 999 + 1] == doctest::Approx(-0.6f));

    stage.setVolume(-1.0f);
    CHECK(stage.volume() == 0.0f);
    stage.setVolume(std::nanf(""));
    CHECK(stage.volume() == 0.0f);
    stage.setVolume(100.0f);
    CHECK(stage.volume() == OutputStage::maxVolume);
}

TEST_CASE("OutputStage mute silences the output but keeps consuming")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    const auto in = ramp(0, 2000);
    REQUIRE(ring.write(in.data(), 2000) == 2000);
    stage.setMuted(true);
    auto out = process(stage, 480);
    CHECK(std::abs(out[0]) > 0.0f); // still fading out
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == 0.0f);
    }
    out = process(stage, 480);
    CHECK(out == std::vector<float>(480, 0.0f));
    CHECK(stage.framesPlayed() == 960);
    CHECK(stage.muted());

    stage.setMuted(false);
    process(stage, 480);
    out = process(stage, 10);
    CHECK(out == ramp(1440, 10)); // playback time moved on while muted
}

TEST_CASE("OutputStage local output off silences like mute, apart from the user's mute")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);
    CHECK(stage.localOutput());

    const auto in = ramp(0, 2000);
    REQUIRE(ring.write(in.data(), 2000) == 2000);
    stage.setLocalOutput(false);
    auto out = process(stage, 480);
    CHECK(std::abs(out[0]) > 0.0f); // fades out, no click
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == 0.0f);
    }
    CHECK(stage.framesPlayed() == 480); // the emulation's time moves on
    CHECK_FALSE(stage.muted());

    // The user's mute and local output are separate: either keeps it silent.
    stage.setMuted(true);
    stage.setLocalOutput(true);
    CHECK(process(stage, 480) == std::vector<float>(480, 0.0f));
    stage.setMuted(false);
    stage.setLocalOutput(false);
    CHECK(process(stage, 480) == std::vector<float>(480, 0.0f));
    CHECK(stage.framesPlayed() == 1440);

    stage.setLocalOutput(true);
    process(stage, 480);
    CHECK(process(stage, 10) == ramp(1920, 10));
}

TEST_CASE("OutputStage pause fades out, stops consuming and resumes where it stopped")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    const auto in = ramp(0, 2000);
    REQUIRE(ring.write(in.data(), 2000) == 2000);
    auto out = process(stage, 100);
    CHECK(out == ramp(0, 100));

    stage.setPaused(true);
    out = process(stage, 480);
    CHECK(stage.framesPlayed() == 100 + rampFrames); // exactly the fade-out
    CHECK(out[0] == doctest::Approx(rampValue(100)).epsilon(0.01));
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == 0.0f);
    }

    out = process(stage, 480);
    CHECK(out == std::vector<float>(480, 0.0f));
    CHECK(stage.framesPlayed() == 100 + rampFrames);
    CHECK(ring.framesReadable() == 2000 - 100 - rampFrames);
    CHECK(stage.underrunEvents() == 0);

    stage.setPaused(false);
    out = process(stage, 480);
    const std::size_t resume = 100 + rampFrames;
    // Fades back in from the next frame...
    CHECK(std::abs(out[0]) < std::abs(rampValue(resume)) * 0.01f + 1e-6f);
    // ...and is exact once the ramp is done.
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == rampValue(resume + i));
    }
}

TEST_CASE("OutputStage counts one underrun per starvation")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    auto in = ramp(0, 100);
    REQUIRE(ring.write(in.data(), 100) == 100);
    auto out = process(stage, 256);
    CHECK(std::vector<float>(out.begin(), out.begin() + 100) == in);
    CHECK(std::vector<float>(out.begin() + 100, out.end()) == std::vector<float>(156, 0.0f));
    CHECK(stage.underrunFrames() == 156);
    CHECK(stage.underrunEvents() == 1);

    process(stage, 256); // still dry: the same event
    CHECK(stage.underrunFrames() == 156 + 256);
    CHECK(stage.underrunEvents() == 1);

    in = ramp(100, 512);
    REQUIRE(ring.write(in.data(), 512) == 512);
    process(stage, 256);
    process(stage, 256);
    CHECK(stage.underrunFrames() == 156 + 256);
    process(stage, 256);
    CHECK(stage.underrunEvents() == 2);
    CHECK(stage.framesPlayed() == 612);
}

TEST_CASE("OutputStage treats running dry at the end of the stream as intended")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    auto in = ramp(0, 100);
    REQUIRE(ring.write(in.data(), 100) == 100);
    ring.markEndOfStream();
    process(stage, 256);
    process(stage, 256);
    CHECK(stage.underrunFrames() == 0);
    CHECK(stage.underrunEvents() == 0);

    REQUIRE(ring.write(in.data(), 100) == 100); // a new stream that isn't marked
    process(stage, 256);
    CHECK(stage.underrunFrames() == 156);
    CHECK(stage.underrunEvents() == 1);
}

TEST_CASE("OutputStage applies a flush while paused, so the producer can refill")
{
    AudioRing ring(1000, 2);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);
    stage.setPaused(true);
    process(stage, 480, 2); // fade out over an empty ring at its end: nothing to count

    std::vector<float> in(2 * 1000, 0.5f);
    REQUIRE(ring.write(in.data(), 1000) == 1000);
    CHECK(ring.framesWritable() == 0);
    ring.requestFlush();
    CHECK(ring.framesWritable() == 0);

    const auto out = process(stage, 480, 2);
    CHECK(out == std::vector<float>(2 * 480, 0.0f));
    CHECK(ring.framesWritable() == 1000);
    CHECK(ring.framesReadable() == 0);
    CHECK(stage.framesPlayed() == 0);
    CHECK(stage.underrunEvents() == 0);
}

// A ring of constant old audio at +0.5 and, after a flush, new audio at -0.5: any sample
// that isn't on a fade shows as a step of up to 1.0 between neighbours.
float maxStep(const std::vector<float>& samples, float before)
{
    float step = 0.0f;
    for (const float sample : samples) {
        step = std::max(step, std::abs(sample - before));
        before = sample;
    }
    return step;
}

TEST_CASE("OutputStage fades out over the old audio when a flush comes before it sees the hold")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    const std::vector<float> oldAudio(2000, 0.5f);
    const std::vector<float> newAudio(2000, -0.5f);
    REQUIRE(ring.write(oldAudio.data(), 2000) == 2000);
    auto out = process(stage, 480);
    out = process(stage, 480); // faded in, playing at unity
    REQUIRE(out.back() == 0.5f);

    // The producer takes a hold, flushes and writes the new audio, all between two
    // callbacks.
    const std::uint32_t token = stage.hold();
    ring.requestFlush();
    REQUIRE(ring.write(newAudio.data(), 1000) == 1000);

    SUBCASE("hold released after the flush was applied")
    {
        out = process(stage, 480);
        CHECK(maxStep(out, 0.5f) < 0.01f);
        CHECK(out[rampFrames] == 0.0f);
        CHECK(stage.framesPlayed() == 960 + rampFrames); // only the fade took old frames
        CHECK_FALSE(ring.flushPending());
        CHECK(ring.framesReadable() == 1000);
        stage.releaseHold(token);
    }
    SUBCASE("hold released before this stage ever saw it")
    {
        stage.releaseHold(token);
        out = process(stage, 480);
        // Still a fade-out over the old frames, not a jump into the new audio.
        CHECK(maxStep(out, 0.5f) < 0.01f);
        CHECK(out[rampFrames] == 0.0f);
        CHECK_FALSE(ring.flushPending());
    }

    const float last = out.back();
    out = process(stage, 480);
    CHECK(maxStep(out, last) < 0.01f); // the new audio fades in
    CHECK(out.back() == -0.5f);
    CHECK(stage.underrunEvents() == 0);
}

TEST_CASE("OutputStage cut short: old audio shorter than the fade ends at the flush mark")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    const std::vector<float> audio(2000, 0.5f);
    REQUIRE(ring.write(audio.data(), 1000) == 1000);
    process(stage, 480);
    process(stage, 480 - 40); // 40 frames of old audio left
    ring.requestFlush();
    REQUIRE(ring.write(audio.data(), 1000) == 1000);

    process(stage, 480);
    CHECK(stage.framesPlayed() == 1000); // the 40, and nothing past the mark
    CHECK_FALSE(ring.flushPending());
    CHECK(stage.underrunEvents() == 0); // dry at a flush mark is intended
}

TEST_CASE("OutputStage fades out at the end of the stream without taking the new audio")
{
    // A load on a started device before anything played, or after a tune ended: the stage
    // is at full gain over an empty ring when the hold comes, and the producer flushes the
    // empty ring and writes the next tune's first frames before the next callback.
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);
    std::uint64_t played = 0;
    SUBCASE("nothing played yet") {}
    SUBCASE("after a tune ended")
    {
        const auto tune = ramp(500, 300);
        REQUIRE(ring.write(tune.data(), 300) == 300);
        ring.markEndOfStream();
        process(stage, 480);
        played = 300;
    }
    REQUIRE(stage.framesPlayed() == played);

    const std::uint32_t token = stage.hold();
    ring.requestFlush();
    const auto in = ramp(0, 1000);
    REQUIRE(ring.write(in.data(), 100) == 100); // fewer than the fade-out's frames

    // Nothing to fade: the new frames stay, and that's not an underrun.
    auto out = process(stage, 480);
    CHECK(out == std::vector<float>(480, 0.0f));
    CHECK(stage.framesPlayed() == played);
    CHECK(stage.underrunEvents() == 0);

    // Once the hold lifts, the new tune starts at its first frame.
    REQUIRE(ring.write(in.data() + 100, 900) == 900);
    stage.releaseHold(token);
    out = process(stage, 480);
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == rampValue(i));
    }
    CHECK(stage.framesPlayed() == played + 480);
    CHECK(stage.underrunEvents() == 0);
}

TEST_CASE("OutputStage hold behaves like pause and lifts on release")
{
    AudioRing ring(4096, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);
    settle(stage);

    const auto in = ramp(0, 2000);
    REQUIRE(ring.write(in.data(), 2000) == 2000);
    process(stage, 100);

    const std::uint32_t token = stage.hold();
    CHECK(stage.held());
    CHECK_FALSE(stage.paused());
    auto out = process(stage, 480);
    CHECK(stage.framesPlayed() == 100 + rampFrames);
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == 0.0f);
    }
    process(stage, 480);
    CHECK(stage.framesPlayed() == 100 + rampFrames);

    stage.releaseHold(token);
    CHECK_FALSE(stage.held());
    out = process(stage, 480);
    const std::size_t resume = 100 + rampFrames;
    for (std::size_t i = rampFrames - 1; i < 480; ++i) {
        REQUIRE(out[i] == rampValue(resume + i));
    }
    CHECK(stage.underrunEvents() == 0);
}

TEST_CASE("OutputStage holds are ordered: the newest release lifts them all")
{
    AudioRing ring(64, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);

    const std::uint32_t first = stage.hold();
    const std::uint32_t second = stage.hold();
    CHECK(second != first);

    stage.releaseHold(first);
    CHECK(stage.held()); // the newer hold is still outstanding
    stage.releaseHold(second);
    CHECK_FALSE(stage.held());

    // A late release of an older token doesn't bring a hold back.
    stage.releaseHold(first);
    CHECK_FALSE(stage.held());

    // Nor does a repeated release of the same one.
    const std::uint32_t third = stage.hold();
    stage.releaseHold(third);
    stage.releaseHold(third);
    CHECK_FALSE(stage.held());
}

TEST_CASE("OutputStage pause and hold are independent")
{
    AudioRing ring(64, 1);
    OutputStage stage;
    stage.bind(&ring, testRate);

    stage.setPaused(true);
    const std::uint32_t token = stage.hold();
    stage.releaseHold(token);
    CHECK(stage.paused()); // lifting the hold doesn't undo the user's pause

    const std::uint32_t again = stage.hold();
    stage.setPaused(false);
    CHECK(stage.held()); // and resuming doesn't lift the hold
    stage.releaseHold(again);
    CHECK_FALSE(stage.held());
}

// Polls until the condition holds or two seconds pass (the null device runs in real time).
bool waitFor(const std::function<bool()>& condition)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

void writeSilence(AudioRing& ring, std::size_t frames)
{
    const std::vector<float> zeros(frames * ring.channels(), 0.0f);
    REQUIRE(ring.write(zeros.data(), frames) == frames);
}

TEST_CASE("AudioOutput lists the null device")
{
    AudioOutput output(AudioOutput::Backend::Null);
    const auto devices = output.enumerateDevices();
    REQUIRE(devices.size() == 1);
    CHECK(devices[0].id == "null:0");
    CHECK(devices[0].name == "NULL Playback Device");
    CHECK(devices[0].isDefault);
}

TEST_CASE("AudioOutput rejects bad parameters")
{
    AudioOutput output(AudioOutput::Backend::Null);
    AudioOutput::OpenParams params;

    SUBCASE("sample rate") { params.sampleRate = 1000; }
    SUBCASE("channels") { params.channels = 0; }
    SUBCASE("period") { params.periodMs = 0; }
    SUBCASE("buffer shorter than two periods") { params.bufferMs = 30; params.periodMs = 20; }
    SUBCASE("fallback for the device's own rate")
    {
        params.sampleRate = 0;
        params.fallbackRate = 1000;
    }
    SUBCASE("native rate range upside down")
    {
        params.sampleRate = 0;
        params.minNativeRate = 96000;
        params.maxNativeRate = 48000;
    }

    CHECK_FALSE(output.open(params));
    CHECK_FALSE(output.lastError().empty());
    CHECK_FALSE(output.isOpen());
    CHECK(output.stats().state == AudioOutput::DeviceState::Closed);
}

TEST_CASE("AudioOutput opens at 44.1 and 48 kHz")
{
    AudioOutput output(AudioOutput::Backend::Null);
    for (const std::uint32_t rate : {44100u, 48000u}) {
        CAPTURE(rate);
        AudioOutput::OpenParams params;
        params.sampleRate = rate;
        REQUIRE_MESSAGE(output.open(params), output.lastError());
        CHECK(output.sampleRate() == rate);
        CHECK(output.channels() == 2);
        CHECK(output.ring().capacity() == rate * 150 / 1000);
        CHECK(output.ring().channels() == 2);

        const auto device = output.activeDevice();
        CHECK(device.backend == "Null");
        CHECK(device.name == "NULL Playback Device");
        CHECK(device.followsDefault);
        CHECK(device.deviceSampleRate == rate);
        CHECK(device.latencyFrames > 0);
        CHECK(output.stats().state == AudioOutput::DeviceState::Stopped);
    }

    AudioOutput::OpenParams native;
    native.sampleRate = 0;
    REQUIRE(output.open(native));
    CHECK(output.sampleRate() == output.activeDevice().deviceSampleRate);
}

TEST_CASE("AudioOutput picks the device's own rate within the native range, else the fallback")
{
    AudioOutput::OpenParams params;
    params.sampleRate = 44100; // asked for: whatever the device runs at
    CHECK(AudioOutput::streamRateFor(params, 96000) == 44100);

    params.sampleRate = 0;
    for (const std::uint32_t rate : {8000u, 16000u, 44100u, 48000u, 96000u, 192000u}) {
        CAPTURE(rate);
        CHECK(AudioOutput::streamRateFor(params, rate) == rate);
    }
    // libsidplayfp takes 8..192 kHz; a rate it can't render at gets the fallback.
    CHECK(AudioOutput::streamRateFor(params, 384000) == 48000);
    CHECK(AudioOutput::streamRateFor(params, 7999) == 48000);
    CHECK(AudioOutput::streamRateFor(params, 0) == 48000);
    params.fallbackRate = 44100;
    CHECK(AudioOutput::streamRateFor(params, 352800) == 44100);
}

TEST_CASE("AudioOutput opens at the device's own rate, or falls back outside the range")
{
    AudioOutput output(AudioOutput::Backend::Null);
    AudioOutput::OpenParams params;
    params.sampleRate = 0;
    REQUIRE_MESSAGE(output.open(params), output.lastError());
    const std::uint32_t own = output.activeDevice().deviceSampleRate;
    REQUIRE(own != 0);
    CHECK(output.sampleRate() == own);
    CHECK(output.ring().capacity() == own * 150 / 1000);

    // The null device takes any rate, so this can only show that the fallback is what
    // gets opened, not that miniaudio then converts.
    params.minNativeRate = own + 1;
    params.maxNativeRate = 384000;
    params.fallbackRate = own == 44100 ? 48000 : 44100;
    REQUIRE_MESSAGE(output.open(params), output.lastError());
    CHECK(output.sampleRate() == params.fallbackRate);
    CHECK(output.ring().capacity() == params.fallbackRate * 150 / 1000);
}

TEST_CASE("AudioOutput goes through its states")
{
    AudioOutput output(AudioOutput::Backend::Null);
    CHECK(output.stats().state == AudioOutput::DeviceState::Closed);
    CHECK_FALSE(output.start());

    REQUIRE(output.open({}));
    CHECK(output.stats().state == AudioOutput::DeviceState::Stopped);
    REQUIRE(output.start());
    CHECK(output.stats().state == AudioOutput::DeviceState::Running);
    output.stop();
    CHECK(output.stats().state == AudioOutput::DeviceState::Stopped);
    REQUIRE(output.start());
    output.close();
    CHECK(output.stats().state == AudioOutput::DeviceState::Closed);
    CHECK(deviceEvents(output).empty()); // stops we asked for aren't events
}

TEST_CASE("AudioOutput plays the ring through the null device")
{
    AudioOutput output(AudioOutput::Backend::Null);
    REQUIRE(output.open({}));
    AudioRing& ring = output.ring();

    writeSilence(ring, 4800); // 100 ms
    REQUIRE(output.start());
    REQUIRE(waitFor([&] { return output.stats().framesPlayed == 4800; }));
    // The ring ran dry without an end-of-stream mark: an underrun.
    REQUIRE(waitFor([&] { return output.stats().underrunFrames > 0; }));
    CHECK(output.stats().underrunEvents == 1);

    writeSilence(ring, 2400);
    ring.markEndOfStream();
    REQUIRE(waitFor([&] { return output.stats().framesPlayed == 7200; }));
    const std::uint64_t underrunsAtEnd = output.stats().underrunFrames;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(output.stats().underrunFrames == underrunsAtEnd); // silence after the end is intended
    CHECK(output.stats().underrunEvents == 1);
    CHECK(output.stats().framesPlayed == 7200);
#if defined(__linux__) || defined(__APPLE__)
    // Its callback thread ran, and was raised as far as the limits allow, once (#200, #427).
    const std::vector<AudioOutput::Event> events = output.pollEvents();
    CHECK(std::ranges::count(events, AudioOutput::Event::CallbackThread) == 1);
    CHECK(std::ranges::count(events, AudioOutput::Event::CallbackThread) == static_cast<long>(events.size()));
    MESSAGE("callback thread at " << output.callbackThreadPriority());
    CHECK(output.callbackThreadPriority() != "not known yet");
#if defined(__APPLE__)
    CHECK(output.callbackThreadPriority() == "time-constraint 10/2 ms");
#endif
    CHECK(output.pollEvents().empty());
#else
    CHECK(deviceEvents(output).empty());
#endif
    output.close();
}

TEST_CASE("AudioOutput pause leaves the ring alone")
{
    AudioOutput output(AudioOutput::Backend::Null);
    REQUIRE(output.open({}));
    output.setPaused(true);
    CHECK(output.paused());
    writeSilence(output.ring(), 4800);
    REQUIRE(output.start());

    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(output.stats().framesPlayed == 0);
    CHECK(output.ring().framesReadable() == 4800);

    output.setPaused(false);
    CHECK(waitFor([&] { return output.stats().framesPlayed == 4800; }));
}

TEST_CASE("AudioOutput local output off keeps consuming the ring")
{
    AudioOutput output(AudioOutput::Backend::Null);
    REQUIRE(output.open({}));
    output.setLocalOutput(false);
    CHECK_FALSE(output.localOutput());
    CHECK_FALSE(output.muted());
    writeSilence(output.ring(), 4800);
    REQUIRE(output.start());
    CHECK(waitFor([&] { return output.stats().framesPlayed == 4800; }));
    output.setLocalOutput(true);
    CHECK(output.localOutput());
    output.close();
}

TEST_CASE("AudioOutput falls back to the default device for an unknown id")
{
    AudioOutput output(AudioOutput::Backend::Null);
    int wakes = 0;
    output.setWakeCallback([&wakes] { ++wakes; });

    AudioOutput::OpenParams params;
    params.deviceId = "null:0";
    REQUIRE(output.open(params));
    CHECK_FALSE(output.activeDevice().followsDefault);
    CHECK(deviceEvents(output).empty());
    CHECK(wakes == 0);
    output.close();

    params.deviceId = "coreaudio:NoSuchDevice";
    REQUIRE(output.open(params));
    CHECK(output.activeDevice().followsDefault);
    CHECK(wakes == 1);
    const auto events = deviceEvents(output);
    REQUIRE(events.size() == 1);
    CHECK(events[0] == AudioOutput::Event::DeviceNotFound);
    CHECK(deviceEvents(output).empty());
}

TEST_CASE("AudioOutput keeps the ring across a reopen with the same geometry")
{
    AudioOutput output(AudioOutput::Backend::Null);
    REQUIRE(output.open({}));
    const AudioRing* first = &output.ring();
    writeSilence(output.ring(), 100);
    output.close();
    CHECK(output.ring().framesReadable() == 100); // close() keeps it

    REQUIRE(output.open({}));
    CHECK(&output.ring() == first);
    CHECK(output.ring().framesReadable() == 100);

    AudioOutput::OpenParams params;
    params.bufferMs = 200;
    REQUIRE(output.open(params));
    CHECK(output.ring().capacity() == 9600);
    CHECK(output.ring().framesReadable() == 0);
}

// The null device of an output on the real backends (DESIGN §7.3). None of these touch
// the machine's audio: the null device has a miniaudio context of its own.
TEST_CASE("AudioOutput opens the null device on request, whatever device was asked for")
{
    AudioOutput output; // Backend::System
    int wakes = 0;
    output.setWakeCallback([&wakes] { ++wakes; });

    AudioOutput::OpenParams params;
    params.nullDevice = true;
    params.deviceId = "coreaudio:NoSuchDevice"; // ignored, and not reported missing
    params.sampleRate = 44100;
    REQUIRE(output.open(params));
    CHECK(output.isOpen());
    CHECK(output.sampleRate() == 44100);
    CHECK(output.ring().capacity() == 6615);
    AudioOutput::ActiveDevice device = output.activeDevice();
    CHECK(device.null);
    CHECK(device.backend == "Null");
    CHECK(device.name == "NULL Playback Device");
    CHECK_FALSE(device.followsDefault);
    CHECK(device.deviceSampleRate == 44100); // nothing converts
    CHECK(device.deviceChannels == 2);
    CHECK(device.latencyFrames == 441); // one 10 ms period, not the three of a real device
    CHECK(deviceEvents(output).empty());
    CHECK(wakes == 0);

    SUBCASE("a rate of 0 is the fallback: the null device has none of its own")
    {
        params.sampleRate = 0;
        params.fallbackRate = 32000;
        REQUIRE(output.open(params));
        CHECK(output.sampleRate() == 32000);
        CHECK(output.activeDevice().deviceSampleRate == 32000);
        CHECK(output.activeDevice().latencyFrames == 320);
    }

    SUBCASE("bad parameters are still rejected")
    {
        params.channels = 0;
        CHECK_FALSE(output.open(params));
        CHECK_FALSE(output.isOpen());
        CHECK_FALSE(output.lastError().empty());
    }

    SUBCASE("the ring and what it holds stay across a reopen at the same rate")
    {
        const AudioRing* ring = &output.ring();
        writeSilence(output.ring(), 100);
        REQUIRE(output.open(params));
        CHECK(&output.ring() == ring);
        CHECK(output.ring().framesReadable() == 100);
    }
}

TEST_CASE("AudioOutput's null device takes the ring's audio in real time")
{
    AudioOutput output;
    AudioOutput::OpenParams params;
    params.nullDevice = true;
    params.bufferMs = 500;
    REQUIRE(output.open(params));
    CHECK(output.stats().state == AudioOutput::DeviceState::Stopped);

    writeSilence(output.ring(), 19200); // 400 ms
    output.ring().markEndOfStream();
    const auto start = std::chrono::steady_clock::now();
    REQUIRE(output.start());
    CHECK(output.stats().state == AudioOutput::DeviceState::Running);
    REQUIRE(waitFor([&] { return output.stats().framesPlayed == 19200; }));
    const auto took = std::chrono::steady_clock::now() - start;
    // No faster than the clock: its callback runs up to two periods ahead. (How late it
    // may be depends on the machine: DESIGN §7.3 has what was measured.)
    CHECK(took >= std::chrono::milliseconds(370));
    CHECK(output.stats().underrunEvents == 0);

    // Stopped and started like any device (the app's idle stop).
    output.stop();
    CHECK(output.stats().state == AudioOutput::DeviceState::Stopped);
    writeSilence(output.ring(), 480);
    output.ring().markEndOfStream();
    REQUIRE(output.start());
    REQUIRE(waitFor([&] { return output.stats().framesPlayed == 19680; }));
    CHECK(deviceEvents(output).empty());
    output.close();
    CHECK(output.stats().state == AudioOutput::DeviceState::Closed);
}

TEST_CASE("AudioOutput on the null backend says so, with or without the request")
{
    AudioOutput output(AudioOutput::Backend::Null);
    REQUIRE(output.open({}));
    CHECK(output.activeDevice().null);
    CHECK(output.activeDevice().followsDefault);
    CHECK(output.activeDevice().latencyFrames == 480);
    const AudioRing* ring = &output.ring();

    AudioOutput::OpenParams params;
    params.nullDevice = true;
    REQUIRE(output.open(params));
    CHECK(output.activeDevice().null);
    CHECK(&output.ring() == ring);
}

} // namespace
} // namespace flipsid
