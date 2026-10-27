// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// SidDevice: the boundary between core/sidout and a driver for SID hardware that the host
// feeds with cycle-stamped writes (DESIGN §7.3, "Modules and data flow"). The scheduler
// talks to this and nothing else; hardsid's HardSidDevice sits behind it, and the tests
// put a simulated unit there.
//
// The model, which is a HardSID 4U's:
// - The device runs one timeline for all its sockets. submit() appends ops to it; the
//   driver packs them and sends what it has packed when the unit has room.
// - Positions are in device cycles and count the delays of what was sent: sentCycles() is
//   all of it, position() what the unit has executed of that. What submit() took but the
//   driver hasn't sent yet is in neither.
// - A unit that runs empty stops its timeline; it goes on when the next ops land.
// - abort() drops everything queued and unsent. What it dropped counts as executed.
//
// Every call is bounded by the driver's own timeouts and comes from one thread (the
// SID-out service's). Nothing here allocates.

#pragma once

#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace flipsid::sidout {

enum class DeviceResult : std::uint8_t {
    Ok,
    Busy,     // the unit has no room: nothing was sent, try again later
    Timeout,  // one transfer timed out and nothing went out; the unit is still open
    Gone,     // unplugged; the device is closed
    InUse,    // another program has the unit; the device is closed
    Failed,   // the device is closed; the driver knows why
    NotOpen   // the call needs an open device
};

struct SubmitResult {
    DeviceResult result = DeviceResult::Ok;
    // Ops taken from the front of the span. They are never handed back, also when the
    // result is Busy: go on from here once the unit has room.
    std::size_t accepted = 0;
    bool operator==(const SubmitResult&) const = default;
};

// The sockets that have a chip set.
using SocketMask = std::array<bool, maxSockets>;

// The longest sequence connectOps() gives.
inline constexpr std::size_t maxConnectOps = 10;

// The shortest delay a device takes without a write after it; a write's own delay is at
// least minWriteGap (clock_adapter.h).
inline constexpr std::uint32_t minDeviceDelay = 4;

class SidDevice {
public:
    virtual ~SidDevice() = default;

    // Sockets the unit has (4 on a HardSID 4U). Which of them hold a chip, and which
    // model, nothing can detect: that is configuration (socket_plan.h).
    virtual unsigned socketCount() const noexcept = 0;
    // Sockets that can sound at the same time. Fewer than socketCount() on a unit that
    // connects one chip at a time (a HardSID UPlay's relay, #304): a tune with more SIDs
    // than this can't play on it, and changing socket takes connectOps().
    virtual unsigned liveSockets() const noexcept { return socketCount(); }
    // The ops that connect `socket` on such a unit: they power-cycle and reset its chip, so
    // its registers are 0 afterwards, and they take a while of the unit's time (about
    // 250 ms on a UPlay). 0 when nothing is needed for it.
    virtual std::size_t connectOps(std::uint8_t socket, std::span<DeviceOp, maxConnectOps> out) const noexcept
    {
        (void)socket;
        (void)out;
        return 0;
    }

    // Opens the unit and resets the given sockets. Ok leaves it ready, with that reset
    // queued. Also the reopen after a failure.
    virtual DeviceResult open(const SocketMask& sockets) = 0;
    virtual void close() noexcept = 0;
    // Open, and submit() may be called.
    virtual bool ready() const noexcept = 0;

    // Appends ops to the timeline. The driver sends what fills a package, when the unit
    // has room; Busy means it has none, and `accepted` says how far the call got.
    virtual SubmitResult submit(std::span<const DeviceOp> ops) = 0;
    // Sends what submit() took and the driver still holds. Ok: nothing is held back.
    virtual DeviceResult flush() = 0;
    // Drops what is unsent and what the unit has queued, and waits until the unit says so.
    // No I/O when the unit never got anything.
    virtual DeviceResult abort() = 0;
    // How long the last abort() waited for the unit, in microseconds of host time; 0 when
    // it did no I/O. What is submitted next starts that much after the caller's clock.
    virtual std::int64_t abortTookUs() const noexcept = 0;
    // Reads the unit's status, so that position() and the calls after it are fresh.
    virtual DeviceResult poll() = 0;

    // Device cycles executed, as of the last status read. A driver may know it only to
    // the start of the package that is executing (up to 15 ms); it never steps back.
    virtual std::uint64_t position() const noexcept = 0;
    // The delays of everything sent, on position()'s scale and up to date after every
    // call: an abort raises position() to it.
    virtual std::uint64_t sentCycles() const noexcept = 0;
    // Goes up with every status read, whichever call made it: position() is as of then.
    virtual std::uint64_t statusSerial() const noexcept = 0;
    // Nothing queued and nothing executing, as of the last status read.
    virtual bool queueEmpty() const noexcept = 0;
    // How long the unit has held more than one package without getting on, across the
    // status reads so far; 0 when it moves. The scheduler judges (schedulerStallNs).
    virtual std::int64_t stalledUs() const noexcept = 0;
    // The driver's view of the unit in a line, for the log when the scheduler finds it
    // taking nothing (schedulerStuckNs): its counters and cursors, as of the last status.
    virtual std::string stateText() const { return {}; }
};

} // namespace flipsid::sidout
