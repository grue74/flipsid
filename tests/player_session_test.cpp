// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/player's building blocks: tune files, sessions and the stream map, without threads.

#include "fixtures/psid_fixture.h"
#include "fixtures/sanitizers.h"
#include "fixtures/temp_dir.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/player/session.h>
#include <flipsid/player/stream_map.h>
#include <flipsid/player/tune_files.h>

#include <doctest/doctest.h>
#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

TuneFiles memoryFiles(const std::vector<std::uint8_t>& data)
{
    TuneFiles files;
    files.name = "tune.sid";
    files.data = data;
    return files;
}

std::unique_ptr<Session> makeSession(const TuneFiles& files, Engine engine, std::uint32_t subtune = 1,
                                     std::uint32_t channels = 2)
{
    SessionParams params;
    params.files = &files;
    params.subtune = subtune;
    params.settings.sound = defaultSound(engine);
    params.sampleRate = 48000;
    params.channels = channels;
    params.powerOnDelay = 100;
    std::string error;
    auto session = Session::create(params, error);
    REQUIRE_MESSAGE(session != nullptr, error);
    return session;
}

std::vector<float> take(Session& session, std::size_t frames)
{
    const std::uint32_t channels = session.info().channels;
    std::vector<float> out;
    while (out.size() < frames * channels) {
        if (session.stagedFrames() == 0) {
            REQUIRE(session.refill());
        }
        const std::size_t n = std::min(session.stagedFrames(), frames - out.size() / channels);
        out.insert(out.end(), session.stagedData(), session.stagedData() + n * channels);
        session.consume(n);
    }
    return out;
}

TEST_CASE("mixChips mixes the chips like libsidplayfp, without wrapping around")
{
    const short a[] = {16384, -32768, 0};
    const short b[] = {32767, 32767, 0};
    const short c[] = {32767, 32767, 16384};
    const short* one[] = {a};
    const short* three[] = {c, c, c};
    const float r2 = 1.0f / std::sqrt(2.0f);
    const float r3 = 1.0f / std::sqrt(3.0f);

    SUBCASE("one chip goes to both channels as it is")
    {
        std::vector<float> out(6);
        mixChips(one, ChipMix::make(1, true), out.data(), 2, 3);
        CHECK(out == std::vector<float>{0.5f, 0.5f, -1.0f, -1.0f, 0.0f, 0.0f});
    }
    SUBCASE("two chips: 1.0 and 0.5 per side, over sqrt(2)")
    {
        const short* two[] = {a, b};
        std::vector<float> out(6);
        mixChips(two, ChipMix::make(2, true), out.data(), 2, 3);
        CHECK(out[0] == doctest::Approx((0.5 + 0.5 * 32767.0 / 32768.0) * r2));
        CHECK(out[1] == doctest::Approx((0.25 + 32767.0 / 32768.0) * r2));
        CHECK(out[2] == doctest::Approx((-1.0 + 0.5 * 32767.0 / 32768.0) * r2));
    }
    SUBCASE("three loud chips go past full scale instead of wrapping to negative")
    {
        std::vector<float> out(6);
        mixChips(three, ChipMix::make(3, true), out.data(), 2, 3);
        // libsidplayfp's int16 mixer turned 2.5 x 32767 / sqrt(3) into a negative number.
        CHECK(out[0] == doctest::Approx(2.5 * 32767.0 / 32768.0 * r3));
        CHECK(out[0] > 1.0f);
        CHECK(out[1] == out[0]);
        CHECK(out[4] == doctest::Approx(2.5 * 0.5 * r3));
    }
    SUBCASE("mono: every chip at the same gain")
    {
        std::vector<float> out(3);
        mixChips(three, ChipMix::make(3, false), out.data(), 1, 3);
        CHECK(out[0] == doctest::Approx(3.0 * 32767.0 / 32768.0 * r3));
        CHECK(out[2] == doctest::Approx(1.5 * r3));
    }
    SUBCASE("four output channels leave the rest silent")
    {
        std::vector<float> out(12, 9.0f);
        mixChips(one, ChipMix::make(1, true), out.data(), 4, 3);
        CHECK(out == std::vector<float>{0.5f, 0.5f, 0.0f, 0.0f, -1.0f, -1.0f, 0.0f, 0.0f,
                                        0.0f, 0.0f, 0.0f, 0.0f});
    }
}

