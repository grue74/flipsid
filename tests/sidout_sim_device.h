// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A simulated SID device for the scheduler's tests (DESIGN §7.3, "Tests without
// hardware"): a unit that executes what it is sent on a virtual clock, the way a
// HardSID 4U was measured to. Not part of the app.
//
// - The test owns the time: the device reads it through a reference.
// - Ops go into an open package, which closes at 254 words or at a flush. A closed
//   package is sent only while the unit then holds 8 at most, the executing one included
//   (an idle unit counts as holding one); otherwise the call is Busy.
// - Packages execute back to back at `rateHz` device cycles a second. A unit that runs
//   empty stops; the next package starts when it lands.
// - position() is the start of the executing package as of the last status read, which
//   every send, abort and poll makes.
// - Every write is handed to `onWrite` with its device cycle and its exact host time,
//   once it has run. abort() drops the ones that haven't.

#pragma once

#include <flipsid/sidout/clock_adapter.h>
#include <flipsid/sidout/sid_device.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace flipsid::sidout::testing {

struct ExecutedWrite {
    std::uint64_t cycle = 0;  // device cycles executed before it, since the device was made
    double hostNs = 0.0;
    std::uint8_t socket = 0;
    std::uint8_t reg = 0;
    std::uint8_t value = 0;
};

class SimDevice final : public SidDevice {
public:
    static constexpr std::size_t packageWords = 254;
    static constexpr unsigned pendingCap = 8;

    explicit SimDevice(const std::int64_t& nowNs) : now_(nowNs) {}

    // --- what a test sets ---
    double rateHz = 1'000'000.0;
    std::function<void(const ExecutedWrite&)> onWrite;
    // Every send is refused with Busy while set.
    bool holdBusy = false;
    // The next call that talks to the unit gives this instead, once.
    std::optional<DeviceResult> failNext;
    std::int64_t stalled = 0;
    // What abortTookUs() says. The abort itself takes no time here: the test owns the
    // clock, and `spend` (called by abort() with abortTook, in us) lets it move it.
    std::int64_t abortTook = 0;
    std::function<void(std::int64_t)> spend;
    // A unit with fewer sockets, or one that sounds one at a time (a UPlay: 2 and 1).
    unsigned sockets = maxSockets;
    unsigned live = maxSockets;
    static constexpr std::uint8_t connectCommand = 0xA0;
    static constexpr std::uint32_t connectCycles = 200'000;
    // Keeps every op submit() takes in `ops`.
    bool capture = false;
    std::vector<DeviceOp> ops;

    // --- what a test reads ---
    std::uint64_t packagesSent = 0;
    std::uint64_t aborts = 0;
    std::uint64_t busy = 0;
    std::uint64_t statusReads = 0;
    std::uint64_t writesExecuted = 0;
    std::uint64_t writesDropped = 0;     // by an abort
    std::uint64_t floorViolations = 0;   // a write under 6 cycles after the one before, or a bare delay of 1-3
    std::uint64_t longestPackage = 0;    // cycles
    unsigned mostInUnit = 0;
    std::uint64_t idleStarts = 0;        // packages that found the unit empty

    // Runs the unit up to the test's time.
    void advance()
    {
        const double now = static_cast<double>(now_);
        while (!queue_.empty()) {
            Package& package = queue_.front();
            while (package.next < package.writes.size()
                   && package.writes[package.next].hostNs <= now) {
                emit(package.writes[package.next++]);
            }
            if (package.endNs > now) {
                break;
            }
            queue_.pop_front();
        }
    }
    // Device cycles executed by now, exactly.
    double executedNow()
    {
        advance();
        if (queue_.empty()) {
            return static_cast<double>(sent_);
        }
        const Package& package = queue_.front();
        const double into = (static_cast<double>(now_) - package.startNs) * rateHz / 1e9;
        return static_cast<double>(package.startCycle) + std::max(into, 0.0);
    }
    unsigned inUnit()
    {
        advance();
        return static_cast<unsigned>(queue_.size());
    }
    bool hasUnsent() const { return closed_.has_value() || !open_.ops.empty(); }

    // --- SidDevice ---
    unsigned socketCount() const noexcept override { return sockets; }
    unsigned liveSockets() const noexcept override { return live; }
    // A stand-in for a UPlay's relay switch: a delay, then a control word naming the socket.
    std::size_t connectOps(std::uint8_t socket, std::span<DeviceOp, maxConnectOps> out) const noexcept override
    {
        if (live >= sockets) {
            return 0;
        }
        out[0] = delayOp(4);
        out[1] = controlOp(connectCycles, connectCommand, socket);
        return 2;
    }
    DeviceResult open(const SocketMask&) override
    {
        ready_ = true;
        return DeviceResult::Ok;
    }
    void close() noexcept override
    {
        ready_ = false;
        open_ = {};
        closed_.reset();
    }
    bool ready() const noexcept override { return ready_; }

    SubmitResult submit(std::span<const DeviceOp> batch) override
    {
        SubmitResult result;
        if (!ready_) {
            result.result = DeviceResult::NotOpen;
            return result;
        }
        if (closed_) {
            result.result = send();
            if (result.result != DeviceResult::Ok) {
                return result;
            }
        }
        for (const DeviceOp& op : batch) {
            const std::size_t words = wordsOf(op);
            if (open_.words + words > packageWords) {
                closed_ = std::move(open_);
                open_ = {};
                result.result = send();
                if (result.result != DeviceResult::Ok) {
                    return result;
                }
            }
            open_.ops.push_back(op);
            open_.words += words;
            if (capture) {
                ops.push_back(op);
            }
            ++result.accepted;
        }
        return result;
    }

