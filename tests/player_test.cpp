// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/player end to end: the worker and render threads playing the hand-made tunes into
// an AudioOutput on miniaudio's null backend. Most tests don't start the device and read
// the ring themselves through a RingSink, which keeps every frame, so the output can be
// compared sample by sample with reference renders. Classic reSID is deterministic, so
// those comparisons are exact; reSIDfp's use thresholds (DESIGN §2.4).

#include "fixtures/player_fixture.h"
#include "fixtures/player_rig.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/log/log.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;
using namespace std::chrono_literals;

TEST_CASE("Player plays a tune from memory into the ring")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    const auto data = makeSweepPsid();
    Player& player = *rig.player;

    CHECK(player.snapshot().state == PlayState::Empty);
    player.setEngineSettings(resid());
    player.load(data, "sweep.sid");
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(rate));

    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.state == PlayState::Playing);
    REQUIRE(s.tune);
    CHECK(s.tune->title == "Sweep");
    CHECK(s.tune->author == "flipSID tests");
    CHECK(s.tune->path == "sweep.sid");
    CHECK(s.tune->subtunes == 3);
    CHECK(s.tune->startSubtune == 1);
    CHECK(s.tune->md5.size() == 32);
    CHECK(s.tune->format == "PlaySID one-file format (PSID)");
    CHECK(s.tune->formatVersion == 2);
    CHECK(s.tune->chips[0] == TuneInfo::Chip::Mos6581);
    CHECK(s.tune->clock == TuneInfo::Clock::Pal);
    CHECK(s.subtune == 1);
    CHECK(s.engine.sound.engine() == Engine::ReSid);
    CHECK(s.chips[0] == ChipModel::Mos6581);
    CHECK(s.sampleRate == rate);
    CHECK(s.lastError.empty());
    // Published a few times a second.
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& snap) { return snap.renderLoad > 0.0f; }));
    if (realtimeChecks()) {
        CHECK(player.snapshot().renderLoad < 1.0f);
    } else {
        MESSAGE("render load " << player.snapshot().renderLoad);
    }

    // Exactly what a session of its own renders, from the first frame on.
    const auto frames = sink.frames();
    const auto reference = referenceRender(data, resid(), 1, s.tune->powerOnDelay, rate);
    CHECK(firstDifference(slice(frames, 0, rate), reference) == -1);
    CHECK(acRms(toShorts(frames, rate / 10, rate / 2)) > 1000.0);
}

TEST_CASE("Player's position follows what the device has read")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    const auto data = makeSweepPsid();
    Player& player = *rig.player;
    player.load(data);
    REQUIRE(sink.waitForFrames(rate));

    sink.setRunning(false);
    std::this_thread::sleep_for(100ms); // let a period in flight finish
    const std::size_t read = sink.framesRead();
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.positionFrames + s.outputLatencyFrames == read);
    CHECK(s.positionMs == s.positionFrames * 1000 / rate);
    CHECK(s.bufferedFrames > 0);
    CHECK(s.bufferedFrames <= rate * 150 / 1000);
}

TEST_CASE("Player says whether what's heard is the loaded tune")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    CHECK_FALSE(player.snapshot().tuneHeard);
    player.load(data, "a.sid");
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.tuneHeard; }));
    CHECK(player.snapshot().tune->path == "a.sid");

    // The next tune is loaded, but the device hasn't got to it: what's heard (the chips,
    // the clock) is still the last tune's.
    sink.setRunning(false);
    std::this_thread::sleep_for(100ms); // let a period in flight finish
    player.load(data, "b.sid");
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.tune && s.tune->path == "b.sid"; }));
    CHECK_FALSE(player.snapshot().tuneHeard);
    CHECK(player.snapshot().sidCount == 1);
    sink.setRunning(true);
    CHECK(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.tuneHeard; }));

    // A subtune of the same tune is the same tune.
    player.selectSubtune(2);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2; }));
    CHECK(player.snapshot().tuneHeard);
}

TEST_CASE("Player reports a bad tune and stays usable")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;

    SUBCASE("garbage")
    {
        const std::vector<std::uint8_t> junk(500, 0x42);
        player.load(junk, "junk.sid");
    }
    SUBCASE("a missing file")
    {
        player.load("/nonexistent/flipsid/nothing.sid");
    }
    SUBCASE("a MUS tune whose name has no dot (libsidplayfp throws)")
    {
        player.load(musTuneData, "MUSTUNE");
    }
    REQUIRE(waitUntilIdle(player));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.state == PlayState::Empty);
    CHECK(s.errorCount == 1);
    CHECK_FALSE(s.lastError.empty());
    CHECK_FALSE(s.tune);
    CHECK_FALSE(rig.output.held()); // the failed load let go of the output

    // Still plays the next one.
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(player.snapshot().tune);

    // And a bad one now keeps the good one playing.
    const std::vector<std::uint8_t> junk(500, 0x42);
    player.load(junk, "junk.sid");
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().errorCount == 2);
    CHECK(player.snapshot().failedLoads == 2);
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(player.snapshot().tune);
    CHECK(player.snapshot().tune->title == "Sweep");
    const std::size_t before = sink.framesRead();
    CHECK(sink.waitForFrames(before + rate / 4));
}

TEST_CASE("Player leaves a paused or stopped tune so when a load fails (#562)")
{
    // load() unpauses the output for the new tune; a failed one mustn't let the old tune
    // play on from there, as if it played.
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 300; }));

    PlayState expected = PlayState::Stopped;
    SUBCASE("stopped")
    {
        player.stop();
    }
    SUBCASE("paused")
    {
        player.pause();
        expected = PlayState::Paused;
    }
    REQUIRE(waitUntilIdle(player));
    std::this_thread::sleep_for(50ms);
    const std::uint64_t at = player.snapshot().positionFrames;

    const std::vector<std::uint8_t> junk(500, 0x42);
    player.load(junk, "junk.sid");
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.failedLoads == 1 && !s.busy; }));
    std::this_thread::sleep_for(200ms);
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.errorCount == 1);
    CHECK(s.state == expected);
    CHECK(rig.output.paused());
    CHECK_FALSE(rig.output.held());
    REQUIRE(s.tune);
    CHECK(s.tune->title == "Sweep");
    CHECK(s.positionFrames == at);

    // And play goes on from there.
    player.play();
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) { return snap.positionFrames > at + rate / 10; }));
}