TEST_CASE("powerOnDelayFor is fixed per MD5 and within libsidplayfp's range")
{
    // A copy: the constant has no out-of-class definition, so CHECK can't bind to it.
    const unsigned maxDelay = SidConfig::MAX_POWER_ON_DELAY;
    const std::uint16_t a = powerOnDelayFor("0123456789abcdef0123456789abcdef");
    CHECK(a == powerOnDelayFor("0123456789abcdef0123456789abcdef"));
    CHECK(a <= maxDelay);
    CHECK(powerOnDelayFor("fedcba9876543210fedcba9876543210") <= maxDelay);
}

TEST_CASE("Tune files are read from disk once and parsed from memory")
{
    const auto data = makeSweepPsid();
    const TempDir dir;
    const auto path = dir / "sweep.sid";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }

    TuneFiles files;
    std::string error;
    REQUIRE_MESSAGE(readTuneFile(path.string(), files, error), error);
    CHECK(files.data == data);
    CHECK(files.readCompanionsFromDisk);

    auto tune = parseTune(files, error);
    REQUIRE_MESSAGE(tune != nullptr, error);
    CHECK(tune->getInfo()->songs() == 3);
    CHECK_FALSE(files.readCompanionsFromDisk);
    CHECK(files.companions.empty()); // a PSID needs none

    // Later parses work without the file.
    std::filesystem::remove(path);
    const TuneFiles& constFiles = files;
    auto again = parseTune(constFiles, error);
    REQUIRE_MESSAGE(again != nullptr, error);
    char md5a[SidTune::MD5_LENGTH + 1] = {};
    char md5b[SidTune::MD5_LENGTH + 1] = {};
    tune->createMD5New(md5a);
    again->createMD5New(md5b);
    CHECK(std::string(md5a) == md5b);
}

