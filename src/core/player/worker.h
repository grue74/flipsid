// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The player's worker thread: runs the UI's commands. It reads and parses tunes, creates
// sessions and fast-forwards them, hands them to the render thread and destroys the ones
// it gives back, and moves on to the next subtune when one has ended. Long jobs (seeks, engine switches) check for new commands between chunks,
// so a newer command cuts them short, and commands that a later queued one makes moot
// (a load before another load, a seek before another seek) are skipped. See player.h.

#pragma once

#include "shared.h"

#include <flipsid/player/tune_files.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::player_detail {

// What a forward seek got back from the render thread (Worker::borrowForSeek()).
struct Borrowed {
    bool lent = false;                // the render thread has nothing to play now
    std::unique_ptr<Session> session; // what it played, to fast-forward; may be null
};

class Worker {
public:
    // An engine switch brings the new session this far ahead of the render thread, and
    // hands it over once it's at least the margin ahead.
    static constexpr double switchLeadMs = 100.0;
    static constexpr double switchMarginMs = 30.0;

    explicit Worker(Shared& shared);
    ~Worker();

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    // The thread body; returns when Shared::quit is set.
    void run();

private:
    using Clock = std::chrono::steady_clock;

    // What a long job does with a command that arrives while it runs.
    enum class Interrupt {
        Continue, // taken over by the job, which goes on
        Restart,  // taken over; the job starts again with a new session
        Stop,     // taken over; the job is done
        Abort,    // not the job's business: left queued for the main loop, the job ends
    };

    // Moves what's in the queue into pending_, which the worker reads commands from.
    void fetchCommands();
    bool takeCommand(Command& command);
    // Whether a command later in pending_ makes this one moot; if so, applies what of it
    // still matters.
    bool skipSuperseded(Command& command);
    void handle(Command& command);
    void load(Command& command);
    void setRoms(const std::string& directory);
    // The SID stream (DESIGN §7.3): whether new sessions get the write tee, and the
    // request to reset the chips, for a job that plays a subtune from its start.
    bool sidTeeWanted();
    void requestSidReset();
    // AddSidTee: has the render thread hand back a session that plays without the tee.
    void addSidTee();
    // SetSongEnd and SetLengthLookup, which any job takes in passing.
    void setSongEnd(Command& command);
    // Looks up the loaded tune's lengths again (lengths_).
    void refreshLengths();
    // SetSettingsLookup, which any job takes in passing too: settings_ becomes the lookup's
    // answer for what's loaded, and the idle loop switches what plays over (needsSwitch()).
    void setSettingsLookup(Command& command);
    // The settings for a subtune of a tune: the lookup's answer, or settings_ without one.
    EngineSettings settingsFor(const TuneInfo& tune, std::uint32_t subtune) const;
    // Where a subtune of the loaded tune ends, as the render thread needs it.
    SongEnd endOf(std::uint32_t subtune) const;
    // endOf(), or the nearer end a change's fade put on what plays (changeEnd_).
    SongEnd endWithChange(std::uint32_t subtune) const;
    // How much of the playing subtune the render thread has still to render, when it
    // has an end: for waking up in time for it.
    std::optional<std::chrono::milliseconds> renderedUntilEnd() const;
    // After a subtune played to its end: the next one, or a stop after the last.
    void songEnded();
    // A change with Command::fadeMs: fades what plays out first and keeps the command in
    // deferred_ until that has been heard. false when nothing audible plays to fade.
    bool fadeFirst(Command& command);
    void updateFadeStatus();
    // Moves on from the playing subtune as its end does, for `why` (the log's words); hold
    // keeps the output quiet until the next audio is in.
    void finishSubtune(SongEndReason reason, const char* why, std::optional<std::uint32_t> hold);
    // How replaceAt() ended: handed the session over, failed (reported), or cut short by a
    // command it leaves to the main loop (or by quitting).
    enum class Replaced { Done, Failed, CutShort };
    // Plays the subtune from ms with a new session, fast-forwarded there. Or, with
    // exactFrame, from that frame of the playing session's timeline: at the same emulated
    // time, continuing that timeline. With a borrowed session, fast-forwards that one
    // instead of starting from the subtune's start.
    Replaced replaceAt(std::uint32_t subtune, std::uint64_t ms, std::optional<std::uint32_t> hold,
                       bool seeking, std::optional<std::uint64_t> exactFrame = std::nullopt,
                       Borrowed borrowed = {});
    // For a seek to ms: the playing session, if it's of the current settings and hasn't
    // been rendered past ms, so the seek costs only the distance. Nothing (and nothing
    // lent) when the seek has to start from the subtune's start: backward, or while
    // something else plays.
    Borrowed borrowForSeek(std::uint64_t ms);
    void switchEngine(const EngineSettings& settings);
    // Puts a new session of the playing lineage on the playing timeline, so that its frame
    // `frame` is at the same emulated time as the playing session's.
    void align(Session& session, std::uint64_t frame) const;
    // An engine switch while the output is paused: a Replace at the paused position.
    void switchWhilePaused();
    void restore();
    // After a command: brings back a restore it cut short, if it didn't replace what
    // played after all (a load of a bad file).
    void resumeInterrupted();
    // Runs a job, turning an exception into a reported error that releases its hold.
    template <typename Job>
    void guarded(std::optional<std::uint32_t> hold, Job&& job);

