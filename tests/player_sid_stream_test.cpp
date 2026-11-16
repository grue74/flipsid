// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/player with a SID stream attached (DESIGN §7.3): the sessions run behind the write
// tee, and the render thread sends the tune's writes, the markers and the audible clock.
// On miniaudio's null backend, with hand-made tunes; nothing here touches USB. A Tap stands
// in for the SID-out service: it drains the stream on a thread of its own.

#include "fixtures/player_fixture.h"
#include "fixtures/player_rig.h"
#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/player/player.h>
#include <flipsid/player/session.h>
#include <flipsid/sidout/sid_stream.h>

#include <doctest/doctest.h>

// libresidfp's private headers (ext::residfp_internal), for resetResidfpNoise().
#include <FilterModelConfig.h>
#include <FilterModelConfig6581.h>
#include <FilterModelConfig8580.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;
using namespace std::chrono_literals;
using sidout::RecordKind;
using sidout::SidClock;
using sidout::SidRecord;
using sidout::SidStream;

// reSIDfp's dither noise comes from a table whose index all its chips share, process-wide,
// so a render depends on how much was rendered before it. With the index back at 0 it
// repeats itself bit for bit (engines_write_tee_test.cpp has the same, and explains the
// explicit instantiation that reaches the private members).
void (*resetNoiseIndex)(reSIDfp::FilterModelConfig&) = nullptr;
template <auto noise, auto index>
struct ExposeNoiseIndex {
    static void reset(reSIDfp::FilterModelConfig& model) { (model.*noise).*index = 0; }
    static inline const bool exposed = (resetNoiseIndex = &reset, true);
};
template struct ExposeNoiseIndex<&reSIDfp::FilterModelConfig::rnd,
                                 &reSIDfp::FilterModelConfig::Randomnoise::index>;

void resetResidfpNoise()
{
    reSIDfp::FilterModelConfig* const models[] = {
        reSIDfp::FilterModelConfig6581::getInstance(),
        reSIDfp::FilterModelConfig8580::getInstance(),
    };
    for (reSIDfp::FilterModelConfig* model : models) {
        resetNoiseIndex(*model);
    }
}

EngineSettings engineSettings(Engine engine)
{
    EngineSettings settings;
    settings.sound = defaultSound(engine);
    return settings;
}

constexpr Engine engines[] = {Engine::ReSid, Engine::ReSidFp, Engine::Lankila};

// PAL: 312 lines of 63 cycles between two calls of a tune's play routine.
constexpr std::uint64_t palFrameCycles = 312 * 63;
constexpr std::uint32_t palMilliHz = 985'248'611;

// What a stream carried, in order: a marker with its snapshot unpacked, or a single record.
struct Event {
    RecordKind kind = RecordKind::Write;
    SidRecord record;       // Write, Clock, End, Stop
    sidout::Marker marker;  // Begin, Sync
};

std::vector<Event> parse(std::span<const SidRecord> records)
{
    std::vector<Event> events;
    for (std::size_t i = 0; i < records.size();) {
        Event event;
        event.kind = records[i].kind;
        if (event.kind == RecordKind::Begin || event.kind == RecordKind::Sync) {
            const std::size_t count = sidout::markerRecordCount(records[i]);
            REQUIRE(count > 0);
            REQUIRE(i + count <= records.size());
            REQUIRE(sidout::readMarker(records.subspan(i), event.marker));
            i += count;
        } else {
            REQUIRE(event.kind != RecordKind::Snapshot); // only ever inside a marker
            event.record = records[i];
            ++i;
        }
        events.push_back(event);
    }
    return events;
}

std::size_t count(const std::vector<Event>& events, RecordKind kind)
{
    return static_cast<std::size_t>(
        std::count_if(events.begin(), events.end(), [kind](const Event& e) { return e.kind == kind; }));
}

// The position of the n-th event of a kind (0-based), or nothing.
std::optional<std::size_t> nth(const std::vector<Event>& events, RecordKind kind, std::size_t n = 0)
{
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].kind == kind && n-- == 0) {
            return i;
        }
    }
    return std::nullopt;
}

std::uint64_t cycleOf(const Event& event)
{
    return event.kind == RecordKind::Begin || event.kind == RecordKind::Sync ? event.marker.cycle
                                                                             : event.record.cycle;
}

// The stream's reader, as the SID-out service will be: drains the ring and reads the clock
// every millisecond, and keeps all of it.
class Tap {
public:
    explicit Tap(SidStream& stream) : stream_(stream)
    {
        records_.reserve(1u << 18);
        thread_ = std::thread([this] { run(); });
    }
    ~Tap()
    {
        stop_.store(true);
        thread_.join();
    }
    Tap(const Tap&) = delete;
    Tap& operator=(const Tap&) = delete;

    // Off, the ring fills up, as with a service that has stalled.
    void setDraining(bool on) { draining_.store(on); }

    std::vector<SidRecord> records() const
    {
        std::lock_guard lock(mutex_);
        return records_;
    }
    // Without a marker at the very end whose snapshot is still on its way.
    std::vector<Event> events() const
    {
        std::vector<SidRecord> all = records();
        return completeEvents(all);
    }
    SidClock clock() const
    {
        std::lock_guard lock(mutex_);
        return clock_;
    }
    // Every clock in which `running` or the epoch changed, in order.
    std::vector<SidClock> clockChanges() const
    {
        std::lock_guard lock(mutex_);
        return changes_;
    }
    // Whether a clock's cycle was ever below the one before it in the same epoch.
    bool clockSteppedBack() const { return steppedBack_.load(); }

    bool waitForClock(const std::function<bool(const SidClock&)>& condition,
                      std::chrono::milliseconds timeout = 10s) const
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition(clock())) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    bool waitForEvents(const std::function<bool(const std::vector<Event>&)>& condition,
                       std::chrono::milliseconds timeout = 10s) const
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            if (condition(events())) {
                return true;
            }
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(2ms);
        }
    }