TEST_CASE("Player pause stops consuming at once, play resumes")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 200; }));

    player.pause();
    CHECK(player.snapshot().state == PlayState::Paused);
    std::this_thread::sleep_for(50ms); // the fade-out and a period in flight
    const std::uint64_t played = rig.output.stats().framesPlayed;
    const std::uint64_t position = player.snapshot().positionFrames;
    std::this_thread::sleep_for(150ms);
    CHECK(rig.output.stats().framesPlayed == played);
    CHECK(player.snapshot().positionFrames == position);

    player.play();
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
        return s.positionFrames > position + rate / 10;
    }));
    checkNoUnderruns(rig.output, 0);
}

TEST_CASE("Player resumes without underruns after a long pause or stop")
{
    // Paused, the render thread backs off to sleeping a quarter of a second at a time.
    // Play has to cut that short: the ring holds only 150 ms.
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 200; }));

    for (const bool stop : {false, true}) {
        CAPTURE(stop);
        if (stop) {
            player.stop();
            REQUIRE(waitUntilIdle(player));
        } else {
            player.pause();
        }
        std::this_thread::sleep_for(800ms);
        const std::uint32_t underruns = rig.output.stats().underrunEvents;
        const std::uint64_t position = player.snapshot().positionFrames;
        player.play();
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
            return s.positionFrames > position + rate * 4 / 10;
        }));
        checkNoUnderruns(rig.output, underruns);
    }
}

TEST_CASE("Player stop goes back to the start, paused")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 300; }));

    player.stop();
    CHECK(player.snapshot().state == PlayState::Stopped);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionFrames == 0; }));
    std::this_thread::sleep_for(100ms);
    CHECK(player.snapshot().positionFrames == 0);
    CHECK(player.snapshot().state == PlayState::Stopped);
    // Stopped, the render thread still prefills the ring, so play starts at once.
    CHECK(player.snapshot().bufferedFrames > rate / 20);

    player.play();
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 100; }));
    checkNoUnderruns(rig.output, 0);
}

TEST_CASE("Player doesn't call a stopped tune playing while the next one loads")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data, "a.sid");
    REQUIRE(waitUntilIdle(player));
    player.stop();
    REQUIRE(waitUntilIdle(player));
    REQUIRE(player.snapshot().state == PlayState::Stopped);

    // Every snapshot until b.sid plays: "Playing" only ever with b.sid.
    player.load(data, "b.sid");
    bool oldTunePlaying = false;
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
        const bool b = s.tune && s.tune->path == "b.sid";
        oldTunePlaying = oldTunePlaying || (s.state == PlayState::Playing && !b);
        return b && s.state == PlayState::Playing;
    }));
    CHECK_FALSE(oldTunePlaying);
}

TEST_CASE("Player switches subtunes")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.load(data, "sweep.sid", 2);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2; }));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;

    for (const std::uint32_t subtune : {3u, 1u}) {
        CAPTURE(subtune);
        player.selectSubtune(subtune);
        REQUIRE(waitUntilIdle(player));
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.subtune == subtune; }));
        // The new subtune plays from its first frame.
        const auto reference = referenceRender(data, resid(), subtune, delay, rate / 2);
        const std::size_t from = sink.framesRead();
        REQUIRE(sink.waitForFrames(from + rate));
        const auto start = find(sink.frames(), slice(reference, 0, 2400));
        REQUIRE(start);
        CHECK(firstDifference(slice(sink.frames(), *start, rate / 2), reference) == -1);
        const double frequency = estimateFrequency(toShorts(sink.frames(), *start + 2400, 9600), rate);
        CHECK(frequency == doctest::Approx(sweepBaseFrequency(subtune)).epsilon(0.03));
    }

    // Out of range: next on the last or previous on the first does nothing.
    CHECK_FALSE(player.canStepSubtune(-1));
    CHECK(player.stepLimit(-1) == StepLimit::Subtunes);
    CHECK(player.canStepSubtune(1));
    player.previousSubtune();
    CHECK_FALSE(player.snapshot().busy);
    player.nextSubtune();
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2; }));
    player.nextSubtune();
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 3; }));
    CHECK_FALSE(player.canStepSubtune(1));
    CHECK(player.canStepSubtune(-1));
    player.nextSubtune();
    CHECK_FALSE(player.snapshot().busy);
    CHECK(player.snapshot().subtune == 3);
    CHECK(player.snapshot().errorCount == 0);
}

// #208: "Commando.3.sid" asks for subtune 3, and the worker checks it against the tune.
TEST_CASE("Player starts a requested subtune only when the tune has it")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid(3, 2); // subtunes 1-3, starting with 2

    struct Case {
        std::uint32_t subtune;
        SubtuneSource source;
        std::uint32_t plays;
        SubtuneRequest request; // TuneInfo's
        bool inRange;
    };
    const Case cases[] = {
        {3, SubtuneSource::FileName, 3, {3, SubtuneSource::FileName}, true},
        {4, SubtuneSource::FileName, 2, {4, SubtuneSource::FileName}, false},
        {0, SubtuneSource::FileName, 2, {0, SubtuneSource::FileName}, false}, // "a.0.sid"
        {1, SubtuneSource::Caller, 1, {1, SubtuneSource::Caller}, true},
        {9, SubtuneSource::Caller, 2, {9, SubtuneSource::Caller}, false},
        {0, SubtuneSource::Caller, 2, {0, SubtuneSource::None}, false}, // none asked for
        {3, SubtuneSource::None, 2, {0, SubtuneSource::None}, false},
    };
    std::uint32_t loads = 0;
    for (const Case& c : cases) {
        CAPTURE(c.subtune);
        CAPTURE(static_cast<int>(c.source));
        const std::string name = "sweep" + std::to_string(++loads) + ".sid";
        player.load(data, name, c.subtune, c.source);
        REQUIRE(waitUntilIdle(player));
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
            return s.tune && s.tune->path == name && s.tuneHeard;
        }));
        const PlayerSnapshot& s = player.snapshot();
        CHECK(s.subtune == c.plays);
        CHECK(s.tune->request.subtune == c.request.subtune);
        CHECK(s.tune->request.source == c.request.source);
        CHECK(s.tune->requestInRange() == c.inRange);
        CHECK(s.errorCount == 0);
    }
}

