// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/player/player.h>

#include "renderer.h"
#include "shared.h"
#include "worker.h"

#include <flipsid/log/log.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace flipsid {

using namespace player_detail;

struct Player::Impl {
    explicit Impl(AudioOutput& output) : shared(output), worker(shared), renderer(shared) {}

    // Reads the output's ring and format for the render thread and the worker. Only while
    // the render thread is parked or not running yet. `hold` goes to the render thread
    // with it (Renderer::Attachment).
    void attach(std::optional<std::uint32_t> hold = std::nullopt);
    // Whether attach() would start a new generation: the open output's ring isn't the one
    // the sessions were made for.
    bool ringChanges() const;
    void park();
    void unpark();
    void send(Command&& command);
    // A command that replaces what plays: fade out now, and play when it's ready.
    void startTransition(Command& command, bool play);
    void markBefore(Command& command) const;

    Shared shared;
    Worker worker;
    Renderer renderer;
    std::thread workerThread;
    std::thread renderThread;

    // UI thread only.
    struct RingKey {
        AudioRing* ring = nullptr;
        std::size_t capacity = 0;
        std::uint32_t channels = 0;
        std::uint32_t sampleRate = 0;
        bool operator==(const RingKey&) const = default;
    };
    RingKey lastRing;
    AudioRing* ring = nullptr; // what the render thread renders into; null without a device
    sidout::SidStream* sidStream = nullptr; // attachSidStream()
    std::uint32_t generation = 0;
    std::uint32_t latencyFrames = 0;
    bool paused = false;
    bool stopped = false;
    std::uint32_t commandsSent = 0;
    // The last engine settings asked for, shown until the worker has caught up with them.
    std::optional<EngineSettings> requestedEngine;
    std::uint32_t requestedEngineCommand = 0;
    bool settingsLookup = false; // set: setEngineSettings() is ignored
    std::uint32_t heardTuneId = 0; // of the last session heard
    SongEndOptions songEnd{.playForever = true}; // until setSongEnd()
    std::uint32_t endStopsSeen = 0; // WorkerStatus::endStops
    std::uint32_t failedLoadPausesSeen = 0; // WorkerStatus::failedLoadPauses
    // A load unpauses at once (startTransition()), but until the worker has taken it the
    // snapshot's tune is the old one: it keeps the old one's state until then, so a
    // stopped tune isn't reported playing while the next loads.
    std::optional<PlayState> stateWhileLoading;
    std::uint32_t loadCommand = 0;
    // stop() that fades out first: the worker stops once the fade has been heard. A play()
    // before then starts the subtune again, as play() after a stop does.
    bool stopFading = false;
    PlayerSnapshot snapshot;
};

bool Player::Impl::ringChanges() const
{
    AudioOutput& output = shared.output;
    if (!output.isOpen()) {
        return false;
    }
    AudioRing& r = output.ring();
    return !(RingKey{&r, r.capacity(), r.channels(), output.sampleRate()} == lastRing);
}

void Player::Impl::attach(std::optional<std::uint32_t> hold)
{
    AudioOutput& output = shared.output;
    ring = output.isOpen() ? &output.ring() : nullptr;
    if (ring != nullptr) {
        const RingKey key{ring, ring->capacity(), ring->channels(), output.sampleRate()};
        // A different ring, or the same one at another rate: what's buffered is gone or
        // wrong, and sessions made for the old format can't be played into it.
        if (!(key == lastRing)) {
            lastRing = key;
            ++generation;
        }
        latencyFrames = output.activeDevice().latencyFrames;
    } else {
        latencyFrames = 0;
    }
    // Without a device yet, sessions are made for the usual format; they'd be recreated
    // if the device turns out different.
    OutputFormat format;
    format.sampleRate = lastRing.sampleRate != 0 ? lastRing.sampleRate : 48000;
    format.channels = lastRing.channels != 0 ? lastRing.channels : 2;
    format.generation = generation;
    shared.outputFormat.store(format.pack(), std::memory_order_release);
    renderer.setAttachment({ring, format, latencyFrames, hold, sidStream});
}

