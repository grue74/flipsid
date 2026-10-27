// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/sidout: the scheduler (scheduler.h) against a simulated device and a clock of the
// test's own. A small stand-in for the player renders a tune's writes 150 ms ahead of an
// audible clock and publishes that clock, as the render thread will. Covered: the running
// gate (abort, silence, restore, re-send), the release rule and its filler, priming, the
// two-phase start and the reset's rate, seek, stop, End and its revoking, Sync, a lost
// Begin, a marker split across drains, a stale clock, a busy device, an underrun, the
// drift trim over ten virtual minutes, a digi's write rate, and that every write lands at
// audible + P.

#include "sidout_sim_device.h"

#include <flipsid/sidout/scheduler.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace flipsid {
namespace {

using sidout::DeviceOp;
using sidout::DeviceResult;
using sidout::RegisterImage;
using sidout::Scheduler;
using sidout::SchedulerState;
using sidout::SidModel;
using sidout::SidStream;
using sidout::SidStreamWriter;
using sidout::SocketChip;
using sidout::StreamFormat;
using sidout::testing::ExecutedWrite;
using sidout::testing::SimDevice;

constexpr double palHz = 17'734'475.0 / 18.0;
constexpr double ntscHz = 14'318'180.0 / 14.0;
constexpr std::int64_t ms = 1'000'000;
constexpr std::int64_t tickNs = 2 * ms;
constexpr std::uint8_t regVolume = 0x18;
constexpr std::uint8_t snapshotVolume = 0xFF;
// How far from audible + P a write may land, in cycles: the write gap, when a filler
// delay ended just before it, and the rounding of the two clocks.
constexpr double landTolerance = 7.0;

// The tune's registers at a Begin: a note sounding on voice 1, the volume up.
RegisterImage snapshotImage()
{
    RegisterImage image{};
    image[0x00] = 0x45;  // frequency
    image[0x01] = 0x1D;
    image[0x02] = 0x00;  // pulse width
    image[0x03] = 0x08;
    image[0x04] = 0x41;  // pulse, gate
    image[0x05] = 0x09;
    image[0x06] = 0xA0;
    image[0x17] = 0x01;
    image[regVolume] = snapshotVolume;
    return image;
}

// The player's side, the device and the scheduler, on one virtual clock.
struct Rig {
    std::int64_t now = 1'000 * ms;
    SidStream stream;
    SidStreamWriter writer{stream};
    SimDevice device{now};
    Scheduler scheduler{stream, device};

    double c64Hz = palHz;
    StreamFormat format{985'248'611, 1, {SidModel::Mos6581, SidModel::Unknown, SidModel::Unknown}};
    std::array<RegisterImage, 3> images{snapshotImage(), RegisterImage{}, RegisterImage{}};

    // The audible clock: `anchorCycle` at `anchorNs`, moving while running.
    bool running = false;
    bool publish = true;
    std::int64_t anchorNs = 0;
    std::int64_t anchorCycle = 0;
    // The emulation renders this far ahead of the audible clock.
    std::int64_t leadNs = 150 * ms;
    std::int64_t rendered = 0;

    // The tune: a write to $18 every `period` cycles, the value counting up.
    std::int64_t period = 0;
    std::int64_t nextWrite = 0;
    std::uint64_t written = 0;
    bool streamFull = false;

    // What the device executed of it, on socket 0.
    std::vector<ExecutedWrite> executed;   // everything, when `keep` is set
    bool keep = false;
    std::uint64_t matched = 0;             // tune writes seen, in order
    std::uint64_t repeats = 0;             // a restore's copy of the last one
    std::uint64_t strays = 0;              // anything else on $18
    std::uint8_t lastVolume = snapshotVolume;
    double worstError = 0.0;               // cycles off audible + P, since clearErrors()
    double firstErrorNs = 0.0;

    Rig()
    {
        device.onWrite = [this](const ExecutedWrite& write) { onWrite(write); };
    }

    std::int64_t audible() const
    {
        return anchorCycle
               + (running ? std::llround(static_cast<double>(now - anchorNs) * c64Hz / 1e9) : 0);
    }
    double audibleAt(double hostNs) const
    {
        return static_cast<double>(anchorCycle)
               + (running ? (hostNs - static_cast<double>(anchorNs)) * c64Hz / 1e9 : 0.0);
    }
    double presentationCycles() const { return 0.030 * c64Hz; }
    std::int64_t cyclesOf(std::int64_t ns) const
    {
        return std::llround(static_cast<double>(ns) * c64Hz / 1e9);
    }

    void setRunning(bool on)
    {
        anchorCycle = audible();
        anchorNs = now;
        running = on;
    }

    void onWrite(const ExecutedWrite& write)
    {
        if (keep) {
            executed.push_back(write);
        }
        if (write.socket != 0 || write.reg != regVolume) {
            return;
        }
        if (write.value == static_cast<std::uint8_t>(matched) && matched < written) {
            // The tune's write number `matched`, made at cycle (matched + 1) * period.
            const double cycle = static_cast<double>(firstCycle + static_cast<std::int64_t>(matched) * period);
            const double error = audibleAt(write.hostNs) - presentationCycles() - cycle;
            if (write.hostNs >= firstErrorNs) {
                worstError = std::max(worstError, std::abs(error));
            }
            ++matched;
            lastVolume = write.value;
        } else if (write.value == lastVolume) {
            ++repeats;
        } else {
            ++strays;
        }
    }
    void clearErrors()
    {
        worstError = 0.0;
        firstErrorNs = static_cast<double>(now);
    }

    void open(const sidout::SchedulerConfig& config)
    {
        scheduler.configure(config);
        REQUIRE(device.open({true, true, false, false}) == DeviceResult::Ok);
        scheduler.deviceOpened(now);
    }
    void open()
    {
        sidout::SchedulerConfig config;
        config.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                          SocketChip::NotUsed};
        open(config);
    }

    // A tune starts at `cycle`: a new epoch, with the tune's writes from there.
    void begin(std::int64_t cycle)
    {
        anchorCycle = cycle;
        anchorNs = now;
        rendered = cycle;
        REQUIRE(writer.begin(static_cast<std::uint64_t>(cycle), format,
                             std::span<const RegisterImage>(images.data(), format.chips)));
        firstCycle = cycle + period;
        nextWrite = firstCycle;
        written = 0;
        matched = 0;
        lastVolume = images[0][regVolume];
    }

    void render()
    {
        const std::int64_t target = audible() + cyclesOf(leadNs);
        if (target <= rendered) {
            return;
        }
        while (period > 0 && nextWrite <= target) {
            if (!writer.write(0, static_cast<std::uint64_t>(nextWrite), regVolume,
                              static_cast<std::uint8_t>(written))) {
                streamFull = true;
                return;
            }
            ++written;
            nextWrite += period;
        }
        rendered = target;
        writer.clock(static_cast<std::uint64_t>(rendered));
    }

    void step(std::int64_t ns = tickNs)
    {
        now += ns;
        render();
        if (publish) {
            writer.publishClock(running, static_cast<std::uint64_t>(audible()), now);
        }
        scheduler.tick(now);
        device.advance();
    }
    void run(std::int64_t ns)
    {
        const std::int64_t until = now + ns;
        while (now < until) {
            step();
        }
    }

