// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/updater.h>

#include <flipsid/hvsc/download.h>

#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace flipsid::hvsc {

bool releaseCheckDue(bool on, std::int64_t lastCheck, std::int64_t now)
{
    if (!on) {
        return false;
    }
    // Compared this way round, a `now` near either end of the range can't overflow.
    return lastCheck > now || lastCheck <= 0 || now - lastCheck >= releaseCheckIntervalSeconds;
}

struct Updater::Shared {
    std::function<void()> onChange;
    mutable std::mutex mutex; // guards `now`
    Snapshot now;
    http::CancelToken cancel;
    // The last job's thread: joined before the next one starts, and by the destructor.
    // Only start() and the destructor touch it, under `starting`.
    std::mutex starting;
    std::thread worker;

    void changed() const
    {
        if (onChange) {
            onChange();
        }
    }

    // Claims the worker for a job in `state`; false while one runs.
    template <typename Work>
    bool start(State state, Job job, int release, Work work)
    {
        std::lock_guard startLock(starting);
        {
            std::lock_guard lock(mutex);
            if (now.state != State::Idle) {
                return false;
            }
            now.state = state;
            now.job = job;
            now.phase = UpdatePhase::Downloading;
            now.done = 0;
            now.total = 0;
            now.files = 0;
            now.release = release;
            // Under the lock cancel() takes, so one that comes from here on counts.
            cancel.reset();
        }
        // The job before is through (the state said so) but its thread may still be on
        // its way out.
        if (worker.joinable()) {
            worker.join();
        }
        worker = std::thread(std::move(work));
        return true;
    }

    // The source's answer into the snapshot. False when the job was cancelled instead.
    bool noteCheck(const ReleaseCheck& check, std::optional<std::uint64_t> archiveBytes, bool sizeAsked)
    {
        if (cancel.cancelled()) {
            return false;
        }
        std::lock_guard lock(mutex);
        // A size belongs to a release: one that wasn't asked for again stays while the
        // release is the same.
        const bool sameRelease = now.lastCheck && now.lastCheck->release && check.release &&
                                 *now.lastCheck->release == *check.release;
        if (sizeAsked || !sameRelease) {
            now.archiveBytes = archiveBytes;
        }
        now.lastCheck = check;
        return true;
    }

    void finish(Job job, bool checked)
    {
        {
            std::lock_guard lock(mutex);
            now.state = State::Idle;
            now.job = Job::None;
            now.release = 0;
            now.lastJob = job;
            now.checked = checked;
            ++now.finished;
        }
        changed();
    }

    void runCheck(const std::string& source, const http::Timeouts& timeouts)
    {
        ReleaseCheck check;
        std::optional<std::uint64_t> size;
        try {
            check = latestRelease(source, &cancel, timeouts);
            if (check.release && !cancel.cancelled()) {
                size = remoteFileSize(releaseArchiveUrl(source, *check.release), &cancel, timeouts);
            }
        } catch (const std::exception& e) {
            check = {};
            check.message = e.what();
        }
        finish(Job::Check, noteCheck(check, size, true));
    }

    void runUpdate(UpdateOptions options)
    {
        UpdateResult result;
        bool checked = false;
        try {
            if (options.release == 0) {
                const ReleaseCheck check = latestRelease(options.source, &cancel, options.timeouts);
                checked = noteCheck(check, std::nullopt, false);
                if (!checked) {
                    result.error = UpdateError::Cancelled;
                    result.message = "cancelled";
                } else if (!check.release) {
                    result.error = UpdateError::Download;
                    result.message = check.message;
                } else {
                    options.release = *check.release;
                }
            }
            if (result.ok()) {
                {
                    std::lock_guard lock(mutex);
                    // A cancel during the check stays one.
                    if (now.state == State::Checking) {
                        now.state = State::Updating;
                    }
                    now.release = options.release;
                }
                // The wake-up for the first phase too: start() set it.
                changed();
                result = updateCollection(
                    options,
                    [&](const UpdateProgress& p) {
                        bool phaseChanged = false;
                        {
                            std::lock_guard lock(mutex);
                            phaseChanged = now.phase != p.phase;
                            now.phase = p.phase;
                            now.done = p.done;
                            now.total = p.total;
                            now.files = p.files;
                        }
                        if (phaseChanged) {
                            changed();
                        }
                    },
                    &cancel);
            }
        } catch (const std::exception& e) {
            // Nothing in the engine throws on purpose; this is the standard library out of
            // memory or a path it can't convert.
            std::lock_guard lock(mutex);
            result = {};
            result.error = now.phase == UpdatePhase::Downloading  ? UpdateError::Download
                           : now.phase == UpdatePhase::Unpacking ? UpdateError::Unpack
                                                                 : UpdateError::Install;
            result.message = e.what();
        }
        {
            std::lock_guard lock(mutex);
            now.lastUpdate = std::move(result);
            now.lastUpdateCollection = options.collection;
            now.lastUpdateRelease = options.release;
            now.lastResult = Job::Update;
        }
        finish(Job::Update, checked);
    }

