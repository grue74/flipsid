// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// How subtunes end (DESIGN §4.3): the silence detector on made-up buffers, and the player
// ending subtunes at their length, with a fade-out, on silence, or never, and moving on to
// the next subtune or stopping after the last. Classic reSID renders deterministically, so
// the ends are checked frame for frame against reference renders.

#include "fixtures/player_fixture.h"
#include "fixtures/player_rig.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/player/player.h>
#include <flipsid/player/song_end.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;
using namespace std::chrono_literals;

constexpr std::uint32_t detectorRate = 48000;

// The subtunes here play for seconds of stream; sanitizer builds emulate slower than real
// time.
constexpr auto patience = sanitizedBuild ? 180s : 20s;

// Mono frames for the detector.
std::vector<float> tone(double seconds, double frequency, double amplitude, double dc = 0.0)
{
    const auto count = static_cast<std::size_t>(seconds * detectorRate);
    std::vector<float> out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = static_cast<float>(dc + amplitude * std::sin(2.0 * std::numbers::pi * frequency *
                                                              static_cast<double>(i) / detectorRate));
    }
    return out;
}

std::vector<float> constant(double seconds, float value)
{
    return std::vector<float>(static_cast<std::size_t>(seconds * detectorRate), value);
}

void feed(SilenceDetector& detector, const std::vector<float>& frames)
{
    detector.feed(frames.data(), frames.size(), 1);
}

TEST_CASE("SilenceDetector: silence after sound counts from where the sound stopped")
{
    SilenceDetector detector;
    detector.reset(detectorRate);
    feed(detector, tone(0.5, 440.0, 0.3));
    CHECK(detector.heardSound());
    CHECK(detector.silentFrames() < detectorRate / 100);

    // A DC level is silence (the output filter would take it away).
    feed(detector, constant(1.0, 0.1f));
    const std::uint64_t silent = detector.silentFrames();
    CHECK(silent >= detectorRate);
    CHECK(silent <= detectorRate + detectorRate / 100);

    // Sound again: over.
    feed(detector, tone(0.1, 440.0, 0.3));
    CHECK(detector.silentFrames() < detectorRate / 100);
}

TEST_CASE("SilenceDetector: a tune that starts silent isn't silent until it has made a sound")
{
    SilenceDetector detector;
    detector.reset(detectorRate);
    feed(detector, constant(10.0, 0.0f));
    CHECK_FALSE(detector.heardSound());
    CHECK(detector.silentFrames() == 0);

    // A click at init (a DC step that the output filter lets decay) isn't a sound.
    std::vector<float> click(detectorRate / 2);
    for (std::size_t i = 0; i < click.size(); ++i) {
        click[i] = static_cast<float>(0.2 * std::exp(-static_cast<double>(i) / (0.01 * detectorRate)));
    }
    feed(detector, click);
    feed(detector, constant(5.0, 0.0f));
    CHECK_FALSE(detector.heardSound());
    CHECK(detector.silentFrames() == 0);

    // The music starting is, and silence after it counts.
    feed(detector, tone(0.5, 220.0, 0.2));
    CHECK(detector.heardSound());
    feed(detector, constant(2.0, 0.0f));
    CHECK(detector.silentFrames() >= 2 * detectorRate);
}

TEST_CASE("SilenceDetector: dither is silence, a quiet tone isn't")
{
    SilenceDetector detector;
    detector.reset(detectorRate);
    feed(detector, tone(0.5, 440.0, 0.3));

    // +-1 LSB of 16-bit dither on a DC level.
    std::vector<float> dither = constant(1.0, 0.05f);
    for (std::size_t i = 0; i < dither.size(); ++i) {
        dither[i] += static_cast<float>(static_cast<int>(i * 7919 % 3) - 1) / 32768.0f;
    }
    feed(detector, dither);
    CHECK(detector.silentFrames() >= detectorRate);

    // -50 dBFS at 100 Hz: quiet, but music.
    feed(detector, tone(2.0, 100.0, 0.00316));
    CHECK(detector.silentFrames() < detectorRate / 50);
}

