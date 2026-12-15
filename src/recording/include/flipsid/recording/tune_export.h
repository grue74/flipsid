// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Export Tune (DESIGN §8, #180): a subtune rendered to a WAV file offline, faster than real
// time, through the same sessions the player plays, so it sounds as it's heard: the
// engine, profile, dual SID and its separation, ending at the song length with the fade.
// The player's volume isn't applied: the file is at the engine's own level.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/recording/wav_file.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace flipsid {
struct C64Roms;
struct TuneFiles;
} // namespace flipsid

namespace flipsid::recording {

struct TuneExportJob {
    std::shared_ptr<const TuneFiles> files; // already parsed once (the player's)
    std::shared_ptr<const C64Roms> roms;    // null: none
    std::uint32_t subtune = 1;
    EngineSettings settings;   // stereo is set from channels
    float separation = 1.0f;   // dual SID's, 0..1
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    std::uint32_t lengthMs = 0; // the file's length, fade included
    std::uint32_t fadeMs = 0;   // over the last this long; at least a 5 ms ramp anyway
    SampleFormat format = SampleFormat::S16;
    std::filesystem::path path;
};

// Renders the job on this thread. Writes "<path>.part" and renames it over path at the
// end, so a failed or cancelled export leaves any file that was there before. progress
// goes 0..1; cancel stops it within a block. On failure (or a cancel) returns false and
// says why in error.
bool exportTune(const TuneExportJob& job, const std::atomic<bool>& cancel,
                std::atomic<float>& progress, std::string& error);

// exportTune() on a thread of its own, for the UI to poll.
class TuneExporter {
public:
    enum class State : std::uint8_t { Idle, Running, Done, Failed, Cancelled };
    struct Result {
        State state = State::Idle;
        std::filesystem::path path;
        std::string error; // Failed's
    };

    TuneExporter() = default;
    ~TuneExporter(); // cancels a running export and waits for it
    TuneExporter(const TuneExporter&) = delete;
    TuneExporter& operator=(const TuneExporter&) = delete;

    // False while another one runs.
    bool start(TuneExportJob job);
    void cancel();
    bool running() const { return running_.load(std::memory_order_acquire); }
    float progress() const { return progress_.load(std::memory_order_relaxed); }
    // The finished export's result, once (then Idle again); nothing while one runs or none
    // has finished.
    std::optional<Result> finished();

private:
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    std::atomic<float> progress_{0.0f};
    std::mutex mutex_;
    std::optional<Result> result_; // under mutex_
};

} // namespace flipsid::recording
