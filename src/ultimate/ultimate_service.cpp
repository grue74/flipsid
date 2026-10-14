// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ultimate/ultimate_service.h>

#include <flipsid/common/file_io.h>
#include <flipsid/common/timed_wait.h>
#include <flipsid/log/log.h>
#include <flipsid/ultimate/sid_image.h>

#include <algorithm>
#include <exception>
#include <initializer_list>
#include <span>
#include <thread>
#include <utility>

namespace flipsid::ultimate {

namespace {

using Clock = std::chrono::steady_clock;

// A tune is a few KB; the largest fit in 64 KB. More is no SID file for the C64.
constexpr std::uintmax_t maxTuneSize = 1024 * 1024;

// The U64 class's machine timing, forced while a device is active (DESIGN §7.1): the
// firmware's player measures the clock but doesn't correct pitch, and HVSC is mostly PAL.
constexpr std::string_view timingCategory = "U64 Specific Settings";
struct TimingItem {
    std::string_view item;
    std::string_view wanted;
};
constexpr TimingItem timingItems[] = {{"System Mode", "PAL"}, {"Turbo Control", "Off"}};

// The KERNAL's PAL flag, measured at boot: 1 = PAL, 0 = NTSC.
constexpr std::uint16_t palFlagAddress = 0x02A6;

std::string_view trimmed(std::string_view text)
{
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

std::string fileNameOf(const std::string& path)
{
    try {
        std::string name = fileio::utf8FromPath(fileio::pathFromUtf8(path).filename());
        if (!name.empty()) {
            return name;
        }
    } catch (const std::exception&) {
        // A name that isn't valid Unicode; the firmware doesn't need the real one.
    }
    return "tune.sid";
}

} // namespace

struct UltimateService::Job {
    enum class Kind : std::uint8_t { Play, Stop, Check, Restore, Quit };
    Kind kind = Kind::Play;
    std::uint64_t generation = 0;
    std::string path;
    std::uint32_t songnr = 0;
    bool resetOnQuit = false;
    // Filled in when the worker takes the job.
    DeviceConfig config;
    std::uint64_t activation = 0;
};

struct UltimateService::Worker {
    // Shared, under mutex_.
    DeviceConfig config;
    DeviceStatus status;
    std::optional<Job> pending;  // play or stop: only the latest counts
    bool pendingCheck = false;
    bool pendingRestore = false;
    bool resetOnRestore = false;   // let go while playing: its "on quit" comes first
    // A tune went out to the box (or may have) and no reset has gone through since. Unlike
    // the status, it survives failed plays, stops not sent yet and turning off and on.
    bool mayBePlaying = false;
    std::optional<Job> pendingQuit;
    std::optional<Job::Kind> running;
    std::uint64_t activation = 0;  // counts the times it turned active
    bool retiring = false;         // removed: restore, then end
    bool stopping = false;
    bool finished = false;
    std::condition_variable wake;
    http::CancelToken cancel;
    std::thread thread;

    // The worker thread's own.
    std::unique_ptr<DeviceApi> api;
    std::string apiHost;
    std::string apiPassword;
    std::uint32_t apiConnectTimeoutMs = 0;
    std::uint32_t apiRequestTimeoutMs = 0;
    std::uint64_t seenActivation = ~std::uint64_t{0};
    std::optional<DeviceInfo> info;
    bool infoFresh = false;  // read since the device turned active
    bool timingDone = false;
    bool palFlagRead = false;
    std::vector<std::string> timingWarnings;
    std::optional<std::string> ntscWarning;
    // The timing items flipSID changed, with the values to put back.
    std::vector<std::pair<std::string, std::string>> savedTiming;

    // Let go of (turned off, removed, or another address): a box that plays what flipSID
    // sent gets what the user chose for quitting, before its timing is put back.
    void letGo()
    {
        // A stop the user asked for that hasn't gone through yet still counts.
        const bool stopAsked = (pending && pending->kind == Job::Kind::Stop) ||
                               running == Job::Kind::Stop;
        resetOnRestore = resetOnRestore ||
                         (mayBePlaying && (config.onDisconnect == QuitAction::Reset || stopAsked));
        pendingRestore = true;
    }

