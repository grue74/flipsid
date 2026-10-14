// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout's clock calibration (DESIGN §7.3, "Pitch and calibration as built"): the
// arithmetic of the figure and its bound, and whole runs against the simulated unit on a
// virtual clock, with a host that reads late, stalls and falls behind. Nothing here
// touches USB or the real clock.

#include "sidout_sim_device.h"

#include <flipsid/sidout/clock_calibration.h>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <random>

namespace flipsid {
namespace {

using sidout::calibrationPackageCycles;
using sidout::ClockCalibration;
using sidout::ClockEstimate;
using sidout::ClockMeter;
using sidout::DeviceResult;
using sidout::testing::SimDevice;

constexpr std::int64_t ms = 1'000'000;

// A host on a virtual clock: every clock read costs `readNs` (so a device call takes that
// long), and the pause between two steps is `pollNs`, give or take `jitterNs`.
struct VirtualRun {
    std::int64_t nowNs = 0;
    SimDevice sim{nowNs};
    std::int64_t readNs = 400'000;
    std::int64_t pollNs = sidout::calibrationPollNs;
    std::int64_t jitterNs = 500'000;
    std::mt19937 random{12345};
    // A stall of this length before the step that follows `stallAtNs`, once.
    std::int64_t stallAtNs = -1;
    std::int64_t stallNs = 0;
    std::uint64_t steps = 0;

    explicit VirtualRun(double rateHz)
    {
        sim.rateHz = rateHz;
        REQUIRE(sim.open({}) == DeviceResult::Ok);
    }