// Where the stream first leaves `reference` (the tune from its start): the flush of a seek.
std::size_t divergence(const std::vector<float>& frames, const std::vector<float>& reference)
{
    const std::size_t total = std::min(frames.size(), reference.size()) / 2;
    std::size_t i = 0;
    while (i < total && frames[i * 2] == reference[i * 2] && frames[i * 2 + 1] == reference[i * 2 + 1]) {
        ++i;
    }
    return i;
}

TEST_CASE("Player seek lands on the exact frame")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(rate / 4));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const std::size_t asked = sink.framesRead();

    player.seek(2000);
    CHECK(player.snapshot().busy);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionFrames >= 2 * rate; }));
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 2));

    const auto reference = referenceRender(data, resid(), 1, delay, 3 * rate);
    const auto frames = sink.frames();
    // Up to the flush: the start of the tune, uninterrupted (the sink ignores the hold, so
    // it also got what played while the worker was seeking).
    const std::size_t flush = divergence(frames, reference);
    CHECK(flush >= asked);
    // From there: the tune from exactly 2.000 s.
    REQUIRE(frames.size() / 2 >= flush + rate / 2);
    CHECK(firstDifference(slice(frames, flush, rate / 2), slice(reference, 2 * rate, rate / 2)) == -1);
}

TEST_CASE("Player seeks back and forth, and a newer seek takes over")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;

    // A burst like a dragged slider: only where it ends matters.
    for (const std::uint64_t ms : {3000u, 500u, 1200u, 2500u, 1500u}) {
        player.seek(ms);
    }
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.positionFrames >= 1500 * rate / 1000 && s.positionFrames < 2000 * rate / 1000;
    }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    const auto reference = referenceRender(data, resid(), 1, delay, 2 * rate);
    const auto frames = sink.frames();
    // A slow machine may finish some of the seeks before the next one arrives; the last
    // flush is the one that counts.
    const auto flush = findLast(frames, slice(reference, 1500 * rate / 1000, 2400));
    REQUIRE(flush);
    REQUIRE(frames.size() / 2 >= *flush + rate / 4);
    CHECK(firstDifference(slice(frames, *flush, rate / 4), slice(reference, 1500 * rate / 1000, rate / 4)) == -1);

    // Seeking while paused stays paused there.
    player.pause();
    player.seek(700);
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().state == PlayState::Paused);
    CHECK(player.snapshot().errorCount == 0);
}

// switchSinkSpeed (fixtures/player_fixture.h): the sink's speed where an engine switch
// has to catch up with playback.
constexpr std::size_t switchLeadIn = rate / 8;

// How long the player takes to finish a seek, from asking until it's not busy.
double timedSeek(Player& player, std::uint64_t ms)
{
    const auto start = std::chrono::steady_clock::now();
    player.seek(ms);
    REQUIRE(waitUntilIdle(player, 60s));
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

TEST_CASE("Player seeks forward from where it plays, and back from the start")
{
    // Forward seeks fast-forward the playing session, so they cost the distance; backward
    // ones start over from the subtune's start. Both land on the exact frame.
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0, rate * 40);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(rate / 4));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const auto reference = referenceRender(data, resid(), 1, delay, 8 * rate);

    // Where the stream shows `ms` into the tune after a seek there: the frames right
    // after the seek's flush, which is the last place the reference's frames at ms begin.
    const auto checkLanding = [&](std::uint64_t ms) {
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
            return s.positionFrames >= ms * rate / 1000;
        }));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
        const auto frames = sink.frames();
        const std::size_t at = static_cast<std::size_t>(ms * rate / 1000);
        const auto flush = findLast(frames, slice(reference, at, 2400));
        REQUIRE(flush);
        CHECK(firstDifference(slice(frames, *flush, rate / 4), slice(reference, at, rate / 4)) == -1);
    };

    const double toSix = timedSeek(player, 6000);
    checkLanding(6000);
    const double sixToSeven = timedSeek(player, 7000);
    checkLanding(7000);
    const double backToFive = timedSeek(player, 5000);
    checkLanding(5000);
    MESSAGE("seek 0:00.25 -> 0:06 " << toSix * 1000 << " ms, 0:06 -> 0:07 " << sixToSeven * 1000
                                    << " ms, back to 0:05 (from the start) " << backToFive * 1000 << " ms");
    // One second of emulation against five.
    if (realtimeChecks()) {
        CHECK(sixToSeven < backToFive / 2.0);
    }
    CHECK(player.snapshot().state == PlayState::Playing);
    CHECK(player.snapshot().errorCount == 0);
    CHECK_FALSE(rig.output.held());
}