    // Cancels the request in flight unless it is one of `keep`.
    void cancelRunningExcept(std::initializer_list<Job::Kind> keep)
    {
        if (running && std::find(keep.begin(), keep.end(), *running) == keep.end()) {
            cancel.cancel();
        }
    }
};

const char* describe(DeviceState state)
{
    switch (state) {
    case DeviceState::Inactive:
        return "Inactive";
    case DeviceState::Idle:
        return "Idle";
    case DeviceState::Checking:
        return "Checking";
    case DeviceState::Sending:
        return "Sending";
    case DeviceState::Playing:
        return "Playing";
    case DeviceState::Skipped:
        return "Skipped";
    case DeviceState::Failed:
        return "Failed";
    }
    return "?";
}

UltimateService::UltimateService(std::function<void()> onChange, ApiFactory factory)
    : onChange_(std::move(onChange)), factory_(std::move(factory))
{
}

UltimateService::~UltimateService()
{
    stopAndJoinAll();
}

void UltimateService::setDevices(std::vector<DeviceConfig> devices)
{
    std::vector<std::unique_ptr<Worker>> finished;
    {
        std::lock_guard lock(mutex_);
        if (shutDown_) {
            return;
        }
        std::vector<std::unique_ptr<Worker>> next;
        for (DeviceConfig& config : devices) {
            auto found = std::find_if(workers_.begin(), workers_.end(), [&](const auto& w) {
                return w != nullptr && w->config.id == config.id;
            });
            if (found != workers_.end() && (*found)->config.host == config.host) {
                Worker& w = **found;
                const bool wasActive = w.config.active;
                w.config = std::move(config);
                if (wasActive && !w.config.active) {
                    w.letGo(); // before the pending stop goes
                    w.pending.reset();
                    w.cancelRunningExcept({Job::Kind::Check, Job::Kind::Restore});
                    if (w.status.state != DeviceState::Checking) {
                        w.status.state = DeviceState::Inactive;
                        w.status.message.clear();
                    }
                    w.wake.notify_one();
                } else if (!wasActive && w.config.active) {
                    // Still forced if the restore hasn't run: the next play reads it again.
                    w.pendingRestore = false;
                    w.resetOnRestore = false;
                    ++w.activation;
                    if (w.status.state != DeviceState::Checking) {
                        w.status.state = DeviceState::Idle;
                        w.status.message.clear();
                    }
                }
                next.push_back(std::move(*found));
                continue;
            }
            // A new device, or a new host for an old id: the old box gets its timing back
            // from the old worker.
            if (found != workers_.end()) {
                // The old box gets what the user chose for this change.
                (*found)->config.onDisconnect = config.onDisconnect;
                retireLocked(std::move(*found));
            }
            auto w = std::make_unique<Worker>();
            w->config = std::move(config);
            w->status.id = w->config.id;
            w->status.state = w->config.active ? DeviceState::Idle : DeviceState::Inactive;
            w->activation = w->config.active ? 1 : 0;
            Worker* raw = w.get();
            // It waits for mutex_ before it looks at anything.
            w->thread = std::thread([this, raw] { workerMain(*raw); });
            next.push_back(std::move(w));
        }
        for (auto& w : workers_) {
            if (w != nullptr) {
                retireLocked(std::move(w));
            }
        }
        workers_ = std::move(next);

        auto done = std::stable_partition(retired_.begin(), retired_.end(),
                                          [](const auto& w) { return !w->finished; });
        for (auto it = done; it != retired_.end(); ++it) {
            finished.push_back(std::move(*it));
        }
        retired_.erase(done, retired_.end());
    }
    // They've left their loops; joining takes no time.
    for (auto& w : finished) {
        w->thread.join();
    }
    notify();
}

void UltimateService::retireLocked(std::unique_ptr<Worker> worker)
{
    Worker& w = *worker;
    w.retiring = true;
    w.letGo(); // before the pending stop goes
    w.pending.reset();
    w.pendingCheck = false;
    w.cancelRunningExcept({Job::Kind::Restore});
    w.wake.notify_one();
    retired_.push_back(std::move(worker));
}

std::uint64_t UltimateService::play(std::string path, std::uint32_t songnr)
{
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(mutex_);
        if (shutDown_) {
            return 0;
        }
        generation = ++generation_;
        for (auto& w : workers_) {
            if (!w->config.active) {
                continue;
            }
            Job job;
            job.kind = Job::Kind::Play;
            job.generation = generation;
            job.path = path;
            job.songnr = songnr;
            w->pending = std::move(job);
            w->cancelRunningExcept({Job::Kind::Quit});
            w->status.state = DeviceState::Sending;
            w->status.message.clear();
            w->status.generation = generation;
            w->status.readyAt = {};
            w->wake.notify_one();
        }
    }
    notify();
    return generation;
}

void UltimateService::stop()
{
    {
        std::lock_guard lock(mutex_);
        if (shutDown_) {
            return;
        }
        const std::uint64_t generation = ++generation_;
        for (auto& w : workers_) {
            if (!w->config.active) {
                continue;
            }
            Job job;
            job.kind = Job::Kind::Stop;
            job.generation = generation;
            w->pending = std::move(job);
            w->cancelRunningExcept({Job::Kind::Quit});
            w->status.state = DeviceState::Idle;
            w->status.message.clear();
            w->status.generation = generation;
            w->status.readyAt = {};
            w->wake.notify_one();
        }
    }
    notify();
}

void UltimateService::check(const std::string& id)
{
    {
        std::lock_guard lock(mutex_);
        if (shutDown_) {
            return;
        }
        auto found = std::find_if(workers_.begin(), workers_.end(),
                                  [&](const auto& w) { return w->config.id == id; });
        if (found == workers_.end()) {
            return;
        }
        Worker& w = **found;
        w.pendingCheck = true;
        // A play in progress keeps its state; the check only refreshes the info then.
        if (w.status.state != DeviceState::Sending && w.status.state != DeviceState::Playing) {
            w.status.state = DeviceState::Checking;
            w.status.message.clear();
        }
        w.wake.notify_one();
    }
    notify();
}

std::vector<DeviceStatus> UltimateService::status() const
{
    std::lock_guard lock(mutex_);
    std::vector<DeviceStatus> out;
    out.reserve(workers_.size());
    for (const auto& w : workers_) {
        out.push_back(w->status);
    }
    return out;
}

bool UltimateService::anyActive() const
{
    std::lock_guard lock(mutex_);
    return !shutDown_ && std::any_of(workers_.begin(), workers_.end(),
                                     [](const auto& w) { return w->config.active; });
}

void UltimateService::shutdown(std::chrono::milliseconds budget)
{
    {
        std::unique_lock lock(mutex_);
        if (shutDown_) {
            return;
        }
        shutDown_ = true;
        for (auto& w : workers_) {
            w->pending.reset();
            w->pendingCheck = false;
            if (w->config.active) {
                Job job;
                job.kind = Job::Kind::Quit;
                job.resetOnQuit = w->config.onQuit == QuitAction::Reset;
                w->pendingQuit = std::move(job);
                w->cancelRunningExcept({Job::Kind::Restore});
            } else {
                // A pending restore of a deactivated device still gets its chance.
                w->cancelRunningExcept({Job::Kind::Restore});
            }
            w->wake.notify_one();
        }
        if (!waitFor(idle_, lock, budget, [this] { return allIdleLocked(); })) {
            logWarn("ultimate: quit took longer than %lld ms; cancelled",
                    static_cast<long long>(budget.count()));
        }
    }
    stopAndJoinAll();
}

bool UltimateService::waitUntilIdle(std::chrono::milliseconds timeout) const
{
    std::unique_lock lock(mutex_);
    return waitFor(idle_, lock, timeout, [this] { return allIdleLocked(); });
}

bool UltimateService::allIdleLocked() const
{
    const auto idle = [](const std::unique_ptr<Worker>& w) {
        return !w->running && !w->pending && !w->pendingCheck && !w->pendingRestore &&
               !w->pendingQuit;
    };
    return std::all_of(workers_.begin(), workers_.end(), idle) &&
           std::all_of(retired_.begin(), retired_.end(),
                       [&](const auto& w) { return w->finished || idle(w); });
}

void UltimateService::stopAndJoinAll()
{
    {
        std::lock_guard lock(mutex_);
        shutDown_ = true;
        for (auto* list : {&workers_, &retired_}) {
            for (auto& w : *list) {
                w->stopping = true;
                w->cancel.cancel();
                w->wake.notify_one();
            }
        }
    }
    // Only this thread joins, and the vectors change only under shutDown_ == false.
    for (auto* list : {&workers_, &retired_}) {
        for (auto& w : *list) {
            if (w->thread.joinable()) {
                w->thread.join();
            }
        }
    }
}

void UltimateService::notify()
{
    if (onChange_) {
        onChange_();
    }
}

bool UltimateService::updateStatus(Worker& w, const Job& job,
                                   const std::function<void(DeviceStatus&)>& change)
{
    {
        std::lock_guard lock(mutex_);
        // Off and on again keeps the generation: a request that finished just before the
        // deactivation's cancel must not report on the new activation.
        if (w.status.generation != job.generation || w.activation != job.activation ||
            !w.config.active || w.retiring || w.stopping) {
            return false;
        }
        change(w.status);
    }
    notify();
    return true;
}

void UltimateService::updateDevice(Worker& w, const std::function<void(DeviceStatus&)>& change)
{
    {
        std::lock_guard lock(mutex_);
        change(w.status);
    }
    notify();
}

void UltimateService::workerMain(Worker& w)
{
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            w.wake.wait(lock, [&] {
                return w.stopping || w.retiring || w.pendingQuit || w.pendingRestore ||
                       w.pending || w.pendingCheck;
            });
            if (w.stopping) {
                w.finished = true;
                return;
            }
            if (w.pendingQuit) {
                job = std::move(*w.pendingQuit);
                w.pendingQuit.reset();
            } else if (w.pendingRestore) {
                job.kind = Job::Kind::Restore;
                job.resetOnQuit = w.resetOnRestore;
                w.pendingRestore = false;
                w.resetOnRestore = false;
            } else if (w.pending) {
                job = std::move(*w.pending);
                w.pending.reset();
            } else if (w.pendingCheck) {
                job.kind = Job::Kind::Check;
                w.pendingCheck = false;
            } else {
                // Retired, and restored.
                w.finished = true;
                idle_.notify_all();
                return;
            }
            job.config = w.config;
            job.activation = w.activation;
            w.cancel.reset();
            w.running = job.kind;
        }

