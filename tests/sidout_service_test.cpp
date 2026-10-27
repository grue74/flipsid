// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The SID-out service (DESIGN §7.3, "The service as built"): the thread around the
// scheduler, with a fake provider and the simulated unit of sidout_sim_device.h. Nothing
// here touches USB. Where a tune plays it comes from a real Player on miniaudio's null
// backend, so the stream, the markers and the audible clock are the player's own.

#include "fixtures/player_rig.h"
#include "fixtures/psid_fixture.h"
#include "sidout_sim_device.h"

#include "sid_out_config.h"

#include <flipsid/sidout/sid_out_service.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

using namespace test;
using namespace std::chrono_literals;
using sidout::DeviceResult;
using sidout::SchedulerState;
using sidout::ServiceState;
using sidout::SidOutConfig;
using sidout::SidOutService;
using sidout::SidOutStatus;
using sidout::SocketChip;
using sidout::UnitPresence;
using sidout::testing::ExecutedWrite;
using sidout::testing::SimDevice;

constexpr std::uint8_t regControl1 = 0x04;
constexpr std::uint8_t regVolume = 0x18;

std::int64_t steadyNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// What the test and the service thread share. The simulated unit belongs to the service
// thread once the service runs: the test reaches it through onService(), which the
// service's clock carries out, and through the writes the unit executed.
struct Bench {
    std::mutex mutex;
    std::condition_variable changed;
    // --- the provider's side ---
    bool woken = false;
    UnitPresence presence = UnitPresence::Absent;
    sidout::ProviderEvents events;
    bool startFails = false;
    // A failed open is refused by the system (#419): openRefused() says so until the unit
    // is closed, as the driver's failure is forgotten at a close.
    bool openRefused = false;
    bool refusedOpen = false;  // the last open was refused and nothing closed since
    std::string owner;  // who the provider says has a unit in use
    sidout::UnitHolder holder;  // what the provider's holder() reads
    int holderReads = 0;
    std::int64_t oversleepNs = 0;  // the next wait() comes back this much late, once
    int starts = 0;
    int stops = 0;
    int finds = 0;
    std::string model;  // the last find()'s
    std::vector<std::string> taken;  // the last find()'s
    std::vector<sidout::UnitInfo> listed;  // what list() gives
    std::vector<std::int64_t> waits;  // every wait()'s timeout
    // --- the unit's side ---
    DeviceResult openResult = DeviceResult::Ok;
    int opens = 0;
    int closes = 0;
    sidout::SocketMask lastMask{};
    std::vector<ExecutedWrite> writes;
    std::vector<std::function<void(SimDevice&)>> commands;
    std::uint64_t commandsDone = 0;

    // The service thread's own.
    std::int64_t simNow = 0;
    SimDevice sim{simNow};

    Bench()
    {
        sim.onWrite = [this](const ExecutedWrite& write) {
            std::lock_guard lock(mutex);
            writes.push_back(write);
        };
    }

    // The service's clock: the real one, which the simulated unit runs on too.
    std::int64_t clock()
    {
        simNow = steadyNs();
        std::vector<std::function<void(SimDevice&)>> todo;
        {
            std::lock_guard lock(mutex);
            todo.swap(commands);
        }
        for (const auto& command : todo) {
            command(sim);
        }
        if (!todo.empty()) {
            std::lock_guard lock(mutex);
            commandsDone += todo.size();
            changed.notify_all();
        }
        return simNow;
    }

    void wake()
    {
        std::lock_guard lock(mutex);
        woken = true;
        changed.notify_all();
    }

    // Runs `command` on the service thread and waits for it.
    void onService(std::function<void(SimDevice&)> command)
    {
        std::unique_lock lock(mutex);
        const std::uint64_t target = commandsDone + commands.size() + 1;
        commands.push_back(std::move(command));
        woken = true;
        changed.notify_all();
        REQUIRE(changed.wait_for(lock, 10s, [&] { return commandsDone >= target; }));
    }

    void plug(bool arrived)
    {
        std::lock_guard lock(mutex);
        presence = arrived ? UnitPresence::Present : UnitPresence::Absent;
        (arrived ? events.arrived : events.left) = true;
        woken = true;
        changed.notify_all();
    }

    std::vector<ExecutedWrite> executed()
    {
        std::lock_guard lock(mutex);
        return writes;
    }
    std::size_t writeCount(std::uint8_t socket, std::uint8_t reg)
    {
        std::lock_guard lock(mutex);
        return static_cast<std::size_t>(std::count_if(writes.begin(), writes.end(), [&](const ExecutedWrite& w) {
            return w.socket == socket && w.reg == reg;
        }));
    }
    std::optional<std::uint8_t> lastValue(std::uint8_t socket, std::uint8_t reg)
    {
        std::lock_guard lock(mutex);
        for (std::size_t i = writes.size(); i-- > 0;) {
            if (writes[i].socket == socket && writes[i].reg == reg) {
                return writes[i].value;
            }
        }
        return std::nullopt;
    }
    template <typename Read> auto locked(Read&& read)
    {
        std::lock_guard lock(mutex);
        return read();
    }
};

// The simulated unit behind an open() the test decides, and counted.
class FakeUnit final : public sidout::SidDevice {
public:
    explicit FakeUnit(Bench& bench) : bench_(bench) {}

    unsigned socketCount() const noexcept override { return bench_.sim.socketCount(); }
    DeviceResult open(const sidout::SocketMask& sockets) override
    {
        DeviceResult result;
        {
            std::lock_guard lock(bench_.mutex);
            ++bench_.opens;
            bench_.lastMask = sockets;
            result = bench_.openResult;
            bench_.refusedOpen = result == DeviceResult::Failed && bench_.openRefused;
        }
        return result == DeviceResult::Ok ? bench_.sim.open(sockets) : result;
    }
    void close() noexcept override
    {
        {
            std::lock_guard lock(bench_.mutex);
            bench_.refusedOpen = false;
        }
        if (bench_.sim.ready()) {
            std::lock_guard lock(bench_.mutex);
            ++bench_.closes;
        }
        bench_.sim.close();
    }
    bool ready() const noexcept override { return bench_.sim.ready(); }
    sidout::SubmitResult submit(std::span<const sidout::DeviceOp> ops) override { return bench_.sim.submit(ops); }
    DeviceResult flush() override { return bench_.sim.flush(); }
    DeviceResult abort() override { return bench_.sim.abort(); }
    std::int64_t abortTookUs() const noexcept override { return bench_.sim.abortTookUs(); }
    DeviceResult poll() override { return bench_.sim.poll(); }
    std::uint64_t position() const noexcept override { return bench_.sim.position(); }
    std::uint64_t sentCycles() const noexcept override { return bench_.sim.sentCycles(); }
    std::uint64_t statusSerial() const noexcept override { return bench_.sim.statusSerial(); }
    bool queueEmpty() const noexcept override { return bench_.sim.queueEmpty(); }
    std::int64_t stalledUs() const noexcept override { return bench_.sim.stalledUs(); }

private:
    Bench& bench_;
};

class FakeProvider final : public sidout::DeviceProvider {
public:
    explicit FakeProvider(Bench& bench) : bench_(bench), unit_(bench) {}

    bool start(std::string& error) override
    {
        std::lock_guard lock(bench_.mutex);
        ++bench_.starts;
        if (bench_.startFails) {
            error = "no USB today";
            return false;
        }
        return true;
    }
    void stop() noexcept override
    {
        std::lock_guard lock(bench_.mutex);
        ++bench_.stops;
    }
    sidout::UnitInfo find(std::string_view port, std::string_view model, std::span<const std::string> taken) override
    {
        std::lock_guard lock(bench_.mutex);
        ++bench_.finds;
        bench_.model = std::string(model);
        bench_.taken.assign(taken.begin(), taken.end());
        sidout::UnitInfo unit;
        unit.presence = bench_.presence;
        if (unit.presence == UnitPresence::Present || unit.presence == UnitPresence::OtherModel) {
            unit.description = unit.presence == UnitPresence::Present ? "Simulated 4U, USB " : "Simulated Uno, USB ";
            unit.description += port.empty() ? "0-1" : std::string(port);
            unit.location = port.empty() ? "0-1" : std::string(port);
        }
        unit.device = unit.presence == UnitPresence::Present ? &unit_ : nullptr;
        return unit;
    }
    std::vector<sidout::UnitInfo> list() override
    {
        std::lock_guard lock(bench_.mutex);
        return bench_.listed;
    }
    std::string failureText() override { return "the simulated unit said no"; }
    bool openRefused() override
    {
        std::lock_guard lock(bench_.mutex);
        return bench_.refusedOpen;
    }
    std::string inUseText() override
    {
        std::lock_guard lock(bench_.mutex);
        return bench_.owner.empty() ? std::string() : "in use by " + bench_.owner;
    }
    sidout::UnitHolder holder(std::string_view) override
    {
        std::lock_guard lock(bench_.mutex);
        ++bench_.holderReads;
        return bench_.holder;
    }
    sidout::ProviderEvents wait(std::int64_t timeoutNs) override
    {
        std::unique_lock lock(bench_.mutex);
        bench_.waits.push_back(timeoutNs);
        bench_.changed.wait_for(lock, std::chrono::nanoseconds(timeoutNs), [&] {
            return bench_.woken || bench_.events.arrived || bench_.events.left;
        });
        bench_.woken = false;
        if (const std::int64_t late = std::exchange(bench_.oversleepNs, 0); late != 0) {
            // The host stood still: as a sleep the service wasn't told of.
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::nanoseconds(late));
            lock.lock();
        }
        return std::exchange(bench_.events, {});
    }
    void wake() noexcept override { bench_.wake(); }

private:
    Bench& bench_;
    FakeUnit unit_;
};

SidOutConfig activeConfig()
{
    SidOutConfig config;
    config.active = true;
    config.id = "cafe0001";
    config.name = "Test 4U";
    config.scheduler.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                                SocketChip::NotUsed};
    return config;
}

// The bench first: it outlives the service, whose provider and clock use it.
struct ServiceRig {
    QuietLog quiet;
    Bench bench;
    SidOutService service{std::make_unique<FakeProvider>(bench), {}, [this] { return bench.clock(); }};

    bool waitFor(const std::function<bool(const SidOutStatus&)>& condition,
                 std::chrono::milliseconds timeout = 10s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition(service.status())) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(2ms);
        }
        return true;
    }
    bool waitForOpens(int count, std::chrono::milliseconds timeout = 10s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (bench.locked([&] { return bench.opens; }) < count) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(2ms);
        }
        return true;
    }
    bool waitForWrites(std::uint8_t socket, std::uint8_t reg, std::size_t count,
                       std::chrono::milliseconds timeout = 10s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (bench.writeCount(socket, reg) < count) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::sleep_for(2ms);
        }
        return true;
    }
};

// A service and a player on its stream. The player goes first, as in the app: its render
// thread writes the service's stream to the end.
struct PlayingRig {
    ServiceRig s;
    Rig rig{/*startDevice=*/true};

    // As the app quits: the service's shutdown, the player, then the service's stream.
    ~PlayingRig() { s.service.shutdown(); }
    PlayingRig()
    {
        s.bench.presence = UnitPresence::Present;
        s.service.start();
        rig.player->attachSidStream(&s.service.stream());
        rig.player->setEngineSettings(resid());
    }
    Bench& bench() { return s.bench; }
    SidOutService& service() { return s.service; }
    Player& player() { return *rig.player; }
};

// Every socket of the unit got $18 = 0 as its last volume write, and the gate of each
// voice's control register cleared.
void checkSilent(Bench& bench)
{
    for (std::uint8_t socket = 0; socket < sidout::maxSockets; ++socket) {
        CAPTURE(socket);
        CHECK(bench.lastValue(socket, regVolume) == std::optional<std::uint8_t>(0x00));
        for (const std::uint8_t reg : {std::uint8_t{0x04}, std::uint8_t{0x0B}, std::uint8_t{0x12}}) {
            CHECK(bench.lastValue(socket, reg) == std::optional<std::uint8_t>(0x00));
        }
    }
}

TEST_CASE("sidout: service: with nothing ticked it starts no provider and sleeps")
{
    ServiceRig r;
    r.service.start();
    std::this_thread::sleep_for(300ms);
    CHECK(r.service.status().state == ServiceState::Inactive);
    CHECK(r.service.status().id.empty());
    const auto before = std::chrono::steady_clock::now();
    r.service.shutdown();
    CHECK(std::chrono::steady_clock::now() - before < 500ms);

    CHECK(r.bench.starts == 0);
    CHECK(r.bench.stops == 0);
    CHECK(r.bench.finds == 0);
    CHECK(r.bench.opens == 0);
    // Blocked in the provider's wait, a second at a time: no tick, no polling.
    REQUIRE(!r.bench.waits.empty());
    CHECK(r.bench.waits.size() <= 2);
    for (const std::int64_t wait : r.bench.waits) {
        CHECK(wait == sidout::serviceIdleWaitNs);
    }
    // After shutdown() it does nothing more.
    r.service.setConfig(activeConfig());
    r.service.start();
    std::this_thread::sleep_for(50ms);
    CHECK(r.bench.starts == 0);
}