    void runDocuments(const DocumentsOptions& options)
    {
        DocumentsResult result;
        try {
            result = downloadDocuments(
                options,
                [&](const UpdateProgress& p) {
                    std::lock_guard lock(mutex);
                    now.done = p.done;
                    now.total = p.total;
                    now.files = p.files;
                },
                &cancel);
        } catch (const std::exception& e) {
            result = {};
            result.error = DownloadError::Write;
            result.message = e.what();
        }
        const bool checked = result.release.has_value() && !cancel.cancelled();
        {
            std::lock_guard lock(mutex);
            // The release the documents say they are counts as the source's answer too:
            // a check is what it is, 37 bytes of the same file.
            if (checked) {
                now.lastCheck = ReleaseCheck{result.release, {}};
            }
            now.lastDocuments = std::move(result);
            now.lastDocumentsFolder = options.folder;
            now.lastResult = Job::Documents;
        }
        finish(Job::Documents, checked);
    }
};

Updater::Updater(std::function<void()> onChange) : shared_(std::make_unique<Shared>())
{
    shared_->onChange = std::move(onChange);
}

Updater::~Updater()
{
    stop();
}

void Updater::stop()
{
    shared_->cancel.cancel();
    std::lock_guard startLock(shared_->starting);
    if (shared_->worker.joinable()) {
        shared_->worker.join();
    }
}

bool Updater::check(std::string source, const http::Timeouts& timeouts)
{
    if (source.empty()) {
        source = defaultHvscSource;
    }
    Shared* shared = shared_.get();
    return shared->start(State::Checking, Job::Check, 0, [shared, source = std::move(source), timeouts] {
        shared->runCheck(source, timeouts);
    });
}

bool Updater::update(UpdateOptions options)
{
    if (options.source.empty()) {
        options.source = defaultHvscSource;
    }
    Shared* shared = shared_.get();
    const State state = options.release == 0 ? State::Checking : State::Updating;
    const int release = options.release;
    return shared->start(state, Job::Update, release, [shared, options = std::move(options)]() mutable {
        shared->runUpdate(std::move(options));
    });
}

bool Updater::documents(DocumentsOptions options)
{
    if (options.source.empty()) {
        options.source = defaultHvscSource;
    }
    Shared* shared = shared_.get();
    return shared->start(State::Updating, Job::Documents, 0, [shared, options = std::move(options)] {
        shared->runDocuments(options);
    });
}

void Updater::cancel()
{
    std::lock_guard lock(shared_->mutex);
    Snapshot& now = shared_->now;
    if (now.state == State::Idle || now.state == State::Cancelling ||
        (now.state == State::Updating && now.phase == UpdatePhase::Installing)) {
        return;
    }
    now.state = State::Cancelling;
    shared_->cancel.cancel();
}

bool Updater::busy() const
{
    std::lock_guard lock(shared_->mutex);
    return shared_->now.state != State::Idle;
}

Updater::Snapshot Updater::snapshot() const
{
    std::lock_guard lock(shared_->mutex);
    return shared_->now;
}

} // namespace flipsid::hvsc