        try {
            runJob(w, job);
        } catch (const std::exception& e) {
            // Out of memory, in practice.
            logError("ultimate: %s: %s", job.config.name.c_str(), e.what());
            if (job.kind == Job::Kind::Play || job.kind == Job::Kind::Stop) {
                updateStatus(w, job, [&](DeviceStatus& s) {
                    s.state = DeviceState::Failed;
                    s.message = e.what();
                });
            }
        }

        {
            std::lock_guard lock(mutex_);
            w.running.reset();
        }
        idle_.notify_all();
    }
}

void UltimateService::runJob(Worker& w, const Job& job)
{
    // What was learned about the device holds until it turns inactive: the box behind the
    // address can change in between.
    if (job.activation != w.seenActivation) {
        w.seenActivation = job.activation;
        w.infoFresh = false;
        w.timingDone = false;
        w.palFlagRead = false;
        w.timingWarnings.clear();
        w.ntscWarning.reset();
    }
    switch (job.kind) {
    case Job::Kind::Play:
        runPlay(w, job);
        break;
    case Job::Kind::Stop:
        runStop(w, job);
        break;
    case Job::Kind::Check:
        runCheck(w, job);
        break;
    case Job::Kind::Restore:
        runRestore(w, job);
        break;
    case Job::Kind::Quit:
        runQuit(w, job);
        break;
    }
}