TEST_CASE("sidout: service: without a unit it waits for one, and opens it when it arrives")
{
    ServiceRig r;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::NotConnected, 5s));
    CHECK(r.service.status().id == "cafe0001");
    std::this_thread::sleep_for(500ms);
    CHECK(r.bench.locked([&] { return r.bench.starts; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.finds; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 0);
    // No busy loop while it waits: a handful of long waits, none of them a tick.
    {
        const std::vector<std::int64_t> waits = r.bench.locked([&] { return r.bench.waits; });
        CHECK(waits.size() <= 4);
        CHECK(std::count_if(waits.begin(), waits.end(), [](std::int64_t ns) { return ns < 100'000'000; }) <= 1);
    }

    r.bench.plug(true);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    SidOutStatus status = r.service.status();
    CHECK(status.unit == "Simulated 4U, USB 0-1");
    CHECK(status.opens == 1);
    CHECK(status.message.empty());
    CHECK(status.scheduler.state == SchedulerState::Idle);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{true, true, false, false});

    // Open with nothing to play: the scheduler's idle tick (50 ms), no faster.
    r.bench.locked([&] { r.bench.waits.clear(); return 0; });
    std::this_thread::sleep_for(500ms);
    {
        const std::vector<std::int64_t> waits = r.bench.locked([&] { return r.bench.waits; });
        CHECK(waits.size() <= 14);
        CHECK(std::count_if(waits.begin(), waits.end(), [](std::int64_t ns) { return ns < 40'000'000; }) <= 2);
    }

    // Unplugged while idle: nothing would call the device, so the event makes the service ask.
    r.bench.onService([](SimDevice& sim) { sim.failNext = DeviceResult::Gone; });
    r.bench.plug(false);
    REQUIRE(r.service.waitForState(ServiceState::NotConnected, 5s));
    r.bench.plug(true);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.service.status().opens == 2);

    r.service.shutdown();
    CHECK(r.service.status().state == ServiceState::Inactive);
    CHECK(r.bench.stops == 1);
    CHECK_FALSE(r.bench.sim.ready());
    checkSilent(r.bench);
}

TEST_CASE("sidout: service: a unit in use names its owner when the driver can")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.bench.openResult = DeviceResult::InUse;
    r.bench.owner = "flipSID (pid 71004)";
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
    CHECK(r.service.status().message == "in use by flipSID (pid 71004)");
}

TEST_CASE("sidout: service: a unit in use or failing is tried again on events and a short backoff")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.bench.openResult = DeviceResult::InUse;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
    CHECK(r.service.status().message == "another program has the unit");
    // Not by time.
    std::this_thread::sleep_for(400ms);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    // A tune that starts tries again (the player's worker counts those on the stream),
    // within the service's idle wait.
    r.service.stream().requestReset();
    REQUIRE(r.waitForOpens(2, 3s));
    CHECK(r.service.status().state == ServiceState::InUse);

    // A failure is tried again after 250 ms and after another second, with its reason shown.
    r.bench.locked([&] { r.bench.openResult = DeviceResult::Failed; return 0; });
    const auto failedAt = std::chrono::steady_clock::now();
    r.bench.plug(true);
    REQUIRE(r.service.waitForState(ServiceState::Failed, 5s));
    CHECK(r.service.status().message == "the simulated unit said no");
    CHECK_FALSE(r.service.status().openRefused);
    REQUIRE(r.waitForOpens(5, 5s));
    const auto took = std::chrono::steady_clock::now() - failedAt;
    CHECK(took >= 1250ms);
    CHECK(took < 3s);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 5);

    // Refused by the system (no udev rule): the status says so, for the setup help (#419).
    r.bench.locked([&] { r.bench.openRefused = true; return 0; });
    r.bench.plug(true);
    REQUIRE(r.waitForOpens(6, 5s));
    const auto refusedAt = std::chrono::steady_clock::now();
    while (!r.service.status().openRefused && std::chrono::steady_clock::now() - refusedAt < 5s) {
        std::this_thread::sleep_for(10ms);
    }
    CHECK(r.service.status().openRefused);
    CHECK(r.service.status().state == ServiceState::Failed);

    // Ticked again (any change of the configuration) it opens at once.
    r.bench.locked([&] { r.bench.openResult = DeviceResult::Ok; r.bench.openRefused = false; return 0; });
    SidOutConfig config = activeConfig();
    config.port = "0-2";
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.service.status().unit == "Simulated 4U, USB 0-2");
    CHECK(r.service.status().message.empty());
    CHECK_FALSE(r.service.status().openRefused);
}

TEST_CASE("sidout: service: what can't play says why without touching the unit")
{
    SUBCASE("no socket has a chip")
    {
        ServiceRig r;
        r.bench.presence = UnitPresence::Present;
        r.service.start();
        SidOutConfig config = activeConfig();
        config.scheduler.sockets = {};
        r.service.setConfig(config);
        REQUIRE(r.service.waitForState(ServiceState::Failed, 5s));
        CHECK(r.service.status().message == "no socket has a chip set");
        CHECK(r.bench.locked([&] { return r.bench.starts; }) == 0);
    }
    SUBCASE("the USB layer doesn't start")
    {
        ServiceRig r;
        r.bench.startFails = true;
        r.service.start();
        r.service.setConfig(activeConfig());
        REQUIRE(r.service.waitForState(ServiceState::Failed, 5s));
        CHECK(r.service.status().message == "the USB layer didn't start: no USB today");
        r.service.shutdown();
        CHECK(r.bench.starts == 1);
        CHECK(r.bench.stops == 0);
        CHECK(r.bench.finds == 0);
    }
    SUBCASE("another model than the entry's")
    {
        ServiceRig r;
        r.bench.presence = UnitPresence::OtherModel;
        r.service.start();
        r.service.setConfig(activeConfig());
        REQUIRE(r.service.waitForState(ServiceState::Failed, 5s));
        CHECK(r.service.status().message == "Simulated Uno, USB 0-1 is another model: add it as a device of its own");
        CHECK(r.bench.locked([&] { return r.bench.opens; }) == 0);
    }
    SUBCASE("plugged in with no driver (Windows without WinUSB)")
    {
        ServiceRig r;
        r.bench.presence = UnitPresence::NoDriver;
        r.service.start();
        r.service.setConfig(activeConfig());
        REQUIRE(r.service.waitForState(ServiceState::Failed, 5s));
        CHECK(r.service.status().message == sidout::noDriverMessage);
        CHECK(r.service.status().openRefused); // the setup help applies
        CHECK_FALSE(r.service.status().noBandwidth);
        CHECK(r.bench.locked([&] { return r.bench.opens; }) == 0);

        // Started by its driver with no bandwidth left: the dropout help.
        r.bench.locked([&] { r.bench.presence = UnitPresence::NoBandwidth; return 0; });
        const auto changedAt = std::chrono::steady_clock::now();
        while (r.service.status().message != sidout::noBandwidthMessage
               && std::chrono::steady_clock::now() - changedAt < 5s) {
            std::this_thread::sleep_for(10ms);
        }
        CHECK(r.service.status().state == ServiceState::Failed);
        CHECK(r.service.status().message == sidout::noBandwidthMessage);
        CHECK(r.service.status().openRefused);
        CHECK(r.service.status().noBandwidth);

        // Found again once the driver is on it, as an absent unit is.
        r.bench.locked([&] { r.bench.presence = UnitPresence::Present; return 0; });
        REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
        CHECK_FALSE(r.service.status().openRefused);
        CHECK_FALSE(r.service.status().noBandwidth);
    }
}

TEST_CASE("sidout: service: unticking lets go of the unit in silence; new sockets reopen it")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));

    // Another clock or pitch mode is the scheduler's to apply: the unit stays open.
    SidOutConfig config = activeConfig();
    config.scheduler.deviceHz = 999'718.0;
    config.scheduler.pitch = sidout::PitchMode::Raw;
    r.service.setConfig(config);
    r.bench.onService([](SimDevice&) {});
    r.bench.onService([](SimDevice&) {});
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    CHECK(r.service.status().state == ServiceState::Ready);

    // A socket that has a chip now wasn't reset by the open.
    config.scheduler.sockets[3] = SocketChip::Mos8580;
    r.service.setConfig(config);
    REQUIRE(r.waitForOpens(2));
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{true, true, false, true});
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 1);
    checkSilent(r.bench);

    r.bench.locked([&] { r.bench.writes.clear(); return 0; });
    config.active = false;
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Inactive, 5s));
    CHECK(r.service.status().id.empty());
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 2);
    checkSilent(r.bench);

    config.active = true;
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.service.status().opens == 3);
}

TEST_CASE("sidout: service: a player's tune plays on the unit, pauses, survives a re-plug and quits silent")
{
    PlayingRig r;
    Bench& bench = r.bench();
    SidOutService& service = r.service();
    service.setConfig(activeConfig());
    REQUIRE(service.waitForState(ServiceState::Ready, 5s));

    // The sweep tune writes $D400 fifty times a second: on socket 1, its only chip's.
    r.player().load(makeSweepPsid());
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, 0x00, 40));
    SidOutStatus status = service.status();
    CHECK(status.scheduler.state == SchedulerState::Playing);
    CHECK(status.scheduler.running);
    CHECK(status.scheduler.epoch != 0);
    CHECK(status.scheduler.format.chips == 1);
    CHECK(status.scheduler.plan.sockets[0] == 0);
    CHECK(status.scheduler.primes >= 1);
    CHECK(status.scheduler.writesSent > 40);
    CHECK(status.lostRecords == 0);
    CHECK(bench.writeCount(1, 0x00) <= 3);  // the other socket only got its reset
    if (realtimeChecks()) {
        CHECK(status.scheduler.underruns == 0);
    }
    // The tune's own values: the low frequency byte counts up by one a frame (its pitch
    // correction only moves the high byte's share).
    {
        const std::vector<ExecutedWrite> writes = bench.executed();
        std::vector<ExecutedWrite> low;
        std::copy_if(writes.begin(), writes.end(), std::back_inserter(low),
                     [](const ExecutedWrite& w) { return w.socket == 0 && w.reg == 0x00; });
        REQUIRE(low.size() >= 40);
        // 19,656 PAL cycles apart on the tune's clock: 19,950 of the unit's.
        const double span = static_cast<double>(low.back().cycle - low[low.size() - 21].cycle) / 20.0;
        CHECK(span == doctest::Approx(19'656.0 * 1'000'000.0 / 985'248.611).epsilon(0.01));
    }
    // After a second of it the unit's clock is measured, from its positions alone.
    REQUIRE(r.s.waitFor([](const SidOutStatus& s) { return s.measuredSeconds >= 1.0; }));
    if (realtimeChecks()) {
        CHECK(service.status().measuredHz == doctest::Approx(1'000'000.0).epsilon(0.05));
    }

    // Pause: the gate shuts, the unit is silenced, and nothing of the tune follows.
    r.player().pause();
    REQUIRE(r.s.waitFor([](const SidOutStatus& s) {
        return s.state == ServiceState::Ready && s.scheduler.state == SchedulerState::Held
               && s.scheduler.queuedCycles == 0;
    }));
    // (The simulated unit runs when it is called, which a held scheduler doesn't do.)
    bench.onService([](SimDevice& sim) { sim.advance(); });
    CHECK(bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x00));
    const std::size_t paused = bench.writeCount(0, 0x00);
    const std::uint64_t pausedPrimes = service.status().scheduler.primes;
    std::this_thread::sleep_for(200ms);
    bench.onService([](SimDevice& sim) { sim.advance(); });
    CHECK(bench.writeCount(0, 0x00) == paused);
    CHECK(service.status().scheduler.aborts >= 1);

    r.player().play();
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, 0x00, paused + 20));
    CHECK(service.status().scheduler.primes > pausedPrimes);

    // Unplugged mid-tune: the next call to the unit says so.
    const std::uint32_t epoch = service.status().scheduler.epoch;
    bench.onService([](SimDevice& sim) { sim.failNext = DeviceResult::Gone; });
    bench.plug(false);
    REQUIRE(service.waitForState(ServiceState::NotConnected, 5s));
    CHECK(service.status().scheduler.state == SchedulerState::NoDevice);
    CHECK(service.status().losses == 1);
    CHECK(r.player().snapshot().state == PlayState::Playing);
    const std::size_t unplugged = bench.writeCount(0, 0x00);

    // Plugged in again: the open sequence, then the render thread's Begin with a snapshot
    // joins the tune where it is, as a new epoch.
    bench.plug(true);
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, 0x00, unplugged + 20));
    status = service.status();
    CHECK(status.opens == 2);
    CHECK(status.scheduler.epoch != epoch);
    CHECK(status.scheduler.epoch != 0);

    // Quit while it plays: inside the budget, and every socket is left silent.
    const auto before = std::chrono::steady_clock::now();
    service.shutdown();
    const auto took = std::chrono::steady_clock::now() - before;
    CHECK(took < sidout::sidOutShutdownBudget);
    CHECK(service.status().state == ServiceState::Inactive);
    CHECK_FALSE(bench.sim.ready());
    bench.simNow = steadyNs() + 1'000'000'000;
    CHECK(bench.sim.inUnit() == 0);
    CHECK(bench.sim.writesDropped > 0);  // the abort dropped what was queued of the tune
    checkSilent(bench);
    const std::vector<ExecutedWrite> writes = bench.executed();
    REQUIRE(!writes.empty());
    CHECK(writes.back().reg == regVolume);
    CHECK(bench.sim.floorViolations == 0);
}

