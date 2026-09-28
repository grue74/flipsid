// SPDX-License-Identifier: GPL-2.0-or-later
//
// The player's render thread: plays the current Session into the AudioRing, and ends it
// where the subtune ends (song_end.h). See player.h.
//
// Real-time rules: no allocation, logging or I/O, and no locks while there's audio to
// render (it sleeps on the Wakeup's mutex only when there's nothing to do). Sessions are
// never destroyed here: every one it lets go of goes back to the worker through the
// retired queue, or, if that's full, a fixed backlog.

#pragma once

#include "shared.h"

#include <flipsid/common/audio_ring.h>
#include <flipsid/player/session.h>
#include <flipsid/player/song_end.h>
#include <flipsid/player/stream_map.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace flipsid::player_detail {

class Renderer {
public:
    // Engine switches crossfade over this long, from the frame where the sessions meet.
    static constexpr double crossfadeMs = 10.0;

    explicit Renderer(Shared& shared);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // The thread body; returns when Shared::quit is set.
    void run();

    // The UI thread sets the ring to render into, before the thread starts or while it's
    // parked; the render thread picks it up when it resumes. A format with a new
    // generation makes the current sessions stale; `hold`, taken by the UI for that case,
    // is then released once the recreated session's audio is in the ring (at once when
    // nothing plays).
    struct Attachment {
        AudioRing* ring = nullptr;
        OutputFormat format;
        std::uint32_t latencyFrames = 0; // the device's own buffering, at format.sampleRate
        std::optional<std::uint32_t> hold;
    };
    void setAttachment(const Attachment& attachment) { pending_ = attachment; }

private:
    using Clock = std::chrono::steady_clock;

    void applyAttachment();
    void park();
    bool processMessages();
    void applyReplace(RenderMessage& message);
    void applyContinue(RenderMessage& message);
    void lend();
    void requestRelease(std::uint32_t hold);
    bool readyToRelease() const;
    void performFlush();
    std::size_t renderAvailable();
    std::size_t step(std::size_t budget);
    void beginCrossfade();
    void endCrossfade();
    void failCurrent();
    void write(const float* frames, std::size_t count);
    void releaseHoldNow();

    // The song end (SongEnd), in the current session's frames.
    void applyEnd(const SongEnd& end);
    // Whether frames [position, position + count) of the timeline reach into the fade-out,
    // and applies it to them in place.
    bool inFadeOut(std::uint64_t position, std::size_t count) const;
    void fadeOut(float* frames, std::size_t count, std::uint64_t position) const;
    // Ends the stream here: nothing more is rendered, and once the device has played what's
    // in the ring, the session goes back to the worker as Ended.
    void reachEnd(SongEndReason reason);
    bool silenceReached() const;
    void clearEnd();

    void retire(Retired::Reason reason, std::unique_ptr<Session>& session,
                std::optional<std::uint32_t> hold = std::nullopt, std::uint64_t resumeFrame = 0,
                SongEndReason endReason = SongEndReason::Length);
    void drainBacklog();
    void publishPosition();
    void publishStatus();
    void sleep(bool afterActivity);

    Shared& s_;
    Attachment pending_;

    AudioRing* ring_ = nullptr;
    OutputFormat format_;
    std::size_t minWriteFrames_ = 1;
    // A transition's hold is released once this much new audio is in the ring.
    std::size_t releaseFrames_ = 1;
    std::size_t framesSinceFlush_ = 0;
    std::size_t crossfadeFrames_ = 1;

    std::unique_ptr<Session> current_;
    std::unique_ptr<Session> next_; // an accepted engine switch, waiting for its frame
    bool crossfading_ = false;
    bool equalPower_ = true;
    std::size_t crossfadeDone_ = 0;
    bool flushPending_ = false;
    // Released once the new audio is in the ring; the newest token when several pile up.
    std::optional<std::uint32_t> holdToRelease_;

    // Where the current subtune ends, on its timeline (applyEnd()).
    std::uint64_t endFrame_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t fadeFrames_ = 0;
    std::uint64_t silenceFrames_ = 0; // 0: silence doesn't end it
    SilenceDetector silence_;
    bool endReached_ = false; // nothing more to render; waiting for the device
    SongEndReason endReason_ = SongEndReason::Length;

    static constexpr std::size_t backlogCapacity = 16;
    std::array<Retired, backlogCapacity> backlog_;
    std::size_t backlogCount_ = 0;

    static constexpr std::size_t scratchFrames = 1024;
    std::vector<float> scratch_; // crossfade mix; sized for 8 channels up front

    RenderStatus status_;
    bool statusDirty_ = true;
    Clock::time_point lastPublish_{};
    double load_ = 0.0;

    std::size_t lastReadPosition_ = 0;
    std::chrono::microseconds backoff_{1000};
};

} // namespace flipsid::player_detail
