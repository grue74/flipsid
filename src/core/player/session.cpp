// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/player/session.h>

#include <flipsid/engines/engine_factory.h>

#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidInfo.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/sidbuilder.h>
#include <sidplayfp/sidplayfp.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <utility>

namespace flipsid {
namespace {

// The largest per-chip sample buffer of the builders we use (our reSID builder's 50 ms;
// reSIDfp's is 20 ms). A play() call can't produce more samples than that without
// overflowing the chip's own buffer, so a mix buffer this size always suffices.
constexpr double maxChipBufferMs = 50.0;

constexpr float sampleScale = 1.0f / 32768.0f;

ClockMode resolveClock(const SidTuneInfo& tune, ClockMode requested)
{
    if (requested != ClockMode::Auto) {
        return requested;
    }
    // As libsidplayfp decides: the tune's clock, or PAL when it's unknown or "any".
    return tune.clockSpeed() == SidTuneInfo::CLOCK_NTSC ? ClockMode::Ntsc : ClockMode::Pal;
}

} // namespace

std::uint16_t powerOnDelayFor(std::string_view md5)
{
    // FNV-1a: any stable spread over the delay range will do.
    std::uint32_t hash = 2166136261u;
    for (const char c : md5) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    }
    return static_cast<std::uint16_t>(hash % (SidConfig::MAX_POWER_ON_DELAY + 1u));
}

void convertFrames(const short* in, std::uint32_t inChannels, float* out, std::uint32_t outChannels,
                   std::size_t frames) noexcept
{
    const std::size_t extra = outChannels > 2 ? outChannels - 2 : 0;
    for (std::size_t i = 0; i < frames; ++i) {
        float left;
        float right;
        if (inChannels == 1) {
            left = right = static_cast<float>(in[i]) * sampleScale;
        } else {
            left = static_cast<float>(in[2 * i]) * sampleScale;
            right = static_cast<float>(in[2 * i + 1]) * sampleScale;
        }
        if (outChannels == 1) {
            *out++ = inChannels == 1 ? left : 0.5f * (left + right);
            continue;
        }
        *out++ = left;
        *out++ = right;
        for (std::size_t c = 0; c < extra; ++c) {
            *out++ = 0.0f;
        }
    }
}

std::unique_ptr<Session> Session::create(const SessionParams& params, std::string& error)
{
    assert(params.files != nullptr);
    if (params.channels == 0 || params.sampleRate == 0) {
        error = "no output format";
        return nullptr;
    }
    std::unique_ptr<Session> session(new Session);
    Session& s = *session;

    s.tune_ = parseTune(*params.files, error);
    if (!s.tune_) {
        return nullptr;
    }
    s.tune_->selectSong(params.subtune);
    const SidTuneInfo& tuneInfo = *s.tune_->getInfo();

    EngineSettings settings = params.settings;
    settings.sampleRate = params.sampleRate;
    // A mono output gains nothing from stereo mixing.
    settings.stereo = params.settings.stereo && params.channels >= 2;
    s.builder_ = makeBuilder(settings, error);
    if (!s.builder_) {
        return nullptr;
    }
    SidConfig config = makeSidConfig(settings, s.builder_.get());
    config.powerOnDelay = params.powerOnDelay;

    s.engine_ = std::make_unique<sidplayfp>();
    if (!s.engine_->config(config) || !s.engine_->load(s.tune_.get())) {
        error = s.engine_->error();
        return nullptr;
    }
    applyAfterLoad(*s.engine_, settings);
    s.engineChannels_ = settings.stereo ? 2 : 1;

    s.capacityFrames_ =
        static_cast<std::size_t>(std::ceil(params.sampleRate * maxChipBufferMs / 1000.0));
    s.mixBuffer_.assign(s.capacityFrames_ * s.engineChannels_, 0);
    s.staging_.assign(s.capacityFrames_ * params.channels, 0.0f);

    SessionInfo& info = s.info_;
    info.serial = params.serial;
    info.lineage = params.lineage;
    info.generation = params.generation;
    info.subtune = tuneInfo.currentSong();
    info.sampleRate = params.sampleRate;
    info.channels = params.channels;
    info.settings = params.settings;
    info.settings.sampleRate = params.sampleRate;
    const SidInfo& engineInfo = s.engine_->info();
    info.sidCount = std::min<std::uint32_t>(engineInfo.numberOfSIDs(), 3);
    for (std::uint32_t i = 0; i < info.sidCount; ++i) {
        info.chips[i] = engineInfo.sidModel(i) == SidTuneInfo::SIDMODEL_8580 ? ChipModel::Mos8580
                                                                             : ChipModel::Mos6581;
    }
    info.clock = resolveClock(tuneInfo, params.settings.clock);
    return session;
}

Session::~Session() = default;

void Session::consume(std::size_t frames) noexcept
{
    assert(frames <= stagedFrames());
    stagedBegin_ += std::min(frames, stagedFrames());
}

void Session::stage(std::size_t frames) noexcept
{
    const unsigned mixed = engine_->mix(mixBuffer_.data(), static_cast<unsigned>(frames));
    assert(mixed == frames * engineChannels_);
    (void)mixed;
    convertFrames(mixBuffer_.data(), engineChannels_, staging_.data(), info_.channels, frames);
    stagedBegin_ = 0;
    stagedEnd_ = frames;
}

bool Session::refill() noexcept
{
    assert(stagedFrames() == 0);
    if (failed_) {
        return false;
    }
    // A chunk of a running C64 always yields samples; a few empty ones in a row would mean
    // the engine has stopped making sound, so give up rather than spin.
    for (int attempt = 0; attempt < 4; ++attempt) {
        const int produced = engine_->play(eventsPerChunk);
        if (produced < 0) {
            break;
        }
        if (produced == 0) {
            continue;
        }
        // Can't exceed the chips' own buffers (see maxChipBufferMs); if it ever did, the
        // chip would already have written past its buffer.
        const std::size_t frames = std::min<std::size_t>(static_cast<std::size_t>(produced),
                                                         capacityFrames_);
        stage(frames);
        produced_ += frames;
        return true;
    }
    failed_ = true;
    return false;
}

std::string Session::failure() const
{
    const char* error = engine_ ? engine_->error() : nullptr;
    return error != nullptr && *error != '\0' ? error : "the emulation stopped";
}

Session::FastForward Session::fastForward(std::uint64_t target,
                                          const std::function<bool()>& keepGoing)
{
    while (nextFrame() < target) {
        if (failed_) {
            return FastForward::Failed;
        }
        if (stagedFrames() > 0) {
            consume(static_cast<std::size_t>(
                std::min<std::uint64_t>(stagedFrames(), target - nextFrame())));
            continue;
        }
        if (keepGoing && !keepGoing()) {
            return FastForward::Stopped;
        }
        const int produced = engine_->play(eventsPerChunk);
        if (produced < 0) {
            failed_ = true;
            return FastForward::Failed;
        }
        const auto frames =
            std::min<std::size_t>(static_cast<std::size_t>(produced), capacityFrames_);
        // play() leaves the samples in the chips' buffers until the next call, and the mixer
        // keeps no state between calls, so skipping mix() only skips the work. Only the
        // chunk that crosses the target is mixed, to keep the frames after it.
        if (produced_ + frames <= target) {
            produced_ += frames;
            continue;
        }
        stage(frames);
        produced_ += frames;
    }
    return FastForward::Reached;
}

} // namespace flipsid