// --- The transport on the unit (#310): what the simulated unit executes for each of the
// player's operations. The tune is the sweep, whose $D400 counts the frames (one write a
// frame, each one more), so where the unit is in the tune can be read off its writes. The
// pitch is left raw, so the unit gets the tune's own values.

constexpr std::uint8_t regFreqLo1 = 0x00;
constexpr std::uint8_t regFreqHi1 = 0x01;
constexpr std::uint8_t sweepControl = 0x21;  // sawtooth with the gate on
constexpr std::uint8_t gateBit = 0x01;
constexpr std::uint8_t testBit = 0x08;

SidOutConfig rawConfig(const sidout::SocketChips& sockets = {SocketChip::Mos6581, SocketChip::Mos6581,
                                                             SocketChip::NotUsed, SocketChip::NotUsed})
{
    SidOutConfig config = activeConfig();
    config.scheduler.sockets = sockets;
    config.scheduler.pitch = sidout::PitchMode::Raw;
    return config;
}

std::vector<ExecutedWrite> writesSince(Bench& bench, std::size_t mark, std::uint8_t socket)
{
    const std::vector<ExecutedWrite> all = bench.executed();
    std::vector<ExecutedWrite> out;
    for (std::size_t i = std::min(mark, all.size()); i < all.size(); ++i) {
        if (all[i].socket == socket) {
            out.push_back(all[i]);
        }
    }
    return out;
}

std::size_t writesSoFar(Bench& bench)
{
    return bench.locked([&] { return bench.writes.size(); });
}

// The index of the last write of `value` to voice 1's control register, or npos.
std::size_t lastControl(const std::vector<ExecutedWrite>& writes, std::uint8_t value)
{
    for (std::size_t i = writes.size(); i-- > 0;) {
        if (writes[i].reg == regControl1 && writes[i].value == value) {
            return i;
        }
    }
    return std::string::npos;
}

// The sweep's values from `from` on.
std::vector<std::uint8_t> sweepValues(const std::vector<ExecutedWrite>& writes, std::size_t from = 0)
{
    std::vector<std::uint8_t> values;
    for (std::size_t i = from; i < writes.size(); ++i) {
        if (writes[i].reg == regFreqLo1) {
            values.push_back(writes[i].value);
        }
    }
    return values;
}

// One more each frame, with `skips` frames missing at most.
void checkCountsUp(const std::vector<std::uint8_t>& values, unsigned skips = 0)
{
    unsigned skipped = 0;
    for (std::size_t i = 1; i < values.size(); ++i) {
        const auto step = static_cast<std::uint8_t>(values[i] - values[i - 1]);
        CAPTURE(i);
        CHECK(step >= 1);
        CHECK(step <= 1 + skips);
        skipped += step > 1 ? step - 1u : 0u;
    }
    CHECK(skipped <= skips);
}

// The sweep playing on socket 1, with enough of it executed to tell.
void startSweep(PlayingRig& r, const SidOutConfig& config, std::uint16_t songs = 3)
{
    r.service().setConfig(config);
    REQUIRE(r.service().waitForState(ServiceState::Ready, 5s));
    r.player().load(makeSweepPsid(songs));
    REQUIRE(r.service().waitForState(ServiceState::Playing, 10s));
    // Past the reset interval too, so the next reset isn't held back by the open's.
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, 25));
}

bool waitForEpochPlaying(PlayingRig& r, std::uint32_t after)
{
    return r.s.waitFor([&](const SidOutStatus& s) {
        return s.scheduler.epoch != after && s.scheduler.epoch != 0
               && s.scheduler.state == SchedulerState::Playing;
    });
}

TEST_CASE("sidout: service: a seek on the unit: silence, then the registers of where it went, and no reset")
{
    PlayingRig r;
    Bench& bench = r.bench();
    startSweep(r, rawConfig());

    std::uint64_t ms = 0;
    SUBCASE("forward")
    {
        ms = 3000;
    }
    SUBCASE("backward")
    {
        REQUIRE(r.s.waitForWrites(0, regFreqLo1, 40));
        ms = 200;
    }
    const SidOutStatus before = r.service().status();
    const std::size_t mark = writesSoFar(bench);
    r.player().seek(ms);
    REQUIRE(waitForEpochPlaying(r, before.scheduler.epoch));
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, bench.writeCount(0, regFreqLo1) + 20));
    const SidOutStatus after = r.service().status();
    // A seek never resets: the chips are silenced and written over.
    CHECK(after.scheduler.resets == before.scheduler.resets);
    CHECK(after.scheduler.resetsSkipped == before.scheduler.resetsSkipped);
    CHECK(after.scheduler.silences > before.scheduler.silences);
    CHECK(after.scheduler.primes > before.scheduler.primes);
    CHECK(after.lostRecords == 0);

    const std::vector<ExecutedWrite> writes = writesSince(bench, mark, 0);
    // The gate went off first, and the last time the voice was switched on is the restore.
    const auto off = std::find_if(writes.begin(), writes.end(), [](const ExecutedWrite& w) {
        return w.reg == regControl1 && (w.value & gateBit) == 0;
    });
    REQUIRE(off != writes.end());
    const std::size_t on = lastControl(writes, sweepControl);
    REQUIRE(on != std::string::npos);
    CHECK(static_cast<std::size_t>(off - writes.begin()) < on);
    // Nothing of the fast-forward reached the unit: the sweep goes on from the target's
    // frame (50 a second), a frame or two on by the time the snapshot was taken.
    const std::vector<std::uint8_t> sweep = sweepValues(writes, on);
    REQUIRE(sweep.size() >= 10);
    const int frame = static_cast<int>(ms / 20);
    CHECK(sweep.front() >= frame);
    CHECK(sweep.front() <= frame + 8);
    checkCountsUp(sweep);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: a subtune change resets the chips once; stop leaves them silent")
{
    PlayingRig r;
    Bench& bench = r.bench();
    startSweep(r, rawConfig());

    SidOutStatus before = r.service().status();
    std::size_t mark = writesSoFar(bench);
    r.player().selectSubtune(2);
    REQUIRE(waitForEpochPlaying(r, before.scheduler.epoch));
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, bench.writeCount(0, regFreqLo1) + 20));
    SidOutStatus after = r.service().status();
    CHECK(after.scheduler.resets + after.scheduler.resetsSkipped
          == before.scheduler.resets + before.scheduler.resetsSkipped + 1);
    if (realtimeChecks()) {
        CHECK(after.scheduler.resets == before.scheduler.resets + 1);
    }
    {
        const std::vector<ExecutedWrite> writes = writesSince(bench, mark, 0);
        const std::size_t on = lastControl(writes, sweepControl);
        REQUIRE(on != std::string::npos);
        if (after.scheduler.resets > before.scheduler.resets) {
            // The reset's test bit, before the tune's registers.
            const auto test = std::find_if(writes.begin(), writes.end(), [](const ExecutedWrite& w) {
                return w.reg == regControl1 && (w.value & testBit) != 0;
            });
            REQUIRE(test != writes.end());
            CHECK(static_cast<std::size_t>(test - writes.begin()) < on);
        }
        // Subtune 2 from its start: its own high byte, and the sweep from the first frames.
        CHECK(bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(16));
        const std::vector<std::uint8_t> sweep = sweepValues(writes, on);
        REQUIRE(sweep.size() >= 10);
        CHECK(sweep.front() <= 8);
        checkCountsUp(sweep);
    }

    // The next one by the step command: the same.
    before = after;
    r.player().nextSubtune();
    REQUIRE(waitForEpochPlaying(r, before.scheduler.epoch));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(24);
    }));

    // Stop: silence at the hold, the reset behind it (once the reset interval allows),
    // and the new session waits for play().
    before = r.service().status();
    mark = writesSoFar(bench);
    r.player().stop();
    REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
        return s.state == ServiceState::Ready && s.scheduler.state == SchedulerState::Held
               && s.scheduler.epoch != before.scheduler.epoch
               && s.scheduler.resets + s.scheduler.resetsSkipped
                      > before.scheduler.resets + before.scheduler.resetsSkipped
               && s.scheduler.unsentOps == 0 && s.scheduler.queuedCycles == 0;
    }));
    bench.onService([](SimDevice& sim) { sim.advance(); });
    for (const std::uint8_t reg : {std::uint8_t{0x04}, std::uint8_t{0x0B}, std::uint8_t{0x12}}) {
        CHECK(bench.lastValue(0, reg) == std::optional<std::uint8_t>(0x00));
    }
    const std::size_t stopped = writesSoFar(bench);
    std::this_thread::sleep_for(150ms);
    bench.onService([](SimDevice& sim) { sim.advance(); });
    CHECK(writesSoFar(bench) == stopped);
    CHECK(r.player().snapshot().state != PlayState::Playing);

    // And from the start again.
    mark = stopped;
    r.player().play();
    REQUIRE(r.service().waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, bench.writeCount(0, regFreqLo1) + 10));
    const std::vector<ExecutedWrite> writes = writesSince(bench, mark, 0);
    const std::size_t on = lastControl(writes, sweepControl);
    REQUIRE(on != std::string::npos);
    const std::vector<std::uint8_t> sweep = sweepValues(writes, on);
    REQUIRE(!sweep.empty());
    CHECK(sweep.front() <= 8);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: a song end on the unit is the tune up to its end, then silence")
{
    PlayingRig r;
    Bench& bench = r.bench();
    SongEndOptions options;
    options.defaultLengthMs = 1000;
    options.silenceSeconds = 0;
    options.advanceSubtunes = false;
    r.player().setSongEnd(options);
    r.service().setConfig(rawConfig());
    REQUIRE(r.service().waitForState(ServiceState::Ready, 5s));
    r.player().load(makeSweepPsid(1));
    REQUIRE(r.service().waitForState(ServiceState::Playing, 10s));
    const std::uint32_t epoch = r.service().status().scheduler.epoch;

    REQUIRE(waitForSnapshot(r.player(), [](const PlayerSnapshot& s) { return s.endStops == 1; }));
    REQUIRE(r.s.waitFor([](const SidOutStatus& s) {
        return s.state == ServiceState::Ready && s.scheduler.queuedCycles == 0
               && (s.scheduler.state == SchedulerState::Held
                   || s.scheduler.state == SchedulerState::Ended);
    }));
    bench.onService([](SimDevice& sim) { sim.advance(); });
    const std::vector<ExecutedWrite> writes = writesSince(bench, 0, 0);
    // Fifty frames in the second it lasted. Nothing after the end reached the unit; the
    // hold that follows the end may cut the last P (30 ms) of it.
    const std::size_t on = lastControl(writes, sweepControl);
    REQUIRE(on != std::string::npos);
    const std::vector<std::uint8_t> sweep = sweepValues(writes, on);
    REQUIRE(!sweep.empty());
    // (The silence writes a 0 to the register after the sweep's last.)
    std::uint8_t last = 0;
    for (const std::uint8_t value : sweep) {
        last = std::max(last, value);
    }
    CHECK(last <= 51);
    if (realtimeChecks()) {
        CHECK(last >= 45);
    }
    for (const std::uint8_t reg : {std::uint8_t{0x04}, std::uint8_t{0x0B}, std::uint8_t{0x12}}) {
        CHECK(bench.lastValue(0, reg) == std::optional<std::uint8_t>(0x00));
    }
    CHECK(bench.lastValue(0, regFreqLo1) == std::optional<std::uint8_t>(0x00));
    // The volume register is left alone.
    CHECK(bench.lastValue(0, regVolume) == std::optional<std::uint8_t>(0x0F));
    CHECK(r.service().status().scheduler.underruns == 0);

    // Play again: a new epoch from the start.
    const std::size_t mark = writesSoFar(bench);
    r.player().play();
    REQUIRE(waitForEpochPlaying(r, epoch));
    REQUIRE(r.s.waitForWrites(0, regControl1, bench.writeCount(0, regControl1) + 1));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return lastControl(writesSince(bench, mark, 0), sweepControl) != std::string::npos;
    }));
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: an engine switch plays on without a silence; another model moves to its socket")
{
    PlayingRig r;
    Bench& bench = r.bench();
    EngineSettings after = resid();
    bool moves = false;
    SUBCASE("another engine, the same chip")
    {
        after.sound = defaultSound(Engine::ReSidFp);
        startSweep(r, rawConfig());
    }
    SUBCASE("the filter switched off")
    {
        after.sound.filter = false;
        startSweep(r, rawConfig());
    }
    SUBCASE("the other chip model: the tune moves to that socket, without a reset")
    {
        after.chip = ChipModel::Mos8580;
        moves = true;
        startSweep(r, rawConfig({SocketChip::Mos6581, SocketChip::Mos8580, SocketChip::NotUsed,
                                 SocketChip::NotUsed}));
    }
    const SidOutStatus before = r.service().status();
    REQUIRE(before.scheduler.plan.sockets[0] == 0);
    const std::size_t mark = writesSoFar(bench);
    const std::uint8_t target = moves ? 1 : 0;

    r.player().setEngineSettings(after);
    REQUIRE(waitForSnapshot(r.player(),
                            [&](const PlayerSnapshot& s) { return s.engine == after && !s.busy; }));
    REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
        return s.scheduler.plan.sockets[0] == target && s.scheduler.state == SchedulerState::Playing;
    }));
    REQUIRE(r.s.waitForWrites(target, regFreqLo1, bench.writeCount(target, regFreqLo1) + 30));
    const SidOutStatus status = r.service().status();
    CHECK(status.scheduler.epoch == before.scheduler.epoch);
    CHECK(status.scheduler.resets == before.scheduler.resets);
    CHECK(status.scheduler.resetsSkipped == before.scheduler.resetsSkipped);
    CHECK(status.lostRecords == 0);

    if (!moves) {
        // The same chips: nothing is aborted, silenced or primed again, and the notes
        // that sound aren't touched. The Sync's snapshot stands for a frame at most.
        CHECK(status.scheduler.aborts == before.scheduler.aborts);
        CHECK(status.scheduler.silences == before.scheduler.silences);
        CHECK(status.scheduler.primes == before.scheduler.primes);
        const std::vector<ExecutedWrite> writes = writesSince(bench, mark, 0);
        CHECK(std::none_of(writes.begin(), writes.end(),
                           [](const ExecutedWrite& w) { return w.reg == regControl1; }));
        const std::vector<std::uint8_t> sweep = sweepValues(writes);
        REQUIRE(sweep.size() >= 30);
        checkCountsUp(sweep, 1);
    } else {
        CHECK(status.scheduler.format.models[0] == sidout::SidModel::Mos8580);
        CHECK_FALSE(status.scheduler.plan.anyMismatch());
        // The 6581's socket was silenced...
        const std::vector<ExecutedWrite> left = writesSince(bench, mark, 0);
        const auto off = std::find_if(left.begin(), left.end(), [](const ExecutedWrite& w) {
            return w.reg == regControl1 && (w.value & gateBit) == 0;
        });
        REQUIRE(off != left.end());
        const std::vector<std::uint8_t> old =
            sweepValues(std::vector<ExecutedWrite>(left.begin(), off));
        CHECK(bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x00));
        // ...and the 8580's got every register of the tune, then the sweep from where it was.
        const std::vector<ExecutedWrite> moved = writesSince(bench, mark, 1);
        const std::size_t on = lastControl(moved, sweepControl);
        REQUIRE(on != std::string::npos);
        CHECK(bench.lastValue(1, regVolume) == std::optional<std::uint8_t>(0x0F));
        CHECK(bench.lastValue(1, regFreqHi1) == std::optional<std::uint8_t>(8));
        const std::vector<std::uint8_t> sweep = sweepValues(moved, on);
        REQUIRE(sweep.size() >= 20);
        checkCountsUp(sweep, 1);
        if (!old.empty()) {
            // On from where the other socket stopped, less what the abort took back (D).
            const auto gap = static_cast<std::uint8_t>(sweep.front() - old.back());
            CHECK(gap <= 12);
        }
    }
    CHECK(bench.sim.floorViolations == 0);
}

