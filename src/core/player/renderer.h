// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The player's render thread: plays the current Session into the AudioRing, and ends it
// where the subtune ends (song_end.h). See player.h.
//
// Real-time rules: no allocation, logging or I/O, and no locks while there's audio to
// render (it sleeps on the Wakeup's mutex only when there's nothing to do). Sessions are
// never destroyed here: every one it lets go of goes back to the worker through the
// retired queue, or, if that's full, a fixed backlog.
//
// With a SID stream attached (DESIGN §7.3) it is also the stream's writer: the current
// session's write tee feeds it, and this thread sends the markers and publishes the
// audible clock. Without one, none of that runs.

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

namespace flipsid::platform {
class TimeCriticalThread;
}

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
        // Where the tune's SID writes go, or null. Must stay alive until a later
        // attachment without it has been applied.
        sidout::SidStream* sidStream = nullptr;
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
    // Where the listener is in the current session's lineage, for recreating it.
    std::uint64_t resumeFrame() const;
    // Hands the current session back as Stale, to be recreated at `resumeFrame`.
    void makeStale(std::optional<std::uint32_t> hold, std::uint64_t resumeFrame);
    void addSidTee(RenderMessage& message);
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

    // The SID stream. Called only while sid_ is set, except sidRelease() and sidStop().
    void changeSidStream(sidout::SidStream* stream);
    // The current session, new after a flush, starts an epoch: Begin.
    void sidStart();
    // The current session took over from another one of its lineage: Sync, once it has
    // run past what that one sent.
    void sidHandOver();
    void sidTakeOver();
    // Sends the Begin or the Sync that is due, with the current session's registers.
    void sidMarker();
    void sidSendEnd();
    // The epoch is over: Stop.
    void sidStop();
    // Before a session leaves this thread: it stops feeding the stream.
    void sidRelease(Session& session);
    // Once a loop: the audible clock, and whatever is owed.
    void serviceSid();
    void publishSidClock();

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
    // A change's fade (SongEnd::changeFadeMs), placed where it arrived: where it ends, and
    // the length of its curve (longer when it starts within the subtune's own fade, so the
    // gain carries on from where it was). endFrame_ is the nearer of the two ends.
    std::uint64_t changeEndFrame_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t changeFadeFrames_ = 0;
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

    sidout::SidStream* sid_ = nullptr;
    std::size_t latencyFrames_ = 0; // the device's own buffering (Attachment)
    bool sidLive_ = false;     // current_ feeds the stream
    bool sidOpen_ = false;     // a Begin was sent, or is owed, and no Stop since
    bool sidBeginDue_ = false;
    bool sidSyncDue_ = false;
    bool sidEndDue_ = false;   // the End, or it again after a marker
    bool sidEndSent_ = false;
    bool sidStopDue_ = false;  // a Stop the ring had no slot for
    std::uint64_t sidEndCycle_ = 0;
    // Up to here a session that has since left sent its writes; its successor's start
    // after that, so that the stream's cycles never step back within an epoch.
    std::uint64_t sidFloorCycle_ = 0;
    // The clock as last published. The cycle starts over where a flush does (sidStart())
    // and never steps back in between.
    std::uint64_t sidClockCycle_ = 0;
    bool sidRunning_ = false;

    std::size_t lastReadPosition_ = 0;
    std::chrono::microseconds backoff_{1000};
    // run()'s, on this thread: MMCSS while there's a session, not across the long waits.
    platform::TimeCriticalThread* priority_ = nullptr;
};

} // namespace flipsid::player_detail