TEST_CASE("Tune files report what's wrong")
{
    const TempDir dir;
    TuneFiles files;
    std::string error;

    SUBCASE("a missing file")
    {
        CHECK_FALSE(readTuneFile((dir / "does-not-exist.sid").string(), files, error));
        CHECK_FALSE(error.empty());
    }
    SUBCASE("a folder")
    {
        CHECK_FALSE(readTuneFile(dir.path().string(), files, error));
        CHECK(error.find("folder") != std::string::npos);
    }
    SUBCASE("an empty file")
    {
        const auto path = dir / "empty.sid";
        std::ofstream(path).close();
        CHECK_FALSE(readTuneFile(path.string(), files, error));
        CHECK(error.find("empty") != std::string::npos);
    }
    SUBCASE("a file too large to be a tune")
    {
        const auto path = dir / "big.sid";
        {
            std::ofstream out(path, std::ios::binary);
            const std::vector<char> block(1024 * 1024, 0x55);
            for (int i = 0; i < 4; ++i) {
                out.write(block.data(), static_cast<std::streamsize>(block.size()));
            }
            out.put(0x55); // 4 MB + 1 byte
        }
        CHECK_FALSE(readTuneFile(path.string(), files, error));
        CHECK(error.find("too large") != std::string::npos);
    }
    SUBCASE("a name that isn't UTF-8: an error, not an exception")
    {
        // POSIX file names are bytes (the file just isn't there); Windows converts to
        // UTF-16, which is where it used to throw.
        CHECK_FALSE(readTuneFile((dir.path().string() + "/\xff\xfe.sid"), files, error));
        CHECK_FALSE(error.empty());
    }
    SUBCASE("not a tune")
    {
        files.name = "junk.sid";
        files.data = std::vector<std::uint8_t>(300, 0x55);
        CHECK(parseTune(files, error) == nullptr);
        CHECK_FALSE(error.empty());
    }
    SUBCASE("a PSID whose data offset is past the end: refused before libsidplayfp (#474)")
    {
        // libsidplayfp 3.1.1 takes the header's data offset unchecked and reads past the
        // buffer (ASan caught it); the refusal here is what keeps that out.
        files.name = "offset.sid";
        files.data = makePsid();
        const std::size_t size = files.data.size();
        for (const std::size_t offset : {size + 1, size, size - 1, std::size_t{0xffff}}) {
            files.data[6] = static_cast<std::uint8_t>(offset >> 8);
            files.data[7] = static_cast<std::uint8_t>(offset & 0xff);
            CAPTURE(offset);
            CHECK(parseTune(files, error) == nullptr);
            CHECK(error.find("data offset") != std::string::npos);
        }
        // Two bytes of data with the header's load address 0: those are the load address,
        // and libsidplayfp then reads two more after them, past the end.
        files.data[6] = static_cast<std::uint8_t>((size - 2) >> 8);
        files.data[7] = static_cast<std::uint8_t>((size - 2) & 0xff);
        CHECK(parseTune(files, error) == nullptr);
        CHECK(error.find("data offset") != std::string::npos);
        // With a load address in the header, the same two bytes are data: libsidplayfp's to
        // judge, not a read past the end.
        files.data[8] = 0x10;
        files.data[9] = 0x00;
        error.clear();
        parseTune(files, error);
        CHECK(error.find("data offset") == std::string::npos);
    }
    SUBCASE("a PSID with odd but legal addresses still loads")
    {
        // Load 0 (the address from the data's first two bytes, as the fixture has it) and
        // play 0 (the init routine installs its own interrupt): legal, and nothing the
        // offset check should mind.
        files.name = "odd.sid";
        files.data = makePsid();
        files.data[0x0c] = 0;
        files.data[0x0d] = 0;
        CHECK_MESSAGE(parseTune(files, error) != nullptr, error);
    }
    SUBCASE("a MUS tune whose name has no dot: an error, not an exception")
    {
        files.name = "MUSTUNE";
        files.data.assign(std::begin(musTuneData), std::end(musTuneData));
        CHECK(parseTune(files, error) == nullptr);
        CHECK_FALSE(error.empty());
    }
    SUBCASE("the same tune with an extension plays")
    {
        files.name = "tune.mus";
        files.data.assign(std::begin(musTuneData), std::end(musTuneData));
        CHECK_MESSAGE(parseTune(files, error) != nullptr, error);
    }
}