// A steady tone on each chip of a 2SID tune, an octave apart, with volumes that differ.
constexpr PokeWrite twoSidInit[] = {
    {0xD418, 0x0F}, {0xD400, 0x45}, {0xD401, 0x1D}, {0xD405, 0x00}, {0xD406, 0xF0},
    {0xD404, 0x21}, {0xD438, 0x0C}, {0xD420, 0x8A}, {0xD421, 0x3A}, {0xD425, 0x00},
    {0xD426, 0xE0}, {0xD424, 0x11},
};
// PSID flags: PAL, and both SIDs an 8580.
constexpr std::uint16_t palTwoMos8580 = 0x00A4;

TEST_CASE("sidout: service: a 2SID tune plays on two sockets, and pauses and resumes on both")
{
    PlayingRig r;
    Bench& bench = r.bench();
    PsidOptions options;
    options.init = twoSidInit;
    options.secondSid = 0x42;  // $D420
    options.name = "Two SIDs";
    sidout::SocketChips sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                                   SocketChip::NotUsed};
    bool wrongModel = false;
    SUBCASE("two 6581s on the cabled pair") {}
    SUBCASE("two 8580s wanted and none installed: both on 6581s, and the plan says so")
    {
        options.flags = palTwoMos8580;
        wrongModel = true;
    }
    r.service().setConfig(rawConfig(sockets));
    REQUIRE(r.service().waitForState(ServiceState::Ready, 5s));
    r.player().load(makePsid(options));
    REQUIRE(r.service().waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return bench.lastValue(1, regControl1) == std::optional<std::uint8_t>(0x11);
    }));

    SidOutStatus status = r.service().status();
    CHECK(status.scheduler.format.chips == 2);
    const sidout::SidModel model = wrongModel ? sidout::SidModel::Mos8580 : sidout::SidModel::Mos6581;
    CHECK(status.scheduler.format.models[0] == model);
    CHECK(status.scheduler.format.models[1] == model);
    CHECK(status.scheduler.plan.sockets == sidout::ChipSockets{0, 1, sidout::noSocket});
    CHECK(status.scheduler.plan.placed == 2);
    CHECK(status.scheduler.plan.dropped == 0);
    CHECK(status.scheduler.plan.mismatch[0] == wrongModel);
    CHECK(status.scheduler.plan.mismatch[1] == wrongModel);
    // Each chip's registers on its own socket.
    CHECK(bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x21));
    CHECK(bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(0x1D));
    CHECK(bench.lastValue(0, regVolume) == std::optional<std::uint8_t>(0x0F));
    CHECK(bench.lastValue(1, regFreqHi1) == std::optional<std::uint8_t>(0x3A));
    CHECK(bench.lastValue(1, regFreqLo1) == std::optional<std::uint8_t>(0x8A));
    CHECK(bench.lastValue(1, regVolume) == std::optional<std::uint8_t>(0x0C));
    // The sockets the tune doesn't use were reset at the open and got nothing since.
    for (const std::uint8_t socket : {std::uint8_t{2}, std::uint8_t{3}}) {
        CAPTURE(socket);
        const std::vector<ExecutedWrite> other = writesSince(bench, 0, socket);
        CHECK(std::none_of(other.begin(), other.end(), [](const ExecutedWrite& w) {
            return w.reg == regControl1 && (w.value & gateBit) != 0;
        }));
    }

    // Pause silences both sockets; resume restores both.
    std::size_t mark = writesSoFar(bench);
    r.player().pause();
    REQUIRE(r.s.waitFor([](const SidOutStatus& s) {
        return s.scheduler.state == SchedulerState::Held && s.scheduler.queuedCycles == 0;
    }));
    bench.onService([](SimDevice& sim) { sim.advance(); });
    CHECK(bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x00));
    CHECK(bench.lastValue(1, regControl1) == std::optional<std::uint8_t>(0x00));
    CHECK(bench.lastValue(0, regVolume) == std::optional<std::uint8_t>(0x0F));
    CHECK(bench.lastValue(1, regVolume) == std::optional<std::uint8_t>(0x0C));

    mark = writesSoFar(bench);
    r.player().play();
    REQUIRE(r.service().waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x21)
               && bench.lastValue(1, regControl1) == std::optional<std::uint8_t>(0x11);
    }));
    // Control last on each socket: the voice gets its gate when the rest is in place.
    for (const std::uint8_t socket : {std::uint8_t{0}, std::uint8_t{1}}) {
        CAPTURE(socket);
        const std::vector<ExecutedWrite> restored = writesSince(bench, mark, socket);
        REQUIRE(!restored.empty());
        const auto high = std::find_if(restored.begin(), restored.end(),
                                       [](const ExecutedWrite& w) { return w.reg == regFreqHi1; });
        const auto gate = std::find_if(restored.begin(), restored.end(), [](const ExecutedWrite& w) {
            return w.reg == regControl1 && (w.value & gateBit) != 0;
        });
        REQUIRE(high != restored.end());
        REQUIRE(gate != restored.end());
        CHECK(high < gate);
    }
    CHECK(r.service().status().scheduler.epoch == status.scheduler.epoch);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: a wedged unit fails with the power switch's message and is reopened")
{
    PlayingRig r;
    Bench& bench = r.bench();
    SidOutService& service = r.service();
    service.setConfig(activeConfig());
    r.player().load(makeSweepPsid());
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));

    // The unit holds packages and its cursor stands still.
    bench.onService([](SimDevice& sim) { sim.stalled = 600'000; });
    REQUIRE(service.waitForState(ServiceState::Failed, 5s));
    CHECK(service.status().message == "not responding: switch the HardSID off and on");
    CHECK(service.status().losses == 1);
    CHECK(bench.locked([&] { return bench.closes; }) == 1);

    // Switched off and on: the first reopen, 250 ms later, finds it well.
    bench.onService([](SimDevice& sim) { sim.stalled = 0; });
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    CHECK(service.status().opens == 2);
    CHECK(service.status().message.empty());
}

sidout::SidOutTest statusTest()
{
    sidout::SidOutTest test;
    test.kind = sidout::SidOutTestKind::Status;
    test.id = "cafe0002";
    test.name = "Unticked 4U";
    return test;
}

sidout::SidOutTest toneTest(std::uint8_t socket)
{
    sidout::SidOutTest test = statusTest();
    test.kind = sidout::SidOutTestKind::Tone;
    test.socket = socket;
    return test;
}

// The test with this serial, once it has ended.
sidout::SidOutTestResult waitForTest(ServiceRig& r, std::uint64_t serial,
                                     std::chrono::milliseconds timeout = 10s)
{
    REQUIRE(r.waitFor(
        [&](const SidOutStatus& status) {
            return status.test.serial == serial && status.test.state != sidout::SidOutTestState::Running;
        },
        timeout));
    return r.service.status().test;
}

TEST_CASE("sidout: service: a row's Test opens an unticked entry's unit, reads its status and writes nothing")
{
    ServiceRig r;
    r.service.start();

    // No unit: the test starts the USB layer, looks, and says so.
    r.service.requestTest(statusTest());
    sidout::SidOutTestResult result = waitForTest(r, 1);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.kind == sidout::SidOutTestKind::Status);
    CHECK(result.id == "cafe0002");
    CHECK(result.message == "not connected");
    CHECK(result.unit.empty());
    CHECK(r.bench.locked([&] { return r.bench.starts; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 0);

    // A unit: opened with no socket, so nothing is reset, and closed again.
    r.bench.locked([&] { r.bench.presence = UnitPresence::Present; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 2);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    CHECK(result.message.empty());
    CHECK(result.unit == "Simulated 4U, USB 0-1");
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{});
    // The entry isn't ticked: the service stays as it was.
    CHECK(r.service.status().state == ServiceState::Inactive);
    CHECK(r.service.status().opens == 0);

    // Another program has it, a model that isn't played, a failing open.
    r.bench.locked([&] { r.bench.openResult = DeviceResult::InUse; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 3);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "another program has the unit");
    // The owner, when the driver can name it.
    r.bench.locked([&] { r.bench.owner = "flipSID (pid 71004)"; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 4);
    CHECK(result.message == "in use by flipSID (pid 71004)");
    r.bench.locked([&] { r.bench.owner.clear(); return 0; });
    r.bench.locked([&] { r.bench.openResult = DeviceResult::Failed; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 5);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "the simulated unit said no");
    r.bench.locked([&] {
        r.bench.openResult = DeviceResult::Ok;
        r.bench.presence = UnitPresence::OtherModel;
        return 0;
    });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 6);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "Simulated Uno, USB 0-1 is another model: add it as a device of its own");
    CHECK_FALSE(result.openRefused);
    r.bench.locked([&] { r.bench.presence = UnitPresence::NoDriver; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 7);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == sidout::noDriverMessage);
    CHECK(result.openRefused);
    CHECK_FALSE(result.noBandwidth);
    r.bench.locked([&] { r.bench.presence = UnitPresence::NoBandwidth; return 0; });
    r.service.requestTest(statusTest());
    result = waitForTest(r, 8);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == sidout::noBandwidthMessage);
    CHECK(result.openRefused);
    CHECK(result.noBandwidth);

    r.service.shutdown();
    CHECK(r.bench.executed().empty());  // no write ever reached the unit
    CHECK(r.bench.sim.packagesSent == 0);
    CHECK_FALSE(r.bench.sim.ready());
}

TEST_CASE("sidout: service: a row's Test of the open unit is one status read, and a retry for a failed one")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    const int opens = r.bench.locked([&] { return r.bench.opens; });

    sidout::SidOutTest test = statusTest();
    test.id = "cafe0001";
    r.service.requestTest(test);
    sidout::SidOutTestResult result = waitForTest(r, 1);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    CHECK(result.unit == "Simulated 4U, USB 0-1");
    // Not opened again, and still the ticked entry's.
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == opens);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 0);
    CHECK(r.service.status().state == ServiceState::Ready);

    // An entry on another port can't be looked for while this unit is open.
    test.port = "0-9";
    r.service.requestTest(test);
    result = waitForTest(r, 2);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "another HardSID entry has its unit open: untick that one first");

    // The read that finds the unit gone says so, and the service looks for it again.
    test.port.clear();
    r.bench.onService([](SimDevice& sim) { sim.failNext = DeviceResult::Gone; });
    r.bench.locked([&] { r.bench.presence = UnitPresence::Absent; return 0; });
    r.service.requestTest(test);
    result = waitForTest(r, 3);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "not connected");
    REQUIRE(r.service.waitForState(ServiceState::NotConnected, 5s));

    // In use is never tried again by time; a Test that passes is the cue.
    r.bench.locked([&] {
        r.bench.presence = UnitPresence::Present;
        r.bench.openResult = DeviceResult::InUse;
        return 0;
    });
    REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
    r.bench.locked([&] { r.bench.openResult = DeviceResult::Ok; return 0; });
    r.service.requestTest(test);
    result = waitForTest(r, 4);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{true, true, false, false});
}

