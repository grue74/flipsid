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
#include <cstdio>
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
    // A ticked unit that isn't plugged in plays nothing: no tune is sent there (#315,
    // part 2). Until the service has listed the units, every one counts.
    std::vector<UsbSidDeviceSettings> usable = settings_.usbSidDevices;
    if (sidOutStatus_.unitLists != 0) {
        std::map<std::string, std::size_t> unnamed; // units of a model no entry names
        // A unit the system has but can't open (Windows: no WinUSB, or no bandwidth) has no
        // location: any entry of its model may be for it, and is kept, so that its row says
        // what the unit needs.
        for (const sidout::UnitInfo& unit : sidOutStatus_.units) {
            if (sidout::unopenable(unit.presence)
                || std::ranges::none_of(usable, [&](const UsbSidDeviceSettings& d) { return d.port == unit.location; })) {
                ++unnamed[unit.model];
            }
        }
        for (UsbSidDeviceSettings& device : usable) {
            const std::string kind(usbSidKindKey(device.kind));
            const bool there =
                device.port.empty()
                    ? unnamed[kind]-- > 0
                    : std::ranges::any_of(sidOutStatus_.units, [&](const sidout::UnitInfo& u) {
                          return u.location == device.port || (sidout::unopenable(u.presence) && u.model == kind);
                      });
            // The one driven now stays: the service says itself when it isn't there.
            if (!there && device.id != sidOutDriven_) {
                device.active = false;
            }
        }
    }
    SidOutChoice choice = chooseSidOut(usable, sidOutWanted_);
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
            logInfo("sid out: %s is ticked too: it plays the tunes on its SIDs, %s the others",
                    name.c_str(), choice.config.name.c_str());
        }
    }
    sidOutActive_ = choice.config.active;
    if (choice.config.active) {
        const auto driven = std::ranges::find(settings_.usbSidDevices, choice.config.id, &UsbSidDeviceSettings::id);
        const bool fromPlaylist = playingList_ == ui::PlayList::Playlist;
        const std::shared_ptr<const Playlist> playlist = fromPlaylist ? playlistOf(playingPlaylist_) : nullptr;
        // The other ticked units, for the tunes whose SIDs are there (#315, part 2).
        std::vector<UsbSidDeviceSettings> others;
        for (const UsbSidDeviceSettings& device : usable) {
            if (device.active && device.id != driven->id) {
                others.push_back(device);
            }
        }
        choice.config.scheduler.choices =
            sidOutTuneChoices(*driven, others, tuneOverrides_.get(), playlist.get(),
                              fromPlaylist ? playingEntry_ : std::nullopt);
        sidOutChoicesKey_ = sidOutChoicesKey();
    }
    sidOut_->setConfig(choice.config);
}

void App::saveSidChoice(ui::Commands::SidChoiceScope scope)
{
    // The SIDs the playing tune is on now, switched: kept for it, and the switch let go of,
    // so what plays stays the same (#315).
    const PlayerSnapshot snapshot = player_ ? player_->snapshot() : PlayerSnapshot{};
    const auto device = std::ranges::find(settings_.usbSidDevices, sidOutDriven_, &UsbSidDeviceSettings::id);
    const sidout::SchedulerStatus& scheduler = sidOutStatus_.scheduler;
    const auto md5 = snapshot.tune ? library::Md5::fromHex(snapshot.tune->md5) : std::nullopt;
    if (device == settings_.usbSidDevices.end() || !md5 || !scheduler.plan.plays()) {
        return;
    }
    std::vector<std::string> sids;
    for (unsigned chip = 0; chip < scheduler.format.chips && chip < sidout::maxChips; ++chip) {
        const std::uint8_t socket = scheduler.plan.sockets[chip];
        sids.push_back(socket < usbSidSockets ? device->sids[socket].id : std::string());
    }
    while (!sids.empty() && sids.back().empty()) {
        sids.pop_back();
    }
    if (sids.empty() || sids.front().empty()) {
        return;
    }
    ui::Commands save;
    using Scope = ui::Commands::SidChoiceScope;
    if (scope == Scope::Entry && playingList_ == ui::PlayList::Playlist && playingEntry_) {
        save.setEntrySound = ui::Commands::EntrySound{playingPlaylist_, {*playingEntry_}, std::nullopt,
                                                      std::nullopt, sids};
        applyPlaylistCommands(save);
    } else if (scope != Scope::Entry) {
        save.tunes.sids.push_back(ui::TuneSids{*md5, {}, scope == Scope::Subtune ? snapshot.subtune : 0, sids});
        applyProfileCommands(save);
    } else {
        return;
    }
    std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
    const auto driven = std::ranges::find(devices, sidOutDriven_, &UsbSidDeviceSettings::id);
    driven->playOn = 0;
    changeUsbSidDevices(std::move(devices));
    showTimedNotice(scope == Scope::Entry   ? "Saved: this playlist entry plays on that SID."
                    : scope == Scope::Tune ? "Saved: the tune plays on that SID everywhere."
                                           : "Saved: this subtune plays on that SID everywhere.",
                    shortNoticeTime);
}

