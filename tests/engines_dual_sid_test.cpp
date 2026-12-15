// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Dual SID (DESIGN §2.4, mirror_chip.h): a 1-SID tune on a 6581 and an 8580 at once, both
// at $D400. Through sessions, as the player plays it, on hand-made PSIDs
// (tests/fixtures/psid_fixture.h).

#include "fixtures/psid_fixture.h"

#include <flipsid/engines/engine_factory.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/player/session.h>
#include <flipsid/player/tune_files.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace flipsid {
namespace {

using namespace test;

constexpr float scale = 1.0f / 32768.0f;

TuneFiles memoryFiles(const std::vector<std::uint8_t>& data)
{
    TuneFiles files;
    files.name = "tune.sid";
    files.data = data;
    return files;
}

SessionParams paramsFor(const TuneFiles& files, Engine engine, ChipModel chip, bool dual)
{
    SessionParams params;
    params.files = &files;
    params.subtune = 1;
    params.settings.sound = defaultSound(engine);
    params.settings.chip = chip;
    params.settings.dualSid = dual;
    params.sampleRate = 48000;
    params.channels = 2;
    params.powerOnDelay = 100;
    return params;
}

std::unique_ptr<Session> makeSession(const SessionParams& params)
{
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

// One channel of interleaved stereo frames.
std::vector<float> channel(const std::vector<float>& frames, std::size_t which)
{
    std::vector<float> out;
    for (std::size_t i = which; i < frames.size(); i += 2) {
        out.push_back(frames[i]);
    }
    return out;
}

double rms(const std::vector<float>& a)
{
    double sum = 0.0;
    for (const float v : a) {
        sum += static_cast<double>(v) * v;
    }
    return a.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(a.size()));
}

double rmsDifference(const std::vector<float>& a, const std::vector<float>& b)
{
    REQUIRE(a.size() == b.size());
    std::vector<float> d(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        d[i] = a[i] - b[i];
    }
    return rms(d);
}

// The second chip with a sound of its own, as the app sets it from a profile.
SessionParams withSecond(SessionParams params, const SidSound& sound, ChipModel chip)
{
    params.settings.dualSound = sound;
    params.settings.dualChip = chip;
    return params;
}

// Two engines' samples may sit a sample or two apart, a little differently in every
// chunk: the worst block's difference at its best lag, relative to the block's level.
double worstBlockMismatch(const std::vector<float>& a, const std::vector<float>& b)
{
    constexpr std::ptrdiff_t block = 480;
    constexpr std::ptrdiff_t maxLag = 3;
    const auto n = static_cast<std::ptrdiff_t>(std::min(a.size(), b.size()));
    double worst = 0.0;
    for (std::ptrdiff_t start = maxLag; start + block + maxLag <= n; start += block) {
        double level = 0.0;
        for (std::ptrdiff_t i = start; i < start + block; ++i) {
            level += static_cast<double>(b[i]) * b[i];
        }
        double best = HUGE_VAL;
        for (std::ptrdiff_t lag = -maxLag; lag <= maxLag; ++lag) {
            double sum = 0.0;
            for (std::ptrdiff_t i = start; i < start + block; ++i) {
                const double d = static_cast<double>(a[i + lag]) - b[i];
                sum += d * d;
            }
            best = std::min(best, sum);
        }
        worst = std::max(worst, std::sqrt(best / std::max(level, 1e-12)));
    }
    return worst;
}

TEST_CASE("ChipMix::dual puts the first chip left and the second right, this far apart")
{
    SUBCASE("100%: each chip alone on its side, at one chip's level")
    {
        const ChipMix mix = ChipMix::dual(1.0f);
        CHECK(mix.chips == 2);
        CHECK(mix.left[0] == scale);
        CHECK(mix.left[1] == 0.0f);
        CHECK(mix.right[0] == 0.0f);
        CHECK(mix.right[1] == scale);
    }
    SUBCASE("0%: both in the middle at half level, so the sides are the same")
    {
        const ChipMix mix = ChipMix::dual(0.0f);
        CHECK(mix.left[0] == mix.right[0]);
        CHECK(mix.left[1] == mix.right[1]);
        CHECK(mix.left[0] == doctest::Approx(0.5f * scale));
    }
    SUBCASE("50%: three quarters near, a quarter far")
    {
        const ChipMix mix = ChipMix::dual(0.5f);
        CHECK(mix.left[0] == doctest::Approx(0.75f * scale));
        CHECK(mix.right[0] == doctest::Approx(0.25f * scale));
    }
    SUBCASE("out of range and NaN are clamped, or taken as 100%")
    {
        CHECK(ChipMix::dual(2.0f).left[1] == 0.0f);
        CHECK(ChipMix::dual(-1.0f).left[0] == ChipMix::dual(0.0f).left[0]);
        CHECK(ChipMix::dual(std::numeric_limits<float>::quiet_NaN()).right[0] == 0.0f);
    }
}

TEST_CASE("a dual SID session plays the first chip left and the other model right")
{
    PsidOptions options;
    options.init = filteredSawToneInit;
    const auto data = makePsid(options);
    const TuneFiles files = memoryFiles(data);
    constexpr std::size_t frames = 9600;

    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila, Engine::Grue}) {
        CAPTURE(engine);
        for (const ChipModel first : {ChipModel::Mos6581, ChipModel::Mos8580}) {
            CAPTURE(first);
            auto dual = makeSession(paramsFor(files, engine, first, true));
            CHECK(dual->info().sidCount == 1);
            CHECK(dual->info().chips[0] == first);
            const ChipModel second =
                first == ChipModel::Mos6581 ? ChipModel::Mos8580 : ChipModel::Mos6581;
            CHECK(dual->info().dualChip == second);
            const auto both = take(*dual, frames);

            // Each side is the chip alone, as a session without dual SID plays it.
            auto alone6581 = makeSession(paramsFor(files, engine, ChipModel::Mos6581, false));
            auto alone8580 = makeSession(paramsFor(files, engine, ChipModel::Mos8580, false));
            CHECK(alone6581->info().dualChip == ChipModel::Auto);
            const bool firstIs6581 = first == ChipModel::Mos6581;
            const auto left = channel(both, 0);
            const auto right = channel(both, 1);
            const auto solo6581 = channel(take(*alone6581, frames), 0);
            const auto solo8580 = channel(take(*alone8580, frames), 0);
            const auto& soloFirst = firstIs6581 ? solo6581 : solo8580;
            const auto& soloSecond = firstIs6581 ? solo8580 : solo6581;
            REQUIRE(rms(solo6581) > 0.01);
            REQUIRE(rms(solo8580) > 0.01);
            // Each chip is the first of its own builder, so reSID and Lankila repeat a chip
            // alone bit for bit. reSIDfp's and reSIDfp-grue's noise is shared by their chips
            // of a model, process-wide (engines_write_tee_test.cpp): the last bits differ.
            const double tolerance =
                engine == Engine::Lankila || engine == Engine::ReSid ? 0.0 : 0.01;
            CHECK(rmsDifference(left, soloFirst) <= tolerance * rms(soloFirst));
            CHECK(rmsDifference(right, soloSecond) <= tolerance * rms(soloSecond));
            // The filter makes the models sound apart.
            CHECK(rmsDifference(left, right) > 0.01);
        }
    }
}

