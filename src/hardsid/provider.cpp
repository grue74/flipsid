// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hardsid/provider.h>

#include <flipsid/hardsid/device.h>
#include <flipsid/hardsid/sid_device.h>
#include <flipsid/hardsid/transport.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::hardsid {
namespace {

using Steady = std::chrono::steady_clock;

// One hotplug wait is this long at most, so a wake() that the host missed (IOKit's only
// stops a run loop that is running) costs a quarter of a second, not the whole wait.
constexpr std::chrono::milliseconds pollChunk{250};

// The settings' kind names (settings.cpp's usbSidKindNames).
std::optional<Model> modelOfKind(std::string_view kind) noexcept
{
    if (kind == "hardsid4u") {
        return Model::FourU;
    }
    if (kind == "hardsiduplay") {
        return Model::UPlay;
    }
    if (kind == "hardsiduno") {
        return Model::Uno;
    }
    return std::nullopt;
}

sidout::UnitPresence presenceOf(UnusableReason reason) noexcept
{
    return reason == UnusableReason::NoDriver ? sidout::UnitPresence::NoDriver : sidout::UnitPresence::NoBandwidth;
}

const char* modelKey(Model model) noexcept
{
    return model == Model::FourU ? "hardsid4u" : model == Model::UPlay ? "hardsiduplay" : "hardsiduno";
}

class HardSidProvider final : public sidout::DeviceProvider {
public:
    explicit HardSidProvider(UsbHostFactory makeHost) : makeHost_(std::move(makeHost)) {}
    ~HardSidProvider() override { stop(); }

    bool start(std::string& error) override
    {
        std::unique_ptr<UsbHost> host = makeHost_ ? makeHost_(error) : createUsbHost(error);
        if (!host) {
            return false;
        }
        std::lock_guard lock(mutex_);
        host_ = std::move(host);
        return true;
    }

    void stop() noexcept override
    {
        // The device closes its transport, and the transport must not outlive the host.
        output_.reset();
        device_.reset();
        transport_.reset();
        std::unique_ptr<UsbHost> host;
        {
            std::lock_guard lock(mutex_);
            host = std::move(host_);
        }
    }

    sidout::UnitInfo find(std::string_view port, std::string_view model,
                          std::span<const std::string> taken) override
    {
        sidout::UnitInfo unit;
        if (!host_) {
            return unit;
        }
        // From the descriptors the system holds: nothing is opened for this.
        list_.clear();
        if (host_->list(list_) != UsbResult::Ok) {
            return unit;
        }
        const std::optional<Model> wanted = modelOfKind(model);
        const UsbDeviceInfo* found = nullptr;
        const UsbDeviceInfo* other = nullptr;
        for (const UsbDeviceInfo& info : list_) {
            if (!port.empty() && info.location() != port) {
                continue;
            }
            // Without a port of its own, an entry skips the units other entries name.
            if (port.empty() && std::ranges::find(taken, info.location()) != taken.end()) {
                continue;
            }
            const std::optional<Model> is = modelOf(info.productId);
            if (is && (!wanted || *is == *wanted)) {
                found = &info;
                break;
            }
            other = other != nullptr ? other : &info;
        }
        if (found == nullptr && other == nullptr) {
            // Not where it's plugged in: the system can't say that of a unit it can't
            // open. Any unit of the model then stands for the entry.
            for (const UnusableUnit& unusable : host_->unusable()) {
                const std::optional<Model> is = modelOf(unusable.productId);
                if (is && (!wanted || *is == *wanted)) {
                    unit.presence = presenceOf(unusable.reason);
                    break;
                }
            }
            return unit;
        }
        const UsbDeviceInfo& info = found != nullptr ? *found : *other;
        const char* name = productName(info.productId);
        unit.description = std::string(name != nullptr ? name : "HardSID") + ", USB " + info.location();
        unit.location = info.location();
        if (found == nullptr) {
            unit.presence = sidout::UnitPresence::OtherModel;
            return unit;
        }
        const Model is = *modelOf(info.productId);
        if (!output_ || port_ != port || location_ != info.location() || device_->model() != is) {
            output_.reset();
            device_.reset();
            transport_.reset();
            port_ = std::string(port);
            // At the location of the unit found: an entry without a port takes the first
            // unit of its model, wherever it was plugged in since, and not the first of
            // the family, which may be another model (#304).
            location_ = info.location();
            transport_ = host_->transport(location_);
            device_ = std::make_unique<HardSidDevice>(*transport_);
            device_->setModel(is);
            output_ = std::make_unique<HardSidOutput>(*device_);
        }
        unit.presence = sidout::UnitPresence::Present;
        unit.device = output_.get();
        return unit;
    }