TEST_CASE("SilenceDetector: sound on any channel is sound")
{
    SilenceDetector detector;
    detector.reset(detectorRate);
    const auto left = tone(1.0, 330.0, 0.2);
    std::vector<float> stereo(left.size() * 2);
    for (std::size_t i = 0; i < left.size(); ++i) {
        stereo[i * 2] = left[i];
        stereo[i * 2 + 1] = 0.0f;
    }
    detector.feed(stereo.data(), left.size(), 2);
    CHECK(detector.heardSound());
    for (std::size_t i = 0; i < left.size(); ++i) {
        stereo[i * 2] = 0.0f;
        stereo[i * 2 + 1] = left[i];
    }
    detector.feed(stereo.data(), left.size(), 2);
    CHECK(detector.silentFrames() < detectorRate / 100);
    const std::vector<float> quiet(stereo.size(), 0.0f);
    detector.feed(quiet.data(), left.size(), 2);
    CHECK(detector.silentFrames() >= detectorRate);
}

TEST_CASE("skippedSubtunes: known short ones, never all, never the unknown")
{
    const std::vector<std::optional<std::uint32_t>> lengths = {120'000, 3'000, std::nullopt, 14'999, 15'000};
    const auto lengthOf = [&](std::uint32_t s) { return lengths[s - 1]; };
    CHECK(skippedSubtunes(5, 15'000, lengthOf) == std::vector<bool>{false, true, false, true, false});
    CHECK(skippedSubtunes(5, 0, lengthOf) == std::vector<bool>(5, false));
    CHECK(skippedSubtunes(5, 15'000, nullptr) == std::vector<bool>(5, false));
    // A tune of nothing but effects: all of them play.
    CHECK(skippedSubtunes(3, 15'000, [](std::uint32_t) { return std::optional<std::uint32_t>(2'000); }) ==
          std::vector<bool>(3, false));
    CHECK(skippedSubtunes(0, 15'000, lengthOf).empty());

    const std::vector<bool> skipped = {false, true, false, true, true};
    CHECK(nextSubtune(1, skipped) == 3);
    CHECK(nextSubtune(2, skipped) == 3);
    CHECK(nextSubtune(3, skipped) == 0); // only short ones are left: the tune ends
    CHECK(nextSubtune(5, skipped) == 0);
    // Next and Previous go the same way, from a passed-over one too.
    CHECK(stepSubtune(3, -1, skipped) == 1);
    CHECK(stepSubtune(4, -1, skipped) == 3);
    CHECK(stepSubtune(1, -1, skipped) == 0);
    CHECK(stepSubtune(2, 1, skipped) == 3);
    CHECK(stepSubtune(3, 0, skipped) == 0);
    // Why there's none (#399): the tune's end, or Just songs passing over the rest.
    CHECK(stepLimit(1, 1, skipped) == StepLimit::None);
    CHECK(stepLimit(3, 1, skipped) == StepLimit::JustSongs);
    CHECK(stepLimit(5, 1, skipped) == StepLimit::Subtunes);
    CHECK(stepLimit(1, -1, skipped) == StepLimit::Subtunes);
    CHECK(stepLimit(1, -1, std::vector<bool>{false, false}) == StepLimit::Subtunes);
    CHECK(stepLimit(2, -1, std::vector<bool>{true, false}) == StepLimit::JustSongs);
    // A whole tune starts at its start subtune, else the next song, else the first.
    CHECK(firstSong(1, skipped) == 1);
    CHECK(firstSong(2, skipped) == 3);
    CHECK(firstSong(4, skipped) == 1);
    CHECK(firstSong(0, skipped) == 0);
    CHECK(firstSong(2, std::vector<bool>{true, true}) == 2);
    // A default length isn't a known one.
    const std::vector<SubtuneLength> asPlayed = {{60'000, LengthSource::Songlengths},
                                                {3'000, LengthSource::Songlengths},
                                                {3'000, LengthSource::Default}};
    CHECK(skippedSubtunesOf(3, 15'000, &asPlayed) == std::vector<bool>{false, true, false});
    CHECK(skippedSubtunesOf(3, 15'000, nullptr) == std::vector<bool>(3, false));
}

TEST_CASE("fadesIfHeard: no fades to wait for when nothing performs them")
{
    SongEndOptions options;
    options.fadeOutMs = 3000;
    options.changeFadeMs = 1000;
    options.defaultLengthMs = 90'000;
    CHECK(fadesIfHeard(options, true) == options);
    const SongEndOptions unheard = fadesIfHeard(options, false);
    CHECK(unheard.fadeOutMs == 0);
    CHECK(unheard.changeFadeMs == 0);
    CHECK(unheard.defaultLengthMs == 90'000); // the rest as it was
}

TEST_CASE("fadeOutGain: full until the fade, then down to nothing as a square")
{
    CHECK(fadeOutGain(1000, 480) == 1.0f);
    CHECK(fadeOutGain(480, 480) == 1.0f);
    CHECK(fadeOutGain(240, 480) == doctest::Approx(0.25f));
    CHECK(fadeOutGain(1, 480) < 1e-5f);
    CHECK(fadeOutGain(0, 480) == 0.0f);
    CHECK(fadeOutGain(5, 0) == 1.0f);
}

// A tune whose sound stops after `soundCalls` play calls (at 50 Hz): the play routine
// counts down in $FC, then clears voice 1's waveform and gate.
//
//   1003  C6 FC      play:  dec $fc
//   1005  D0 05             bne done
//   1007  A9 00             lda #$00
//   1009  8D 04 D4          sta $d404
//   100C  60         done:  rts
std::vector<std::uint8_t> makeGoesSilentPsid(std::uint8_t soundCalls)
{
    static constexpr std::uint8_t play[] = {0xC6, 0xFC, 0xD0, 0x05, 0xA9, 0x00, 0x8D, 0x04, 0xD4, 0x60};
    const PokeWrite init[] = {
        {0x00FC, soundCalls}, {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D},
        {0xD405, 0x00},       {0xD406, 0xF0}, {0xD404, 0x21},
    };
    PsidOptions options;
    options.init = init;
    options.play = play;
    options.name = "Goes Silent";
    return makePsid(options);
}

// The other way round: silent (the volume set, which clicks on a 6581) until the play
// routine starts the saw tone after `silentCalls` calls.
std::vector<std::uint8_t> makeStartsSilentPsid(std::uint8_t silentCalls)
{
    static constexpr std::uint8_t play[] = {0xC6, 0xFC, 0xD0, 0x05, 0xA9, 0x21, 0x8D, 0x04, 0xD4, 0x60};
    const PokeWrite init[] = {
        {0x00FC, silentCalls}, {0xD418, 0x0F}, {0xD400, 0x45},
        {0xD401, 0x1D},        {0xD405, 0x00}, {0xD406, 0xF0},
    };
    PsidOptions options;
    options.init = init;
    options.play = play;
    options.name = "Starts Silent";
    return makePsid(options);
}

SongEndOptions endAfter(std::uint32_t defaultMs, std::uint32_t silenceSeconds = 0,
                        std::uint32_t fadeMs = 0)
{
    SongEndOptions options;
    options.defaultLengthMs = defaultMs;
    options.silenceSeconds = silenceSeconds;
    options.fadeOutMs = fadeMs;
    options.playForever = false;
    return options;
}

// What a subtune that ends at `endFrame`, fading out over fadeFrames, sounds like.
std::vector<float> faded(std::vector<float> frames, std::size_t endFrame, std::size_t fadeFrames)
{
    frames.resize(endFrame * 2);
    for (std::size_t i = 0; i < endFrame; ++i) {
        const float gain = fadeOutGain(endFrame - i, fadeFrames);
        frames[i * 2] *= gain;
        frames[i * 2 + 1] *= gain;
    }
    return frames;
}

TEST_CASE("Player ends each subtune at its length, plays the next, and stops after the last")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(1000));
    player.load(data);
    REQUIRE(waitUntilIdle(player, patience));
    {
        const PlayerSnapshot& s = player.snapshot();
        CHECK(s.lengthMs == 1000);
        CHECK(s.lengthSource == LengthSource::Default);
        REQUIRE(s.lengths);
        CHECK(s.lengths->size() == 3);
        CHECK(s.songEnd == endAfter(1000));
    }
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;

    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Stopped && !s.busy;
    }, patience));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.subtune == 3);
    CHECK(s.songsEnded == 3);
    CHECK(s.lastEnd == SongEndReason::Length);
    CHECK(rig.output.paused());
    CHECK_FALSE(rig.output.held());
    CHECK(s.errorCount == 0);

    // Each subtune for exactly its second, ending with a 5 ms ramp, and the next from its
    // first frame right after.
    const auto frames = sink.frames();
    REQUIRE(frames.size() / 2 >= 3 * rate);
    const std::size_t ramp = rate * 5 / 1000;
    for (std::uint32_t subtune = 1; subtune <= 3; ++subtune) {
        CAPTURE(subtune);
        const auto expected = faded(referenceRender(data, resid(), subtune, delay, rate), rate, ramp);
        CHECK(firstDifference(slice(frames, (subtune - 1) * rate, rate), expected) == -1);
    }

    // Play starts the last subtune again.
    player.play();
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& snap) { return snap.positionMs > 200; }, patience));
    CHECK(player.snapshot().subtune == 3);
}

TEST_CASE("Player stops after any subtune when subtunes don't advance (a playlist entry)")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    SongEndOptions options = endAfter(500);
    options.advanceSubtunes = false;
    player.setEngineSettings(resid());
    player.setSongEnd(options);
    player.load(makeSweepPsid(), "sweep.sid", 2);
    REQUIRE(waitUntilIdle(player, patience));
    CHECK(player.snapshot().endStops == 0);

    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Stopped && !s.busy;
    }, patience));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.subtune == 2); // not on to 3
    CHECK(s.songsEnded == 1);
    CHECK(s.endStops == 1);
    CHECK(rig.output.paused());

    // A load plays again, as a playlist's next entry does.
    player.load(makeSweepPsid(), "sweep.sid", 3);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& snap) {
        return snap.state == PlayState::Playing && snap.subtune == 3 && snap.positionMs > 100;
    }, patience));
}

