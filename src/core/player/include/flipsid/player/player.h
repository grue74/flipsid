// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The player (DESIGN §3): plays SID tunes into an AudioOutput. Everything here is called
// from one thread, the UI thread, and returns at once; the work happens on two threads of
// the player's own:
//
//  - The worker reads files, parses tunes, creates and configures engines and
//    fast-forwards them for seeks and engine switches (a forward seek borrows the playing
//    session from the render thread and runs it on). It gets commands through a
//    lock-free queue, and it alone allocates, logs and calls the wake callback.
//  - The render thread plays the current Session into the output's AudioRing. It never
//    allocates, logs or does I/O, and takes a lock only to sleep when it has nothing to do.
//    Finished sessions go back to the worker to be destroyed.
//
// Transitions (load, subtune, stop, seek) take a hold on the output at once, so the old
// audio fades out without delay, and the render thread releases it when the new audio is
// in the ring, which then fades in. An engine switch doesn't interrupt anything: the
// worker brings a new session up to just ahead of the playing one, lined up in emulated
// time (engines make slightly different numbers of frames per second), and the render
// thread hands over at that frame with a short crossfade. Paused, a switch is a
// transition like a seek instead.
//
// A subtune ends at its length, or after silence (setSongEnd()): the render thread ends
// the stream at that frame, with the fade-out rendered in, and once the device has played
// it all, the worker plays the next subtune, or stops after the last one.
//
// The UI reads everything through snapshot(), which is cheap enough to call every frame.

#pragma once

#include <flipsid/engines/engine_settings.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/c64_roms.h>
#include <flipsid/player/song_end.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid {

struct TuneFiles;

namespace sidout {
class SidStream;
}

// Where a load's subtune comes from, so the log and the UI can say why it plays.
enum class SubtuneSource : std::uint8_t {
    None,     // nothing asked for: the header's start subtune
    Caller,   // asked for as such (--subtune N, Play Subtune)
    FileName, // the file's name, "Commando.3.sid" (subtuneFromFileName())
};

struct SubtuneRequest {
    std::uint32_t subtune = 0; // 1-based; 0 with None, and any number from a file name
    SubtuneSource source = SubtuneSource::None;
};

// A tune's header as its file describes it, and what its load asked for.
struct TuneInfo {
    enum class Chip : std::uint8_t { Unknown, Mos6581, Mos8580, Any };
    enum class Clock : std::uint8_t { Unknown, Pal, Ntsc, Any };

    std::string path; // UTF-8; for a tune loaded from memory, the name it was given
    std::string title;
    std::string author;
    std::string released;
    std::string format; // libsidplayfp's description, e.g. "PlaySID one-file format (PSID)"
    std::uint16_t formatVersion = 0; // PSID/RSID header version (1-4); 0 for other formats
    std::string md5;    // HVSC's MD5 (the one Songlengths.md5 uses since HVSC #68)
    std::uint32_t subtunes = 0;
    std::uint32_t startSubtune = 0; // 1-based
    std::uint32_t sidCount = 0;
    std::array<Chip, 3> chips{};              // per SID
    std::array<std::uint16_t, 3> sidAddresses{}; // $D400, ...; 0 when there's no such SID
    Clock clock = Clock::Unknown;
    bool rsid = false; // needs a real C64 environment (RSID or BASIC)
    bool basic = false; // a BASIC program (RSID's BASIC flag): needs the BASIC and KERNAL ROMs
    std::uint16_t loadAddress = 0;
    std::uint16_t initAddress = 0;
    std::uint16_t playAddress = 0;
    std::uint32_t dataSize = 0; // C64 data bytes
    std::uint16_t powerOnDelay = 0; // cycles; fixed per tune (session.h)
    // The load's subtune request. One the tune doesn't have is passed over for
    // startSubtune, and the worker logs why.
    SubtuneRequest request;