private:
    static std::vector<Event> completeEvents(std::vector<SidRecord>& records)
    {
        for (std::size_t i = records.size(); i-- > 0;) {
            if (records[i].kind == RecordKind::Begin || records[i].kind == RecordKind::Sync) {
                if (i + sidout::markerRecordCount(records[i]) > records.size()) {
                    records.resize(i);
                }
                break;
            }
            if (records[i].kind != RecordKind::Snapshot) {
                break;
            }
        }
        return parse(records);
    }

    void run()
    {
        std::array<SidRecord, 1024> buffer;
        while (!stop_.load()) {
            {
                std::lock_guard lock(mutex_);
                if (draining_.load()) {
                    for (;;) {
                        const std::size_t got = stream_.drain(buffer);
                        records_.insert(records_.end(), buffer.begin(),
                                        buffer.begin() + static_cast<std::ptrdiff_t>(got));
                        if (got < buffer.size()) {
                            break;
                        }
                    }
                }
                const SidClock clock = stream_.latestClock();
                if (clock.epoch == clock_.epoch && clock.cycle < clock_.cycle) {
                    steppedBack_.store(true);
                }
                if (changes_.empty() || clock.running != clock_.running ||
                    clock.epoch != clock_.epoch) {
                    changes_.push_back(clock);
                }
                clock_ = clock;
            }
            std::this_thread::sleep_for(1ms);
        }
    }

    SidStream& stream_;
    mutable std::mutex mutex_;
    std::vector<SidRecord> records_;
    SidClock clock_;
    std::vector<SidClock> changes_;
    std::atomic<bool> steppedBack_{false};
    std::atomic<bool> draining_{true};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

struct Detach {
    Player& player;
    ~Detach() { player.detachSidStream(); }
};

// The stream before the rig, so that it outlives the player (Player::attachSidStream()).
struct StreamRig {
    explicit StreamRig(bool startDevice = false) : rig(startDevice)
    {
        rig.player->attachSidStream(&stream);
    }

    SidStream stream;
    Tap tap{stream};
    Rig rig;
};

// Within an epoch nothing steps back: writes, clocks and markers are in cycle order.
void checkCyclesInOrder(const std::vector<Event>& events)
{
    std::uint64_t last = 0;
    std::size_t outOfOrder = 0;
    for (const Event& event : events) {
        if (event.kind == RecordKind::Begin) {
            last = event.marker.cycle;
            continue;
        }
        if (event.kind == RecordKind::Stop || event.kind == RecordKind::End) {
            continue; // a Stop has no cycle, and an End is where the audio ends
        }
        outOfOrder += cycleOf(event) < last;
        last = std::max(last, cycleOf(event));
    }
    CHECK(outOfOrder == 0);
}

// Every write is followed by a Clock at or past it before the epoch moves on: the "rendered
// up to" bound covers the writes.
void checkClocksBoundWrites(const std::vector<Event>& events)
{
    std::optional<std::uint64_t> pending;
    std::size_t unbounded = 0;
    for (const Event& event : events) {
        if (event.kind == RecordKind::Write) {
            pending = event.record.cycle;
        } else if (event.kind == RecordKind::Clock) {
            unbounded += pending && event.record.cycle < *pending;
            pending.reset();
        }
    }
    CHECK(unbounded == 0);
}

std::vector<SidRecord> writesOf(const std::vector<Event>& events, std::size_t first = 0)
{
    std::vector<SidRecord> writes;
    for (std::size_t i = first; i < events.size(); ++i) {
        if (events[i].kind == RecordKind::Write) {
            writes.push_back(events[i].record);
        }
    }
    return writes;
}

std::unique_ptr<Session> makeSession(const TuneFiles& files, const EngineSettings& settings,
                                     bool sidTee, std::uint16_t powerOnDelay = 0)
{
    SessionParams params;
    params.files = &files;
    params.subtune = 1;
    params.settings = settings;
    params.sampleRate = rate;
    params.channels = 2;
    params.powerOnDelay = powerOnDelay;
    params.sidTee = sidTee;
    std::string error;
    std::unique_ptr<Session> session = Session::create(params, error);
    REQUIRE_MESSAGE(session != nullptr, error);
    return session;
}

TuneFiles filesOf(const std::vector<std::uint8_t>& data)
{
    TuneFiles files;
    files.name = "tune.sid";
    files.data = data;
    return files;
}

std::vector<float> renderSession(Session& session, std::size_t frames)
{
    std::vector<float> out;
    out.reserve(frames * 2);
    while (out.size() < frames * 2) {
        if (session.stagedFrames() == 0) {
            REQUIRE(session.refill());
        }
        const std::size_t n = std::min(session.stagedFrames(), frames - out.size() / 2);
        out.insert(out.end(), session.stagedData(), session.stagedData() + n * 2);
        session.consume(n);
    }
    return out;
}

std::vector<SidRecord> drainAll(SidStream& stream)
{
    std::vector<SidRecord> records;
    std::array<SidRecord, 1024> buffer;
    for (;;) {
        const std::size_t got = stream.drain(buffer);
        records.insert(records.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(got));
        if (got < buffer.size()) {
            return records;
        }
    }
}

TEST_CASE("A session behind the write tee renders the same samples, on every engine")
{
    const TuneFiles files = filesOf(makeSweepPsid());
    for (const Engine engine : engines) {
        CAPTURE(engineName(engine));
        const EngineSettings settings = engineSettings(engine);
        resetResidfpNoise();
        const auto plain = makeSession(files, settings, false);
        CHECK_FALSE(plain->hasSidTee());
        const std::vector<float> reference = renderSession(*plain, rate);

        SUBCASE("feeding a stream")
        {
            SidStream stream;
            resetResidfpNoise();
            const auto session = makeSession(files, settings, true);
            REQUIRE(session->hasSidTee());
            session->setSidStream(&stream);
            CHECK(session->feedsSidStream());
            CHECK(firstDifference(renderSession(*session, rate), reference) == -1);
            CHECK(stream.sizeApprox() > 50); // a second of the sweep: 50 writes and the clocks
        }
        SUBCASE("with the tee, not feeding anything")
        {
            resetResidfpNoise();
            const auto session = makeSession(files, settings, true);
            CHECK_FALSE(session->feedsSidStream());
            CHECK(firstDifference(renderSession(*session, rate), reference) == -1);
        }
    }
}