TEST_CASE("A session describes what it emulates")
{
    const auto data = makeSweepPsid(3, 2);
    const TuneFiles files = memoryFiles(data);

    SUBCASE("the start subtune by default")
    {
        auto session = makeSession(files, Engine::ReSidFp, 0);
        CHECK(session->info().subtune == 2);
    }
    SUBCASE("a chosen subtune, chips and clock from the header")
    {
        auto session = makeSession(files, Engine::ReSid, 3);
        const SessionInfo& info = session->info();
        CHECK(info.subtune == 3);
        CHECK(info.sampleRate == 48000);
        CHECK(info.channels == 2);
        CHECK(info.sidCount == 1);
        CHECK(info.chips[0] == ChipModel::Mos6581);
        CHECK(info.clock == ClockMode::Pal);
        CHECK(info.settings.sound.engine() == Engine::ReSid);
    }
    SUBCASE("forced chip and clock")
    {
        SessionParams params;
        params.files = &files;
        params.settings.chip = ChipModel::Mos8580;
        params.settings.clock = ClockMode::Ntsc;
        std::string error;
        auto session = Session::create(params, error);
        REQUIRE_MESSAGE(session != nullptr, error);
        CHECK(session->info().chips[0] == ChipModel::Mos8580);
        CHECK(session->info().clock == ClockMode::Ntsc);
    }
    SUBCASE("invalid settings fail with a reason")
    {
        SessionParams params;
        params.files = &files;
        std::get<ReSidFpSettings>(params.settings.sound.values).mos6581.filterCurve = 2.0;
        std::string error;
        CHECK(Session::create(params, error) == nullptr);
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("A session says why it emulates the chips and clock it does")
{
    // PSID flags: bits 2-3 the clock (1 PAL, 2 NTSC, 3 either), bits 4-5 the SID model and
    // bits 6-7 the second SID's (1 6581, 2 8580, 3 either); 0 is unknown.
    struct Case {
        const char* name;
        std::uint16_t flags;
        std::uint8_t secondSid;
        ChipModel chip;
        ClockMode clock;
        std::array<ChipModel, 2> chips;
        std::array<ModelOrigin, 2> chipOrigins;
        ClockMode playedClock;
        ModelOrigin clockOrigin;
    };
    using O = ModelOrigin;
    using C = ChipModel;
    const Case cases[] = {
        {"the header names both", 0x0014, 0, C::Auto, ClockMode::Auto, {C::Mos6581}, {O::Tune},
         ClockMode::Pal, O::Tune},
        {"the header says nothing", 0x0000, 0, C::Auto, ClockMode::Auto, {C::Mos6581},
         {O::Unknown}, ClockMode::Pal, O::Unknown},
        {"either chip, NTSC", 0x0038, 0, C::Auto, ClockMode::Auto, {C::Mos6581}, {O::Either},
         ClockMode::Ntsc, O::Tune},
        {"8580, either clock", 0x002C, 0, C::Auto, ClockMode::Auto, {C::Mos8580}, {O::Tune},
         ClockMode::Pal, O::Either},
        // libsidplayfp's speed string says "(PAL FIXED)" for this one.
        {"an NTSC 6581 tune forced to PAL and 8580", 0x0018, 0, C::Mos8580, ClockMode::Pal,
         {C::Mos8580}, {O::Forced}, ClockMode::Pal, O::Forced},
        {"a second SID that doesn't say copies the first", 0x0024, 0x42, C::Auto, ClockMode::Auto,
         {C::Mos8580, C::Mos8580}, {O::Tune, O::Unknown}, ClockMode::Pal, O::Tune},
        {"a second SID of its own", 0x0064, 0x42, C::Auto, ClockMode::Auto,
         {C::Mos8580, C::Mos6581}, {O::Tune, O::Tune}, ClockMode::Pal, O::Tune},
        {"forced chips on two SIDs", 0x0064, 0x42, C::Mos6581, ClockMode::Auto,
         {C::Mos6581, C::Mos6581}, {O::Forced, O::Forced}, ClockMode::Pal, O::Tune},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        PsidOptions options;
        options.flags = c.flags;
        options.secondSid = c.secondSid;
        const auto data = makePsid(options);
        const TuneFiles files = memoryFiles(data);
        SessionParams params;
        params.files = &files;
        params.settings.chip = c.chip;
        params.settings.clock = c.clock;
        std::string error;
        auto session = Session::create(params, error);
        REQUIRE_MESSAGE(session != nullptr, error);
        const SessionInfo& info = session->info();
        const std::uint32_t sids = c.secondSid != 0 ? 2 : 1;
        REQUIRE(info.sidCount == sids);
        for (std::uint32_t i = 0; i < sids; ++i) {
            CAPTURE(i);
            CHECK(info.chips[i] == c.chips[i]);
            CHECK(info.chipOrigins[i] == c.chipOrigins[i]);
        }
        CHECK(info.clock == c.playedClock);
        CHECK(info.clockOrigin == c.clockOrigin);
        // The clock decides the emulated cycles per frame too.
        CHECK(info.cyclesPerFrame ==
              doctest::Approx(cpuClockHz(c.playedClock) / 48000.0).epsilon(0.001));
    }
}

TEST_CASE("A session counts its frames")
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    auto session = makeSession(files, Engine::ReSidFp);
    CHECK(session->nextFrame() == 0);
    CHECK(session->stagedFrames() == 0);

    REQUIRE(session->refill());
    const std::size_t chunk = session->stagedFrames();
    // About 5000 cycles of a PAL C64 at 48 kHz.
    CHECK(chunk > 200);
    CHECK(chunk < 300);
    CHECK(session->nextFrame() == 0);
    session->consume(10);
    CHECK(session->nextFrame() == 10);
    CHECK(session->stagedFrames() == chunk - 10);
    session->consume(chunk - 10);
    CHECK(session->nextFrame() == chunk);
}

TEST_CASE("A session's timeline offset moves its positions, not its audio")
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    auto plain = makeSession(files, Engine::ReSid);
    CHECK(plain->info().cyclesPerFrame == doctest::Approx(cyclesPerSample(plain->info().settings,
                                                                          ClockMode::Pal, 48000)));
    REQUIRE(plain->fastForward(1000, {}) == Session::FastForward::Reached);
    const auto expected = take(*plain, 480);

    for (const std::int64_t offset : {std::int64_t{-100}, std::int64_t{250}}) {
        CAPTURE(offset);
        auto session = makeSession(files, Engine::ReSid);
        session->setTimelineOffset(offset);
        CHECK(session->info().timelineOffset == offset);
        CHECK(session->nextFrame() == static_cast<std::uint64_t>(std::max<std::int64_t>(offset, 0)));
        // A timeline target: the session's own frame 1000 is timeline frame 1000 + offset.
        REQUIRE(session->fastForward(static_cast<std::uint64_t>(1000 + offset), {}) ==
                Session::FastForward::Reached);
        CHECK(session->ownFrame() == 1000);
        CHECK(session->nextFrame() == static_cast<std::uint64_t>(1000 + offset));
        CHECK(take(*session, 480) == expected);
    }
}

