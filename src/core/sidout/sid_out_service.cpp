// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/sidout/sid_out_service.h>

#include <flipsid/log/log.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#if defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace flipsid::sidout {
namespace {

// Between two tries while the unit takes the silence, and while its queue plays out.
constexpr std::chrono::milliseconds closePoll{3};

// As the player's render thread (renderer.cpp): a busy machine can keep a thread of
// normal priority off the CPU for longer than the unit's queue lasts (100 ms).
void raiseThreadPriority()
{
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
}

std::int64_t steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

const char* resultName(DeviceResult result) noexcept
{
    switch (result) {
    case DeviceResult::Ok: return "ok";
    case DeviceResult::Busy: return "busy";
    case DeviceResult::Timeout: return "timeout";
    case DeviceResult::Gone: return "gone";
    case DeviceResult::InUse: return "in use";
    case DeviceResult::Failed: return "failed";
    case DeviceResult::NotOpen: return "not open";
    }
    return "?";
}

// The driver closed the unit, or never had it.
bool isClosed(DeviceResult result) noexcept
{
    return result != DeviceResult::Ok && result != DeviceResult::Busy
           && result != DeviceResult::Timeout;
}

SocketMask maskOf(const SocketChips& sockets) noexcept
{
    SocketMask mask{};
    for (std::size_t socket = 0; socket < mask.size(); ++socket) {
        mask[socket] = sockets[socket] != SocketChip::NotUsed;
    }
    return mask;
}

bool anySet(const SocketMask& mask) noexcept
{
    return std::ranges::any_of(mask, [](bool set) { return set; });
}

bool sounding(SchedulerState state) noexcept
{
    return state == SchedulerState::Starting || state == SchedulerState::Playing
           || state == SchedulerState::Ending;
}

const char* modelName(SidModel model) noexcept
{
    return model == SidModel::Mos6581 ? "6581" : model == SidModel::Mos8580 ? "8580" : "any";
}

// "SID 1 (6581) on socket 1, SID 2 (8580) on socket 2 (other model)".
std::string describePlan(const StreamFormat& format, const SocketPlan& plan)
{
    std::string text;
    for (unsigned chip = 0; chip < format.chips && chip < maxChips; ++chip) {
        text += chip == 0 ? "" : ", ";
        text += "SID " + std::to_string(chip + 1) + " (" + modelName(format.models[chip]) + ") ";
        if (plan.sockets[chip] == noSocket) {
            text += "dropped: no socket";
        } else {
            text += "on socket " + std::to_string(plan.sockets[chip] + 1);
            text += plan.mismatch[chip] ? " (other model)" : "";
        }
    }
    return text;
}

} // namespace

const char* serviceStateName(ServiceState state) noexcept
{
    switch (state) {
    case ServiceState::Inactive: return "inactive";
    case ServiceState::NotConnected: return "not connected";
    case ServiceState::Opening: return "opening";
    case ServiceState::Ready: return "ready";
    case ServiceState::Playing: return "playing";
    case ServiceState::InUse: return "in use";
    case ServiceState::Failed: return "failed";
    }
    return "?";
}

SidOutService::SidOutService(std::unique_ptr<DeviceProvider> provider,
                             std::function<void()> onChange, Clock clock)
    : provider_(std::move(provider)), onChange_(std::move(onChange)),
      clock_(clock ? std::move(clock) : Clock(steadyNowNs)), stream_(std::make_unique<SidStream>())
{
}

SidOutService::~SidOutService()
{
    shutdown();
}

std::int64_t SidOutService::now() const
{
    return clock_();
}

void SidOutService::start()
{
    std::lock_guard lock(mutex_);
    if (!thread_.joinable() && !quit_) {
        thread_ = std::thread([this] { run(); });
    }
}

void SidOutService::setConfig(const SidOutConfig& config)
{
    {
        std::lock_guard lock(mutex_);
        if (wanted_ == config) {
            return;
        }
        wanted_ = config;
        configDirty_ = true;
    }
    provider_->wake();
}

SidOutStatus SidOutService::status() const
{
    std::lock_guard lock(mutex_);
    return published_;
}

bool SidOutService::waitForState(ServiceState state, std::chrono::milliseconds timeout) const
{
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, timeout, [&] { return published_.state == state; });
}