    // Checks for a command during a long job. absorb(command) says what the job does with
    // it; on Abort the command stays queued for the main loop.
    template <typename Absorb>
    Interrupt poll(Absorb&& absorb);

    std::unique_ptr<Session> makeSession(std::uint32_t subtune, const EngineSettings& settings,
                                         std::optional<std::uint32_t> lineage, std::string& error);
    OutputFormat format() const;
    std::uint32_t newSerial();
    std::uint32_t stepSubtune(int step) const;
    // The subtune a waiting change (deferred_) lands on: a step counted from there goes
    // on from it, so two Nexts during a fade-out go two ahead, as in the playlist.
    std::uint32_t deferredSubtune() const;
    // Whether the playing session's settings lag behind settings_ with nothing else to do.
    bool needsSwitch() const;
    std::uint64_t framesFor(std::uint64_t ms, std::uint32_t sampleRate) const;
    void send(RenderMessage message);
    void releaseHold(std::optional<std::uint32_t> hold);
    void collectRetired();
    void waitForWork();
    void publish(bool wakeUi);
    void reportError(const std::string& message);

    Shared& s_;
    std::deque<Command> pending_;

    // The tune being played: everything needed to make more sessions of it.
    std::shared_ptr<const TuneFiles> files_; // also the snapshot's, for exports
    std::shared_ptr<const TuneInfo> tune_;
    std::uint32_t subtune_ = 0;
    std::uint16_t powerOnDelay_ = 0;
    EngineSettings settings_;        // for new sessions
    EngineSettings playingSettings_; // of the newest session handed over
    std::uint32_t lineage_ = 0;      // of the newest Replace handed over; 0 before any
    std::uint32_t tuneId_ = 0;       // SessionInfo::tuneId of its sessions
    std::uint32_t loads_ = 0;        // tried, for the next tune's id
    std::shared_ptr<const C64Roms> roms_; // for every new session; null: none
    // How subtunes end; until the UI says, they don't.
    SongEndOptions endOptions_{.playForever = true};
    SongLengthLookup lookup_;
    SettingsLookup settingsLookup_; // set: settings_ is its answer for tune_ and subtune_
    std::shared_ptr<const std::vector<SubtuneLength>> lengths_; // the loaded tune's
    // A subtune the render thread says has ended (Retired::Reason::Ended).
    struct Ended {
        std::uint32_t lineage;
        SongEndReason reason;
    };
    std::optional<Ended> ended_;
    // A change waiting for the fade-out it asked for (Command::fadeMs), and the end that
    // fade put on what plays, nearer than its own. Both go once the change runs or another
    // replaces what plays.
    std::optional<Command> deferred_;
    struct ChangeEnd {
        std::uint32_t lineage;
        // Where the fade starts, in the subtune's time: about, since the render thread
        // places it where it is when the SetEnd arrives (SongEnd::changeFadeMs).
        std::uint64_t startMs;
        std::uint32_t fadeMs;
    };
    std::optional<ChangeEnd> changeEnd_;
    // How the newest session handed over maps its timeline to emulated time.
    struct Timeline {
        std::int64_t offset = 0;
        double cyclesPerFrame = 0.0;
    };
    Timeline playingTimeline_;

    std::uint32_t serial_ = 0;
    std::uint32_t outstanding_ = 0; // sessions handed over and not returned yet
    // An engine switch waiting to hear whether the render thread took its session.
    std::uint32_t awaitedSerial_ = 0;
    EngineSettings awaitedSettings_;
    Timeline awaitedTimeline_;
    std::unique_ptr<Session> rejected_;
    // The render thread's answer to a Lend (collectRetired()).
    bool lendAnswered_ = false;
    std::unique_ptr<Session> lent_;
    // A session that went stale with a device change, to be recreated at this position.
    struct Restore {
        std::uint32_t lineage;
        std::uint64_t ms;
        std::optional<std::uint32_t> hold;
    };
    std::optional<Restore> restore_;
    // A restore, or a seek that borrowed the playing session, cut short by a command that
    // ends what plays anyway, until that command has run. Nothing of the tune plays
    // meanwhile, so if the command fails, the tune must come back (resumeInterrupted()).
    struct Interrupted {
        std::uint32_t lineage;
        std::uint32_t subtune;
        std::uint64_t ms;
    };
    std::optional<Interrupted> interrupted_;

    WorkerStatus status_;
    Clock::time_point lastProgress_{};
};

} // namespace flipsid::player_detail