bool UltimateService::ensureApi(Worker& w, const DeviceConfig& config, std::string& error)
{
    if (w.api != nullptr && w.apiHost == config.host && w.apiPassword == config.password &&
        w.apiConnectTimeoutMs == config.connectTimeoutMs &&
        w.apiRequestTimeoutMs == config.requestTimeoutMs) {
        return true;
    }
    w.api.reset();
    if (factory_) {
        w.api = factory_(config, &w.cancel);
        if (w.api == nullptr) {
            error = "can't connect to \"" + config.host + "\"";
            return false;
        }
    } else {
        Endpoint endpoint;
        if (!http::splitHostPort(config.host, endpoint.host, endpoint.port, error)) {
            return false;
        }
        endpoint.password = config.password;
        http::Timeouts timeouts;
        timeouts.connect = std::chrono::milliseconds(config.connectTimeoutMs);
        timeouts.io = std::chrono::milliseconds(config.requestTimeoutMs);
        w.api = makeRestApi(std::move(endpoint), timeouts, &w.cancel);
    }
    w.apiHost = config.host;
    w.apiPassword = config.password;
    w.apiConnectTimeoutMs = config.connectTimeoutMs;
    w.apiRequestTimeoutMs = config.requestTimeoutMs;
    return true;
}

std::vector<std::string> UltimateService::warningsOf(const Worker& w) const
{
    std::vector<std::string> warnings;
    if (w.info) {
        const std::string& firmware = w.info->firmware;
        if (compareFirmware(firmware, targetFirmware) < 0) {
            warnings.push_back("firmware " + firmware + " is older than " +
                               std::string(targetFirmware));
        }
        if (!hasLastPageFix(firmware)) {
            warnings.push_back("no last-page fix: tunes that reach $FF00 are skipped");
        }
    }
    warnings.insert(warnings.end(), w.timingWarnings.begin(), w.timingWarnings.end());
    if (w.ntscWarning) {
        warnings.push_back(*w.ntscWarning);
    }
    return warnings;
}

