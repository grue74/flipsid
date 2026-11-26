// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// How subtunes end (DESIGN §4.3): at their length, from HVSC's Songlengths.md5 or a default
// for tunes it doesn't know, or, for those, after a stretch of silence; optionally with a
// fade-out; never with "play forever". The player's render thread ends the stream there
// sample-accurately, and its worker moves on to the next subtune (Player).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace flipsid {

// Where a subtune's length comes from.
enum class LengthSource : std::uint8_t {
    None,        // nothing loaded
    Songlengths, // the song length database (Player::setSongLengthLookup())
    Default,     // not in it: SongEndOptions::defaultLengthMs
};

struct SubtuneLength {
    std::uint32_t ms = 0;
    LengthSource source = LengthSource::None;

    bool operator==(const SubtuneLength&) const = default;
};

struct SongEndOptions {
    // For subtunes the database doesn't know.
    std::uint32_t defaultLengthMs = 3 * 60 * 1000;
    // This long without sound ends such a subtune before its default length; 0: never.
    // A subtune with a known length plays to it, pauses and all.
    std::uint32_t silenceSeconds = 3;
    // Fades out over the last this long before the length; 0 ends it at full volume (with
    // a 5 ms ramp, so it doesn't click). Never over more than a quarter of the length, so
    // a 16 s jingle isn't mostly fade (user, 2026-10-28).
    std::uint32_t fadeOutMs = 0;
    // A change the user asks for while a subtune plays (another tune, subtune or Stop)
    // first fades what plays out over this long, and happens once that has been heard;
    // 0: at once, with the output's 5 ms ramp.
    std::uint32_t changeFadeMs = 0;
    // false: the fades above are only timed, not heard: the stream ends where they would,
    // at full volume (a 5 ms ramp). For a mixer that fades the sound itself (OSC).
    bool fadeAudio = true;
    // Neither the length nor silence ends anything.
    bool playForever = false;
    // At a subtune's end the tune's next subtune plays; false: the player stops there, as
    // after the last one (a playlist entry of one subtune, DESIGN §4.4).
    bool advanceSubtunes = true;
    // Advancing and stepping (Next, Previous) pass over the subtunes known to be shorter
    // than this (sound effects and jingles, skippedSubtunes()); 0: none. A subtune asked
    // for by its number always plays.
    std::uint32_t skipShorterThanMs = 0;

    bool operator==(const SongEndOptions&) const = default;
};

// The options with their fades dropped when nothing performs them (heard false: flipSID's
// own audio off and no mixer fading, #482). SID hardware plays at full level through a fade
// it can't do, so waiting it out would only delay a hard cut: the end and a change come at
// once instead.
SongEndOptions fadesIfHeard(SongEndOptions options, bool heard);

enum class SongEndReason : std::uint8_t {
    Length,  // played to its length
    Silence, // went silent (SongEndOptions::silenceSeconds)
};

// A subtune's length in milliseconds by the tune's HVSC MD5 (32 lowercase hex digits) and
// the subtune (1-based), or nullopt when unknown. The player calls it on its worker
// thread, so it must be safe to call from there: e.g. a lambda holding an immutable
// database by shared_ptr.
using SongLengthLookup =
    std::function<std::optional<std::uint32_t>(std::string_view md5, std::uint32_t subtune)>;

// Which of a tune's subtunes are sound effects or jingles to pass over (DESIGN §4.3, "Short
// subtunes"): [s - 1] is true for a subtune whose length is known and under
// skipShorterThanMs. None when that's 0, and none when every subtune would be: a tune of
// nothing but effects is what the user asked for then. lengthMs gives a subtune's length
// (1-based), nullopt when it isn't known: such a subtune is never passed over.
std::vector<bool> skippedSubtunes(std::uint32_t subtunes, std::uint32_t skipShorterThanMs,
                                  const std::function<std::optional<std::uint32_t>(std::uint32_t)>& lengthMs);
// The same from a tune's lengths as the player has them (nullptr: none known): a default
// length isn't a known one.
std::vector<bool> skippedSubtunesOf(std::uint32_t subtunes, std::uint32_t skipShorterThanMs,
                                    const std::vector<SubtuneLength>* lengths);
// The subtune `step` (1 or -1) from `subtune` that isn't passed over, or 0 when there's
// none that way. `subtune` itself may be one that is (picked by hand).
std::uint32_t stepSubtune(std::uint32_t subtune, int step, const std::vector<bool>& skipped);
// Why stepSubtune() finds none (#399): None when it finds one, Subtunes at the tune's last
// (first) subtune, JustSongs when there are more that way but all are passed over.
enum class StepLimit : std::uint8_t { None, Subtunes, JustSongs };
StepLimit stepLimit(std::uint32_t subtune, int step, const std::vector<bool>& skipped);
// The subtune that plays after `subtune` when they advance, or 0 (the tune ends).
std::uint32_t nextSubtune(std::uint32_t subtune, const std::vector<bool>& skipped);
// Where a whole tune starts when subtunes advance: its start subtune, or when that's one
// passed over, the next after it that isn't, else the first that isn't (Puzznic starts at
// a 0:14 jingle and its first song is #4).
std::uint32_t firstSong(std::uint32_t start, const std::vector<bool>& skipped);

// The fade-out's gain for a frame `remaining` frames before the end (1 for the last one)
// of a fade over fadeFrames: 1 before the fade, then falling as a square, which sounds more
// even than a straight line.
float fadeOutGain(std::uint64_t remaining, std::uint64_t fadeFrames) noexcept;

// Tells where the output has gone silent: every channel staying within `threshold` of
// itself (peak to peak), so a constant DC level counts as silence, as does dither. It
// counts only once the tune has made some sound: a quarter of a second of output that
// moved within the last 20 ms. So a tune that starts silent (a loader, a long init) plays
// until its length, and a click at init isn't mistaken for music.
//
// Real-time safe: feed() doesn't allocate or lock.
class SilenceDetector {
public:
    static constexpr float threshold = 1.0f / 1024.0f; // about -60 dBFS
    static constexpr std::uint32_t maxChannels = 8;

    // Starts over, for a stream at this rate.
    void reset(std::uint32_t sampleRate) noexcept;
    // Interleaved frames, channels (up to maxChannels; the rest are ignored) per frame.
    void feed(const float* frames, std::size_t count, std::uint32_t channels) noexcept;

    // How long the output has been silent, in frames: 0 while there's sound, and until
    // the tune has made some.
    std::uint64_t silentFrames() const noexcept { return armed_ ? run_ : 0; }
    bool heardSound() const noexcept { return armed_; }

private:
    std::array<float, maxChannels> low_{};
    std::array<float, maxChannels> high_{};
    std::uint64_t run_ = 0; // frames since the output last moved; 0 before the first frame
    std::uint64_t soundFrames_ = 0;
    std::uint64_t soundWindow_ = 960; // 20 ms at 48 kHz
    std::uint64_t armAfter_ = 12000;  // 250 ms
    bool armed_ = false;
};

} // namespace flipsid
