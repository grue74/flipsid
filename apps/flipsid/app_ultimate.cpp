// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Ultimate devices as outputs (DESIGN §7.1, #267, #151). The UltimateService has a worker
// per device; this side feeds it the settings and follows the player. Whatever starts a
// tune or subtune (a click, a key, the playlist moving on, the player's own move to the
// next subtune) shows up in the snapshot as a new tune or target subtune, so that's the one
// place the devices are told. The emulation waits (paused) until every active device has
// taken the tune, plus its start delay, so both start together; the devices can't pause or
// seek, so neither can the UI while one is active.

#include "app.h"

#include <flipsid/log/log.h>

#include <algorithm>
#include <cstdio>
#include <random>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// How long the emulation waits for slow or silent devices before it plays anyway, at
// least: longer timeouts make it longer.
constexpr auto ultimateHoldLimit = std::chrono::seconds(15);
// A wait this long shows in the status bar, so a tune that doesn't start at once says why.
constexpr auto ultimateConnectingAfter = std::chrono::milliseconds(200);
// How often the wait's seconds in it count up.
constexpr auto ultimateConnectingTick = std::chrono::milliseconds(100);
// How often a frame looks whether the player has taken the command that starts something.
constexpr auto ultimateBusyPoll = std::chrono::milliseconds(20);
// Past this, a tune sent to the devices starts again in the emulation too: the devices
// can only start a subtune from its beginning.
constexpr std::uint64_t ultimateRestartAfterMs = 1000;
// What quitting may take for the devices (resets, timing put back).
constexpr auto ultimateQuitBudget = std::chrono::milliseconds(2000);

// An id no entry of either device list has (settings.h: unique across both).
std::string newDeviceId(const std::vector<UltimateDeviceSettings>& devices,
                        const std::vector<UsbSidDeviceSettings>& usbSidDevices)
{
    std::random_device random;
    for (;;) {
        char id[9];
        std::snprintf(id, sizeof(id), "%08x", static_cast<unsigned>(random()));
        const bool taken = std::any_of(devices.begin(), devices.end(),
                                       [&](const UltimateDeviceSettings& d) { return d.id == id; })
                           || std::any_of(usbSidDevices.begin(), usbSidDevices.end(),
                                          [&](const UsbSidDeviceSettings& d) { return d.id == id; });
        if (!taken) {
            return id;
        }
    }
}

// "Ask" unanswered (a quit by signal, or a device that wasn't playing when asked): stop.
ultimate::QuitAction actionOf(UltimateQuit choice, std::optional<UltimateQuit> answer)
{
    if (choice == UltimateQuit::Ask && answer) {
        choice = *answer;
    }
    return choice == UltimateQuit::KeepPlaying ? ultimate::QuitAction::KeepPlaying
                                               : ultimate::QuitAction::Reset;
}

ultimate::DeviceConfig configOf(const UltimateDeviceSettings& device,
                                const Settings& settings,
                                std::optional<UltimateQuit> quitAnswer,
                                std::optional<UltimateQuit> disconnectAnswer)
{
    ultimate::DeviceConfig config;
    config.id = device.id;
    config.name = device.name;
    config.host = device.host;
    config.password = device.password;
    config.active = device.active;
    config.startDelayMs = device.startDelayMs;
    config.onQuit = actionOf(device.onQuit, quitAnswer);
    config.onDisconnect = actionOf(device.onDisconnect, disconnectAnswer);
    config.connectTimeoutMs = settings.ultimateConnectTimeoutMs;
    config.requestTimeoutMs = settings.ultimateRequestTimeoutMs;
    return config;
}

const char* nameOf(const UltimateDeviceSettings& device)
{
    return device.name.empty() ? device.host.c_str() : device.name.c_str();
}

} // namespace

void App::startUltimate()
{
    ultimate_ = std::make_unique<ultimate::UltimateService>([this] { wake(); });
    applyUltimateDevices();
    // What each device is: fresh on every start, since the box behind an address can change.
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        if (device.active) {
            ultimate_->check(device.id);
        }
    }
}

