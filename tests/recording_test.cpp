// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
// flipsid::recording: WAV files written and read back, the sine check on made-up signals
// with known dropouts, and a capture from miniaudio's null device (silence, in real time).

#include "fixtures/temp_dir.h"

#include <flipsid/recording/capture.h>
#include <flipsid/recording/sine_check.h>
#include <flipsid/recording/wav_file.h>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <thread>
#include <vector>

namespace flipsid::recording {
namespace {

constexpr std::uint32_t rate = 48000;
constexpr double tone = 997.0;

// Stereo sine at `amplitude`, `seconds` long, with the frames in `skip` left out (a
// dropout) and those in `silence` zeroed.
std::vector<float> sine(double seconds, double amplitude, double frequency = tone,
                        std::uint64_t skipAt = 0, std::uint64_t skip = 0,
                        std::uint64_t silenceAt = 0, std::uint64_t silence = 0)
{
    const auto frames = static_cast<std::uint64_t>(seconds * rate);
    std::vector<float> out;
    out.reserve(frames * 2);
    std::uint64_t n = 0;
    for (std::uint64_t f = 0; f < frames; ++f, ++n) {
        if (skip > 0 && f == skipAt) {
            n += skip;
        }
        float value = static_cast<float>(
            amplitude * std::sin(2.0 * std::numbers::pi * frequency * static_cast<double>(n) / rate));
        if (silence > 0 && f >= silenceAt && f < silenceAt + silence) {
            value = 0.0f;
        }
        out.push_back(value);
        out.push_back(value * 0.5f);
    }
    return out;
}

SineReport check(const std::vector<float>& data, double frequency = tone)
{
    SineChecker checker(rate, 2, frequency);
    // In uneven pieces, as a file is read.
    std::size_t done = 0;
    const std::size_t frames = data.size() / 2;
    for (std::size_t piece = 1; done < frames; piece = piece * 7 % 4093 + 100) {
        const std::size_t n = std::min(piece, frames - done);
        checker.feed(data.data() + done * 2, n);
        done += n;
    }
    return checker.finish();
}

} // namespace

TEST_CASE("recording: WAV files read back the samples that were written")
{
    test::TempDir dir;
    const std::vector<float> data = {0.0f, -1.0f, 0.5f, 0.25f, -0.125f, 0.999f, 1.5f, -2.0f};
    for (const SampleFormat format :
         {SampleFormat::S16, SampleFormat::S24, SampleFormat::S32, SampleFormat::F32}) {
        CAPTURE(formatName(format));
        const auto path = dir / ("t-" + std::string(formatName(format)) + ".wav");
        WavWriter writer;
        REQUIRE(writer.open(path, 96000, 2, format));
        REQUIRE(writer.write(data.data(), 4));
        REQUIRE(writer.close());

        WavReader reader;
        REQUIRE(reader.open(path));
        CHECK(reader.info().sampleRate == 96000);
        CHECK(reader.info().channels == 2);
        CHECK(reader.info().format == format);
        CHECK(reader.info().frames == 4);
        std::vector<float> back(8);
        CHECK(reader.read(back.data(), 10) == 4);
        CHECK(reader.read(back.data(), 10) == 0);
        const double lsb = format == SampleFormat::S16 ? 1.0 / 32768 : 1.0 / 8388608;
        for (std::size_t i = 0; i < 6; ++i) {
            CHECK(back[i] == doctest::Approx(data[i]).epsilon(lsb));
        }
        if (format == SampleFormat::F32) {
            CHECK(back[6] == 1.5f);
        } else {
            // Clamped to full scale.
            CHECK(back[6] == doctest::Approx(1.0).epsilon(lsb));
            CHECK(back[7] == -1.0f);
        }
    }
}

TEST_CASE("recording: a 24-bit sample goes through a float and back unchanged")
{
    test::TempDir dir;
    std::vector<float> data;
    for (std::int32_t v : {-8388608, -1, 0, 1, 12345, 8388607}) {
        data.push_back(static_cast<float>(v) / 8388608.0f);
    }
    WavWriter writer;
    REQUIRE(writer.open(dir / "s24.wav", 48000, 1, SampleFormat::S24));
    REQUIRE(writer.write(data.data(), data.size()));
    REQUIRE(writer.close());
    WavReader reader;
    REQUIRE(reader.open(dir / "s24.wav"));
    std::vector<float> back(data.size());
    REQUIRE(reader.read(back.data(), back.size()) == back.size());
    CHECK(back == data);
}

TEST_CASE("recording: format names")
{
    CHECK(parseFormat("s24") == SampleFormat::S24);
    CHECK(parseFormat("f32") == SampleFormat::F32);
    CHECK_FALSE(parseFormat("s8").has_value());
    CHECK(bytesPerSample(SampleFormat::S24) == 3);
}

TEST_CASE("recording: a clean sine passes the dropout check")
{
    const SineReport report = check(sine(5.0, 0.25));
    INFO(report.describe());
    CHECK(report.passed());
    REQUIRE(report.channels.size() == 2);
    CHECK(report.channels[0].levelDbfs == doctest::Approx(-12.04).epsilon(0.01));
    CHECK(report.channels[1].levelDbfs == doctest::Approx(-18.06).epsilon(0.01));
    CHECK(std::fabs(report.channels[0].ppm) < 1.0);
}

TEST_CASE("recording: the check measures a generator that runs fast, without calling it a dropout")
{
    // 50 ppm fast, as a separate generator's clock might be.
    const SineReport report = check(sine(10.0, 0.25, tone * (1.0 + 50e-6)));
    INFO(report.describe());
    CHECK(report.passed());
    CHECK(report.channels[0].ppm == doctest::Approx(50.0).epsilon(0.05));
}

TEST_CASE("recording: one lost sample is found")
{
    const SineReport report = check(sine(5.0, 0.25, tone, 3 * rate + 123, 1));
    INFO(report.describe());
    CHECK_FALSE(report.passed());
    REQUIRE(report.eventCount == 2); // one per channel
    CHECK(report.events[0].kind == SineEvent::Kind::PhaseJump);
    CHECK(report.events[0].seconds == doctest::Approx(3.0).epsilon(0.01));
    CHECK(report.events[0].samplesMoved == doctest::Approx(1.0).epsilon(0.05));
}

TEST_CASE("recording: a stretch of silence is found, the lead-in and the tail aren't")
{
    std::vector<float> data(rate, 0.0f); // 0.5 s of lead-in, stereo
    const std::vector<float> body = sine(4.0, 0.25, tone, 0, 0, 2 * rate, 480 * 3);
    data.insert(data.end(), body.begin(), body.end());
    data.insert(data.end(), rate, 0.0f); // the tail
    const SineReport report = check(data);
    INFO(report.describe());
    REQUIRE(report.eventCount >= 2);
    CHECK(report.events[0].kind == SineEvent::Kind::LevelDrop);
    CHECK(report.events[0].seconds == doctest::Approx(2.5).epsilon(0.01));
    CHECK(report.channels[0].presentSeconds == doctest::Approx(3.97).epsilon(0.02));
}

TEST_CASE("recording: capture from the null device writes a WAV of the time it ran")
{
    test::TempDir dir;
    Capture capture(Capture::Backend::Null);
    CaptureParams params;
    params.sampleRate = rate;
    params.channels = 2;
    params.format = SampleFormat::F32;
    REQUIRE_MESSAGE(capture.open(params), capture.lastError());
    CHECK(capture.device().sampleRate == rate);
    CHECK(capture.device().channels == 2);
    REQUIRE_MESSAGE(capture.start(dir / "null.wav"), capture.lastError());
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    const CaptureStats stats = capture.stop();
    CHECK(stats.writeError.empty());
    CHECK(stats.overflowFrames == 0);
    CHECK(stats.framesWritten == stats.framesCaptured);
    CHECK(stats.framesCaptured > rate / 10);
    capture.close();

    WavReader reader;
    REQUIRE(reader.open(dir / "null.wav"));
    CHECK(reader.info().frames == stats.framesWritten);
    CHECK(reader.info().format == SampleFormat::F32);
}

TEST_CASE("recording: a format the device can't fill exactly is refused")
{
    Capture capture(Capture::Backend::Null);
    CaptureParams params;
    params.sampleRate = rate;
    params.channels = 2;
    // Shared mode asks the null device for floats, which s16 can't hold.
    params.format = SampleFormat::S16;
    CHECK_FALSE(capture.open(params));
    CHECK(capture.lastError().find("f32") != std::string::npos);
}

} // namespace flipsid::recording