void SidOutService::shutdown(std::chrono::milliseconds budget)
{
    {
        std::lock_guard lock(mutex_);
        if (quit_) {
            return;
        }
        quit_ = true;
        // Not a deadline: the clock is the service thread's to read.
        quitBudgetNs_ = std::chrono::duration_cast<std::chrono::nanoseconds>(budget).count();
        if (!thread_.joinable()) {
            return;
        }
    }
    provider_->wake();
    thread_.join();
}

// --- The thread -------------------------------------------------------------------------

void SidOutService::run()
{
    raiseThreadPriority();
    ProviderEvents events;
    std::int64_t budgetNs = 0;
    for (;;) {
        std::optional<SidOutConfig> change;
        {
            std::lock_guard lock(mutex_);
            if (quit_) {
                budgetNs = quitBudgetNs_;
                break;
            }
            if (configDirty_) {
                change = wanted_;
                configDirty_ = false;
            }
        }
        if (change) {
            applyConfig(*change);
        }

        std::int64_t nowNs = now();
        // A tune that starts is a reason to try a unit again that was in use or failed (the
        // player's worker counts those on the stream). Seen within the idle wait.
        const std::uint32_t resets = stream_->resetRequests();
        const bool tuneStart = resets != resetSeen_
                               && (state_ == ServiceState::InUse || state_ == ServiceState::Failed);
        resetSeen_ = resets;
        if (config_.active && !open_) {
            if (events.arrived || tuneStart) {
                failures_ = 0;
            }
            if (events.arrived || tuneStart || (retryAtNs_ != 0 && nowNs >= retryAtNs_)) {
                tryOpen();
                nowNs = now();
            }
        } else if (open_ && events.left) {
            // A scheduler with nothing to play makes no device call that would notice.
            if (isClosed(device_->poll())) {
                logWarn("sid out: the unit was unplugged");
                device_->close();
                scheduler_->deviceClosed();
                open_ = false;
                failures_ = 0;
                retryAtNs_ = nowNs + notConnectedRetryNs;
                setState(ServiceState::NotConnected);
            }
        }
        if (open_) {
            tickDevice(nowNs);
        }
        publish();

        std::int64_t waitNs = serviceIdleWaitNs;
        if (open_) {
            waitNs = scheduler_->nextWakeNs() - now();
        } else if (config_.active && retryAtNs_ != 0) {
            waitNs = retryAtNs_ - now();
        }
        events = provider_->wait(std::clamp<std::int64_t>(waitNs, 0, serviceIdleWaitNs));
    }

    if (open_) {
        closeDevice(now() + budgetNs);
    }
    setState(ServiceState::Inactive);
    publish();
    if (providerStarted_) {
        provider_->stop();
    }
    scheduler_.reset();
    device_ = nullptr;
}

void SidOutService::applyConfig(const SidOutConfig& config)
{
    const SidOutConfig old = std::exchange(config_, config);
    const std::int64_t budgetNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(sidOutShutdownBudget).count();
    if (!config.active) {
        if (open_) {
            logInfo("sid out: %s was switched off", old.name.c_str());
            closeDevice(now() + budgetNs);
        }
        retryAtNs_ = 0;
        failures_ = 0;
        setState(ServiceState::Inactive);
        return;
    }
    const bool sameUnit = old.active && old.port == config.port
                          && maskOf(old.scheduler.sockets) == maskOf(config.scheduler.sockets);
    if (open_ && sameUnit) {
        // The scheduler stops a tune it was playing and asks for a Begin.
        if (!(old.scheduler == config.scheduler)) {
            logInfo("sid out: new settings for %s: clock %.3f Hz, pitch %s", config.name.c_str(),
                    config.scheduler.deviceHz,
                    config.scheduler.pitch == PitchMode::Raw ? "raw" : "corrected");
            scheduler_->configure(config.scheduler);
        }
        return;
    }
    if (open_) {
        // Sockets that have a chip now weren't reset by the open: the whole sequence again.
        closeDevice(now() + budgetNs);
    }
    providerFailed_ = false;
    failures_ = 0;
    retryAtNs_ = std::max<std::int64_t>(now(), 1);
}

