// SPDX-License-Identifier: GPL-2.0-or-later
//
// A Session is one emulation of one subtune: a SidTune, a builder and a sidplayfp engine,
// plus the buffers that turn its output into float frames for the AudioRing. The player's
// worker thread creates sessions (which allocates) and fast-forwards them; the render
// thread plays them without allocating. A session can't be copied or rewound, so an engine
// switch or a backward seek starts a new one from the beginning of the subtune; a forward
// seek fast-forwards the playing one.
//
// This header is the player's internals, public so that tests can make reference renders
// the same way the player does.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/player/c64_roms.h>
#include <flipsid/player/tune_files.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

class SidTune;
class sidbuilder;
class sidplayfp;

namespace flipsid {

// libsidplayfp's power-on delay for a tune: fixed per tune (from its MD5), so every
// session of it, and every playback of it, starts in the same state. That's what lets an
// engine switch continue a session sample-accurately, and makes seeks and bug reports
// reproducible. libsidplayfp's default draws a random delay per load instead.
std::uint16_t powerOnDelayFor(std::string_view md5);

// What a session emulates, as plain data (it travels to the UI in snapshots).
struct SessionInfo {
    std::uint32_t serial = 0;
    // The serial of the session this one continues seamlessly from, through a chain of
    // engine switches back to the one that began it after a flush (itself for that one).
    std::uint32_t lineage = 0;
    // The output format the session renders for (AudioRing generation, see Player).
    std::uint32_t generation = 0;
    // Which load of a tune the session plays (the worker counts them), so the UI can tell
    // a new tune's sessions from the last one's.
    std::uint32_t tuneId = 0;
    std::uint32_t subtune = 0; // 1-based
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    EngineSettings settings; // as asked for (sampleRate is the session's)
    // What the engine actually emulates, as libsidplayfp set it up after resolving Auto
    // against the tune's header, and why.
    std::uint32_t sidCount = 0;
    std::array<ChipModel, 3> chips{ChipModel::Mos6581, ChipModel::Mos6581, ChipModel::Mos6581};
    std::array<ModelOrigin, 3> chipOrigins{};
    ClockMode clock = ClockMode::Pal;
    ModelOrigin clockOrigin = ModelOrigin::Tune;
    // The C64 ROMs the engine was given; without them libsidplayfp's own minimal KERNAL.
    RomsInUse roms;
    // Emulated CPU cycles per frame, exactly (cyclesPerSample()): what lines sessions up in
    // emulated time, since engines make slightly different numbers of frames per second.
    double cyclesPerFrame = 0.0;
    // Frame positions are on the lineage's timeline: the session's own frame count plus
    // this. 0 for a session that begins a lineage; an engine switch sets it so that the new
    // session continues the old one's timeline where both are at the same emulated time.
    std::int64_t timelineOffset = 0;
};
static_assert(std::is_trivially_copyable_v<SessionInfo>);

struct SessionParams {
    const TuneFiles* files = nullptr;
    std::uint32_t subtune = 0; // 1-based; 0 = the tune's start song
    EngineSettings settings;   // sampleRate is ignored: the session renders at sampleRate
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2; // of the output frames; the engine renders mono or stereo
    std::uint16_t powerOnDelay = 0;
    std::uint32_t serial = 0;
    std::uint32_t lineage = 0;
    std::uint32_t generation = 0;
    std::uint32_t tuneId = 0;
    // The C64 ROMs to install, or null for none. The engine copies them, so they only have
    // to live through create().
    const C64Roms* roms = nullptr;
};

// How the chips' outputs add up to the left and right channel, in float gains that also
// scale 16-bit samples to [-1, 1). Mono is the same for both channels.
struct ChipMix {
    static constexpr unsigned maxChips = 3;
    unsigned chips = 1;
    std::array<float, maxChips> left{};
    std::array<float, maxChips> right{};

