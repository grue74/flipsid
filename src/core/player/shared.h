// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What the player's three threads share: the queues between them, the snapshots they
// publish and a few atomics. See player.h for the overall design.
//
//   UI --commands--> worker --RenderMessage--> render thread
//   UI <--WorkerStatus-- worker <--Retired-- render thread --RenderStatus--> UI

#pragma once

#include <flipsid/common/spsc_queue.h>
#include <flipsid/common/timed_wait.h>
#include <flipsid/common/triple_buffer.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>
#include <flipsid/player/session.h>
#include <flipsid/player/stream_map.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::player_detail {

struct Command {
    enum class Kind : std::uint8_t {
        LoadFile,
        LoadData,
        Stop,
        SelectSubtune,
        StepSubtune,
        Seek,
        SetEngine,
        Restart, // the current subtune from its start, playing (after a failure)
        SetRoms, // read the C64 ROMs from the folder in `name` for the sessions from now on
        SetSongEnd,       // how subtunes end, for what plays and what comes
        SetLengthLookup,  // where their lengths come from
        SetSettingsLookup, // where each tune's emulation settings come from
        // A SID stream was attached (Shared::sidStream): what plays gets a session with
        // the write tee, if it hasn't one.
        AddSidTee,
    };
    Kind kind = Kind::Stop;
    std::optional<std::uint32_t> hold; // the output hold the UI took for this command
    std::uint32_t subtune = 0;          // Load*, SelectSubtune
    SubtuneSource subtuneSource = SubtuneSource::Caller; // Load*
    int step = 0;                       // StepSubtune
    std::uint64_t ms = 0;               // Seek
    // Load*, Stop, SelectSubtune, StepSubtune: fade what plays out over this long first,
    // and do it once that has been heard (SongEndOptions::changeFadeMs). Such a command
    // comes without a hold; the worker takes one when it runs, or at once when nothing
    // audible plays.
    std::uint32_t fadeMs = 0;
    // Load*: how the tune before it was when the load was asked for. A failed load keeps
    // a playing tune playing, and leaves a paused or stopped one (an ended one is
    // stopped) as it was, although load() unpaused the output for the new tune (#562).
    bool pausedBefore = false;
    bool stoppedBefore = false;
    std::string name;                   // LoadFile: the path; LoadData: the name; SetRoms: the folder
    std::vector<std::uint8_t> data;     // LoadData
    EngineSettings settings;            // SetEngine
    SongEndOptions songEnd;             // SetSongEnd
    SongLengthLookup lookup;            // SetLengthLookup
    SettingsLookup settingsLookup;      // SetSettingsLookup
};

// Where the playing subtune ends, for the render thread: in milliseconds, since the
// frames depend on the session's rate.
struct SongEnd {
    // Which subtune (SessionInfo's): a change that arrives while the one before still
    // plays (the new one's Replace on its way) isn't for that one.
    std::uint32_t tuneId = 0;
    std::uint32_t subtune = 0;
    std::uint64_t lengthMs = 0; // 0: no end
    std::uint32_t fadeMs = 0;
    std::uint32_t silenceMs = 0; // 0: silence doesn't end it
    bool fadeGain = true;        // false: fadeMs isn't applied (SongEndOptions::fadeAudio)
    // A change the user asked for fades it out over this long, from wherever the render
    // thread is when this arrives (the worker can't know: it renders on meanwhile), unless
    // it ends sooner by itself. Kept while later ends say the same; 0 drops it.
    std::uint32_t changeFadeMs = 0;
};

struct RenderMessage {
    enum class Kind : std::uint8_t {
        Replace,     // flush the ring and play this session from its position
        Continue,    // switch to this session where the playing one reaches its position
        ReleaseHold, // a transition was abandoned: let the old audio play on
        // Hand the playing session back (Retired::Reason::Lent), for a forward seek to
        // fast-forward it. The seek's hold has already silenced the output, so stopping
        // it there loses nothing that would have been heard.
        Lend,
        SetEnd, // where what plays ends, changed (a Replace brings its own)
        // A SID stream was attached: hand a session without the write tee back as Stale,
        // with `hold`, for the worker to recreate it where it is heard. With nothing to
        // hand back, the hold is released.
        AddSidTee,
    };
    Kind kind = Kind::ReleaseHold;
    std::optional<std::uint32_t> hold; // Replace, ReleaseHold, AddSidTee
    std::unique_ptr<Session> session;  // Replace, Continue
    SongEnd end;                       // Replace, SetEnd
};

struct Retired {
    enum class Reason : std::uint8_t {
        Finished,   // played and replaced
        Superseded, // never played: a newer session came first
        Rejected,   // a Continue the render thread couldn't take (it had played past it)
        Failed,     // the emulation stopped (CPU jam)
        Stale,      // made for an output format that has since changed
        Lent,       // the answer to a Lend: what played, or null when nothing did
        Ended,      // played to its end (SongEnd), and the device has played all of it
    };
    Reason reason = Reason::Finished;
    std::unique_ptr<Session> session; // never null, except for Lent
    std::optional<std::uint32_t> hold; // Stale: the hold its Replace carried
    std::uint64_t resumeFrame = 0;     // Stale: where to recreate it, at its own rate
    SongEndReason endReason = SongEndReason::Length; // Ended
};

// The format new sessions must render at, packed into one atomic so it's read
// consistently. The generation changes whenever the ring does.
struct OutputFormat {
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    std::uint32_t generation = 0;

    std::uint64_t pack() const noexcept
    {
        return std::uint64_t{generation} << 32 | std::uint64_t{channels & 0xFF} << 24 |
               (sampleRate & 0xFFFFFF);
    }
    static OutputFormat unpack(std::uint64_t word) noexcept
    {
        return {static_cast<std::uint32_t>(word & 0xFFFFFF),
                static_cast<std::uint32_t>(word >> 24 & 0xFF),
                static_cast<std::uint32_t>(word >> 32)};
    }
};