void UltimateService::runPlay(Worker& w, const Job& job)
{
    const auto fail = [&](std::string message) {
        if (updateStatus(w, job, [&](DeviceStatus& s) {
                s.state = DeviceState::Failed;
                s.message = message;
                s.warnings = warningsOf(w);
            })) {
            logWarn("ultimate: %s: %s", job.config.name.c_str(), message.c_str());
        }
    };

    std::string error;
    if (!ensureApi(w, job.config, error)) {
        fail(error);
        return;
    }

    if (!w.infoFresh) {
        const ApiResult result = w.api->info();
        if (result.cancelled()) {
            return;
        }
        if (!result.ok()) {
            fail(result.error);
            return;
        }
        auto info = parseInfo(result.body, error);
        if (!info) {
            fail("unexpected answer to /v1/info: " + error);
            return;
        }
        w.info = std::move(info);
        w.infoFresh = true;
        updateDevice(w, [&](DeviceStatus& s) {
            s.info = w.info;
            s.warnings = warningsOf(w);
        });
    }

    std::string text;
    if (!fileio::readWholeFile(fileio::pathFromUtf8(job.path), text, error, maxTuneSize)) {
        fail("can't read the tune: " + error);
        return;
    }
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    const auto image = parseSidImage(bytes, error);
    if (!image) {
        fail("can't play this file: " + error);
        return;
    }
    const TuneFit fit = checkFit(*image, hasLastPageFix(w.info->firmware));
    if (fit != TuneFit::Ok) {
        if (updateStatus(w, job, [&](DeviceStatus& s) {
                s.state = DeviceState::Skipped;
                s.skipped = fit;
                s.message = describe(fit);
                s.warnings = warningsOf(w);
            })) {
            logInfo("ultimate: %s: skipped: %s", job.config.name.c_str(), describe(fit));
        }
        return;
    }

    if (w.info->deviceClass == DeviceClass::Machine && !w.timingDone && !forceTiming(w)) {
        return;
    }

    {
        std::lock_guard lock(mutex_);
        w.mayBePlaying = true; // even if the answer never comes
        w.status.mayBePlaying = true;
    }
    const auto start = Clock::now();
    const ApiResult result = w.api->sidplay(bytes, fileNameOf(job.path), job.songnr);
    const auto answered = Clock::now();
    if (result.cancelled()) {
        return;
    }
    if (!result.ok()) {
        // 415 is the firmware's "SID File Memory Rollover", which checkFit() should have
        // caught unless the firmware only claims to have the fix.
        fail(result.status == 415 ? "the firmware refused it (ends at $FFFF)" : result.error);
        return;
    }
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(answered - start);
    updateStatus(w, job, [&](DeviceStatus& s) {
        s.state = DeviceState::Playing;
        s.message.clear();
        s.warnings = warningsOf(w);
        s.readyAt = answered + std::chrono::milliseconds(job.config.startDelayMs);
        s.lastRequestMs = static_cast<std::uint32_t>(took.count());
    });

    // A cartridge's C64 keeps its own crystal. Read once per activation, after the tune
    // started: the read halts the CPU for a moment, so it's never repeated.
    if (w.info->deviceClass == DeviceClass::Cartridge && !w.palFlagRead) {
        const ApiResult flag = w.api->readMemory(palFlagAddress, 1);
        if (flag.cancelled()) {
            return;
        }
        w.palFlagRead = true;
        if (!flag.ok() || flag.body.empty()) {
            logWarn("ultimate: %s: can't read the PAL flag: %s", job.config.name.c_str(),
                    flag.ok() ? "no data" : flag.error.c_str());
            return;
        }
        if (flag.body[0] == 0) {
            w.ntscWarning = "the C64 is NTSC: PAL tunes play about 3.8 % sharp";
            updateDevice(w, [&](DeviceStatus& s) { s.warnings = warningsOf(w); });
        }
    }
}