    static ChipMix make(unsigned chips, bool stereo) noexcept;
};

// Mixes one chunk of the chips' samples (chips[0..mix.chips), `frames` each) into float
// frames with outChannels channels: left and right in the first two (their average for a
// mono output), any further channels silent. Nothing is clipped: two or three loud chips
// may add up past 1.0, which the output stage's clipper deals with.
void mixChips(const short* const* chips, const ChipMix& mix, float* out, std::uint32_t outChannels,
              std::size_t frames) noexcept;

class Session {
public:
    // The engine runs this many scheduler events per play() call: about 5 ms of emulation
    // (5000 cycles on a running CPU), which stays well inside every chip's own sample
    // buffer (reSIDfp's holds 20 ms).
    static constexpr unsigned eventsPerChunk = 5000;

    // Allocates. On failure returns null and puts the reason in error.
    static std::unique_ptr<Session> create(const SessionParams& params, std::string& error);

    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    const SessionInfo& info() const noexcept { return info_; }

    // The position of the next frame this session will hand out (the first staged frame,
    // or the next one the engine makes), on its lineage's timeline.
    std::uint64_t nextFrame() const noexcept
    {
        const std::int64_t frame = static_cast<std::int64_t>(ownFrame()) + info_.timelineOffset;
        return frame > 0 ? static_cast<std::uint64_t>(frame) : 0;
    }
    // The same in frames since the subtune started: this session's own count.
    std::uint64_t ownFrame() const noexcept { return produced_ - stagedFrames(); }

    // Puts this session's frames on a timeline that runs `offset` frames ahead of its own
    // count (SessionInfo::timelineOffset). Before it's handed to the render thread.
    void setTimelineOffset(std::int64_t offset) noexcept { info_.timelineOffset = offset; }

    // Gives a session that played before a new serial and lineage, as if it had just been
    // made: a forward seek fast-forwards the playing session and hands it back after a
    // flush, where it begins a lineage of its own. Only while the worker holds it.
    void setIdentity(std::uint32_t serial, std::uint32_t lineage) noexcept
    {
        info_.serial = serial;
        info_.lineage = lineage;
    }

    // Frames rendered but not handed out yet, interleaved at info().channels.
    std::size_t stagedFrames() const noexcept { return stagedEnd_ - stagedBegin_; }
    const float* stagedData() const noexcept
    {
        return staging_.data() + stagedBegin_ * info_.channels;
    }
    void consume(std::size_t frames) noexcept;

    // Runs the engine for one chunk into the (empty) staging buffer. Real-time safe: no
    // allocation, locks or I/O, except once when the emulated CPU jams, which libsidplayfp
    // reports by throwing (and catching) an exception. Returns false once the engine has
    // failed; failed() then stays true.
    bool refill() noexcept;
    bool failed() const noexcept { return failed_; }
    // libsidplayfp's description of the failure. Not on the render thread (may allocate).
    std::string failure() const;

    enum class FastForward { Reached, Stopped, Failed };

    // Emulates up to timeline position `target` without mixing the output, so
    // nextFrame() == target when it returns Reached. Calls keepGoing() about every chunk and returns Stopped, where it
    // is, as soon as that says false. For the worker thread; costs what rendering costs
    // minus the mixing and conversion.
    FastForward fastForward(std::uint64_t target, const std::function<bool()>& keepGoing);

private:
    Session() = default;
    void stage(std::size_t frames) noexcept;

    // Declared in this order so they're destroyed in reverse: the engine refers to the
    // builder's chips and to the tune.
    std::unique_ptr<SidTune> tune_;
    std::unique_ptr<sidbuilder> builder_;
    std::unique_ptr<sidplayfp> engine_;

    SessionInfo info_;
    ChipMix mix_;
    std::vector<float> staging_; // interleaved at info_.channels
    std::size_t capacityFrames_ = 0;
    std::size_t stagedBegin_ = 0;
    std::size_t stagedEnd_ = 0;
    std::uint64_t produced_ = 0; // frames the engine has made in total
    bool failed_ = false;
};


} // namespace flipsid