    bool requestInRange() const noexcept
    {
        return request.source != SubtuneSource::None && request.subtune >= 1 &&
               request.subtune <= subtunes;
    }
};

enum class PlayState : std::uint8_t {
    Empty,   // nothing loaded
    Playing,
    Paused,
    Stopped, // paused at the start of the subtune
};

// What the worker is busy with, for a progress display. Engine switches show up as
// PlayerSnapshot::requestedEngine differing from engine instead.
enum class PlayerActivity : std::uint8_t { Idle, Loading, Seeking };

struct PlayerSnapshot {
    PlayState state = PlayState::Empty;
    PlayerActivity activity = PlayerActivity::Idle;
    float activityProgress = 0.0f; // 0..1 while seeking
    std::uint64_t seekTargetMs = 0; // while seeking

    // What's being heard now. Changes when the audio does, not when a command is sent.
    std::uint32_t subtune = 0; // 1-based; 0 when nothing is loaded
    // The subtune the player has moved to, which `subtune` becomes once it's heard (an
    // external output starts it at once, DESIGN §7.1). 0 when nothing is loaded.
    std::uint32_t targetSubtune = 0;
    std::uint64_t positionMs = 0;
    std::uint64_t positionFrames = 0; // at sampleRate
    std::uint32_t sampleRate = 0;
    // What libsidplayfp emulates, which may differ from what the tune's header asks for
    // (TuneInfo), and why (forced by the settings, a default for "unknown"...).
    EngineSettings engine;
    std::uint32_t sidCount = 0;
    std::array<ChipModel, 3> chips{}; // resolved: Mos6581 or Mos8580 per SID
    std::array<ModelOrigin, 3> chipOrigins{};
    ClockMode clock = ClockMode::Pal;  // resolved: Pal or Ntsc
    ModelOrigin clockOrigin = ModelOrigin::Tune;
    RomsInUse romsInUse; // the C64 ROMs the heard session has
    // Whether what's heard (the fields above) is `tune`: false from a load until the new
    // tune is heard, while they still describe the one before it.
    bool tuneHeard = false;

    // The heard subtune's length and where it comes from (DESIGN §4.3); 0 and None when
    // nothing is loaded. Play forever or not, it's the length the subtune would end at.
    std::uint32_t lengthMs = 0;
    LengthSource lengthSource = LengthSource::None;
    // Every subtune's length, subtune 1 first; null while nothing is loaded.
    std::shared_ptr<const std::vector<SubtuneLength>> lengths;
    // What setSongEnd() last set.
    SongEndOptions songEnd;
    // How many subtunes have ended by themselves so far, and why the last one did.
    std::uint32_t songsEnded = 0;
    SongEndReason lastEnd = SongEndReason::Length;
    // How many times playback has stopped by itself because a tune ended (its last subtune,
    // or any subtune with SongEndOptions::advanceSubtunes off): what a playlist moves on at.
    std::uint32_t endStops = 0;
    // How the subtune the player is on fades out, in its time (compare positionMs once
    // tuneHeard): from fadeStartMs over fadeMs; 0: no fade (none set, or no known end).
    // changeFade: it's a change the user asked for that waits for it (changeFadeMs), not
    // the subtune's end. For a mixer that fades along (OSC).
    std::uint64_t fadeStartMs = 0;
    std::uint32_t fadeMs = 0;
    bool changeFade = false;

    // The settings new sessions use. Differs from engine while a switch is on its way.
    EngineSettings requestedEngine;
    bool switchingEngine = false;

    std::shared_ptr<const TuneInfo> tune; // null when nothing is loaded
    // The loaded tune's file (and companions), shared: what an export renders anew.
    std::shared_ptr<const TuneFiles> files;

    // The C64 ROMs new sessions get (setRomDirectory()): which were found, where, and what
    // was wrong with the rest. Null until the first setRomDirectory() has been read.
    std::shared_ptr<const C64Roms> roms;

    float volume = 1.0f;
    bool muted = false;