TEST_CASE("A session's stream format and snapshot say what the tune is")
{
    SUBCASE("one 6581 on PAL")
    {
        const TuneFiles files = filesOf(makeSawTonePsid());
        const auto session = makeSession(files, resid(), true);
        const sidout::StreamFormat format = session->sidFormat();
        CHECK(format.clockMilliHz == palMilliHz);
        CHECK(format.chips == 1);
        CHECK(format.models[0] == sidout::SidModel::Mos6581);
        CHECK(session->sidCycle() == 0);

        // Not fed to a stream, the shadow still follows the tune.
        renderSession(*session, rate / 10);
        std::array<sidout::RegisterImage, sidout::maxChips> images;
        session->sidSnapshot(images);
        CHECK(images[0][0x00] == 0x45);
        CHECK(images[0][0x01] == 0x1D);
        CHECK(images[0][0x04] == 0x21);
        CHECK(images[0][0x18] == 0x0F);
        CHECK(images[1] == sidout::RegisterImage{});
        CHECK(session->sidCycle() >= sidCycleOfFrame(session->info(), rate / 10));
    }
    SUBCASE("two chips, the 8580 forced")
    {
        PsidOptions options;
        options.secondSid = 0x42;
        const TuneFiles files = filesOf(makePsid(options));
        EngineSettings settings = resid();
        settings.chip = ChipModel::Mos8580;
        const auto session = makeSession(files, settings, true);
        const sidout::StreamFormat format = session->sidFormat();
        CHECK(format.chips == 2);
        CHECK(format.models[0] == sidout::SidModel::Mos8580);
        CHECK(format.models[1] == sidout::SidModel::Mos8580);
    }
    SUBCASE("a 6581 + 8580 tune keeps each SID's model, whatever the profile forces")
    {
        // Machine_Yearning_2SID's flags: PAL, SID 1 a 6581, SID 2 an 8580. The profile
        // for SID 1's model plays both on a 6581 in the emulation.
        PsidOptions options;
        options.flags = 0x0094;
        options.secondSid = 0x50;
        const TuneFiles files = filesOf(makePsid(options));
        EngineSettings settings = resid();
        settings.chip = ChipModel::Mos6581;
        const auto session = makeSession(files, settings, true);
        CHECK(session->info().chips[1] == ChipModel::Mos6581);
        const sidout::StreamFormat format = session->sidFormat();
        CHECK(format.chips == 2);
        CHECK(format.models[0] == sidout::SidModel::Mos6581);
        CHECK(format.models[1] == sidout::SidModel::Mos8580);

        // Overridden to an 8580, the whole tune is one.
        settings.chip = ChipModel::Mos8580;
        const sidout::StreamFormat forced = makeSession(files, settings, true)->sidFormat();
        CHECK(forced.models[0] == sidout::SidModel::Mos8580);
        CHECK(forced.models[1] == sidout::SidModel::Mos8580);
    }
    SUBCASE("without the tee there is nothing")
    {
        const TuneFiles files = filesOf(makeSawTonePsid());
        const auto session = makeSession(files, resid(), false);
        SidStream stream;
        session->setSidStream(&stream);
        CHECK_FALSE(session->feedsSidStream());
        CHECK(session->sidFormat().chips == 0);
        renderSession(*session, rate / 10);
        CHECK(stream.sizeApprox() == 0);
    }
}

TEST_CASE("Frames map to cycles linearly, on every engine")
{
    // The audible clock is a frame count times SessionInfo::cyclesPerFrame (DESIGN §7.3,
    // rule 1). Against the engine's own cycle count, which the write stamps come from.
    const TuneFiles files = filesOf(makeSawTonePsid());
    // Ten minutes of each engine take 66 s in a release build and 7 minutes unoptimised
    // (an M-series Mac, 2026-10), so a debug or sanitizer build checks the first 20 s only.
    // Measured over the ten minutes: 0.54 frames at worst on reSID and reSIDfp, 0.63 on
    // Lankila, the same as over the first minute, so no drift.
#ifdef NDEBUG
    const std::uint64_t seconds = sanitizedBuild ? 20 : 600;
#else
    const std::uint64_t seconds = 20;
#endif
    const std::uint64_t length = rate * seconds;
    for (const Engine engine : engines) {
        CAPTURE(engineName(engine));
        const auto session = makeSession(files, engineSettings(engine), true);
        double worst = 0.0;
        for (std::uint64_t target = length / 10; target <= length; target += length / 10) {
            REQUIRE(session->fastForward(target, nullptr) == Session::FastForward::Reached);
            // The engine has run to the end of what it produced: the staged frames too.
            const std::uint64_t produced = session->nextFrame() + session->stagedFrames();
            const double expected = static_cast<double>(sidCycleOfFrame(session->info(), produced));
            const double error = static_cast<double>(session->sidCycle()) - expected;
            worst = std::max(worst, std::abs(error) / session->info().cyclesPerFrame);
        }
        MESSAGE(engineName(engine) << ": worst error " << worst << " frames over " << seconds << " s");
        CHECK(worst < 1.0);
    }
}

TEST_CASE("Player with a stream attached plays the same audio, on every engine")
{
    const auto data = makeSweepPsid();
    for (const Engine engine : engines) {
        CAPTURE(engineName(engine));
        const EngineSettings settings = engineSettings(engine);
        std::vector<float> plain;
        std::vector<float> teed;
        for (const bool attach : {false, true}) {
            SidStream stream;
            Tap tap(stream);
            Rig rig;
            RingSink sink(rig.output.ring(), 4.0);
            Player& player = *rig.player;
            if (attach) {
                player.attachSidStream(&stream);
            }
            player.setEngineSettings(settings);
            // Nothing renders yet, so the index is this run's alone.
            resetResidfpNoise();
            player.load(data);
            REQUIRE(sink.waitForFrames(rate));
            sink.stop();
            (attach ? teed : plain) = slice(sink.frames(), 0, rate);
            CHECK((count(tap.events(), RecordKind::Write) > 0) == attach);
        }
        CHECK(firstDifference(teed, plain) == -1);
    }
}