TEST_CASE("dual SID leaves the first chip's combined waveforms strength as it is")
{
    // Sawtooth + triangle, whose level the strength decides. reSIDfp's builder sets one
    // strength on all its chips, so a mirrored 6581 mustn't pull an 8580 to the 6581's.
    const auto data = makePsid({.init = combinedWaveInit});
    const TuneFiles files = memoryFiles(data);
    const auto strong8580 = [&files](bool dual) {
        SessionParams params = paramsFor(files, Engine::ReSidFp, ChipModel::Mos8580, dual);
        auto& values = std::get<ReSidFpSettings>(params.settings.sound.values);
        values.mos8580.combinedWaveforms = CombinedWaveforms::Strong;
        values.mos6581.combinedWaveforms = CombinedWaveforms::Weak;
        return params;
    };
    auto dual = makeSession(strong8580(true));
    auto alone = makeSession(strong8580(false));
    auto average = makeSession(paramsFor(files, Engine::ReSidFp, ChipModel::Mos8580, false));
    const auto side = channel(take(*dual, 9600), 0); // the first chip, left
    const auto solo = channel(take(*alone, 9600), 0);
    const auto other = channel(take(*average, 9600), 0);
    REQUIRE(rmsDifference(solo, other) > 0.1 * rms(solo)); // the strength is heard
    CHECK(rmsDifference(side, solo) <= 0.01 * rms(solo));
}