    // Rendered but not yet played, and the device's own buffering after that.
    std::uint32_t bufferedFrames = 0;
    std::uint32_t outputLatencyFrames = 0;
    // Render time / audio time, smoothed: 0.05 means 20x faster than real time; near 1 the
    // machine can't keep up.
    float renderLoad = 0.0f;
    std::uint64_t underrunFrames = 0;
    std::uint32_t underrunEvents = 0;

    // The last error (bad file, engine failure...); errorCount goes up with each new one
    // so the UI can tell a new error from the one it has shown.
    std::string lastError;
    std::uint32_t errorCount = 0;
    // Loads that failed (each also an error above): a playlist goes on past such an entry
    // even while the tune before it plays on, as a failed load leaves a playing tune.
    std::uint32_t failedLoads = 0;

    // Commands still in the queue or being worked on.
    bool busy = false;
};

// What the player asks a SettingsLookup about a tune: its HVSC MD5, the subtune, and what
// its header says (SID 1's chip and the clock; Auto for unknown, either or both).
struct SettingsQuery {
    std::string_view md5;
    std::uint32_t subtune = 0;
    ChipModel chip = ChipModel::Auto;
    ClockMode clock = ClockMode::Auto;
};

// Called on the player's worker thread, so it must be safe to call from there: e.g. a
// lambda holding immutable data by shared_ptr. It may allocate (the worker isn't the
// audio thread).
using SettingsLookup = std::function<EngineSettings(const SettingsQuery&)>;

// The query for a subtune of a tune. md5 points into `tune`.
SettingsQuery settingsQuery(const TuneInfo& tune, std::uint32_t subtune);

class Player {
public:
    // The player plays into `output`, which must outlive it. The output may be open
    // already (the player then starts using its ring) or be opened later with
    // openOutput(). Starts the worker and render threads.
    explicit Player(AudioOutput& output);
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // Opens (or reopens) the output device and starts it, while the player keeps running:
    // the render thread steps aside during the switch. When the new device keeps the ring
    // (same rate, channels and buffer size), playback continues where it was without a
    // gap; otherwise the current subtune is recreated at the audible position. Returns
    // false on failure (see output.lastError()); the player then renders into nothing
    // until an output opens. Call after a DeviceLost event too.
    bool openOutput(const AudioOutput::OpenParams& params);
    void closeOutput();

    // Loads and plays a tune; subtune is 1-based, 0 for the tune's start subtune (the
    // start subtune also plays when the tune hasn't got the one asked for). source: who
    // asked, for TuneInfo::request; with FileName, 0 is a request too (one out of range).
    // The file is read on the worker; later sessions of the tune come from memory. On
    // failure the current tune (if any) keeps playing and snapshot().lastError says why.
    void load(std::string path, std::uint32_t subtune = 0,
              SubtuneSource source = SubtuneSource::Caller);
    // The same for a tune in memory; name's extension tells the format ("tune.sid").
    void load(std::span<const std::uint8_t> data, std::string name = "tune.sid",
              std::uint32_t subtune = 0, SubtuneSource source = SubtuneSource::Caller);

    void play();  // resumes, or restarts after a stop or an emulation failure
    void pause(); // instant (fades out over 5 ms)
    void stop();  // back to the start of the subtune, paused

    // Plays the subtune from its start (clamped to the tune's range).
    void selectSubtune(std::uint32_t subtune);
    void nextSubtune();
    void previousSubtune();
    // Whether nextSubtune() (step 1) or previousSubtune() (-1) would do anything: not at
    // the last or first subtune. Goes by the subtune the player is on or moving to, which
    // snapshot().subtune shows only once it's heard.
    bool canStepSubtune(int step) const;
    // Why it wouldn't (#399, stepLimit() in song_end.h).
    StepLimit stepLimit(int step) const;

