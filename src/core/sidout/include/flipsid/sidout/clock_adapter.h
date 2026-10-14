// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The clock adapter (DESIGN §7.3, "Clock, tempo, pitch and drift"): turns a tune's register
// writes, stamped in C64 CPU cycles, into device ops on a SID device's own clock. A
// HardSID 4U runs its chips at about 1 MHz whatever the tune was made for, so:
//
// - Tempo, always: device cycles = C64 cycles x deviceHz / clockHz, from the exact
//   rationals (PAL 17,734,475/18 Hz, NTSC 14,318,180/14 Hz) with an integer remainder, so
//   no rounding error builds up however long a tune plays.
// - Pitch, an option: the three frequency registers are rescaled by clockHz / deviceHz,
//   which puts the notes back where the tune meant them (PAL would be 25.7 cents sharp at
//   1 MHz, NTSC 38.9 cents flat). "Raw" passes the tune's own values through.
// - The write gap: at least 6 device cycles between two writes, whatever their sockets.
//   What that adds is taken back out of later delays.
//
// Pure: no I/O, no allocation, no clock of its own. One thread uses an adapter.
//
//     ClockAdapter adapter;
//     adapter.configure(C64Clock::Pal, 1'000'000.0, PitchMode::Corrected);
//     adapter.start(cycleNow);
//     std::array<DeviceOp, maxOpsPerWrite> ops;
//     const std::size_t count = adapter.write(cycle, chip, socket, reg, value, ops);

#pragma once

#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace flipsid::sidout {

enum class C64Clock : std::uint8_t { Pal, Ntsc };

enum class PitchMode : std::uint8_t {
    Corrected,  // frequency registers rescaled to the device's clock
    Raw         // the tune's own values: sharp on a PAL tune, flat on an NTSC one
};

// A tune has up to three SIDs.
inline constexpr unsigned maxChips = 3;
inline constexpr unsigned voicesPerChip = 3;
// Measured on a HardSID 4U (bring-up runs 14-16): a delay and its write take 6 cycles at
// least. 4 cycles before a write, the vendor's minimum, run as 6, and 5 as 6; from 6 up
// the unit is exact. Closer writes would put it behind by the difference, every time.
inline constexpr std::uint32_t minWriteGap = 6;
inline constexpr double defaultDeviceHz = 1'000'000.0;
// What configure() accepts: a unit's calibrated rate is some hundred ppm off 1 MHz, and
// the bounds keep the arithmetic inside 64 bits.
inline constexpr double minDeviceHz = 500'000.0;
inline constexpr double maxDeviceHz = 2'000'000.0;
// A frequency write whose scaled high byte changes goes out as two: high, then low.
inline constexpr std::size_t maxOpsPerWrite = 2;

// The C64's CPU clock as a fraction, in Hz: four times the colour burst through the
// VIC-II's divider.
struct ClockRational {
    std::uint64_t numerator;
    std::uint64_t denominator;
};
constexpr ClockRational c64ClockHz(C64Clock clock) noexcept
{
    return clock == C64Clock::Ntsc ? ClockRational{14'318'180, 14} : ClockRational{17'734'475, 18};
}

class ClockAdapter {
public:
    // PAL, 1 MHz, pitch corrected, started at cycle 0.
    ClockAdapter() noexcept;

    // Sets the clocks and starts a new timeline at C64 cycle 0. deviceHz is kept to the
    // millihertz. False, with nothing changed, when it is outside minDeviceHz-maxDeviceHz.
    bool configure(C64Clock clock, double deviceHz, PitchMode pitch) noexcept;
    // A new timeline: `c64Cycle` is its start, nothing is owed, and every chip's frequency
    // registers count as 0, which is what the reset sequence leaves in a real chip.
    void start(std::int64_t c64Cycle = 0) noexcept;

    C64Clock clock() const noexcept { return clock_; }
    PitchMode pitch() const noexcept { return pitch_; }
    double deviceHz() const noexcept { return static_cast<double>(deviceMilliHz_) / 1000.0; }

    // A write of the tune at `c64Cycle` to `reg` of its SID number `chip` (0-2), which sits
    // in `socket`. Gives one op, or two for a frequency register whose other byte changes
    // with it; the first one's delay counts from the op before, whichever call made it.
    // Returns how many. Nothing for a chip or register out of range.
    //
    // Cycles never go back; one that does is taken as the cycle before it (see
    // cyclesBehind()), so the write goes out as soon as the gap allows.
    std::size_t write(std::int64_t c64Cycle, unsigned chip, std::uint8_t socket, std::uint8_t reg,
                      std::uint8_t value, std::span<DeviceOp, maxOpsPerWrite> out) noexcept;

    // Brings the device's timeline up to `c64Cycle` with a delay and no write, so that it
    // runs on through a stretch where the tune writes nothing. False, with `out`
    // untouched, when fewer than the write gap's device cycles are missing: those go into the next op.
    bool fill(std::int64_t c64Cycle, DeviceOp& out) noexcept;

    // A frequency register pair on the device's clock: min(0xFFFF, round(fn x clockHz /
    // deviceHz)). The same value in raw mode.
    std::uint16_t scaleFrequency(std::uint16_t fn) const noexcept;

    // Where the timeline stands, in device cycles from start(): where the last cycle
    // given falls exactly, and the delays handed out so far. They differ by debt() while
    // padding is owed, and by less than the write gap a fill() left for the next op.
    std::uint64_t idealCycles() const noexcept { return ideal_; }
    std::uint64_t emittedCycles() const noexcept { return emitted_; }
    // Device cycles the write gap has added that later delays haven't given back yet.
    std::uint64_t debt() const noexcept { return emitted_ > ideal_ ? emitted_ - ideal_ : 0; }
    // Calls whose cycle was earlier than the one before, and by how much the worst was.
    std::uint64_t cyclesBehind() const noexcept { return behind_; }
    std::int64_t worstBehind() const noexcept { return worstBehind_; }

private:
    void advanceTo(std::int64_t c64Cycle) noexcept;
    DeviceOp emit(std::uint8_t socket, std::uint8_t reg, std::uint8_t value) noexcept;

    C64Clock clock_ = C64Clock::Pal;
    PitchMode pitch_ = PitchMode::Corrected;
    std::uint64_t deviceMilliHz_ = 1'000'000'000;
    // device cycles = C64 cycles x ratioNum_ / ratioDen_.
    std::uint64_t ratioNum_ = 0;
    std::uint64_t ratioDen_ = 1;

    std::int64_t lastCycle_ = 0;
    std::uint64_t remainder_ = 0;  // of the division, in 1/ratioDen_ device cycles
    std::uint64_t ideal_ = 0;
    std::uint64_t emitted_ = 0;
    // Device cycles since the last write, so a delay-only op in between counts for the gap.
    std::uint64_t sinceWrite_ = 0;
    std::uint64_t behind_ = 0;
    std::int64_t worstBehind_ = 0;

    // Per chip and voice: the tune's own frequency, and the scaled one the chip holds.
    std::array<std::array<std::uint16_t, voicesPerChip>, maxChips> tuneFrequency_{};
    std::array<std::array<std::uint16_t, voicesPerChip>, maxChips> chipFrequency_{};
};

} // namespace flipsid::sidout
