// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout's clock adapter (DESIGN §7.3, "Clock, tempo, pitch and drift"): the tempo
// conversion is exact however the cycles arrive, frequency registers are rescaled to the
// check values of the design, and two writes are never closer than 6 device cycles, with
// the padding taken back out of the delays after it.

#include <flipsid/sidout/clock_adapter.h>

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace flipsid {
namespace {

using sidout::C64Clock;
using sidout::ClockAdapter;
using sidout::DeviceOp;
using sidout::PitchMode;

using Ops = std::array<DeviceOp, sidout::maxOpsPerWrite>;

// A register no pitch correction touches: voice 1's control register.
constexpr std::uint8_t regControl = 0x04;
constexpr std::uint8_t socket = 2;

ClockAdapter adapterFor(C64Clock clock, PitchMode pitch = PitchMode::Corrected,
                        double deviceHz = sidout::defaultDeviceHz)
{
    ClockAdapter adapter;
    REQUIRE(adapter.configure(clock, deviceHz, pitch));
    return adapter;
}

// One write the test expects to be a single op.
DeviceOp one(ClockAdapter& adapter, std::int64_t cycle, std::uint8_t reg, std::uint8_t value,
             unsigned chip = 0)
{
    Ops ops;
    REQUIRE(adapter.write(cycle, chip, socket, reg, value, ops) == 1);
    return ops[0];
}

std::vector<DeviceOp> all(ClockAdapter& adapter, std::int64_t cycle, std::uint8_t reg,
                          std::uint8_t value, unsigned chip = 0)
{
    Ops ops;
    const std::size_t count = adapter.write(cycle, chip, socket, reg, value, ops);
    return {ops.begin(), ops.begin() + static_cast<std::ptrdiff_t>(count)};
}

// A billion C64 cycles (17 minutes) in steps of every size, some with a write and some
// with only a filler. Returns the sum of the delays handed out.
std::uint64_t runABillion(ClockAdapter& adapter)
{
    constexpr std::int64_t total = 1'000'000'000;
    std::uint64_t delays = 0;
    std::int64_t cycle = 0;
    std::uint32_t random = 12345;
    while (cycle < total) {
        random = random * 1664525u + 1013904223u;
        // From 1 cycle (a digi's rate and faster) to several frames.
        const std::int64_t step = (random >> 8) % 3 == 0 ? 1 + (random >> 12) % 60'000
                                                         : 1 + (random >> 12) % 40;
        cycle = cycle + step > total ? total : cycle + step;
        if ((random >> 4) % 4 == 0) {
            DeviceOp filler;
            if (adapter.fill(cycle, filler)) {
                CHECK_FALSE(filler.write);
                delays += filler.delay;
            }
        } else {
            delays += one(adapter, cycle, regControl, 0x11).delay;
        }
    }
    return delays;
}

TEST_CASE("the C64's clocks are the exact fractions")
{
    // 4 x 4,433,618.75 / 18 and 4 x 3,579,545 / 14.
    CHECK(sidout::c64ClockHz(C64Clock::Pal).numerator == 17'734'475);
    CHECK(sidout::c64ClockHz(C64Clock::Pal).denominator == 18);
    CHECK(sidout::c64ClockHz(C64Clock::Ntsc).numerator == 14'318'180);
    CHECK(sidout::c64ClockHz(C64Clock::Ntsc).denominator == 14);
}

TEST_CASE("PAL delays add up exactly over a billion cycles")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    const std::uint64_t delays = runABillion(adapter);
    // 1e9 x 1,000,000 x 18 / 17,734,475, rounded down: 1,014,972,250 and a fraction.
    const std::uint64_t exact = std::uint64_t{1'000'000'000} * 18'000'000 / 17'734'475;
    CHECK(exact == 1'014'972'250);
    CHECK(adapter.idealCycles() == exact);
    CHECK(delays == adapter.emittedCycles());
    // What the last ops left: padding still owed, or what a filler kept back, which is
    // less than the gap.
    CHECK(delays + sidout::minWriteGap > exact);
    CHECK(delays <= exact + adapter.debt());
    CHECK(adapter.debt() <= sidout::minWriteGap);
    CHECK(adapter.cyclesBehind() == 0);
}

TEST_CASE("NTSC delays add up exactly over a billion cycles")
{
    ClockAdapter adapter = adapterFor(C64Clock::Ntsc);
    const std::uint64_t delays = runABillion(adapter);
    // 1e9 x 1,000,000 x 14 / 14,318,180, rounded down.
    const std::uint64_t exact = std::uint64_t{1'000'000'000} * 14'000'000 / 14'318'180;
    CHECK(exact == 977'777'901);
    CHECK(adapter.idealCycles() == exact);
    CHECK(delays == adapter.emittedCycles());
    CHECK(delays + sidout::minWriteGap > exact);
    CHECK(delays <= exact + adapter.debt());
}

TEST_CASE("one long stretch converts like many short ones")
{
    // Far more than the adapter multiplies in one step.
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    DeviceOp filler;
    REQUIRE(adapter.fill(3'000'000'000, filler));
    CHECK(filler.delay == std::uint64_t{3'000'000'000} * 18'000'000 / 17'734'475);
    CHECK(adapter.idealCycles() == filler.delay);

    // More than an op's 32 bits hold: the rest stays owed to the next op.
    REQUIRE(adapter.fill(13'000'000'000, filler));
    CHECK(filler.delay == 0xFFFFFFFFu);
    const std::uint64_t exact = std::uint64_t{13'000'000'000} * 720'000 / 709'379;
    CHECK(adapter.idealCycles() == exact);
    while (adapter.fill(13'000'000'000, filler)) {
    }
    CHECK(adapter.emittedCycles() == exact);
}

TEST_CASE("the device's own rate sets the tempo")
{
    // A unit 500 ppm fast gets 500 ppm more cycles for the same stretch of the tune.
    ClockAdapter adapter = adapterFor(C64Clock::Pal, PitchMode::Corrected, 1'000'500.0);
    CHECK(adapter.deviceHz() == doctest::Approx(1'000'500.0));
    DeviceOp filler;
    REQUIRE(adapter.fill(17'734'475, filler));  // 18 s of PAL
    CHECK(filler.delay == 18 * 1'000'500);

    // And one running at the PAL clock itself gets the cycles as they are.
    adapter = adapterFor(C64Clock::Pal, PitchMode::Corrected, 17'734'475.0 / 18.0);
    REQUIRE(adapter.fill(985'249, filler));
    CHECK(filler.delay >= 985'248);
    CHECK(filler.delay <= 985'249);
    CHECK(adapter.scaleFrequency(7493) == 7493);
}

TEST_CASE("configure refuses a device clock out of range and keeps what it had")
{
    ClockAdapter adapter = adapterFor(C64Clock::Ntsc, PitchMode::Raw, 999'000.0);
    CHECK_FALSE(adapter.configure(C64Clock::Pal, 0.0, PitchMode::Corrected));
    CHECK_FALSE(adapter.configure(C64Clock::Pal, 100'000.0, PitchMode::Corrected));
    CHECK_FALSE(adapter.configure(C64Clock::Pal, 3'000'000.0, PitchMode::Corrected));
    CHECK(adapter.clock() == C64Clock::Ntsc);
    CHECK(adapter.pitch() == PitchMode::Raw);
    CHECK(adapter.deviceHz() == doctest::Approx(999'000.0));
}

TEST_CASE("frequencies are rescaled to the design's check values")
{
    const ClockAdapter pal = adapterFor(C64Clock::Pal);
    // A4 on a PAL C64: Fn 7493 is 440 Hz there, and 7382 is 440 Hz at 1 MHz.
    CHECK(pal.scaleFrequency(7493) == 7382);
    CHECK(pal.scaleFrequency(0) == 0);
    CHECK(pal.scaleFrequency(1) == 1);
    CHECK(pal.scaleFrequency(0xFFFF) == 64568);

    const ClockAdapter ntsc = adapterFor(C64Clock::Ntsc);
    CHECK(ntsc.scaleFrequency(64078) == 65534);
    CHECK(ntsc.scaleFrequency(64079) == 0xFFFF);
    // Higher values have nowhere to go.
    CHECK(ntsc.scaleFrequency(64080) == 0xFFFF);
    CHECK(ntsc.scaleFrequency(0xFFFF) == 0xFFFF);

    CHECK(adapterFor(C64Clock::Pal, PitchMode::Raw).scaleFrequency(7493) == 7493);
}

TEST_CASE("a frequency write sends the high byte before the low byte when it changes")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);

    // Low byte first, as most players write it: 0x0045 scales to 68, the high byte stays 0.
    std::vector<DeviceOp> ops = all(adapter, 1000, 0x00, 0x45);
    REQUIRE(ops.size() == 1);
    CHECK(ops[0] == sidout::writeOp(1014, socket, 0x00, 68));

    // The high byte makes it 7493, which is 7382 = 0x1CD6 on the device: both bytes change.
    ops = all(adapter, 1010, 0x01, 0x1D);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0] == sidout::writeOp(11, socket, 0x01, 0x1C));
    CHECK(ops[1] == sidout::writeOp(sidout::minWriteGap, socket, 0x00, 0xD6));

    // A low byte that carries into the scaled high byte: 0x1DFF is 7566 = 0x1D8E.
    ops = all(adapter, 2000, 0x00, 0xFF);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0].reg == 0x01);
    CHECK(ops[0].value == 0x1D);
    CHECK(ops[1].reg == 0x00);
    CHECK(ops[1].value == 0x8E);
    CHECK(ops[1].delay == sidout::minWriteGap);

    // A low byte that leaves the scaled high byte alone is one write.
    ops = all(adapter, 3000, 0x00, 0xF0);  // 0x1DF0 is 7551 = 0x1D7F
    REQUIRE(ops.size() == 1);
    CHECK(ops[0].reg == 0x00);
    CHECK(ops[0].value == 0x7F);

    // The register the tune wrote goes out even when nothing changes.
    ops = all(adapter, 4000, 0x01, 0x1D);
    REQUIRE(ops.size() == 1);
    CHECK(ops[0].reg == 0x01);
    CHECK(ops[0].value == 0x1D);
}

TEST_CASE("every voice and chip has a frequency of its own")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    // Voice 3 of chip 0 ($0E, $0F) to 7493.
    CHECK(all(adapter, 100, 0x0E, 0x45).size() == 1);
    std::vector<DeviceOp> ops = all(adapter, 200, 0x0F, 0x1D);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0].reg == 0x0F);
    CHECK(ops[0].value == 0x1C);
    CHECK(ops[1].reg == 0x0E);
    CHECK(ops[1].value == 0xD6);

    // Voice 2 and chip 1 still hold 0: their high bytes scale from nothing.
    ops = all(adapter, 300, 0x08, 0x1D);
    REQUIRE(ops.size() == 2);
    CHECK(ops[0].reg == 0x08);
    CHECK(ops[0].value == 0x1C);  // 0x1D00 is 7314 = 0x1C92
    CHECK(ops[1].reg == 0x07);
    CHECK(ops[1].value == 0x92);
    ops = all(adapter, 400, 0x0F, 0x1D, 1);
    REQUIRE(ops.size() == 2);
    CHECK(ops[1].reg == 0x0E);
    CHECK(ops[1].value == 0x92);

    // start() forgets them all.
    adapter.start(0);
    ops = all(adapter, 100, 0x0F, 0x1D);
    REQUIRE(ops.size() == 2);
    CHECK(ops[1].value == 0x92);
}

TEST_CASE("registers that aren't frequencies pass through")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    std::int64_t cycle = 0;
    for (std::uint8_t reg = 0; reg <= sidout::lastWriteRegister; ++reg) {
        const unsigned inVoice = reg % 7;
        if (reg < 21 && inVoice < 2) {
            continue;
        }
        cycle += 100;
        const DeviceOp op = one(adapter, cycle, reg, 0xA5);
        CHECK(op.reg == reg);
        CHECK(op.value == 0xA5);
        CHECK(op.socket == socket);
        CHECK(op.write);
    }
    // Out of range: nothing, and the timeline doesn't move.
    Ops ops;
    const std::uint64_t ideal = adapter.idealCycles();
    CHECK(adapter.write(cycle + 100, 0, socket, 0x19, 1, ops) == 0);
    CHECK(adapter.write(cycle + 100, 3, socket, 0x04, 1, ops) == 0);
    CHECK(adapter.idealCycles() == ideal);
}

TEST_CASE("raw mode leaves the registers alone and still corrects the tempo")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal, PitchMode::Raw);
    CHECK(one(adapter, 1000, 0x00, 0x45) == sidout::writeOp(1014, socket, 0x00, 0x45));
    CHECK(one(adapter, 1010, 0x01, 0x1D) == sidout::writeOp(11, socket, 0x01, 0x1D));
    CHECK(one(adapter, 2000, 0x00, 0xFF).value == 0xFF);

    ClockAdapter ntsc = adapterFor(C64Clock::Ntsc, PitchMode::Raw);
    // 14,318,180 / 14 cycles are one second.
    CHECK(one(ntsc, 1'022'727, 0x0F, 0xFF) == sidout::writeOp(999'999, socket, 0x0F, 0xFF));
}

TEST_CASE("two writes are never closer than 6 device cycles, and the padding is repaid")
{
    REQUIRE(sidout::minWriteGap == 6);
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    // The first write of a timeline has nothing before it to keep clear of.
    CHECK(one(adapter, 0, regControl, 0x01).delay == 0);
    // Three more in the same cycle (two chips can be written 4 cycles apart at best, and a
    // tune's cycles shrink or grow on the way here).
    CHECK(one(adapter, 0, regControl, 0x02).delay == 6);
    CHECK(one(adapter, 0, regControl, 0x03, 1).delay == 6);
    CHECK(one(adapter, 2, regControl, 0x04).delay == 6);
    CHECK(adapter.debt() == 16);  // 18 handed out, cycle 2 is device cycle 2

    // 20 C64 cycles on, device cycle 22, is 4 after the last write: the gap again, so 2
    // of the debt stay...
    CHECK(one(adapter, 22, regControl, 0x05).delay == 6);
    CHECK(adapter.debt() == 2);
    // ...and a delay with the room gives back all of it and keeps the rest.
    CHECK(one(adapter, 40, regControl, 0x05).delay == 40 - 24);
    CHECK(adapter.debt() == 0);
    // From there the timeline is exact again.
    CHECK(one(adapter, 1000, regControl, 0x06).delay == 1014 - 40);
    CHECK(adapter.emittedCycles() == adapter.idealCycles());
}

TEST_CASE("a debt larger than the next delay is repaid over several")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    CHECK(one(adapter, 0, regControl, 1).delay == 0);
    for (int i = 0; i < 5; ++i) {
        CHECK(one(adapter, 0, regControl, 2).delay == 6);
    }
    CHECK(adapter.debt() == 30);
    // Each is due 8 device cycles after the one before, and gets the floor instead.
    CHECK(one(adapter, 8, regControl, 3).delay == 6);
    CHECK(adapter.debt() == 28);
    CHECK(one(adapter, 16, regControl, 3).delay == 6);
    CHECK(adapter.debt() == 26);
    // A filler can't repay: it would have to go back.
    DeviceOp filler;
    CHECK_FALSE(adapter.fill(20, filler));
    CHECK(one(adapter, 100, regControl, 4).delay == 101 - 42);
    CHECK(adapter.debt() == 0);
}

TEST_CASE("a delay of 1 to 5 cycles goes out as 6")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    CHECK(one(adapter, 0, regControl, 1).delay == 0);
    DeviceOp filler;
    REQUIRE(adapter.fill(1000, filler));
    CHECK(filler == sidout::delayOp(1014));
    // Due 3 device cycles after the filler: a HardSID has no delay that short.
    CHECK(one(adapter, 1002, regControl, 2).delay == 6);
    CHECK(adapter.debt() == 3);
    CHECK(one(adapter, 2000, regControl, 3).delay == 2029 - 1020);
    // Due 5 after the write before, device cycle 2034: the unit would take 6 for that.
    CHECK(one(adapter, 2004, regControl, 3).delay == 6);
    CHECK(adapter.debt() == 1);
    // And 6 are 6.
    CHECK(one(adapter, 2011, regControl, 3).delay == 6);
    CHECK(adapter.debt() == 0);

    // Right at the filler's end no delay is needed at all: the filler was the gap.
    REQUIRE(adapter.fill(3000, filler));
    CHECK(one(adapter, 3000, regControl, 4).delay == 0);
    // But a filler too short to be a gap doesn't count as one.
    CHECK(one(adapter, 3001, regControl, 5).delay == 6);
}

TEST_CASE("a filler brings the timeline up to its cycle, or waits for 6 cycles to do")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    DeviceOp filler = sidout::writeOp(7, 1, 2, 3);
    CHECK_FALSE(adapter.fill(0, filler));
    CHECK_FALSE(adapter.fill(5, filler));  // device cycle 5
    CHECK(filler == sidout::writeOp(7, 1, 2, 3));  // untouched
    REQUIRE(adapter.fill(6, filler));
    CHECK(filler == sidout::delayOp(6));
    REQUIRE(adapter.fill(5000, filler));
    CHECK(filler == sidout::delayOp(5074 - 6));
    CHECK(adapter.emittedCycles() == 5074);
    // The next write is timed from its own cycle, so the filler shifted nothing.
    CHECK(one(adapter, 6000, regControl, 1).delay == 6089 - 5074);
}

TEST_CASE("a cycle that goes back is counted and taken as the one before it")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    DeviceOp filler;
    REQUIRE(adapter.fill(5000, filler));
    // A filler that went too far: the write goes out at once, 26 cycles late.
    CHECK(one(adapter, 4974, regControl, 1).delay == 0);
    CHECK(adapter.cyclesBehind() == 1);
    CHECK(adapter.worstBehind() == 26);
    CHECK(one(adapter, 4980, regControl, 2).delay == sidout::minWriteGap);
    CHECK(adapter.cyclesBehind() == 2);
    // Back in step once the cycles pass where the filler ended.
    CHECK(one(adapter, 6000, regControl, 3).delay == 6089 - 5074 - sidout::minWriteGap);
    CHECK(adapter.cyclesBehind() == 2);
}

TEST_CASE("a timeline starts at the cycle it is given")
{
    ClockAdapter adapter = adapterFor(C64Clock::Pal);
    adapter.start(1'000'000);
    CHECK(one(adapter, 1'001'000, regControl, 1).delay == 1014);
    adapter.start(500);
    CHECK(adapter.emittedCycles() == 0);
    CHECK(adapter.idealCycles() == 0);
    CHECK(one(adapter, 500, regControl, 1).delay == 0);
}

} // namespace
} // namespace flipsid
