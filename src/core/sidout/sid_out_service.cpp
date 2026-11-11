// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/sid_out_service.h>

#include <flipsid/log/log.h>
#include <flipsid/platform/thread_priority.h>
#include <flipsid/sidout/sequences.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace flipsid::sidout {
namespace {

// Between two tries while the unit takes the silence, and while its queue plays out.
constexpr std::chrono::milliseconds closePoll{3};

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
            text += chip == 0 && plan.playOn ? " (play on)" : "";
            text += plan.byDefault[chip] ? " (default)" : "";
            text += plan.chosen[chip] ? " (chosen for the tune)" : "";
        }
    }
    text += plan.playOnIgnored ? "; play on names a socket with no chip and is ignored" : "";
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

void SidOutService::requestTest(const SidOutTest& test)
{
    {
        std::lock_guard lock(mutex_);
        if (quit_) {
            return;
        }
        testWanted_ = test;
    }
    provider_->wake();
}

void SidOutService::requestUnitList()
{
    {
        std::lock_guard lock(mutex_);
        if (quit_) {
            return;
        }
        listWanted_ = true;
    }
    provider_->wake();
}

void SidOutService::cancelTest()
{
    {
        std::lock_guard lock(mutex_);
        if (testWanted_ && testWanted_->kind == SidOutTestKind::Calibrate) {
            testWanted_.reset();
        }
        testCancel_ = true;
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

bool SidOutService::suspend(std::chrono::milliseconds budget)
{
    std::unique_lock lock(mutex_);
    if (quit_ || !thread_.joinable()) {
        return true;
    }
    suspendWanted_ = true;
    suspendBudgetNs_ = std::chrono::duration_cast<std::chrono::nanoseconds>(budget).count();
    lock.unlock();
    provider_->wake();
    lock.lock();
    // The budget is the unit's; the thread may be inside a transfer's timeout before it.
    return changed_.wait_for(lock, budget + std::chrono::milliseconds(500),
                             [this] { return suspendedNow_ || quit_; });
}

void SidOutService::resume()
{
    {
        std::lock_guard lock(mutex_);
        if (!suspendWanted_) {
            return;
        }
        suspendWanted_ = false;
    }
    provider_->wake();
}

// --- The thread -------------------------------------------------------------------------

void SidOutService::run()
{
    // As the player's render thread: a busy machine can keep a thread of normal priority
    // off the CPU for longer than the unit's queue lasts (100 ms). MMCSS only while the unit
    // plays on Windows; macOS's time-constraint policy and Linux's real time are for the
    // thread's life (platform/thread_priority.h says why). A first try here for the log.
    // The deadline: a tick every 2 ms, which mostly waits for the USB transfers.
    platform::TimeCriticalThread priority({.periodUs = 2'000, .computationUs = 500});
    priority.setMmcss(true);
    logInfo("sid out: service thread at %s while playing", priority.describe());
    priority.setMmcss(false);
    ProviderEvents events;
    std::int64_t budgetNs = 0;
    for (;;) {
        std::optional<SidOutConfig> change;
        std::optional<SidOutTest> test;
        bool list = false;
        bool suspendWanted = false;
        std::int64_t suspendBudgetNs = 0;
        {
            std::lock_guard lock(mutex_);
            if (quit_) {
                budgetNs = quitBudgetNs_;
                break;
            }
            suspendWanted = suspendWanted_;
            suspendBudgetNs = suspendBudgetNs_;
            if (configDirty_) {
                change = wanted_;
                configDirty_ = false;
            }
            test = std::exchange(testWanted_, std::nullopt);
            list = std::exchange(listWanted_, false);
            // A cancel is for the test that runs: one from before this test isn't its.
            testCancel_ = false;
        }
        if (suspendWanted != suspended_) {
            applySuspend(suspendWanted, suspendBudgetNs);
        }
        if (change) {
            applyConfig(*change);
        }
        // The units plugged in: when asked, and kept up to date from then on and while the
        // USB layer runs, at every unit that comes or goes (#315, part 2).
        if (!list && providerStarted_ && (unitLists_ == 0 || events.arrived || events.left)) {
            list = true;
        }
        if (list) {
            std::string error;
            if (!providerStarted_ && !providerFailed_) {
                providerStarted_ = provider_->start(error);
                providerFailed_ = !providerStarted_;
            }
            units_ = providerStarted_ ? provider_->list() : std::vector<UnitInfo>{};
            for (UnitInfo& unit : units_) {
                unit.device = nullptr;
            }
            ++unitLists_;
            publish();
            if (onChange_) {
                onChange_();
            }
        }
        if (test) {
            runTest(*test);
            // A suspend or a quit that cut the test short comes before the reopen below.
            events = {};
            continue;
        }

        std::int64_t nowNs = now();
        // A tune that starts is a reason to try a unit again that was in use or failed (the
        // player's worker counts those on the stream). Seen within the idle wait.
        const std::uint32_t resets = stream_->resetRequests();
        const bool tuneStart = resets != resetSeen_
                               && (state_ == ServiceState::InUse || state_ == ServiceState::Failed);
        resetSeen_ = resets;
        if (config_.active && !open_ && !suspended_) {
            if (events.arrived || tuneStart) {
                failures_ = 0;
            }
            bool open = events.arrived || tuneStart || (retryAtNs_ != 0 && nowNs >= retryAtNs_);
            if (!open && state_ == ServiceState::InUse && inUseCheckAtNs_ != 0
                && nowNs >= inUseCheckAtNs_) {
                open = recheckInUse(nowNs);
            }
            if (open) {
                tryOpen();
                nowNs = now();
            }
        } else if (open_ && events.left) {
            // A scheduler with nothing to play makes no device call that would notice.
            pollOpenUnit(nowNs);
        }
        if (reopening_ && !suspended_) {
            // A unit that was ours before a sleep or a stall: back, or after the grace
            // (USB devices return one by one after a wake) lost.
            if (open_) {
                reopening_ = false;
            } else if (nowNs >= reopenLossAtNs_) {
                reopening_ = false;
                noteLoss();
            }
        }
        if (open_) {
            tickDevice(nowNs);
        }
        publish();

        const std::int64_t beforeNs = now();
        std::int64_t waitNs = serviceIdleWaitNs;
        if (open_) {
            waitNs = scheduler_->nextWakeNs() - beforeNs;
        } else if (config_.active && !suspended_) {
            std::int64_t atNs = retryAtNs_;
            if (state_ == ServiceState::InUse && inUseCheckAtNs_ != 0) {
                atNs = atNs == 0 ? inUseCheckAtNs_ : std::min(atNs, inUseCheckAtNs_);
            }
            if (atNs != 0) {
                waitNs = atNs - beforeNs;
            }
        }
        waitNs = std::clamp<std::int64_t>(waitNs, 0, serviceIdleWaitNs);
        priority.setMmcss(state_ == ServiceState::Playing);
        events = provider_->wait(waitNs);
        const std::int64_t lateNs = now() - beforeNs - waitNs;
        worstWakeLateNs_ = std::max(worstWakeLateNs_, lateNs);
        if (lateNs >= hostStallNs) {
            hostStalled(lateNs);
        }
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

// The computer is about to sleep, or woke (suspend(), resume()).
void SidOutService::applySuspend(bool wanted, std::int64_t budgetNs)
{
    if (wanted) {
        if (open_) {
            logInfo("sid out: the computer is going to sleep: letting go of %s", unit_.c_str());
            closeDevice(now() + budgetNs);
            reopening_ = true;
        } else {
            logInfo("sid out: the computer is going to sleep");
        }
        suspended_ = true;
        retryAtNs_ = 0;
        inUseCheckAtNs_ = 0;
        setState(ServiceState::Inactive);
    } else {
        logInfo("sid out: the computer woke");
        suspended_ = false;
        if (config_.active) {
            // As after a re-plug: the whole open sequence, and a Begin for what plays.
            failures_ = 0;
            retryAtNs_ = std::max<std::int64_t>(now(), 1);
            reopenLossAtNs_ = retryAtNs_ + wakeGraceNs;
        } else {
            reopening_ = false;
        }
    }
    publish();
    {
        std::lock_guard lock(mutex_);
        suspendedNow_ = suspended_;
    }
    changed_.notify_all();
    if (onChange_) {
        onChange_();
    }
}

// A wait came back seconds late: the host slept without telling, or the process was
// stopped. The unit ran through its queue long ago, and what the scheduler holds is from
// before: nothing of it is sent.
void SidOutService::hostStalled(std::int64_t lateNs)
{
    logWarn("sid out: this computer stood still for %.1f s (asleep, or the process was "
            "stopped)%s",
            static_cast<double>(lateNs) / 1e9,
            open_ && !suspended_ ? ": the unit is silenced and opened again" : "");
    if (!open_ || suspended_) {
        return;
    }
    const std::int64_t budgetNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(sidOutShutdownBudget).count();
    closeDevice(now() + budgetNs);
    reopening_ = true;
    failures_ = 0;
    retryAtNs_ = std::max<std::int64_t>(now(), 1);
    reopenLossAtNs_ = retryAtNs_ + wakeGraceNs;
}

// An open unit was lost without being asked to let go.
void SidOutService::noteLoss()
{
    ++losses_;
    publish();
    if (onChange_) {
        onChange_();
    }
}

// The unit is in use. Where the system names who has it, it is asked again every
// inUseRecheckNs, so the unit is picked up when that program lets go.
void SidOutService::enterInUse(std::int64_t nowNs)
{
    const UnitHolder holder = provider_->holder(config_.port);
    inUseCheckAtNs_ = holder.hold == UnitHold::Held ? nowNs + inUseRecheckNs : 0;
    setState(ServiceState::InUse, inUseMessage());
}

// True when the unit reads free: the caller opens it.
bool SidOutService::recheckInUse(std::int64_t nowNs)
{
    const UnitHolder holder = provider_->holder(config_.port);
    inUseCheckAtNs_ = 0;
    switch (holder.hold) {
    case UnitHold::Free:
        logInfo("sid out: the unit was let go of");
        failures_ = 0;
        return true;
    case UnitHold::Held:
        inUseCheckAtNs_ = nowNs + inUseRecheckNs;
        if (!holder.owner.empty()) {
            // Another program may have taken it meanwhile.
            setState(ServiceState::InUse, "in use by " + holder.owner);
        }
        return false;
    case UnitHold::Absent:
        retryAtNs_ = nowNs + notConnectedRetryNs;
        setState(ServiceState::NotConnected);
        return false;
    case UnitHold::Unknown:
        break;
    }
    return false;
}

// One status read of the open unit, outside the scheduler's own. False when that found it
// gone: the unit is closed then, and looked for again.
bool SidOutService::pollOpenUnit(std::int64_t nowNs)
{
    if (!isClosed(device_->poll())) {
        return true;
    }
    logWarn("sid out: the unit was unplugged");
    device_->close();
    scheduler_->deviceClosed();
    open_ = false;
    ++losses_;
    failures_ = 0;
    retryAtNs_ = nowNs + notConnectedRetryNs;
    setState(ServiceState::NotConnected);
    return false;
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
        inUseCheckAtNs_ = 0;
        reopening_ = false;
        failures_ = 0;
        setState(ServiceState::Inactive);
        return;
    }
    // An entry that gets the port its unit was found at keeps the unit (#315, part 2).
    const bool samePort = old.port == config.port || (old.port.empty() && config.port == location_);
    const bool sameUnit = old.active && old.id == config.id && samePort && old.model == config.model
                          && maskOf(old.scheduler.sockets) == maskOf(config.scheduler.sockets);
    if (open_ && sameUnit) {
        // The scheduler stops a tune it was playing and asks for a Begin.
        if (!(old.scheduler == config.scheduler)) {
            char playOn[24] = "automatic";
            if (config.scheduler.playOn != 0) {
                std::snprintf(playOn, sizeof(playOn), "socket %u",
                              static_cast<unsigned>(config.scheduler.playOn));
            }
            logInfo("sid out: new settings for %s: clock %.3f Hz, pitch %s, play on %s%s",
                    config.name.c_str(), config.scheduler.deviceHz,
                    config.scheduler.pitch == PitchMode::Raw ? "raw" : "corrected", playOn,
                    old.scheduler.defaults == config.scheduler.defaults ? "" : ", other defaults");
            scheduler_->configure(config.scheduler);
        }
        return;
    }
    if (open_) {
        // Sockets that have a chip now weren't reset by the open: the whole sequence again.
        closeDevice(now() + budgetNs);
    }
    if (old.id != config.id || !samePort) {
        location_.clear(); // another unit's, until it is found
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

    UnitInfo unit = provider_->find(config_.port, config_.model, config_.taken);
    if (!unit.description.empty()) {
        unit_ = std::move(unit.description);
        location_ = unit.location;
    }
    if (unit.presence == UnitPresence::OtherModel) {
        setState(ServiceState::Failed, unit_ + " is another model: add it as a device of its own");
        return;
    }
    if (unopenable(unit.presence)) {
        // Looked for as often as an absent unit: it opens once the driver is on it, or
        // once it has started with the bandwidth back.
        const bool bandwidth = unit.presence == UnitPresence::NoBandwidth;
        openRefused_ = true;
        noBandwidth_ = bandwidth;
        setState(ServiceState::Failed, bandwidth ? noBandwidthMessage : noDriverMessage);
        retryAtNs_ = now() + notConnectedRetryNs;
        return;
    }
    if (unit.presence == UnitPresence::Absent || unit.device == nullptr) {
        setState(ServiceState::NotConnected);
        retryAtNs_ = now() + notConnectedRetryNs;
        return;
    }
    if (unit.device != device_ || !scheduler_) {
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
        loggedStuck_ = scheduler_->status().stuckRestarts;
        logInfo("sid out: opened %s for %s: sockets %s %s %s %s reset, clock %.3f Hz, pitch %s",
                unit_.c_str(), config_.name.c_str(),
                mask[0] ? "1" : "-", mask[1] ? "2" : "-", mask[2] ? "3" : "-", mask[3] ? "4" : "-",
                scheduler_->config().deviceHz,
                config_.scheduler.pitch == PitchMode::Raw ? "raw" : "corrected");
        setState(ServiceState::Ready);
        return;
    }
    // Why, before the close: a close forgets the failure, and the row said only "failed"
    // with no setup help (#419, the user's first try on Linux, 2026-10-26).
    const bool failed = result != DeviceResult::InUse && result != DeviceResult::Gone;
    const std::string why = failed ? provider_->failureText() : std::string();
    const bool refused = failed && provider_->openRefused();
    // The driver closes a unit it gives up on; this is for the results that leave it open.
    device_->close();
    if (result == DeviceResult::InUse) {
        // Not opened by time: when the entry is ticked again, on a re-plug, at a tune start,
        // and when the system says its owner let go.
        enterInUse(nowNs);
        return;
    }
    if (result == DeviceResult::Gone) {
        setState(ServiceState::NotConnected);
    } else {
        openRefused_ = refused;
        noBandwidth_ = false;
        setState(ServiceState::Failed, why.empty() ? std::string(resultName(result)) : why);
    }
    retryLater(nowNs);
}

// Who has the unit when the driver can say ("in use by flipSID (pid 71004)").
std::string SidOutService::inUseMessage()
{
    std::string text = provider_->inUseText();
    return text.empty() ? std::string("another program has the unit") : text;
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
    ++losses_;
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
        enterInUse(nowNs);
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

// --- Tests ------------------------------------------------------------------------------

bool SidOutService::cancelAsked() const
{
    std::lock_guard lock(mutex_);
    return testCancel_;
}

// A quit, or the computer going to sleep: a test that runs ends now, in silence.
bool SidOutService::cutAsked() const
{
    std::lock_guard lock(mutex_);
    return quit_ || (suspendWanted_ && !suspended_);
}

void SidOutService::endTest(bool passed, std::string message)
{
    test_.state = passed ? SidOutTestState::Passed : SidOutTestState::Failed;
    test_.message = std::move(message);
    if (passed) {
        logInfo("sid out: test passed (%s)", test_.unit.c_str());
    } else {
        logWarn("sid out: test failed: %s", test_.message.c_str());
    }
    publish();
    changed_.notify_all();
    if (onChange_) {
        onChange_();
    }
}

void SidOutService::runTest(const SidOutTest& test)
{
    const bool tone = test.kind == SidOutTestKind::Tone;
    const bool calibration = test.kind == SidOutTestKind::Calibrate;
    // What lets go of an open unit first: it isn't the scheduler's while the test has it.
    const bool own = tone || calibration;
    test_ = SidOutTestResult{test_.serial + 1, SidOutTestState::Running, test.kind, test.id,
                             test.socket, {}, {}, {}};
    if (tone) {
        logInfo("sid out: test of %s: a tone on socket %u", test.name.c_str(), test.socket + 1u);
    } else if (calibration) {
        logInfo("sid out: clock calibration of %s: delays only, no SID register is written",
                test.name.c_str());
    } else {
        logInfo("sid out: test of %s: a status read", test.name.c_str());
    }
    publish();
    if (onChange_) {
        onChange_();
    }

    if (tone && test.socket >= maxSockets) {
        endTest(false, "no such socket");
        return;
    }
    if (open_ && (test.port != config_.port || test.model != config_.model)) {
        // One transport at a time: finding another unit would take this one away.
        endTest(false, "another HardSID entry has its unit open: untick that one first");
        return;
    }
    if (own && open_ && sounding(scheduler_->status().state)) {
        endTest(false, "a tune is playing: stop it first");
        return;
    }
    if (open_ && !own) {
        // The ticked entry's unit: one status read beside the scheduler's own.
        test_.unit = unit_;
        if (pollOpenUnit(now())) {
            endTest(true, {});
        } else {
            endTest(false, "not connected");
        }
        return;
    }

    // In an open and close of the test's own.
    const std::int64_t budgetNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(sidOutShutdownBudget).count();
    bool reopen = false;
    if (open_) {
        logInfo("sid out: letting go of %s for the test", unit_.c_str());
        closeDevice(now() + budgetNs);
        reopen = true;
    }
    const auto again = [&] {
        // The ticked entry gets its unit back, or one more try at it.
        if (config_.active && !open_) {
            failures_ = 0;
            retryAtNs_ = std::max<std::int64_t>(now(), 1);
        }
    };
    if (!providerStarted_) {
        std::string error;
        if (providerFailed_ || !provider_->start(error)) {
            providerFailed_ = true;
            endTest(false, error.empty() ? std::string("the USB layer didn't start")
                                         : "the USB layer didn't start: " + error);
            return;
        }
        providerStarted_ = true;
    }
    UnitInfo unit = provider_->find(test.port, test.model);
    test_.unit = unit.description;
    if (unit.presence == UnitPresence::Present && unit.device != nullptr
        && unit.device != device_) {
        // Another unit than the scheduler was bound to: tryOpen() makes a new one.
        scheduler_.reset();
        device_ = unit.device;
    }
    if (unit.presence == UnitPresence::OtherModel) {
        endTest(false, unit.description + " is another model: add it as a device of its own");
        return;
    }
    if (unopenable(unit.presence)) {
        if (reopen) {
            again();
        }
        const bool bandwidth = unit.presence == UnitPresence::NoBandwidth;
        test_.openRefused = true;
        test_.noBandwidth = bandwidth;
        endTest(false, bandwidth ? noBandwidthMessage : noDriverMessage);
        return;
    }
    if (unit.presence == UnitPresence::Absent || unit.device == nullptr) {
        if (reopen) {
            again();
        }
        endTest(false, "not connected");
        return;
    }
    if (config_.active && test.port == config_.port && test.model == config_.model
        && !unit.description.empty()) {
        unit_ = unit.description;
    }

    SocketMask mask{};
    if (tone) {
        mask[test.socket] = true;
    }
    DeviceResult result = device_->open(mask);
    if (result == DeviceResult::Ok) {
        result = tone ? playTone(test.socket)
                 : calibration ? calibrate(test.seconds) : device_->poll();
    }
    std::string why;
    if (calibration && test_.calibration.cancelled) {
        why = "cancelled";
    } else if (calibration && result == DeviceResult::Ok && !test_.calibration.estimate.valid) {
        why = "the unit's position was never seen moving twice: nothing to time";
    } else if (calibration && result == DeviceResult::Timeout
               && test_.calibration.totalSeconds > 0.0) {
        // (Not an open that timed out: the run had begun.)
        why = "the unit stopped taking or playing the delays";
    } else if (result == DeviceResult::InUse) {
        why = inUseMessage();
    } else if (result == DeviceResult::Gone) {
        why = "not connected";
    } else if (result != DeviceResult::Ok) {
        why = provider_->failureText();
        if (why.empty()) {
            why = resultName(result);
        }
        test_.openRefused = provider_->openRefused();
    }
    device_->close();
    if (result == DeviceResult::Ok || reopen) {
        again();
    }
    // Not in the call: the order of its arguments is the compiler's, and MSVC moves `why`
    // away first, so every failure with a reason passed.
    const bool passed = result == DeviceResult::Ok && why.empty();
    endTest(passed, std::move(why));
}

// Submits and flushes `ops`, waiting out Busy and lone timeouts until the deadline.
DeviceResult SidOutService::sendAll(std::span<const DeviceOp> ops, std::int64_t deadlineNs)
{
    std::size_t offset = 0;
    for (;;) {
        DeviceResult result = DeviceResult::Ok;
        if (offset < ops.size()) {
            const SubmitResult sent = device_->submit(ops.subspan(offset));
            offset += sent.accepted;
            result = sent.result;
        }
        if (result == DeviceResult::Ok) {
            result = device_->flush();
        }
        if (result == DeviceResult::Ok || isClosed(result) || now() >= deadlineNs) {
            return result;
        }
        std::this_thread::sleep_for(closePoll);
    }
}

// The note, a second of it a package at a time, and the silence. The unit is open with
// this socket alone, so it was reset. Whatever goes wrong on the way, the silence is still
// sent while the unit is there; a quit cuts the note short.
DeviceResult SidOutService::playTone(std::uint8_t socket)
{
    constexpr std::int64_t sendLimitNs = 500'000'000;
    const std::int64_t startNs = now();
    // A unit that sounds one socket at a time connects this one first (a UPlay's relay,
    // about 250 ms of its time).
    std::array<DeviceOp, maxConnectOps> connect{};
    const std::size_t connectCount = device_->connectOps(socket, connect);
    DeviceResult result = sendAll(std::span<const DeviceOp>(connect.data(), connectCount),
                                  startNs + sendLimitNs);
    const OpSequence on = testToneSequence(socket);
    if (result == DeviceResult::Ok) {
        result = sendAll(on.span(), startNs + sendLimitNs);
    }
    bool cut = false;
    for (std::uint64_t left = testToneCycles; result == DeviceResult::Ok && left != 0 && !cut;) {
        const auto span = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(left, testTonePackageCycles));
        const DeviceOp hold = delayOp(span);
        result = sendAll(std::span<const DeviceOp>(&hold, 1), now() + sendLimitNs);
        if (result != DeviceResult::Ok) {
            break;
        }
        left -= span;
        // A short queue, so that a quit ends the note within a few packages.
        for (;;) {
            if (cutAsked()) {
                cut = true;
                break;
            }
            const std::int64_t nowNs = now();
            const DeviceResult polled = device_->poll();
            if (isClosed(polled)) {
                result = polled;
                break;
            }
            if (polled == DeviceResult::Ok
                && device_->sentCycles() - device_->position() < testToneQueueCycles) {
                break;
            }
            if (nowNs - startNs >= testToneLimitNs) {
                result = DeviceResult::Timeout;
                break;
            }
            std::this_thread::sleep_for(closePoll);
        }
    }
    if (isClosed(result)) {
        return result;
    }
    if (cut || result != DeviceResult::Ok) {
        device_->abort();
    }
    SocketState state;
    state.socket = socket;
    state.control[0] = testToneControl;
    const OpSequence silence =
        silenceSequence(std::span<const SocketState>(&state, 1), VolumeRegister::Zero);
    DeviceResult silenced = sendAll(silence.span(), now() + sendLimitNs);
    // The silence is about 41 ms of the unit's time, behind what is left of the note.
    for (const std::int64_t deadlineNs = now() + sendLimitNs; silenced == DeviceResult::Ok;) {
        const DeviceResult polled = device_->poll();
        if (isClosed(polled)) {
            silenced = polled;
        } else if (polled == DeviceResult::Ok && device_->queueEmpty()) {
            break;
        } else if (now() >= deadlineNs) {
            silenced = DeviceResult::Timeout;
        } else {
            std::this_thread::sleep_for(closePoll);
        }
    }
    if (silenced != DeviceResult::Ok) {
        logWarn("sid out: the test tone's silence wasn't confirmed: %s", resultName(silenced));
    }
    return result != DeviceResult::Ok ? result : silenced;
}

// The unit's clock against this one (clock_calibration.h): packages of one delay each for
// `seconds`, timed by the steps of the unit's position. The unit is open with no socket, so
// nothing was reset and no SID register is written: it is left as it was found, with an
// empty queue. A cancel or a quit aborts what is queued. Ok with the result in
// test_.calibration; Timeout when the unit stopped getting on.
DeviceResult SidOutService::calibrate(double seconds)
{
    ClockCalibration run(*device_, seconds);
    SidOutCalibration& out = test_.calibration;
    out.totalSeconds = run.totalSeconds();
    const std::int64_t startNs = now();
    // The run's own length, and room for a unit that is slow or idled now and then.
    const auto limitNs = static_cast<std::int64_t>(run.totalSeconds() * 1.05e9) + 5'000'000'000;
    // The first round says how long the run is.
    std::int64_t publishNs = startNs - calibrationPublishNs;
    std::int64_t logNs = startNs;
    const auto take = [&] {
        out.sentSeconds = run.sentSeconds();
        out.estimate = run.estimate();
        out.restarts = run.restarts();
    };
    DeviceResult result = DeviceResult::Ok;
    bool cut = false;
    for (;;) {
        if (cutAsked() || cancelAsked()) {
            cut = true;
            break;
        }
        result = run.step(clock_);
        if (isClosed(result)) {
            take();
            return result;
        }
        if (run.done()) {
            result = DeviceResult::Ok;
            break;
        }
        const std::int64_t nowNs = now();
        if (run.stillNs() >= calibrationStillNs || nowNs - startNs >= limitNs) {
            result = DeviceResult::Timeout;
            break;
        }
        if (nowNs - publishNs >= calibrationPublishNs) {
            publishNs = nowNs;
            take();
            publish();
            if (onChange_) {
                onChange_();
            }
        }
        if (nowNs - logNs >= calibrationLogNs) {
            logNs = nowNs;
            if (out.estimate.valid) {
                logInfo("sid out: calibrating: %.0f of %.0f s, %+.1f ppm, good to %.1f ppm so far",
                        out.sentSeconds, out.totalSeconds, out.estimate.ppm, out.estimate.boundPpm);
            }
        }
        std::this_thread::sleep_for(std::chrono::nanoseconds(calibrationPollNs));
    }
    take();
    if (cut || result != DeviceResult::Ok) {
        // What is still queued are delays: dropping them leaves nothing behind.
        const DeviceResult aborted = device_->abort();
        if (isClosed(aborted)) {
            return aborted;
        }
        out.cancelled = cut;
        if (cut) {
            logInfo("sid out: clock calibration cancelled after %.0f of %.0f s", out.sentSeconds,
                    out.totalSeconds);
        }
        return result;
    }
    // The last package, 15 ms of it at most.
    for (const std::int64_t deadlineNs = now() + 500'000'000;;) {
        const DeviceResult polled = device_->poll();
        if (isClosed(polled)) {
            return polled;
        }
        if (polled == DeviceResult::Ok && device_->queueEmpty()) {
            break;
        }
        if (now() >= deadlineNs) {
            device_->abort();
            break;
        }
        std::this_thread::sleep_for(closePoll);
    }
    const ClockEstimate& estimate = out.estimate;
    if (estimate.valid) {
        logInfo("sid out: clock calibration: %.1f device cycles per host second, %+.1f ppm "
                "against 1 MHz, good to %.1f ppm (%llu cycles in %.3f s; %llu packages, the unit "
                "ran empty %u times)%s",
                estimate.hz, estimate.ppm, estimate.boundPpm,
                static_cast<unsigned long long>(estimate.cycles), estimate.seconds,
                static_cast<unsigned long long>(run.packagesSent()), out.restarts,
                calibrationStorable(estimate) ? "" : ": too rough to store");
    }
    return DeviceResult::Ok;
}

// --- Status and log ---------------------------------------------------------------------

void SidOutService::setState(ServiceState state, std::string message)
{
    if (state != ServiceState::Failed) {
        openRefused_ = false;
        noBandwidth_ = false;
    }
    if (state == state_ && message == message_) {
        if (published_.openRefused != openRefused_ || published_.noBandwidth != noBandwidth_) {
            publish();
        }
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
    published_.openRefused = openRefused_;
    published_.noBandwidth = noBandwidth_;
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
    published_.location = location_;
    published_.units = units_;
    published_.unitLists = unitLists_;
    published_.scheduler = scheduler_ ? scheduler_->status() : SchedulerStatus{};
    published_.lostRecords = stream_->lostRecords();
    published_.opens = opens_;
    published_.losses = losses_;
    published_.suspended = suspended_;
    if (!(published_.test == test_)) {
        published_.test = test_;
    }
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
    worstClockAgeNs_ = std::max(worstClockAgeNs_, status.clockAgeNs);
    if (status.epoch != 0 && status.epoch != loggedEpoch_) {
        loggedEpoch_ = status.epoch;
        logInfo("sid out: tune %u: %.3f Hz, %s", status.epoch,
                static_cast<double>(status.format.clockMilliHz) / 1000.0,
                describePlan(status.format, status.plan).c_str());
        if (status.plan.anyMismatch() || status.plan.dropped != 0) {
            logWarn("sid out: tune %u doesn't get the chips it asks for: %u of its SIDs on "
                    "the other model, %u without a socket",
                    status.epoch,
                    static_cast<unsigned>(status.plan.mismatch[0] + status.plan.mismatch[1]
                                          + status.plan.mismatch[2]),
                    static_cast<unsigned>(status.plan.dropped));
        }
    }
    if (status.state != loggedScheduler_) {
        logInfo("sid out: scheduler %s -> %s%s", schedulerStateName(loggedScheduler_),
                schedulerStateName(status.state), status.staleClock ? " (stale clock)" : "");
        // What came while nothing played isn't the tune's; a stall that made a re-prime or a
        // hold (a stale clock) still shows on the next line.
        const auto idle = [](SchedulerState state) {
            return state == SchedulerState::NoDevice || state == SchedulerState::Idle
                   || state == SchedulerState::Ended;
        };
        if (idle(status.state) || idle(loggedScheduler_)) {
            worstWakeLateNs_ = 0;
            worstClockAgeNs_ = 0;
        }
        loggedScheduler_ = status.state;
        healthLogNs_ = nowNs;
    }
    if (status.stuckRestarts != loggedStuck_) {
        // Each one, with the unit as the driver saw it: what was wrong is the point (#423).
        loggedStuck_ = status.stuckRestarts;
        logWarn("sid out: the unit took nothing for %lld ms while the tune played, so it was "
                "aborted and started again (%llu so far); the unit: %s",
                static_cast<long long>(schedulerStuckNs / 1'000'000),
                static_cast<unsigned long long>(status.stuckRestarts),
                scheduler_->stuckState().empty() ? "no details" : scheduler_->stuckState().c_str());
    }
    const Trouble current = trouble();
    if (!(current == loggedTrouble_) && nowNs - troubleLogNs_ >= troubleLogIntervalNs) {
        const auto delta = [](std::uint64_t now, std::uint64_t before) {
            return static_cast<unsigned long long>(now - before);
        };
        logWarn("sid out: since the last such line: late writes +%llu (%llu), underruns +%llu "
                "(%llu), backlog overflows +%llu, timeouts +%llu, stream records lost +%llu; "
                "since the last playing line, worst wake %.1f ms late, clock %.1f ms old",
                delta(current.lateWrites, loggedTrouble_.lateWrites),
                static_cast<unsigned long long>(current.lateWrites),
                delta(current.underruns, loggedTrouble_.underruns),
                static_cast<unsigned long long>(current.underruns),
                delta(current.backlogOverflows, loggedTrouble_.backlogOverflows),
                delta(current.timeouts, loggedTrouble_.timeouts),
                delta(current.lostRecords, loggedTrouble_.lostRecords),
                static_cast<double>(worstWakeLateNs_) / 1e6,
                static_cast<double>(worstClockAgeNs_) / 1e6);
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
                "%llu, lost %llu; worst wake %.1f ms late, clock %.1f ms old",
                rate, static_cast<double>(status.queuedCycles) * 1000.0 / scheduler_->config().deviceHz,
                static_cast<long long>(status.driftCycles), static_cast<long long>(status.trimCycles),
                static_cast<unsigned long long>(status.writesSent),
                static_cast<unsigned long long>(status.lateWrites),
                static_cast<unsigned long long>(status.underruns),
                static_cast<unsigned long long>(status.busy),
                static_cast<unsigned long long>(status.timeouts),
                static_cast<unsigned long long>(status.aborts),
                static_cast<unsigned long long>(status.droppedRecords),
                static_cast<unsigned long long>(stream_->lostRecords()),
                static_cast<double>(worstWakeLateNs_) / 1e6,
                static_cast<double>(worstClockAgeNs_) / 1e6);
        worstWakeLateNs_ = 0;
        worstClockAgeNs_ = 0;
    }
}

} // namespace flipsid::sidout