TEST_CASE("Player switches engines seamlessly after a forward seek")
{
    // The seek hands the playing session a lineage of its own; an engine switch after it
    // must still line up with it, frame for frame.
    Rig rig;
    RingSink sink(rig.output.ring(), switchSinkSpeed);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    const EngineSettings before = resid();
    EngineSettings after = resid();
    after.chip = ChipModel::Mos8580;
    player.setEngineSettings(before);
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    REQUIRE(sink.waitForFrames(switchLeadIn));

    player.seek(2000);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionFrames >= 2 * rate; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + switchLeadIn));
    player.setEngineSettings(after);
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.engine == after && !s.busy; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + switchLeadIn, 30s));

    const auto frames = sink.frames();
    const std::size_t total = frames.size() / 2;
    const std::size_t seekFrame = 2 * rate;
    const auto old = referenceRender(data, before, 1, delay, seekFrame + total);
    const auto fresh = referenceRender(data, after, 1, delay, seekFrame + total);
    // The stream from the seek's flush on is the tune from exactly 2 s on.
    const auto flush = findLast(frames, slice(old, seekFrame, 2400));
    REQUIRE(flush);
    const auto timeline = [&](std::size_t streamFrame) { return streamFrame - *flush + seekFrame; };
    std::size_t swap = *flush;
    while (swap < total && frames[swap * 2] == old[timeline(swap) * 2] &&
           frames[swap * 2 + 1] == old[timeline(swap) * 2 + 1]) {
        ++swap;
    }
    MESSAGE("seek flush at stream frame " << *flush << ", engine switch heard from " << swap);
    const std::size_t fade = rate * 10 / 1000;
    REQUIRE(swap > *flush);
    REQUIRE(swap + fade + rate / 10 < total);
    // An equal-gain fade from the old chip to the new one at the same timeline frame...
    for (std::size_t i = 0; i < fade; ++i) {
        const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(fade);
        const double expected = old[timeline(swap + i) * 2] * (1.0 - t) + fresh[timeline(swap + i) * 2] * t;
        REQUIRE(frames[(swap + i) * 2] == doctest::Approx(expected).epsilon(1e-5));
    }
    // ...and then the new chip exactly as if it had played from the start.
    const std::size_t after_ = swap + fade;
    CHECK(firstDifference(slice(frames, after_, total - after_),
                          slice(fresh, timeline(after_), total - after_)) == -1);
    CHECK(player.snapshot().errorCount == 0);
}

TEST_CASE("Player brings the tune back when a load cuts a forward seek short and fails")
{
    // A forward seek takes the playing session off the render thread; a failed load that
    // interrupts it must not leave nothing playing.
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid()); // the faster to catch up with
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 200; }));

    // (A load queued behind the seek would make the seek moot before it starts.) Far
    // enough to be still on its way when the load comes; sanitizer builds emulate slower
    // than real time.
    const std::uint64_t target = sanitizedBuild ? 4000 : 30'000;
    player.seek(target);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.activity == PlayerActivity::Seeking;
    }));
    player.load("/nonexistent/flipsid/nothing.sid");
    REQUIRE(waitUntilIdle(player, 60s));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.errorCount == 1);
    CHECK(s.state == PlayState::Playing);
    REQUIRE(s.tune);
    CHECK(s.tune->title == "Sweep");
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) { return snap.positionMs >= target; }));
    CHECK(player.snapshot().positionMs < target + 2000);
    CHECK_FALSE(rig.output.held());
}

TEST_CASE("Player stops when the tune fails during a forward seek")
{
    // Jams 2 s in: a seek past that fails while fast-forwarding what played, which is
    // gone then, so the player stops as after a jam while playing.
    static constexpr PokeWrite jamLaterInit[] = {
        {0x00FC, 100}, {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D},
        {0xD405, 0x00}, {0xD406, 0xF0}, {0xD404, 0x21},
    };
    PsidOptions options;
    options.init = jamLaterInit;
    options.play = jamPlay;
    const auto data = makePsid(options);
    Rig rig;
    RingSink sink(rig.output.ring(), 1.0);
    Player& player = *rig.player;
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(rate / 4));

    player.seek(5000);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.errorCount >= 1 && s.state == PlayState::Stopped && !s.busy;
    }));
    CHECK(player.snapshot().errorCount == 1);
    CHECK(player.snapshot().lastError.find("while seeking") != std::string::npos);
    CHECK_FALSE(rig.output.held());
}

// The engine switch continues the stream without a flush: the frames up to the swap are
// the old engine's, sample for sample from the start, and after the crossfade the new
// engine's, as if it had played from the start.
TEST_CASE("Player switches engines at the same position without a gap")
{
    Rig rig;
    RingSink sink(rig.output.ring(), switchSinkSpeed);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    const EngineSettings before = resid();
    EngineSettings after = resid();
    // See Renderer::beginCrossfade() for which fade goes with which change.
    bool equalPower = false;
    SUBCASE("another chip: an equal-gain fade")
    {
        after.chip = ChipModel::Mos8580;
    }
    SUBCASE("another sampling method: an equal-power fade")
    {
        after.sound.sampling = Sampling::Interpolate;
        equalPower = true;
    }

    player.setEngineSettings(before);
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    REQUIRE(sink.waitForFrames(switchLeadIn));
    const std::size_t asked = sink.framesRead();

    player.setEngineSettings(after);
    CHECK(player.snapshot().requestedEngine == after);
    CHECK(player.snapshot().switchingEngine);
    // The audible position never goes back while it switches.
    std::uint64_t last = 0;
    bool monotonic = true;
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) {
        monotonic = monotonic && s.positionFrames >= last;
        last = s.positionFrames;
        return s.engine == after && !s.busy;
    }));
    CHECK(monotonic);
    CHECK_FALSE(player.snapshot().switchingEngine);
    REQUIRE(sink.waitForFrames(sink.framesRead() + switchLeadIn, 30s));

    const auto frames = sink.frames();
    const std::size_t total = frames.size() / 2;
    const auto old = referenceRender(data, before, 1, delay, total);
    const auto fresh = referenceRender(data, after, 1, delay, total);
    std::size_t swap = 0;
    while (swap < total && frames[swap * 2] == old[swap * 2] && frames[swap * 2 + 1] == old[swap * 2 + 1]) {
        ++swap;
    }
    MESSAGE("switch asked at frame " << asked << ", heard from frame " << swap);
    CHECK(swap > asked);
    // Typically 0.3 to 0.8 s of stream in Debug; the bound only catches a switch that
    // never really happened, and leaves room for a busy machine.
    CHECK(swap < asked + 4 * rate);

    // A 10 ms fade from the one to the other.
    const std::size_t fade = static_cast<std::size_t>(rate * 10 / 1000);
    REQUIRE(swap + fade + rate / 10 < total);
    for (std::size_t i = 0; i < fade; ++i) {
        const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(fade);
        const double halfPi = 1.5707963267948966;
        const double gainOld = equalPower ? std::cos(t * halfPi) : 1.0 - t;
        const double gainNew = equalPower ? std::sin(t * halfPi) : t;
        const double expected = old[(swap + i) * 2] * gainOld + fresh[(swap + i) * 2] * gainNew;
        REQUIRE(frames[(swap + i) * 2] == doctest::Approx(expected).epsilon(1e-5));
    }
    CHECK(firstDifference(slice(frames, swap + fade, total - swap - fade), slice(fresh, swap + fade, total - swap - fade)) == -1);
    CHECK(player.snapshot().errorCount == 0);
}