TEST_CASE("Player stays stopped after a song end when the next load fails (#562)")
{
    // A playlist's next entry that doesn't load, asked for as soon as the end is seen (as
    // the app does): the ended tune mustn't start again from its start, which looked as if
    // it played, so the playlist didn't go on.
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    SongEndOptions options = endAfter(500);
    options.advanceSubtunes = false;
    player.setEngineSettings(resid());
    player.setSongEnd(options);
    player.load(makeSweepPsid(), "sweep.sid", 2);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.endStops == 1; }, patience));

    const std::vector<std::uint8_t> junk(500, 0x42);
    player.load(junk, "junk.sid");
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.failedLoads == 1 && !s.busy;
    }, patience));
    // Long enough for a restarted subtune to show.
    std::this_thread::sleep_for(300ms);
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.errorCount == 1);
    CHECK(s.state == PlayState::Stopped);
    CHECK(rig.output.paused());
    CHECK_FALSE(rig.output.held());
    REQUIRE(s.tune);
    CHECK(s.subtune == 2);
    CHECK(s.songsEnded == 1); // it didn't play to its end again
}

TEST_CASE("Player takes lengths from the lookup, and the default where it has none")
{
    std::mutex mutex;
    std::vector<std::string> asked;
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setSongLengthLookup([&](std::string_view md5, std::uint32_t subtune) -> std::optional<std::uint32_t> {
        std::lock_guard lock(mutex);
        asked.push_back(std::string(md5) + "/" + std::to_string(subtune));
        return subtune == 1 ? std::optional<std::uint32_t>(1500) : std::nullopt;
    });
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(60'000));
    player.load(data);
    REQUIRE(waitUntilIdle(player, patience));

    const std::string md5 = player.snapshot().tune->md5;
    {
        std::lock_guard lock(mutex);
        CHECK(asked == std::vector<std::string>{md5 + "/1", md5 + "/2", md5 + "/3"});
    }
    const auto lengths = player.snapshot().lengths;
    REQUIRE(lengths);
    CHECK(*lengths == std::vector<SubtuneLength>{{1500, LengthSource::Songlengths},
                                                 {60'000, LengthSource::Default},
                                                 {60'000, LengthSource::Default}});
    CHECK(player.snapshot().lengthMs == 1500);
    CHECK(player.snapshot().lengthSource == LengthSource::Songlengths);

    // Ends at 1.5 s: the next subtune, with the default length.
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2; }, patience));
    CHECK(player.snapshot().lengthMs == 60'000);
    CHECK(player.snapshot().lengthSource == LengthSource::Default);
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const std::size_t end = rate * 3 / 2;
    const auto expected = faded(referenceRender(data, resid(), 1, delay, end), end, rate * 5 / 1000);
    REQUIRE(sink.waitForFrames(end + rate / 10));
    CHECK(firstDifference(slice(sink.frames(), 0, end), expected) == -1);

    // A new database: looked up again, for what's loaded too.
    player.setSongLengthLookup([](std::string_view, std::uint32_t) { return std::optional<std::uint32_t>(4000); });
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.lengthMs == 4000 && s.lengthSource == LengthSource::Songlengths;
    }, patience));
}

