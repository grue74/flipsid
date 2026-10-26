// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// USB SID hardware as an output (DESIGN §7.3, #262, #309): the lifecycle of the SID-out
// service, and what the Output tab's HardSID rows show and ask for. Nothing of it exists
// until a HardSID entry is ticked or tested: no USB host, no service thread, no stream.
// While the list has an entry the player's sessions get the write tee (#310), and the
// player gets the stream when an entry is first ticked; from then on the service stays
// until quit, so ticking and unticking mid-tune costs no restart.

#include "app.h"
#include "sid_out_config.h"

#include <flipsid/hardsid/provider.h>
#include <flipsid/log/log.h>

#include <algorithm>
#include <chrono>
#include <random>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

unsigned randomId()
{
    static std::random_device random;
    return static_cast<unsigned>(random());
}

} // namespace

bool App::ensureSidOut()
{
    if (sidOut_) {
        return true;
    }
    if (!player_) {
        return false;
    }
    logInfo("sid out: starting the service");
    // The service's thread says when its state or a test's result changed.
    sidOut_ = std::make_unique<sidout::SidOutService>(hardsid::makeHardSidProvider(),
                                                      [this] { wake(); });
    sidOut_->start();
    // The unit has its own power supply: without this a note sounds through the sleep.
    // On the UI thread, from inside the event pump (macOS; elsewhere nothing is told).
    systemPower_ = std::make_unique<platform::SystemPower>(platform::SystemPower::Handlers{
        [this] { sidOutSystemSleep(); }, [this] { sidOutSystemWake(); }});
    if (systemPower_->watching()) {
        logInfo("sid out: watching for the computer's sleep and wake");
    }
    return true;
}

void App::sidOutSystemSleep()
{
    if (!sidOut_) {
        return;
    }
    const auto start = Clock::now();
    const bool closed = sidOut_->suspend();
    logInfo("sid out: before the sleep: the unit %s (%lld ms)",
            closed ? "is silent and closed" : "WASN'T confirmed closed",
            static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       Clock::now() - start).count()));
    sidOutAwake_.set(false, nullptr);
}

void App::sidOutSystemWake()
{
    if (sidOut_) {
        sidOut_->resume();
    }
}

void App::applySidOutDevices()
{
    // With an entry in the list its tick may come mid-tune: sessions get the write tee
    // ahead of it, so that tick joins the tune at once (a session without the tee is
    // recreated and run forward to where it was heard, in silence: 4.9 s at 0:15 in a
    // debug build, run 20 of the bring-up log).
    if (player_) {
        player_->prepareSidStream(!settings_.usbSidDevices.empty());
    }
    SidOutChoice choice = chooseSidOut(settings_.usbSidDevices);
    const bool changed = sidOutDriven_ != choice.config.id;
    sidOutDriven_ = choice.config.active ? choice.config.id : std::string();
    sidOutDriver_ = choice.config.active ? choice.config.name : std::string();
    if (!sidOut_ && (!choice.config.active || !ensureSidOut())) {
        return;
    }
    if (choice.config.active && !sidOutAttached_) {
        logInfo("sid out: the player writes the stream from now on, for %s",
                choice.config.name.c_str());
        // What plays joins where it is heard; a session from before the list had an
        // entry has no write tee and is recreated there first.
        player_->attachSidStream(&sidOut_->stream());
        sidOutAttached_ = true;
    }
    if (changed) {
        for (const std::string& name : choice.notDriven) {
            logWarn("sid out: %s is ticked too, but one unit plays at a time: %s does",
                    name.c_str(), choice.config.name.c_str());
        }
    }
    sidOutActive_ = choice.config.active;
    sidOut_->setConfig(choice.config);
}

void App::applySidOutCommands(const ui::Commands& c)
{
    if (c.usbSidDevices) {
        changeUsbSidDevices(*c.usbSidDevices);
    }
    if (c.usbSidPlayOn) {
        // The row's buttons and the status bar's menu: like the editor's Save of that one
        // value. The service moves a playing tune to the socket at once.
        std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
        const auto device = std::ranges::find(devices, c.usbSidPlayOn->id, &UsbSidDeviceSettings::id);
        if (device != devices.end() && c.usbSidPlayOn->playOn <= usbSidSockets &&
            device->playOn != c.usbSidPlayOn->playOn) {
            device->playOn = c.usbSidPlayOn->playOn;
            changeUsbSidDevices(std::move(devices));
        }
    }
    if (c.checkUsbSid) {
        testSidOut(*c.checkUsbSid, sidout::SidOutTestKind::Status, 0);
    }
    if (c.testUsbSidSocket) {
        testSidOut(c.testUsbSidSocket->id, sidout::SidOutTestKind::Tone, c.testUsbSidSocket->socket);
    }
    // A cancel first: the same frame's Measure is a new run.
    if (c.cancelUsbSidCalibration && sidOut_) {
        sidOut_->cancelTest();
    }
    if (c.calibrateUsbSid) {
        testSidOut(*c.calibrateUsbSid, sidout::SidOutTestKind::Calibrate, 0, sidOutCalibrateSeconds_);
        sidOutCalibrateSeconds_ = 0.0;
    }
}