// reSIDfp doesn't render the same twice, even within one process: every chip draws dither
// noise from a table shared by all of them (tests/sanitizers/tsan.supp). Hence a tolerance.
std::size_t firstAway(const std::vector<float>& frames, const std::vector<float>& reference,
                      std::size_t from, float tolerance)
{
    const std::size_t total = std::min(frames.size(), reference.size()) / 2;
    std::size_t i = from;
    while (i < total && std::abs(frames[i * 2] - reference[i * 2]) <= tolerance &&
           std::abs(frames[i * 2 + 1] - reference[i * 2 + 1]) <= tolerance) {
        ++i;
    }
    return i;
}

TEST_CASE("Player switches between reSIDfp and reSID")
{
    Rig rig;
    RingSink sink(rig.output.ring(), switchSinkSpeed);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    const EngineSettings fp;
    player.load(data); // reSIDfp, the default
    REQUIRE(waitUntilIdle(player));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    REQUIRE(sink.waitForFrames(switchLeadIn));

    player.setEngineSettings(resid());
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.engine.sound.engine() == Engine::ReSid && !s.busy;
    }, 30s));
    REQUIRE(sink.waitForFrames(sink.framesRead() + switchLeadIn, 30s));
    player.setEngineSettings(fp);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.engine.sound.engine() == Engine::ReSidFp && !s.busy;
    }, 30s));
    // Switching to what's already playing does nothing.
    player.setEngineSettings(fp);
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().errorCount == 0);
    REQUIRE(sink.waitForFrames(sink.framesRead() + switchLeadIn, 30s));

    // One timeline all along, no flush: reSIDfp from the start, then after a fade reSID,
    // then reSIDfp again. Each new engine continues at the same emulated time, which isn't
    // the same frame count: reSIDfp's resampler makes 0.022 % more frames per emulated
    // second than reSID (cyclesPerSample()), so each continues a few frames off.
    const double fpCycles = cyclesPerSample(fp, ClockMode::Pal, rate);
    const double residCycles = cyclesPerSample(resid(), ClockMode::Pal, rate);
    const auto frames = sink.frames();
    const std::size_t total = frames.size() / 2;
    const std::size_t margin = 200;
    const auto withFp = referenceRender(data, fp, 1, delay, total + margin);
    const auto withResid = referenceRender(data, resid(), 1, delay, total + margin);
    const float tolerance = 32.0f / 32768.0f;
    const std::size_t fade = rate * 10 / 1000;
    // Where frames[from...] stop matching reference[from - shift...].
    const auto firstAwayShifted = [&](const std::vector<float>& reference, std::size_t from,
                                      std::int64_t shift, float within) {
        std::size_t i = from;
        while (i < total && std::abs(frames[i * 2] - reference[(i - shift) * 2]) <= within &&
               std::abs(frames[i * 2 + 1] - reference[(i - shift) * 2 + 1]) <= within) {
            ++i;
        }
        return i;
    };
    // The shift that matches best over the 480 frames from `from`.
    const auto bestShift = [&](const std::vector<float>& reference, std::size_t from) {
        std::int64_t best = 0;
        float bestError = 1e9f;
        for (std::int64_t shift = -50; shift <= 50; ++shift) {
            float error = 0.0f;
            for (std::size_t i = from; i < from + 480; ++i) {
                error = std::max(error, std::abs(frames[i * 2] - reference[(i - shift) * 2]));
            }
            if (error < bestError) {
                bestError = error;
                best = shift;
            }
        }
        return best;
    };

    const std::size_t first = firstAway(frames, withFp, 0, tolerance);
    REQUIRE(first + fade + 480 < total);
    // reSID: its own frame for timeline frame i is i - offset, with the offset set where
    // the fade began (reSIDfp's own count is the timeline).
    const std::int64_t residShift = bestShift(withResid, first + fade);
    const auto expectedResid = static_cast<std::int64_t>(
        std::llround(static_cast<double>(first) * (1.0 - fpCycles / residCycles)));
    MESSAGE("reSID from frame " << first << ", " << residShift << " frames off its own count (expected "
                                << expectedResid << ")");
    CHECK(std::abs(residShift - expectedResid) <= 1);
    const std::size_t second = firstAwayShifted(withResid, first + fade, residShift, 0.0f);
    CHECK(second > first + fade);
    REQUIRE(second + fade + 480 < total);

    const std::int64_t fpShift = bestShift(withFp, second + fade);
    const auto expectedFp = static_cast<std::int64_t>(std::llround(
        static_cast<double>(second) -
        static_cast<double>(static_cast<std::int64_t>(second) - residShift) * residCycles / fpCycles));
    MESSAGE("reSIDfp again from frame " << second << ", " << fpShift << " frames off (expected "
                                        << expectedFp << ")");
    CHECK(std::abs(fpShift - expectedFp) <= 1);
    CHECK(firstAwayShifted(withFp, second + fade, fpShift, tolerance) == total);
}