    // open, begin at cycle 100,000, a few ticks held, then running.
    void play(std::int64_t writePeriod = 0)
    {
        open();
        period = writePeriod;
        begin(100'000);
        run(10 * ms);
        setRunning(true);
    }

    const sidout::SchedulerStatus& status() const { return scheduler.status(); }

    std::int64_t firstCycle = 0;
};

std::unique_ptr<Rig> makeRig()
{
    return std::make_unique<Rig>();
}

// The writes the device took for one register of one socket, in order.
std::vector<std::uint8_t> valuesOf(const std::vector<DeviceOp>& ops, std::uint8_t socket,
                                   std::uint8_t reg)
{
    std::vector<std::uint8_t> values;
    for (const DeviceOp& op : ops) {
        if (op.write && op.socket == socket && op.reg == reg) {
            values.push_back(op.value);
        }
    }
    return values;
}

std::size_t writesIn(const std::vector<DeviceOp>& ops)
{
    return static_cast<std::size_t>(
        std::count_if(ops.begin(), ops.end(), [](const DeviceOp& op) { return op.write; }));
}

bool hasTestBit(const std::vector<DeviceOp>& ops)
{
    return std::any_of(ops.begin(), ops.end(), [](const DeviceOp& op) {
        return op.write && (op.reg == 0x04 || op.reg == 0x0B || op.reg == 0x12)
               && (op.value & 0x08) != 0;
    });
}

TEST_CASE("sidout: simulated device: executes on its own clock, eight packages at most, and aborts")
{
    std::int64_t now = 0;
    SimDevice device(now);
    std::vector<ExecutedWrite> executed;
    device.onWrite = [&](const ExecutedWrite& write) { executed.push_back(write); };
    const DeviceOp first = sidout::writeOp(1'000, 2, 0x18, 0x0F);
    CHECK(device.submit(std::span<const DeviceOp>(&first, 1)).result == DeviceResult::NotOpen);
    REQUIRE(device.open({}) == DeviceResult::Ok);

    // 0.1 % fast: 10,000 cycles take 9.99 ms.
    device.rateHz = 1'001'000.0;
    const std::array<DeviceOp, 2> ops = {sidout::writeOp(4'000, 2, 0x18, 0x0F),
                                         sidout::writeOp(6'000, 3, 0x04, 0x41)};
    CHECK(device.submit(ops) == sidout::SubmitResult{DeviceResult::Ok, 2});
    CHECK(device.hasUnsent());
    CHECK(device.sentCycles() == 0);
    now = 5 * ms;
    REQUIRE(device.flush() == DeviceResult::Ok);   // the unit was idle: it starts now
    CHECK(device.sentCycles() == 10'000);
    CHECK(device.position() == 0);
    CHECK(device.queueEmpty());                    // as of the status read before the send
    now = 10 * ms;
    device.advance();
    REQUIRE(executed.size() == 1);
    CHECK(executed[0].cycle == 4'000);
    CHECK(executed[0].socket == 2);
    CHECK(executed[0].hostNs == doctest::Approx(5e6 + 4'000 * 1e9 / 1'001'000.0));
    CHECK(device.executedNow() == doctest::Approx(5'005.0));
    now = 15 * ms;
    CHECK(device.inUnit() == 0);
    REQUIRE(executed.size() == 2);
    CHECK(executed[1].hostNs == doctest::Approx(5e6 + 10'000 * 1e9 / 1'001'000.0));
    const std::uint64_t serial = device.statusSerial();
    REQUIRE(device.poll() == DeviceResult::Ok);
    CHECK(device.statusSerial() == serial + 1);
    CHECK(device.position() == 10'000);

    // Eight packages and no more; the ninth waits and nothing of it is lost.
    const DeviceOp longDelay = sidout::delayOp(15'000);
    for (unsigned i = 0; i < SimDevice::pendingCap; ++i) {
        REQUIRE(device.submit(std::span<const DeviceOp>(&longDelay, 1)).accepted == 1);
        REQUIRE(device.flush() == DeviceResult::Ok);
    }
    CHECK(device.mostInUnit == SimDevice::pendingCap);
    REQUIRE(device.submit(std::span<const DeviceOp>(&first, 1)).accepted == 1);
    CHECK(device.flush() == DeviceResult::Busy);
    CHECK(device.submit(std::span<const DeviceOp>(&first, 1)) == sidout::SubmitResult{DeviceResult::Busy, 0});
    CHECK(device.busy == 2);
    now += 16 * ms;
    CHECK(device.flush() == DeviceResult::Ok);
    CHECK(device.position() == 10'000 + 15'000);   // the start of the package that runs
    CHECK_FALSE(device.queueEmpty());
    CHECK(device.idleStarts == 2);

    // An abort drops what hasn't run, and counts it as executed.
    REQUIRE(device.abort() == DeviceResult::Ok);
    CHECK(device.writesDropped == 1);
    CHECK(device.position() == device.sentCycles());
    CHECK(device.queueEmpty());
    now += 500 * ms;
    CHECK(device.inUnit() == 0);
    CHECK(executed.size() == 2);

    // A package closes by itself at 254 words.
    for (int i = 0; i < 200; ++i) {
        REQUIRE(device.submit(std::span<const DeviceOp>(&first, 1)).result == DeviceResult::Ok);
    }
    // Three words a write (`03 EF`, `E8 EE`, the write): 84 fit, so two packages went.
    CHECK(device.packagesSent == 10 + 2);
    CHECK(device.floorViolations == 0);
    const DeviceOp close = sidout::writeOp(4, 0, 0x00, 0);
    REQUIRE(device.submit(std::span<const DeviceOp>(&close, 1)).accepted == 1);
    REQUIRE(device.flush() == DeviceResult::Ok);
    CHECK(device.floorViolations == 1);
}

TEST_CASE("sidout: scheduler: nothing plays without a device, an epoch or a running clock")
{
    auto rig = makeRig();
    CHECK(rig->status().state == SchedulerState::NoDevice);
    rig->step();
    CHECK(rig->status().state == SchedulerState::NoDevice);
    CHECK(rig->device.packagesSent == 0);

    const std::uint32_t generation = rig->stream.generation();
    rig->open();
    // The device holds nothing of a tune: the render thread is asked for a Begin.
    CHECK(rig->stream.generation() == generation + 1);
    rig->run(20 * ms);
    CHECK(rig->status().state == SchedulerState::Idle);
    CHECK(rig->scheduler.nextWakeNs() == rig->now + sidout::schedulerIdleTickNs);

    rig->begin(100'000);
    rig->run(20 * ms);
    CHECK(rig->status().state == SchedulerState::Held);
    CHECK(rig->status().epoch == rig->writer.epoch());
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK(rig->scheduler.nextWakeNs() == rig->now + sidout::schedulerHeldTickNs);
    CHECK(rig->device.packagesSent == 0);
    CHECK(rig->status().primes == 0);
}

TEST_CASE("sidout: scheduler: priming: the throwaway delay, the restore with control last, the lead")
{
    auto rig = makeRig();
    rig->device.capture = true;
    rig->open();
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->step();

    CHECK(rig->status().primes == 1);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->scheduler.nextWakeNs() == rig->now + sidout::schedulerTickNs);
    const std::vector<DeviceOp>& ops = rig->device.ops;
    REQUIRE(ops.size() > 8);
    // `04 EE`: the first delay after idle may not count.
    CHECK(ops[0] == sidout::delayOp(sidout::primeDelayCycles));

    // The restore: only what differs from the reset chip, the frequencies always, and
    // the control register after everything else of its chip.
    std::vector<std::uint8_t> regs;
    for (const DeviceOp& op : ops) {
        if (op.write) {
            regs.push_back(op.reg);
        }
    }
    const auto at = [&](std::uint8_t reg) { return std::find(regs.begin(), regs.end(), reg); };
    CHECK(at(0x04) != regs.end());
    CHECK(at(0x04) > at(0x00));
    CHECK(at(0x04) > at(0x05));
    CHECK(at(0x04) > at(0x06));
    CHECK(at(0x04) > at(regVolume));
    CHECK(at(0x0B) == regs.end());  // voice 2's control is 0 in both
    CHECK(at(0x15) == regs.end());
    CHECK(valuesOf(ops, 0, 0x04) == std::vector<std::uint8_t>{0x41});
    CHECK(valuesOf(ops, 0, regVolume) == std::vector<std::uint8_t>{snapshotVolume});
    CHECK(valuesOf(ops, 1, 0x04).empty());  // socket 2 has no chip of this tune

    // Nothing of the tune is due for P; the queue is filled D ahead, in packages of 15 ms.
    rig->device.advance();
    CHECK(rig->device.idleStarts == 1);
    CHECK(rig->device.longestPackage <= 15'000);
    CHECK(rig->device.packagesSent >= 6);
    CHECK(rig->status().queuedCycles > 85'000);
    CHECK(rig->status().queuedCycles < 103'000);
}

TEST_CASE("sidout: scheduler: the filler keeps the device's timeline running through silence")
{
    auto rig = makeRig();
    rig->play();
    rig->step();
    const double before = rig->device.executedNow();
    rig->run(2'000 * ms);
    const double after = rig->device.executedNow();

    // No write for two seconds, and the unit never ran empty.
    CHECK(rig->device.idleStarts == 1);
    CHECK(rig->status().underruns == 0);
    CHECK(after - before == doctest::Approx(2'000'000.0).epsilon(0.0001));
    CHECK(rig->device.mostInUnit <= SimDevice::pendingCap);
    CHECK(rig->device.longestPackage <= 15'000 + 8);
    CHECK(rig->device.floorViolations == 0);
    // D, less what is still in the open package.
    CHECK(rig->status().queuedCycles > 80'000);
    CHECK(rig->status().queuedCycles < 103'000);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(std::abs(rig->status().driftCycles) <= 2);
    CHECK(rig->status().trimCycles == 0);
}

TEST_CASE("sidout: scheduler: every write lands at audible + P")
{
    for (const bool ntsc : {false, true}) {
        CAPTURE(ntsc);
        auto rig = makeRig();
        if (ntsc) {
            rig->c64Hz = ntscHz;
            rig->format.clockMilliHz = 1'022'727'143;
        }
        rig->play(197);
        rig->run(3'000 * ms);

        CHECK_FALSE(rig->streamFull);
        // Everything up to audible - P has run, in order, once.
        const auto due = static_cast<std::uint64_t>(
            (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 197 + 1);
        CHECK(rig->matched >= due - 1);
        CHECK(rig->matched <= due + 1);
        CHECK(rig->strays == 0);
        CHECK(rig->repeats == 1);  // the restore's $18
        // To a few cycles: rounding, and the write gap of the restore long before.
        CHECK(rig->worstError <= landTolerance);
        CHECK(rig->status().lateWrites == 0);
        CHECK(rig->status().underruns == 0);
        CHECK(rig->status().droppedRecords == 0);
        CHECK(rig->device.floorViolations == 0);
        CHECK(rig->device.mostInUnit <= SimDevice::pendingCap);
        CHECK(rig->status().backlog < 3'000);
    }
}

TEST_CASE("sidout: scheduler: the rendered bound holds the release back")
{
    auto rig = makeRig();
    // The emulation is only 50 ms ahead: less than D - P.
    rig->leadNs = 50 * ms;
    rig->play(197);
    rig->run(1'000 * ms);

    // The queue is what was rendered: 50 ms + P, less the open package.
    CHECK(rig->status().queuedCycles <= 82'000);
    CHECK(rig->status().queuedCycles > 60'000);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->strays == 0);
}

TEST_CASE("sidout: scheduler: pause aborts and silences at once; resume restores and sends again")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(500 * ms);
    CHECK(rig->device.aborts == 0);
    const std::uint64_t matchedBefore = rig->matched;

    // Pause: running goes false, the audible clock stands.
    rig->setRunning(false);
    rig->device.capture = true;
    rig->step();
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().aborts == 1);
    CHECK(rig->status().silences == 1);
    CHECK(rig->status().state == SchedulerState::Held);
    CHECK(rig->device.writesDropped > 0);

    // The silence, for the one socket that sounded: the envelope first, then the gate
    // bit alone, 40,000 cycles, frequency and control to 0. $18 is left alone.
    const std::vector<DeviceOp> silence = rig->device.ops;
    CHECK(writesIn(silence) == sidout::silenceWritesPerSocket);
    CHECK(valuesOf(silence, 0, 0x04) == std::vector<std::uint8_t>{0x40, 0x00});
    CHECK(valuesOf(silence, 0, 0x05) == std::vector<std::uint8_t>{0x00});
    CHECK(valuesOf(silence, 0, regVolume).empty());
    CHECK(valuesOf(silence, 1, 0x04).empty());
    CHECK(sidout::totalDelay(silence) >= sidout::silenceSettleCycles);

    rig->run(300 * ms);
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().silences == 1);
    CHECK(rig->matched <= matchedBefore + 12);  // what ran before the abort was seen
    CHECK(rig->device.inUnit() == 0);
    CHECK(rig->status().state == SchedulerState::Held);

    // Resume.
    rig->device.ops.clear();
    rig->setRunning(true);
    rig->step();
    CHECK(rig->status().primes == 2);
    CHECK(rig->status().state == SchedulerState::Playing);
    const std::vector<DeviceOp>& ops = rig->device.ops;
    CHECK(ops[0] == sidout::delayOp(sidout::primeDelayCycles));
    // After an abort nothing is taken for known: the whole image goes out again, the
    // gate last.
    CHECK(valuesOf(ops, 0, 0x04).front() == 0x41);
    CHECK(valuesOf(ops, 0, 0x06).front() == 0xA0);
    CHECK(valuesOf(ops, 0, 0x17).front() == 0x01);

    rig->run(10 * ms);
    rig->clearErrors();
    rig->run(500 * ms);
    // What the abort dropped was sent again: every write of the tune ran, in order, and
    // none twice; the restore repeated the last one once.
    CHECK(rig->strays == 0);
    CHECK(rig->repeats == 2);
    const auto due = static_cast<std::uint64_t>(
        (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 197 + 1);
    CHECK(rig->matched >= due - 1);
    CHECK(rig->matched <= due + 1);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->status().resets == 0);
    CHECK(rig->device.floorViolations == 0);
}

TEST_CASE("sidout: scheduler: a resume while the silence still runs starts behind it")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    rig->setRunning(false);
    rig->step();
    rig->run(8 * ms);
    // 10 ms after the pause: about 30 ms of the silence are still to run.
    rig->setRunning(true);
    rig->step();
    CHECK(rig->status().state == SchedulerState::Starting);
    CHECK(rig->device.aborts == 1);
    rig->run(100 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    // Records that were due before the silence ended went out with the write gap alone.
    CHECK(rig->status().lateWrites > 0);
    CHECK(rig->strays == 0);
    rig->clearErrors();
    rig->run(300 * ms);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->status().underruns == 0);
}

TEST_CASE("sidout: scheduler: the reckoning starts after the time an abort took")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    // On a 4U the abort block and its poll take 6-12 ms inside the tick; the silence
    // behind it starts that much later than the tick's clock says.
    rig->device.abortTook = 10'000;
    rig->setRunning(false);
    rig->step();
    const std::uint64_t queued = rig->status().queuedCycles;
    CHECK(queued > sidout::silenceSettleCycles);
    rig->run(8 * ms);
    CHECK(rig->status().queuedCycles == queued);
    rig->run(10 * ms);
    CHECK(rig->status().queuedCycles < queued - 6'000);
    CHECK(rig->status().queuedCycles > queued - 10'500);
}

TEST_CASE("sidout: scheduler: a restart in the tick of its abort allows for the time the abort took")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    // The abort takes 25 ms of real time inside the tick that sees the new Begin, and
    // the silence and the new timeline go out behind it in that same tick.
    rig->device.abortTook = 25'000;
    rig->device.spend = [&](std::int64_t us) { rig->now += us * 1'000; };
    rig->begin(9'000'000);
    rig->step();
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().state == SchedulerState::Starting);
    rig->strays = 0;
    rig->run(150 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    // On time at once: not 25 ms behind, with the drift trim taking ten seconds over it.
    rig->clearErrors();
    rig->run(300 * ms);
    CHECK(rig->strays == 0);
    CHECK(rig->worstError <= landTolerance);
    CHECK(std::llabs(rig->status().trimCycles) < 100);
    CHECK(rig->status().underruns == 0);
}

TEST_CASE("sidout: scheduler: the open drops what the stream held, and asks for a Begin")
{
    auto rig = makeRig();
    // A tune that played before the unit was there: its Begin and writes wait in the ring.
    rig->period = 197;
    rig->begin(100'000);
    rig->setRunning(true);
    rig->now += 5 * ms;
    rig->render();
    CHECK_FALSE(rig->writer.beginOwed());
    rig->open();
    CHECK(rig->writer.beginOwed());
    CHECK(rig->stream.sizeApprox() == 0);
    rig->run(20 * ms);
    // Nothing started from the old Begin: one start, when the Begin asked for arrives.
    CHECK(rig->status().state == SchedulerState::Idle);
    CHECK(rig->status().primes == 0);
    CHECK(rig->device.aborts == 0);
    rig->begin(rig->audible());
    rig->run(200 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().primes == 1);
    CHECK(rig->device.aborts == 0);
}

TEST_CASE("sidout: scheduler: a seek is silence, a new Begin with its snapshot, and no reset")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);

    // The hold, then the Begin at the target.
    rig->setRunning(false);
    rig->step();
    rig->device.capture = true;
    rig->images[0][0x04] = 0x21;
    rig->images[0][0x01] = 0x30;
    rig->images[0][regVolume] = 0x0C;
    const std::uint64_t droppedBefore = rig->status().droppedRecords;
    rig->begin(50'000'000);
    rig->run(60 * ms);
    CHECK(rig->status().epoch == rig->writer.epoch());
    CHECK(rig->status().state == SchedulerState::Held);

    rig->device.ops.clear();
    rig->setRunning(true);
    rig->step();
    CHECK(rig->status().primes == 2);
    CHECK(valuesOf(rig->device.ops, 0, 0x04).front() == 0x21);
    CHECK(valuesOf(rig->device.ops, 0, regVolume).front() == 0x0C);
    rig->run(20 * ms);
    rig->clearErrors();
    rig->run(300 * ms);
    CHECK(rig->status().resets == 0);
    CHECK_FALSE(hasTestBit(rig->device.ops));
    CHECK(rig->status().droppedRecords == droppedBefore);
    CHECK(rig->strays == 0);
    CHECK(rig->matched > 1'000);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->device.aborts == 1);
}

TEST_CASE("sidout: scheduler: a Begin while playing stops the old epoch first")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(200 * ms);
    // No hold in between: the Begin itself is the sign.
    rig->begin(9'000'000);
    rig->step();
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().epoch == rig->writer.epoch());
    // What the old tune still played in the tick before the Begin was seen.
    rig->strays = 0;
    rig->run(200 * ms);
    rig->clearErrors();
    rig->run(200 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->strays == 0);
    CHECK(rig->worstError <= landTolerance);
}

TEST_CASE("sidout: scheduler: stop is silence and one reset")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(400 * ms);

    // Stop: the hold, the Stop marker, and the worker asks for the reset.
    rig->period = 0;
    rig->setRunning(false);
    rig->device.capture = true;
    REQUIRE(rig->writer.stop());
    rig->stream.requestReset();
    rig->step();
    CHECK(rig->status().state == SchedulerState::Idle);
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().silences == 1);
    CHECK(rig->status().resets == 1);
    CHECK(rig->status().backlog == 0);

    // The reset went behind the silence and brought none of its own: per socket 15
    // writes, and the first socket's 18 of the silence. Socket 2 never sounded, so the
    // image says it is silent.
    const std::vector<DeviceOp> ops = rig->device.ops;
    CHECK(writesIn(ops) == sidout::silenceWritesPerSocket + 2 * sidout::resetWritesPerSocket);
    CHECK(sidout::totalDelay(ops) < 2 * sidout::silenceSettleCycles);
    CHECK(hasTestBit(ops));
    CHECK(valuesOf(ops, 0, 0x04).back() == 0x00);
    CHECK(valuesOf(ops, 0, regVolume).empty());

    // More requests while the chips are reset and untouched do nothing.
    rig->stream.requestReset();
    rig->run(100 * ms);
    rig->stream.requestReset();
    rig->run(400 * ms);
    CHECK(rig->status().resets == 1);
    CHECK(rig->status().resetsSkipped == 2);
    CHECK(rig->device.ops.size() == ops.size());
    CHECK(rig->device.inUnit() == 0);
    CHECK(rig->scheduler.nextWakeNs() == rig->now + sidout::schedulerIdleTickNs);
}

TEST_CASE("sidout: scheduler: the open sequence's reset covers the first tune start")
{
    auto rig = makeRig();
    rig->open();
    rig->stream.requestReset();
    rig->begin(100'000);
    rig->run(20 * ms);
    CHECK(rig->status().resets == 0);
    CHECK(rig->status().resetsSkipped == 1);
    CHECK(rig->device.packagesSent == 0);
}

TEST_CASE("sidout: scheduler: one reset per 250 ms, and a start takes a waiting request")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(100 * ms);
    // First subtune change: 110 ms after the open's reset, so it waits.
    rig->setRunning(false);
    rig->stream.requestReset();
    rig->run(100 * ms);
    CHECK(rig->status().resets == 0);
    rig->run(100 * ms);
    CHECK(rig->status().resets == 1);

    // The next tune plays for 60 ms, then another change: inside the interval.
    rig->begin(5'000'000);
    rig->run(20 * ms);
    rig->setRunning(true);
    rig->run(60 * ms);
    rig->setRunning(false);
    rig->stream.requestReset();
    rig->run(20 * ms);
    CHECK(rig->status().resets == 1);
    // The tune starts before the interval is over: the request goes with it, so that the
    // start isn't held up.
    rig->begin(9'000'000);
    rig->run(20 * ms);
    rig->setRunning(true);
    rig->run(400 * ms);
    CHECK(rig->status().resets == 1);
    CHECK(rig->status().resetsSkipped == 1);
    CHECK(rig->status().state == SchedulerState::Playing);
}

TEST_CASE("sidout: scheduler: a reset still in flight when the tune starts finishes first")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(400 * ms);
    rig->setRunning(false);
    rig->stream.requestReset();
    rig->step();
    CHECK(rig->status().resets == 1);
    // The load took 10 ms: the silence's 40 ms are mostly still to run.
    rig->begin(7'000'000);
    rig->run(10 * ms);
    rig->keep = true;
    rig->setRunning(true);
    rig->step();
    CHECK(rig->status().state == SchedulerState::Starting);
    CHECK(rig->device.aborts == 1);  // nothing more was aborted
    rig->run(200 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);

    // On the device: the reset's last write (control 0 with the test bit gone) before the
    // restore's first.
    const auto testBit = std::find_if(rig->executed.begin(), rig->executed.end(),
                                      [](const ExecutedWrite& w) { return w.reg == 0x04 && w.value == 0x08; });
    const auto gate = std::find_if(rig->executed.begin(), rig->executed.end(),
                                   [](const ExecutedWrite& w) { return w.reg == 0x04 && w.value == 0x41; });
    REQUIRE(testBit != rig->executed.end());
    REQUIRE(gate != rig->executed.end());
    CHECK(testBit < gate);
    CHECK(rig->strays == 0);
    rig->clearErrors();
    rig->run(200 * ms);
    CHECK(rig->worstError <= landTolerance);
}

TEST_CASE("sidout: scheduler: End plays up to its cycle, then silence; a Sync revokes it")
{
    auto rig = makeRig();
    rig->keep = true;
    rig->play(197);
    rig->run(300 * ms);

    // The tune ends 120 ms on from what is audible now: past what is queued (D - P), and
    // the emulation has rendered past it.
    const std::int64_t endCycle = rig->audible() + rig->cyclesOf(120 * ms);
    REQUIRE(rig->writer.end(static_cast<std::uint64_t>(endCycle)));
    rig->run(60 * ms);
    CHECK(rig->status().state == SchedulerState::Ending);
    CHECK(rig->status().silences == 1);
    CHECK(rig->device.aborts == 0);
    rig->run(200 * ms);
    CHECK(rig->status().state == SchedulerState::Ended);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->scheduler.nextWakeNs() == rig->now + sidout::schedulerHeldTickNs);

    // Every write up to the end ran, none after it, and then the silence.
    const auto last = static_cast<std::uint64_t>((endCycle - rig->firstCycle) / 197 + 1);
    CHECK(rig->matched == last);
    CHECK(rig->strays == 0);
    CHECK(rig->worstError <= landTolerance);
    REQUIRE(rig->executed.size() > 4);
    CHECK(rig->executed.back().reg == 0x12);  // the silence's last write: control 0
    CHECK(rig->executed.back().value == 0x00);
    // The silence began where the tune ended: at audible = end + P.
    const auto firstSilence =
        std::find_if(rig->executed.begin(), rig->executed.end(),
                     [](const ExecutedWrite& w) { return w.reg == 0x05 && w.value == 0x00; });
    REQUIRE(firstSilence != rig->executed.end());
    const double silenceCycle = rig->audibleAt(firstSilence->hostNs) - rig->presentationCycles();
    CHECK(std::abs(silenceCycle - static_cast<double>(endCycle)) <= 16.0);

    // The end is revoked: the registers as they are, in the same epoch.
    const std::uint64_t primes = rig->status().primes;
    rig->images[0][regVolume] = static_cast<std::uint8_t>(rig->written - 1);
    REQUIRE(rig->writer.sync(static_cast<std::uint64_t>(rig->rendered), rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->executed.clear();
    rig->step();
    CHECK(rig->status().primes == primes + 1);
    CHECK(rig->status().state == SchedulerState::Playing);
    rig->run(300 * ms);
    // The silenced registers were restored, the gate among them, and the tune went on.
    const auto gate = std::find_if(rig->executed.begin(), rig->executed.end(),
                                   [](const ExecutedWrite& w) { return w.reg == 0x04 && w.value == 0x41; });
    CHECK(gate != rig->executed.end());
    CHECK(rig->matched > last + 1'000);
    CHECK(rig->status().resets == 0);
}

TEST_CASE("sidout: scheduler: an End revoked before the device gets there changes nothing")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    const std::int64_t endCycle = rig->audible() + rig->cyclesOf(140 * ms);
    REQUIRE(rig->writer.end(static_cast<std::uint64_t>(endCycle)));
    rig->run(10 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    // The same registers the records add up to: the Sync writes nothing.
    rig->images[0][regVolume] = static_cast<std::uint8_t>(rig->written - 1);
    REQUIRE(rig->writer.sync(static_cast<std::uint64_t>(rig->rendered), rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->run(500 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().silences == 0);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->status().primes == 1);
    CHECK(rig->strays == 0);
    CHECK(rig->repeats == 1);
    CHECK(rig->worstError <= landTolerance);
}

TEST_CASE("sidout: scheduler: a Sync with the same format writes only what differs")
{
    auto rig = makeRig();
    rig->keep = true;
    rig->play();
    rig->run(200 * ms);
    rig->executed.clear();

    // After an overflow: one register isn't what the scheduler thinks.
    rig->images[0][0x16] = 0x77;
    const std::int64_t cycle = rig->rendered;
    REQUIRE(rig->writer.sync(static_cast<std::uint64_t>(cycle), rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->run(300 * ms);
    REQUIRE(rig->executed.size() == 1);
    CHECK(rig->executed[0].reg == 0x16);
    CHECK(rig->executed[0].value == 0x77);
    // At the snapshot's cycle, like any write.
    const double landed = rig->audibleAt(rig->executed[0].hostNs) - rig->presentationCycles();
    CHECK(std::abs(landed - static_cast<double>(cycle)) <= 4.0);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->status().primes == 1);
}

TEST_CASE("sidout: scheduler: a Sync with another model plans the sockets again, without a reset")
{
    auto rig = makeRig();
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos8580, SocketChip::NotUsed,
                      SocketChip::NotUsed};
    rig->open(config);
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(200 * ms);
    CHECK(rig->status().plan.sockets[0] == 0);

    // The engine switch brought an 8580.
    rig->device.capture = true;
    rig->format.models[0] = SidModel::Mos8580;
    REQUIRE(rig->writer.sync(static_cast<std::uint64_t>(rig->rendered), rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->run(300 * ms);
    CHECK(rig->status().plan.sockets[0] == 1);
    CHECK_FALSE(rig->status().plan.anyMismatch());
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().resets == 0);
    CHECK_FALSE(hasTestBit(rig->device.ops));
    // The socket it left was silenced; the new one got the whole snapshot.
    CHECK(valuesOf(rig->device.ops, 0, 0x04) == std::vector<std::uint8_t>{0x40, 0x00});
    CHECK(valuesOf(rig->device.ops, 1, 0x04) == std::vector<std::uint8_t>{0x41});
    CHECK(valuesOf(rig->device.ops, 1, regVolume) == std::vector<std::uint8_t>{snapshotVolume});
}

// A UPlay (#304): two sockets, one connected at a time by a relay switch that takes the
// unit's time and leaves the chip reset.
std::vector<std::uint8_t> connectsOf(const std::vector<DeviceOp>& ops)
{
    std::vector<std::uint8_t> sockets;
    for (const DeviceOp& op : ops) {
        if (op.control && op.reg == SimDevice::connectCommand) {
            sockets.push_back(op.value);
        }
    }
    return sockets;
}

TEST_CASE("sidout: scheduler: a unit that sounds one socket at a time switches only when the plan moves")
{
    auto rig = makeRig();
    rig->device.sockets = 2;
    rig->device.live = 1;
    rig->device.capture = true;
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos8580, SocketChip::NotUsed,
                      SocketChip::NotUsed};
    rig->open(config);
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(500 * ms);
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK(connectsOf(rig->device.ops) == std::vector<std::uint8_t>{0});
    CHECK(rig->status().switches == 1);
    CHECK(rig->status().state == SchedulerState::Playing);
    // The tune is heard after the switch: its snapshot went to the reset chip.
    CHECK(valuesOf(rig->device.ops, 0, regVolume).back() != 0);

    // Another tune on the same socket: no switch.
    rig->device.ops.clear();
    rig->begin(static_cast<std::uint64_t>(rig->rendered));
    rig->run(300 * ms);
    CHECK(connectsOf(rig->device.ops).empty());

    // The engine switch brought an 8580: the relay moves, and socket 0, which isn't
    // connected any more, gets nothing after the switch.
    rig->device.ops.clear();
    rig->format.models[0] = SidModel::Mos8580;
    REQUIRE(rig->writer.sync(static_cast<std::uint64_t>(rig->rendered), rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->run(600 * ms);
    CHECK(rig->status().plan.sockets[0] == 1);
    CHECK(connectsOf(rig->device.ops) == std::vector<std::uint8_t>{1});
    CHECK(rig->status().switches == 2);
    const auto at = std::find_if(rig->device.ops.begin(), rig->device.ops.end(),
                                 [](const DeviceOp& op) { return op.control; });
    REQUIRE(at != rig->device.ops.end());
    CHECK(std::none_of(at, rig->device.ops.end(),
                       [](const DeviceOp& op) { return op.write && !op.control && op.socket == 0; }));
    CHECK(valuesOf(rig->device.ops, 1, regVolume).back() == snapshotVolume);
    CHECK(rig->status().state == SchedulerState::Playing);
}

TEST_CASE("sidout: scheduler: a 2SID tune on a unit that sounds one SID at a time plays nothing")
{
    auto rig = makeRig();
    rig->device.sockets = 2;
    rig->device.live = 1;
    rig->device.capture = true;
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                      SocketChip::NotUsed};
    rig->open(config);
    rig->format.chips = 2;
    rig->format.models[1] = SidModel::Mos6581;
    rig->images[1] = snapshotImage();
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(300 * ms);
    CHECK(rig->status().plan.tooMany);
    CHECK_FALSE(rig->status().plan.plays());
    CHECK(rig->status().plan.dropped == 2);
    CHECK(connectsOf(rig->device.ops).empty());
    CHECK(valuesOf(rig->device.ops, 0, regVolume).empty());
    CHECK(valuesOf(rig->device.ops, 1, regVolume).empty());
}

// #315: the SIDs chosen for a tune, by the tag and subtune its Begin carries.
TEST_CASE("sidout: scheduler: a tune plays on the SID chosen for it from its first note")
{
    auto rig = makeRig();
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::Mos6581,
                      SocketChip::Mos8580};
    // Commando's subtune 1 on the 8580 in socket 4; the whole of it on socket 3 otherwise.
    config.choices = {{77, 1, {3, sidout::noSocket, sidout::noSocket}},
                      {77, 0, {2, sidout::noSocket, sidout::noSocket}}};
    rig->open(config);
    rig->format.tune = 77;
    rig->format.subtune = 1;
    rig->begin(100'000);
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 3);
    CHECK(rig->status().plan.chosen[0]);
    // The other model, as chosen: no mismatch.
    CHECK_FALSE(rig->status().plan.anyMismatch());
    CHECK_FALSE(rig->status().plan.playOn);

    rig->format.subtune = 2;
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 2);

    // Another tune: the automatic plan.
    rig->format.tune = 78;
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK_FALSE(rig->status().plan.chosen[0]);

    // The on-the-fly "Play on" goes before a tune's choice.
    rig->format.tune = 77;
    config.playOn = 2;
    rig->scheduler.configure(config);
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 1);
    CHECK(rig->status().plan.playOn);

    // A choice made for the playing tune moves it at once: the scheduler asks for a
    // Begin, which the player answers.
    config.playOn = 0;
    config.choices = {{77, 0, {1, sidout::noSocket, sidout::noSocket}}};
    rig->scheduler.configure(config);
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 1);
    const std::uint32_t asked = rig->stream.generation();
    config.choices = {{77, 0, {0, sidout::noSocket, sidout::noSocket}}};
    rig->scheduler.configure(config);
    CHECK(rig->stream.generation() == asked + 1);
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 0);
}

TEST_CASE("sidout: scheduler: a tune whose SIDs are on another unit plays nothing here (#315, part 2)")
{
    auto rig = makeRig();
    rig->device.capture = true;
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos8580, SocketChip::NotUsed, SocketChip::NotUsed};
    config.choices = {{77, 0, {sidout::noSocket, sidout::noSocket, sidout::noSocket}, "unit-b"}};
    config.defaultUnits[1][0] = "unit-c";  // 8580 tunes
    rig->open(config);
    rig->format.tune = 77;
    rig->format.subtune = 1;
    rig->begin(100'000);
    rig->run(10 * ms);
    CHECK(rig->status().plan.elsewhere == "unit-b");
    CHECK_FALSE(rig->status().plan.plays());
    CHECK(valuesOf(rig->device.ops, 0, regVolume).empty());

    // No choice: a 6581 tune plays here, an 8580 tune on its default's unit.
    rig->format.tune = 78;
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.elsewhere.empty());
    CHECK(rig->status().plan.sockets[0] == 0);
    rig->format.models[0] = SidModel::Mos8580;
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.elsewhere == "unit-c");

    // Every tune with no choice goes to the automatic unit; "Play on" keeps them all here.
    config.defaultUnits = {};
    config.automaticUnit = "unit-a";
    rig->scheduler.configure(config);
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.elsewhere == "unit-a");
    config.playOn = 2;
    rig->scheduler.configure(config);
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.elsewhere.empty());
    CHECK(rig->status().plan.sockets[0] == 1);
}

TEST_CASE("sidout: scheduler: a 2SID tune's chosen SIDs, whatever their models")
{
    auto rig = makeRig();
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::Mos8580,
                      SocketChip::Mos8580};
    config.choices = {{5, 0, {2, 0, sidout::noSocket}}};
    rig->open(config);
    rig->format.chips = 2;
    rig->format.models[1] = SidModel::Mos6581;
    rig->images[1] = snapshotImage();
    rig->format.tune = 5;
    rig->format.subtune = 1;
    rig->begin(100'000);
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 2);
    CHECK(rig->status().plan.sockets[1] == 0);
    CHECK(rig->status().plan.chosen[1]);
    CHECK_FALSE(rig->status().plan.anyMismatch());

    // SID 2 not chosen: the plan's own choice for it.
    config.choices = {{5, 0, {3, sidout::noSocket, sidout::noSocket}}};
    rig->scheduler.configure(config);
    rig->begin(static_cast<std::int64_t>(rig->rendered));
    rig->run(10 * ms);
    CHECK(rig->status().plan.sockets[0] == 3);
    CHECK(rig->status().plan.sockets[1] != sidout::noSocket);
    CHECK(rig->status().plan.sockets[1] != 3);
}

TEST_CASE("sidout: scheduler: records before any Begin, and of an epoch whose Begin was lost")
{
    auto rig = makeRig();
    rig->open();
    // Epoch 0.
    REQUIRE(rig->writer.write(0, 10, regVolume, 1));
    REQUIRE(rig->writer.clock(20));
    rig->step();
    CHECK(rig->status().droppedRecords == 1);
    CHECK(rig->status().state == SchedulerState::Idle);

    rig->period = 197;
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(200 * ms);
    const std::uint32_t firstEpoch = rig->writer.epoch();
    CHECK(rig->status().epoch == firstEpoch);

    // The ring fills up while nobody drains it, to its last slot, and then a tune starts:
    // the epoch changes, the marker finds no room.
    rig->setRunning(false);
    rig->period = 0;
    std::uint64_t cycle = static_cast<std::uint64_t>(rig->rendered);
    while (rig->writer.write(0, ++cycle, 0x16, 1)) {
    }
    while (rig->writer.end(cycle)) {
    }
    CHECK_FALSE(rig->writer.begin(1'000'000, rig->format,
                                  std::span<const RegisterImage>(rig->images.data(), 1)));
    CHECK(rig->writer.epoch() != firstEpoch);
    CHECK(rig->writer.beginOwed());
    const std::uint32_t lostEpoch = rig->writer.epoch();

    // The clock already carries the new epoch: the old tune is no longer played.
    rig->anchorCycle = 1'000'000;
    rig->anchorNs = rig->now;
    rig->rendered = 1'000'000;
    rig->running = true;
    rig->step();
    CHECK(rig->status().epoch == firstEpoch);
    CHECK_FALSE(rig->status().running);
    CHECK(rig->status().state == SchedulerState::Held);
    CHECK(rig->device.aborts == 1);

    // Its records without its Begin are dropped.
    const std::uint64_t dropped = rig->status().droppedRecords;
    REQUIRE(rig->writer.write(0, 1'000'100, regVolume, 9));
    rig->step();
    CHECK(rig->status().droppedRecords == dropped + 1);
    CHECK(rig->status().epoch == firstEpoch);

    // A Sync of that epoch is as good as its Begin.
    rig->device.capture = true;
    rig->images[0][regVolume] = 0x0A;
    REQUIRE(rig->writer.sync(1'000'200, rig->format,
                             std::span<const RegisterImage>(rig->images.data(), 1)));
    rig->step();
    CHECK(rig->status().epoch == lostEpoch);
    CHECK(rig->status().running);
    rig->run(60 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(valuesOf(rig->device.ops, 0, regVolume).front() == 0x0A);
}

TEST_CASE("sidout: scheduler: a marker split across two drains is read whole")
{
    auto rig = makeRig();
    rig->open();
    rig->begin(100'000);
    rig->step();
    // 1,010 records, then a 26-record marker: the scheduler takes 1,024 at a time.
    for (std::uint64_t i = 0; i < 1'010; ++i) {
        REQUIRE(rig->writer.write(0, 100'001 + i, 0x15, static_cast<std::uint8_t>(i)));
    }
    rig->images[0][0x04] = 0x11;
    rig->images[0][regVolume] = 0x05;
    rig->begin(3'000'000);
    rig->device.capture = true;
    rig->run(10 * ms);
    CHECK(rig->status().epoch == rig->writer.epoch());
    CHECK(rig->status().droppedRecords == 0);
    CHECK(rig->status().backlog == 0);
    rig->setRunning(true);
    rig->step();
    CHECK(rig->status().state == SchedulerState::Playing);
    // The second Begin's snapshot, entire.
    CHECK(valuesOf(rig->device.ops, 0, 0x04) == std::vector<std::uint8_t>{0x11});
    CHECK(valuesOf(rig->device.ops, 0, regVolume) == std::vector<std::uint8_t>{0x05});
    CHECK(valuesOf(rig->device.ops, 0, 0x06) == std::vector<std::uint8_t>{0xA0});
    CHECK(valuesOf(rig->device.ops, 0, 0x15).empty());
}

TEST_CASE("sidout: scheduler: a stale clock is silence, and playback returns with the clock")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);

    // The render thread stops publishing, with `running` still set.
    rig->publish = false;
    rig->run(48 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->device.aborts == 0);
    rig->run(6 * ms);
    CHECK(rig->status().staleClock);
    CHECK(rig->status().state == SchedulerState::Held);
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().silences == 1);

    rig->run(100 * ms);
    rig->publish = true;
    rig->step();
    CHECK_FALSE(rig->status().staleClock);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().primes == 2);
    rig->run(20 * ms);
    rig->clearErrors();
    rig->run(300 * ms);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->strays == 0);
}

TEST_CASE("sidout: scheduler: the audible clock is carried on by 20 ms at most")
{
    auto rig = makeRig();
    rig->play();
    rig->run(300 * ms);
    const std::uint64_t queued = rig->status().queuedCycles;
    // 40 ms without a clock: the release bound moves for 20 ms, then stands, while the
    // device plays on.
    rig->publish = false;
    rig->run(40 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().queuedCycles < queued - 15'000);
    CHECK(rig->status().queuedCycles > queued - 25'000);
}

TEST_CASE("sidout: scheduler: a busy device loses nothing")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);

    // The unit takes no package for 60 ms: the ops wait, the records wait.
    rig->device.holdBusy = true;
    rig->run(60 * ms);
    CHECK(rig->status().busy > 0);
    CHECK(rig->status().unsentOps > 0);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().underruns == 0);
    rig->device.holdBusy = false;
    rig->run(300 * ms);
    CHECK(rig->status().unsentOps == 0);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->status().lateWrites == 0);
    CHECK(rig->strays == 0);
    CHECK(rig->worstError <= landTolerance);
    const auto due = static_cast<std::uint64_t>(
        (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 197 + 1);
    CHECK(rig->matched >= due - 1);
    CHECK(rig->device.mostInUnit <= SimDevice::pendingCap);
}

TEST_CASE("sidout: scheduler: a unit that takes nothing for a second is aborted and primed again (#423)")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    const std::uint64_t aborts = rig->device.aborts;
    const std::uint64_t primes = rig->status().primes;

    // Every send refused, as the 4U's were at pkgCount 0xFFFF: not yet at 900 ms...
    rig->device.holdBusy = true;
    rig->run(900 * ms);
    CHECK(rig->status().stuckRestarts == 0);
    CHECK(rig->device.aborts == aborts);
    // ...and at a second, what a pause and play would do.
    rig->run(200 * ms);
    CHECK(rig->status().stuckRestarts == 1);
    CHECK(rig->device.aborts == aborts + 1);
    CHECK(rig->status().primes > primes);
    CHECK(rig->status().state != SchedulerState::NoDevice);

    // Taking packages again, it plays on: writes go out, none late from here, no restart.
    rig->device.holdBusy = false;
    rig->run(300 * ms);
    const std::uint64_t writes = rig->status().writesSent;
    const std::uint64_t late = rig->status().lateWrites;
    const std::uint64_t underruns = rig->status().underruns; // the unit ran dry while refusing
    rig->run(2000 * ms);
    CHECK(rig->status().writesSent > writes + 500);
    CHECK(rig->status().lateWrites == late);
    CHECK(rig->status().stuckRestarts == 1);
    CHECK(rig->status().underruns == underruns);
    CHECK(rig->status().state == SchedulerState::Playing);
}

TEST_CASE("sidout: scheduler: a busy device for less than a second isn't restarted")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);
    // Busy now and then, as a full unit is: sends go out in between.
    for (int i = 0; i < 20; ++i) {
        rig->device.holdBusy = true;
        rig->run(60 * ms);
        rig->device.holdBusy = false;
        rig->run(40 * ms);
    }
    CHECK(rig->status().stuckRestarts == 0);
}

TEST_CASE("sidout: scheduler: an underrun is counted and the timeline primed again")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(300 * ms);

    // The service thread is kept off the CPU for 250 ms: the unit runs empty after D.
    rig->step(250 * ms);
    CHECK(rig->status().underruns == 1);
    CHECK(rig->status().primes == 2);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->device.idleStarts == 2);
    rig->run(20 * ms);
    // What was due in the gap went out late, in order.
    CHECK(rig->status().lateWrites > 0);
    CHECK(rig->strays == 0);
    rig->clearErrors();
    rig->run(500 * ms);
    CHECK(rig->status().underruns == 1);
    CHECK(rig->worstError <= landTolerance);
    const auto due = static_cast<std::uint64_t>(
        (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 197 + 1);
    CHECK(rig->matched >= due - 1);
    CHECK(rig->matched <= due + 1);
}

TEST_CASE("sidout: scheduler: ten minutes on a unit 560 ppm fast: the trim holds the device at audible - P")
{
    auto rig = makeRig();
    // As measured on the user's unit, against a calibration that says 1 MHz exactly.
    rig->device.rateHz = 1'000'560.0;
    rig->play(19'701);
    rig->run(2'000 * ms);
    rig->clearErrors();
    double worstDrift = 0.0;
    for (int second = 0; second < 600; ++second) {
        rig->run(1'000 * ms);
        worstDrift = std::max(worstDrift, std::abs(static_cast<double>(rig->status().driftCycles)));
    }

    // Untrimmed the unit would be 336 ms ahead by now. A position is good to one package,
    // so that is the tolerance: 15 ms, and a tick.
    CHECK(rig->worstError <= 17'000.0);
    CHECK(worstDrift <= 17'000.0);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->status().lateWrites == 0);
    CHECK(rig->device.idleStarts == 1);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->device.floorViolations == 0);
    CHECK(rig->device.mostInUnit <= SimDevice::pendingCap);
    CHECK(rig->strays == 0);
    // What the trim put in: 560 ppm of ten minutes, less the error it settled at.
    CHECK(rig->status().trimCycles > 310'000);
    CHECK(rig->status().trimCycles < 345'000);
    const auto due = static_cast<std::uint64_t>(
        (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 19'701 + 1);
    CHECK(rig->matched >= due - 2);
    CHECK(rig->matched <= due + 2);
}

TEST_CASE("sidout: scheduler: a slow unit is trimmed the other way")
{
    auto rig = makeRig();
    rig->device.rateHz = 999'300.0;
    rig->play(19'701);
    rig->run(2'000 * ms);
    rig->clearErrors();
    rig->run(120'000 * ms);
    // 700 ppm of two minutes is 84 ms.
    CHECK(rig->worstError <= 17'000.0);
    CHECK(rig->status().trimCycles < -60'000);
    CHECK(rig->status().trimCycles > -90'000);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->device.floorViolations == 0);
    CHECK(rig->strays == 0);
}

TEST_CASE("sidout: scheduler: the calibrated clock keeps the trim out of it")
{
    auto rig = makeRig();
    rig->device.rateHz = 1'000'560.0;
    sidout::SchedulerConfig config;
    config.sockets = {SocketChip::Mos6581, SocketChip::Mos6581, SocketChip::NotUsed,
                      SocketChip::NotUsed};
    config.deviceHz = 1'000'560.0;
    rig->open(config);
    rig->period = 197;
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(60'000 * ms);
    CHECK(rig->status().trimCycles == 0);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->strays == 0);
    CHECK(rig->status().underruns == 0);
}

TEST_CASE("sidout: scheduler: a digi's 12,000 writes a second: no late write after the first package")
{
    auto rig = makeRig();
    rig->play(82);  // 12,015 writes a second
    rig->run(100 * ms);
    const std::uint64_t lateAtStart = rig->status().lateWrites;
    rig->run(10'000 * ms);

    CHECK_FALSE(rig->streamFull);
    CHECK(rig->written > 120'000);
    CHECK(rig->status().lateWrites == lateAtStart);
    CHECK(lateAtStart == 0);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->status().droppedRecords == 0);
    CHECK(rig->status().backlogOverflows == 0);
    CHECK(rig->strays == 0);
    CHECK(rig->worstError <= landTolerance);
    CHECK(rig->device.floorViolations == 0);
    // The pending cap binds before D here: packages of 254 words are about 10 ms.
    CHECK(rig->device.mostInUnit == SimDevice::pendingCap);
    CHECK(rig->device.busy > 0);
    CHECK(rig->device.idleStarts == 1);
    const auto due = static_cast<std::uint64_t>(
        (rig->audible() - std::llround(rig->presentationCycles()) - rig->firstCycle) / 82 + 1);
    CHECK(rig->matched >= due - 1);
    CHECK(rig->matched <= due + 1);
}

TEST_CASE("sidout: scheduler: pitch correction and the second chip's socket")
{
    auto rig = makeRig();
    rig->keep = true;
    rig->format.chips = 2;
    rig->format.models[1] = SidModel::Mos6581;
    rig->images[1][regVolume] = 0x0F;
    rig->play();
    rig->run(100 * ms);
    CHECK(rig->status().plan.sockets[1] == 1);
    rig->executed.clear();

    // PAL A4 on the tune's second SID: Fn 7493 is 7382 at 1 MHz (DESIGN §7.3).
    const auto cycle = static_cast<std::uint64_t>(rig->rendered) + 10;
    REQUIRE(rig->writer.write(1, cycle, 0x01, 7493 >> 8));
    REQUIRE(rig->writer.write(1, cycle + 10, 0x00, 7493 & 0xFF));
    rig->run(300 * ms);
    REQUIRE(rig->executed.size() >= 2);
    std::uint16_t frequency = 0;
    for (const ExecutedWrite& write : rig->executed) {
        CHECK(write.socket == 1);
        if (write.reg == 0x01) {
            frequency = static_cast<std::uint16_t>((frequency & 0x00FF) | (write.value << 8));
        } else if (write.reg == 0x00) {
            frequency = static_cast<std::uint16_t>((frequency & 0xFF00) | write.value);
        }
    }
    CHECK(frequency == 7382);
}

TEST_CASE("sidout: scheduler: a device that goes away, and its return")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(200 * ms);
    rig->device.failNext = DeviceResult::Gone;
    rig->run(20 * ms);
    CHECK(rig->status().state == SchedulerState::NoDevice);
    CHECK(rig->status().deviceResult == DeviceResult::Gone);
    CHECK_FALSE(rig->status().wedged);
    CHECK(rig->status().backlog == 0);
    // The ring is kept moving while nothing can play.
    rig->run(500 * ms);
    CHECK(rig->stream.sizeApprox() < 200);
    CHECK_FALSE(rig->streamFull);

    // Plugged in again: the owner opens it, and the render thread is asked for a Begin.
    const std::uint32_t generation = rig->stream.generation();
    REQUIRE(rig->device.open({true, true, false, false}) == DeviceResult::Ok);
    rig->scheduler.deviceOpened(rig->now);
    CHECK(rig->stream.generation() == generation + 1);
    CHECK(rig->writer.beginOwed());
    rig->run(20 * ms);
    CHECK(rig->status().state == SchedulerState::Idle);  // records without that Begin don't play
    rig->begin(rig->rendered);
    rig->anchorCycle = rig->rendered - rig->cyclesOf(100 * ms);
    rig->run(100 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    rig->clearErrors();
    rig->run(300 * ms);
    CHECK(rig->worstError <= landTolerance);
}

TEST_CASE("sidout: scheduler: a lone timeout is tried again; an abort that timed out goes first")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(200 * ms);
    rig->device.failNext = DeviceResult::Timeout;
    rig->run(100 * ms);
    CHECK(rig->status().timeouts == 1);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().underruns == 0);
    CHECK(rig->strays == 0);

    rig->setRunning(false);
    rig->device.failNext = DeviceResult::Timeout;
    const std::uint64_t packages = rig->device.packagesSent;
    rig->step();
    CHECK(rig->device.aborts == 0);
    CHECK(rig->status().timeouts == 2);
    CHECK(rig->device.packagesSent == packages);  // the silence waits for the abort
    rig->step();
    CHECK(rig->device.aborts == 1);
    rig->run(100 * ms);
    CHECK(rig->status().silences == 1);
    CHECK(rig->device.packagesSent > packages);
    CHECK(rig->device.inUnit() == 0);
    CHECK(rig->status().state == SchedulerState::Held);
}

TEST_CASE("sidout: scheduler: a unit that holds packages and doesn't get on is wedged")
{
    auto rig = makeRig();
    rig->play();
    rig->run(100 * ms);
    rig->device.stalled = 499'000;
    rig->step();
    CHECK(rig->status().state == SchedulerState::Playing);
    rig->device.stalled = 500'000;
    rig->step();
    CHECK(rig->status().state == SchedulerState::NoDevice);
    CHECK(rig->status().wedged);
    CHECK(rig->status().deviceResult == DeviceResult::Failed);
}

TEST_CASE("sidout: scheduler: the backlog is bounded, and an overflow asks for a Begin")
{
    auto rig = makeRig();
    rig->open();
    rig->begin(100'000);
    rig->run(10 * ms);
    const std::uint32_t generation = rig->stream.generation();
    // Never running: nothing leaves the backlog.
    std::uint64_t cycle = 100'000;
    for (int round = 0; round < 9; ++round) {
        for (int i = 0; i < 8'000; ++i) {
            REQUIRE(rig->writer.write(0, ++cycle, 0x16, static_cast<std::uint8_t>(i)));
        }
        rig->step();
    }
    CHECK(rig->status().backlog == sidout::backlogCapacity);
    CHECK(rig->status().backlogOverflows == 72'000 - sidout::backlogCapacity);
    CHECK(rig->status().droppedRecords == 72'000 - sidout::backlogCapacity);
    CHECK(rig->stream.generation() == generation + 1);

    // The Begin that answers starts clean.
    rig->begin(static_cast<std::int64_t>(cycle));
    rig->step();
    CHECK(rig->status().backlog == 0);
    CHECK(rig->status().state == SchedulerState::Held);
}

TEST_CASE("sidout: scheduler: a tune with no socket to play on is drained and dropped")
{
    auto rig = makeRig();
    rig->open(sidout::SchedulerConfig{});
    rig->period = 197;
    rig->begin(100'000);
    rig->run(10 * ms);
    rig->setRunning(true);
    rig->run(500 * ms);
    CHECK(rig->status().state == SchedulerState::Idle);
    CHECK_FALSE(rig->status().plan.plays());
    CHECK(rig->status().plan.dropped == 1);
    CHECK(rig->status().backlog == 0);
    CHECK(rig->device.packagesSent == 0);
    CHECK_FALSE(rig->streamFull);
}

TEST_CASE("sidout: scheduler: a new configuration stops the epoch and asks for a Begin")
{
    auto rig = makeRig();
    rig->play(197);
    rig->run(200 * ms);
    const std::uint32_t generation = rig->stream.generation();
    sidout::SchedulerConfig config = rig->scheduler.config();
    rig->scheduler.configure(config);  // the same: nothing happens
    CHECK(rig->stream.generation() == generation);
    CHECK(rig->device.aborts == 0);

    config.sockets[1] = SocketChip::Mos8580;
    config.pitch = sidout::PitchMode::Raw;
    rig->scheduler.configure(config);
    CHECK(rig->stream.generation() == generation + 1);
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().state == SchedulerState::Idle);
    rig->run(100 * ms);
    CHECK(rig->status().silences == 1);
    CHECK(rig->device.inUnit() == 0);

    // An out-of-range clock falls back to 1 MHz.
    config.deviceHz = 10.0;
    rig->scheduler.configure(config);
    CHECK(rig->scheduler.config().deviceHz == sidout::defaultDeviceHz);
}

TEST_CASE("sidout: scheduler: Play on moves a playing tune: the socket it leaves gets $18 = 0 (#333)")
{
    auto rig = makeRig();
    rig->play();
    rig->run(200 * ms);
    REQUIRE(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK_FALSE(rig->status().plan.playOn);
    std::uint32_t generation = rig->stream.generation();
    sidout::SchedulerConfig config = rig->scheduler.config();

    // The socket the tune has anyway: nothing that sounds is touched.
    rig->device.capture = true;
    config.playOn = 1;
    rig->scheduler.configure(config);
    rig->run(50 * ms);
    CHECK(rig->stream.generation() == generation);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->status().silences == 0);
    CHECK(rig->status().primes == 1);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().plan.playOn);
    CHECK(writesIn(rig->device.ops) == 0);
    // A socket with no chip: the automatic plan stands, and the status says so.
    config.playOn = 3;
    rig->scheduler.configure(config);
    rig->run(50 * ms);
    CHECK(rig->stream.generation() == generation);
    CHECK(rig->device.aborts == 0);
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK(rig->status().plan.playOnIgnored);
    CHECK_FALSE(rig->status().plan.playOn);
    CHECK(writesIn(rig->device.ops) == 0);

    // Another socket: the epoch stops in silence and the render thread is asked for a Begin.
    config.playOn = 2;
    rig->scheduler.configure(config);
    CHECK(rig->stream.generation() == generation + 1);
    CHECK(rig->device.aborts == 1);
    CHECK(rig->status().state == SchedulerState::Idle);
    rig->begin(rig->audible());
    rig->run(300 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().plan.sockets[0] == 1);
    CHECK(rig->status().plan.playOn);
    CHECK_FALSE(rig->status().plan.anyMismatch());
    CHECK(rig->status().silences == 1);
    CHECK(rig->status().primes == 2);
    CHECK(rig->status().resets == 0);
    CHECK_FALSE(hasTestBit(rig->device.ops));
    // The socket it left: the gate off, the control register 0, and the volume 0 last.
    CHECK(valuesOf(rig->device.ops, 0, 0x04) == std::vector<std::uint8_t>{0x40, 0x00});
    CHECK(valuesOf(rig->device.ops, 0, regVolume) == std::vector<std::uint8_t>{0x00});
    {
        const auto last = std::find_if(rig->device.ops.rbegin(), rig->device.ops.rend(),
                                       [](const DeviceOp& op) { return op.write && op.socket == 0; });
        REQUIRE(last != rig->device.ops.rend());
        CHECK(last->reg == regVolume);
    }
    // The new one: the whole snapshot, the control register once.
    CHECK(valuesOf(rig->device.ops, 1, 0x04) == std::vector<std::uint8_t>{0x41});
    CHECK(valuesOf(rig->device.ops, 1, regVolume) == std::vector<std::uint8_t>{snapshotVolume});
    CHECK(valuesOf(rig->device.ops, 1, 0x06) == std::vector<std::uint8_t>{0xA0});
    CHECK(rig->status().lateWrites == 0);

    // Back to automatic: the tune returns, and socket 2 is the one muted.
    rig->device.ops.clear();
    generation = rig->stream.generation();
    config.playOn = 0;
    rig->scheduler.configure(config);
    CHECK(rig->stream.generation() == generation + 1);
    rig->begin(rig->audible());
    rig->run(300 * ms);
    CHECK(rig->status().state == SchedulerState::Playing);
    CHECK(rig->status().plan.sockets[0] == 0);
    CHECK_FALSE(rig->status().plan.playOn);
    CHECK(valuesOf(rig->device.ops, 1, regVolume) == std::vector<std::uint8_t>{0x00});
    CHECK(valuesOf(rig->device.ops, 0, regVolume) == std::vector<std::uint8_t>{snapshotVolume});
    // (After an abort nobody knows what socket 1 took of its queue, so the silence covers
    // both; the tune's control register comes last.)
    CHECK(valuesOf(rig->device.ops, 0, 0x04).back() == 0x41);
    CHECK(rig->status().lateWrites == 0);
    CHECK(rig->device.floorViolations == 0);
}

TEST_CASE("sidout: scheduler: quiesce aborts and silences every socket with the volume at 0")
{
    auto rig = makeRig();
    rig->keep = true;
    rig->play(197);
    rig->run(200 * ms);
    rig->executed.clear();
    rig->device.capture = true;
    CHECK(rig->scheduler.quiesce(rig->now) == DeviceResult::Ok);
    CHECK(rig->device.aborts == 1);
    CHECK_FALSE(rig->device.hasUnsent());
    for (std::uint8_t socket = 0; socket < 4; ++socket) {
        CAPTURE(socket);
        CHECK(valuesOf(rig->device.ops, socket, regVolume) == std::vector<std::uint8_t>{0x00});
        CHECK(valuesOf(rig->device.ops, socket, 0x04).back() == 0x00);
    }
    rig->now += 50 * ms;
    CHECK(rig->device.inUnit() == 0);
    CHECK(rig->status().state == SchedulerState::Idle);

    // Without a device it has nothing to do.
    rig->scheduler.deviceClosed();
    CHECK(rig->scheduler.quiesce(rig->now) == DeviceResult::NotOpen);
    CHECK(rig->status().state == SchedulerState::NoDevice);
}

} // namespace
} // namespace flipsid