TEST_CASE("Player fades out over the end, over a quarter of the length at most")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid(1);
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(1000, 0, 400));
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.songsEnded == 1 && s.state == PlayState::Stopped && !s.busy;
    }, patience));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    // 400 ms asked for, but the subtune is 1 s long: a quarter of it.
    const auto expected = faded(referenceRender(data, resid(), 1, delay, rate), rate, rate * 250 / 1000);
    const auto frames = sink.frames();
    REQUIRE(frames.size() / 2 >= rate);
    CHECK(firstDifference(slice(frames, 0, rate), expected) == -1);
    // Halfway through the fade, a quarter of the level.
    CHECK(fadeOutGain(rate * 200 / 1000, rate * 400 / 1000) == doctest::Approx(0.25f));
}

// Where a change's fade ended subtune 1 in `frames`: the end frame for which they are the
// reference faded over fadeFrames, found near where they first differ from it.
std::optional<std::size_t> changeEndIn(const std::vector<float>& frames, const std::vector<float>& reference,
                                       std::size_t fadeFrames)
{
    const std::size_t count = std::min(frames.size(), reference.size()) / 2;
    const long differs = firstDifference(slice(frames, 0, count), slice(reference, 0, count));
    if (differs < 0) {
        return std::nullopt;
    }
    for (std::size_t end = static_cast<std::size_t>(differs) + fadeFrames - 3;
         end <= static_cast<std::size_t>(differs) + fadeFrames + 3; ++end) {
        if (end * 2 <= frames.size() && firstDifference(slice(frames, 0, end), faded(reference, end, fadeFrames)) == -1) {
            return end;
        }
    }
    return std::nullopt;
}

