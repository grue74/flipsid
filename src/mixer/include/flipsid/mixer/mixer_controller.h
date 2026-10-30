// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Fades a mixer channel's fader at a song's end and puts it back when the next song
// starts, so the fade-out also fades real SID chips, whose sound flipSID doesn't touch
// (protocol.h has the mixers it speaks to).
//
//   MixerController mixers([&] { wakeUi(); });
//   mixers.configure(settings.mixers);
//   mixers.fadeOut(std::chrono::milliseconds(3000)); // as the player's fade starts
//   mixers.songStarted();                            // as the next song is heard
//
// Every call returns at once; the work runs on the controller's own thread, which owns
// the sockets. Per active mixer:
//  - fadeOut(): the level to come back to is the fixed one (MixerConfig::levelDb), or else
//    the fader's own, asked for first (300 ms at most). Then the fader falls by the
//    player's square law, an update every 25 ms, to -inf at the fade's end. Time runs
//    from the call, so a slow answer only skips the ramp's first steps. A mixer that
//    doesn't say its level is left alone (an error in the log): a guess could raise a
//    fader the user had down. A fade while one is under way, or after one before the next
//    song, goes on from where the fader is, keeping the level read before the first.
//  - songStarted(): back to that level, but only on a mixer this controller lowered, so a
//    fader the user moves between songs isn't overwritten when nothing faded.
//  - test(): asks for the fader's level and reports it (or why not) through
//    takeTestResults(), for the Output tab's Test button.
//  - Every 0.5 s (not during a fade) the fader and the mute are read, for states(): the
//    row shows the fader where the mixer has it, and the status bar a muted channel.
//  - A manual mixer (MixerConfig::manual) is the user's: no fades, no restores.
//  - userFade(): the row's Fade out / Fade in, on any active mixer, manual or not. Fade
//    out remembers the level the fader has (or the one a fade of ours started from) and
//    falls to -inf by the square law; Fade in rises back to that level, never above it.
//    Either one turns a fade under way around from where the fader is, so clicking on
//    and off keeps the first level. While faded out by the user, the tunes' fades and
//    restores leave the fader alone; moving it (the row's fader, or on the mixer while it
//    rests at -inf) ends the user's fade.
//  - setMetering(): while the rows are on screen, each active mixer sends its channel's
//    meters 20 times a second (renewed every 5 s), for states(): the level going in and
//    the one after the fader.

#pragma once

#include <flipsid/mixer/protocol.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace flipsid::mixer {

struct TestResult {
    std::string id;
    bool ok = false;
    std::optional<float> levelDb; // what the fader is at (-inf: all the way down)
    std::string text;             // "Channel 3 is at -5.0 dB", or why it couldn't be read
};

// What a mixer's channel is at, as last read (every 0.5 s) or set, for its row.
struct MixerState {
    std::string id;
    bool reachable = false;       // the last read was answered
    std::optional<float> faderDb; // -inf: all the way down
    std::optional<bool> muted;
    bool fading = false;          // a fade of ours is moving the fader
    bool userFadedOut = false;    // the user's Fade out, under way or done: the button says Fade in
    // The channel's meters while setMetering() is on, in 0.5 dB steps (-inf: nothing).
    std::optional<float> inDb;  // the input, before the fader
    std::optional<float> outDb; // after the fader and Mute
    bool operator==(const MixerState&) const = default;
};

class MixerController {
public:
    // onResult is called on the controller's thread when a test result is in, to wake the
    // UI; it must be quick and thread-safe.
    explicit MixerController(std::function<void()> onResult = {});
    ~MixerController();
    MixerController(const MixerController&) = delete;
    MixerController& operator=(const MixerController&) = delete;

    // The mixers, replacing the last list. A mixer whose id stays keeps what it remembers
    // (a lowered fader still goes back up); one whose host, port or kind changed connects
    // again.
    void configure(std::vector<MixerConfig> mixers);
    void fadeOut(std::chrono::milliseconds duration);
    void songStarted();
    void test(std::string id);
    std::vector<TestResult> takeTestResults();
    // The user's: the fader (a manual mixer's) and the mute (any mixer's; flipSID never
    // mutes or unmutes by itself).
    void setFader(std::string id, float db);
    void setMuted(std::string id, bool muted);
    // The user's Fade out (out) or Fade in (!out), over `duration` from end to end.
    void userFade(std::string id, bool out, std::chrono::milliseconds duration);
    // Whether the mixers' meters are wanted (the rows are on screen). Off, none are asked
    // for, and the thread doesn't wake for them.
    void setMetering(bool on);
    // Each mixer's state; onResult is called when one changes.
    std::vector<MixerState> states() const;

    // Whether any mixer is active: the player then waits for a fade even when the
    // emulated sound doesn't fade.
    bool anyActive() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A test or a fade-out in the log reads "Mixer "FOH" (Behringer X Air 192.168.1.20,
// channel 3)": its name, kind, host and channel.
std::string describe(const MixerConfig& mixer);
// "-5.0 dB", "-inf dB".
std::string formatDb(float db);

} // namespace flipsid::mixer