void App::stopUltimate()
{
    if (!ultimate_) {
        return;
    }
    if (ultimate_->anyActive()) {
        logInfo("ultimate: quitting (resets and timing put back, at most %lld ms)",
                static_cast<long long>(ultimateQuitBudget.count()));
    }
    ultimate_->shutdown(ultimateQuitBudget);
    ultimate_.reset();
}

void App::applyUltimateDevices()
{
    if (!ultimate_) {
        return;
    }
    std::vector<ultimate::DeviceConfig> configs;
    configs.reserve(settings_.ultimateDevices.size());
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        const auto answer = ultimateDisconnectAnswers_.find(device.id);
        configs.push_back(configOf(device, settings_, ultimateQuitAnswer_,
                                   answer != ultimateDisconnectAnswers_.end()
                                       ? std::optional(answer->second)
                                       : std::nullopt));
    }
    ultimate_->setDevices(std::move(configs));
    if (player_) {
        player_->setLocalOutput(settings_.localOutput);
    }
}

void App::applyUltimateCommands(const ui::Commands& c)
{
    if (c.fadeOut && *c.fadeOut != settings_.fadeOut) {
        settings_.fadeOut = *c.fadeOut;
        logInfo("settings: fade-outs %s", settings_.fadeOut ? "on" : "off");
        applySongEnd();
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.localOutput && *c.localOutput != settings_.localOutput) {
        settings_.localOutput = *c.localOutput;
        logInfo("local audio output: %s", settings_.localOutput ? "on" : "off (muted to the OS)");
        if (player_) {
            player_->setLocalOutput(settings_.localOutput);
        }
        applySongEnd(); // the fades wait only while something fades (#482)
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.ultimateAnswer) {
        answerUltimate(*c.ultimateAnswer, c.ultimateRemember);
    }
    if (c.ultimateDevices) {
        changeUltimateDevices(*c.ultimateDevices);
    }
    if (c.checkUltimate && ultimate_) {
        ultimate_->check(*c.checkUltimate);
    }
}

void App::changeUltimateDevices(std::vector<UltimateDeviceSettings> devices)
{
    // Those set to "Ask" that this lets go of while they may be playing.
    std::string names;
    std::vector<std::string> ids;
    for (const UltimateDeviceSettings& old : settings_.ultimateDevices) {
        if (!old.active) {
            continue;
        }
        const auto now = std::find_if(devices.begin(), devices.end(),
                                      [&](const UltimateDeviceSettings& d) { return d.id == old.id; });
        const bool letGo = now == devices.end() || !now->active || now->host != old.host;
        // The choice in this edit counts, if it's one.
        const UltimateQuit choice = now != devices.end() ? now->onDisconnect : old.onDisconnect;
        const bool playing = std::any_of(ultimateStatus_.begin(), ultimateStatus_.end(),
                                         [&](const ultimate::DeviceStatus& s) {
                                             return s.id == old.id && s.mayBePlaying;
                                         });
        if (letGo && playing && choice == UltimateQuit::Ask) {
            names += ids.empty() ? "" : " and ";
            names += nameOf(old);
            ids.push_back(old.id);
        }
    }
    if (!ids.empty()) {
        ultimatePending_ = std::move(devices);
        ultimateQuestion_ = ui::OutputView::UltimateQuestion{false, names, std::move(ids)};
        scheduler_.requestFrame();
        return;
    }
    applyUltimateChange(std::move(devices));
}