TEST_CASE("Player sends a Begin and the tune's writes, with clocks around them")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 4.0);
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());

    // No epoch yet. The render thread may have published already (it does once a loop from
    // the attach on), so the clock's host time isn't looked at.
    const SidClock idle = r.tap.clock();
    CHECK(idle.epoch == 0);
    CHECK_FALSE(idle.running);
    CHECK(idle.cycle == 0);
    player.load(data);
    REQUIRE(sink.waitForFrames(rate * 2));
    const std::uint16_t delay = player.snapshot().tune->powerOnDelay;
    const std::vector<Event> events = r.tap.events();

    // The epoch starts with the Begin, at frame 0, with the chip as the reset left it.
    REQUIRE(!events.empty());
    REQUIRE(events[0].kind == RecordKind::Begin);
    const sidout::Marker& begin = events[0].marker;
    CHECK(begin.epoch == 1);
    CHECK(begin.cycle == 0);
    CHECK(begin.format.clockMilliHz == palMilliHz);
    CHECK(begin.format.chips == 1);
    CHECK(begin.format.models[0] == sidout::SidModel::Mos6581);
    sidout::RegisterImage afterReset{};
    afterReset[0x18] = 0x0F;
    CHECK(begin.registers[0] == afterReset);
    CHECK(count(events, RecordKind::Begin) == 1);
    CHECK(count(events, RecordKind::Sync) == 0);
    CHECK(count(events, RecordKind::Stop) == 0);
    CHECK(count(events, RecordKind::End) == 0);
    CHECK(r.stream.lostRecords() == 0);
    for (const Event& event : events) {
        if (event.kind != RecordKind::Begin) {
            CHECK(event.record.arg == 1); // the epoch
        }
    }
    checkCyclesInOrder(events);
    checkClocksBoundWrites(events);
    CHECK(count(events, RecordKind::Clock) > 300); // one a chunk of about 5 ms

    // The sweep's play routine writes $D400 once a frame, one more each time.
    std::vector<SidRecord> sweep;
    for (const SidRecord& write : writesOf(events)) {
        CHECK(write.chip == 0);
        if (write.reg == 0x00) {
            sweep.push_back(write);
        }
    }
    REQUIRE(sweep.size() > 90);
    for (std::size_t i = 1; i < sweep.size(); ++i) {
        CHECK(sweep[i].value == static_cast<std::uint8_t>(sweep[i - 1].value + 1));
        // The interrupt waits for the instruction it lands in: a few cycles either way.
        CHECK(sweep[i].cycle - sweep[i - 1].cycle >= palFrameCycles - 8);
        CHECK(sweep[i].cycle - sweep[i - 1].cycle <= palFrameCycles + 8);
    }
    CHECK((sweep.back().cycle - sweep.front().cycle + 8) / palFrameCycles == sweep.size() - 1);

    // And all of it is what a session of its own sends, cycle for cycle.
    SidStream reference;
    const TuneFiles files = filesOf(data);
    const auto session = makeSession(files, resid(), true, delay);
    session->setSidStream(&reference);
    renderSession(*session, rate * 2);
    const std::vector<SidRecord> expected = writesOf(parse(drainAll(reference)));
    const std::vector<SidRecord> got = writesOf(events);
    REQUIRE(expected.size() > 90);
    REQUIRE(got.size() >= expected.size());
    std::size_t different = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        SidRecord want = expected[i];
        want.arg = 1; // the reference stream never began an epoch
        different += !(got[i] == want);
    }
    CHECK(different == 0);
}

TEST_CASE("Player tells the stream of a second chip")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 4.0);
    PsidOptions options;
    options.secondSid = 0x42;
    player.setEngineSettings(resid());
    player.load(makePsid(options));
    REQUIRE(sink.waitForFrames(rate / 2));
    const std::vector<Event> events = r.tap.events();
    REQUIRE(!events.empty());
    REQUIRE(events[0].kind == RecordKind::Begin);
    CHECK(events[0].marker.format.chips == 2);
    CHECK(events[0].marker.format.models[1] == sidout::SidModel::Mos6581);
}

TEST_CASE("Player begins a new epoch after a seek, and sends nothing of the fast-forward")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 4.0);
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.load(data);
    REQUIRE(sink.waitForFrames(rate / 2));
    const std::uint32_t resets = r.stream.resetRequests();
    const double cyclesPerFrame = cyclesPerSample(resid(), ClockMode::Pal, rate);

    SUBCASE("forward: the playing session is lent and runs on")
    {
        player.seek(10'000);
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 2));
        const std::vector<Event> events = r.tap.events();
        // Lent: the epoch is over, and the next thing in the stream is the new one.
        REQUIRE(count(events, RecordKind::Stop) == 1);
        const std::size_t stop = *nth(events, RecordKind::Stop);
        const std::size_t begin = *nth(events, RecordKind::Begin, 1);
        CHECK(begin == stop + 1);
        CHECK(events[stop].record.arg == 1);
        const sidout::Marker& marker = events[begin].marker;
        CHECK(marker.epoch == 2);
        // At the target, give or take the chunk the engine had staged.
        const double target = 10.0 * rate * cyclesPerFrame;
        CHECK(static_cast<double>(marker.cycle) >= target);
        CHECK(static_cast<double>(marker.cycle) < target + 0.02 * rate * cyclesPerFrame);
        // The registers as 10 s of the tune left them: a step of the sweep each PAL frame.
        CHECK(marker.registers[0][0x01] == 0x08);
        CHECK(marker.registers[0][0x04] == 0x21);
        CHECK(marker.registers[0][0x18] == 0x0F);
        const auto calls = static_cast<int>(marker.cycle / palFrameCycles % 256);
        CHECK(marker.registers[0][0x00] >= calls - 2);
        CHECK(marker.registers[0][0x00] <= calls + 2);
        // Nothing of the 10 s in between: the writes before stop early, the rest follow.
        for (std::size_t i = 0; i < events.size(); ++i) {
            if (events[i].kind == RecordKind::Write || events[i].kind == RecordKind::Clock) {
                if (i < stop) {
                    CHECK(static_cast<double>(events[i].record.cycle) < 2.0 * rate * cyclesPerFrame);
                } else {
                    CHECK(events[i].record.cycle >= marker.cycle);
                    CHECK(events[i].record.arg == 2);
                }
            }
        }
        checkCyclesInOrder(events);
    }
    SUBCASE("backward: a new session from the start")
    {
        REQUIRE(sink.waitForFrames(rate * 2));
        player.seek(1000);
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 2));
        const std::vector<Event> events = r.tap.events();
        const std::size_t begin = *nth(events, RecordKind::Begin, 1);
        // Replaced, not lent: the Begin alone ends the epoch before.
        CHECK(count(events, RecordKind::Stop) == 0);
        const sidout::Marker& marker = events[begin].marker;
        CHECK(marker.epoch == 2);
        const double target = 1.0 * rate * cyclesPerFrame;
        CHECK(static_cast<double>(marker.cycle) >= target);
        CHECK(static_cast<double>(marker.cycle) < target + 0.02 * rate * cyclesPerFrame);
        for (std::size_t i = begin + 1; i < events.size(); ++i) {
            if (events[i].kind == RecordKind::Write) {
                CHECK(events[i].record.cycle >= marker.cycle);
            }
        }
        checkCyclesInOrder(events);
    }
    // A seek never resets the chips.
    CHECK(r.stream.resetRequests() == resets);
}