TEST_CASE("Player asks the settings lookup for each tune and subtune")
{
    Rig rig;
    // Two of the switches below catch up with what plays. At 4x real time a debug build
    // barely gains on the sink (reSID emulates at about 3.7x with its filter, 4.6x without)
    // and took longer than the timeout to switch.
    RingSink sink(rig.output.ring(), switchSinkSpeed);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();

    struct Asked {
        std::mutex mutex;
        std::vector<SettingsQuery> queries;
        std::vector<std::string> md5s; // the queries' views don't outlive the call
    };
    const auto asked = std::make_shared<Asked>();
    // reSIDfp for subtune 2, as a subtune assignment would; reSID otherwise. Switches go
    // towards reSID, which catches up with what plays even in a sanitizer build.
    EngineSettings fp;
    fp.sound.sampling = Sampling::Interpolate;
    player.setSettingsLookup([asked, fp](const SettingsQuery& query) {
        std::lock_guard lock(asked->mutex);
        asked->queries.push_back(query);
        asked->md5s.emplace_back(query.md5);
        return query.subtune == 2 ? fp : resid();
    });
    player.load(data, "sweep.sid");
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.tuneHeard; }));
    CHECK(player.snapshot().engine.sound.engine() == Engine::ReSid);
    {
        std::lock_guard lock(asked->mutex);
        REQUIRE_FALSE(asked->queries.empty());
        CHECK(asked->md5s.back() == player.snapshot().tune->md5);
        CHECK(asked->queries.back().subtune == 1);
        CHECK(asked->queries.back().chip == ChipModel::Mos6581); // the sweep's header says so
        CHECK(asked->queries.back().clock == ClockMode::Pal);
    }

    player.selectSubtune(2);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.subtune == 2 && s.engine.sound.engine() == Engine::ReSidFp;
    }));
    CHECK(player.snapshot().requestedEngine.sound.engine() == Engine::ReSidFp);

    // setEngineSettings() has no say while a lookup is set.
    player.setEngineSettings(resid());
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().requestedEngine.sound.engine() == Engine::ReSidFp);

    // A new answer for what plays: it switches over, playing on.
    player.setSettingsLookup([](const SettingsQuery&) { return resid(); });
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.subtune == 2 && s.engine.sound.engine() == Engine::ReSid && !s.switchingEngine;
    }));
    CHECK(player.snapshot().state == PlayState::Playing);

    // Without a lookup, setEngineSettings() decides again.
    player.setSettingsLookup({});
    EngineSettings unfiltered = resid();
    unfiltered.sound.filter = false;
    player.setEngineSettings(unfiltered);
    const bool switched = waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return !s.engine.sound.filter && !s.switchingEngine;
    });
    const PlayerSnapshot& last = player.snapshot();
    INFO("engine " << int(last.engine.sound.engine()) << " filter " << last.engine.sound.filter << ", requested "
                   << int(last.requestedEngine.sound.engine()) << " filter " << last.requestedEngine.sound.filter
                   << ", switching " << last.switchingEngine << ", state " << int(last.state)
                   << ", busy " << last.busy << ", subtune " << last.subtune);
    REQUIRE(switched);
}

TEST_CASE("Player keeps playing through an output reopen")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 300; }));

    SUBCASE("same format: the ring and its audio stay")
    {
        const std::uint64_t before = player.snapshot().positionMs;
        REQUIRE(player.openOutput(outputParams()));
        const PlayerSnapshot& s = player.snapshot();
        CHECK(s.activity == PlayerActivity::Idle);
        CHECK(s.positionMs >= before);
        CHECK(s.positionMs < before + 1000); // no restart, no jump (just the reopen's time)
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) { return snap.positionMs > before + 200; }));
    }
    SUBCASE("another rate: recreated where it was heard")
    {
        const std::uint64_t before = player.snapshot().positionMs;
        REQUIRE(player.openOutput(outputParams(44100)));
        // The old audio is gone with the old ring: the new device stays quiet until the
        // tune is back, and then fades in.
        CHECK(rig.output.held());
        REQUIRE(waitUntilIdle(player));
        CHECK_FALSE(rig.output.held());
        REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.sampleRate == 44100; }));
        const PlayerSnapshot& s = player.snapshot();
        CHECK(s.positionMs + 50 >= before);
        CHECK(s.positionMs < before + 300);
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) { return snap.positionMs > before + 200; }));
    }
    CHECK(player.snapshot().state == PlayState::Playing);
    CHECK(player.snapshot().errorCount == 0);

    SUBCASE("closed and opened again")
    {
        player.closeOutput();
        CHECK_FALSE(rig.output.isOpen());
        REQUIRE(player.openOutput(outputParams()));
        const std::uint64_t before = player.snapshot().positionMs;
        REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.positionMs > before + 200; }));
    }
}

TEST_CASE("Player keeps time on the null device when no audio device opened")
{
    // What the app does for SID hardware with no audio device (DESIGN §7.3): the output is
    // on the real backends, none of which this test opens.
    QuietLog quiet;
    AudioOutput output;
    Player player(output);
    player.setEngineSettings(resid());
    player.load(makeSweepPsid());
    // No device: nothing takes the audio, so the tune doesn't move.
    std::this_thread::sleep_for(300ms);
    CHECK(player.snapshot().positionMs == 0);

    AudioOutput::OpenParams params = outputParams();
    params.nullDevice = true;
    REQUIRE(player.openOutput(params));
    CHECK(output.activeDevice().null);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 300; }));
    CHECK(player.snapshot().state == PlayState::Playing);
    CHECK(player.snapshot().outputLatencyFrames == rate / 100); // one period

    const std::uint32_t underruns = output.stats().underrunEvents;
    const auto start = std::chrono::steady_clock::now();
    const std::uint64_t before = player.snapshot().positionMs;
    std::this_thread::sleep_for(1500ms);
    const std::uint64_t after = player.snapshot().positionMs;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start).count();
    const long long error = static_cast<long long>(after - before) - elapsed;
    // The null device takes a 10 ms period at a time, up to 15 ms apart and then two at
    // once (measured, DESIGN §7.3), and the snapshot is a little older than the clock.
    if (realtimeChecks()) {
        CHECK(std::llabs(error) <= 40);
    } else {
        MESSAGE("position ran " << error << " ms against the clock over " << elapsed << " ms");
    }
    checkNoUnderruns(output, underruns);
    CHECK(player.snapshot().errorCount == 0);
}