    // Continues from ms into the current subtune, keeping play/pause. Forward, the
    // playing emulation runs on to ms, so a seek costs the distance; backward, a new one
    // runs from the start of the subtune. Either way far seeks take a while (activity
    // Seeking): about 1/20 of the distance with reSIDfp.
    void seek(std::uint64_t ms);

    // Switches the emulation settings. With a tune playing, it continues from the same
    // audible position with a short crossfade, once the new engine has caught up (which
    // takes as long as emulating the tune up to there). sampleRate is ignored: the player
    // renders at the output's rate. Ignored while a settings lookup is set.
    void setEngineSettings(const EngineSettings& settings);

    // Where each tune's settings come from instead (SID profiles, DESIGN §4.2): asked
    // whenever a tune loads or another of its subtunes starts. Call again when what it
    // answers changes: the playing tune is asked again, and switches over as with
    // setEngineSettings() if the answer differs. An empty lookup goes back to
    // setEngineSettings()' settings, starting from the ones playing.
    void setSettingsLookup(SettingsLookup lookup);

    void setVolume(float linear);
    void setMuted(bool muted);
    // Dual SID (EngineSettings::dualSid): how far apart the 6581 and the 8580 are, from 0
    // (both in the middle) to 1 (hard left and right, the default). Heard at once.
    void setDualSidSeparation(float separation);
    // Off: the tune keeps playing, silently here (its audio plays on Ultimate devices, DESIGN
    // §7.1). Separate from mute, which stays the user's.
    void setLocalOutput(bool on);

    // How subtunes end (DESIGN §4.3). At the end of a subtune the next one plays; after
    // the last one the player stops (at that subtune's start, as stop() does). Until
    // this is called, subtunes play forever. Applies to what plays at once: a longer
    // length or play forever lets a subtune that's ending go on.
    void setSongEnd(const SongEndOptions& options);
    // Where subtunes' lengths come from; without a lookup (or where it has none) they get
    // SongEndOptions::defaultLengthMs. Call again when the database changes: the lengths of
    // what's loaded are looked up again.
    void setSongLengthLookup(SongLengthLookup lookup);

    // Attaches the stream that carries the tunes' SID register writes to a USB SID device
    // (DESIGN §7.3, sidout/sid_stream.h), or detaches it with null. The player is the
    // stream's writer; its owner reads it on a thread of its own.
    //
    // Attached, every session runs behind the write tee. What plays joins the stream
    // where it is heard (a Begin with the registers as they are): at once when its session
    // has the tee, else once the worker has recreated it, as after a device change (about
    // 1/20 of the elapsed time with reSIDfp, under a hold). Without a stream there is no
    // tee and nothing of this runs.
    //
    // Both return once the render thread has taken the change, like openOutput(). After a
    // detach (the stream gets a Stop) the player doesn't touch the stream again, so it
    // can be destroyed; an attached stream must outlive the player or be detached first.
    void attachSidStream(sidout::SidStream* stream);
    void detachSidStream() { attachSidStream(nullptr); }
    // A stream may be attached later (the user has a USB SID device that isn't an output
    // right now): sessions made from here on get the write tee already, so the attach
    // finds one that joins at once instead of recreating it under a hold. Costs a
    // forwarded call per SID register write, and nothing else, until then. What plays is
    // left as it is.
    void prepareSidStream(bool ahead);

    // Reads the C64 ROMs from a folder (UTF-8; loadC64Roms()) on the worker, and gives
    // them to every session made after that: the next load, subtune change, seek or engine
    // switch. What plays keeps the ROMs it started with. An empty folder: no ROMs.
    // snapshot().roms says what was found.
    void setRomDirectory(std::string directory);

    // Current state; the reference stays valid until the next call. Cheap: call it every
    // frame.
    const PlayerSnapshot& snapshot();

    // Called on the worker thread whenever the snapshot changes in a way the UI should
    // show without waiting for its next frame (a load finished, an error, a seek done, an
    // engine switch taken over). Keep it short, e.g. push an SDL event.
    void setWakeCallback(std::function<void()> wake);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flipsid