    // Runs `run` to its end. False when a step failed or it never ended.
    bool finish(ClockCalibration& run)
    {
        const ClockCalibration::Clock clock = [this] {
            nowNs += readNs / 2;
            return nowNs;
        };
        const auto limitNs =
            nowNs + static_cast<std::int64_t>(run.totalSeconds() * 1.2e9) + 10'000 * ms;
        while (!run.done()) {
            const DeviceResult result = run.step(clock);
            ++steps;
            if (result != DeviceResult::Ok && result != DeviceResult::Busy) {
                return false;
            }
            if (nowNs > limitNs) {
                return false;
            }
            nowNs += pollNs + std::uniform_int_distribution<std::int64_t>(0, jitterNs)(random);
            if (stallAtNs >= 0 && nowNs >= stallAtNs) {
                nowNs += stallNs;
                stallAtNs = -1;
            }
        }
        return true;
    }
};

double ppmOf(double hz)
{
    return (hz / 1e6 - 1.0) * 1e6;
}

} // namespace

TEST_CASE("sidout: clock meter: the figure is the cycles over the midpoints, the bound half of both widths")
{
    ClockMeter meter;
    CHECK_FALSE(meter.estimate().valid);
    // Reads 1 ms long, 4 ms apart, of a unit 100 ppm fast: a package of 15,000 cycles
    // takes 14,998,500 ns. The first two boundaries seen are not used.
    const double packageNs = 15'000.0 * 1e9 / 1'000'100.0;
    std::int64_t now = 0;
    std::uint64_t position = 0;
    const auto readUntil = [&](std::int64_t untilNs) {
        for (; now < untilNs; now += 4 * ms) {
            position = static_cast<std::uint64_t>(std::floor(static_cast<double>(now) / packageNs))
                       * 15'000;
            meter.sample(now, now + 1 * ms, position, true);
        }
    };
    readUntil(40 * ms);
    CHECK(meter.moves() == 0);
    CHECK_FALSE(meter.estimate().valid);
    readUntil(10'000 * ms);
    const ClockEstimate estimate = meter.estimate();
    REQUIRE(estimate.valid);
    CHECK(meter.moves() == 664);
    CHECK(estimate.cycles % 15'000 == 0);
    CHECK(estimate.cycles >= 9'000'000);
    CHECK(estimate.hz == doctest::Approx(static_cast<double>(estimate.cycles) / estimate.seconds));
    CHECK(estimate.ppm == doctest::Approx(ppmOf(estimate.hz)));
    // A boundary lies between the start of the last read of the old position and the end
    // of the first read of the new: 5 ms here, at both ends. Half of both over 10 s.
    CHECK(estimate.boundPpm == doctest::Approx(5e6 / (estimate.seconds * 1e9 - 5e6) * 1e6).epsilon(1e-9));
    CHECK(estimate.boundPpm < 510.0);
    // The truth is inside the bound, which is all the bound promises.
    CHECK(std::fabs(estimate.ppm - 100.0) <= estimate.boundPpm);

    meter.restart();
    CHECK(meter.moves() == 0);
    CHECK_FALSE(meter.estimate().valid);
}

TEST_CASE("sidout: clock meter: a step the play cursor didn't show is no boundary")
{
    ClockMeter meter;
    std::int64_t now = 0;
    // The position of a queue's last package: the driver's reckoning, not the cursor.
    for (std::uint64_t package = 0; package < 100; ++package, now += 15 * ms) {
        meter.sample(now, now + ms, package * 15'000, false);
    }
    CHECK(meter.moves() == 0);
    // From one such read to a cursor's: still not a move between two cursor readings.
    meter.sample(now, now + ms, 100 * 15'000, true);
    CHECK(meter.moves() == 0);
    // A position that steps back (it never does) is not counted either.
    meter.sample(now + 15 * ms, now + 16 * ms, 99 * 15'000, true);
    CHECK(meter.moves() == 0);
    CHECK_FALSE(meter.estimate().valid);
}

TEST_CASE("sidout: clock meter: one stalled read at an end doesn't decide the bound")
{
    ClockMeter meter;
    std::int64_t now = 0;
    const auto boundary = [&](std::uint64_t package, std::int64_t widthNs) {
        // The last read of the old position starts here; the next ends `widthNs` later.
        meter.sample(now, now + ms / 2, (package - 1) * 15'000, true);
        meter.sample(now + widthNs - ms / 2, now + widthNs, package * 15'000, true);
    };
    meter.sample(0, ms / 2, 0, true);
    for (std::uint64_t package = 1; package <= 400; ++package) {
        now = static_cast<std::int64_t>(package) * 15 * ms - 2 * ms;
        // The very last boundary is seen 60 ms late, and so is the first one used.
        boundary(package, package == 3 || package == 400 ? 60 * ms : 4 * ms);
    }
    const ClockEstimate estimate = meter.estimate();
    REQUIRE(estimate.valid);
    // 4 ms at both ends over about 5.9 s, not 60.
    CHECK(estimate.boundPpm < 700.0);
    CHECK(estimate.boundPpm > 600.0);
    CHECK(std::fabs(estimate.ppm) <= estimate.boundPpm);
}

TEST_CASE("sidout: calibration: three minutes give the unit's clock inside the bound")
{
    // Run 19's unit: 999,954 cycles a host second, -46 ppm.
    for (const double rate : {999'954.0, 1'000'000.0, 1'000'282.0, 998'500.0}) {
        CAPTURE(rate);
        VirtualRun host(rate);
        ClockCalibration run(host.sim, sidout::calibrationDefaultSeconds);
        CHECK(run.totalSeconds() == 180.0);
        REQUIRE(host.finish(run));
        const ClockEstimate estimate = run.estimate();
        REQUIRE(estimate.valid);
        CHECK(std::fabs(estimate.ppm - ppmOf(rate)) <= estimate.boundPpm);
        CHECK(estimate.boundPpm < 20.0);
        CHECK(estimate.seconds > 179.0);
        CHECK(sidout::calibrationStorable(estimate));
        CHECK(run.restarts() == 0);
        CHECK(run.packagesSent() == 12'000);
        // Delays only, a package each, by the fill rule; the unit never idled.
        CHECK(host.sim.packagesSent == 12'000);
        CHECK(host.sim.writesExecuted == 0);
        CHECK(host.sim.longestPackage == calibrationPackageCycles);
        CHECK(host.sim.mostInUnit <= SimDevice::pendingCap);
        CHECK(host.sim.idleStarts == 1);
        CHECK(host.sim.floorViolations == 0);
        CHECK(host.sim.sentCycles() == 12'000ull * calibrationPackageCycles);
    }
}

TEST_CASE("sidout: calibration: thirty seconds are too rough to store")
{
    VirtualRun host(999'954.0);
    ClockCalibration run(host.sim, 30.0);
    REQUIRE(host.finish(run));
    const ClockEstimate estimate = run.estimate();
    REQUIRE(estimate.valid);
    CHECK(std::fabs(estimate.ppm + 46.0) <= estimate.boundPpm);
    CHECK(estimate.boundPpm > sidout::calibrationMaxBoundPpm);
    CHECK_FALSE(sidout::calibrationStorable(estimate));
}

TEST_CASE("sidout: calibration: host stalls of 60 ms leave the figure inside its bound")
{
    VirtualRun host(1'000'120.0);
    // Reads that take up to 3 ms, and a 60 ms stall right at the end of the run.
    host.jitterNs = 3 * ms;
    host.stallAtNs = 179'900 * ms;
    host.stallNs = 60 * ms;
    ClockCalibration run(host.sim, 180.0);
    REQUIRE(host.finish(run));
    const ClockEstimate estimate = run.estimate();
    REQUIRE(estimate.valid);
    CHECK(run.restarts() == 0);  // 8 packages ride out 60 ms
    CHECK(host.sim.idleStarts == 1);
    CHECK(std::fabs(estimate.ppm - 120.0) <= estimate.boundPpm);
    CHECK(estimate.boundPpm < 25.0);
}

TEST_CASE("sidout: calibration: a host that falls behind starts the timing over")
{
    VirtualRun host(999'700.0);
    // 300 ms without a step: the unit's 120 ms run out, and it idles for an unknown time.
    host.stallAtNs = 20'000 * ms;
    host.stallNs = 300 * ms;
    ClockCalibration run(host.sim, 60.0);
    REQUIRE(host.finish(run));
    CHECK(run.restarts() == 1);
    CHECK(host.sim.idleStarts == 2);
    const ClockEstimate estimate = run.estimate();
    REQUIRE(estimate.valid);
    // Timed from the restart on, so over less than the run, and honestly rougher for it.
    CHECK(estimate.seconds < 40.5);
    CHECK(estimate.seconds > 39.0);
    CHECK(std::fabs(estimate.ppm + 300.0) <= estimate.boundPpm);
    CHECK(estimate.boundPpm > 50.0);
    CHECK_FALSE(sidout::calibrationStorable(estimate));
}

TEST_CASE("sidout: calibration: a busy unit is waited out, a lost one ends the run")
{
    VirtualRun host(1'000'000.0);
    ClockCalibration run(host.sim, 1.0);
    const ClockCalibration::Clock clock = [&host] { return host.nowNs += 200'000; };
    CHECK(run.step(clock) == DeviceResult::Ok);
    CHECK(host.sim.packagesSent == 8);  // the fill rule's cap
    // Nothing is sent while the unit says Busy, and the package held back goes out after.
    host.nowNs += 40 * ms;
    host.sim.holdBusy = true;
    CHECK(run.step(clock) == DeviceResult::Busy);
    const std::uint64_t sent = host.sim.packagesSent;
    host.nowNs += 2 * ms;
    CHECK(run.step(clock) == DeviceResult::Busy);
    CHECK(host.sim.packagesSent == sent);
    host.sim.holdBusy = false;
    host.nowNs += 2 * ms;
    CHECK(run.step(clock) == DeviceResult::Ok);
    CHECK(host.sim.packagesSent > sent);
    CHECK(run.packagesSent() == host.sim.packagesSent);
    CHECK_FALSE(run.done());
    // A timeout is "not now" too: the unit stays open and the run goes on.
    host.sim.failNext = DeviceResult::Timeout;
    host.nowNs += 2 * ms;
    const DeviceResult timedOut = run.step(clock);
    CHECK((timedOut == DeviceResult::Ok || timedOut == DeviceResult::Timeout));
    CHECK(host.sim.ready());
    host.nowNs += 20 * ms;
    CHECK(run.step(clock) == DeviceResult::Ok);
    // Unplugged.
    host.sim.failNext = DeviceResult::Gone;
    host.nowNs += 2 * ms;
    CHECK(run.step(clock) == DeviceResult::Gone);
    CHECK_FALSE(host.sim.ready());
}

TEST_CASE("sidout: calibration: the length asked for is kept to what makes sense")
{
    std::int64_t now = 0;
    SimDevice sim(now);
    CHECK(ClockCalibration(sim, 0.0).totalSeconds() == sidout::calibrationDefaultSeconds);
    CHECK(ClockCalibration(sim, -5.0).totalSeconds() == sidout::calibrationDefaultSeconds);
    CHECK(ClockCalibration(sim, std::nan("")).totalSeconds() == sidout::calibrationDefaultSeconds);
    CHECK(ClockCalibration(sim, 0.001).totalSeconds() == doctest::Approx(sidout::calibrationMinSeconds).epsilon(0.05));
    CHECK(ClockCalibration(sim, 1e9).totalSeconds() == sidout::calibrationMaxSeconds);
    CHECK(ClockCalibration(sim, 600.0).totalSeconds() == 600.0);
}

} // namespace flipsid