TEST_CASE("Mono output from a session")
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    auto stereo = makeSession(files, Engine::ReSid, 1, 2);
    auto mono = makeSession(files, Engine::ReSid, 1, 1);
    const auto a = take(*stereo, 4800);
    const auto b = take(*mono, 4800);
    // One chip panned to the middle: both stereo channels carry the mono signal.
    for (std::size_t i = 0; i < 4800; i += 97) {
        REQUIRE(a[2 * i] == a[2 * i + 1]);
        REQUIRE(std::abs(a[2 * i] - b[i]) <= 1.0f / 32768.0f);
    }
}

// Fast-forwarding skips the mixing but must leave the emulation exactly where rendering
// would have: the frames after the target are the same either way.
TEST_CASE("Fast-forward lands exactly on the target, in the same state as rendering")
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    constexpr std::uint64_t target = 96000 + 123; // 2 s and a bit, not on a chunk boundary

    SUBCASE("reSID (deterministic): identical frames")
    {
        auto rendered = makeSession(files, Engine::ReSid);
        const auto all = take(*rendered, target + 4800);
        auto forwarded = makeSession(files, Engine::ReSid);
        REQUIRE(forwarded->fastForward(target, [] { return true; }) ==
                Session::FastForward::Reached);
        CHECK(forwarded->nextFrame() == target);
        const auto after = take(*forwarded, 4800);
        const std::vector<float> expected(all.begin() + static_cast<std::ptrdiff_t>(target * 2), all.end());
        CHECK(after == expected);
    }
    SUBCASE("reSIDfp: the same within its shared-dither noise")
    {
        auto rendered = makeSession(files, Engine::ReSidFp);
        const auto all = take(*rendered, target + 4800);
        auto forwarded = makeSession(files, Engine::ReSidFp);
        REQUIRE(forwarded->fastForward(target, [] { return true; }) ==
                Session::FastForward::Reached);
        const auto after = take(*forwarded, 4800);
        double maxDifference = 0.0;
        for (std::size_t i = 0; i < after.size(); ++i) {
            maxDifference = std::max<double>(maxDifference,
                                             std::abs(after[i] - all[target * 2 + i]));
        }
        CHECK(maxDifference * 32768 <= 16.0);
    }
}

TEST_CASE("Fast-forward stops when asked and can go on later")
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    auto session = makeSession(files, Engine::ReSidFp);
    int calls = 0;
    CHECK(session->fastForward(48000, [&] { return ++calls < 3; }) == Session::FastForward::Stopped);
    CHECK(session->nextFrame() > 0);
    CHECK(session->nextFrame() < 48000);
    CHECK(session->fastForward(48000, {}) == Session::FastForward::Reached);
    CHECK(session->nextFrame() == 48000);
    // Already there: nothing to do.
    CHECK(session->fastForward(1000, {}) == Session::FastForward::Reached);
    CHECK(session->nextFrame() == 48000);
}

