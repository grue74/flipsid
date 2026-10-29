// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A scripted run (#436, command_line.h): sid_record starts flipSID with --play-seconds to
// play one tune on one output for a recording, and waits for it to quit (DESIGN §7.3,
// "The recording tool"). The run changes the settings in memory only and saves nothing,
// so the user's own choices are as they were afterwards.

#include "app.h"

#include <flipsid/log/log.h>

#include <algorithm>
#include <chrono>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// Opening the device, loading the library and the tune take a few seconds at most.
constexpr std::chrono::seconds scriptedStartLimit{30};

} // namespace

bool App::applyScriptedRun()
{
    const ScriptedRun& run = *scripted_;
    // The other side of a comparison (a real C64) has no fades, and the take is cut by
    // time, not by the song's length.
    settings_.fadeOut = false;
    settings_.fadeOutMs = 0;
    settings_.changeFadeMs = 0;
    settings_.playForever = true;

    UsbSidDeviceSettings* chosen = nullptr;
    if (!run.output.empty()) {
        if (run.output != "emulation") {
            for (UsbSidDeviceSettings& device : settings_.usbSidDevices) {
                if (device.id == run.output || device.name == run.output) {
                    chosen = &device;
                    break;
                }
            }
            if (chosen == nullptr) {
                std::string names;
                for (const UsbSidDeviceSettings& device : settings_.usbSidDevices) {
                    names += (names.empty() ? "" : ", ") + device.name + " (" + device.id + ")";
                }
                logError("scripted run: no HardSID entry is named '%s' or has it as its id; "
                         "the entries: %s",
                         run.output.c_str(), names.empty() ? "none" : names.c_str());
                return false;
            }
        }
        for (UsbSidDeviceSettings& device : settings_.usbSidDevices) {
            device.active = &device == chosen;
        }
        // The session drives a C64's Ultimate itself; flipSID mustn't send it the tune too.
        for (UltimateDeviceSettings& device : settings_.ultimateDevices) {
            device.active = false;
        }
        // The emulation is the take; beside a HardSID it would only leak into the
        // recording when the interface is the PC's sound card too.
        settings_.localOutput = chosen == nullptr;
    }
    if (chosen != nullptr) {
        if (run.socket != 0) {
            chosen->playOn = run.socket;
        }
        if (run.rawPitch) {
            chosen->pitch = *run.rawPitch ? UsbSidPitch::Raw : UsbSidPitch::Corrected;
        }
    }
    logInfo("scripted run: %.3f s on %s%s%s, no fades, no song ends, nothing saved", run.seconds,
            run.output.empty() ? "the outputs as set" : run.output.c_str(),
            run.socket != 0 ? (", socket " + std::to_string(run.socket)).c_str() : "",
            !run.rawPitch ? "" : *run.rawPitch ? ", raw pitch" : ", corrected pitch");
    return true;
}

void App::updateScriptedRun(const PlayerSnapshot& snapshot)
{
    if (!scripted_ || scriptedDone_) {
        return;
    }
    const auto now = Clock::now();
    const bool playing = snapshot.tune && snapshot.tuneHeard && snapshot.state == PlayState::Playing;
    if (playing) {
        scriptedHeard_ = true;
        const auto targetMs = static_cast<std::uint64_t>(scripted_->seconds * 1000.0);
        if (snapshot.positionMs >= targetMs) {
            logInfo("scripted run: played %.3f s, quitting", static_cast<double>(snapshot.positionMs) / 1000.0);
            scriptedDone_ = true;
            scriptedWakeAt_.reset();
            requestQuit(true);
            return;
        }
        scriptedWakeAt_ = now + std::chrono::milliseconds(targetMs - snapshot.positionMs);
        return;
    }
    if (scriptedHeard_ && snapshot.activity == PlayerActivity::Idle) {
        logError("scripted run: playback stopped after %.3f s, before its time",
                 static_cast<double>(snapshot.positionMs) / 1000.0);
    } else if (!scriptedHeard_ && started_ && now - *started_ > scriptedStartLimit) {
        logError("scripted run: the tune didn't start within %lld s",
                 static_cast<long long>(scriptedStartLimit.count()));
    } else {
        // Not started yet: look again soon, also with the window hidden.
        scriptedWakeAt_ = now + std::chrono::milliseconds(200);
        return;
    }
    exitCode_ = 1;
    scriptedDone_ = true;
    scriptedWakeAt_.reset();
    requestQuit(true);
}

} // namespace flipsid