// After a failure with the unit still there: a few tries, further and further apart.
void SidOutService::retryLater(std::int64_t nowNs)
{
    retryAtNs_ = failures_ < std::size(reopenBackoffNs) ? nowNs + reopenBackoffNs[failures_] : 0;
    ++failures_;
    if (retryAtNs_ == 0) {
        logWarn("sid out: giving up after %u tries; plug the unit in again, or start a tune, "
                "to try once more",
                failures_);
    }
}

void SidOutService::tryOpen()
{
    retryAtNs_ = 0;
    const SocketMask mask = maskOf(config_.scheduler.sockets);
    if (!anySet(mask)) {
        setState(ServiceState::Failed, "no socket has a chip set");
        return;
    }
    if (!providerStarted_) {
        if (providerFailed_) {
            return;
        }
        std::string error;
        if (!provider_->start(error)) {
            providerFailed_ = true;
            setState(ServiceState::Failed, "the USB layer didn't start: " + error);
            return;
        }
        providerStarted_ = true;
    }

    UnitInfo unit = provider_->find(config_.port);
    if (!unit.description.empty()) {
        unit_ = std::move(unit.description);
    }
    if (unit.presence == UnitPresence::Unsupported) {
        setState(ServiceState::Failed, unit_ + " isn't supported yet");
        return;
    }
    if (unit.presence == UnitPresence::Absent || unit.device == nullptr) {
        setState(ServiceState::NotConnected);
        retryAtNs_ = now() + notConnectedRetryNs;
        return;
    }
    if (unit.device != device_) {
        // The scheduler is bound to its device: 1 MB of backlog, allocated here once a unit.
        scheduler_.reset();
        device_ = unit.device;
        scheduler_ = std::make_unique<Scheduler>(*stream_, *device_);
    }
    scheduler_->configure(config_.scheduler);
    setState(ServiceState::Opening);
    publish();

    const DeviceResult result = device_->open(mask);
    const std::int64_t nowNs = now();
    if (result == DeviceResult::Ok) {
        scheduler_->deviceOpened(nowNs);
        open_ = true;
        openedNs_ = nowNs;
        ++opens_;
        meterAnchored_ = false;
        meterLast_ = device_->position();
        loggedScheduler_ = SchedulerState::NoDevice;
        loggedEpoch_ = 0;
        loggedTrouble_ = trouble();
        logInfo("sid out: opened %s for %s: sockets %s %s %s %s reset, clock %.3f Hz, pitch %s",
                unit_.c_str(), config_.name.c_str(),
                mask[0] ? "1" : "-", mask[1] ? "2" : "-", mask[2] ? "3" : "-", mask[3] ? "4" : "-",
                scheduler_->config().deviceHz,
                config_.scheduler.pitch == PitchMode::Raw ? "raw" : "corrected");
        setState(ServiceState::Ready);
        return;
    }
    // The driver closes a unit it gives up on; this is for the results that leave it open.
    device_->close();
    if (result == DeviceResult::InUse) {
        // Not retried by time: when the entry is ticked again, on a re-plug, at a tune start.
        setState(ServiceState::InUse, "another program has the unit");
        return;
    }
    if (result == DeviceResult::Gone) {
        setState(ServiceState::NotConnected);
    } else {
        std::string why = provider_->failureText();
        setState(ServiceState::Failed, why.empty() ? std::string(resultName(result)) : std::move(why));
    }
    retryLater(nowNs);
}

void SidOutService::tickDevice(std::int64_t nowNs)
{
    scheduler_->tick(nowNs);
    const SchedulerStatus& status = scheduler_->status();
    if (status.state == SchedulerState::NoDevice) {
        deviceLost(nowNs);
        return;
    }
    setState(sounding(status.state) ? ServiceState::Playing : ServiceState::Ready);
    measure(nowNs);
    logHealth(nowNs);
}