void App::changeUsbSidDevices(std::vector<UsbSidDeviceSettings> devices)
{
    const std::vector<UsbSidDeviceSettings>& old = settings_.usbSidDevices;
    // An id is unique across both lists (settings.h).
    std::vector<std::string> taken;
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        taken.push_back(device.id);
    }
    finishUsbSidDevices(devices, taken, randomId);
    for (const UsbSidDeviceSettings& device : devices) {
        const auto before = std::ranges::find(old, device.id, &UsbSidDeviceSettings::id);
        const std::string name = usbSidDisplayName(device);
        if (before == old.end()) {
            logInfo("sid out: added %s (%s)", name.c_str(), usbSidSocketsText(device).c_str());
        } else if (before->active != device.active) {
            logInfo("sid out: %s %s", name.c_str(),
                    device.active ? "is an output now" : "is no longer an output");
        } else if (before->sockets != device.sockets || before->sids != device.sids) {
            logInfo("sid out: %s: %s", name.c_str(), usbSidSocketsText(device).c_str());
        }
        if (before != old.end() && before->playOn != device.playOn) {
            logInfo("sid out: %s: play on %s", name.c_str(),
                    device.playOn == 0 ? "the automatic choice"
                                       : ("socket " + std::to_string(device.playOn)).c_str());
        }
        if (before != old.end() && before->defaults != device.defaults) {
            logInfo("sid out: %s: %s", name.c_str(), usbSidDefaultsText(device).c_str());
        }
        if (before != old.end()
            && (before->pitch != device.pitch || before->clockPpm != device.clockPpm)) {
            logInfo("sid out: %s: pitch %s, clock offset %+d ppm", name.c_str(),
                    device.pitch == UsbSidPitch::Raw ? "raw registers" : "corrected",
                    static_cast<int>(device.clockPpm));
        }
    }
    for (const UsbSidDeviceSettings& device : old) {
        if (std::ranges::find(devices, device.id, &UsbSidDeviceSettings::id) == devices.end()) {
            logInfo("sid out: removed %s", usbSidDisplayName(device).c_str());
        }
    }
    settings_.usbSidDevices = std::move(devices);
    settingsChanged();
    applySidOutDevices();
    scheduler_.requestFrame();
}

void App::testSidOut(const std::string& id, sidout::SidOutTestKind kind, std::uint8_t socket,
                     double seconds)
{
    const auto device = std::ranges::find(settings_.usbSidDevices, id, &UsbSidDeviceSettings::id);
    if (device == settings_.usbSidDevices.end() || !ensureSidOut()) {
        return;
    }
    sidout::SidOutTest test;
    test.kind = kind;
    test.id = device->id;
    test.name = usbSidDisplayName(*device);
    test.port = device->port;
    test.model = std::string(usbSidKindKey(device->kind));
    test.socket = socket;
    test.seconds = seconds;
    sidOut_->requestTest(test);
}