void App::answerUltimate(ui::UltimateAnswer answer, bool remember)
{
    if (!ultimateQuestion_) {
        return;
    }
    const bool quit = ultimateQuestion_->quit;
    const std::vector<std::string> askedIds = std::move(ultimateQuestion_->ids);
    ultimateQuestion_.reset();
    scheduler_.requestFrame();
    const std::optional<UltimateQuit> choice =
        answer == ui::UltimateAnswer::Stop          ? std::optional(UltimateQuit::Reset)
        : answer == ui::UltimateAnswer::KeepPlaying ? std::optional(UltimateQuit::KeepPlaying)
                                                    : std::nullopt;
    if (choice && remember) {
        // The devices asked about don't ask again; the rest keep their choice.
        const auto save = [&](std::vector<UltimateDeviceSettings>& devices) {
            for (UltimateDeviceSettings& device : devices) {
                if (std::find(askedIds.begin(), askedIds.end(), device.id) != askedIds.end()) {
                    (quit ? device.onQuit : device.onDisconnect) = *choice;
                }
            }
        };
        save(settings_.ultimateDevices);
        if (ultimatePending_) {
            save(*ultimatePending_);
        }
        settingsChanged();
        logInfo("ultimate: %s remembered for %zu device(s)", quit ? "on quit" : "on disconnect",
                askedIds.size());
    }
    if (quit) {
        if (choice) {
            logInfo("ultimate: on quit, as answered: %s",
                    *choice == UltimateQuit::Reset ? "stop" : "keep playing");
            ultimateQuitAnswer_ = choice;
            applyUltimateDevices(); // the service quits with it
            running_ = false;
        } else {
            logInfo("quit: cancelled");
        }
        return;
    }
    std::optional<std::vector<UltimateDeviceSettings>> devices = std::move(ultimatePending_);
    ultimatePending_.reset();
    if (!devices) {
        return;
    }
    if (!choice) {
        logInfo("ultimate: the device change was cancelled");
        return; // the panel shows the settings, which didn't change
    }
    logInfo("ultimate: letting go, as answered: %s",
            *choice == UltimateQuit::Reset ? "stop" : "keep playing");
    for (const UltimateDeviceSettings& old : settings_.ultimateDevices) {
        ultimateDisconnectAnswers_[old.id] = *choice;
    }
    // A device removed is let go of as it was, with the answer, before it goes.
    std::vector<UltimateDeviceSettings> interim = *devices;
    bool removed = false;
    for (const UltimateDeviceSettings& old : settings_.ultimateDevices) {
        if (std::none_of(devices->begin(), devices->end(),
                         [&](const UltimateDeviceSettings& d) { return d.id == old.id; })) {
            UltimateDeviceSettings off = old;
            off.active = false;
            interim.push_back(std::move(off));
            removed = true;
        }
    }
    if (removed && ultimate_) {
        const std::vector<UltimateDeviceSettings> kept = std::move(settings_.ultimateDevices);
        settings_.ultimateDevices = std::move(interim);
        applyUltimateDevices();
        settings_.ultimateDevices = kept;
    }
    applyUltimateChange(std::move(*devices));
    ultimateDisconnectAnswers_.clear();
}

void App::requestQuit(bool bySignal)
{
    if (bySignal) {
        running_ = false; // nobody may be there to answer; Ask stops then (configOf())
        return;
    }
    if (ultimateQuestion_ && ultimateQuestion_->quit) {
        return; // already asking (e.g. the window's close, then SDL's quit for it)
    }
    if (ultimate_) {
        std::string names;
        std::vector<std::string> ids;
        for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
            const bool playing = std::any_of(ultimateStatus_.begin(), ultimateStatus_.end(),
                                             [&](const ultimate::DeviceStatus& s) {
                                                 return s.id == device.id && s.mayBePlaying;
                                             });
            if (device.active && playing && device.onQuit == UltimateQuit::Ask) {
                names += ids.empty() ? "" : " and ";
                names += nameOf(device);
                ids.push_back(device.id);
            }
        }
        if (!ids.empty()) {
            if (ultimatePending_) {
                // The quit goes first; the device change it was asking about is dropped.
                logInfo("ultimate: the device change waiting for an answer is dropped by the quit");
                ultimatePending_.reset();
            }
            logInfo("quit: asking what happens to the tune on %s", names.c_str());
            ultimateQuestion_ = ui::OutputView::UltimateQuestion{true, names, std::move(ids)};
            // Asked in the window, so it must be seen. Only a minimized one is restored:
            // that also takes a maximized window back to its normal size.
            if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0) {
                SDL_RestoreWindow(window_);
            }
            SDL_RaiseWindow(window_);
            scheduler_.requestFrame();
            return;
        }
    }
    ultimateQuestion_.reset();
    ultimatePending_.reset();
    running_ = false;
}