void Player::Impl::park()
{
    shared.parkRequest.store(true, std::memory_order_release);
    shared.renderWake.notify();
    const auto start = std::chrono::steady_clock::now();
    bool warned = false;
    while (!shared.parked.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        if (!warned && std::chrono::steady_clock::now() - start > std::chrono::seconds(1)) {
            logWarn("The player's render thread is slow to pause for the device change");
            warned = true;
        }
    }
}

void Player::Impl::unpark()
{
    shared.parkRequest.store(false, std::memory_order_release);
    shared.renderWake.notify();
    // Wait until it has picked up the attachment, so a quick second park() can't race
    // with it reading the attachment.
    while (shared.parked.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
}

void Player::Impl::send(Command&& command)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    // The worker takes commands even in the middle of a seek, so a full queue clears fast.
    while (!shared.commands.tryPush(std::move(command))) {
        shared.workerWake.notify();
        if (std::chrono::steady_clock::now() > deadline) {
            logError("The player's command queue is full; a command was dropped");
            if (command.hold) {
                shared.output.releaseHold(*command.hold);
            }
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ++commandsSent;
    shared.workerWake.notify();
}

void Player::Impl::markBefore(Command& command) const
{
    // A song end pauses the output from the worker before this side has seen endStops,
    // so the output's own flag counts too.
    command.stoppedBefore = stopped;
    command.pausedBefore = paused || stopped || shared.output.paused();
}

void Player::Impl::startTransition(Command& command, bool play)
{
    stopFading = false;
    // A change while a subtune is heard playing fades it out first (SongEndOptions::
    // changeFadeMs): no hold, so it plays on, and the worker takes one when the fade is
    // done. The worker does it at once instead when it finds nothing audible to fade.
    // A seek or a restart stays as quick as it was.
    using Kind = Command::Kind;
    const bool change = command.kind == Kind::LoadFile || command.kind == Kind::LoadData ||
                        command.kind == Kind::Stop || command.kind == Kind::SelectSubtune ||
                        command.kind == Kind::StepSubtune;
    const bool fade = change && songEnd.changeFadeMs > 0 && !paused && !stopped && !stateWhileLoading &&
                      snapshot.state == PlayState::Playing && snapshot.tuneHeard;
    if (fade) {
        command.fadeMs = songEnd.changeFadeMs;
    } else {
        command.hold = shared.output.hold();
    }
    if (play) {
        // The hold keeps it silent until the new audio is there.
        paused = false;
        stopped = false;
        shared.output.setPaused(false);
    }
}

Player::Player(AudioOutput& output) : impl_(std::make_unique<Impl>(output))
{
    Impl& d = *impl_;
    d.attach();
    d.workerThread = std::thread([&d] { d.worker.run(); });
    d.renderThread = std::thread([&d] { d.renderer.run(); });
}

Player::~Player()
{
    Impl& d = *impl_;
    // Fade out whatever plays before the threads go.
    const std::uint32_t hold = d.shared.output.hold();
    d.shared.quit.store(true, std::memory_order_release);
    d.shared.workerWake.notify();
    d.shared.renderWake.notify();
    d.workerThread.join();
    d.renderThread.join();
    // This thread is the ring's producer now. Drop what's left and mark the end of the
    // stream, so the device plays silence without counting underruns.
    if (d.ring != nullptr) {
        d.ring->requestFlush();
    }
    d.shared.output.releaseHold(hold);
}

bool Player::openOutput(const AudioOutput::OpenParams& params)
{
    Impl& d = *impl_;
    AudioOutput& output = d.shared.output;
    d.park();
    output.close();
    bool ok = output.open(params);
    std::optional<std::uint32_t> hold;
    if (ok && d.ringChanges()) {
        // What was buffered for the old format is gone, and the tune is recreated where it
        // was heard: keep the new device quiet until then (and fade in after), rather
        // than play silence at full gain and start the new audio without a fade. Before
        // start(), so its first callback already sees it.
        hold = output.hold();
    }
    if (ok) {
        ok = output.start();
    }
    d.attach(hold);
    d.unpark();
    // The render thread hands a stale session back while it resumes; the worker, which
    // recreates it, would otherwise only look at its next watchdog wake-up.
    d.shared.workerWake.notify();
    if (ok) {
        const AudioOutput::ActiveDevice device = output.activeDevice();
        const std::uint32_t rate = output.sampleRate();
        // The device's own channel count when it isn't ours: miniaudio maps ours onto it.
        char deviceChannels[48] = "";
        if (device.deviceChannels != 0 && device.deviceChannels != output.channels()) {
            std::snprintf(deviceChannels, sizeof(deviceChannels), " (the device has %u)", device.deviceChannels);
        }
        if (device.deviceSampleRate == rate) {
            logInfo("Audio output: %s (%s), %u Hz (the device's own rate), %u channels%s",
                    device.name.c_str(), device.backend.c_str(), rate, output.channels(), deviceChannels);
        } else {
            logInfo("Audio output: %s (%s), %u Hz, %u channels%s; the device runs at %u Hz, "
                    "miniaudio converts%s",
                    device.name.c_str(), device.backend.c_str(), rate, output.channels(), deviceChannels,
                    device.deviceSampleRate,
                    params.sampleRate == 0 ? " (the engines can't render at the device's rate)"
                                           : "");
        }
    } else {
        logError("Audio output: %s", output.lastError().c_str());
    }
    return ok;
}

void Player::closeOutput()
{
    Impl& d = *impl_;
    d.park();
    d.shared.output.close();
    d.attach();
    d.unpark();
}

void Player::load(std::string path, std::uint32_t subtune, SubtuneSource source)
{
    Command command;
    command.kind = Command::Kind::LoadFile;
    command.name = std::move(path);
    command.subtune = subtune;
    command.subtuneSource = source;
    impl_->markBefore(command);
    impl_->startTransition(command, true);
    impl_->stateWhileLoading = impl_->snapshot.state;
    impl_->send(std::move(command));
    impl_->loadCommand = impl_->commandsSent;
}

void Player::load(std::span<const std::uint8_t> data, std::string name, std::uint32_t subtune,
                  SubtuneSource source)
{
    Command command;
    command.kind = Command::Kind::LoadData;
    command.name = std::move(name);
    command.data.assign(data.begin(), data.end());
    command.subtune = subtune;
    command.subtuneSource = source;
    impl_->markBefore(command);
    impl_->startTransition(command, true);
    impl_->stateWhileLoading = impl_->snapshot.state;
    impl_->send(std::move(command));
    impl_->loadCommand = impl_->commandsSent;
}

void Player::play()
{
    Impl& d = *impl_;
    d.shared.renderStatus.update();
    if (d.stopFading) {
        // Stop is still fading out: it would stop once that's heard. Play from the start,
        // where a stop would have left it.
        Command command;
        command.kind = Command::Kind::Restart;
        d.startTransition(command, true);
        d.send(std::move(command));
        return;
    }
    if (d.shared.renderStatus.read().failed) {
        // The emulation stopped (a CPU jam): start the subtune again.
        Command command;
        command.kind = Command::Kind::Restart;
        d.startTransition(command, true);
        d.send(std::move(command));
        return;
    }
    d.paused = false;
    d.stopped = false;
    d.shared.output.setPaused(false);
    // Both sleep for as long as nothing plays: the render thread until now, the worker
    // without its watchdog for emulation failures.
    d.shared.renderWake.notify();
    d.shared.workerWake.notify();
}

void Player::pause()
{
    Impl& d = *impl_;
    d.paused = true;
    d.shared.output.setPaused(true);
}

void Player::stop()
{
    Impl& d = *impl_;
    Command command;
    command.kind = Command::Kind::Stop;
    d.startTransition(command, false);
    d.paused = true;
    d.stopped = true;
    if (command.fadeMs > 0) {
        // Heard to the end of the fade; the worker pauses the output then.
        d.stopFading = true;
    } else {
        d.shared.output.setPaused(true);
    }
    d.send(std::move(command));
}

void Player::selectSubtune(std::uint32_t subtune)
{
    Command command;
    command.kind = Command::Kind::SelectSubtune;
    command.subtune = subtune;
    impl_->startTransition(command, true);
    impl_->send(std::move(command));
}

bool Player::canStepSubtune(int step) const
{
    return stepLimit(step) == StepLimit::None;
}

StepLimit Player::stepLimit(int step) const
{
    const Impl& d = *impl_;
    const PlayerSnapshot& s = d.snapshot;
    if (!s.tune) {
        return StepLimit::None; // still loading: the worker checks (StepSubtune)
    }
    const auto status = d.shared.workerStatus.read();
    return flipsid::stepLimit(status.subtune, step,
                              skippedSubtunesOf(s.tune->subtunes, d.songEnd.skipShorterThanMs, status.lengths.get()));
}

void Player::nextSubtune()
{
    Impl& d = *impl_;
    // Known to be the last one: nothing to do (and no fade out and in).
    if (!canStepSubtune(1)) {
        return;
    }
    Command command;
    command.kind = Command::Kind::StepSubtune;
    command.step = 1;
    d.startTransition(command, true);
    d.send(std::move(command));
}

void Player::previousSubtune()
{
    Impl& d = *impl_;
    if (!canStepSubtune(-1)) {
        return;
    }
    Command command;
    command.kind = Command::Kind::StepSubtune;
    command.step = -1;
    d.startTransition(command, true);
    d.send(std::move(command));
}

void Player::seek(std::uint64_t ms)
{
    Impl& d = *impl_;
    Command command;
    command.kind = Command::Kind::Seek;
    command.ms = ms;
    d.startTransition(command, false);
    // A seek from a stop leaves the player paused there.
    d.stopped = false;
    d.send(std::move(command));
}

void Player::setEngineSettings(const EngineSettings& settings)
{
    Impl& d = *impl_;
    if (d.settingsLookup) {
        return;
    }
    Command command;
    command.kind = Command::Kind::SetEngine;
    command.settings = settings;
    d.send(std::move(command));
    d.requestedEngine = settings;
    d.requestedEngineCommand = d.commandsSent;
}

SettingsQuery settingsQuery(const TuneInfo& tune, std::uint32_t subtune)
{
    SettingsQuery query;
    query.md5 = tune.md5;
    query.subtune = subtune;
    switch (tune.chips[0]) {
    case TuneInfo::Chip::Mos6581:
        query.chip = ChipModel::Mos6581;
        break;
    case TuneInfo::Chip::Mos8580:
        query.chip = ChipModel::Mos8580;
        break;
    default: // unknown, or either
        break;
    }
    if (tune.clock == TuneInfo::Clock::Pal) {
        query.clock = ClockMode::Pal;
    } else if (tune.clock == TuneInfo::Clock::Ntsc) {
        query.clock = ClockMode::Ntsc;
    }
    return query;
}

void Player::setSettingsLookup(SettingsLookup lookup)
{
    Impl& d = *impl_;
    d.settingsLookup = static_cast<bool>(lookup);
    // The worker's answer is what's requested now, not a setEngineSettings() before it.
    d.requestedEngine.reset();
    Command command;
    command.kind = Command::Kind::SetSettingsLookup;
    command.settingsLookup = std::move(lookup);
    d.send(std::move(command));
}

void Player::setVolume(float linear)
{
    impl_->shared.output.setVolume(linear);
}

void Player::setMuted(bool muted)
{
    impl_->shared.output.setMuted(muted);
}

void Player::setDualSidSeparation(float separation)
{
    if (!std::isfinite(separation)) {
        return;
    }
    impl_->shared.dualSidSeparation.store(std::clamp(separation, 0.0f, 1.0f),
                                          std::memory_order_relaxed);
}

void Player::setLocalOutput(bool on)
{
    impl_->shared.output.setLocalOutput(on);
}

void Player::attachSidStream(sidout::SidStream* stream)
{
    Impl& d = *impl_;
    if (stream == d.sidStream) {
        return;
    }
    d.sidStream = stream;
    // The render thread first: it ends the old stream's epoch and writes to it no more.
    d.park();
    d.attach();
    d.unpark();
    {
        // Then the worker, which may be asking the old one for a reset right now.
        std::lock_guard lock(d.shared.sidMutex);
        d.shared.sidStream = stream;
    }
    if (stream != nullptr) {
        Command command;
        command.kind = Command::Kind::AddSidTee;
        d.send(std::move(command));
    }
}

void Player::prepareSidStream(bool ahead)
{
    std::lock_guard lock(impl_->shared.sidMutex);
    impl_->shared.sidTeeAhead = ahead;
}

void Player::setSongEnd(const SongEndOptions& options)
{
    Impl& d = *impl_;
    d.songEnd = options;
    Command command;
    command.kind = Command::Kind::SetSongEnd;
    command.songEnd = options;
    d.send(std::move(command));
}

void Player::setSongLengthLookup(SongLengthLookup lookup)
{
    Command command;
    command.kind = Command::Kind::SetLengthLookup;
    command.lookup = std::move(lookup);
    impl_->send(std::move(command));
}

void Player::setRomDirectory(std::string directory)
{
    Command command;
    command.kind = Command::Kind::SetRoms;
    command.name = std::move(directory);
    impl_->send(std::move(command));
}

void Player::setWakeCallback(std::function<void()> wake)
{
    std::lock_guard lock(impl_->shared.wakeMutex);
    impl_->shared.wake = std::move(wake);
}

const PlayerSnapshot& Player::snapshot()
{
    Impl& d = *impl_;
    AudioOutput& output = d.shared.output;
    PlayerSnapshot& s = d.snapshot;

    // The ring positions first, then the render status: the render thread publishes a new
    // segment before the stream reaches it, so a position read first always has its segment
    // in a status read after.
    std::size_t readPosition = 0;
    std::size_t writePosition = 0;
    if (d.ring != nullptr) {
        readPosition = d.ring->readPosition();
        writePosition = d.ring->writePosition();
    }
    d.shared.renderStatus.update();
    if (d.shared.workerStatus.update()) {
        const WorkerStatus& w = d.shared.workerStatus.read();
        s.tune = w.tune;
        s.files = w.files;
        s.lastError = w.lastError;
        s.errorCount = w.errorCount;
        s.failedLoads = w.failedLoads;
        s.roms = w.roms;
        s.lengths = w.lengths;
    }
    const WorkerStatus& w = d.shared.workerStatus.read();
    const RenderStatus& r = d.shared.renderStatus.read();

    if (w.endStops != d.endStopsSeen) {
        // The worker stopped after a tune's last subtune ended, pausing the output. Unless
        // play() has been pressed since, which unpaused it again.
        d.endStopsSeen = w.endStops;
        if (output.paused()) {
            d.paused = true;
            d.stopped = true;
        }
    }
    if (w.failedLoadPauses != d.failedLoadPausesSeen) {
        // A load failed, and the tune before it was paused or stopped: the worker paused
        // the output again, which load() had unpaused. Unless play() has been pressed since.
        d.failedLoadPausesSeen = w.failedLoadPauses;
        if (output.paused()) {
            d.paused = true;
            d.stopped = w.failedLoadStopped;
        }
    }
    s.songEnd = d.songEnd;
    s.songsEnded = w.songsEnded;
    s.fadeStartMs = w.fadeStartMs;
    s.fadeMs = w.fadeMs;
    s.changeFade = w.changeFade;
    s.lastEnd = w.lastEnd;
    s.endStops = w.endStops;

    // Until the worker has taken the latest request, show that; after, what the worker
    // settled on (it goes back to the playing settings if the new ones fail).
    if (d.requestedEngine) {
        if (static_cast<std::int32_t>(w.commandsDone - d.requestedEngineCommand) >= 0) {
            d.requestedEngine.reset();
        } else {
            s.requestedEngine = *d.requestedEngine;
        }
    }
    if (!d.requestedEngine) {
        s.requestedEngine = w.settings;
    }

    s.activity = w.activity;
    s.activityProgress = w.progress;
    s.seekTargetMs = w.seekTargetMs;

    const bool hasTune = s.tune != nullptr;
    bool audible = false;
    if (d.ring != nullptr && r.generation == d.generation) {
        // What the device is playing now: the ring's read position, less what's still in
        // the device's own buffers.
        const auto position = r.map.locateAudible(readPosition, d.latencyFrames);
        if (position) {
            const SessionInfo& session = position->segment->session;
            s.positionFrames = position->sessionFrame;
            s.sampleRate = session.sampleRate;
            s.positionMs = session.sampleRate != 0
                               ? position->sessionFrame * 1000 / session.sampleRate
                               : 0;
            s.subtune = session.subtune;
            s.engine = session.settings;
            s.sidCount = session.sidCount;
            s.chips = session.chips;
            s.chipOrigins = session.chipOrigins;
            s.clock = session.clock;
            s.clockOrigin = session.clockOrigin;
            s.romsInUse = session.roms;
            d.heardTuneId = session.tuneId;
            audible = true;
        }
    }
    s.tuneHeard = hasTune && d.heardTuneId == w.tuneId;
    s.targetSubtune = hasTune ? w.subtune : 0;
    if (!hasTune) {
        s.subtune = 0;
        s.positionFrames = 0;
        s.positionMs = 0;
    } else if (!audible && s.subtune == 0) {
        s.subtune = w.subtune;
    }
    // The heard subtune's, unless what's heard is still the last tune.
    s.lengthMs = 0;
    s.lengthSource = LengthSource::None;
    if (hasTune && s.lengths && (s.tuneHeard || !audible) && s.subtune >= 1 &&
        s.subtune <= s.lengths->size()) {
        const SubtuneLength& length = (*s.lengths)[s.subtune - 1];
        s.lengthMs = length.ms;
        s.lengthSource = length.source;
    }

    s.volume = output.volume();
    s.muted = output.muted();
    s.bufferedFrames = static_cast<std::uint32_t>(
        std::min<std::size_t>(writePosition - readPosition, std::numeric_limits<std::uint32_t>::max()));
    s.outputLatencyFrames = d.latencyFrames;
    s.renderLoad = r.load;
    const AudioOutput::Stats stats = output.stats();
    s.underrunFrames = stats.underrunFrames;
    s.underrunEvents = stats.underrunEvents;

    s.switchingEngine = hasTune && audible && !sameSound(s.requestedEngine, s.engine);
    const bool idle = w.commandsDone == d.commandsSent && w.activity == PlayerActivity::Idle;
    // Held: the render thread hasn't put the new audio in the ring yet. A switch the
    // render thread took just before a pause completes only after play(): nothing to wait
    // for until then (a switch asked for while paused holds the output instead).
    s.busy = !idle || (s.switchingEngine && !d.paused) || output.held();

    if (d.stateWhileLoading &&
        static_cast<std::int32_t>(w.commandsDone - d.loadCommand) >= 0) {
        d.stateWhileLoading.reset();
    }
    if (!hasTune) {
        s.state = PlayState::Empty;
    } else if (d.stateWhileLoading) {
        s.state = *d.stateWhileLoading;
    } else if (d.stopped || (r.failed && idle)) {
        s.state = PlayState::Stopped;
    } else if (d.paused) {
        s.state = PlayState::Paused;
    } else {
        s.state = PlayState::Playing;
    }
    return s;
}

} // namespace flipsid
