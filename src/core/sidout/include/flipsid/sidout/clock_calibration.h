// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Measuring a unit's clock against the host's (DESIGN §7.3, "Pitch and calibration as
// built"): packages of one delay each, no SID register written, timed by the steps of the
// device's position. What hardsid_probe's `drift a` does, through SidDevice.
//
// - A position step is a package boundary, seen by the first status read after it. So its
//   time is only known to lie between the start of the last read that still gave the old
//   position and the end of the one that gave the new: an interval, a few milliseconds
//   wide, or as wide as a stall of the host.
// - The rate is the cycles between an early and a late boundary over the time between
//   their intervals' midpoints. It can be off by half of both widths over that time and no
//   more: that is the bound, a worst case and not a standard deviation.
// - Of the first and the last boundaries the pair with the smallest bound is taken, so one
//   stalled read at either end doesn't decide it.
// - It assumes the unit's clock is steady over the run and that a status read is live
//   (measured: bring-up run 7). The host's own clock is taken as exact: the figure is this
//   unit against this computer.
//
// Pure logic, the time passed in; nothing here allocates.

#pragma once

#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/sid_device.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace flipsid::sidout {

// One package: a single delay of this many device cycles (15 ms), as the scheduler's.
inline constexpr std::uint32_t calibrationPackageCycles = 15'000;
// Packages are sent while the unit holds less than this: 8 packages, the fill rule's cap,
// so a host stall of up to about 100 ms doesn't run the unit empty.
inline constexpr std::uint64_t calibrationQueueCycles = 8 * calibrationPackageCycles;
// The length of a run when the request names none, and what a request may ask for.
inline constexpr double calibrationDefaultSeconds = 180.0;
inline constexpr double calibrationMinSeconds = 0.25;
inline constexpr double calibrationMaxSeconds = 3600.0;
// Between two status reads.
inline constexpr std::int64_t calibrationPollNs = 2'000'000;
// A result with a worse bound than this isn't offered for storing.
inline constexpr double calibrationMaxBoundPpm = 50.0;
// The first boundaries after an idle unit starts aren't used: whether its first delay
// counts in full is not known (DESIGN §7.3, "To verify on the hardware", item 10).
inline constexpr unsigned calibrationSkippedMoves = 2;

struct ClockEstimate {
    bool valid = false;
    double hz = 0.0;        // device cycles per host second
    double ppm = 0.0;       // against defaultDeviceHz
    double boundPpm = 0.0;  // the figure is within this of the truth, worst case
    double seconds = 0.0;   // the host time between the two boundaries used
    std::uint64_t cycles = 0;
    bool operator==(const ClockEstimate&) const = default;
};

// Whether a result may be stored as a clock offset: measured, and its bound small enough
// for the figure to say something.
constexpr bool calibrationStorable(const ClockEstimate& estimate) noexcept
{
    return estimate.valid && estimate.boundPpm <= calibrationMaxBoundPpm;
}

class ClockMeter {
public:
    // Forgets every boundary: after the unit ran empty, its timeline has a hole.
    void restart() noexcept;

    // One status read: the host's time just before and just after the call that made it,
    // and the position it gave. `byCursor`: the unit held two packages or more, so the
    // position is the play cursor's and not the driver's reckoning of an ended queue.
    void sample(std::int64_t beforeNs, std::int64_t afterNs, std::uint64_t position,
                bool byCursor) noexcept;

    ClockEstimate estimate() const noexcept;
    std::uint64_t moves() const noexcept { return moves_; }

private:
    static constexpr std::size_t windowSize = 32;

    struct Move {
        std::uint64_t position = 0;
        std::int64_t loNs = 0;  // the boundary came after this
        std::int64_t hiNs = 0;  // and not after this
    };

    bool has_ = false;
    bool prevByCursor_ = false;
    std::uint64_t prevPosition_ = 0;
    std::int64_t prevBeforeNs_ = 0;
    unsigned skipped_ = 0;
    std::uint64_t moves_ = 0;
    // The first boundaries, and a ring of the last.
    std::array<Move, windowSize> early_{};
    std::size_t earlyCount_ = 0;
    std::array<Move, windowSize> late_{};
    std::size_t lateCount_ = 0;
    std::size_t lateNext_ = 0;
};

// One calibration run on an open device: step() until done() or a result that closed the
// device. The caller sleeps calibrationPollNs between steps, and ends the run early with
// SidDevice::abort().
class ClockCalibration {
public:
    using Clock = std::function<std::int64_t()>;

    // `seconds` of the unit's time, kept to calibrationMinSeconds-calibrationMaxSeconds.
    ClockCalibration(SidDevice& device, double seconds) noexcept;

    // A status read, then packages while the unit has room. Busy and Timeout are the
    // device's "not now" and the run goes on; the other failures closed the device.
    DeviceResult step(const Clock& now);
    // Everything is sent, and no boundary is left that the play cursor would show.
    bool done() const noexcept;

    ClockEstimate estimate() const noexcept { return meter_.estimate(); }
    double totalSeconds() const noexcept;
    // Of the unit's time, by what was sent.
    double sentSeconds() const noexcept;
    std::uint64_t packagesSent() const noexcept { return sent_; }
    // Times the unit was found idle with packages still to come: the host fell behind, and
    // the timing started over from there.
    std::uint32_t restarts() const noexcept { return restarts_; }
    // Host time since the position last moved (or since the first step).
    std::int64_t stillNs() const noexcept { return begun_ ? lastNs_ - movedNs_ : 0; }

private:
    void observe(std::int64_t beforeNs, std::int64_t afterNs) noexcept;

    SidDevice& device_;
    ClockMeter meter_;
    std::uint64_t total_ = 0;  // packages
    std::uint64_t sent_ = 0;
    bool held_ = false;        // one package is submitted and not flushed yet
    std::uint32_t restarts_ = 0;
    bool begun_ = false;
    std::uint64_t lastPosition_ = 0;
    std::int64_t movedNs_ = 0;
    std::int64_t lastNs_ = 0;
};

} // namespace flipsid::sidout