TEST_CASE("the second chip plays a sound of its own: two 6581s side by side")
{
    const auto data = makePsid({.init = filteredSawToneInit});
    const TuneFiles files = memoryFiles(data);
    constexpr std::size_t frames = 9600;
    for (const Engine engine : {Engine::ReSidFp, Engine::ReSid, Engine::Lankila, Engine::Grue}) {
        CAPTURE(engine);
        // The other sound: the same engine with another filter.
        SidSound other = defaultSound(engine);
        if (auto* residfp = std::get_if<ReSidFpSettings>(&other.values)) {
            residfp->mos6581.filterCurve = 0.2;
        } else if (auto* resid = std::get_if<ReSidSettings>(&other.values)) {
            resid->mos6581.bias = 1500.0;
        } else if (auto* lankila = std::get_if<LankilaSettings>(&other.values)) {
            lankila->mos6581.offset *= 1.5;
        } else if (auto* grue = std::get_if<GrueSettings>(&other.values)) {
            grue->mos6581.filterCurve = 200;
        }
        auto dual = makeSession(withSecond(paramsFor(files, engine, ChipModel::Mos6581, true),
                                           other, ChipModel::Mos6581));
        CHECK(dual->info().dualChip == ChipModel::Mos6581);
        const auto both = take(*dual, frames);
        auto first = makeSession(paramsFor(files, engine, ChipModel::Mos6581, false));
        SessionParams secondParams = paramsFor(files, engine, ChipModel::Mos6581, false);
        secondParams.settings.sound = other;
        auto second = makeSession(secondParams);
        const auto soloFirst = channel(take(*first, frames), 0);
        const auto soloSecond = channel(take(*second, frames), 0);
        REQUIRE(rmsDifference(soloFirst, soloSecond) > 0.02 * rms(soloFirst)); // apart
        const double tolerance =
            engine == Engine::Lankila || engine == Engine::ReSid ? 0.0 : 0.01;
        CHECK(rmsDifference(channel(both, 0), soloFirst) <= tolerance * rms(soloFirst));
        CHECK(rmsDifference(channel(both, 1), soloSecond) <= tolerance * rms(soloSecond));
    }
}

TEST_CASE("two engines side by side stay in step, also over ten minutes")
{
    const auto data = makePsid({.init = filteredSawToneInit});
    const TuneFiles files = memoryFiles(data);
    constexpr std::size_t frames = 9600;
    const std::pair<Engine, Engine> pairs[] = {
        {Engine::ReSidFp, Engine::Lankila},
        {Engine::ReSid, Engine::ReSidFp},
        {Engine::Lankila, Engine::Grue},
        {Engine::Grue, Engine::ReSid},
    };
    for (const auto& [firstEngine, secondEngine] : pairs) {
        CAPTURE(firstEngine);
        CAPTURE(secondEngine);
        const SessionParams params =
            withSecond(paramsFor(files, firstEngine, ChipModel::Mos6581, true),
                       defaultSound(secondEngine), ChipModel::Mos6581);
        SessionParams secondAlone = paramsFor(files, secondEngine, ChipModel::Mos6581, false);
        for (const std::uint64_t at : {std::uint64_t{0}, std::uint64_t{48000} * 600}) {
            CAPTURE(at);
            auto dual = makeSession(params);
            auto second = makeSession(secondAlone);
            if (at != 0) {
                // The same emulated time: reSID's rounded step makes its frames a little
                // longer or shorter than the others' (SessionInfo::cyclesPerFrame), about
                // 12 frames apart after 10 minutes. The mirror keeps the second chip in
                // step with the first by the cycle.
                const auto secondAt = static_cast<std::uint64_t>(std::llround(
                    static_cast<double>(at) * dual->info().cyclesPerFrame /
                    second->info().cyclesPerFrame));
                REQUIRE(dual->fastForward(at, {}) == Session::FastForward::Reached);
                REQUIRE(second->fastForward(secondAt, {}) == Session::FastForward::Reached);
            }
            const auto both = take(*dual, frames);
            const auto solo = channel(take(*second, frames), 0);
            REQUIRE(rms(solo) > 0.01);
            CHECK(worstBlockMismatch(channel(both, 1), solo) < 0.05);
        }
    }
}