void App::applyUltimateChange(std::vector<UltimateDeviceSettings> devices)
{
    std::vector<std::string> toCheck;
    for (UltimateDeviceSettings& device : devices) {
        device.startDelayMs = std::min(device.startDelayMs, maxUltimateStartDelayMs);
        const auto old = std::find_if(settings_.ultimateDevices.begin(),
                                      settings_.ultimateDevices.end(),
                                      [&](const UltimateDeviceSettings& d) {
                                          return !device.id.empty() && d.id == device.id;
                                      });
        if (device.id.empty()) {
            device.id = newDeviceId(devices, settings_.usbSidDevices);
            logInfo("ultimate: added %s (%s)", nameOf(device), device.host.c_str());
            toCheck.push_back(device.id);
        } else if (old != settings_.ultimateDevices.end()) {
            if (old->host != device.host || old->password != device.password) {
                // Another box, or now reachable: what's cached may not be it.
                device.product.clear();
                device.firmware.clear();
                toCheck.push_back(device.id);
            }
            if (old->active != device.active) {
                logInfo("ultimate: %s %s", nameOf(device),
                        device.active ? "is an output now" : "is no longer an output");
                if (device.active) {
                    toCheck.push_back(device.id);
                }
            }
        }
    }
    for (const UltimateDeviceSettings& old : settings_.ultimateDevices) {
        const bool kept = std::any_of(devices.begin(), devices.end(),
                                      [&](const UltimateDeviceSettings& d) { return d.id == old.id; });
        if (!kept) {
            logInfo("ultimate: removed %s", nameOf(old));
        }
    }
    settings_.ultimateDevices = std::move(devices);
    settingsChanged();
    applyUltimateDevices();
    if (ultimate_) {
        for (const std::string& id : toCheck) {
            ultimate_->check(id);
        }
        if (!ultimate_->anyActive()) {
            // Nothing to wait for any more.
            releaseUltimateHold("no device is active");
            ultimateSent_ = {};
            ultimateDevicesPlaying_ = false;
        }
    }
    scheduler_.requestFrame();
}

void App::holdForUltimate()
{
    if (ultimate_ && player_ && ultimate_->anyActive()) {
        // Queued after the command that starts something, so the emulation waits for the
        // devices from its first frame on. What it starts is sent once the player has
        // taken the command (updateUltimate()), even the same subtune again.
        const PlayerSnapshot& s = player_->snapshot();
        ultimateHold_ = UltimateHold{s.errorCount, s.state == PlayState::Playing};
        player_->pause();
        ultimateLoadIssued_ = true;
        ultimateResend_ = true;
        if (!ultimateSkipping_) {
            ultimateSkips_ = 0; // a new start by the user or the playlist
        }
    }
}

void App::releaseUltimateHold(const char* why)
{
    if (!ultimateSent_.holding) {
        return;
    }
    ultimateSent_.holding = false;
    ultimateSkips_ = 0;
    ultimateConnecting_.clear();
    const auto waited =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - ultimateSent_.heldSince);
    logInfo("ultimate: playing after %lld ms (%s)", static_cast<long long>(waited.count()), why);
    if (player_) {
        wakeDevice();
        player_->play();
    }
}