TEST_CASE("Player keeps the tune through a reopen at another rate and a failed load")
{
    // The app reopens at the device's rate just before a load (RatePolicy). That makes the
    // worker recreate the playing tune, and the load cuts that short; a load that then
    // fails must bring the tune back instead of leaving the device silent.
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 1500; }));

    const std::uint64_t before = player.snapshot().positionMs;
    REQUIRE(player.openOutput(outputParams(44100)));
    player.load("/nonexistent/flipsid/nothing.sid");
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().errorCount == 1);
    CHECK(player.snapshot().state == PlayState::Playing);
    REQUIRE(player.snapshot().tune);
    CHECK(player.snapshot().tune->title == "Sweep");
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.sampleRate == 44100; }));
    CHECK(player.snapshot().positionMs + 50 >= before);
    CHECK(player.snapshot().positionMs < before + 1000);
    CHECK(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.positionMs > before + 300; }));
    CHECK_FALSE(rig.output.held());
}

TEST_CASE("Player transitions keep the device fed")
{
    // The hold of a subtune change or seek lifts only once the device has applied the
    // flush and the new audio is buffered; lifted earlier, the next period ran dry right
    // where the new audio fades in (3 to 11 of these 20 transitions did, before the fix).
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    // reSID's fast sampling sets up the quickest, so its flush often comes before the
    // device's next period: the case that ran dry.
    EngineSettings fast = resid();
    fast.sound.sampling = Sampling::Interpolate;
    std::get<ReSidSettings>(fast.sound.values).fastSampling = true;
    player.setEngineSettings(fast);
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 200; }));
    const std::uint32_t before = rig.output.stats().underrunEvents;
    for (int i = 0; i < 20; ++i) {
        CAPTURE(i);
        if (i % 3 == 2) {
            player.seek(300);
        } else {
            player.selectSubtune(static_cast<std::uint32_t>(1 + i % 3));
        }
        REQUIRE(waitUntilIdle(player));
        std::this_thread::sleep_for(60ms);
    }
    CHECK(player.snapshot().errorCount == 0);
    checkNoUnderruns(rig.output, before);
}

TEST_CASE("Player finishes seeks and stops while paused")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 200; }));
    player.pause();

    player.seek(1500);
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().state == PlayState::Paused);
    CHECK(player.snapshot().positionFrames == 1500 * rate / 1000);
    CHECK_FALSE(rig.output.held());

    player.stop();
    REQUIRE(waitUntilIdle(player));
    CHECK(player.snapshot().state == PlayState::Stopped);
    CHECK(player.snapshot().positionFrames == 0);

    player.play();
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 100; }));
    checkNoUnderruns(rig.output, 0);
}

TEST_CASE("Player switches engines while paused, where it paused")
{
    // Paused, nothing plays up to the frame a crossfade would start at, so the switch is
    // a new session at the paused position instead; the snapshot mustn't stay busy.
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    EngineSettings after = resid();
    after.chip = ChipModel::Mos8580;
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 400; }));
    player.pause();
    std::this_thread::sleep_for(50ms); // the fade-out
    const std::uint64_t paused = player.snapshot().positionFrames;

    player.setEngineSettings(after);
    CHECK(player.snapshot().switchingEngine);
    REQUIRE(waitUntilIdle(player));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.state == PlayState::Paused);
    CHECK(s.engine == after);
    CHECK_FALSE(s.switchingEngine);
    CHECK_FALSE(rig.output.held());
    // Where it paused (the snapshot's position trails the device by its own buffering).
    CHECK(s.positionFrames + rate / 20 >= paused);
    CHECK(s.positionFrames <= paused + rate / 20);

    player.play();
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) {
        return snap.positionFrames > paused + rate / 5;
    }));
    CHECK(player.snapshot().engine == after);
    CHECK(player.snapshot().errorCount == 0);
    checkNoUnderruns(rig.output, 0);
}

TEST_CASE("Player reports an emulation failure and restarts the subtune on play")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    Player& player = *rig.player;
    PsidOptions options;
    options.init = jamInit;
    options.play = jamPlay;
    const auto data = makePsid(options);
    player.setEngineSettings(resid());
    player.load(data);

    // The CPU jams half a second in: what was rendered plays out, then it's stopped with
    // the error, and nothing holds the output.
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.errorCount == 1 && s.state == PlayState::Stopped && !s.busy;
    }));
    CHECK_FALSE(player.snapshot().lastError.empty());
    CHECK_FALSE(rig.output.held());
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const std::size_t firstRun = sink.framesRead();

    // Play starts the subtune again from its first frame (and it jams again).
    player.play();
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.errorCount == 2 && s.state == PlayState::Stopped && !s.busy;
    }));
    CHECK_FALSE(rig.output.held());
    const auto reference = referenceRender(data, resid(), 1, delay, rate / 4);
    const auto restart = find(sink.frames(), slice(reference, 0, 2400), firstRun > 2400 ? firstRun - 2400 : 0);
    REQUIRE(restart);
    CHECK(*restart >= firstRun - 2400);
    CHECK(firstDifference(slice(sink.frames(), *restart, rate / 4), reference) == -1);
}