TEST_CASE("the separation is read at every chunk")
{
    const auto data = makePsid({.init = filteredSawToneInit});
    const TuneFiles files = memoryFiles(data);
    std::atomic<float> separation{0.0f};
    SessionParams params = paramsFor(files, Engine::ReSid, ChipModel::Mos6581, true);
    params.liveSeparation = &separation;
    auto session = makeSession(params);

    const auto middle = take(*session, 4800);
    for (std::size_t i = 0; i < middle.size(); i += 2) {
        REQUIRE(middle[i] == middle[i + 1]);
    }
    separation.store(1.0f);
    // What was staged at 0% plays out first.
    session->consume(session->stagedFrames());
    const auto apart = take(*session, 4800);
    CHECK(rmsDifference(channel(apart, 0), channel(apart, 1)) > 0.01);
}

TEST_CASE("dual SID leaves tunes with two SIDs as they are")
{
    PsidOptions options;
    options.secondSid = 0x42;
    const auto data = makePsid(options);
    const TuneFiles files = memoryFiles(data);
    auto dual = makeSession(paramsFor(files, Engine::ReSid, ChipModel::Mos6581, true));
    auto plain = makeSession(paramsFor(files, Engine::ReSid, ChipModel::Mos6581, false));
    CHECK(dual->info().sidCount == 2);
    CHECK(dual->info().dualChip == ChipModel::Auto);
    CHECK(take(*dual, 4800) == take(*plain, 4800));
}

TEST_CASE("the tune reads from the chip it would play on alone")
{
    // Jams at the first OSC3 read of $80 or more, which only reSID's 8580 gives.
    PsidOptions options;
    options.init = osc3Init;
    options.play = jamOn8580Play;
    const auto data = makePsid(options);
    const TuneFiles files = memoryFiles(data);

    // The 8580 behind the 6581 gets the same writes, but isn't read.
    auto on6581 = makeSession(paramsFor(files, Engine::ReSid, ChipModel::Mos6581, true));
    bool failed = false;
    for (int i = 0; i < 400 && !failed; ++i) {
        failed = !on6581->refill();
        on6581->consume(on6581->stagedFrames());
    }
    CHECK_FALSE(failed);

    auto on8580 = makeSession(paramsFor(files, Engine::ReSid, ChipModel::Mos8580, true));
    for (int i = 0; i < 400 && !failed; ++i) {
        failed = !on8580->refill();
        on8580->consume(on8580->stagedFrames());
    }
    CHECK(failed);
}

TEST_CASE("dual SID on a mono output sums both chips")
{
    const auto data = makePsid({.init = filteredSawToneInit});
    const TuneFiles files = memoryFiles(data);
    SessionParams stereoParams = paramsFor(files, Engine::ReSid, ChipModel::Mos6581, true);
    SessionParams monoParams = stereoParams;
    monoParams.channels = 1;
    auto stereo = makeSession(stereoParams);
    auto mono = makeSession(monoParams);
    const auto both = take(*stereo, 4800);
    const auto summed = take(*mono, 4800);
    for (std::size_t i = 0; i < summed.size(); i += 53) {
        REQUIRE(summed[i] == doctest::Approx(0.5f * (both[2 * i] + both[2 * i + 1])));
    }
}

} // namespace
} // namespace flipsid