TEST_CASE("Player fades out before a change the user asks for, and then makes it")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    SongEndOptions options = endAfter(10000);
    options.changeFadeMs = 300;
    player.setEngineSettings(resid());
    player.setSongEnd(options);
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Playing && s.tuneHeard && s.positionMs > 300;
    }, patience));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;

    player.selectSubtune(2);
    // Subtune 1 plays on while it fades, and the snapshot says what's coming.
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.changeFade; }, patience));
    CHECK(player.snapshot().subtune == 1);
    CHECK(player.snapshot().fadeMs == 300);
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.subtune == 2 && s.tuneHeard && s.positionMs > 300;
    }, patience));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.songsEnded == 0); // a change, not an end: a playlist doesn't move on
    CHECK_FALSE(s.changeFade);
    CHECK(s.errorCount == 0);

    // Subtune 1 as it renders, faded out over 300 ms, then subtune 2 from its first frame.
    const std::size_t fadeFrames = rate * 300 / 1000;
    const auto frames = sink.frames();
    const auto end = changeEndIn(frames, referenceRender(data, resid(), 1, delay, rate), fadeFrames);
    REQUIRE(end);
    CHECK(*end >= rate * 300 / 1000 + fadeFrames); // it played on after asking, then faded
    const auto second = referenceRender(data, resid(), 2, delay, rate);
    REQUIRE(frames.size() / 2 >= *end + rate / 4);
    CHECK(firstDifference(slice(frames, *end, rate / 4), slice(second, 0, rate / 4)) == -1);
}

