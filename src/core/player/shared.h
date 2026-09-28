// SPDX-License-Identifier: GPL-2.0-or-later
//
// What the player's three threads share: the queues between them, the snapshots they
// publish and a few atomics. See player.h for the overall design.
//
//   UI --commands--> worker --RenderMessage--> render thread
//   UI <--WorkerStatus-- worker <--Retired-- render thread --RenderStatus--> UI

#pragma once

#include <flipsid/common/spsc_queue.h>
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
    };
    Kind kind = Kind::Stop;
    std::optional<std::uint32_t> hold; // the output hold the UI took for this command
    std::uint32_t subtune = 0;          // Load*, SelectSubtune
    int step = 0;                       // StepSubtune
    std::uint64_t ms = 0;               // Seek
    std::string name;                   // LoadFile: the path; LoadData: the name; SetRoms: the folder
    std::vector<std::uint8_t> data;     // LoadData
    EngineSettings settings;            // SetEngine
    SongEndOptions songEnd;             // SetSongEnd
    SongLengthLookup lookup;            // SetLengthLookup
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
    };
    Kind kind = Kind::ReleaseHold;
    std::optional<std::uint32_t> hold; // Replace, ReleaseHold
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
};

struct RenderStatus {
    StreamMap map;
    std::uint32_t generation = 0;
    bool hasSession = false;
    bool failed = false; // the last session failed and nothing plays
    float load = 0.0f;
};

// GCC 10's libstdc++ waits on steady_clock with pthread_cond_clockwait, which GCC 10's
// ThreadSanitizer doesn't intercept: it then misses the unlock inside the wait and reports
// false double locks and races. Its interceptors do know pthread_cond_timedwait, which a
// system_clock deadline uses. Only in such builds: a wall-clock jump would stretch a wait.
#if defined(__GLIBCXX__) && defined(__SANITIZE_THREAD__)
#define FLIPSID_WAIT_ON_SYSTEM_CLOCK 1
#elif defined(__GLIBCXX__) && defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define FLIPSID_WAIT_ON_SYSTEM_CLOCK 1
#endif
#endif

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
#ifdef FLIPSID_WAIT_ON_SYSTEM_CLOCK
        cv_.wait_until(lock,
                       std::chrono::system_clock::now() +
                           std::chrono::duration_cast<std::chrono::system_clock::duration>(timeout),
                       [this] { return signaled_; });
#else
        cv_.wait_for(lock, timeout, [this] { return signaled_; });
#endif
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

    // The UI parks the render thread while it replaces the output device.
    std::atomic<bool> parkRequest{false};
    std::atomic<bool> parked{false};

    std::mutex wakeMutex;
    std::function<void()> wake; // under wakeMutex
};

} // namespace flipsid::player_detail