App::SidOutChoicesKey App::sidOutChoicesKey()
{
    const bool fromPlaylist = playingList_ == ui::PlayList::Playlist;
    return {tuneOverrides_.get(), fromPlaylist ? playlistOf(playingPlaylist_).get() : nullptr,
            fromPlaylist ? playingEntry_ : std::nullopt};
}

void App::refreshSidOutChoices()
{
    // What the tunes' choices come from: the library's, the playing playlist and its
    // playing entry. Before a load, so the tune starts on its SID (#315).
    if (sidOutActive_ && sidOutChoicesKey() != sidOutChoicesKey_) {
        applySidOutDevices();
    }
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
            (device->playOn != c.usbSidPlayOn->playOn || device->id != sidOutDriven_)) {
            device->playOn = c.usbSidPlayOn->playOn;
            // One switch at a time, on the unit it names, which plays from now on (#315).
            for (UsbSidDeviceSettings& other : devices) {
                if (other.id != device->id) {
                    other.playOn = 0;
                }
            }
            if (device->playOn != 0) {
                sidOutWanted_ = device->id;
            }
            changeUsbSidDevices(std::move(devices));
        }
    }
    if (c.saveSidChoice) {
        saveSidChoice(*c.saveSidChoice);
    }
    if (c.listUsbSidUnits && ensureSidOut()) {
        // Add device: the units plugged in, for the ones without an entry (#315, part 2).
        sidOutListAsked_ = sidOutStatus_.unitLists + 1;
        sidOut_->requestUnitList();
    }
    if (c.usbSidDefaults && *c.usbSidDefaults != settings_.usbSidDefaults) {
        // The collection's defaults per kind of tune (#315), from SID Chips.
        settings_.usbSidDefaults = *c.usbSidDefaults;
        syncUsbSidDefaults(settings_.usbSidDevices, settings_.usbSidDefaults);
        if (const auto first = settings_.usbSidDevices.begin(); first != settings_.usbSidDevices.end()) {
            logInfo("sid out: %s", usbSidDefaultsText(*first).c_str());
        }
        settingsChanged();
        applySidOutDevices();
        scheduler_.requestFrame();
    }
    if (c.usbSidCollection) {
        // The SID chips window (#315): a new spare gets its id, a removed SID is gone.
        std::vector<UsbSidSpare> spares = c.usbSidCollection->spares;
        std::vector<std::string> taken;
        for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
            taken.push_back(device.id);
        }
        for (const UsbSidDeviceSettings& device : c.usbSidCollection->devices) {
            taken.push_back(device.id);
            for (const UsbSidInstalled& sid : device.sids) {
                taken.push_back(sid.id);
            }
        }
        for (UsbSidSpare& spare : spares) {
            while (spare.sid.id.empty()) {
                char candidate[9];
                std::snprintf(candidate, sizeof(candidate), "%08x", randomId());
                if (std::ranges::find(taken, candidate) == taken.end()
                    && std::ranges::none_of(spares, [&](const UsbSidSpare& s) { return s.sid.id == candidate; })) {
                    spare.sid.id = candidate;
                    logInfo("sid out: a new SID, %s, not fitted", spare.sid.name.empty() ? "unnamed" : spare.sid.name.c_str());
                }
            }
        }
        settings_.usbSidSpares = std::move(spares);
        changeUsbSidDevices(c.usbSidCollection->devices);
        // What was taken out to be removed, not to be kept as a spare.
        const std::size_t before = settings_.usbSidSpares.size();
        std::erase_if(settings_.usbSidSpares, [&](const UsbSidSpare& spare) {
            return std::ranges::find(c.usbSidCollection->removed, spare.sid.id) != c.usbSidCollection->removed.end();
        });
        for (const std::string& id : c.usbSidCollection->removed) {
            logInfo("sid out: removed the SID %s", id.c_str());
        }
        // The defaults that chose it go back to automatic (#420): it can't come back.
        if (const std::size_t cleared =
                pruneUsbSidDefaults(settings_.usbSidDefaults, settings_.usbSidDevices, settings_.usbSidSpares)) {
            logInfo("sid out: %zu default%s back to automatic", cleared, cleared == 1 ? "" : "s");
            syncUsbSidDefaults(settings_.usbSidDevices, settings_.usbSidDefaults);
            applySidOutDevices();
            settingsChanged();
        }
        if (settings_.usbSidSpares.size() != before) {
            settingsChanged();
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
    for (const UsbSidSpare& spare : settings_.usbSidSpares) {
        taken.push_back(spare.sid.id);
    }
    // Every named SID once, fitted or spare (#315), before new ones get their ids: a spare
    // just fitted keeps its own.
    std::vector<UsbSidSpare> spares = settings_.usbSidSpares;
    keepUsbSidCollection(old, devices, spares);
    // The collection's defaults (#315): an entry that had them and has others now was
    // changed there (a debug action); a new entry only takes them.
    std::optional<std::size_t> changedDefaults;
    for (std::size_t i = 0; i < devices.size() && !changedDefaults; ++i) {
        const auto was = std::ranges::find(old, devices[i].id, &UsbSidDeviceSettings::id);
        if (!devices[i].id.empty() && was != old.end() && was->defaults != devices[i].defaults) {
            changedDefaults = i;
        }
    }
    finishUsbSidDevices(devices, taken, randomId);
    if (changedDefaults) {
        settings_.usbSidDefaults = devices[*changedDefaults].defaults;
    }
    syncUsbSidDefaults(devices, settings_.usbSidDefaults);
    if (spares != settings_.usbSidSpares) {
        logInfo("sid out: %zu SID%s not fitted", spares.size(), spares.size() == 1 ? "" : "s");
        settings_.usbSidSpares = std::move(spares);
    }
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
    dropouts_.underruns(status.scheduler.underruns, now);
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
                         || status.unitLists != sidOutStatus_.unitLists || status.location != sidOutStatus_.location
                         || !(status.scheduler.plan == sidOutStatus_.scheduler.plan);
    refreshSidOutChoices();
    sidOutStatus_ = std::move(status);
    if (changed) {
        scheduler_.requestFrame();
        noteSidOutPlan();
    }
    // Units came or went: where the tunes go may change.
    if (status.unitLists != sidOutUnitListsSeen_) {
        sidOutUnitListsSeen_ = status.unitLists;
        if (sidOutActive_) {
            applySidOutDevices();
        }
    }
    const sidout::SchedulerStatus& scheduler = sidOutStatus_.scheduler;
    const bool open = sidOutStatus_.state == sidout::ServiceState::Ready
                      || sidOutStatus_.state == sidout::ServiceState::Playing;
    // An entry without a port gets the one its unit was found at, so that it keeps that
    // unit and another entry doesn't take it (#315, part 2).
    if ((sidOutStatus_.state == sidout::ServiceState::Ready || sidOutStatus_.state == sidout::ServiceState::Playing)
        && !sidOutStatus_.location.empty() && sidOutStatus_.id == sidOutDriven_) {
        const auto driven = std::ranges::find(settings_.usbSidDevices, sidOutDriven_, &UsbSidDeviceSettings::id);
        if (driven != settings_.usbSidDevices.end() && driven->port.empty()) {
            std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
            devices[static_cast<std::size_t>(driven - settings_.usbSidDevices.begin())].port = sidOutStatus_.location;
            logInfo("sid out: %s is the unit at USB %s from now on", sidOutDriver_.c_str(),
                    sidOutStatus_.location.c_str());
            changeUsbSidDevices(std::move(devices));
        }
    }
    // The driven unit isn't there, or another program has it: the next ticked one, every
    // few seconds while that lasts, so that a unit that is there plays.
    const bool away = sidOutStatus_.state == sidout::ServiceState::NotConnected
                      || sidOutStatus_.state == sidout::ServiceState::InUse
                      || sidOutStatus_.state == sidout::ServiceState::Failed;
    if (!away) {
        sidOutAwaySince_.reset();
    } else if (!sidOutAwaySince_) {
        sidOutAwaySince_ = now;
    } else if (now - *sidOutAwaySince_ >= std::chrono::seconds(3)) {
        std::vector<std::string> ticked;
        for (const UsbSidDeviceSettings& device : settings_.usbSidDevices) {
            if (device.active) {
                ticked.push_back(device.id);
            }
        }
        if (ticked.size() > 1) {
            const auto at = std::ranges::find(ticked, sidOutDriven_);
            const std::string next = at == ticked.end() || at + 1 == ticked.end() ? ticked.front() : *(at + 1);
            logInfo("sid out: %s isn't available: trying the next ticked unit", sidOutDriver_.c_str());
            sidOutWanted_ = next;
            applySidOutDevices();
        }
        sidOutAwaySince_ = now;
    }
    if (away) {
        scheduler_.requestFrameAt(now + std::chrono::seconds(1));
    }
    // A tune on another unit's SIDs (#315, part 2): that unit is driven from now on, and
    // the tune starts there once it is open.
    if (open && scheduler.epoch != 0 && !scheduler.plan.elsewhere.empty()
        && scheduler.plan.elsewhere != sidOutWanted_ && scheduler.plan.elsewhere != sidOutDriven_) {
        const auto to = std::ranges::find(settings_.usbSidDevices, scheduler.plan.elsewhere, &UsbSidDeviceSettings::id);
        if (to != settings_.usbSidDevices.end() && to->active) {
            logInfo("sid out: the tune plays on %s", usbSidDisplayName(*to).c_str());
            sidOutWanted_ = to->id;
            applySidOutDevices();
        }
    }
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
        item.setupHelp = row.setupHelp;
        item.bandwidthHelp = row.bandwidthHelp;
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
    view.usbSidSpares = settings_.usbSidSpares;
    // The units plugged in that no entry names.
    pluggedUnits_.clear();
    // An entry without a port yet takes the first unit of its model that no other entry
    // names: that one isn't offered either.
    std::map<std::string, std::size_t> portless;
    for (const UsbSidDeviceSettings& d : devices) {
        portless[std::string(usbSidKindKey(d.kind))] += d.port.empty() ? 1 : 0;
    }
    for (const sidout::UnitInfo& unit : sidOutStatus_.units) {
        // (A unit that can't be opened has no location, which only a portless entry would
        // match.)
        const bool named = !sidout::unopenable(unit.presence)
                           && std::ranges::any_of(devices, [&](const UsbSidDeviceSettings& d) { return d.port == unit.location; });
        if (named) {
            continue;
        }
        if (std::size_t& left = portless[unit.model]; left != 0) {
            --left;
            continue;
        }
        ui::OutputView::PluggedUnit plugged;
        plugged.description = unit.description;
        plugged.location = unit.location;
        plugged.kind = unit.model == "hardsiduplay" ? UsbSidKind::HardSidUPlay
                       : unit.model == "hardsiduno" ? UsbSidKind::HardSidUno
                                                    : UsbSidKind::HardSid4U;
        pluggedUnits_.push_back(std::move(plugged));
    }
    view.pluggedUnits = pluggedUnits_;
    view.listingUnits = sidOutListAsked_ != 0 && sidOutStatus_.unitLists < sidOutListAsked_;
    view.usbSidDefaults = &settings_.usbSidDefaults;
    // The SID chips window's songs (#315): only while it is open.
    if (!mainWindow_.sidChipsOpen()) {
        return;
    }
    sidUses_.clear();
    const std::shared_ptr<const library::LibraryIndex> index = library_ ? library_->index() : nullptr;
    const auto tuneOf = [&](const library::Md5& md5) -> std::optional<std::uint32_t> {
        if (index) {
            for (const std::uint32_t t : index->findMd5(md5)) {
                return t;
            }
        }
        return std::nullopt;
    };
    const auto titleOf = [&](const library::Md5& md5, const std::string& fallback) {
        const auto t = tuneOf(md5);
        const std::string title = t ? std::string(index->tune(*t).title) : fallback;
        return title.empty() ? md5.hex() : title;
    };
    for (const auto& [md5, override] : tuneOverrides_->tunes()) {
        const auto add = [&](const std::vector<std::string>& sids, std::uint32_t subtune) {
            for (const std::string& id : sids) {
                if (!id.empty()) {
                    sidUses_[id].push_back({titleOf(md5, override.hvscPath)
                                                + (subtune != 0 ? " #" + std::to_string(subtune) : std::string()),
                                            tuneOf(md5), {}, 0});
                }
            }
        };
        add(override.sids, 0);
        for (const auto& [subtune, sids] : override.subtuneSids) {
            add(sids, subtune);
        }
    }
    for (const PlaylistSlot& slot : playlists_) {
        for (std::size_t row = 0; row < slot.playlist->entries.size(); ++row) {
            const PlaylistEntry& entry = slot.playlist->entries[row];
            for (const std::string& id : entry.sids) {
                if (!id.empty()) {
                    sidUses_[id].push_back({titleOf(entry.md5, entry.title)
                                                + (entry.subtune != 0 ? " #" + std::to_string(entry.subtune) : std::string())
                                                + " (" + slot.playlist->name + ")",
                                            std::nullopt, slot.id, row});
                }
            }
        }
    }
    view.sidUses = &sidUses_;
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