TEST_CASE("Player's change within the subtune's own fade goes on down from where it is")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid(1);
    // A 2 s subtune fading over its last 500 ms; the change asks for 300 ms more.
    SongEndOptions options = endAfter(2000, 0, 500);
    options.changeFadeMs = 300;
    player.setEngineSettings(resid());
    player.setSongEnd(options);
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Playing && s.tuneHeard && s.positionMs > 1450;
    }, patience));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    player.stop();
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return rig.output.paused() && !s.busy; },
                            patience));
    CHECK(player.snapshot().songsEnded == 0);

    // The gain (output over the unfaded render) never rises again on its way down.
    const auto reference = referenceRender(data, resid(), 1, delay, rate);
    const auto frames = sink.frames();
    const std::size_t from = rate * 1500 / 1000;
    const std::size_t to = std::min({frames.size(), reference.size()}) / 2;
    float last = 1.0f;
    std::size_t rises = 0;
    std::size_t silentAt = to;
    for (std::size_t i = from; i < to; ++i) {
        const float ref = reference[i * 2];
        if (std::abs(ref) < 0.02f) {
            continue; // near a zero crossing the ratio says little
        }
        const float gain = frames[i * 2] / ref;
        if (gain > last + 1e-3f) {
            ++rises;
        }
        last = std::min(last, gain);
        if (gain < 1e-4f && silentAt == to) {
            silentAt = i;
        }
    }
    CHECK(rises == 0);
    // Silent before the subtune's own end at 2 s: the change's fade ended it.
    CHECK(silentAt < rate * 2000 / 1000);
}

// Where `pattern` (a run of reference frames) first appears in `frames`, as a frame index.
std::optional<std::size_t> findFrames(const std::vector<float>& frames, const std::vector<float>& pattern)
{
    if (pattern.empty() || frames.size() < pattern.size()) {
        return std::nullopt;
    }
    for (std::size_t at = 0; at + pattern.size() <= frames.size(); at += 2) {
        if (std::equal(pattern.begin(), pattern.end(), frames.begin() + static_cast<std::ptrdiff_t>(at))) {
            return at / 2;
        }
    }
    return std::nullopt;
}

TEST_CASE("Player's end fade after a new fade time and a seek back is the new one, at the end")
{
    // A user report (2026-10-28): the fade set to 2 s, then a seek to 15-20 s before the
    // end gave a longer fade that started well before it.
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0, 48000 * 40);
    Player& player = *rig.player;
    const auto data = makeSweepPsid(1);
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(20000, 0, 3000));
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Playing && s.tuneHeard && s.positionMs > 1000;
    }, patience));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    player.setSongEnd(endAfter(20000, 0, 2000));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.fadeMs == 2000; }, patience));
    CHECK(player.snapshot().fadeStartMs == 18000);
    player.seek(4000);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.songsEnded == 1 && s.state == PlayState::Stopped && !s.busy;
    }, patience));

    // From the seek on, the subtune as it renders, faded over its last 2 s exactly.
    const std::size_t endFrame = rate * 20;
    const std::size_t seekFrame = rate * 4;
    const auto expected = faded(referenceRender(data, resid(), 1, delay, endFrame), endFrame, rate * 2);
    const auto frames = sink.frames();
    const auto at = findFrames(frames, slice(expected, seekFrame, 64));
    REQUIRE(at);
    REQUIRE(frames.size() / 2 >= *at + (endFrame - seekFrame));
    CHECK(firstDifference(slice(frames, *at, endFrame - seekFrame), slice(expected, seekFrame, endFrame - seekFrame)) == -1);
}

TEST_CASE("Player fades out before Stop; Play during the fade starts the subtune again")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    SongEndOptions options = endAfter(10000);
    options.changeFadeMs = 300;
    player.setEngineSettings(resid());
    player.setSongEnd(options);
    player.load(makeSweepPsid());
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Playing && s.tuneHeard && s.positionMs > 300;
    }, patience));

    player.stop();
    CHECK(player.snapshot().state == PlayState::Stopped);
    CHECK_FALSE(rig.output.paused()); // heard to the end of the fade
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
        return rig.output.paused() && !s.busy;
    }, patience));
    CHECK(player.snapshot().songsEnded == 0);
    CHECK(player.snapshot().state == PlayState::Stopped);

    // Again, but Play before the fade is done: from the start, playing.
    player.play();
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Playing && s.positionMs > 300;
    }, patience));
    player.stop();
    player.play();
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return !s.busy && s.tuneHeard && s.positionMs > 50 && s.positionMs < 1000;
    }, patience));
    CHECK(player.snapshot().state == PlayState::Playing);
    CHECK_FALSE(rig.output.paused());
}

TEST_CASE("Player plays forever when asked, and ends at once when that's turned off late")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    SongEndOptions forever = endAfter(1000, 1);
    forever.playForever = true;
    player.setSongEnd(forever);
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 2000; }, patience));
    CHECK(player.snapshot().subtune == 1);
    CHECK(player.snapshot().songsEnded == 0);
    CHECK(player.snapshot().lengthMs == 1000); // still what it would end at

    player.setSongEnd(endAfter(1000, 1));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2; }, patience));
    CHECK(player.snapshot().songsEnded == 1);
    CHECK(player.snapshot().errorCount == 0);
}