TEST_CASE("Player sends a Sync when an engine switch has crossfaded")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), switchSinkSpeed);
    const auto data = makeSweepPsid();
    const EngineSettings before = resid();
    EngineSettings after = resid();
    SUBCASE("another chip model")
    {
        after.chip = ChipModel::Mos8580;
    }
    SUBCASE("another engine")
    {
        after = engineSettings(Engine::ReSidFp);
    }
    SUBCASE("the filter off: the tee sees masked writes")
    {
        after.sound.filter = false;
    }
    player.setEngineSettings(before);
    player.load(data);
    REQUIRE(sink.waitForFrames(rate / 4));
    const std::uint32_t resets = r.stream.resetRequests();

    player.setEngineSettings(after);
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.engine == after && !s.busy; }));
    REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Sync) == 1; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 2));
    const std::vector<Event> events = r.tap.events();

    CHECK(count(events, RecordKind::Begin) == 1);
    CHECK(count(events, RecordKind::Stop) == 0);
    REQUIRE(count(events, RecordKind::Sync) == 1);
    const sidout::Marker& sync = events[*nth(events, RecordKind::Sync)].marker;
    CHECK(sync.epoch == 1); // the same epoch: the tune plays on
    CHECK(sync.cycle > 0);
    CHECK(sync.format.chips == 1);
    CHECK(sync.format.models[0] ==
          (after.chip == ChipModel::Mos8580 ? sidout::SidModel::Mos8580 : sidout::SidModel::Mos6581));
    CHECK(sync.registers[0][0x04] == 0x21);
    CHECK(sync.registers[0][0x18] == 0x0F);
    // The incoming session's catch-up from frame 0 would show as cycles stepping back.
    checkCyclesInOrder(events);
    checkClocksBoundWrites(events);
    CHECK_FALSE(r.tap.clockSteppedBack());
    CHECK(r.stream.resetRequests() == resets);
    // The clock ran on through the hand-over, where neither session feeds the stream for
    // up to a chunk: a clock that stopped there would silence the SID device mid-tune.
    {
        const std::vector<SidClock> changes = r.tap.clockChanges();
        const auto started = std::find_if(changes.begin(), changes.end(),
                                          [](const SidClock& c) { return c.running; });
        REQUIRE(started != changes.end());
        CHECK(std::none_of(started, changes.end(), [](const SidClock& c) { return !c.running; }));
    }

    // The sweep goes on across the switch: a write of $D400 a frame, each one more. The
    // Sync's snapshot stands for the few a hand-over may skip.
    std::vector<SidRecord> sweep;
    for (const SidRecord& write : writesOf(events)) {
        if (write.reg == 0x00) {
            sweep.push_back(write);
        }
    }
    REQUIRE(sweep.size() > 20);
    std::size_t skipped = 0;
    for (std::size_t i = 1; i < sweep.size(); ++i) {
        // A few cycles either way: the interrupt waits for the instruction it lands in.
        const std::uint64_t frames = (sweep[i].cycle - sweep[i - 1].cycle + 8) / palFrameCycles;
        CHECK((sweep[i].cycle - sweep[i - 1].cycle + 8) % palFrameCycles <= 16);
        REQUIRE(frames >= 1);
        CHECK(sweep[i].value == static_cast<std::uint8_t>(sweep[i - 1].value + frames));
        skipped += frames - 1;
    }
    CHECK(skipped <= 1);
    // After the Sync, the writes are the new session's.
    const std::size_t at = *nth(events, RecordKind::Sync);
    CHECK(writesOf(events, at).size() > 10);
}

TEST_CASE("Player sends an End where the subtune ends, and takes it back with a Sync")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 1.0);
    const auto data = makeSweepPsid();
    SongEndOptions options;
    options.defaultLengthMs = 400;
    options.silenceSeconds = 0;
    options.advanceSubtunes = true;
    player.setSongEnd(options);
    player.setEngineSettings(resid());
    const double cyclesPerFrame = cyclesPerSample(resid(), ClockMode::Pal, rate);
    const auto endCycle = static_cast<std::uint64_t>(std::llround(0.4 * rate * cyclesPerFrame));

    SUBCASE("played out: the next subtune begins, after a reset request")
    {
        player.load(data);
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
        const std::vector<Event> events = r.tap.events();
        const std::size_t begin = *nth(events, RecordKind::Begin, 1);
        REQUIRE(count(events, RecordKind::End) >= 1);
        const std::size_t end = *nth(events, RecordKind::End);
        CHECK(end < begin);
        CHECK(events[end].record.cycle == endCycle);
        CHECK(events[end].record.arg == 1);
        CHECK(events[begin].marker.epoch == 2);
        CHECK(events[begin].marker.cycle == 0);
        // The engine ran at most a chunk past the end.
        for (std::size_t i = 0; i < begin; ++i) {
            if (events[i].kind == RecordKind::Write) {
                CHECK(static_cast<double>(events[i].record.cycle) <
                      static_cast<double>(endCycle) + 0.02 * rate * cyclesPerFrame);
            }
        }
        // The load, and the advance at the end.
        CHECK(r.stream.resetRequests() >= 2);
    }
    SUBCASE("revoked by a later end: a Sync, and the writes go on")
    {
        player.load(data);
        REQUIRE(sink.waitForFrames(rate * 3 / 10));
        sink.setRunning(false); // 300 ms heard, and the ring holds 150 more: the end is rendered
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::End) == 1; }));
        std::this_thread::sleep_for(50ms);
        CHECK(count(r.tap.events(), RecordKind::Sync) == 0);

        SongEndOptions forever = options;
        forever.playForever = true;
        player.setSongEnd(forever);
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Sync) == 1; }));
        sink.setRunning(true);
        REQUIRE(sink.waitForFrames(rate));
        const std::vector<Event> events = r.tap.events();
        const std::size_t end = *nth(events, RecordKind::End);
        const std::size_t sync = *nth(events, RecordKind::Sync);
        CHECK(count(events, RecordKind::End) == 1);
        CHECK(count(events, RecordKind::Begin) == 1);
        CHECK(end < sync);
        CHECK(events[end].record.cycle == endCycle);
        CHECK(events[sync].marker.epoch == 1);
        CHECK(events[sync].marker.cycle >= endCycle);
        CHECK(writesOf(events, sync).size() > 10);
        for (const SidRecord& write : writesOf(events, sync)) {
            CHECK(write.cycle >= events[sync].marker.cycle);
        }
    }
    SUBCASE("a SetEnd for an end not reached changes nothing in the stream")
    {
        options.defaultLengthMs = 60'000;
        player.setSongEnd(options);
        player.load(data);
        REQUIRE(sink.waitForFrames(rate / 4));
        options.defaultLengthMs = 30'000;
        player.setSongEnd(options);
        REQUIRE(waitUntilIdle(player));
        REQUIRE(sink.waitForFrames(rate / 2));
        const std::vector<Event> events = r.tap.events();
        CHECK(count(events, RecordKind::Sync) == 0);
        CHECK(count(events, RecordKind::End) == 0);
    }
}