TEST_CASE("sidout: service: a socket's Test plays a second of one note there and ends in silence")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();

    const auto before = std::chrono::steady_clock::now();
    r.service.requestTest(toneTest(2));
    // While it runs the status says so.
    REQUIRE(r.waitFor([](const SidOutStatus& status) {
        return status.test.state == sidout::SidOutTestState::Running;
    }));
    CHECK(r.service.status().test.socket == 2);
    const sidout::SidOutTestResult result = waitForTest(r, 1);
    const auto took = std::chrono::steady_clock::now() - before;
    CHECK(result.state == sidout::SidOutTestState::Passed);
    CHECK(result.kind == sidout::SidOutTestKind::Tone);
    CHECK(result.unit == "Simulated 4U, USB 0-1");
    if (realtimeChecks()) {
        CHECK(took >= 1s);
        CHECK(took < 2s);
    }
    // Opened with that socket alone (which resets it), and closed.
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{false, false, true, false});
    CHECK(r.service.status().state == ServiceState::Inactive);
    r.service.shutdown();

    const std::vector<ExecutedWrite> writes = r.bench.executed();
    REQUIRE(writes.size() == 8 + sidout::silenceWritesPerSocket + 1);
    for (const ExecutedWrite& write : writes) {
        CHECK(write.socket == 2);  // no other socket is touched
    }
    // The note: full volume, A4 at 1 MHz, a sawtooth with the gate on.
    CHECK(writes[0].reg == regVolume);
    CHECK(writes[0].value == 0x0F);
    CHECK(writes[1].reg == 0x00);
    CHECK(writes[2].reg == 0x01);
    CHECK((writes[1].value | (writes[2].value << 8)) == 7382);
    CHECK(writes[7].reg == regControl1);
    CHECK(writes[7].value == 0x21);
    // A second of the unit's time later the gate goes off: two rate writes and the control
    // register, 8 cycles apart.
    CHECK(writes[10].reg == regControl1);
    CHECK(writes[10].value == 0x20);
    CHECK(writes[10].cycle - writes[7].cycle == sidout::testToneCycles + 3 * sidout::sequenceWriteGap);
    // And the silence's end: the waveform off, the volume register 0.
    CHECK(r.bench.lastValue(2, regControl1) == std::optional<std::uint8_t>(0x00));
    CHECK(r.bench.lastValue(2, 0x00) == std::optional<std::uint8_t>(0x00));
    CHECK(r.bench.lastValue(2, 0x01) == std::optional<std::uint8_t>(0x00));
    CHECK(writes.back().reg == regVolume);
    CHECK(writes.back().value == 0x00);
    // Through the normal op path: the write floor holds, and no package is longer than
    // the scheduler's own.
    CHECK(r.bench.sim.floorViolations == 0);
    CHECK(r.bench.sim.longestPackage <= sidout::silenceSettleCycles + 19 * sidout::sequenceWriteGap);
    CHECK(r.bench.sim.mostInUnit <= SimDevice::pendingCap);
    CHECK(r.bench.sim.writesDropped == 0);
    CHECK_FALSE(r.bench.sim.ready());
    CHECK_FALSE(r.bench.sim.hasUnsent());
}

TEST_CASE("sidout: service: a socket's Test borrows the ticked entry's idle unit and gives it back")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.service.status().opens == 1);

    sidout::SidOutTest test = toneTest(1);
    test.id = "cafe0001";
    r.service.requestTest(test);
    const sidout::SidOutTestResult result = waitForTest(r, 1);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    // Let go of in silence, opened for the test's socket, then opened again with the
    // entry's own sockets: the whole open sequence, which resets them.
    REQUIRE(r.waitFor([](const SidOutStatus& status) { return status.opens == 2; }));
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 3);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 2);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{true, true, false, false});
    CHECK(r.bench.writeCount(1, regControl1) >= 2);
    CHECK(r.bench.lastValue(1, regControl1) == std::optional<std::uint8_t>(0x00));

    // A socket the unit hasn't got.
    r.service.requestTest(toneTest(4));
    CHECK(waitForTest(r, 2).message == "no such socket");
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 3);

    r.service.shutdown();
    CHECK(r.bench.sim.floorViolations == 0);
    checkSilent(r.bench);
}

TEST_CASE("sidout: service: a quit cuts a socket's Test short, in silence")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    r.service.requestTest(toneTest(0));
    // The gate is on: the note sounds.
    REQUIRE(r.waitForWrites(0, regControl1, 1));
    const auto before = std::chrono::steady_clock::now();
    r.service.shutdown();
    const auto took = std::chrono::steady_clock::now() - before;
    if (realtimeChecks()) {
        CHECK(took < 600ms);  // not the rest of the second
    }
    CHECK(r.service.status().test.state == sidout::SidOutTestState::Passed);
    const std::vector<ExecutedWrite> writes = r.bench.executed();
    REQUIRE(!writes.empty());
    CHECK(writes.back().reg == regVolume);
    CHECK(writes.back().value == 0x00);
    CHECK(r.bench.lastValue(0, regControl1) == std::optional<std::uint8_t>(0x00));
    CHECK(r.bench.sim.floorViolations == 0);
    CHECK_FALSE(r.bench.sim.ready());
}

TEST_CASE("sidout: service: no socket Test while a tune plays")
{
    PlayingRig r;
    SidOutService& service = r.service();
    service.setConfig(activeConfig());
    REQUIRE(service.waitForState(ServiceState::Ready, 5s));
    r.player().load(makeSweepPsid());
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, 0x00, 10));
    const int opens = r.bench().locked([&] { return r.bench().opens; });

    sidout::SidOutTest test = toneTest(0);
    test.id = "cafe0001";
    service.requestTest(test);
    const sidout::SidOutTestResult result = waitForTest(r.s, 1);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "a tune is playing: stop it first");
    // The tune was left alone.
    CHECK(service.status().state == ServiceState::Playing);
    CHECK(r.bench().locked([&] { return r.bench().opens; }) == opens);
    CHECK(r.bench().locked([&] { return r.bench().closes; }) == 0);

    // The row's Test still works: a status read beside the tune.
    test.kind = sidout::SidOutTestKind::Status;
    service.requestTest(test);
    CHECK(waitForTest(r.s, 2).state == sidout::SidOutTestState::Passed);
    CHECK(service.status().state == ServiceState::Playing);
    CHECK(r.bench().locked([&] { return r.bench().closes; }) == 0);
}

// --- Pitch and calibration (#311) ---------------------------------------------------------

sidout::SidOutTest calibrateTest(double seconds)
{
    sidout::SidOutTest test = statusTest();
    test.kind = sidout::SidOutTestKind::Calibrate;
    test.seconds = seconds;
    return test;
}