TEST_CASE("Player keeps the old engine when the new one fails while catching up")
{
    PsidOptions options;
    options.init = osc3Init;
    options.play = jamOn8580Play;
    const auto data = makePsid(options);
    EngineSettings on8580 = resid();
    on8580.chip = ChipModel::Mos8580;

    // The fixture: fine on the 6581, jams early on the 8580.
    {
        TuneFiles files;
        files.name = "tune.sid";
        files.data = data;
        SessionParams params;
        params.files = &files;
        std::string error;
        params.settings = resid();
        auto on6581Session = Session::create(params, error);
        REQUIRE(on6581Session);
        CHECK(on6581Session->fastForward(2 * rate, {}) == Session::FastForward::Reached);
        params.settings = on8580;
        auto on8580Session = Session::create(params, error);
        REQUIRE(on8580Session);
        CHECK(on8580Session->fastForward(rate / 2, {}) == Session::FastForward::Failed);
    }

    Rig rig;
    RingSink sink(rig.output.ring(), switchSinkSpeed);
    Player& player = *rig.player;
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(rate / 2));

    player.setEngineSettings(on8580);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.errorCount == 1 && !s.busy; }));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.lastError.find("catching up") != std::string::npos);
    CHECK(s.engine == resid());
    CHECK(s.requestedEngine == resid()); // back to what plays
    CHECK(s.state == PlayState::Playing);
    const std::size_t from = sink.framesRead();
    CHECK(sink.waitForFrames(from + rate / 4));
}

TEST_CASE("Player shows PSID texts, which are Latin-1, as UTF-8")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    PsidOptions options;
    options.name = "Caf\xE9";
    options.author = "S\xF8ren";
    rig.player->load(makePsid(options));
    REQUIRE(waitUntilIdle(*rig.player));
    const auto tune = rig.player->snapshot().tune;
    REQUIRE(tune);
    CHECK(tune->title == "Caf\xC3\xA9");
    CHECK(tune->author == "S\xC3\xB8ren");
}

TEST_CASE("Player reports an output rate libsidplayfp can't render at")
{
    QuietLog quiet;
    AudioOutput output{AudioOutput::Backend::Null};
    if (!output.open(outputParams(384000))) {
        MESSAGE("the null device doesn't open at 384 kHz: " << output.lastError());
        return;
    }
    Player player(output);
    player.load(makeSweepPsid());
    REQUIRE(waitUntilIdle(player));
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.errorCount == 1);
    CHECK(s.state == PlayState::Empty);
    CHECK_FALSE(output.held());
}

TEST_CASE("Player calls the wake callback from the worker")
{
    Rig rig;
    RingSink sink(rig.output.ring(), 4.0);
    std::atomic<int> wakes{0};
    rig.player->setWakeCallback([&wakes] { ++wakes; });
    const auto data = makeSweepPsid();
    rig.player->load(data);
    REQUIRE(waitUntilIdle(*rig.player));
    CHECK(wakes.load() > 0);
    rig.player->setWakeCallback({});
}

TEST_CASE("Player survives a storm of commands while it renders")
{
    Rig rig(/*startDevice=*/true);
    Player& player = *rig.player;
    const auto data = makeSweepPsid();
    const auto other = makePsid(); // the one-subtune saw tone
    EngineSettings fp;
    EngineSettings fpInterpolate;
    fpInterpolate.sound.sampling = Sampling::Interpolate;
    const EngineSettings engines[] = {fp, fpInterpolate, resid()};

    std::mt19937 random(12345);
    const auto pick = [&random](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    const auto end = std::chrono::steady_clock::now() + 1500ms;
    int commands = 0;
    while (std::chrono::steady_clock::now() < end) {
        switch (pick(13)) {
        case 0: player.load(pick(2) == 0 ? data : other, "tune.sid", static_cast<std::uint32_t>(pick(4))); break;
        case 1: player.play(); break;
        case 2: player.pause(); break;
        case 3: player.stop(); break;
        case 4: player.seek(static_cast<std::uint64_t>(pick(1500))); break;
        case 5: player.selectSubtune(static_cast<std::uint32_t>(1 + pick(3))); break;
        case 6: player.nextSubtune(); break;
        case 7: player.previousSubtune(); break;
        case 8: player.setEngineSettings(engines[pick(3)]); break;
        case 9: player.setVolume(static_cast<float>(pick(100)) / 100.0f); break;
        case 10: player.setMuted(pick(2) == 0); break;
        case 11:
            if (pick(10) == 0) {
                REQUIRE(player.openOutput(outputParams(pick(2) == 0 ? 48000 : 44100)));
            }
            break;
        case 12: {
            // Short subtunes, so some end (and the next plays, or it stops) in the storm.
            SongEndOptions options;
            options.defaultLengthMs = static_cast<std::uint32_t>(100 + pick(1500));
            options.silenceSeconds = static_cast<std::uint32_t>(pick(2));
            options.fadeOutMs = static_cast<std::uint32_t>(pick(300));
            options.playForever = pick(3) == 0;
            player.setSongEnd(options);
            break;
        }
        }
        ++commands;
        (void)player.snapshot();
        std::this_thread::sleep_for(std::chrono::microseconds(200 + pick(3000)));
    }
    MESSAGE(commands << " commands");

    // It settles, and then plays normally.
    const auto settleStart = std::chrono::steady_clock::now();
    SongEndOptions forever;
    forever.playForever = true;
    player.setSongEnd(forever);
    player.setEngineSettings(fp);
    player.load(data);
    REQUIRE(waitUntilIdle(player, 30s));
    MESSAGE("settled in " << std::chrono::duration<double>(std::chrono::steady_clock::now() - settleStart).count() << " s");
    const PlayerSnapshot& s = player.snapshot();
    CHECK(s.state == PlayState::Playing);
    CHECK(s.engine.sound.engine() == Engine::ReSidFp);
    CHECK(s.engine.sound.sampling == fp.sound.sampling);
    CHECK_FALSE(s.switchingEngine);
    CHECK(s.errorCount == 0);
    CHECK_FALSE(rig.output.held());
    const std::uint64_t position = s.positionMs;
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& snap) { return snap.positionMs > position + 200; }));
}

} // namespace
} // namespace flipsid