TEST_CASE("Player sends a Stop when the emulation fails")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 4.0);
    PsidOptions options;
    options.init = jamInit;
    options.play = jamPlay;
    player.setEngineSettings(resid());
    player.load(makePsid(options));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.errorCount == 1 && s.state == PlayState::Stopped && !s.busy;
    }));
    REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Stop) == 1; }));
    REQUIRE(r.tap.waitForClock([](const SidClock& c) { return !c.running; }));
    std::vector<Event> events = r.tap.events();
    CHECK(events.back().kind == RecordKind::Stop);
    CHECK(events.back().record.arg == 1);
    const std::uint32_t resets = r.stream.resetRequests();

    // Play restarts the subtune: a reset request and a new epoch (which jams again).
    player.play();
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) {
        return s.errorCount == 2 && s.state == PlayState::Stopped && !s.busy;
    }));
    REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Stop) == 2; }));
    events = r.tap.events();
    CHECK(count(events, RecordKind::Begin) == 2);
    CHECK(events.back().record.arg == 2);
    CHECK(r.stream.resetRequests() == resets + 1);
}

TEST_CASE("Player sends a Stop when a device change makes the session stale")
{
    StreamRig r(/*startDevice=*/true);
    Player& player = *r.rig.player;
    player.setEngineSettings(resid());
    player.load(makeSweepPsid());
    REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.running; }));
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 300; }));
    const std::uint32_t resets = r.stream.resetRequests();

    SUBCASE("the same format: the session lives on, and only the running gate shows it")
    {
        REQUIRE(player.openOutput(outputParams()));
        REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.positionMs > 600; }));
        REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.running; }));
        const std::vector<Event> events = r.tap.events();
        CHECK(count(events, RecordKind::Begin) == 1);
        CHECK(count(events, RecordKind::Stop) == 0);
        CHECK(count(events, RecordKind::Sync) == 0);
        // Parked, it wasn't running.
        const std::vector<SidClock> changes = r.tap.clockChanges();
        const auto running = static_cast<std::size_t>(std::count_if(
            changes.begin(), changes.end(), [](const SidClock& c) { return c.running; }));
        CHECK(running >= 2);
    }
    SUBCASE("another rate: Stop, then the recreated session begins where it was heard")
    {
        REQUIRE(player.openOutput(outputParams(44100)));
        REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
        REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.running && c.epoch == 2; }));
        const std::vector<Event> events = r.tap.events();
        REQUIRE(count(events, RecordKind::Stop) == 1);
        const std::size_t stop = *nth(events, RecordKind::Stop);
        const std::size_t begin = *nth(events, RecordKind::Begin, 1);
        CHECK(begin == stop + 1);
        // Where it was, not from the start: 0.3 s is 295,574 cycles.
        CHECK(events[begin].marker.cycle > 250'000);
        checkCyclesInOrder(events);
    }
    CHECK(r.stream.resetRequests() == resets); // not a start from the subtune's beginning
}

TEST_CASE("Player's SID clock runs only while the tune is heard")
{
    StreamRig r(/*startDevice=*/true);
    Player& player = *r.rig.player;
    Tap& tap = r.tap;
    player.setEngineSettings(resid());
    const auto running = [](const SidClock& c) { return c.running; };
    const auto stopped = [](const SidClock& c) { return !c.running; };

    CHECK_FALSE(tap.clock().running);
    player.load(makeSweepPsid());
    REQUIRE(tap.waitForClock(running));
    CHECK(tap.clock().epoch == 1);
    // The clock was published with its epoch before it ran.
    const std::vector<SidClock> start = tap.clockChanges();
    const auto first = std::find_if(start.begin(), start.end(),
                                    [](const SidClock& c) { return c.epoch == 1; });
    REQUIRE(first != start.end());
    CHECK_FALSE(first->running);
    CHECK(first->cycle == 0);

    // It follows the audible position, with the host's clock beside it.
    const SidClock a = tap.clock();
    std::this_thread::sleep_for(200ms);
    const SidClock b = tap.clock();
    CHECK(b.cycle > a.cycle);
    CHECK(b.hostNs > a.hostNs);
    const double cycles = static_cast<double>(b.cycle - a.cycle);
    const double seconds = static_cast<double>(b.hostNs - a.hostNs) / 1e9;
    if (realtimeChecks()) {
        CHECK(cycles / seconds == doctest::Approx(985248.6).epsilon(0.25));
    }
    const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
    CHECK(b.hostNs <= now);
    CHECK(now - b.hostNs < 1'000'000'000);
    const double cyclesPerFrame = cyclesPerSample(resid(), ClockMode::Pal, rate);
    const PlayerSnapshot& snapshot = player.snapshot();
    const SidClock c = tap.clock();
    // The same position the UI shows, within what a few loops and a device period move.
    CHECK(std::abs(static_cast<double>(c.cycle) -
                   static_cast<double>(snapshot.positionFrames) * cyclesPerFrame) < 100'000.0);

    const std::uint32_t resets = r.stream.resetRequests();
    SUBCASE("pause and play")
    {
        player.pause();
        REQUIRE(tap.waitForClock(stopped, 1s));
        const std::uint64_t at = tap.clock().cycle;
        std::this_thread::sleep_for(100ms);
        CHECK_FALSE(tap.clock().running);
        CHECK(tap.clock().cycle - at < 20'000); // the fade-out and a period in flight
        player.play();
        REQUIRE(tap.waitForClock(running, 1s));
        CHECK(tap.clock().epoch == 1);
        CHECK(tap.clock().cycle >= at);
        CHECK(r.stream.resetRequests() == resets);
        CHECK(count(tap.events(), RecordKind::Begin) == 1);
        CHECK(count(tap.events(), RecordKind::Stop) == 0);
    }
    SUBCASE("a hold")
    {
        const std::uint32_t hold = r.rig.output.hold();
        REQUIRE(tap.waitForClock(stopped, 1s));
        r.rig.output.releaseHold(hold);
        REQUIRE(tap.waitForClock(running, 1s));
        CHECK(tap.clock().epoch == 1);
    }
    SUBCASE("stop: a reset request, and a new epoch that waits for play")
    {
        player.stop();
        REQUIRE(waitUntilIdle(player));
        REQUIRE(tap.waitForClock([](const SidClock& k) { return k.epoch == 2; }));
        std::this_thread::sleep_for(100ms);
        CHECK_FALSE(tap.clock().running);
        CHECK(tap.clock().cycle == 0);
        CHECK(r.stream.resetRequests() == resets + 1);
        const std::vector<Event> events = tap.events();
        CHECK(count(events, RecordKind::Begin) == 2);
        CHECK(events[*nth(events, RecordKind::Begin, 1)].marker.cycle == 0);
        player.play();
        REQUIRE(tap.waitForClock(running, 2s));
        CHECK(tap.clock().epoch == 2);
        CHECK(r.stream.resetRequests() == resets + 1);
    }
    SUBCASE("the output closed")
    {
        player.closeOutput();
        REQUIRE(tap.waitForClock(stopped, 1s));
        std::this_thread::sleep_for(50ms);
        CHECK_FALSE(tap.clock().running);
        CHECK(count(tap.events(), RecordKind::Stop) == 0); // the session lives on
    }
    CHECK_FALSE(tap.clockSteppedBack());
}

TEST_CASE("Player's SID clock starts once the device has played its own buffer out")
{
    // The test is the device here: it reads the ring by hand.
    StreamRig r;
    Player& player = *r.rig.player;
    AudioRing& ring = r.rig.output.ring();
    player.setEngineSettings(resid());
    player.load(makeSweepPsid());
    // The device applies the flush; then the hold lifts.
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (player.snapshot().busy && std::chrono::steady_clock::now() < deadline) {
        ring.applyPendingFlush();
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE_FALSE(player.snapshot().busy);
    const std::size_t latency = player.snapshot().outputLatencyFrames;
    MESSAGE("device latency " << latency << " frames");
    REQUIRE(latency >= 2);
    REQUIRE(latency < rate / 10);
    const double cyclesPerFrame = cyclesPerSample(resid(), ClockMode::Pal, rate);
    std::vector<float> scratch(rate * 2);

    // Nothing read: the first frame is still on its way through the device.
    REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.epoch == 1; }));
    std::this_thread::sleep_for(300ms);
    CHECK_FALSE(r.tap.clock().running);
    CHECK(r.tap.clock().cycle == 0);

    REQUIRE(ring.read(scratch.data(), latency - 1) == latency - 1);
    std::this_thread::sleep_for(600ms); // the render thread backs off while little is read
    CHECK_FALSE(r.tap.clock().running);
    CHECK(r.tap.clock().cycle == 0);

    // Exactly the latency: frame 0 is heard now.
    REQUIRE(ring.read(scratch.data(), 1) == 1);
    REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.running; }, 2s));
    CHECK(r.tap.clock().cycle == 0);

    REQUIRE(ring.read(scratch.data(), 480) == 480);
    const auto expected = static_cast<std::uint64_t>(std::llround(480 * cyclesPerFrame));
    REQUIRE(r.tap.waitForClock([&](const SidClock& c) { return c.cycle == expected; }, 2s));
    CHECK(r.tap.clock().running);
}