void App::updateSidOut(const PlayerSnapshot& snapshot)
{
    if (!sidOut_) {
        return;
    }
    // A copy a loop: the row's texts and the Debug window's values are made from it.
    sidout::SidOutStatus status = sidOut_->status();
    const auto now = Clock::now();
    // A result is new by its test's number too: the same one twice is two results.
    const bool finished = status.test.state == sidout::SidOutTestState::Passed
                          || status.test.state == sidout::SidOutTestState::Failed;
    if (finished && (status.test.serial != sidOutStatus_.test.serial
                     || status.test.state != sidOutStatus_.test.state)) {
        sidOutTestAt_ = now;
    }
    // The row says the result for a while (usbSidTestNoteTime); the frame that takes it
    // away is asked for here, as a timed notice's is.
    if (sidOutTestAt_) {
        const auto until = *sidOutTestAt_ + usbSidTestNoteTime;
        if (now >= until) {
            sidOutTestAt_.reset();
            scheduler_.requestFrame();
        } else {
            scheduler_.requestFrameAt(until);
        }
    }
    const bool changed = status.state != sidOutStatus_.state || status.id != sidOutStatus_.id
                         || status.message != sidOutStatus_.message
                         || status.unit != sidOutStatus_.unit
                         || !(status.test == sidOutStatus_.test)
                         || status.scheduler.epoch != sidOutStatus_.scheduler.epoch
                         || !(status.scheduler.plan == sidOutStatus_.scheduler.plan);
    sidOutStatus_ = std::move(status);
    if (changed) {
        scheduler_.requestFrame();
        noteSidOutPlan();
    }
    const sidout::SchedulerStatus& scheduler = sidOutStatus_.scheduler;
    const bool open = sidOutStatus_.state == sidout::ServiceState::Ready
                      || sidOutStatus_.state == sidout::ServiceState::Playing;
    if (open && scheduler.epoch != 0 && scheduler.plan.tooMany && scheduler.epoch != sidOutSkippedEpoch_
        && snapshot.tune && snapshot.state == PlayState::Playing) {
        sidOutSkippedEpoch_ = scheduler.epoch;
        skipForSidOut(snapshot);
    } else if (scheduler.plan.plays()) {
        sidOutSkips_ = 0;
    }

    // The Debug window's other values (the queue, the counters, the measured clock) change
    // with no change of state, and with a tune paused or stopped no frame would show them.
    // Only an open window pays for the look; the frame comes usbSidDebugRefreshTime later,
    // and the look after it decides whether another does.
    const std::string& debugged = mainWindow_.usbSidDebugDevice();
    bool stale = false;
    if (!debugged.empty() && scheduler_.visible()) {
        const auto device =
            std::ranges::find(settings_.usbSidDevices, debugged, &UsbSidDeviceSettings::id);
        stale = device != settings_.usbSidDevices.end()
                && describeUsbSidDebug(*device, sidOutRole(*device), sidOutDriver_,
                                       &sidOutStatus_) != sidOutDebug_;
    }
    if (const auto at = sidOutDebugRefresh_.update(stale, now)) {
        scheduler_.requestFrameAt(*at);
    }

    // A lost unit: the notice, and a pause when nothing else is audible; then the resume.
    // The tune plays on where something else is heard; with nothing, it would run on in
    // silence and the user would come back to the wrong place in it.
    const bool localAudible = settings_.localOutput && outputOpen_ && !outputSilent_;
    SidOutLossPolicy::Action action =
        sidOutLoss_.update(sidOutStatus_, sidOutActive_, snapshot.state == PlayState::Playing,
                           snapshot.state == PlayState::Paused, localAudible, ultimateActive());
    if (action.pause) {
        logInfo("sid out: the unit is gone and nothing else is audible: pausing");
        player_->pause();
    }
    if (action.resume) {
        logInfo("sid out: the unit is back: playing on");
        wakeDevice();
        player_->play();
    }
    if (!action.notice.empty()) {
        showTimedNotice(std::move(action.notice));
    }

    // While a tune plays on the unit nothing else may keep the app out of App Nap: with
    // the null device there is no audio stream, and a hidden window is the common case.
    const bool awake = sidOutStatus_.state == sidout::ServiceState::Playing || debugSidOutAwake_;
    if (sidOutAwake_.set(awake, "Playing on SID hardware")) {
        logInfo("sid out: %s", awake ? "holding off App Nap and idle sleep while the unit plays"
                                     : "App Nap and idle sleep are the system's again");
    }
}

void App::skipForSidOut(const PlayerSnapshot& s)
{
    ++sidOutSkips_;
    const auto device = std::ranges::find(settings_.usbSidDevices, sidOutStatus_.id, &UsbSidDeviceSettings::id);
    const std::string on = device != settings_.usbSidDevices.end() ? usbSidDisplayName(*device)
                                                                   : std::string("the HardSID");
    const unsigned sids = sidOutStatus_.scheduler.format.chips;
    const std::string text = "Skipped " + skippedTuneText(s) + ": " + on + " plays one SID at a time, and it has "
                             + std::to_string(sids);
    logInfo("sid out: %s", text.c_str());
    std::string shown = text;
    std::optional<std::size_t> to = skipTarget(s, sidOutSkips_, on);
    if (to) {
        notice_.clear();
        playEntry(playingPlaylist_, *to, false);
    } else {
        player_->stop();
        sidOutSkips_ = 0;
    }
    if (!notice_.empty()) {
        shown += ". " + notice_;
        notice_.clear();
    }
    showTimedNotice(shown, timedNoticeTime, true);
}

void App::noteSidOutPlan()
{
    // The row has the warning for as long as the tune plays; the status bar says it when
    // it begins to apply. Not again for every seek and every next tune of the same kind:
    // each is a new epoch with the same plan.
    const sidout::SchedulerStatus& scheduler = sidOutStatus_.scheduler;
    const bool open = sidOutStatus_.state == sidout::ServiceState::Ready
                      || sidOutStatus_.state == sidout::ServiceState::Playing;
    // Between a seek's Stop and its Begin there is no tune: that isn't a new plan.
    if (!open || scheduler.epoch == 0 || scheduler.state == sidout::SchedulerState::Idle
        || scheduler.state == sidout::SchedulerState::NoDevice) {
        return;
    }
    std::string warning = sidOutPlanWarning(scheduler);
    if (warning != sidOutPlanNoticed_ && !warning.empty()) {
        showTimedNotice(warning);
    }
    sidOutPlanNoticed_ = std::move(warning);
}

