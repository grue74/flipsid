// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Export Tune (tune_export.h): the file is what a session plays, at the length, faded at
// the end; a cancel or a failure leaves no file.

#include "fixtures/psid_fixture.h"
#include "fixtures/temp_dir.h"

#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>
#include <flipsid/recording/tune_export.h>
#include <flipsid/recording/wav_file.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidTune.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace flipsid::recording {
namespace {

using namespace test;

std::shared_ptr<const TuneFiles> toneFiles()
{
    auto files = std::make_shared<TuneFiles>();
    files->name = "tune.sid";
    files->data = makePsid({.init = filteredSawToneInit});
    return files;
}

TuneExportJob dualJob(const std::filesystem::path& path)
{
    TuneExportJob job;
    job.files = toneFiles();
    // Lankila's renders repeat bit for bit (reSIDfp's noise is shared by the process).
    job.settings.sound = defaultSound(Engine::Lankila);
    job.settings.chip = ChipModel::Mos6581;
    job.settings.dualSid = true;
    job.channels = 2;
    job.lengthMs = 2000;
    job.fadeMs = 500;
    job.format = SampleFormat::F32;
    job.path = path;
    return job;
}

std::vector<float> readAll(const std::filesystem::path& path, WavInfo& info)
{
    WavReader reader;
    REQUIRE(reader.open(path));
    info = reader.info();
    std::vector<float> samples(static_cast<std::size_t>(info.frames * info.channels));
    REQUIRE(reader.read(samples.data(), static_cast<std::size_t>(info.frames)) == info.frames);
    return samples;
}

double rms(const std::vector<float>& samples, std::uint32_t channels, std::uint32_t channel,
           std::size_t from, std::size_t to)
{
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) {
        const double v = samples[i * channels + channel];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(to - from));
}

TEST_CASE("export: a dual SID tune as it plays, at its length, faded at the end")
{
    TempDir dir;
    const TuneExportJob job = dualJob(dir.path() / "tune.wav");
    std::atomic<bool> cancel{false};
    std::atomic<float> progress{0.0f};
    std::string error;
    REQUIRE_MESSAGE(exportTune(job, cancel, progress, error), error);
    CHECK(progress.load() == doctest::Approx(1.0f));
    CHECK_FALSE(std::filesystem::exists(dir.path() / "tune.wav.part"));

    WavInfo info;
    const std::vector<float> file = readAll(job.path, info);
    CHECK(info.sampleRate == 48000);
    CHECK(info.channels == 2);
    CHECK(info.frames == 96000);

    // The same as a session with these settings, up to the fade.
    SessionParams params;
    params.files = job.files.get();
    params.subtune = 1;
    params.settings = job.settings;
    params.settings.stereo = true;
    params.sampleRate = 48000;
    params.channels = 2;
    params.powerOnDelay = 0;
    {
        std::string md5Error;
        auto tune = parseTune(*job.files, md5Error);
        REQUIRE(tune);
        char md5[SidTune::MD5_LENGTH + 1] = {};
        tune->createMD5New(md5);
        params.powerOnDelay = powerOnDelayFor(md5);
        params.md5 = md5;
    }
    std::string sessionError;
    auto session = Session::create(params, sessionError);
    REQUIRE_MESSAGE(session != nullptr, sessionError);
    std::vector<float> played;
    constexpr std::size_t unfaded = 72000; // 1.5 s, before the 500 ms fade
    while (played.size() < unfaded * 2) {
        if (session->stagedFrames() == 0) {
            REQUIRE(session->refill());
        }
        const std::size_t n = std::min(session->stagedFrames(), unfaded - played.size() / 2);
        played.insert(played.end(), session->stagedData(), session->stagedData() + n * 2);
        session->consume(n);
    }
    bool same = true;
    for (std::size_t i = 0; i < unfaded * 2; ++i) {
        same = same && file[i] == played[i];
    }
    CHECK(same);

    // Two chips: the 6581 left and the 8580 right, each heard.
    const double left = rms(file, 2, 0, 24000, 72000);
    const double right = rms(file, 2, 1, 24000, 72000);
    CHECK(left > 0.01);
    CHECK(right > 0.01);
    bool differ = false;
    for (std::size_t i = 24000; i < 72000 && !differ; ++i) {
        differ = file[i * 2] != file[i * 2 + 1];
    }
    CHECK(differ);

    // The fade: quieter in its second half, silent at the very end.
    CHECK(rms(file, 2, 0, 84000, 96000) < 0.5 * left);
    CHECK(std::abs(file[(96000 - 1) * 2]) < 1e-3f);
}

TEST_CASE("export: a cancel, or a failure, leaves the file that was there")
{
    TempDir dir;
    const std::filesystem::path path = dir.path() / "tune.wav";
    {
        WavWriter old;
        REQUIRE(old.open(path, 48000, 1, SampleFormat::S16));
        const float one[1] = {0.25f};
        REQUIRE(old.write(one, 1));
        REQUIRE(old.close());
    }
    const auto oldSize = std::filesystem::file_size(path);

    TuneExportJob job = dualJob(path);
    std::atomic<bool> cancel{true};
    std::atomic<float> progress{0.0f};
    std::string error;
    CHECK_FALSE(exportTune(job, cancel, progress, error));
    CHECK(error == "cancelled");
    CHECK(std::filesystem::file_size(path) == oldSize);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "tune.wav.part"));

    job.files = std::make_shared<TuneFiles>(TuneFiles{"tune.sid", {1, 2, 3}, {}, false});
    cancel = false;
    CHECK_FALSE(exportTune(job, cancel, progress, error));
    CHECK_FALSE(error.empty());
    CHECK(std::filesystem::file_size(path) == oldSize);
}

TEST_CASE("export: on a thread, polled, once")
{
    TempDir dir;
    TuneExporter exporter;
    CHECK_FALSE(exporter.finished());
    REQUIRE(exporter.start(dualJob(dir.path() / "a.wav")));
    std::optional<TuneExporter::Result> result;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!(result = exporter.finished()) && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(result);
    CHECK(result->state == TuneExporter::State::Done);
    CHECK(result->path == dir.path() / "a.wav");
    CHECK(std::filesystem::exists(result->path));
    CHECK_FALSE(exporter.finished()); // once

    // A long one, cancelled: no file.
    TuneExportJob job = dualJob(dir.path() / "b.wav");
    job.lengthMs = 10 * 60 * 1000;
    REQUIRE(exporter.start(job));
    CHECK_FALSE(exporter.start(job)); // one at a time
    exporter.cancel();
    result.reset();
    while (!(result = exporter.finished()) && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(result);
    CHECK(result->state == TuneExporter::State::Cancelled);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "b.wav"));
}

} // namespace
} // namespace flipsid::recording