TEST_CASE("Player asks for a chip reset when a subtune will play from its start")
{
    StreamRig r;
    Player& player = *r.rig.player;
    // The switch to the 8580 below catches up with playback: the sink's speed for that.
    RingSink sink(r.rig.output.ring(), switchSinkSpeed);
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    const auto idle = [&] {
        REQUIRE(waitUntilIdle(player));
        return r.stream.resetRequests();
    };

    // Nothing loaded: nothing to stop or restart.
    player.stop();
    CHECK(idle() == 0);
    player.play();

    player.load(data);
    CHECK(idle() == 1);
    REQUIRE(sink.waitForFrames(rate / 4));

    player.selectSubtune(2);
    CHECK(idle() == 2);
    player.nextSubtune();
    CHECK(idle() == 3);
    player.previousSubtune();
    CHECK(idle() == 4);
    player.stop();
    CHECK(idle() == 5);
    player.play();
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    CHECK(idle() == 5);

    // None of these starts a subtune over.
    player.seek(3000);
    CHECK(idle() == 5);
    player.seek(500);
    CHECK(idle() == 5);
    player.pause();
    std::this_thread::sleep_for(30ms);
    player.play();
    CHECK(idle() == 5);
    EngineSettings other = resid();
    other.chip = ChipModel::Mos8580;
    player.setEngineSettings(other);
    REQUIRE(waitForSnapshot(player, [&](const PlayerSnapshot& s) { return s.engine == other && !s.busy; }));
    CHECK(idle() == 5);

    // A load that fails still asked: what played was silenced for it, and comes back.
    const std::vector<std::uint8_t> junk(500, 0x42);
    player.load(junk, "junk.sid");
    CHECK(idle() == 6);

    // Every one of them began an epoch; the failed load began none.
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    const std::vector<Event> events = r.tap.events();
    CHECK(count(events, RecordKind::Begin) == 7); // load, 3 subtunes, stop, 2 seeks
    CHECK(count(events, RecordKind::Sync) == 1);  // the engine switch
    checkCyclesInOrder(events);
}

TEST_CASE("Player stops the stream when it is detached, and joins it again mid-tune")
{
    SidStream stream;
    Tap tap(stream);
    Rig rig;
    Player& player = *rig.player;
    RingSink sink(rig.output.ring(), 4.0);
    const auto data = makeSweepPsid();
    player.setEngineSettings(resid());
    player.attachSidStream(&stream);
    player.load(data);
    REQUIRE(sink.waitForFrames(rate / 2));
    REQUIRE(tap.waitForClock([](const SidClock& c) { return c.running; }));

    player.detachSidStream();
    // All of it is in the stream when the call returns.
    std::this_thread::sleep_for(20ms);
    std::vector<Event> events = tap.events();
    const std::size_t atDetach = tap.records().size();
    REQUIRE(!events.empty());
    CHECK(events.back().kind == RecordKind::Stop);
    CHECK(events.back().record.arg == 1);
    CHECK_FALSE(tap.clock().running);

    // The tune plays on, and none of it reaches the stream: not its writes, and not the
    // requests of what follows.
    const std::size_t heard = sink.framesRead();
    REQUIRE(sink.waitForFrames(heard + rate / 2));
    player.selectSubtune(2);
    REQUIRE(waitUntilIdle(player));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    CHECK(tap.records().size() == atDetach);
    CHECK(stream.sizeApprox() == 0);
    CHECK(stream.resetRequests() == 1); // the load's
    CHECK_FALSE(tap.clock().running);

    SUBCASE("attached again: the session, made without the tee, is recreated where it is")
    {
        const std::uint64_t position = player.snapshot().positionFrames;
        REQUIRE(position > rate / 8);
        player.attachSidStream(&stream);
        REQUIRE(tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
        REQUIRE(waitUntilIdle(player));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
        events = tap.events();
        const sidout::Marker& begin = events[*nth(events, RecordKind::Begin, 1)].marker;
        CHECK(begin.epoch == 2);
        // Where it played (subtune 2: the frequency's high byte is $10), not from frame 0.
        const double cyclesPerFrame = cyclesPerSample(resid(), ClockMode::Pal, rate);
        CHECK(static_cast<double>(begin.cycle) >= static_cast<double>(position - rate / 20) * cyclesPerFrame);
        CHECK(begin.registers[0][0x01] == 0x10);
        CHECK(begin.registers[0][0x04] == 0x21);
        CHECK(player.snapshot().positionFrames >= position - rate / 20);
        CHECK(player.snapshot().subtune == 2);
        CHECK(player.snapshot().state == PlayState::Playing);
        CHECK(writesOf(events, *nth(events, RecordKind::Begin, 1)).size() > 5);
        CHECK(stream.resetRequests() == 1); // recreated, not restarted
        CHECK(count(events, RecordKind::Stop) == 1);
    }
    SUBCASE("a session with the tee joins without being recreated")
    {
        player.attachSidStream(&stream);
        player.selectSubtune(3);
        REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 3 && !s.busy; }));
        REQUIRE(tap.waitForClock([](const SidClock& c) { return c.running; }));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 2));
        player.detachSidStream();
        std::this_thread::sleep_for(20ms);
        const std::size_t begins = count(tap.events(), RecordKind::Begin);
        const std::uint64_t position = player.snapshot().positionFrames;

        // The other stream gets the tune from where it is, at once.
        SidStream second;
        Tap secondTap(second);
        const Detach detach{player}; // also when a REQUIRE below leaves early
        player.attachSidStream(&second);
        REQUIRE(secondTap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 1; }));
        REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
        events = secondTap.events();
        REQUIRE(events[0].kind == RecordKind::Begin);
        CHECK(events[0].marker.epoch == 1);
        CHECK(events[0].marker.cycle > 0);
        CHECK(events[0].marker.registers[0][0x01] == 0x18); // subtune 3
        CHECK(writesOf(events).size() > 5);
        checkCyclesInOrder(events);
        CHECK(player.snapshot().positionFrames >= position);
        CHECK(count(tap.events(), RecordKind::Begin) == begins); // nothing more in the first
        player.detachSidStream();
    }
}

