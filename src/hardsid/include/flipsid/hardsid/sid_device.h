// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A HardSidDevice as core/sidout's SidDevice (DESIGN §7.3, "Modules and data flow"): the
// scheduler's side of the driver. A thin adapter, so that HardSidDevice stays the concrete
// class the bring-up tools call step by step.
//
//     HardSidDevice device(transport);
//     HardSidOutput output(device);
//     sidout::Scheduler scheduler(stream, output);
//     if (output.open(sockets) == DeviceResult::Ok) { scheduler.deviceOpened(nowNs); }

#pragma once

#include <flipsid/hardsid/device.h>
#include <flipsid/sidout/sid_device.h>

namespace flipsid::hardsid {

class HardSidOutput final : public sidout::SidDevice {
public:
    // `params` gives the package shape and the reckoning guard for every open(); its
    // sockets are replaced by the ones open() is given.
    explicit HardSidOutput(HardSidDevice& device, const OpenParams& params = {}) noexcept
        : device_(device), params_(params)
    {
    }

    unsigned socketCount() const noexcept override { return hardsid::socketCount(device_.model()); }
    unsigned liveSockets() const noexcept override { return liveSocketCount(device_.model()); }
    // A UPlay's relay switch (relayOps()).
    std::size_t connectOps(std::uint8_t socket,
                           std::span<sidout::DeviceOp, sidout::maxConnectOps> out) const noexcept override;

    DeviceResult open(const sidout::SocketMask& sockets) override;
    // A UPlay or a Uno is switched off first (powerOff()).
    void close() noexcept override;
    bool ready() const noexcept override { return device_.state() == DeviceState::Ready; }

    SubmitResult submit(std::span<const sidout::DeviceOp> ops) override { return device_.submit(ops); }
    DeviceResult flush() override { return device_.flush(); }
    DeviceResult abort() override { return device_.abort(); }
    std::int64_t abortTookUs() const noexcept override
    {
        return device_.lastAbortUs() > 0 ? device_.lastAbortUs() : 0;
    }
    DeviceResult poll() override;

    std::uint64_t position() const noexcept override { return device_.position(); }
    std::uint64_t sentCycles() const noexcept override { return device_.stats().cyclesSent; }
    std::uint64_t statusSerial() const noexcept override { return device_.stats().statusReads; }
    bool queueEmpty() const noexcept override { return device_.queueEmpty(); }
    std::int64_t stalledUs() const noexcept override { return device_.cursorStillUs(); }
    std::string stateText() const override;

    HardSidDevice& device() noexcept { return device_; }

private:
    HardSidDevice& device_;
    OpenParams params_;
};

} // namespace flipsid::hardsid