void App::updateUltimate(const PlayerSnapshot& s)
{
    if (!ultimate_) {
        return;
    }
    ultimateWakeAt_.reset(); // each wait below asks again
    ultimateStatus_ = ultimate_->status();
    std::string connecting; // set again below while the wait goes on
    std::swap(connecting, ultimateConnecting_);
    if (!connecting.empty()) {
        scheduler_.requestFrame(); // the status bar loses it or counts on
    }

    // What each device said it is goes to the settings' cache.
    bool cacheChanged = false;
    for (const ultimate::DeviceStatus& status : ultimateStatus_) {
        if (!status.info) {
            continue;
        }
        for (UltimateDeviceSettings& device : settings_.ultimateDevices) {
            if (device.id == status.id && (device.product != status.info->product ||
                                           device.firmware != status.info->firmware)) {
                device.product = status.info->product;
                device.firmware = status.info->firmware;
                cacheChanged = true; // the service logs what it found
            }
        }
    }
    if (cacheChanged) {
        settingsChanged();
    }

    if (!ultimate_->anyActive()) {
        return;
    }
    // A command that starts something is on its way: until the player has taken it, the
    // snapshot still shows what was before.
    if (ultimateLoadIssued_ && s.busy) {
        // Paused, the player says nothing when its flush has been applied: look again soon.
        // Without an output it never is (the flush waits for the device callback).
        if (outputOpen_) {
            ultimateWakeAt(Clock::now() + ultimateBusyPoll);
        }
        return;
    }
    const bool issued = ultimateLoadIssued_;
    ultimateLoadIssued_ = false;
    const auto now = Clock::now();
    if (issued && s.errorCount != ultimateHold_.errorCount && s.tune &&
        s.tune == ultimateSent_.tune) {
        // The load failed and what played keeps playing, on the devices too.
        ultimateResend_ = false;
        if (ultimateHold_.wasPlaying) {
            wakeDevice();
            player_->play();
        }
        return;
    }
    if (s.state == PlayState::Stopped || s.state == PlayState::Empty || !s.tune) {
        // Stopped by the user, at the end of what was to play, or by an error: the devices
        // stop too. (The playlist moving on loads the next tune before this sees it.)
        if (ultimateDevicesPlaying_) {
            logInfo("ultimate: stopping the devices");
            ultimate_->stop();
            ultimateDevicesPlaying_ = false;
        }
        ultimateSent_ = {};
        ultimateResend_ = false;
        ultimateSkips_ = 0;
        return;
    }
    if (s.targetSubtune == 0) {
        return;
    }
    if (ultimateResend_ || s.tune != ultimateSent_.tune || s.targetSubtune != ultimateSent_.subtune) {
        if (!issued && s.state == PlayState::Paused && !ultimateSent_.holding) {
            return; // paused by the user (a device turned on meanwhile): sent when it plays
        }
        if (s.positionMs > ultimateRestartAfterMs) {
            // A device turned on mid-tune, or a resume after a pause: the devices start the
            // subtune from its beginning, so the emulation does too.
            logInfo("ultimate: starting subtune %u again for the devices", s.targetSubtune);
            reopenForTransition();
            wakeDevice();
            player_->selectSubtune(s.targetSubtune);
            holdForUltimate();
            ultimateWakeAt(now + ultimateBusyPoll);
            return;
        }
        ultimateResend_ = false;
        if (s.state == PlayState::Playing) {
            player_->pause(); // the player moved on by itself (the next subtune)
        }
        const std::uint64_t generation = ultimate_->play(s.tune->path, s.targetSubtune);
        logInfo("ultimate: sending %s, subtune %u", s.tune->path.c_str(), s.targetSubtune);
        ultimateSent_ = UltimateSync{s.tune, s.targetSubtune, generation, true, now, false};
        ultimateDevicesPlaying_ = true;
    }
    if (!ultimateSent_.holding) {
        return;
    }
    // The emulation starts once every active device has answered this request (taken it,
    // failed or skipped it) and the latest start delay has passed.
    std::vector<std::string> waitingFor;
    auto startAt = now;
    for (const ultimate::DeviceStatus& status : ultimateStatus_) {
        if (status.state == ultimate::DeviceState::Inactive) {
            continue;
        }
        if (status.generation != ultimateSent_.generation ||
            status.state == ultimate::DeviceState::Sending ||
            status.state == ultimate::DeviceState::Checking ||
            status.state == ultimate::DeviceState::Idle) {
            waitingFor.push_back(deviceName(status.id));
        } else if (status.state == ultimate::DeviceState::Playing) {
            startAt = std::max(startAt, status.readyAt);
        }
    }
    const auto waited = now - ultimateSent_.heldSince;
    // Past both timeouts, a device whose requests go on in small steps (each one resets
    // the request timeout).
    const auto holdLimit = std::max<Clock::duration>(
        ultimateHoldLimit, std::chrono::milliseconds(settings_.ultimateConnectTimeoutMs +
                                                     settings_.ultimateRequestTimeoutMs));
    if (!waitingFor.empty() && waited >= holdLimit) {
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(waited).count();
        const std::string text = "Not playing on " + joinNames(waitingFor) + ": no answer in " +
                                 std::to_string(seconds) + " s";
        logWarn("ultimate: %s", text.c_str());
        showTimedNotice(text);
        releaseUltimateHold("a device didn't answer in time");
        return;
    }
    if (!waitingFor.empty()) {
        if (waited >= ultimateConnectingAfter) {
            char seconds[16];
            std::snprintf(seconds, sizeof(seconds), "%.1f",
                          std::chrono::duration<double>(waited).count());
            ultimateConnecting_ = "Connecting to " + joinNames(waitingFor) + "... " + seconds + "s";
            scheduler_.requestFrame();
        }
        // The next tenth of a second in the status bar, or the first one shown.
        const auto nextTick = ultimateSent_.heldSince +
                              (waited < ultimateConnectingAfter
                                   ? Clock::duration(ultimateConnectingAfter)
                                   : Clock::duration((waited / ultimateConnectingTick + 1) *
                                                     ultimateConnectingTick));
        ultimateWakeAt(std::min(nextTick, ultimateSent_.heldSince + holdLimit));
        return;
    }
    // A device that can't play it (its firmware's last-page bug, a tune too big): the tune
    // is skipped everywhere, so what's heard is the same on every output.
    for (const ultimate::DeviceStatus& status : ultimateStatus_) {
        if (status.state == ultimate::DeviceState::Skipped &&
            status.generation == ultimateSent_.generation) {
            skipForUltimate(s, status);
            return;
        }
    }
    // A device that failed (unreachable, a wrong password): the others and the emulation
    // play on, and the status bar says why that one doesn't.
    std::vector<std::string> failures;
    for (const ultimate::DeviceStatus& status : ultimateStatus_) {
        if (status.state == ultimate::DeviceState::Failed &&
            status.generation == ultimateSent_.generation) {
            failures.push_back(deviceName(status.id) + ": " + status.message);
        }
    }
    if (!failures.empty() && !ultimateSent_.failuresShown) {
        ultimateSent_.failuresShown = true; // once, not on each look during a start delay
        std::string text = "Not playing on ";
        for (std::size_t i = 0; i < failures.size(); ++i) {
            text += (i == 0 ? "" : "; ") + failures[i];
        }
        showTimedNotice(text);
    }
    if (now >= startAt) {
        releaseUltimateHold("the devices have it");
    } else {
        ultimateWakeAt(startAt);
    }
}

