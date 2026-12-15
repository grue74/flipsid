// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// File > Export Tune as WAV (DESIGN §8, #180): the heard subtune rendered to a file as it's
// heard, on a thread of its own (recording::TuneExporter), with its progress and result in
// the status bar.

#include "app.h"
#include "file_dialogs.h"

#include <flipsid/common/file_io.h>
#include <flipsid/log/log.h>
#include <flipsid/playlist/m3u.h>
#include <flipsid/ui/format.h>

#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <string>
#include <utility>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// The length of a subtune nothing knows the length of: the player's default.
constexpr std::uint32_t unknownLengthMs = 3 * 60 * 1000;

std::string minutesText(std::uint32_t ms)
{
    const std::uint32_t seconds = (ms + 500) / 1000;
    return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") +
           std::to_string(seconds % 60);
}

} // namespace

bool App::tuneExportable(const PlayerSnapshot& snapshot) const
{
    return snapshot.tune && snapshot.files && snapshot.tuneHeard && snapshot.subtune != 0;
}

void App::askExportTune()
{
    const PlayerSnapshot& snapshot = player_->snapshot();
    if (!tuneExportable(snapshot)) {
        showTimedNotice("Nothing to export: no tune plays.");
        return;
    }
    if (tuneExporter_.running()) {
        showTimedNotice("A tune is being exported already.");
        return;
    }
    const TuneInfo& tune = *snapshot.tune;
    recording::TuneExportJob job;
    job.files = snapshot.files;
    job.roms = snapshot.roms;
    job.subtune = snapshot.subtune;
    // What's heard, as heard: the engine, the profile and dual SID; its stereo too.
    job.settings = snapshot.engine;
    job.separation = settings_.dualSidSeparation;
    const bool dual = job.settings.dualSid && tune.sidCount <= 1;
    job.channels = dual || (tune.sidCount > 1 && job.settings.stereo) ? 2 : 1;
    job.sampleRate = 48000;
    job.lengthMs = snapshot.lengthMs != 0 ? snapshot.lengthMs : unknownLengthMs;
    job.fadeMs = settings_.fadeOut ? std::min(settings_.fadeOutMs, job.lengthMs / 4) : 0;
    job.format = recording::SampleFormat::S16;

    std::string name = tune.author.empty() ? tune.title : tune.author + " - " + tune.title;
    if (name.empty()) {
        name = fileio::utf8FromPath(fileio::pathFromUtf8(tune.path).stem());
    }
    if (tune.subtunes > 1) {
        name += " #" + std::to_string(snapshot.subtune);
    }
    exportTuneTitle_ = tune.title.empty() ? name : tune.title;
    exportingTune_ = std::move(job);
    static const SDL_DialogFileFilter filters[] = {
        {"WAV audio", "wav"},
        {"All files", "*"},
    };
    showFileDialog(std::nullopt, false, filters, 2,
                   dialogFolder(lastDirectory_) + playlistFileName(name) + ".wav",
                   DialogUse::ExportTune);
}

void App::startTuneExport(recording::TuneExportJob job, const std::string& file)
{
    try {
        job.path = fileio::pathFromUtf8(file);
    } catch (const std::exception&) {
        showTimedNotice("The tune wasn't exported: the file's name isn't valid.", timedNoticeTime, true);
        return;
    }
    // A dialog that doesn't add the extension itself (GTK's) gives the name as typed.
    if (!job.path.has_extension()) {
        job.path += ".wav";
    }
    const std::string where = fileio::utf8FromPath(job.path);
    logInfo("export: \"%s\", subtune %u, %s, %u channel%s, %s with a %u ms fade, to %s",
            exportTuneTitle_.c_str(), job.subtune, ui::engineSummary(job.settings).c_str(),
            job.channels, job.channels == 1 ? "" : "s", minutesText(job.lengthMs).c_str(),
            job.fadeMs, where.c_str());
    if (!tuneExporter_.start(std::move(job))) {
        showTimedNotice("A tune is being exported already.");
        return;
    }
    exportStarted_ = Clock::now();
    pollTuneExport();
}

void App::pollTuneExport()
{
    if (tuneExporter_.running()) {
        const int percent = static_cast<int>(std::floor(tuneExporter_.progress() * 100.0f));
        showTimedNotice("Exporting \"" + exportTuneTitle_ + "\" to WAV: " + std::to_string(percent) +
                            "% (File > Cancel Tune Export)",
                        std::chrono::seconds(2));
        scheduler_.requestFrameAt(Clock::now() + std::chrono::milliseconds(250));
        return;
    }
    const auto result = tuneExporter_.finished();
    if (!result) {
        return;
    }
    using State = recording::TuneExporter::State;
    const std::string where = fileio::utf8FromPath(result->path);
    if (result->state == State::Done) {
        const double seconds =
            std::chrono::duration<double>(Clock::now() - exportStarted_).count();
        logInfo("export: wrote %s in %.1f s", where.c_str(), seconds);
        showTimedNotice("Exported \"" + exportTuneTitle_ + "\" to " +
                        fileio::utf8FromPath(result->path.filename()));
    } else if (result->state == State::Cancelled) {
        logInfo("export: cancelled; %s not written", where.c_str());
        showTimedNotice("The tune export was cancelled.");
    } else {
        logError("export: %s failed: %s", where.c_str(), result->error.c_str());
        showTimedNotice("The tune wasn't exported: " + result->error, timedNoticeTime, true);
    }
}

} // namespace flipsid