// The scheduler found the unit gone, failed or wedged.
void SidOutService::deviceLost(std::int64_t nowNs)
{
    const DeviceResult result = scheduler_->status().deviceResult;
    const bool wedged = scheduler_->status().wedged;
    std::string why = wedged ? std::string("not responding: switch the HardSID off and on")
                             : provider_->failureText();
    // A wedged unit is still open.
    device_->close();
    scheduler_->deviceClosed();
    open_ = false;
    if (nowNs - openedNs_ >= reopenForgiveNs) {
        failures_ = 0;
    }
    if (result == DeviceResult::Gone && !wedged) {
        logWarn("sid out: the unit was unplugged");
        retryAtNs_ = nowNs + notConnectedRetryNs;
        setState(ServiceState::NotConnected);
        return;
    }
    logWarn("sid out: lost the unit: %s (%s)", why.empty() ? "no reason given" : why.c_str(),
            wedged ? "its queue stood still" : resultName(result));
    if (result == DeviceResult::InUse) {
        setState(ServiceState::InUse, "another program has the unit");
        return;
    }
    setState(ServiceState::Failed, why.empty() ? std::string(resultName(result)) : std::move(why));
    retryLater(nowNs);
}

// Abort, silence on every socket with $18 = 0, the wait for the queue, close.
void SidOutService::closeDevice(std::int64_t deadlineNs)
{
    const std::int64_t startNs = now();
    DeviceResult result = DeviceResult::Ok;
    bool silent = false;
    // Busy or a timeout: the unit hasn't taken all of the silence yet.
    for (;;) {
        result = scheduler_->quiesce(now());
        if (result == DeviceResult::Ok || isClosed(result) || now() >= deadlineNs) {
            break;
        }
        std::this_thread::sleep_for(closePoll);
    }
    if (result == DeviceResult::Ok) {
        // The silence is about 41 ms of the unit's time.
        for (;;) {
            result = device_->poll();
            if (isClosed(result)) {
                break;
            }
            if (result == DeviceResult::Ok && device_->queueEmpty()) {
                silent = true;
                break;
            }
            if (now() >= deadlineNs) {
                break;
            }
            std::this_thread::sleep_for(closePoll);
        }
    }
    device_->close();
    scheduler_->deviceClosed();
    open_ = false;
    const double tookMs = static_cast<double>(now() - startNs) / 1e6;
    if (silent) {
        logInfo("sid out: closed %s, every socket silent with $18 = 0 (%.0f ms)", unit_.c_str(), tookMs);
    } else {
        logWarn("sid out: closed %s WITHOUT a confirmed silence: %s after %.0f ms. If a note "
                "still sounds: hardsid_probe silence, or the unit's power switch",
                unit_.c_str(), resultName(result), tookMs);
    }
}

// --- Status and log ---------------------------------------------------------------------

void SidOutService::setState(ServiceState state, std::string message)
{
    if (state == state_ && message == message_) {
        return;
    }
    if (state == ServiceState::Failed || state == ServiceState::InUse) {
        logWarn("sid out: %s: %s", serviceStateName(state), message.c_str());
    } else {
        logInfo("sid out: %s", serviceStateName(state));
    }
    state_ = state;
    message_ = std::move(message);
    publish();
    changed_.notify_all();
    if (onChange_) {
        onChange_();
    }
}

void SidOutService::publish()
{
    std::lock_guard lock(mutex_);
    published_.state = state_;
    if (published_.message != message_) {
        published_.message = message_;
    }
    const std::string& id = config_.active ? config_.id : std::string();
    if (published_.id != id) {
        published_.id = id;
    }
    if (published_.unit != unit_) {
        published_.unit = unit_;
    }
    published_.scheduler = scheduler_ ? scheduler_->status() : SchedulerStatus{};
    published_.lostRecords = stream_->lostRecords();
    published_.opens = opens_;
    const std::int64_t spanNs = meterAnchored_ ? meterEndNs_ - meterAnchorNs_ : 0;
    if (spanNs >= 1'000'000'000) {
        published_.measuredSeconds = static_cast<double>(spanNs) / 1e9;
        published_.measuredHz = static_cast<double>(meterEnd_ - meterAnchor_) / published_.measuredSeconds;
    } else {
        published_.measuredSeconds = 0.0;
        published_.measuredHz = 0.0;
    }
}

// The unit's clock, from the steps of its position (a package boundary each) while one
// primed timeline plays: anything that stops or restarts the unit's timeline starts over.
void SidOutService::measure(std::int64_t nowNs)
{
    const SchedulerStatus& status = scheduler_->status();
    const std::uint64_t position = device_->position();
    if (status.state != SchedulerState::Playing || status.primes != meterPrimes_
        || status.aborts != meterAborts_ || status.underruns != meterUnderruns_) {
        meterPrimes_ = status.primes;
        meterAborts_ = status.aborts;
        meterUnderruns_ = status.underruns;
        meterAnchored_ = false;
        meterLast_ = position;
        return;
    }
    if (position == meterLast_) {
        return;
    }
    meterLast_ = position;
    if (!meterAnchored_) {
        meterAnchored_ = true;
        meterAnchor_ = position;
        meterAnchorNs_ = nowNs;
    }
    meterEnd_ = position;
    meterEndNs_ = nowNs;
}

