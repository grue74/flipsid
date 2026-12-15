// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/recording/tune_export.h>

#include <flipsid/player/c64_roms.h>
#include <flipsid/player/session.h>
#include <flipsid/player/song_end.h>
#include <flipsid/player/tune_files.h>

#include <sidplayfp/SidTune.h>

#include <algorithm>
#include <system_error>
#include <utility>
#include <vector>

namespace flipsid::recording {

namespace {

// As the player ends a subtune without a fade, so the file doesn't end in a click.
constexpr std::uint32_t endRampMs = 5;

void removeQuietly(const std::filesystem::path& path)
{
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

} // namespace

bool exportTune(const TuneExportJob& job, const std::atomic<bool>& cancel,
                std::atomic<float>& progress, std::string& error)
{
    progress.store(0.0f, std::memory_order_relaxed);
    if (!job.files || job.path.empty() || job.sampleRate == 0 || job.channels < 1 ||
        job.channels > 2 || job.lengthMs == 0) {
        error = "nothing to export";
        return false;
    }
    const std::unique_ptr<SidTune> tune = parseTune(*job.files, error);
    if (!tune) {
        return false;
    }
    char md5[SidTune::MD5_LENGTH + 1] = {};
    tune->createMD5New(md5);

    SessionParams params;
    params.files = job.files.get();
    params.subtune = job.subtune;
    params.settings = job.settings;
    params.settings.stereo = job.channels == 2;
    params.sampleRate = job.sampleRate;
    params.channels = job.channels;
    params.powerOnDelay = powerOnDelayFor(md5);
    params.md5 = md5;
    params.roms = job.roms.get();
    params.separation = std::clamp(job.separation, 0.0f, 1.0f);
    const std::unique_ptr<Session> session = Session::create(params, error);
    if (!session) {
        return false;
    }

    std::filesystem::path part = job.path;
    part += ".part";
    WavWriter wav;
    if (!wav.open(part, job.sampleRate, job.channels, job.format)) {
        error = wav.error();
        return false;
    }
    const std::uint64_t total = static_cast<std::uint64_t>(job.lengthMs) * job.sampleRate / 1000;
    const std::uint64_t fadeFrames =
        static_cast<std::uint64_t>(std::max(job.fadeMs, endRampMs)) * job.sampleRate / 1000;
    std::vector<float> block;
    std::uint64_t done = 0;
    while (done < total) {
        if (cancel.load(std::memory_order_relaxed)) {
            wav.close();
            removeQuietly(part);
            error = "cancelled";
            return false;
        }
        if (session->stagedFrames() == 0 && !session->refill()) {
            wav.close();
            removeQuietly(part);
            error = "the emulation stopped: " + session->failure();
            return false;
        }
        const std::size_t take = static_cast<std::size_t>(
            std::min<std::uint64_t>(session->stagedFrames(), total - done));
        block.assign(session->stagedData(), session->stagedData() + take * job.channels);
        session->consume(take);
        for (std::size_t i = 0; i < take; ++i) {
            const float gain = fadeOutGain(total - (done + i), fadeFrames);
            if (gain != 1.0f) {
                for (std::uint32_t c = 0; c < job.channels; ++c) {
                    block[i * job.channels + c] *= gain;
                }
            }
        }
        if (!wav.write(block.data(), take)) {
            wav.close();
            removeQuietly(part);
            error = wav.error();
            return false;
        }
        done += take;
        progress.store(static_cast<float>(static_cast<double>(done) / static_cast<double>(total)),
                       std::memory_order_relaxed);
    }
    if (!wav.close()) {
        removeQuietly(part);
        error = wav.error();
        return false;
    }
    std::error_code renamed;
    std::filesystem::rename(part, job.path, renamed);
    if (renamed) {
        removeQuietly(part);
        error = renamed.message();
        return false;
    }
    return true;
}

TuneExporter::~TuneExporter()
{
    cancel();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool TuneExporter::start(TuneExportJob job)
{
    if (running()) {
        return false;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    {
        std::lock_guard lock(mutex_);
        result_.reset();
    }
    cancel_.store(false, std::memory_order_relaxed);
    progress_.store(0.0f, std::memory_order_relaxed);
    running_.store(true, std::memory_order_release);
    thread_ = std::thread([this, job = std::move(job)] {
        std::string error;
        const bool ok = exportTune(job, cancel_, progress_, error);
        Result result;
        result.path = job.path;
        result.state = ok ? State::Done
                       : cancel_.load(std::memory_order_relaxed) ? State::Cancelled
                                                                 : State::Failed;
        result.error = ok ? std::string() : error;
        {
            std::lock_guard lock(mutex_);
            result_ = std::move(result);
        }
        running_.store(false, std::memory_order_release);
    });
    return true;
}

void TuneExporter::cancel()
{
    cancel_.store(true, std::memory_order_relaxed);
}

std::optional<TuneExporter::Result> TuneExporter::finished()
{
    if (running()) {
        return std::nullopt;
    }
    std::lock_guard lock(mutex_);
    return std::exchange(result_, std::nullopt);
}

} // namespace flipsid::recording