std::string App::skippedTuneText(const PlayerSnapshot& s)
{
    std::string tune = s.tune->title;
    if (tune.empty()) {
        const std::size_t slash = s.tune->path.find_last_of("/\\");
        tune = slash == std::string::npos ? s.tune->path : s.tune->path.substr(slash + 1);
    }
    if (!s.tune->author.empty()) {
        tune += "\" by " + s.tune->author;
    } else {
        tune += "\"";
    }
    return "\"" + tune;
}

// Like the Next button: by the play order, shuffled or not, and on past a Repeat One.
std::optional<std::size_t> App::skipTarget(const PlayerSnapshot& s, std::size_t& skips,
                                           const std::string& on)
{
    std::optional<std::size_t> to;
    const auto playlist = playlistOf(playingPlaylist_);
    if (playingList_ == ui::PlayList::Playlist && playingEntry_ && playlist &&
        !settings_.playModes.stopAfterCurrent) {
        if (skips < playlist->entries.size()) {
            to = playOrder_.skip(*playingEntry_, 1, settings_.playModes.repeat);
            // Past the same tune's other entries (its subtunes): none of them plays either.
            while (to && *to < playlist->entries.size() &&
                   playlist->entries[*to].md5.hex() == s.tune->md5 &&
                   ++skips < playlist->entries.size()) {
                to = playOrder_.skip(*to, 1, settings_.playModes.repeat);
            }
            if (skips >= playlist->entries.size()) {
                to.reset();
            }
        }
        if (!to && skips >= playlist->entries.size()) {
            logInfo("skip: nothing in the playlist plays on %s; stopping", on.c_str());
        }
    }
    return to;
}