TEST_CASE("Player lets an ending subtune go on when its end moves later")
{
    // The render thread has reached the end, but the device hasn't played it yet (it's
    // stopped here): play forever turned on now lets the tune go on, uninterrupted.
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(1000));
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs >= 900; }, patience));
    sink.setRunning(false);
    std::this_thread::sleep_for(100ms); // it renders up to the end meanwhile
    SongEndOptions forever = endAfter(1000);
    forever.playForever = true;
    player.setSongEnd(forever);
    std::this_thread::sleep_for(50ms);
    sink.setRunning(true);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs >= 1500; }, patience));
    CHECK(player.snapshot().subtune == 1);
    CHECK(player.snapshot().songsEnded == 0);

    // Past the end, the tune as it goes on.
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const auto reference = referenceRender(data, resid(), 1, delay, rate * 3 / 2);
    const auto frames = sink.frames();
    REQUIRE(frames.size() / 2 >= rate * 3 / 2);
    CHECK(firstDifference(slice(frames, rate, rate / 2), slice(reference, rate, rate / 2)) == -1);
}

TEST_CASE("Player ends a subtune of unknown length on silence, not one of known length")
{
    std::atomic<bool> known{false};
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeGoesSilentPsid(25); // silent half a second in
    player.setEngineSettings(resid());
    player.setSongLengthLookup([&known](std::string_view, std::uint32_t) {
        return known ? std::optional<std::uint32_t>(3000) : std::nullopt;
    });
    player.setSongEnd(endAfter(20'000, 1));
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.songsEnded == 1 && s.state == PlayState::Stopped && !s.busy;
    }, patience));
    CHECK(player.snapshot().lastEnd == SongEndReason::Silence);
    // 0.5 s of sound, the release and the output settling (0.2 s here), and 1 s of silence;
    // then, stopped, the start again.
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const auto start = referenceRender(data, resid(), 1, delay, 2400);
    const auto stopped = test::find(sink.frames(), start, rate);
    REQUIRE(stopped);
    MESSAGE("ended on silence after " << static_cast<double>(*stopped) / rate << " s");
    CHECK(*stopped >= rate * 3 / 2);
    CHECK(*stopped < rate * 2);

    // With a known length the silence plays on to it.
    known = true;
    const std::size_t before = sink.framesRead();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.songsEnded == 2 && s.state == PlayState::Stopped && !s.busy;
    }, patience));
    CHECK(player.snapshot().lastEnd == SongEndReason::Length);
    CHECK(sink.framesRead() - before >= rate * 5 / 2);
}

TEST_CASE("Player doesn't end a tune that starts silent before it has made a sound")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeStartsSilentPsid(100); // 2 s of silence first
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(20'000, 1));
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 3500; }, patience));
    CHECK(player.snapshot().songsEnded == 0);
    CHECK(player.snapshot().subtune == 1);
    CHECK(player.snapshot().state == PlayState::Playing);
}

TEST_CASE("Player seeking past the end ends the subtune")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.setSongEnd(endAfter(2000));
    player.load(data);
    REQUIRE(waitUntilIdle(player, patience));
    player.seek(2500);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2 && !s.busy; }, patience));
    CHECK(player.snapshot().songsEnded == 1);
    CHECK(player.snapshot().positionMs < 1000);
    CHECK_FALSE(rig.output.held());

    // Far past it: at once, without emulating the ten minutes (tens of seconds even in
    // Release) up to there first.
    const auto start = std::chrono::steady_clock::now();
    player.seek(10 * 60 * 1000);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 3 && !s.busy; }, patience));
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(8));
    CHECK(player.snapshot().songsEnded == 2);
    CHECK(player.snapshot().lastEnd == SongEndReason::Length);

    // Past the last subtune's end: stopped, as after playing to it.
    player.seek(10 * 60 * 1000);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.state == PlayState::Stopped && !s.busy;
    }, patience));
    CHECK(player.snapshot().songsEnded == 3);
    CHECK(player.snapshot().subtune == 3);
}

} // namespace
} // namespace flipsid