TEST_CASE("sidout: service: a new pitch mode applies mid-tune, without a reopen")
{
    PlayingRig r;
    Bench& bench = r.bench();
    // A unit clocked at twice a PAL C64, so that the correction is plain to see: it halves
    // every frequency, and the sweep's high byte $08 becomes $04.
    constexpr double twicePal = 2.0 * 17'734'475.0 / 18.0;
    bench.onService([](SimDevice& sim) { sim.rateHz = twicePal; });
    SidOutConfig config = rawConfig();
    config.scheduler.deviceHz = twicePal;
    // Raw: the tune's own values.
    startSweep(r, config);
    CHECK(bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(0x08));
    std::uint32_t epoch = r.service().status().scheduler.epoch;

    // Corrected: the tune starts over where it is heard, as a new epoch.
    config.scheduler.pitch = sidout::PitchMode::Corrected;
    r.service().setConfig(config);
    REQUIRE(waitForEpochPlaying(r, epoch));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(0x04);
    }));
    CHECK(bench.locked([&] { return bench.opens; }) == 1);
    CHECK(bench.locked([&] { return bench.closes; }) == 0);
    CHECK(r.service().status().opens == 1);
    CHECK(r.player().snapshot().state == PlayState::Playing);

    // Another clock offset alone does the same.
    epoch = r.service().status().scheduler.epoch;
    config.scheduler.deviceHz = twicePal * (1.0 - 46e-6);
    r.service().setConfig(config);
    REQUIRE(waitForEpochPlaying(r, epoch));
    CHECK(bench.locked([&] { return bench.opens; }) == 1);

    // And back to raw.
    epoch = r.service().status().scheduler.epoch;
    config.scheduler.pitch = sidout::PitchMode::Raw;
    r.service().setConfig(config);
    REQUIRE(waitForEpochPlaying(r, epoch));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return bench.lastValue(0, regFreqHi1) == std::optional<std::uint8_t>(0x08);
    }));
    CHECK(bench.locked([&] { return bench.opens; }) == 1);
    CHECK(bench.locked([&] { return bench.closes; }) == 0);
    r.service().shutdown();
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: Play on moves a playing tune to another socket at once (#333)")
{
    PlayingRig r;
    Bench& bench = r.bench();
    // The user's unit in small: two 6581s and an 8580. The sweep is a 6581 tune.
    SidOutConfig config = rawConfig({SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::Mos8580,
                                     SocketChip::NotUsed});
    startSweep(r, config);
    SidOutStatus before = r.service().status();
    REQUIRE(before.scheduler.plan.sockets[0] == 0);
    CHECK_FALSE(before.scheduler.plan.playOn);

    // What a move from one socket to another has to look like on the unit.
    const auto move = [&](std::uint8_t playOn, std::uint8_t from, std::uint8_t to) {
        CAPTURE(static_cast<int>(playOn));
        before = r.service().status();
        const std::size_t mark = writesSoFar(bench);
        const std::size_t toWrites = bench.writeCount(to, regFreqLo1);
        const auto asked = std::chrono::steady_clock::now();
        config.scheduler.playOn = playOn;
        r.service().setConfig(config);
        REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
            return s.scheduler.plan.sockets[0] == to && s.scheduler.state == SchedulerState::Playing;
        }));
        const auto playing = std::chrono::steady_clock::now();
        REQUIRE(r.s.waitForWrites(to, regFreqLo1, toWrites + 30));
        const SidOutStatus status = r.service().status();
        // One clean start: a new epoch of the same tune, primed once, with no reset, no
        // reopen and nothing late or lost.
        CHECK(status.scheduler.epoch != before.scheduler.epoch);
        CHECK(status.scheduler.primes == before.scheduler.primes + 1);
        CHECK(status.scheduler.silences == before.scheduler.silences + 1);
        CHECK(status.scheduler.resets == before.scheduler.resets);
        CHECK(status.scheduler.lateWrites == before.scheduler.lateWrites);
        CHECK(status.scheduler.underruns == before.scheduler.underruns);
        CHECK(status.lostRecords == 0);
        CHECK(status.opens == 1);
        CHECK(bench.locked([&] { return bench.closes; }) == 0);
        CHECK(r.player().snapshot().state == PlayState::Playing);
        CHECK_FALSE(status.scheduler.plan.anyMismatch());

        // The socket it left: its gate off, then $18 = 0 as the last thing it got.
        const std::vector<ExecutedWrite> left = writesSince(bench, mark, from);
        const auto off = std::find_if(left.begin(), left.end(), [](const ExecutedWrite& w) {
            return w.reg == regControl1 && (w.value & gateBit) == 0;
        });
        REQUIRE(off != left.end());
        CHECK(bench.lastValue(from, regControl1) == std::optional<std::uint8_t>(0x00));
        CHECK(bench.lastValue(from, regVolume) == std::optional<std::uint8_t>(0x00));
        REQUIRE_FALSE(left.empty());
        CHECK(left.back().reg == regVolume);
        const std::vector<std::uint8_t> old =
            sweepValues(std::vector<ExecutedWrite>(left.begin(), off));

        // The new one: the tune's registers, then the sweep from where it was.
        const std::vector<ExecutedWrite> moved = writesSince(bench, mark, to);
        const std::size_t on = lastControl(moved, sweepControl);
        REQUIRE(on != std::string::npos);
        CHECK(bench.lastValue(to, regVolume) == std::optional<std::uint8_t>(0x0F));
        CHECK(bench.lastValue(to, regFreqHi1) == std::optional<std::uint8_t>(8));
        CHECK(std::none_of(moved.begin(), moved.end(), [](const ExecutedWrite& w) {
            return w.reg == regControl1 && (w.value & testBit) != 0;
        }));
        const std::vector<std::uint8_t> sweep = sweepValues(moved, on);
        REQUIRE(sweep.size() >= 20);
        checkCountsUp(sweep, 1);
        if (!old.empty()) {
            // On from where the other socket stopped, less what the abort took back.
            const auto gap = static_cast<std::uint8_t>(sweep.front() - old.back());
            CHECK(gap <= 12);
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(playing - asked).count();
        MESSAGE("Play on " << static_cast<int>(playOn) << ": playing on the new socket "
                           << ms << " ms after the choice (simulated unit)");
        CHECK(ms < 1000);
    };

    // To the second 6581, then to the 8580 (the other model: the user's choice, and no
    // mismatch), then back to the automatic plan.
    move(2, 0, 1);
    CHECK(r.service().status().scheduler.plan.playOn);
    move(3, 1, 2);
    CHECK(r.service().status().scheduler.plan.playOn);
    move(0, 2, 0);
    CHECK_FALSE(r.service().status().scheduler.plan.playOn);

    // The socket the tune has anyway: nothing is stopped or started.
    before = r.service().status();
    config.scheduler.playOn = 1;
    r.service().setConfig(config);
    REQUIRE(r.s.waitFor([&](const SidOutStatus& s) { return s.scheduler.plan.playOn; }));
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, bench.writeCount(0, regFreqLo1) + 20));
    SidOutStatus status = r.service().status();
    CHECK(status.scheduler.epoch == before.scheduler.epoch);
    CHECK(status.scheduler.primes == before.scheduler.primes);
    CHECK(status.scheduler.aborts == before.scheduler.aborts);
    CHECK(status.scheduler.silences == before.scheduler.silences);
    // A socket with no chip: ignored, with the note in the plan.
    config.scheduler.playOn = 4;
    r.service().setConfig(config);
    REQUIRE(r.s.waitFor([&](const SidOutStatus& s) { return s.scheduler.plan.playOnIgnored; }));
    status = r.service().status();
    CHECK(status.scheduler.plan.sockets[0] == 0);
    CHECK(status.scheduler.epoch == before.scheduler.epoch);
    CHECK(status.scheduler.aborts == before.scheduler.aborts);

    // The next tune starts on the chosen socket.
    config.scheduler.playOn = 2;
    r.service().setConfig(config);
    REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
        return s.scheduler.plan.sockets[0] == 1 && s.scheduler.state == SchedulerState::Playing;
    }));
    const std::uint32_t epoch = r.service().status().scheduler.epoch;
    r.player().load(makeSweepPsid(3));
    REQUIRE(waitForEpochPlaying(r, epoch));
    CHECK(r.service().status().scheduler.plan.sockets[0] == 1);

    r.service().shutdown();
    checkSilent(bench);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: a default set mid-tune moves the tune at once, like Play on (#334)")
{
    PlayingRig r;
    Bench& bench = r.bench();
    // The user's unit in small: two 6581s and an 8580. The sweep is a 6581 tune.
    SidOutConfig config = rawConfig({SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::Mos8580,
                                     SocketChip::NotUsed});
    startSweep(r, config);
    SidOutStatus before = r.service().status();
    REQUIRE(before.scheduler.plan.sockets[0] == 0);
    CHECK_FALSE(before.scheduler.plan.byDefault[0]);
    constexpr std::uint8_t x = sidout::noSocket;
    constexpr sidout::SidModel m65 = sidout::SidModel::Mos6581;
    constexpr sidout::SidModel m85 = sidout::SidModel::Mos8580;

    // The tune leaves `from` in silence and plays on at `to`: one new epoch of the same
    // tune, primed once, with no reset, no reopen and nothing late or lost.
    const auto moved = [&](std::uint8_t from, std::uint8_t to) {
        CAPTURE(static_cast<int>(to));
        const std::size_t mark = writesSoFar(bench);
        const std::size_t toWrites = bench.writeCount(to, regFreqLo1);
        const auto asked = std::chrono::steady_clock::now();
        r.service().setConfig(config);
        REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
            return s.scheduler.plan.sockets[0] == to && s.scheduler.state == SchedulerState::Playing;
        }));
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - asked).count();
        REQUIRE(r.s.waitForWrites(to, regFreqLo1, toWrites + 30));
        const SidOutStatus status = r.service().status();
        CHECK(status.scheduler.epoch != before.scheduler.epoch);
        CHECK(status.scheduler.primes == before.scheduler.primes + 1);
        CHECK(status.scheduler.silences == before.scheduler.silences + 1);
        CHECK(status.scheduler.resets == before.scheduler.resets);
        CHECK(status.scheduler.lateWrites == before.scheduler.lateWrites);
        CHECK(status.scheduler.underruns == before.scheduler.underruns);
        CHECK(status.lostRecords == 0);
        CHECK(status.opens == 1);
        CHECK(bench.locked([&] { return bench.closes; }) == 0);
        CHECK(r.player().snapshot().state == PlayState::Playing);
        // A default is the user's choice: no mismatch, whatever the chip.
        CHECK_FALSE(status.scheduler.plan.anyMismatch());
        // The socket it left: silent, with $18 = 0 as the last thing it got.
        const std::vector<ExecutedWrite> left = writesSince(bench, mark, from);
        REQUIRE_FALSE(left.empty());
        CHECK(left.back().reg == regVolume);
        CHECK(bench.lastValue(from, regControl1) == std::optional<std::uint8_t>(0x00));
        CHECK(bench.lastValue(from, regVolume) == std::optional<std::uint8_t>(0x00));
        // The new one: the tune's registers, and the sweep counting on.
        const std::vector<ExecutedWrite> there = writesSince(bench, mark, to);
        const std::size_t on = lastControl(there, sweepControl);
        REQUIRE(on != std::string::npos);
        CHECK(bench.lastValue(to, regVolume) == std::optional<std::uint8_t>(0x0F));
        const std::vector<std::uint8_t> sweep = sweepValues(there, on);
        REQUIRE(sweep.size() >= 20);
        checkCountsUp(sweep, 1);
        MESSAGE("default to socket " << static_cast<int>(to) + 1 << ": playing there " << ms
                                     << " ms after the choice (simulated unit)");
        CHECK(ms < 1000);
        before = status;
    };
    // The same epoch plays on: nothing was stopped or started.
    const auto untouched = [&] {
        r.service().setConfig(config);
        REQUIRE(r.s.waitFor([&](const SidOutStatus& s) {
            return s.scheduler.plan == sidout::planSockets(
                       std::span<const sidout::SidModel>(s.scheduler.format.models.data(),
                                                         s.scheduler.format.chips),
                       config.scheduler.sockets, config.scheduler.playOn, config.scheduler.defaults);
        }));
        REQUIRE(r.s.waitForWrites(before.scheduler.plan.sockets[0], regFreqLo1,
                                  bench.writeCount(before.scheduler.plan.sockets[0], regFreqLo1) + 20));
        const SidOutStatus status = r.service().status();
        CHECK(status.scheduler.epoch == before.scheduler.epoch);
        CHECK(status.scheduler.primes == before.scheduler.primes);
        CHECK(status.scheduler.aborts == before.scheduler.aborts);
        CHECK(status.scheduler.silences == before.scheduler.silences);
        before = status;
    };

    // "6581 tunes" on the second 6581: the tune moves there.
    config.scheduler.defaults.of(m65, 1) = {1, x, x};
    moved(0, 1);
    CHECK(before.scheduler.plan.byDefault[0]);
    // On the 8580: the other model, on purpose.
    config.scheduler.defaults.of(m65, 1) = {2, x, x};
    moved(1, 2);
    CHECK(before.scheduler.plan.byDefault[0]);
    CHECK_FALSE(before.scheduler.plan.mismatch[0]);

    // Other kinds' defaults aren't this tune's: it plays on untouched.
    config.scheduler.defaults.of(m85, 1) = {0, x, x};
    config.scheduler.defaults.of(m65, 2) = {1, 0, x};
    untouched();
    CHECK(before.scheduler.plan.sockets[0] == 2);

    // "Play on" goes before the default, and back.
    config.scheduler.playOn = 2;
    moved(2, 1);
    CHECK(before.scheduler.plan.playOn);
    CHECK_FALSE(before.scheduler.plan.byDefault[0]);
    config.scheduler.playOn = 0;
    moved(1, 2);
    CHECK(before.scheduler.plan.byDefault[0]);

    // No default again: the automatic plan's socket.
    config.scheduler.defaults.of(m65, 1) = sidout::SocketDefaults::unset;
    moved(2, 0);
    CHECK_FALSE(before.scheduler.plan.byDefault[0]);
    // A default that names the socket the tune has anyway: only the plan's flag changes.
    config.scheduler.defaults.of(m65, 1) = {0, x, x};
    untouched();
    CHECK(before.scheduler.plan.byDefault[0]);
    // And one whose socket has no chip is none.
    config.scheduler.defaults.of(m65, 1) = {3, x, x};
    untouched();
    CHECK_FALSE(before.scheduler.plan.byDefault[0]);
    CHECK(before.scheduler.plan.sockets[0] == 0);

    r.service().shutdown();
    checkSilent(bench);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: service: a calibration sends delays alone and gives the unit's clock with its bound")
{
    ServiceRig r;
    r.bench.sim.rateHz = 1'000'400.0;
    r.service.start();
    // No unit: said so, and nothing is opened.
    r.service.requestTest(calibrateTest(1.5));
    CHECK(waitForTest(r, 1).message == "not connected");
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 0);

    r.bench.locked([&] { r.bench.presence = UnitPresence::Present; return 0; });
    r.service.requestTest(calibrateTest(1.5));
    // While it runs the status has the run's length and how far it is.
    REQUIRE(r.waitFor([](const SidOutStatus& status) {
        return status.test.state == sidout::SidOutTestState::Running
               && status.test.calibration.totalSeconds == 1.5;
    }));
    CHECK(r.service.status().test.kind == sidout::SidOutTestKind::Calibrate);
    const sidout::SidOutTestResult result = waitForTest(r, 2);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    CHECK(result.message.empty());
    CHECK(result.id == "cafe0002");
    CHECK(result.unit == "Simulated 4U, USB 0-1");
    const sidout::SidOutCalibration& run = result.calibration;
    CHECK_FALSE(run.cancelled);
    CHECK(run.totalSeconds == 1.5);
    CHECK(run.sentSeconds == 1.5);
    REQUIRE(run.estimate.valid);
    // The simulated unit runs on the service's own clock, so the bound must hold whatever
    // the machine was doing; over 1.5 s it is far too wide to store.
    CHECK(std::abs(run.estimate.ppm - 400.0) <= run.estimate.boundPpm);
    CHECK(run.estimate.boundPpm > sidout::calibrationMaxBoundPpm);
    CHECK_FALSE(sidout::calibrationStorable(run.estimate));

    // Opened with no socket, so nothing was reset; 100 packages of one delay; closed with
    // an empty queue. The entry isn't ticked: the service stays as it was.
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{});
    CHECK(r.service.status().state == ServiceState::Inactive);
    CHECK(r.service.status().opens == 0);
    r.service.shutdown();
    CHECK(r.bench.executed().empty());
    CHECK(r.bench.sim.writesExecuted == 0);
    CHECK(r.bench.sim.packagesSent == 100);
    CHECK(r.bench.sim.longestPackage == sidout::calibrationPackageCycles);
    CHECK(r.bench.sim.aborts == 0);
    CHECK(r.bench.sim.floorViolations == 0);
    CHECK_FALSE(r.bench.sim.ready());
    CHECK_FALSE(r.bench.sim.hasUnsent());
    r.bench.simNow = steadyNs() + 1'000'000'000;
    CHECK(r.bench.sim.inUnit() == 0);
}

TEST_CASE("sidout: service: a calibration is cancelled at once, and a quit ends it too")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();

    // A cancel with nothing running is no cancel of what comes next.
    r.service.cancelTest();
    r.service.requestTest(calibrateTest(0.3));
    CHECK(waitForTest(r, 1).state == sidout::SidOutTestState::Passed);

    r.service.requestTest(calibrateTest(600.0));
    REQUIRE(r.waitFor([](const SidOutStatus& status) {
        return status.test.serial == 2 && status.test.calibration.totalSeconds == 600.0;
    }));
    std::this_thread::sleep_for(100ms);
    auto before = std::chrono::steady_clock::now();
    r.service.cancelTest();
    sidout::SidOutTestResult result = waitForTest(r, 2);
    CHECK(std::chrono::steady_clock::now() - before < 1s);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "cancelled");
    CHECK(result.calibration.cancelled);
    CHECK(result.calibration.sentSeconds < 5.0);
    // What was queued was dropped, and the unit closed: nothing plays on in it.
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 2);
    std::uint64_t aborts = 0;
    unsigned inUnit = 99;
    bool ready = true;
    r.bench.onService([&](SimDevice& sim) {
        aborts = sim.aborts;
        inUnit = sim.inUnit();
        ready = sim.ready();
    });
    CHECK(aborts == 1);
    CHECK(inUnit == 0);
    CHECK_FALSE(ready);

    // A quit mid-run: inside the budget.
    r.service.requestTest(calibrateTest(600.0));
    REQUIRE(r.waitFor([](const SidOutStatus& status) {
        return status.test.serial == 3 && status.test.calibration.totalSeconds == 600.0;
    }));
    before = std::chrono::steady_clock::now();
    r.service.shutdown();
    CHECK(std::chrono::steady_clock::now() - before < sidout::sidOutShutdownBudget);
    result = r.service.status().test;
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.calibration.cancelled);
    CHECK(r.bench.sim.aborts == 2);
    CHECK(r.bench.sim.writesExecuted == 0);
    CHECK_FALSE(r.bench.sim.ready());
    CHECK(r.bench.executed().empty());
}

