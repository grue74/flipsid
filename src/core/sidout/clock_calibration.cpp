// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/clock_calibration.h>

#include <algorithm>
#include <cmath>
#include <span>

namespace flipsid::sidout {

namespace {

// The driver closed the unit, or never had it.
bool isClosed(DeviceResult result) noexcept
{
    return result != DeviceResult::Ok && result != DeviceResult::Busy
           && result != DeviceResult::Timeout;
}

} // namespace

void ClockMeter::restart() noexcept
{
    *this = ClockMeter{};
}

void ClockMeter::sample(std::int64_t beforeNs, std::int64_t afterNs, std::uint64_t position,
                        bool byCursor) noexcept
{
    if (has_ && position == prevPosition_) {
        // Still the old position at some moment of this read: the boundary comes later.
        prevBeforeNs_ = beforeNs;
        prevByCursor_ = byCursor;
        return;
    }
    if (has_ && position > prevPosition_ && byCursor && prevByCursor_) {
        if (skipped_ < calibrationSkippedMoves) {
            ++skipped_;
        } else {
            const Move move{position, prevBeforeNs_, afterNs};
            if (earlyCount_ < early_.size()) {
                early_[earlyCount_++] = move;
            }
            late_[lateNext_] = move;
            lateNext_ = (lateNext_ + 1) % late_.size();
            lateCount_ = std::min(lateCount_ + 1, late_.size());
            ++moves_;
        }
    }
    has_ = true;
    prevPosition_ = position;
    prevBeforeNs_ = beforeNs;
    prevByCursor_ = byCursor;
}

ClockEstimate ClockMeter::estimate() const noexcept
{
    ClockEstimate best;
    double bestBound = 0.0;
    for (std::size_t i = 0; i < earlyCount_; ++i) {
        const Move& first = early_[i];
        for (std::size_t j = 0; j < lateCount_; ++j) {
            const Move& last = late_[j];
            if (last.position <= first.position) {
                continue;
            }
            // Between the midpoints, give or take half of both widths.
            const double span =
                static_cast<double>((last.loNs - first.loNs) + (last.hiNs - first.hiNs)) / 2.0;
            const double slack =
                static_cast<double>((last.hiNs - last.loNs) + (first.hiNs - first.loNs)) / 2.0;
            if (span <= 2.0 * slack) {
                continue;
            }
            // The shortest time the cycles can have taken gives the highest rate, and that
            // side of the interval is the wider one.
            const double bound = slack / (span - slack);
            if (best.valid && bound >= bestBound) {
                continue;
            }
            bestBound = bound;
            best.valid = true;
            best.cycles = last.position - first.position;
            best.seconds = span / 1e9;
            best.hz = static_cast<double>(best.cycles) / best.seconds;
            best.ppm = (best.hz / defaultDeviceHz - 1.0) * 1e6;
            best.boundPpm = bound * 1e6;
        }
    }
    return best;
}

ClockCalibration::ClockCalibration(SidDevice& device, double seconds) noexcept : device_(device)
{
    const double wanted = std::isfinite(seconds) && seconds > 0.0 ? seconds
                                                                   : calibrationDefaultSeconds;
    const double kept = std::clamp(wanted, calibrationMinSeconds, calibrationMaxSeconds);
    total_ = std::max<std::uint64_t>(
        4, static_cast<std::uint64_t>(std::llround(kept * defaultDeviceHz / calibrationPackageCycles)));
}

double ClockCalibration::totalSeconds() const noexcept
{
    return static_cast<double>(total_) * calibrationPackageCycles / defaultDeviceHz;
}

double ClockCalibration::sentSeconds() const noexcept
{
    return static_cast<double>(sent_) * calibrationPackageCycles / defaultDeviceHz;
}

bool ClockCalibration::done() const noexcept
{
    return sent_ == total_ && !held_
           && device_.sentCycles() - device_.position() < 2 * std::uint64_t{calibrationPackageCycles};
}

void ClockCalibration::observe(std::int64_t beforeNs, std::int64_t afterNs) noexcept
{
    const std::uint64_t position = device_.position();
    const std::uint64_t queued = device_.sentCycles() - position;
    meter_.sample(beforeNs, afterNs, position, queued >= 2 * std::uint64_t{calibrationPackageCycles});
    if (position != lastPosition_) {
        lastPosition_ = position;
        movedNs_ = afterNs;
    }
    lastNs_ = afterNs;
}

DeviceResult ClockCalibration::step(const Clock& now)
{
    std::int64_t beforeNs = now();
    if (!begun_) {
        // "Still" counts from here, also when the first reads fail.
        begun_ = true;
        movedNs_ = beforeNs;
    }
    DeviceResult result = device_.poll();
    std::int64_t afterNs = now();
    if (isClosed(result)) {
        return result;
    }
    if (result == DeviceResult::Ok) {
        if (sent_ != 0 && sent_ != total_ && device_.queueEmpty()) {
            // The unit idled: its timeline has a hole of unknown length.
            ++restarts_;
            meter_.restart();
        }
        observe(beforeNs, afterNs);
    } else {
        lastNs_ = afterNs;
    }

    while ((sent_ != total_ || held_)
           && device_.sentCycles() - device_.position() < calibrationQueueCycles) {
        // A send reads the status too, so it is timed like a read.
        beforeNs = now();
        if (!held_) {
            const DeviceOp package = delayOp(calibrationPackageCycles);
            const SubmitResult taken = device_.submit(std::span<const DeviceOp>(&package, 1));
            if (taken.accepted != 0) {
                held_ = true;
                ++sent_;
            }
            result = taken.result;
        } else {
            result = DeviceResult::Ok;
        }
        if (result == DeviceResult::Ok) {
            result = device_.flush();
        }
        afterNs = now();
        if (isClosed(result)) {
            return result;
        }
        if (result != DeviceResult::Ok) {
            lastNs_ = afterNs;
            break;
        }
        held_ = false;
        observe(beforeNs, afterNs);
    }
    return result;
}

} // namespace flipsid::sidout