void App::skipForUltimate(const PlayerSnapshot& s, const ultimate::DeviceStatus& device)
{
    ultimateSent_.holding = false;
    ++ultimateSkips_;

    const std::string tune = skippedTuneText(s);
    const std::string on = deviceName(device.id);
    // Short enough for the status bar; the device's own message has the details.
    std::string why;
    if (device.skipped == ultimate::TuneFit::TooBig) {
        why = "it doesn't fit in the C64's memory";
    } else {
        why = on + "'s firmware";
        if (device.info && !device.info->firmware.empty()) {
            why += " " + device.info->firmware;
        }
        why += device.skipped == ultimate::TuneFit::LastByte
                   ? " refuses tunes that end at $FFFF (an Ultimate bug)"
                   : " crashes on tunes that reach $FF00 (an Ultimate bug)";
    }

    std::optional<std::size_t> to = skipTarget(s, ultimateSkips_, on);
    const std::string text = "Skipped " + tune + ": " + why;
    logInfo("ultimate: %s", text.c_str());
    std::string shown = text;
    if (to) {
        notice_.clear();
        ultimateSkipping_ = true;
        playEntry(playingPlaylist_, *to, false);
        ultimateSkipping_ = false;
        if (!ultimateLoadIssued_) {
            // Nothing loaded (an entry without a file): its notice says why, and it stops.
            to.reset();
        }
    }
    if (!to) {
        player_->stop();
        ultimateSkips_ = 0;
    }
    if (!notice_.empty()) {
        shown += ". " + notice_;
        notice_.clear();
    }
    showTimedNotice(shown);
}

void App::showTimedNotice(std::string text, std::chrono::seconds time, bool warning)
{
    timedNotice_ = std::move(text);
    timedNoticeWarning_ = warning;
    timedNoticeUntil_ = Clock::now() + time;
    scheduler_.requestFrame();
}

std::string App::deviceName(const std::string& id) const
{
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        if (device.id == id) {
            return nameOf(device);
        }
    }
    return "the Ultimate";
}

std::string App::joinNames(const std::vector<std::string>& names)
{
    std::string text;
    for (std::size_t i = 0; i < names.size(); ++i) {
        text += i == 0 ? "" : i + 1 == names.size() ? " and " : ", ";
        text += names[i];
    }
    return text;
}

void App::ultimateWakeAt(Clock::time_point when)
{
    // Not only a frame: the loop runs this again then, visible window or not (a party
    // setup has flipSID in the background).
    ultimateWakeAt_ = ultimateWakeAt_ ? std::min(*ultimateWakeAt_, when) : when;
    scheduler_.requestFrameAt(when);
}

bool App::ultimateActive() const
{
    return ultimate_ && ultimate_->anyActive();
}

void App::fillUltimateView(ui::OutputView& view) const
{
    ultimateViews_.clear();
    ultimateViews_.reserve(settings_.ultimateDevices.size());
    for (const UltimateDeviceSettings& device : settings_.ultimateDevices) {
        ui::OutputView::UltimateDevice item;
        item.settings = &device;
        for (const ultimate::DeviceStatus& status : ultimateStatus_) {
            if (status.id != device.id) {
                continue;
            }
            if (status.state != ultimate::DeviceState::Inactive || !status.message.empty()) {
                item.state = ultimate::describe(status.state);
            }
            item.message = status.message;
            item.warnings = status.warnings;
            item.problem = status.state == ultimate::DeviceState::Failed ||
                           status.state == ultimate::DeviceState::Skipped;
        }
        ultimateViews_.push_back(item);
    }
    view.ultimateDevices = ultimateViews_;
    view.localOutput = settings_.localOutput;
    // Pause and seek are off for these only: SID hardware does both (#310, DESIGN §7.3).
    view.ultimateActive = ultimateActive();
    view.ultimateQuestion = ultimateQuestion_ ? &*ultimateQuestion_ : nullptr;
}

} // namespace flipsid
