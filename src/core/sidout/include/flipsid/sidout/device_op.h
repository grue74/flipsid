// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// What core/sidout hands a SID device driver (DESIGN §7.3, "Modules and data flow"): wait
// `delay` device cycles, then write `value` to register `reg` of the chip in `socket`. The
// delay comes first because that is how the hardware's timeline works: all sockets share
// one clock, and a write happens when the delays before it have run out.
//
// Cycles here are the device's own (1 MHz on a HardSID 4U), already converted from the
// C64's by the clock adapter.

#pragma once

#include <cstdint>
#include <span>

namespace flipsid::sidout {

// A HardSID 4U has four; nothing larger is planned.
inline constexpr unsigned maxSockets = 4;
// $00-$18 are the SID's write registers. $19-$1F are never written: they are read-only on
// a MOS chip, and $1D-$1F are configuration registers on ARMSID and FPGASID replacements.
inline constexpr std::uint8_t lastWriteRegister = 0x18;
inline constexpr unsigned sidRegisterCount = lastWriteRegister + 1;

struct DeviceOp {
    std::uint32_t delay = 0;  // device cycles to wait first
    std::uint8_t socket = 0;  // 0-3
    std::uint8_t reg = 0;     // $00-$18; a control word's command
    std::uint8_t value = 0;   // a control word's data
    bool write = true;        // false: only the delay (a filler, or a throwaway first delay)
    // A word for the device itself, not a SID: a HardSID UPlay's or Uno's power and relay
    // (#304). Only a driver's own sequences make one (SidDevice::connectOps()); it counts
    // as a write for the delay floors, and isValid() says no to it, so nothing takes it
    // for a register.
    bool control = false;
    bool operator==(const DeviceOp&) const = default;
};

constexpr DeviceOp writeOp(std::uint32_t delay, std::uint8_t socket, std::uint8_t reg,
                           std::uint8_t value) noexcept
{
    return DeviceOp{delay, socket, reg, value, true};
}

constexpr DeviceOp delayOp(std::uint32_t delay) noexcept
{
    return DeviceOp{delay, 0, 0, 0, false};
}

constexpr DeviceOp controlOp(std::uint32_t delay, std::uint8_t command, std::uint8_t data) noexcept
{
    return DeviceOp{delay, 0, command, data, true, true};
}

// Whether a driver may send the op as a SID write or a delay: a write outside these ranges
// would turn into another command on the wire (on a HardSID, socket 7 register $0E is a
// delay). A control word is the driver's to judge.
constexpr bool isValid(const DeviceOp& op) noexcept
{
    return !op.write || (!op.control && op.socket < maxSockets && op.reg <= lastWriteRegister);
}

// How long the ops take, in device cycles.
constexpr std::uint64_t totalDelay(std::span<const DeviceOp> ops) noexcept
{
    std::uint64_t cycles = 0;
    for (const DeviceOp& op : ops) {
        cycles += op.delay;
    }
    return cycles;
}

} // namespace flipsid::sidout