TEST_CASE("Fast-forward speed" * doctest::description("prints the measured speed"))
{
    const auto data = makeSweepPsid();
    const TuneFiles files = memoryFiles(data);
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid}) {
        auto session = makeSession(files, engine);
        constexpr std::uint64_t seconds = 3;
        const auto start = std::chrono::steady_clock::now();
        REQUIRE(session->fastForward(seconds * 48000, {}) == Session::FastForward::Reached);
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        MESSAGE(engineName(engine) << " fast-forward: " << seconds / elapsed << "x real time");
#ifdef NDEBUG
        if (realtimeChecks()) {
            // Typically 20x and more; only a sanity bound, since a busy machine slows it.
            CHECK(elapsed < seconds);
        }
#endif
    }
}

TEST_CASE("StreamMap maps stream positions to session positions")
{
    StreamMap map;
    CHECK_FALSE(map.locate(0).has_value());

    SessionInfo a;
    a.serial = 1;
    SessionInfo b;
    b.serial = 2;
    map.add({1000, 0, true, a});     // a starts at stream 1000
    map.add({5000, 96000, true, b}); // b (a seek to 2 s) at stream 5000

    auto p = map.locate(1500);
    REQUIRE(p);
    CHECK(p->segment->session.serial == 1);
    CHECK(p->sessionFrame == 500);

    p = map.locate(5000);
    REQUIRE(p);
    CHECK(p->segment->session.serial == 2);
    CHECK(p->sessionFrame == 96000);

    p = map.locate(7000);
    CHECK(p->sessionFrame == 98000);

    // Before the oldest segment: its start.
    p = map.locate(10);
    CHECK(p->segment->session.serial == 1);
    CHECK(p->sessionFrame == 0);
}

TEST_CASE("StreamMap compensates latency within a segment, not back across a flush")
{
    StreamMap map;
    SessionInfo a;
    a.serial = 1;
    SessionInfo b;
    b.serial = 2;
    map.add({0, 0, true, a});
    map.add({10000, 96000, true, b}); // a seek

    // Well into a segment: latency frames back.
    auto p = map.locateAudible(5000, 1440);
    CHECK(p->sessionFrame == 5000 - 1440);
    p = map.locateAudible(20000, 1440);
    CHECK(p->sessionFrame == 96000 + 10000 - 1440);

    // Just after the flush: the new segment's start, not the old audio.
    p = map.locateAudible(10000, 1440);
    CHECK(p->segment->session.serial == 2);
    CHECK(p->sessionFrame == 96000);
    p = map.locateAudible(10500, 1440);
    CHECK(p->sessionFrame == 96000);

    // An engine switch continues the timeline, so latency reaches back into the old one.
    SessionInfo c;
    c.serial = 3;
    map.add({30000, 96000 + 20000, false, c});
    p = map.locateAudible(30100, 1440);
    CHECK(p->segment->session.serial == 2);
    CHECK(p->sessionFrame == 96000 + 30100 - 10000 - 1440);
}

TEST_CASE("StreamMap replaces a segment that never got any frames, and keeps the newest")
{
    StreamMap map;
    SessionInfo info;
    for (std::uint32_t i = 0; i < StreamMap::capacity + 3; ++i) {
        info.serial = i;
        map.add({i * 100u, 0, false, info});
    }
    CHECK(map.size() == StreamMap::capacity);
    CHECK(map[0].session.serial == 3);
    CHECK(map.newest().session.serial == StreamMap::capacity + 2);

    info.serial = 99;
    map.add({map.newest().streamStart, 42, false, info});
    CHECK(map.size() == StreamMap::capacity);
    CHECK(map.newest().session.serial == 99);
}

TEST_CASE("StreamMap compares positions across the counter's wrap")
{
    StreamMap map;
    SessionInfo info;
    const std::size_t nearEnd = std::numeric_limits<std::size_t>::max() - 99;
    info.serial = 1;
    map.add({nearEnd, 0, false, info});
    info.serial = 2;
    map.add({nearEnd + 200, 7, false, info}); // wrapped to 100

    auto p = map.locate(nearEnd + 50);
    CHECK(p->segment->session.serial == 1);
    CHECK(p->sessionFrame == 50);
    p = map.locate(nearEnd + 250);
    CHECK(p->segment->session.serial == 2);
    CHECK(p->sessionFrame == 57);
}

} // namespace
} // namespace flipsid