TEST_CASE("Player prepared for a stream: what plays joins one attached later without being recreated")
{
    SidStream stream;
    SidStream second;
    Rig rig;
    Player& player = *rig.player;
    RingSink sink(rig.output.ring(), 4.0);
    player.setEngineSettings(resid());
    // No stream yet, but sessions get the tee from here on.
    player.prepareSidStream(true);
    player.load(makeSweepPsid());
    REQUIRE(sink.waitForFrames(rate / 2));
    const std::uint64_t position = player.snapshot().positionFrames;

    const Detach detach{player};
    player.attachSidStream(&stream);
    // The Begin is in the stream when the call returns: the render thread wrote it while
    // it took the stream. A session made without the tee would come back from the worker
    // first, recreated and run forward to here.
    std::array<SidRecord, 64> first{};
    REQUIRE(stream.drain(first) >= 1 + sidout::sidRegisterCount);
    CHECK(first[0].kind == RecordKind::Begin);
    CHECK(first[0].cycle > 0);
    CHECK(player.snapshot().state == PlayState::Playing);

    Tap tap(stream);
    REQUIRE(tap.waitForClock([](const SidClock& c) { return c.running; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    const std::vector<Event> events = tap.events();
    CHECK(count(events, RecordKind::Begin) == 0);  // no second one
    CHECK(count(events, RecordKind::Stop) == 0);
    CHECK(writesOf(events).size() > 5);
    CHECK(stream.resetRequests() == 0);
    CHECK(player.snapshot().positionFrames >= position);

    // Not prepared any more, and detached: the next session has no tee again.
    player.detachSidStream();
    player.prepareSidStream(false);
    player.selectSubtune(2);
    REQUIRE(waitForSnapshot(player, [](const PlayerSnapshot& s) { return s.subtune == 2 && !s.busy; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    player.attachSidStream(&second);
    std::array<SidRecord, 64> none{};
    CHECK(second.drain(none) == 0);  // it comes once the worker has recreated the session
    Tap secondTap(second);
    REQUIRE(secondTap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 1; }));
    player.detachSidStream();
}

TEST_CASE("Player sends a Begin when the stream's reader asks for one")
{
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), 4.0);
    player.setEngineSettings(resid());
    player.load(makeSweepPsid());
    REQUIRE(sink.waitForFrames(rate / 2));
    REQUIRE(count(r.tap.events(), RecordKind::Begin) == 1);

    r.stream.requestBegin(); // a unit plugged in again
    REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Begin) == 2; }));
    REQUIRE(sink.waitForFrames(sink.framesRead() + rate / 4));
    const std::vector<Event> events = r.tap.events();
    const sidout::Marker& begin = events[*nth(events, RecordKind::Begin, 1)].marker;
    CHECK(begin.epoch == 2);
    CHECK(begin.cycle > 0);
    CHECK(begin.registers[0][0x04] == 0x21);
    CHECK(count(events, RecordKind::Begin) == 2);
    CHECK(count(events, RecordKind::Stop) == 0);
    checkCyclesInOrder(events);
    REQUIRE(r.tap.waitForClock([](const SidClock& c) { return c.epoch == 2 && c.running; }));
}

TEST_CASE("Player sends a Sync after the stream overflowed")
{
    // A play routine that writes $D400 256 times a frame, 12,800 writes a second, fills
    // the 16,384 slots in little over a second:
    //
    //   play:  ldx #$00       A2 00
    //   loop:  stx $d400      8E 00 D4
    //          dex            CA
    //          bne loop       D0 FA
    //          rts            60
    static constexpr std::uint8_t busyPlay[] = {0xA2, 0x00, 0x8E, 0x00, 0xD4, 0xCA, 0xD0, 0xFA, 0x60};
    PsidOptions options;
    options.play = busyPlay;
    StreamRig r;
    Player& player = *r.rig.player;
    RingSink sink(r.rig.output.ring(), sanitizedBuild ? 0.5 : 2.0);
    player.setEngineSettings(resid());
    r.tap.setDraining(false);
    player.load(makePsid(options));
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (r.stream.lostRecords() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    REQUIRE(r.stream.lostRecords() > 0);
    // Writes stop short of the marker reserve.
    CHECK(r.stream.sizeApprox() <= sidout::streamCapacity - sidout::streamMarkerReserve + sidout::maxMarkerRecords);

    r.tap.setDraining(true);
    REQUIRE(r.tap.waitForEvents([](const auto& e) { return count(e, RecordKind::Sync) >= 1; }));
    const std::size_t heard = sink.framesRead();
    REQUIRE(sink.waitForFrames(heard + rate));
    const std::vector<Event> events = r.tap.events();
    const std::size_t sync = *nth(events, RecordKind::Sync);
    CHECK(events[sync].marker.epoch == 1);
    CHECK(events[sync].marker.registers[0][0x04] == 0x21);
    CHECK(writesOf(events, sync).size() > 10);
    CHECK(count(events, RecordKind::Begin) == 1);
    checkCyclesInOrder(events);
}

} // namespace
} // namespace flipsid