bool UltimateService::forceTiming(Worker& w)
{
    // A cancelled run is repeated whole by the next play; its warnings would double up.
    w.timingWarnings.clear();
    for (const TimingItem& timing : timingItems) {
        const std::string item(timing.item);
        ApiResult result = w.api->configItem(timingCategory, timing.item);
        if (result.cancelled()) {
            return false;
        }
        std::string error;
        std::optional<std::string> current;
        if (result.ok()) {
            current = parseConfigCurrent(result.body, timingCategory, timing.item, error);
        } else {
            error = result.error;
        }
        if (!current) {
            w.timingWarnings.push_back("can't read " + item + ": " + error);
            continue;
        }
        if (trimmed(*current) == timing.wanted) {
            continue;
        }
        // Remembered before the PUT: a cancelled one may still have reached the device.
        const bool first = std::none_of(w.savedTiming.begin(), w.savedTiming.end(),
                                        [&](const auto& saved) { return saved.first == item; });
        if (first) {
            w.savedTiming.emplace_back(item, *current);
        }
        result = w.api->setConfigItem(timingCategory, timing.item, timing.wanted);
        if (result.cancelled()) {
            return false;
        }
        if (!result.ok()) {
            if (first) {
                w.savedTiming.pop_back();
            }
            w.timingWarnings.push_back("can't set " + item + " to " + std::string(timing.wanted) +
                                       ": " + result.error);
        }
    }
    w.timingDone = true;
    return true;
}

bool UltimateService::restoreTiming(Worker& w, const DeviceConfig& config)
{
    w.timingDone = false;
    if (w.savedTiming.empty()) {
        return true;
    }
    std::string error;
    if (!ensureApi(w, config, error)) {
        logWarn("ultimate: %s: can't restore the timing: %s", config.name.c_str(), error.c_str());
        return true;
    }
    for (auto it = w.savedTiming.begin(); it != w.savedTiming.end();) {
        const ApiResult result = w.api->setConfigItem(timingCategory, it->first, it->second);
        if (result.cancelled()) {
            return false;
        }
        if (!result.ok()) {
            // Kept for the next restore (another deactivation or the quit).
            logWarn("ultimate: %s: can't put %s back: %s", config.name.c_str(),
                    it->first.c_str(), result.error.c_str());
            ++it;
            continue;
        }
        it = w.savedTiming.erase(it);
    }
    return true;
}