TEST_CASE("sidout: service: a calibration gives up on a unit that doesn't get on")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.bench.sim.holdBusy = true;  // it takes no package
    r.service.start();
    const auto before = std::chrono::steady_clock::now();
    r.service.requestTest(calibrateTest(600.0));
    const sidout::SidOutTestResult result = waitForTest(r, 1);
    const auto took = std::chrono::steady_clock::now() - before;
    CHECK(took >= 2s);
    CHECK(took < 5s);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "the unit stopped taking or playing the delays");
    CHECK_FALSE(result.calibration.cancelled);
    CHECK_FALSE(result.calibration.estimate.valid);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 1);
    r.service.shutdown();
    CHECK(r.bench.sim.packagesSent == 0);
    CHECK_FALSE(r.bench.sim.ready());
    CHECK_FALSE(r.bench.sim.hasUnsent());
}

TEST_CASE("sidout: service: a calibration borrows the ticked entry's idle unit and gives it back")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));

    sidout::SidOutTest test = calibrateTest(0.5);
    test.id = "cafe0001";
    r.service.requestTest(test);
    const sidout::SidOutTestResult result = waitForTest(r, 1);
    CHECK(result.state == sidout::SidOutTestState::Passed);
    // Let go of in silence, opened with no socket for the run, then opened again with the
    // entry's own sockets.
    REQUIRE(r.waitFor([](const SidOutStatus& status) { return status.opens == 2; }));
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 3);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 2);
    CHECK(r.bench.locked([&] { return r.bench.lastMask; }) == sidout::SocketMask{true, true, false, false});
    r.service.shutdown();
    checkSilent(r.bench);
}

TEST_CASE("sidout: service: no calibration while a tune plays")
{
    PlayingRig r;
    SidOutService& service = r.service();
    service.setConfig(activeConfig());
    REQUIRE(service.waitForState(ServiceState::Ready, 5s));
    r.player().load(makeSweepPsid());
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitForWrites(0, 0x00, 10));

    sidout::SidOutTest test = calibrateTest(0.5);
    test.id = "cafe0001";
    service.requestTest(test);
    const sidout::SidOutTestResult result = waitForTest(r.s, 1);
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.message == "a tune is playing: stop it first");
    CHECK_FALSE(result.calibration.cancelled);
    CHECK_FALSE(result.calibration.estimate.valid);
    // The tune was left alone.
    CHECK(service.status().state == ServiceState::Playing);
    CHECK(r.bench().locked([&] { return r.bench().opens; }) == 1);
    CHECK(r.bench().locked([&] { return r.bench().closes; }) == 0);

    // Paused, the unit is silent and can be measured; the tune then goes on.
    r.player().pause();
    REQUIRE(r.s.waitFor([](const SidOutStatus& s) {
        return s.state == ServiceState::Ready && s.scheduler.state == SchedulerState::Held;
    }));
    service.requestTest(test);
    CHECK(waitForTest(r.s, 2).state == sidout::SidOutTestState::Passed);
    REQUIRE(r.s.waitFor([](const SidOutStatus& status) { return status.opens == 2; }));
    const std::size_t mark = writesSoFar(r.bench());
    r.player().play();
    REQUIRE(service.waitForState(ServiceState::Playing, 10s));
    REQUIRE(r.s.waitFor([&](const SidOutStatus&) {
        return sweepValues(writesSince(r.bench(), mark, 0)).size() >= 10;
    }));
}

// --- Failures (#312) ---------------------------------------------------------------------

TEST_CASE("sidout: service: a unit in use is picked up when its owner lets go, asked every 2 s")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.bench.openResult = DeviceResult::InUse;
    r.bench.owner = "flipSID (pid 71004)";
    r.bench.holder = {sidout::UnitHold::Held, "flipSID (pid 71004)"};
    r.service.start();
    r.service.setConfig(activeConfig());
    REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
    CHECK(r.service.status().message == "in use by flipSID (pid 71004)");
    CHECK(r.service.status().losses == 0);

    // Asked, not opened, and not in a storm: a read every 2 s, a wait a second.
    r.bench.locked([&] { r.bench.waits.clear(); return 0; });
    std::this_thread::sleep_for(2500ms);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    CHECK(r.bench.locked([&] { return r.bench.holderReads; }) == 2);
    CHECK(r.bench.locked([&] { return r.bench.waits.size(); }) <= 5);

    // Another program took it meanwhile: the row names that one.
    r.bench.locked([&] { r.bench.holder.owner = "ACID64 (pid 7)"; return 0; });
    REQUIRE(r.waitFor([](const SidOutStatus& s) { return s.message == "in use by ACID64 (pid 7)"; }, 5s));
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);

    // It lets go: the next read says so, and the unit is opened.
    r.bench.locked([&] {
        r.bench.holder = {sidout::UnitHold::Free, {}};
        r.bench.openResult = DeviceResult::Ok;
        return 0;
    });
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == 2);
    CHECK(r.service.status().message.empty());

    // Unticked, nothing is asked at all.
    SidOutConfig off = activeConfig();
    off.active = false;
    r.service.setConfig(off);
    REQUIRE(r.service.waitForState(ServiceState::Inactive, 5s));
    const int reads = r.bench.locked([&] { return r.bench.holderReads; });
    std::this_thread::sleep_for(2300ms);
    CHECK(r.bench.locked([&] { return r.bench.holderReads; }) == reads);
}

TEST_CASE("sidout: service: a unit in use that is unplugged meanwhile is not connected; no owner, no asking")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.bench.openResult = DeviceResult::InUse;
    SUBCASE("unplugged while another program has it")
    {
        r.bench.holder = {sidout::UnitHold::Held, "flipSID (pid 71004)"};
        r.service.start();
        r.service.setConfig(activeConfig());
        REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
        r.bench.locked([&] {
            r.bench.holder = {sidout::UnitHold::Absent, {}};
            r.bench.presence = UnitPresence::Absent;
            return 0;
        });
        REQUIRE(r.service.waitForState(ServiceState::NotConnected, 5s));
        CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    }
    SUBCASE("the system names no owner: asked once, then only events")
    {
        r.bench.holder = {sidout::UnitHold::Free, {}};
        r.service.start();
        r.service.setConfig(activeConfig());
        REQUIRE(r.service.waitForState(ServiceState::InUse, 5s));
        std::this_thread::sleep_for(2300ms);
        CHECK(r.bench.locked([&] { return r.bench.holderReads; }) == 1);
        CHECK(r.bench.locked([&] { return r.bench.opens; }) == 1);
    }
}

TEST_CASE("sidout: service: before a sleep the unit is silenced and closed; after the wake the tune joins again")
{
    PlayingRig r;
    Bench& bench = r.bench();
    SidOutService& service = r.service();
    service.setConfig(rawConfig());
    startSweep(r, rawConfig());
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, 30));
    const std::uint32_t epoch = service.status().scheduler.epoch;

    const auto before = std::chrono::steady_clock::now();
    REQUIRE(service.suspend());
    CHECK(std::chrono::steady_clock::now() - before < 500ms);
    SidOutStatus status = service.status();
    CHECK(status.state == ServiceState::Inactive);
    CHECK(status.suspended);
    CHECK(status.losses == 0);
    CHECK_FALSE(bench.sim.ready());
    CHECK(bench.locked([&] { return bench.closes; }) == 1);
    // Every socket silent with $18 = 0, and that silence was the last thing sent.
    checkSilent(bench);
    const std::size_t asleep = writesSoFar(bench);
    REQUIRE(asleep != 0);
    CHECK(bench.executed().back().reg == regVolume);
    // A second notice changes nothing, and nothing is opened or sent while it sleeps: not
    // by an arrival, not by a tune start.
    CHECK(service.suspend());
    bench.plug(true);
    service.stream().requestReset();
    std::this_thread::sleep_for(1300ms);
    CHECK(bench.locked([&] { return bench.opens; }) == 1);
    CHECK(writesSoFar(bench) == asleep);
    CHECK(r.player().snapshot().state == PlayState::Playing);

    SUBCASE("the unit is there after the wake")
    {
        service.resume();
        REQUIRE(waitForEpochPlaying(r, epoch));
        status = service.status();
        CHECK_FALSE(status.suspended);
        CHECK(status.opens == 2);
        CHECK(status.losses == 0);
        // Nothing from before the sleep: the open's reset, then the registers of where the
        // tune is now, and on from there.
        const std::size_t mark = writesSoFar(bench);
        REQUIRE(r.s.waitForWrites(0, regFreqLo1, bench.writeCount(0, regFreqLo1) + 20));
        const std::vector<std::uint8_t> values = sweepValues(writesSince(bench, mark, 0));
        checkCountsUp(values);
        // (One start: a second Begin would show as a second prime with an abort between.)
        CHECK(service.status().scheduler.epoch == status.scheduler.epoch);
        CHECK(bench.sim.floorViolations == 0);
    }
    SUBCASE("the unit is gone after the wake: that is a loss")
    {
        bench.locked([&] { bench.presence = UnitPresence::Absent; return 0; });
        service.resume();
        REQUIRE(service.waitForState(ServiceState::NotConnected, 5s));
        // Not at once: USB devices come back one by one after a wake.
        std::this_thread::sleep_for(1s);
        CHECK(service.status().losses == 0);
        REQUIRE(r.s.waitFor([](const SidOutStatus& s) { return s.losses == 1; }));
        // Plugged in again later, it plays.
        bench.plug(true);
        REQUIRE(waitForEpochPlaying(r, epoch));
        CHECK(service.status().losses == 1);
    }
}

TEST_CASE("sidout: service: a suspend with no unit open, and one that cuts a measurement short")
{
    ServiceRig r;
    r.service.start();
    // No thread's worth of work: it returns at once.
    CHECK(r.service.suspend());
    CHECK(r.service.status().suspended);
    r.service.resume();
    REQUIRE(r.waitFor([](const SidOutStatus& s) { return !s.suspended; }));

    r.bench.locked([&] { r.bench.presence = UnitPresence::Present; return 0; });
    r.service.requestTest(calibrateTest(600.0));
    REQUIRE(r.waitFor([](const SidOutStatus& status) {
        return status.test.serial == 1 && status.test.calibration.totalSeconds == 600.0;
    }));
    std::this_thread::sleep_for(100ms);
    const auto before = std::chrono::steady_clock::now();
    CHECK(r.service.suspend());
    CHECK(std::chrono::steady_clock::now() - before < 1s);
    const sidout::SidOutTestResult result = r.service.status().test;
    CHECK(result.state == sidout::SidOutTestState::Failed);
    CHECK(result.calibration.cancelled);
    std::uint64_t aborts = 0;
    bool ready = true;
    r.bench.onService([&](SimDevice& sim) {
        aborts = sim.aborts;
        ready = sim.ready();
    });
    CHECK(aborts == 1);
    CHECK_FALSE(ready);
    r.service.resume();
}

TEST_CASE("sidout: service: a host that stood still for seconds sends nothing stale: silence, a new open, a new start")
{
    PlayingRig r;
    Bench& bench = r.bench();
    SidOutService& service = r.service();
    service.setConfig(rawConfig());
    startSweep(r, rawConfig());
    REQUIRE(r.s.waitForWrites(0, regFreqLo1, 30));
    const std::uint32_t epoch = service.status().scheduler.epoch;
    const std::size_t before = writesSoFar(bench);

    // A sleep nobody announced: the service's wait comes back 2.3 s late.
    bench.locked([&] { bench.oversleepNs = 2'300'000'000; return 0; });
    REQUIRE(r.s.waitForOpens(2, 10s));
    REQUIRE(waitForEpochPlaying(r, epoch));
    const SidOutStatus status = service.status();
    CHECK(status.opens == 2);
    CHECK(status.losses == 0);
    CHECK(bench.locked([&] { return bench.closes; }) == 1);
    // Between the tune before and the tune after: the silence on every socket.
    const std::vector<ExecutedWrite> writes = bench.executed();
    bool silenced = false;
    for (std::size_t i = before; i < writes.size(); ++i) {
        silenced = silenced || (writes[i].socket == 0 && writes[i].reg == regVolume && writes[i].value == 0);
    }
    CHECK(silenced);
    CHECK(bench.sim.floorViolations == 0);
}

TEST_CASE("sidout: a UPlay's or a Uno's entry asks for a unit of its own model (#304)")
{
    UsbSidDeviceSettings uplay;
    uplay.id = "aaaa0003";
    uplay.kind = UsbSidKind::HardSidUPlay;
    uplay.active = true;
    uplay.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos8580, UsbSidChip::None, UsbSidChip::None};
    uplay.playOn = 2;
    const SidOutChoice choice = chooseSidOut({uplay});
    CHECK(choice.config.active);
    CHECK(choice.config.model == "hardsiduplay");
    CHECK(choice.config.name == "HardSID UPlay");
    CHECK(choice.config.scheduler.playOn == 2);
    uplay.playOn = 3;  // a socket it hasn't
    CHECK(sidOutConfigOf(uplay).scheduler.playOn == 0);
    uplay.kind = UsbSidKind::HardSid4U;
    CHECK(sidOutConfigOf(uplay).model == "hardsid4u");
}

TEST_CASE("sidout: the service finds the unit by the entry's model")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    sidout::SidOutConfig config = activeConfig();
    config.model = "hardsiduno";
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.bench.locked([&] { return r.bench.model; }) == "hardsiduno");
    r.service.shutdown();
}

