// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The worker that runs update.h's blocking calls for an app (DESIGN §8.1): one job at a
// time on its own thread, a release check or an update, with a snapshot of how far it is
// that any thread may read.
//
//     hvsc::Updater updater([this] { wake(); });
//     updater.check(settings.hvsc.source);            // returns at once
//     ...                                             // woken: the job is through
//     const hvsc::Updater::Snapshot now = updater.snapshot();
//     if (now.finished != handled) { handled = now.finished; use(now.lastCheck); }
//
// Thread-safety: every member may be called from any thread, but not from inside
// `onChange` (starting a job there would wait for the thread it is called on).

#pragma once

#include <flipsid/hvsc/documents.h>
#include <flipsid/hvsc/update.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace flipsid::hvsc {

// How often the source is asked for a new release by itself: about weekly (decision 8).
inline constexpr std::int64_t releaseCheckIntervalSeconds = 7 * 24 * 60 * 60;

// Is a release check due at startup? `on` is the user's tick, `lastCheck` when the source
// last answered and `now` the time, both Unix seconds (0 = never asked: due). A last check
// in the future (the clock was set back) is due too, or it would never be again.
bool releaseCheckDue(bool on, std::int64_t lastCheck, std::int64_t now);

class Updater {
public:
    enum class State : std::uint8_t {
        Idle,
        Checking,   // asking the source which release it has (also an update's first step
                    // when it wasn't told which)
        Updating,   // updateCollection() runs: see `phase`; or downloadDocuments(), always
                    // in the Downloading phase
        Cancelling, // cancel() was called and the job hasn't returned yet (an unpacked
                    // release of 376 MB is deleted first, which takes a while)
    };
    // Documents is downloadDocuments(): HVSC's song lengths and tune info without the collection.
    enum class Job : std::uint8_t { None, Check, Update, Documents };

    struct Snapshot {
        State state = State::Idle;
        // Which kind runs; None when idle. It tells an update's own look at the source
        // (Checking, Update) from a release check.
        Job job = Job::None;
        // The running update's, as UpdateProgress has them; as they were at the end after it.
        UpdatePhase phase = UpdatePhase::Downloading;
        std::uint64_t done = 0;
        std::uint64_t total = 0;
        std::uint64_t files = 0;
        int release = 0; // the running update's target; 0 while it isn't known, and when idle

        // What the last jobs found. They stay until a later job of the kind replaces them.
        // The source's last answer, or why there was none. A cancelled check leaves it.
        std::optional<ReleaseCheck> lastCheck;
        // The size of lastCheck's release's archive; nullopt when the server didn't say
        // (and after an update's own check, which doesn't ask).
        std::optional<std::uint64_t> archiveBytes;
        std::optional<UpdateResult> lastUpdate;
        std::filesystem::path lastUpdateCollection; // where it went (or would have)
        int lastUpdateRelease = 0;                  // which release; 0 when the check failed
        std::optional<DocumentsResult> lastDocuments;
        std::filesystem::path lastDocumentsFolder;
        // Which of lastUpdate and lastDocuments is the later one (None before either): the
        // result a window shows.
        Job lastResult = Job::None;

        // Counts the jobs that are through, so a result can be told from one already
        // handled. `lastJob` is the one that made it go up, and `checked` whether that job
        // got an answer about the release, good or bad, into lastCheck.
        std::uint64_t finished = 0;
        Job lastJob = Job::None;
        bool checked = false;
    };

    // `onChange` is called on the worker thread when the state or the phase changes and
    // when a job is through, never per progress step: an app wakes its loop from it and
    // polls snapshot() while busy(). It may be empty.
    explicit Updater(std::function<void()> onChange);
    // stop(), then gone.
    ~Updater();
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    // Each starts a job and returns true, or returns false and does nothing while one runs.
    // An empty source is defaultHvscSource.
    //
    // Asks the source which release it has, and how big its archive is.
    bool check(std::string source, const http::Timeouts& timeouts = {});
    // updateCollection(options). With options.release == 0 the source is asked first, and
    // the update is to the release it has; when that fails the result is
    // UpdateError::Download with the check's message.
    bool update(UpdateOptions options);
    // downloadDocuments(options): the documents into options.folder.
    bool documents(DocumentsOptions options);

    // Stops the running job; a no-op when none runs or the release is being put in place.
    // The job's result is UpdateError::Cancelled. Returns at once: the job is through
    // when busy() is false.
    void cancel();
    // Cancels what runs and waits for it, on the calling thread. While a release is being
    // put in place that is the time it takes: that step isn't stopped half way, and the
    // job's result is then a good one. Afterwards the updater is idle, snapshot() has how
    // the job ended (an app that quits reads it before it lets go), and a new job can start.
    // The wait is also as long as the system takes over a server's name it can't find
    // (http.h: getaddrinfo() isn't interrupted).
    void stop();
    bool busy() const;
    Snapshot snapshot() const;

private:
    struct Shared;
    std::unique_ptr<Shared> shared_;
};

} // namespace flipsid::hvsc
