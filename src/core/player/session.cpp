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
#include <optional>
#include <string_view>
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

// The C64 model libsidplayfp set up. SidInfo has no field for it, but its speed string
// ends in it: "50 Hz VBI (PAL)", "CIA (NTSC)", "60 Hz VBI (PAL FIXED)" (a PAL machine
// for an NTSC tune, player.cpp). Nothing for a string in another form.
std::optional<ClockMode> clockFromSpeed(const char* speed)
{
    if (speed == nullptr) {
        return std::nullopt;
    }
    const std::string_view text(speed);
    const auto open = text.rfind('(');
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view model = text.substr(open + 1);
    if (model.starts_with("NTSC")) {
        return ClockMode::Ntsc;
    }
    if (model.starts_with("PAL")) {
        return ClockMode::Pal;
    }
    return std::nullopt;
}

ModelOrigin originOf(bool forced, bool named, bool either)
{
    if (forced) {
        return ModelOrigin::Forced;
    }
    if (named) {
        return ModelOrigin::Tune;
    }
    return either ? ModelOrigin::Either : ModelOrigin::Unknown;
}

ModelOrigin chipOrigin(SidTuneInfo::model_t header, bool forced)
{
    return originOf(forced,
                    header == SidTuneInfo::SIDMODEL_6581 || header == SidTuneInfo::SIDMODEL_8580,
                    header == SidTuneInfo::SIDMODEL_ANY);
}

ModelOrigin clockOrigin(SidTuneInfo::clock_t header, bool forced)
{
    return originOf(forced, header == SidTuneInfo::CLOCK_PAL || header == SidTuneInfo::CLOCK_NTSC,
                    header == SidTuneInfo::CLOCK_ANY);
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

ChipMix ChipMix::make(unsigned chips, bool stereo) noexcept
{
    // libsidplayfp's SimpleMixer matrix (simpleMixer.h): each further chip is scaled down
    // by sqrt(count), and in stereo the outer chips lean half to the other side:
    //   2 chips: L = 1.0 C1 + 0.5 C2, R = 0.5 C1 + 1.0 C2
    //   3 chips: L = 1.0 C1 + 1.0 C2 + 0.5 C3, R = 0.5 C1 + 1.0 C2 + 1.0 C3
    ChipMix mix;
    mix.chips = std::clamp(chips, 1u, maxChips);
    const float scale = sampleScale / std::sqrt(static_cast<float>(mix.chips));
    for (unsigned i = 0; i < mix.chips; ++i) {
        float left = scale;
        float right = scale;
        if (stereo && mix.chips > 1) {
            if (i == 0) {
                right *= 0.5f;
            } else if (i == mix.chips - 1) {
                left *= 0.5f;
            }
        }
        mix.left[i] = left;
        mix.right[i] = right;
    }
    return mix;
}

void mixChips(const short* const* chips, const ChipMix& mix, float* out, std::uint32_t outChannels,
              std::size_t frames) noexcept
{
    const std::size_t extra = outChannels > 2 ? outChannels - 2 : 0;
    for (std::size_t i = 0; i < frames; ++i) {
        float left = 0.0f;
        float right = 0.0f;
        for (unsigned c = 0; c < mix.chips; ++c) {
            const auto sample = static_cast<float>(chips[c][i]);
            left += sample * mix.left[c];
            right += sample * mix.right[c];
        }
        if (outChannels == 1) {
            *out++ = 0.5f * (left + right);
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
    // Before load(), whose reset starts the C64 from them.
    if (params.roms != nullptr && params.roms->any()) {
        const C64Roms& roms = *params.roms;
        s.engine_->setRoms(roms.kernal.present() ? roms.kernal.data.data() : nullptr,
                           roms.basic.present() ? roms.basic.data.data() : nullptr,
                           roms.chargen.present() ? roms.chargen.data.data() : nullptr);
        s.info_.roms = {roms.kernal.present(), roms.basic.present(), roms.chargen.present()};
    }
    if (!s.engine_->config(config) || !s.engine_->load(s.tune_.get())) {
        error = s.engine_->error();
        return nullptr;
    }
    applyAfterLoad(*s.engine_, *s.builder_, settings);
    if (s.engine_->installedSIDs() > ChipMix::maxChips) {
        error = "the tune needs more SID chips than flipSID mixes";
        return nullptr;
    }
    s.mix_ = ChipMix::make(s.engine_->installedSIDs(), settings.stereo);

    s.capacityFrames_ =
        static_cast<std::size_t>(std::ceil(params.sampleRate * maxChipBufferMs / 1000.0));
    s.staging_.assign(s.capacityFrames_ * params.channels, 0.0f);

    SessionInfo& info = s.info_;
    info.serial = params.serial;
    info.lineage = params.lineage;
    info.generation = params.generation;
    info.tuneId = params.tuneId;
    info.subtune = tuneInfo.currentSong();
    info.sampleRate = params.sampleRate;
    info.channels = params.channels;
    info.settings = params.settings;
    info.settings.sampleRate = params.sampleRate;
    // What libsidplayfp made of the settings and the header, from the engine itself rather
    // than worked out again here; only the reasons are ours.
    const SidInfo& engineInfo = s.engine_->info();
    info.sidCount = std::min<std::uint32_t>(engineInfo.numberOfSIDs(), 3);
    for (std::uint32_t i = 0; i < info.sidCount; ++i) {
        info.chips[i] = engineInfo.sidModel(i) == SidTuneInfo::SIDMODEL_8580 ? ChipModel::Mos8580
                                                                             : ChipModel::Mos6581;
        info.chipOrigins[i] = chipOrigin(tuneInfo.sidModel(i), settings.chip != ChipModel::Auto);
    }
    info.clock = clockFromSpeed(engineInfo.speedString())
                     .value_or(resolveClock(tuneInfo, params.settings.clock));
    info.clockOrigin = clockOrigin(tuneInfo.clockSpeed(), settings.clock != ClockMode::Auto);
    info.cyclesPerFrame = cyclesPerSample(settings, info.clock, params.sampleRate);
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
    // Mixed here in float rather than by sidplayfp::mix(): its int16 result wraps around
    // from +32767 to -32768 when two or three chips add up past full scale (an assert,
    // compiled out, is its only check), a full-scale click.
    std::array<short*, ChipMix::maxChips> chips{};
    engine_->buffers(chips.data());
    mixChips(chips.data(), mix_, staging_.data(), info_.channels, frames);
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

Session::FastForward Session::fastForward(std::uint64_t timelineTarget,
                                          const std::function<bool()>& keepGoing)
{
    // In the session's own frames from here on.
    const std::int64_t own = static_cast<std::int64_t>(timelineTarget) - info_.timelineOffset;
    const std::uint64_t target = own > 0 ? static_cast<std::uint64_t>(own) : 0;
    while (ownFrame() < target) {
        if (failed_) {
            return FastForward::Failed;
        }
        if (stagedFrames() > 0) {
            consume(static_cast<std::size_t>(
                std::min<std::uint64_t>(stagedFrames(), target - ownFrame())));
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
