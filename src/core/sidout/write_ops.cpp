// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/write_ops.h>

namespace flipsid::sidout {

Conversion writesToOps(ClockAdapter& adapter, const ChipSockets& sockets,
                       std::span<const TuneWrite> writes, std::int64_t endCycle,
                       std::span<DeviceOp> out) noexcept
{
    Conversion done;
    for (const TuneWrite& write : writes) {
        // Room for this write and for the filler after the last one.
        if (out.size() - done.ops < maxOpsPerWrite + 1) {
            return done;
        }
        ++done.writes;
        const std::uint8_t socket = write.chip < maxChips ? sockets[write.chip] : noSocket;
        if (socket >= maxSockets || write.reg > lastWriteRegister) {
            // The timeline needs nothing from a dropped write: the next op's delay is
            // worked out from its own cycle.
            ++done.dropped;
            continue;
        }
        done.ops += adapter.write(
            write.cycle, write.chip, socket, write.reg, write.value,
            std::span<DeviceOp, maxOpsPerWrite>(out.data() + done.ops, maxOpsPerWrite));
    }
    if (out.size() - done.ops < 1) {
        return done;
    }
    if (adapter.fill(endCycle, out[done.ops])) {
        ++done.ops;
    }
    done.filled = true;
    return done;
}

} // namespace flipsid::sidout