// The render thread's position in its current lineage, for the worker's engine switches.
struct RenderPosition {
    std::uint32_t lineage = 0; // low 16 bits
    std::uint64_t frame = 0;   // low 48 bits: 46 years at 192 kHz

    static constexpr std::uint32_t lineageMask = 0xFFFF;
    std::uint64_t pack() const noexcept
    {
        return std::uint64_t{lineage & lineageMask} << 48 | (frame & 0xFFFFFFFFFFFFull);
    }
    static RenderPosition unpack(std::uint64_t word) noexcept
    {
        return {static_cast<std::uint32_t>(word >> 48), word & 0xFFFFFFFFFFFFull};
    }
};

struct WorkerStatus {
    std::shared_ptr<const TuneInfo> tune;
    std::shared_ptr<const TuneFiles> files; // tune's, for exports
    std::uint32_t tuneId = 0; // SessionInfo::tuneId of tune's sessions
    std::uint32_t subtune = 0;
    EngineSettings settings;
    PlayerActivity activity = PlayerActivity::Idle;
    float progress = 0.0f;
    std::uint64_t seekTargetMs = 0;
    std::string lastError;
    std::uint32_t errorCount = 0;
    std::uint32_t commandsDone = 0;
    std::shared_ptr<const C64Roms> roms; // what new sessions get; null before any SetRoms
    std::shared_ptr<const std::vector<SubtuneLength>> lengths; // tune's
    std::uint32_t songsEnded = 0;
    SongEndReason lastEnd = SongEndReason::Length;
    // Times the worker stopped (paused) the output after a tune's last subtune ended.
    std::uint32_t endStops = 0;
    // Times a failed load paused the output again for a tune that was paused or stopped
    // before it (Command::pausedBefore); failedLoadStopped: the last time, it was stopped.
    std::uint32_t failedLoadPauses = 0;
    std::uint32_t failedLoads = 0; // PlayerSnapshot::failedLoads
    bool failedLoadStopped = false;
    // How the playing subtune fades out, in its own time: from fadeStartMs over fadeMs
    // (0: it doesn't, or isn't known to end). changeFade: a change the user asked for is
    // waiting for it (SongEndOptions::changeFadeMs), rather than the subtune's end.
    std::uint64_t fadeStartMs = 0;
    std::uint32_t fadeMs = 0;
    bool changeFade = false;
};

struct RenderStatus {
    StreamMap map;
    std::uint32_t generation = 0;
    bool hasSession = false;
    bool failed = false; // the last session failed and nothing plays
    float load = 0.0f;
};

// Wakes a sleeping thread. notify() is sticky: a wait that starts after it returns at once.
class Wakeup {
public:
    void notify()
    {
        {
            std::lock_guard lock(mutex_);
            signaled_ = true;
        }
        cv_.notify_one();
    }

    // Returns true when notify() ended the wait, false on the timeout.
    template <typename Rep, typename Period>
    bool waitFor(std::chrono::duration<Rep, Period> timeout)
    {
        std::unique_lock lock(mutex_);
        flipsid::waitFor(cv_, lock, timeout, [this] { return signaled_; });
        const bool notified = signaled_;
        signaled_ = false;
        return notified;
    }

    void wait()
    {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [this] { return signaled_; });
        signaled_ = false;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool signaled_ = false;
};

struct Shared {
    explicit Shared(AudioOutput& out) : output(out) {}

    AudioOutput& output;

    SpscQueue<Command, 64> commands;       // UI -> worker
    SpscQueue<RenderMessage, 16> toRender; // worker -> render
    SpscQueue<Retired, 32> retired;        // render -> worker
    TripleBuffer<WorkerStatus> workerStatus;
    TripleBuffer<RenderStatus> renderStatus;
    Wakeup workerWake;
    Wakeup renderWake;
    std::atomic<bool> quit{false};

    std::atomic<std::uint64_t> outputFormat{0};    // UI -> worker (OutputFormat)
    std::atomic<std::uint64_t> renderPosition{0};  // render -> worker (RenderPosition)
    // render -> worker: the lineage frame at the ring's read position, where playback
    // resumes after a pause (RenderPosition; lineage 0 while unknown).
    std::atomic<std::uint64_t> readPosition{0};
    std::atomic<std::uint32_t> acceptedSerial{0};  // render -> worker: last Continue taken
    // render -> worker: the playing subtune has ended and the device is playing out what's
    // left of it, so the worker should look for the Ended session soon.
    std::atomic<bool> songEnding{false};
    // UI -> render: dual SID's separation (SessionParams::liveSeparation), 0..1.
    std::atomic<float> dualSidSeparation{1.0f};

    // The UI parks the render thread while it replaces the output device.
    std::atomic<bool> parkRequest{false};
    std::atomic<bool> parked{false};

    std::mutex wakeMutex;
    std::function<void()> wake; // under wakeMutex

    // The attached SID stream as the worker sees it (DESIGN §7.3): set, new sessions get
    // the write tee, and the worker asks the stream for a chip reset when a subtune will
    // start. Under the mutex, which the UI holds while it changes the pointer, so the
    // stream can go as soon as a detach returns. The render thread has its own pointer,
    // through its Attachment, and never takes this lock.
    std::mutex sidMutex;
    sidout::SidStream* sidStream = nullptr; // under sidMutex
    // New sessions get the tee although no stream is attached yet (Player::
    // prepareSidStream()), so that one attached mid-tune finds a session it can join.
    bool sidTeeAhead = false; // under sidMutex
};

} // namespace flipsid::player_detail