SidOutService::Trouble SidOutService::trouble() const
{
    Trouble trouble;
    if (scheduler_) {
        const SchedulerStatus& status = scheduler_->status();
        trouble.lateWrites = status.lateWrites;
        trouble.underruns = status.underruns;
        trouble.backlogOverflows = status.backlogOverflows;
        trouble.timeouts = status.timeouts;
    }
    trouble.lostRecords = stream_->lostRecords();
    return trouble;
}

void SidOutService::logHealth(std::int64_t nowNs)
{
    const SchedulerStatus& status = scheduler_->status();
    if (status.epoch != 0 && status.epoch != loggedEpoch_) {
        loggedEpoch_ = status.epoch;
        logInfo("sid out: tune %u: %.3f Hz, %s", status.epoch,
                static_cast<double>(status.format.clockMilliHz) / 1000.0,
                describePlan(status.format, status.plan).c_str());
    }
    if (status.state != loggedScheduler_) {
        logInfo("sid out: scheduler %s -> %s%s", schedulerStateName(loggedScheduler_),
                schedulerStateName(status.state), status.staleClock ? " (stale clock)" : "");
        loggedScheduler_ = status.state;
        healthLogNs_ = nowNs;
    }
    const Trouble current = trouble();
    if (!(current == loggedTrouble_) && nowNs - troubleLogNs_ >= troubleLogIntervalNs) {
        const auto delta = [](std::uint64_t now, std::uint64_t before) {
            return static_cast<unsigned long long>(now - before);
        };
        logWarn("sid out: since the last such line: late writes +%llu (%llu), underruns +%llu "
                "(%llu), backlog overflows +%llu, timeouts +%llu, stream records lost +%llu",
                delta(current.lateWrites, loggedTrouble_.lateWrites),
                static_cast<unsigned long long>(current.lateWrites),
                delta(current.underruns, loggedTrouble_.underruns),
                static_cast<unsigned long long>(current.underruns),
                delta(current.backlogOverflows, loggedTrouble_.backlogOverflows),
                delta(current.timeouts, loggedTrouble_.timeouts),
                delta(current.lostRecords, loggedTrouble_.lostRecords));
        loggedTrouble_ = current;
        troubleLogNs_ = nowNs;
    }
    if (status.state == SchedulerState::Playing && nowNs - healthLogNs_ >= healthLogIntervalNs) {
        healthLogNs_ = nowNs;
        const std::int64_t spanNs = meterAnchored_ ? meterEndNs_ - meterAnchorNs_ : 0;
        char rate[80] = "clock not measured yet";
        if (spanNs >= 1'000'000'000) {
            const double seconds = static_cast<double>(spanNs) / 1e9;
            std::snprintf(rate, sizeof(rate), "%.1f device cycles/s over %.0f s",
                          static_cast<double>(meterEnd_ - meterAnchor_) / seconds, seconds);
        }
        logInfo("sid out: playing: %s; queue %.0f ms, drift %lld cycles, trim %lld; writes "
                "%llu, late %llu, underruns %llu, busy %llu, timeouts %llu, aborts %llu, dropped "
                "%llu, lost %llu",
                rate, static_cast<double>(status.queuedCycles) * 1000.0 / scheduler_->config().deviceHz,
                static_cast<long long>(status.driftCycles), static_cast<long long>(status.trimCycles),
                static_cast<unsigned long long>(status.writesSent),
                static_cast<unsigned long long>(status.lateWrites),
                static_cast<unsigned long long>(status.underruns),
                static_cast<unsigned long long>(status.busy),
                static_cast<unsigned long long>(status.timeouts),
                static_cast<unsigned long long>(status.aborts),
                static_cast<unsigned long long>(status.droppedRecords),
                static_cast<unsigned long long>(stream_->lostRecords()));
    }
}

} // namespace flipsid::sidout