    DeviceResult flush() override
    {
        if (!ready_) {
            return DeviceResult::NotOpen;
        }
        if (closed_) {
            const DeviceResult result = send();
            if (result != DeviceResult::Ok) {
                return result;
            }
        }
        if (open_.ops.empty()) {
            return DeviceResult::Ok;
        }
        closed_ = std::move(open_);
        open_ = {};
        return send();
    }

    DeviceResult abort() override
    {
        if (!ready_) {
            return DeviceResult::NotOpen;
        }
        open_ = {};
        closed_.reset();
        if (const auto failed = takeFailure()) {
            return *failed;
        }
        readStatus();
        if (!queue_.empty()) {
            for (const Package& package : queue_) {
                writesDropped += package.writes.size() - package.next;
            }
            queue_.clear();
        }
        ++aborts;
        position_ = sent_;
        empty_ = true;
        sinceWrite_ = longAgo;
        if (spend) {
            spend(abortTook);
        }
        return DeviceResult::Ok;
    }

    DeviceResult poll() override
    {
        if (!ready_) {
            return DeviceResult::NotOpen;
        }
        if (const auto failed = takeFailure()) {
            return *failed;
        }
        readStatus();
        return DeviceResult::Ok;
    }

    std::int64_t abortTookUs() const noexcept override { return abortTook; }
    std::uint64_t position() const noexcept override { return position_; }
    std::uint64_t sentCycles() const noexcept override { return sent_; }
    std::uint64_t statusSerial() const noexcept override { return statusReads; }
    bool queueEmpty() const noexcept override { return empty_; }
    std::int64_t stalledUs() const noexcept override { return stalled; }

private:
    static constexpr std::uint64_t longAgo = std::uint64_t{1} << 62;

    struct Building {
        std::vector<DeviceOp> ops;
        std::size_t words = 0;
    };
    struct Package {
        std::uint64_t startCycle = 0;
        std::uint64_t cycles = 0;
        double startNs = 0.0;
        double endNs = 0.0;
        std::vector<ExecutedWrite> writes;
        std::size_t next = 0;
    };

    // A write is one word. A delay is `n EE` below 256, `hi EF` with a low byte of 0,
    // else both; at most 65,535 a pair.
    static std::size_t wordsOf(const DeviceOp& op)
    {
        std::size_t words = op.write ? 1 : 0;
        std::uint64_t delay = op.delay;
        while (delay != 0) {
            const std::uint64_t part = std::min<std::uint64_t>(delay, 65'535);
            words += part < 256 || (part & 0xFF) == 0 ? 1 : 2;
            delay -= part;
        }
        return words;
    }

    std::optional<DeviceResult> takeFailure()
    {
        if (!failNext) {
            return std::nullopt;
        }
        const DeviceResult result = *failNext;
        failNext.reset();
        if (result != DeviceResult::Busy && result != DeviceResult::Timeout) {
            close();
        }
        return result;
    }

    void readStatus()
    {
        advance();
        ++statusReads;
        position_ = std::max(position_, queue_.empty() ? sent_ : queue_.front().startCycle);
        empty_ = queue_.empty();
    }

    void emit(const ExecutedWrite& write)
    {
        ++writesExecuted;
        if (onWrite) {
            onWrite(write);
        }
    }

    // Sends the closed package if the unit has room for it.
    DeviceResult send()
    {
        if (const auto failed = takeFailure()) {
            return *failed;
        }
        readStatus();
        const unsigned held = std::max<unsigned>(static_cast<unsigned>(queue_.size()), 1);
        if (holdBusy || held + 1 > pendingCap) {
            ++busy;
            return DeviceResult::Busy;
        }
        Package package;
        package.startCycle = sent_;
        if (queue_.empty()) {
            package.startNs = static_cast<double>(now_);
            ++idleStarts;
        } else {
            package.startNs = queue_.back().endNs;
        }
        const double nsPerCycle = 1e9 / rateHz;
        std::uint64_t cycles = 0;
        for (const DeviceOp& op : closed_->ops) {
            if (!op.write && op.delay != 0 && op.delay < minDeviceDelay) {
                ++floorViolations;
            }
            cycles += op.delay;
            sinceWrite_ = std::min(sinceWrite_ + op.delay, longAgo);
            if (op.write) {
                if (sinceWrite_ < minWriteGap) {
                    ++floorViolations;
                }
                sinceWrite_ = 0;
                package.writes.push_back(ExecutedWrite{
                    sent_ + cycles, package.startNs + static_cast<double>(cycles) * nsPerCycle,
                    op.socket, op.reg, op.value});
            }
        }
        package.cycles = cycles;
        package.endNs = package.startNs + static_cast<double>(cycles) * nsPerCycle;
        sent_ += cycles;
        longestPackage = std::max(longestPackage, cycles);
        queue_.push_back(std::move(package));
        closed_.reset();
        ++packagesSent;
        mostInUnit = std::max(mostInUnit, static_cast<unsigned>(queue_.size()));
        return DeviceResult::Ok;
    }

    const std::int64_t& now_;
    bool ready_ = false;
    Building open_;
    std::optional<Building> closed_;
    std::deque<Package> queue_;
    std::uint64_t sent_ = 0;
    std::uint64_t position_ = 0;
    std::uint64_t sinceWrite_ = longAgo;
    bool empty_ = true;
};

} // namespace flipsid::sidout::testing
