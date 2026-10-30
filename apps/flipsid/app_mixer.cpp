// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Mixers (#432, DESIGN §7.4): a channel fader that fades with the player's fades, so the
// real SID chips behind it fade too. The player says when its fade starts (the snapshot's
// fadeStartMs and fadeMs, in the heard subtune's time); this follows the heard position
// and starts the mixers' ramp there, and puts the faders back when the next song starts.

#include "app.h"

#include <flipsid/log/log.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace flipsid {

namespace {

mixer::MixerConfig mixerConfig(const MixerSettings& settings)
{
    mixer::MixerConfig config;
    config.id = settings.id;
    config.name = settings.name;
    config.kind = mixer::kindFromName(settings.kind).value_or(mixer::MixerKind::XAir);
    config.active = settings.active;
    config.host = settings.host;
    config.port = settings.port;
    config.channel = settings.channel;
    config.levelDb = settings.levelDb;
    config.manual = settings.manual;
    return config;
}

// "mx" and six hex digits: apart from the other devices' ids, which share the list.
std::string newMixerId(const std::vector<MixerSettings>& mixers)
{
    std::random_device random;
    for (;;) {
        char id[9];
        std::snprintf(id, sizeof(id), "mx%06x", static_cast<unsigned>(random() & 0xFFFFFFu));
        if (std::ranges::none_of(mixers, [&](const MixerSettings& m) { return m.id == id; })) {
            return id;
        }
    }
}

} // namespace

void App::applyMixerCommands(const ui::Commands& c)
{
    if (c.mixers) {
        std::vector<MixerSettings> mixers = *c.mixers;
        for (MixerSettings& mixer : mixers) {
            if (mixer.id.empty()) {
                mixer.id = newMixerId(mixers);
                logInfo("mixers: added %s", mixer::describe(mixerConfig(mixer)).c_str());
            }
        }
        for (const MixerSettings& old : settings_.mixers) {
            if (std::ranges::none_of(mixers, [&](const MixerSettings& m) { return m.id == old.id; })) {
                logInfo("mixers: removed %s", mixer::describe(mixerConfig(old)).c_str());
                mixerTests_.erase(old.id);
            }
        }
        settings_.mixers = std::move(mixers);
        applyMixers();
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.mixerFader && mixers_) {
        mixers_->setFader(c.mixerFader->id, c.mixerFader->db);
    }
    if (c.mixerMuted && mixers_) {
        mixers_->setMuted(c.mixerMuted->id, c.mixerMuted->muted);
    }
    if (c.mixerUserFade && mixers_) {
        // As long as the tunes' fade-outs, or their default when those are off.
        const std::uint32_t ms = settings_.fadeOutMs != 0 ? settings_.fadeOutMs : defaultFadeOutMs;
        mixers_->userFade(c.mixerUserFade->id, c.mixerUserFade->out, std::chrono::milliseconds(ms));
    }
    if (c.testMixer) {
        applyMixers(); // made on the first mixer
        if (mixers_) {
            mixerTests_.erase(*c.testMixer);
            mixers_->test(*c.testMixer);
        }
    }
}

void App::fillMixerView(ui::OutputView& view) const
{
    view.mixers = settings_.mixers;
    mixerTestViews_.clear();
    for (const auto& [id, result] : mixerTests_) {
        mixerTestViews_.push_back({id, result.ok, result.text});
    }
    view.mixerTests = mixerTestViews_;
    mixerStateViews_.clear();
    if (mixers_) {
        for (const mixer::MixerState& state : mixers_->states()) {
            mixerStateViews_.push_back({state.id, state.reachable, state.faderDb, state.muted, state.fading,
                                        state.userFadedOut, state.inDb, state.outDb});
        }
    }
    view.mixerStates = mixerStateViews_;
}

void App::meterMixers(bool shown)
{
    // Only while a row shows them in a window that's seen: they'd redraw it 20 times a
    // second.
    const bool on = shown && scheduler_.visible();
    if (mixers_ && on != mixerMetering_) {
        mixerMetering_ = on;
        mixers_->setMetering(on);
    }
}

bool App::mixerFades() const
{
    // A manual one is the user's to move.
    return std::ranges::any_of(settings_.mixers,
                               [](const MixerSettings& m) { return m.active && !m.manual && !m.host.empty(); });
}

void App::applyMixers()
{
    if (settings_.mixers.empty() && !mixers_) {
        return; // no thread or socket for nothing
    }
    if (!mixers_) {
        mixers_ = std::make_unique<mixer::MixerController>([this] { wake(); });
    }
    std::vector<mixer::MixerConfig> configs;
    for (const MixerSettings& settings : settings_.mixers) {
        configs.push_back(mixerConfig(settings));
    }
    mixers_->configure(std::move(configs));
    // The player times the fades for them even with "Fade out" off.
    applySongEnd();
}

void App::updateMixers(const PlayerSnapshot& s)
{
    if (!mixers_) {
        return;
    }
    for (mixer::TestResult& result : mixers_->takeTestResults()) {
        logInfo("mixer test: %s", result.text.c_str());
        mixerTests_[result.id] = std::move(result);
    }
    if (!mixerFades() || !s.tune || !s.tuneHeard) {
        return;
    }

    // A song starts: another tune or subtune heard, or the same from its start again (a
    // restart, Play after Stop). Faders this lowered go back up.
    const SongKey heard{s.tune.get(), s.subtune};
    const bool playing = s.state == PlayState::Playing;
    // Play after a stop starts the subtune again even when the position doesn't show it
    // yet; a pause doesn't (a fade it interrupted goes on after it).
    const bool fromStop = playing && mixerState_ == PlayState::Stopped;
    mixerState_ = s.state;
    if (playing && (heard != mixerSong_ || fromStop || s.positionMs + 1000 < mixerPositionMs_)) {
        if (mixerSong_.tune != nullptr) {
            mixers_->songStarted();
        }
        mixerSong_ = heard;
        mixerFaded_.reset();
    }
    if (playing) {
        mixerPositionMs_ = s.positionMs;
    }

    // The fade: once the heard position reaches it, the mixers ramp over what's left of it.
    // A Stop fades while the player already says Stopped.
    if (s.fadeMs == 0 || (!playing && !s.changeFade)) {
        return;
    }
    const FadeKey fade{heard, s.fadeStartMs, s.changeFade};
    if (mixerFaded_ == fade) {
        return;
    }
    const std::uint64_t endMs = s.fadeStartMs + s.fadeMs;
    if (s.positionMs >= s.fadeStartMs) {
        mixerFaded_ = fade;
        if (s.positionMs < endMs) {
            mixers_->fadeOut(std::chrono::milliseconds(endMs - s.positionMs));
        }
    } else {
        // Wake for it even when nothing else draws (the window hidden).
        scheduler_.requestFrameAt(std::chrono::steady_clock::now() + std::chrono::milliseconds(s.fadeStartMs - s.positionMs));
    }
}

} // namespace flipsid