void UltimateService::runStop(Worker& w, const Job& job)
{
    std::string error;
    if (!ensureApi(w, job.config, error)) {
        updateStatus(w, job, [&](DeviceStatus& s) {
            s.state = DeviceState::Failed;
            s.message = error;
        });
        return;
    }
    const ApiResult result = w.api->reset();
    if (result.cancelled()) {
        return;
    }
    if (result.ok()) {
        resetDone(w);
    }
    updateStatus(w, job, [&](DeviceStatus& s) {
        s.state = result.ok() ? DeviceState::Idle : DeviceState::Failed;
        s.message = result.error;
    });
}

void UltimateService::runCheck(Worker& w, const Job& job)
{
    // The state after the check, unless a play or stop took over meanwhile.
    const auto finish = [&](bool ok, const std::string& message) {
        updateDevice(w, [&](DeviceStatus& s) {
            if (ok) {
                s.info = w.info;
                s.warnings = warningsOf(w);
            }
            if (s.state != DeviceState::Checking) {
                return;
            }
            if (ok || message.empty()) {
                s.state = w.config.active ? DeviceState::Idle : DeviceState::Inactive;
                s.message.clear();
            } else {
                s.state = DeviceState::Failed;
                s.message = message;
            }
        });
    };

    std::string error;
    if (!ensureApi(w, job.config, error)) {
        finish(false, error);
        return;
    }
    const ApiResult result = w.api->info();
    if (result.cancelled()) {
        finish(false, {});
        return;
    }
    if (!result.ok()) {
        finish(false, result.error);
        return;
    }
    auto info = parseInfo(result.body, error);
    if (!info) {
        finish(false, "unexpected answer to /v1/info: " + error);
        return;
    }
    w.info = std::move(info);
    w.infoFresh = true;
    logInfo("ultimate: %s: %s, firmware %s", job.config.name.c_str(), w.info->product.c_str(),
            w.info->firmware.c_str());
    finish(true, {});
}

void UltimateService::resetDone(Worker& w)
{
    std::lock_guard lock(mutex_);
    w.mayBePlaying = false;
    w.status.mayBePlaying = false;
}

void UltimateService::runRestore(Worker& w, const Job& job)
{
    if (!job.resetOnQuit) {
        std::lock_guard lock(mutex_);
        if (w.mayBePlaying) {
            // Kept playing: putting the timing back would change the clock under the tune,
            // as on quit. It's in memory only; the next power cycle restores it. And the
            // tune is the user's now: removing the device later doesn't stop it.
            w.mayBePlaying = false;
            w.status.mayBePlaying = false;
            w.savedTiming.clear();
            return;
        }
    }
    if (job.resetOnQuit) {
        std::string error;
        if (!ensureApi(w, job.config, error)) {
            return;
        }
        logInfo("ultimate: %s: let go of while playing; resetting it", job.config.name.c_str());
        const ApiResult result = w.api->reset();
        if (result.cancelled()) {
            return;
        }
        if (result.ok()) {
            resetDone(w);
        } else {
            logWarn("ultimate: %s: reset failed: %s", job.config.name.c_str(),
                    result.error.c_str());
        }
    }
    restoreTiming(w, job.config);
}

void UltimateService::runQuit(Worker& w, const Job& job)
{
    bool playing = false;
    {
        std::lock_guard lock(mutex_);
        playing = w.mayBePlaying;
    }
    if (!playing) {
        // Stopped already (or never sent anything): nothing to reset, and nothing for the
        // timing to change under.
        restoreTiming(w, job.config);
        return;
    }
    if (!job.resetOnQuit) {
        // Keep playing: putting the timing back now would change the clock under the
        // running tune. It's in memory only; the next power cycle restores it.
        return;
    }
    std::string error;
    if (!ensureApi(w, job.config, error)) {
        return;
    }
    const ApiResult result = w.api->reset();
    if (result.cancelled()) {
        return;
    }
    if (result.ok()) {
        resetDone(w);
    } else {
        logWarn("ultimate: %s: reset on quit failed: %s", job.config.name.c_str(),
                result.error.c_str());
    }
    restoreTiming(w, job.config);
}

} // namespace flipsid::ultimate