    std::vector<sidout::UnitInfo> list() override
    {
        std::vector<sidout::UnitInfo> units;
        if (!host_) {
            return units;
        }
        std::vector<UsbDeviceInfo> found;
        if (host_->list(found) != UsbResult::Ok) {
            return units;
        }
        for (const UsbDeviceInfo& info : found) {
            const std::optional<Model> model = modelOf(info.productId);
            if (!model) {
                continue;
            }
            sidout::UnitInfo unit;
            unit.presence = sidout::UnitPresence::Present;
            unit.location = info.location();
            unit.description = std::string(productName(info.productId)) + ", USB " + unit.location;
            unit.model = modelKey(*model);
            units.push_back(std::move(unit));
        }
        // Without a location: the system can't say where a unit it can't open is. Listed,
        // or the app would untick its entry as unplugged, and say nothing of the cause.
        for (const UnusableUnit& unusable : host_->unusable()) {
            const std::optional<Model> model = modelOf(unusable.productId);
            if (!model) {
                continue;
            }
            sidout::UnitInfo unit;
            unit.presence = presenceOf(unusable.reason);
            unit.description = std::string(productName(unusable.productId))
                               + (unusable.reason == UnusableReason::NoDriver ? ", no driver" : ", no USB bandwidth");
            unit.model = modelKey(*model);
            units.push_back(std::move(unit));
        }
        return units;
    }

    std::string inUseText() override
    {
        const std::string owner =
            transport_ ? exclusiveOwnerText(transport_->exclusiveOwner()) : std::string();
        return owner.empty() ? owner : "in use by " + owner;
    }

    sidout::UnitHolder holder(std::string_view port) override
    {
        sidout::UnitHolder out;
        // The transport is the one find() made for this port.
        if (!transport_ || port_ != port) {
            return out;
        }
        const UsbHolder holder = transport_->holder();
        switch (holder.hold) {
        case UsbHold::Unknown: out.hold = sidout::UnitHold::Unknown; break;
        case UsbHold::Free: out.hold = sidout::UnitHold::Free; break;
        case UsbHold::Held: out.hold = sidout::UnitHold::Held; break;
        case UsbHold::Absent: out.hold = sidout::UnitHold::Absent; break;
        }
        out.owner = exclusiveOwnerText(holder.owner);
        return out;
    }

    std::string failureText() override
    {
        if (!device_) {
            return {};
        }
        switch (device_->state()) {
        case DeviceState::NotConnected:
            return std::string("not connected (USB: ") + usbResultName(device_->lastUsbResult()) + ")";
        case DeviceState::InUse:
            return std::string("another program has the unit (USB: ")
                   + usbResultName(device_->lastUsbResult()) + ")";
        case DeviceState::Failed:
            return std::string(deviceFailureText(device_->failure())) + " (USB: "
                   + usbResultName(device_->lastUsbResult()) + ")";
        case DeviceState::Closed:
        case DeviceState::Claimed:
        case DeviceState::Ready:
            break;
        }
        return {};
    }

    bool openRefused() override
    {
        return device_ && device_->state() == DeviceState::Failed && device_->failure() == DeviceFailure::OpenRefused;
    }

    sidout::ProviderEvents wait(std::int64_t timeoutNs) override
    {
        const Steady::time_point deadline = Steady::now() + std::chrono::nanoseconds(timeoutNs);
        sidout::ProviderEvents events;
        for (;;) {
            {
                std::lock_guard lock(mutex_);
                if (woken_) {
                    woken_ = false;
                    timeoutNs = 0;
                }
            }
            const Steady::time_point before = Steady::now();
            const auto left = timeoutNs <= 0 || before >= deadline
                                  ? Steady::duration::zero()
                                  : std::min<Steady::duration>(deadline - before, pollChunk);
            // Rounded up: a 2 ms tick mustn't turn into a busy loop of 0 ms polls.
            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(left);
            if (host_) {
                const HotplugEvents seen = host_->pollHotplug(static_cast<unsigned>(ms.count()));
                events.arrived = events.arrived || seen.arrived;
                events.left = events.left || seen.left;
            }
            if (events.arrived || events.left || left == Steady::duration::zero()) {
                return events;
            }
            // The host can return at once: without a host, when it couldn't set up its
            // notifications, or after an event of another device. What is left of this
            // chunk is slept here, where wake() still ends it.
            const Steady::time_point until = before + left;
            std::unique_lock lock(mutex_);
            if (changed_.wait_until(lock, until, [this] { return woken_; })) {
                woken_ = false;
                return events;
            }
            lock.unlock();
            if (Steady::now() >= deadline) {
                return events;
            }
        }
    }

    void wake() noexcept override
    {
        std::lock_guard lock(mutex_);
        woken_ = true;
        changed_.notify_all();
        if (host_) {
            host_->wake();
        }
    }

private:
    UsbHostFactory makeHost_; // null: createUsbHost()
    // Guards host_ against wake() from another thread, and woken_.
    std::mutex mutex_;
    std::condition_variable changed_;
    bool woken_ = false;
    std::unique_ptr<UsbHost> host_;

    std::string port_;
    std::string location_;
    std::unique_ptr<UsbTransport> transport_;
    std::unique_ptr<HardSidDevice> device_;
    std::unique_ptr<HardSidOutput> output_;
    std::vector<UsbDeviceInfo> list_;
};

} // namespace

std::unique_ptr<sidout::DeviceProvider> makeHardSidProvider()
{
    return std::make_unique<HardSidProvider>(nullptr);
}

std::unique_ptr<sidout::DeviceProvider> makeHardSidProvider(UsbHostFactory makeHost)
{
    return std::make_unique<HardSidProvider>(std::move(makeHost));
}

} // namespace flipsid::hardsid