TEST_CASE("sidout: the tunes' SID choices for the unit, in their order (#315)")
{
    UsbSidDeviceSettings unit;
    unit.id = "aaaa0001";
    unit.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    unit.sids[0].id = "sid-a";
    unit.sids[1].id = "sid-b";
    unit.sids[2].id = "sid-out";  // its socket is "not used": the chip isn't fitted
    unit.sids[3].id = "sid-d";

    // The first SID decides: not fitted here, and the choice falls back whole.
    CHECK(socketsOfChoice(unit, std::vector<std::string>{"sid-d", "sid-a"})
          == sidout::ChipSockets{3, 0, sidout::noSocket});
    CHECK(socketsOfChoice(unit, std::vector<std::string>{"sid-d", "elsewhere"})
          == sidout::ChipSockets{3, sidout::noSocket, sidout::noSocket});
    CHECK(socketsOfChoice(unit, std::vector<std::string>{"sid-out", "sid-a"})
          == sidout::ChipSockets{sidout::noSocket, sidout::noSocket, sidout::noSocket});
    CHECK(socketsOfChoice(unit, std::vector<std::string>{})
          == sidout::ChipSockets{sidout::noSocket, sidout::noSocket, sidout::noSocket});

    const library::Md5 commando = *library::Md5::fromHex(std::string(32, 'a'));
    const library::Md5 wizball = *library::Md5::fromHex(std::string(32, 'b'));
    const std::uint32_t c = sidout::tuneTag(commando.hex());
    const std::uint32_t w = sidout::tuneTag(wizball.hex());
    TuneOverrides library;
    TuneOverride a;
    a.sids = {"sid-a"};
    a.subtuneSids[2] = {"sid-b"};
    library.set(commando, a);
    TuneOverride b;
    b.sids = {"not-here"};
    library.set(wizball, b);
    const auto find = [](const std::vector<sidout::TuneChoice>& choices, std::uint32_t tune,
                         std::uint32_t subtune) -> std::optional<std::uint8_t> {
        for (const sidout::TuneChoice& choice : choices) {
            if (choice.tune == tune && choice.subtune == subtune) {
                return choice.sockets[0];
            }
        }
        return std::nullopt;
    };
    std::vector<sidout::TuneChoice> choices = sidOutTuneChoices(unit, &library, nullptr, std::nullopt);
    CHECK(choices.size() == 2);
    CHECK(find(choices, c, 0) == std::optional<std::uint8_t>(0));
    CHECK(find(choices, c, 2) == std::optional<std::uint8_t>(1));
    CHECK_FALSE(find(choices, w, 0));

    // A playlist's entries go before the library: a whole-tune entry over every subtune's.
    Playlist playlist;
    PlaylistEntry whole;
    whole.md5 = commando;
    whole.sids = {"sid-d"};
    PlaylistEntry third;
    third.md5 = commando;
    third.subtune = 3;
    third.sids = {"sid-b"};
    playlist.entries = {third, whole};
    choices = sidOutTuneChoices(unit, &library, &playlist, std::nullopt);
    CHECK(find(choices, c, 0) == std::optional<std::uint8_t>(3));
    CHECK_FALSE(find(choices, c, 2));
    CHECK(find(choices, c, 3) == std::optional<std::uint8_t>(1));

    // The playing entry before every other: the whole tune's, played, over subtune 3's.
    choices = sidOutTuneChoices(unit, &library, &playlist, 1);
    CHECK(find(choices, c, 0) == std::optional<std::uint8_t>(3));
    CHECK_FALSE(find(choices, c, 3));
}

TEST_CASE("sidout: several ticked units: the driven one, and where the other tunes go (#315, part 2)")
{
    UsbSidDeviceSettings a;
    a.id = "unit-a";
    a.active = true;
    a.port = "0-1";
    a.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::None};
    a.sids[0].id = "sid-a1";
    a.sids[1].id = "sid-a2";
    UsbSidDeviceSettings b;
    b.id = "unit-b";
    b.active = true;
    b.kind = UsbSidKind::HardSidUno;
    b.sockets = {UsbSidChip::Mos8580, UsbSidChip::None, UsbSidChip::None, UsbSidChip::None};
    b.sids[0].id = "sid-b1";
    UsbSidDeviceSettings c;  // not ticked: never driven, never elsewhere
    c.id = "unit-c";
    c.port = "0-3";
    c.sockets = {UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::None, UsbSidChip::None};
    c.sids[0].id = "sid-c1";
    // 8580 tunes on B's 8580; 2SID 6581 tunes on A's pair.
    std::array<UsbSidDefault, usbSidDefaultCases> defaults{};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Sid8580)] = {"sid-b1"};
    defaults[static_cast<std::size_t>(UsbSidDefaultCase::Dual6581)] = {"sid-a1", "sid-a2"};
    std::vector<UsbSidDeviceSettings> devices = {a, b, c};
    syncUsbSidDefaults(devices, defaults);

    // A first: tunes with no choice play here; 8580 tunes go to B.
    SidOutChoice choice = chooseSidOut(devices);
    CHECK(choice.config.id == "unit-a");
    CHECK(choice.config.scheduler.automaticUnit.empty());
    CHECK(choice.config.scheduler.defaultUnits[1][0] == "unit-b");
    CHECK(choice.config.scheduler.defaultUnits[0][1].empty());
    CHECK(choice.config.taken == std::vector<std::string>{"0-3"});
    CHECK(choice.notDriven == std::vector<std::string>{"HardSID Uno"});

    // B, as a tune asked: everything else goes back to A, the first ticked.
    choice = chooseSidOut(devices, "unit-b");
    CHECK(choice.config.id == "unit-b");
    CHECK(choice.config.scheduler.automaticUnit == "unit-a");
    CHECK(choice.config.scheduler.defaultUnits[1][0].empty());
    CHECK(choice.config.scheduler.defaultUnits[0][1] == "unit-a");
    CHECK(choice.config.taken == std::vector<std::string>{"0-1", "0-3"});
    // A unit that isn't ticked can't be asked for.
    CHECK(chooseSidOut(devices, "unit-c").config.id == "unit-a");

    // A tune's choice on another ticked unit names it; on one that isn't ticked, it falls back.
    TuneOverrides library;
    TuneOverride onB;
    onB.sids = {"sid-b1"};
    library.set(*library::Md5::fromHex(std::string(32, 'a')), onB);
    TuneOverride onC;
    onC.sids = {"sid-c1"};
    library.set(*library::Md5::fromHex(std::string(32, 'b')), onC);
    const std::vector<UsbSidDeviceSettings> others = {b};
    const std::vector<sidout::TuneChoice> choices = sidOutTuneChoices(a, others, &library, nullptr, std::nullopt);
    REQUIRE(choices.size() == 1);
    CHECK(choices[0].tune == sidout::tuneTag(std::string(32, 'a')));
    CHECK(choices[0].unit == "unit-b");
    CHECK(choices[0].sockets[0] == sidout::noSocket);
}

TEST_CASE("sidout: the service publishes where it found the unit, and a port filled in keeps it open")
{
    ServiceRig r;
    r.bench.presence = UnitPresence::Present;
    r.service.start();
    sidout::SidOutConfig config = activeConfig();
    config.port.clear();
    config.taken = {"0-7"};
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    CHECK(r.service.status().location == "0-1");
    CHECK(r.bench.locked([&] { return r.bench.taken; }) == std::vector<std::string>{"0-7"});
    const int opens = r.bench.locked([&] { return r.bench.opens; });
    // The app writes the port it was found at into the entry: the same unit.
    config.port = "0-1";
    r.service.setConfig(config);
    std::this_thread::sleep_for(100ms);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == opens);
    CHECK(r.bench.locked([&] { return r.bench.closes; }) == 0);
    // Another entry is another unit, though: closed and opened again.
    config.id = "another";
    r.service.setConfig(config);
    REQUIRE(r.service.waitForState(ServiceState::Ready, 5s));
    std::this_thread::sleep_for(100ms);
    CHECK(r.bench.locked([&] { return r.bench.opens; }) == opens + 1);
    r.service.shutdown();
}

TEST_CASE("sidout: the service lists the units plugged in when asked")
{
    ServiceRig r;
    sidout::UnitInfo unit;
    unit.location = "0-2";
    unit.model = "hardsiduplay";
    unit.description = "HardSID UPlay, USB 0-2";
    r.bench.listed = {unit};
    r.service.start();
    CHECK(r.service.status().unitLists == 0);
    r.service.requestUnitList();
    for (int i = 0; i < 100 && r.service.status().unitLists == 0; ++i) {
        std::this_thread::sleep_for(10ms);
    }
    const sidout::SidOutStatus status = r.service.status();
    REQUIRE(status.unitLists == 1);
    REQUIRE(status.units.size() == 1);
    CHECK(status.units[0].location == "0-2");
    CHECK(status.units[0].model == "hardsiduplay");
    CHECK(r.bench.starts == 1); // the USB layer started for it
    r.service.shutdown();
}

TEST_CASE("sidout: the ticked USB SID entry becomes the service's configuration")
{
    UsbSidDeviceSettings first;
    first.id = "aaaa0001";
    first.name = "Lainassa";
    first.port = "0-1.2";
    first.sockets = {UsbSidChip::Mos6581, UsbSidChip::Mos6581, UsbSidChip::None, UsbSidChip::Mos8580};
    first.pitch = UsbSidPitch::Raw;
    first.clockPpm = -282;
    UsbSidDeviceSettings second;
    second.id = "aaaa0002";
    second.active = true;
    second.sockets = {UsbSidChip::None, UsbSidChip::None, UsbSidChip::Mos6581, UsbSidChip::Mos8580};

    // None ticked, or none at all: nothing to drive.
    CHECK_FALSE(chooseSidOut({}).config.active);
    CHECK_FALSE(chooseSidOut({first}).config.active);

    SidOutChoice choice = chooseSidOut({first, second});
    CHECK(choice.config.active);
    CHECK(choice.config.id == "aaaa0002");
    CHECK(choice.config.name == "HardSID 4U");
    CHECK(choice.config.port.empty());
    CHECK(choice.config.scheduler.sockets
          == sidout::SocketChips{SocketChip::NotUsed, SocketChip::NotUsed, SocketChip::Mos6581,
                                 SocketChip::Mos8580});
    CHECK(choice.config.scheduler.deviceHz == 1'000'000.0);
    CHECK(choice.config.scheduler.pitch == sidout::PitchMode::Corrected);
    CHECK(choice.notDriven.empty());

    // One unit at a time: the first ticked entry plays.
    first.active = true;
    choice = chooseSidOut({first, second});
    CHECK(choice.config.id == "aaaa0001");
    CHECK(choice.config.name == "Lainassa");
    CHECK(choice.config.port == "0-1.2");
    CHECK(choice.config.scheduler.sockets
          == sidout::SocketChips{SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                                 SocketChip::Mos8580});
    CHECK(choice.config.scheduler.deviceHz == doctest::Approx(999'718.0));
    CHECK(choice.config.scheduler.pitch == sidout::PitchMode::Raw);
    CHECK(choice.notDriven == std::vector<std::string>{"HardSID 4U"});

    // "Play on" (#333): automatic, a socket, and a value no socket has.
    CHECK(choice.config.scheduler.playOn == 0);
    first.playOn = 4;
    CHECK(sidOutConfigOf(first).scheduler.playOn == 4);
    first.playOn = 9;
    CHECK(sidOutConfigOf(first).scheduler.playOn == 0);
    first.playOn = 0;
    // The defaults (#334): by SID id, as sockets.
    CHECK(choice.config.scheduler.defaults == sidout::SocketDefaults{});
    first.sids[1].id = "51d00002";
    first.defaults[static_cast<std::size_t>(UsbSidDefaultCase::Sid6581)] = {"51d00002"};
    CHECK(chooseSidOut({first, second}).config.scheduler.defaults.of(sidout::SidModel::Mos6581, 1)
          == sidout::ChipSockets{1, sidout::noSocket, sidout::noSocket});

    // The pitch option and the clock offset, each way; an offset out of range is kept in.
    first.pitch = UsbSidPitch::Corrected;
    first.clockPpm = -46;
    choice = chooseSidOut({first});
    CHECK(choice.config.scheduler.pitch == sidout::PitchMode::Corrected);
    CHECK(choice.config.scheduler.deviceHz == doctest::Approx(999'954.0));
    first.clockPpm = 560;
    CHECK(sidOutConfigOf(first).scheduler.deviceHz == doctest::Approx(1'000'560.0));
    first.clockPpm = 99'999;
    CHECK(sidOutConfigOf(first).scheduler.deviceHz == doctest::Approx(1'002'000.0));
    first.clockPpm = -99'999;
    CHECK(sidOutConfigOf(first).scheduler.deviceHz == doctest::Approx(998'000.0));
    // Another offset or pitch mode is another configuration: the service takes it.
    CHECK_FALSE(sidOutConfigOf(first) == choice.config);
}

} // namespace
} // namespace flipsid