UsbSidRole App::sidOutRole(const UsbSidDeviceSettings& device) const
{
    return !sidOutDriven_.empty() && device.id == sidOutDriven_ ? UsbSidRole::Driven
           : device.active                                      ? UsbSidRole::Waiting
                                                                : UsbSidRole::Off;
}

void App::fillSidOutView(ui::OutputView& view) const
{
    const std::vector<UsbSidDeviceSettings>& devices = settings_.usbSidDevices;
    sidOutRows_.clear();
    sidOutRows_.reserve(devices.size());
    // No time: the result is older than the row says it for.
    const std::chrono::nanoseconds sinceTest =
        sidOutTestAt_ ? std::chrono::nanoseconds(Clock::now() - *sidOutTestAt_)
                      : std::chrono::nanoseconds::max();
    // Only the entry whose Debug window is open pays for its values.
    const std::string& debugged = mainWindow_.usbSidDebugDevice();
    sidOutDebug_.clear();
    sidOutDebugViews_.clear();
    for (const UsbSidDeviceSettings& device : devices) {
        const UsbSidRole role = sidOutRole(device);
        const sidout::SidOutStatus* status = sidOut_ ? &sidOutStatus_ : nullptr;
        sidOutRows_.push_back(describeUsbSidRow(device, role, sidOutDriver_, status, sinceTest));
        if (!debugged.empty() && device.id == debugged) {
            sidOutDebug_ = describeUsbSidDebug(device, role, sidOutDriver_, status);
            for (const UsbSidDebugValue& value : sidOutDebug_) {
                sidOutDebugViews_.push_back({value.name, value.value});
            }
        }
    }
    sidOutItems_.clear();
    sidOutChoices_.clear();
    sidOutChoiceViews_.clear();
    for (const UsbSidDeviceSettings& device : devices) {
        const UsbSidRole role = sidOutRole(device);
        sidOutItems_.push_back(
            describeUsbSidStatus(device, role, sidOutDriver_, sidOut_ ? &sidOutStatus_ : nullptr));
        sidOutChoices_.push_back(usbSidPlayOnChoices(device));
        auto& views = sidOutChoiceViews_.emplace_back();
        for (const UsbSidPlayOnChoice& choice : sidOutChoices_.back()) {
            views.push_back({choice.playOn, choice.label, choice.button, choice.tooltip,
                             choice.current});
        }
    }
    // The views point into the rows, which stay put from here on.
    sidOutViews_.clear();
    sidOutViews_.reserve(devices.size());
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const UsbSidRowText& row = sidOutRows_[i];
        ui::OutputView::UsbSidDevice item;
        item.settings = &devices[i];
        item.state = row.state;
        item.problem = row.problem;
        item.facts = row.facts;
        item.message = row.message;
        item.warnings = row.warnings;
        item.plan = row.plan;
        item.test = row.test;
        item.testNote = row.testNote;
        item.testFailed = row.testFailed;
        item.testRunning = row.testRunning;
        item.playing = row.playing;
        item.calibration = row.calibration.text;
        item.calibrationFailed = row.calibration.failed;
        item.calibrating = row.calibration.running;
        item.calibrationProgress = row.calibration.progress;
        item.calibrationOffer = row.calibration.offer;
        item.statusText = sidOutItems_[i].text;
        item.statusPlays = sidOutItems_[i].plays;
        item.statusTooltip = sidOutItems_[i].tooltip;
        item.statusWarning = sidOutItems_[i].warning;
        item.statusProblem = sidOutItems_[i].problem;
        item.playOnChoices = sidOutChoiceViews_[i];
        if (devices[i].id == debugged) {
            item.debug = sidOutDebugViews_;
        }
        sidOutViews_.push_back(item);
    }
    view.usbSidDevices = sidOutViews_;
}

void App::stopSidOut()
{
    if (!sidOut_) {
        return;
    }
    logInfo("sid out: quitting (silence and close, at most about %lld ms)",
            static_cast<long long>(sidout::sidOutShutdownBudget.count()));
    // The service itself stays until the player is gone: the render thread still has its
    // stream (releaseSidOut()).
    sidOut_->shutdown();
    sidOutActive_ = false;
    sidOutAwake_.set(false, nullptr);
    systemPower_.reset();
}

void App::releaseSidOut()
{
    sidOut_.reset();
}

bool App::sidOutActive() const
{
    return sidOut_ && sidOutActive_;
}

} // namespace flipsid
