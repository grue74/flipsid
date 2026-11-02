// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// HardSidDevice over a mocked UsbTransport and a clock of the test's own (DESIGN §7.3,
// "Protocol as we will implement it" and "Failures"): the open sequence and its order, the
// claim's retry rules, the mode and abort blocks with their polls, the fill rule, the
// reckoning, the timeouts, an unplug and the partial-send rule. No USB anywhere. The
// statuses the mock answers with follow what a 4U was measured to say
// (docs/hardsid-bringup-log.md, runs 3-10); `Unit` below keeps them.

#include <flipsid/hardsid/device.h>
#include <flipsid/hardsid/protocol.h>
#include <flipsid/hardsid/provider.h>
#include <flipsid/hardsid/sid_device.h>
#include <flipsid/hardsid/transport.h>
#include <flipsid/sidout/scheduler.h>
#include <flipsid/sidout/sequences.h>

#include <doctest/doctest.h>
#include <doctest/trompeloeil.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace flipsid {
namespace {

using hardsid::DeviceFailure;
using hardsid::DeviceResult;
using hardsid::DeviceState;
using hardsid::HardSidDevice;
using hardsid::OpenParams;
using hardsid::Package;
using hardsid::PackageEncoder;
using hardsid::PackageShape;
using hardsid::Status;
using hardsid::UsbResult;
using hardsid::UsbTransfer;
using sidout::delayOp;
using sidout::DeviceOp;
using sidout::writeOp;
using trompeloeil::_;

using Bytes = std::vector<std::uint8_t>;

class MockTransport : public hardsid::UsbTransport {
public:
    MAKE_MOCK0(open, UsbResult(), override);
    MAKE_MOCK1(configuration, UsbResult(int&), override);
    MAKE_MOCK1(setConfiguration, UsbResult(int), override);
    MAKE_MOCK1(claim, UsbResult(int), override);
    MAKE_MOCK3(bulkOut, UsbTransfer(std::uint8_t, std::span<const std::uint8_t>, unsigned),
               override);
    MAKE_MOCK3(bulkIn, UsbTransfer(std::uint8_t, std::span<std::uint8_t>, unsigned), override);
    MAKE_MOCK0(close, void(), noexcept override);
};

// Time moves only when the device sleeps, or when a test moves it.
class FakeClock final : public hardsid::DeviceClock {
public:
    std::int64_t nowUs() noexcept override { return now; }
    void sleepUs(std::int64_t us) noexcept override
    {
        now += us;
        ++sleeps;
        lastSleepUs = us;
    }

    std::int64_t now = 1'000'000;
    int sleeps = 0;
    std::int64_t lastSleepUs = 0;
};

// The cursors default to an idle unit's: one slot apart, as the mode block leaves a cold
// unit (run 5). A cold unit reads both at 0x2000.
Bytes statusBytes(std::uint16_t pkgCount, std::uint16_t sysMode, std::uint16_t playCursor = 0x3E00,
                  std::uint16_t circBuffCursor = 0x2000)
{
    Bytes bytes(hardsid::statusSize, 0);
    const auto put = [&bytes](std::size_t at, std::uint16_t value) {
        bytes[at] = static_cast<std::uint8_t>(value & 0xFF);
        bytes[at + 1] = static_cast<std::uint8_t>(value >> 8);
    };
    put(hardsid::statusOffsetPkgCount, pkgCount);
    put(hardsid::statusOffsetPlayCursor, playCursor);
    put(hardsid::statusOffsetCircBuffCursor, circBuffCursor);
    put(hardsid::statusOffsetSysMode, sysMode);
    return bytes;
}

Bytes bytesOf(const Package& package)
{
    return Bytes(package.begin(), package.end());
}

// The four status words as the unit keeps them:
// - pkgCount counts the packages received since the last abort or mode block and never
//   goes down; it reads 0xFFFF while an abort is carried out.
// - circ is where the next package lands, and moves as soon as one is received.
// - play is on the slot of the package that is executing, or that was executed last: it
//   stays there when the unit runs empty, so an idle unit reads one package in the unit.
// - The abort block takes the slot at circ and play goes onto it; the mode block leaves
//   play one slot behind circ.
// A test moves it by hand, in the order the unit would.
struct Unit {
    std::uint16_t pkgCount = 0;
    std::uint16_t play = hardsid::ringBase;
    std::uint16_t circ = hardsid::ringBase;
    std::uint16_t sysMode = 0x0000;
    unsigned live = 0;  // packages not executed to their end; the first of them is running

    static std::uint16_t slotAfter(std::uint16_t cursor, unsigned slots = 1)
    {
        return static_cast<std::uint16_t>(
            hardsid::ringBase
            + (cursor - hardsid::ringBase + slots * hardsid::packageSize) % hardsid::ringSize);
    }

    // Just powered: both cursors at the ring's base, no mode.
    static Unit cold() { return {}; }
    // Mode 0x0081 and nothing received since: play 0x3E00, circ 0x2000.
    static Unit idle()
    {
        Unit unit;
        unit.modeBlock();
        return unit;
    }
    // Idle, with the next package landing at `circ`.
    static Unit idleAt(std::uint16_t circ)
    {
        Unit unit = idle();
        unit.circ = circ;
        unit.play = slotAfter(circ, hardsid::ringPackages - 1);
        return unit;
    }

    void modeBlock()
    {
        live = 0;
        play = slotAfter(circ, hardsid::ringPackages - 1);
        pkgCount = 0;
        sysMode = hardsid::sysModeReady;
    }
    // The block has arrived: 0xFFFF, with the cursors as they were (run 10).
    void abortBlock()
    {
        live = 0;
        pkgCount = hardsid::pkgCountAborting;
    }
    // Some 6-12 ms later.
    void abortDone()
    {
        play = circ;
        circ = slotAfter(circ);
        pkgCount = 0;
    }
    // Packages arrive. An idle unit starts the first at once.
    void receive(unsigned packages = 1)
    {
        for (unsigned i = 0; i < packages; ++i) {
            if (live == 0) {
                play = circ;
            }
            circ = slotAfter(circ);
            ++pkgCount;
            ++live;
        }
    }
    // The running package ends, and the next one starts if there is one.
    void finish(unsigned packages = 1)
    {
        for (unsigned i = 0; i < packages; ++i) {
            REQUIRE(live != 0);
            if (--live != 0) {
                play = slotAfter(play);
            }
        }
    }
    unsigned inUnit() const { return hardsid::packagesInUnit(play, circ); }
    Bytes bytes() const { return statusBytes(pkgCount, sysMode, play, circ); }
};

// The packages a fresh encoder makes of these ops, flushed at the end.
std::vector<Bytes> encode(std::span<const DeviceOp> ops, PackageShape shape = PackageShape::A)
{
    std::vector<Bytes> packages;
    PackageEncoder encoder(shape);
    Package package;
    for (const DeviceOp& op : ops) {
        while (!encoder.add(op)) {
            REQUIRE(encoder.take(package));
            packages.push_back(bytesOf(package));
        }
    }
    while (encoder.take(package)) {
        packages.push_back(bytesOf(package));
    }
    return packages;
}

// The transport's calls, expected in one strict order. A call that isn't expected next
// fails the test, so "no abort block" and "not retried" need no extra check.
struct Script {
    MockTransport usb;
    FakeClock clock;
    trompeloeil::sequence order;
    std::vector<std::unique_ptr<trompeloeil::expectation>> expectations;
    std::vector<Bytes> sent;  // what each bulkOut carried

    void usbOpen(UsbResult result = UsbResult::Ok)
    {
        expectations.push_back(NAMED_REQUIRE_CALL(usb, open()).IN_SEQUENCE(order).RETURN(result));
    }

    void configuration(int value, UsbResult result = UsbResult::Ok)
    {
        expectations.push_back(NAMED_REQUIRE_CALL(usb, configuration(_))
                                   .IN_SEQUENCE(order)
                                   .SIDE_EFFECT(_1 = value)
                                   .RETURN(result));
    }

    void setConfiguration(UsbResult result = UsbResult::Ok)
    {
        expectations.push_back(NAMED_REQUIRE_CALL(usb, setConfiguration(hardsid::usbConfiguration))
                                   .IN_SEQUENCE(order)
                                   .RETURN(result));
    }

    void claim(UsbResult result = UsbResult::Ok)
    {
        expectations.push_back(
            NAMED_REQUIRE_CALL(usb, claim(hardsid::usbInterface)).IN_SEQUENCE(order).RETURN(result));
    }

    void close()
    {
        expectations.push_back(NAMED_REQUIRE_CALL(usb, close()).IN_SEQUENCE(order));
    }

    // A status read that answers with these words: by default an idle unit's cursors.
    void status(std::uint16_t pkgCount, std::uint16_t sysMode = hardsid::sysModeReady,
                std::uint16_t playCursor = 0x3E00, std::uint16_t circBuffCursor = 0x2000)
    {
        status(statusBytes(pkgCount, sysMode, playCursor, circBuffCursor));
    }

    // One that answers with the unit's state as it is now.
    void status(const Unit& unit) { status(unit.bytes()); }

    void status(const Bytes& bytes)
    {
        expectations.push_back(
            NAMED_REQUIRE_CALL(usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
                .WITH(_2.size() == hardsid::statusSize)
                .IN_SEQUENCE(order)
                .SIDE_EFFECT(std::copy(bytes.begin(), bytes.end(), _2.begin()))
                .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize}));
    }

    // A status read that fails, or comes back short.
    void statusFails(UsbResult result, std::size_t transferred = 0)
    {
        expectations.push_back(
            NAMED_REQUIRE_CALL(usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
                .IN_SEQUENCE(order)
                .RETURN(UsbTransfer{result, transferred}));
    }

    // A bulk OUT of `size` bytes that the transport answers with `transfer`.
    void out(std::size_t size, UsbTransfer transfer)
    {
        expectations.push_back(
            NAMED_REQUIRE_CALL(usb, bulkOut(hardsid::endpointOut, _, hardsid::transferTimeoutMs))
                .WITH(_2.size() == size)
                .IN_SEQUENCE(order)
                .LR_SIDE_EFFECT(sent.emplace_back(_2.begin(), _2.end()))
                .RETURN(transfer));
    }

    // One that goes out whole.
    void out(std::size_t size = hardsid::packageSize) { out(size, UsbTransfer{UsbResult::Ok, size}); }

    // The open sequence on a warm, idle unit that got nothing since its last abort or mode
    // block: configuration 1, mode 0x0081, pkgCount 0, the cursors one slot apart.
    void warmOpen()
    {
        usbOpen();
        configuration(1);
        claim();
        status(0);
    }
};

// A device that went through the open sequence on a warm unit, with no socket set, so
// nothing was sent yet.
void openWarm(Script& script, HardSidDevice& device, PackageShape shape = PackageShape::A,
              bool reckonGuard = true)
{
    script.warmOpen();
    OpenParams params;
    params.shape = shape;
    params.reckonGuard = reckonGuard;
    REQUIRE(device.open(params) == DeviceResult::Ok);
    REQUIRE(device.state() == DeviceState::Ready);
    REQUIRE(script.sent.empty());
}

TEST_CASE("hardsid: device: the open sequence on a cold unit")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);

    OpenParams params;
    params.sockets = {true, true, false, false};
    const sidout::SocketState sockets[] = {{.socket = 0}, {.socket = 1}};
    const sidout::OpSequence reset = sidout::resetSequence(sockets, sidout::VolumeRegister::Zero);
    const std::vector<Bytes> packages = encode(reset.span());
    REQUIRE(packages.size() >= 1);

    // As runs 2 to 5 found it: unconfigured, both cursors 0x2000, mode 0x0000.
    Unit unit = Unit::cold();
    script.usbOpen();
    script.configuration(0);
    script.setConfiguration();
    script.claim();
    script.status(unit);
    script.out();               // the mode block
    script.status(unit);        // not yet
    unit.modeBlock();
    script.status(unit);
    // pkgCount is 0: no abort block. Then the reset, each package after a status read.
    for (std::size_t i = 0; i < packages.size(); ++i) {
        script.status(unit);
        script.out();
        unit.receive();
    }

    CHECK(device.open(params) == DeviceResult::Ok);
    CHECK(device.state() == DeviceState::Ready);
    // The mode block left the play cursor one slot behind: one in the unit, none of ours.
    CHECK(device.lastStatus().circBuffCursor
          == Unit::slotAfter(0x2000, static_cast<unsigned>(packages.size()) - 1));
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.configurationRead() == 0);
    CHECK(device.configurationWasSet());
    CHECK(device.lastModeUs() == hardsid::pollIntervalUs);
    CHECK(device.lastAbortUs() == -1);
    CHECK_FALSE(device.hasUnsent());

    REQUIRE(script.sent.size() == 1 + packages.size());
    CHECK(script.sent[0] == bytesOf(hardsid::modeBlock()));
    for (std::size_t i = 0; i < packages.size(); ++i) {
        CHECK(script.sent[1 + i] == packages[i]);
    }
    CHECK(device.stats().modeBlocks == 1);
    CHECK(device.stats().aborts == 0);
    CHECK(device.stats().packagesSent == packages.size());
    CHECK(device.stats().cyclesSent == reset.cycles());
    CHECK(device.stats().writesSent
          == static_cast<std::uint64_t>(std::count_if(reset.begin(), reset.end(),
                                                      [](const DeviceOp& op) { return op.write; })));

    script.close();
}

TEST_CASE("hardsid: device: a warm, idle unit gets no mode block, no abort and no configuration")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    CHECK_FALSE(device.configurationWasSet());
    CHECK(device.configurationRead() == 1);
    CHECK(device.lastStatus().sysMode == 0x0081);
    CHECK(device.stats().transfersOut == 0);
    CHECK(device.stats().statusReads == 1);
    CHECK(script.clock.sleeps == 0);

    script.close();
}

TEST_CASE("hardsid: device: the mode block is skipped by the low nibble, and polls for 0x0081")
{
    SUBCASE("0x0001 counts as set")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.status(0, 0x0001);
        CHECK(device.open({}) == DeviceResult::Ok);
        CHECK(script.sent.empty());
        script.close();
    }
    SUBCASE("ensureMode reads the status itself")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        REQUIRE(device.claim() == DeviceResult::Ok);
        CHECK(device.state() == DeviceState::Claimed);

        script.status(0, 0x0080);
        script.out();
        script.status(0, 0x0001);  // the nibble alone doesn't end the poll
        script.status(0, 0x0081);
        CHECK(device.ensureMode() == DeviceResult::Ok);
        CHECK(script.sent[0] == bytesOf(hardsid::modeBlock()));
        CHECK(device.lastModeUs() == hardsid::pollIntervalUs);

        script.status(0, 0x0081);
        CHECK(device.ensureMode() == DeviceResult::Ok);
        CHECK(script.sent.size() == 1);
        CHECK(device.lastModeUs() == -1);
        script.close();
    }
}

TEST_CASE("hardsid: device: a mode that never reads 0x0081 fails after the poll time")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.usbOpen();
    script.configuration(1);
    script.claim();
    script.status(Unit::cold());
    script.out();
    const Bytes cold = Unit::cold().bytes();
    int polls = 0;
    ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
        .IN_SEQUENCE(script.order)
        .LR_SIDE_EFFECT(std::copy(cold.begin(), cold.end(), _2.begin()); ++polls)
        .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
    script.close();

    const std::int64_t start = script.clock.now;
    CHECK(device.open({}) == DeviceResult::Failed);
    CHECK(device.state() == DeviceState::Failed);
    CHECK(device.failure() == DeviceFailure::ModeTimeout);
    const std::int64_t elapsed = script.clock.now - start;
    CHECK(elapsed >= 500'000);
    CHECK(elapsed < 500'000 + hardsid::pollIntervalUs);
    CHECK(polls == 251);
}

TEST_CASE("hardsid: device: the claim step alone sends nothing")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.usbOpen();
    script.configuration(1);
    script.claim();
    CHECK(device.claim() == DeviceResult::Ok);
    CHECK(device.state() == DeviceState::Claimed);
    CHECK(device.stats().statusReads == 0);

    // Packages need the whole open sequence.
    const DeviceOp op = delayOp(100);
    CHECK(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::NotOpen);
    CHECK(device.flush() == DeviceResult::NotOpen);

    script.close();
    device.close();
    CHECK(device.state() == DeviceState::Closed);
    Status ignored;
    CHECK(device.readStatus(ignored) == DeviceResult::NotOpen);
    CHECK(device.abort() == DeviceResult::NotOpen);
    CHECK(device.ensureMode() == DeviceResult::NotOpen);
    CHECK(device.waitEmpty(10) == DeviceResult::NotOpen);
}

// A unit another program has open, as macOS shows it: the open itself is refused, and the
// registry names the owner.
class OwnedTransport final : public hardsid::UsbTransport {
public:
    std::string owner;
    int closes = 0;
    UsbResult open() override { return UsbResult::Access; }
    UsbResult configuration(int&) override { return UsbResult::Gone; }
    UsbResult setConfiguration(int) override { return UsbResult::Gone; }
    UsbResult claim(int) override { return UsbResult::Gone; }
    UsbTransfer bulkOut(std::uint8_t, std::span<const std::uint8_t>, unsigned) override
    {
        return {UsbResult::Gone, 0};
    }
    UsbTransfer bulkIn(std::uint8_t, std::span<std::uint8_t>, unsigned) override
    {
        return {UsbResult::Gone, 0};
    }
    void close() noexcept override { ++closes; }
    std::string exclusiveOwner() const override { return owner; }
};

TEST_CASE("hardsid: device: an open refused with an owner named means in use, not a failure")
{
    OwnedTransport usb;
    usb.owner = "pid 71004, flipSID";
    HardSidDevice device(usb);
    CHECK(device.open({}) == DeviceResult::InUse);
    CHECK(device.state() == DeviceState::InUse);
    CHECK(device.lastUsbResult() == UsbResult::Access);

    // No owner named: a missing permission, as before.
    usb.owner.clear();
    CHECK(device.open({}) == DeviceResult::Failed);
    CHECK(device.failure() == DeviceFailure::OpenRefused);
}

TEST_CASE("hardsid: the owner of a unit in use, as the row says it")
{
    using hardsid::exclusiveOwnerText;
    CHECK(exclusiveOwnerText("pid 71004, flipSID") == "flipSID (pid 71004)");
    CHECK(exclusiveOwnerText("pid 7, Google Chrome Helper") == "Google Chrome Helper (pid 7)");
    CHECK(exclusiveOwnerText("  pid 12, x  ") == "x (pid 12)");
    // A kernel driver, or a form we don't know: as it is.
    CHECK(exclusiveOwnerText("AppleUSB20Hub") == "AppleUSB20Hub");
    CHECK(exclusiveOwnerText("pid abc, flipSID") == "pid abc, flipSID");
    CHECK(exclusiveOwnerText("pid 71004") == "pid 71004");
    CHECK(exclusiveOwnerText("pid 71004, ") == "pid 71004,");
    CHECK(exclusiveOwnerText("pid , flipSID") == "pid , flipSID");
    // Nothing, and what mustn't reach a log line or a row.
    CHECK(exclusiveOwnerText("").empty());
    CHECK(exclusiveOwnerText("   ").empty());
    CHECK(exclusiveOwnerText("pid 1, a\nb\x7f") == "ab (pid 1)");
    CHECK(exclusiveOwnerText(std::string(200, 'x')).size() == 64);
}

TEST_CASE("hardsid: device: a refused claim means in use and isn't retried")
{
    for (const UsbResult refusal : {UsbResult::Access, UsbResult::Busy}) {
        CAPTURE(hardsid::usbResultName(refusal));
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim(refusal);
        script.close();

        CHECK(device.open({}) == DeviceResult::InUse);
        CHECK(device.state() == DeviceState::InUse);
        CHECK(device.lastUsbResult() == refusal);
        CHECK(script.clock.sleeps == 0);
    }
}

TEST_CASE("hardsid: device: a claim that fails otherwise is tried three times")
{
    SUBCASE("the third works")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim(UsbResult::NotFound);
        script.claim(UsbResult::Error);
        script.claim();
        CHECK(device.claim() == DeviceResult::Ok);
        CHECK(script.clock.sleeps == 2);
        CHECK(script.clock.lastSleepUs == hardsid::claimRetryUs);
        script.close();
    }
    SUBCASE("none works")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim(UsbResult::NotFound);
        script.claim(UsbResult::NotFound);
        script.claim(UsbResult::NotFound);
        script.close();
        CHECK(device.claim() == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::Claim);
        CHECK(device.lastUsbResult() == UsbResult::NotFound);
        CHECK(script.clock.sleeps == 2);
    }
    SUBCASE("in use on the second try ends it")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim(UsbResult::Error);
        script.claim(UsbResult::Access);
        script.close();
        CHECK(device.claim() == DeviceResult::InUse);
    }
    SUBCASE("unplugged at the claim")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim(UsbResult::Gone);
        script.close();
        CHECK(device.claim() == DeviceResult::Gone);
        CHECK(device.state() == DeviceState::NotConnected);
    }
}

TEST_CASE("hardsid: device: a unit that isn't there, or can't be opened")
{
    SUBCASE("not found")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen(UsbResult::NotFound);
        CHECK(device.open({}) == DeviceResult::Gone);
        CHECK(device.state() == DeviceState::NotConnected);
    }
    SUBCASE("no permission")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen(UsbResult::Access);
        CHECK(device.open({}) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::OpenRefused);
    }
    SUBCASE("the configuration can't be read")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(0, UsbResult::Error);
        script.close();
        CHECK(device.open({}) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::Configuration);
    }
    SUBCASE("the configuration can't be set because the unit is in use")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(0);
        script.setConfiguration(UsbResult::Busy);
        script.close();
        CHECK(device.open({}) == DeviceResult::InUse);
    }
}

TEST_CASE("hardsid: device: the open sequence fails whole on a timeout or a short status")
{
    SUBCASE("timeout")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.statusFails(UsbResult::Timeout);
        script.close();
        CHECK(device.open({}) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::Transfer);
        CHECK(device.lastUsbResult() == UsbResult::Timeout);
    }
    SUBCASE("short status")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.statusFails(UsbResult::Ok, 63);
        script.close();
        CHECK(device.open({}) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::ShortStatus);
    }
}

TEST_CASE("hardsid: device: the open sequence aborts a unit that got packages since its last abort")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.usbOpen();
    script.configuration(1);
    script.claim();

    Unit unit = Unit::idle();
    SUBCASE("with packages still to execute")
    {
        unit.receive(3);
        REQUIRE(unit.inUnit() == 3);
    }
    SUBCASE("idle, with a pkgCount that isn't 0: allowed, and harmless (run 8)")
    {
        unit.receive(12);
        unit.finish(12);
        REQUIRE(unit.inUnit() == 1);
        REQUIRE(unit.pkgCount == 12);
    }
    const std::uint16_t abortSlot = unit.circ;
    script.status(unit);
    script.out();              // the abort block
    unit.abortBlock();
    script.status(unit);       // 0xFFFF, the cursors as they were
    script.status(unit);
    unit.abortDone();
    script.status(unit);

    CHECK(device.open({}) == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 1);
    CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
    CHECK(device.stats().aborts == 1);
    CHECK(device.lastAbortUs() == 2 * hardsid::pollIntervalUs);
    // The abort block's own slot is all that is left, and it isn't a package of ours.
    CHECK(device.lastStatus().playCursor == abortSlot);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.queueEmpty());
    CHECK(device.queuedCycles() == 0);
    CHECK(device.cursorStillUs() == 0);

    script.close();
}

TEST_CASE("hardsid: device: the abort goes before the mode block, as the vendor sends them")
{
    SUBCASE("another mode with packages queued: abort, poll, mode block, poll")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.status(3, 0x0080);
        script.out();                     // the abort block
        script.status(0xFFFF, 0x0080);
        script.status(0, 0x0080);
        script.out();                     // the mode block, into an empty queue
        script.status(0, 0x0081);
        // The queue is still empty: no second abort.

        CHECK(device.open({}) == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 2);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
        CHECK(script.sent[1] == bytesOf(hardsid::modeBlock()));
        CHECK(device.stats().aborts == 1);
        CHECK(device.stats().modeBlocks == 1);
        // The second look at pkgCount sent nothing and doesn't forget the first's time.
        CHECK(device.lastAbortUs() == hardsid::pollIntervalUs);
        CHECK(device.lastModeUs() == 0);
        script.close();
    }
    SUBCASE("a pkgCount that isn't 0 after the mode block is aborted then")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.status(0, 0x0000);
        script.out();                     // the mode block
        script.status(2, 0x0081);
        script.out();                     // the abort block
        script.status(0, 0x0081);

        CHECK(device.open({}) == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 2);
        CHECK(script.sent[0] == bytesOf(hardsid::modeBlock()));
        CHECK(script.sent[1] == bytesOf(hardsid::abortBlock()));
        CHECK(device.lastAbortUs() == 0);
        script.close();
    }
    SUBCASE("ensureMode does the same")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        REQUIRE(device.claim() == DeviceResult::Ok);

        script.status(2, 0x0000);
        script.out();
        script.status(0, 0x0000);
        script.out();
        script.status(0, 0x0081);
        CHECK(device.ensureMode() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 2);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
        CHECK(script.sent[1] == bytesOf(hardsid::modeBlock()));
        CHECK(device.lastAbortUs() == 0);

        // A mode that is set leaves the queue alone, whatever is in it.
        script.status(2, 0x0081);
        CHECK(device.ensureMode() == DeviceResult::Ok);
        CHECK(script.sent.size() == 2);
        CHECK(device.lastAbortUs() == -1);
        script.close();
    }
    SUBCASE("an abort that doesn't empty the queue: no mode block is sent")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.status(3, 0x0000);
        script.out();
        const Bytes stuck = statusBytes(3, 0x0000);
        ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
            .IN_SEQUENCE(script.order)
            .LR_SIDE_EFFECT(std::copy(stuck.begin(), stuck.end(), _2.begin()))
            .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
        script.close();

        CHECK(device.open({}) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::AbortTimeout);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
    }
}

TEST_CASE("hardsid: device: the open sequence's reset is tried again after Busy or a lone timeout")
{
    // Sockets 1 and 2, the user's cabled pair: the whole reset is one part-filled package,
    // so it only ever goes out in the flush that ends the sequence.
    OpenParams params;
    params.sockets = {true, true, false, false};
    const sidout::SocketState sockets[] = {{.socket = 0}, {.socket = 1}};
    const sidout::OpSequence reset = sidout::resetSequence(sockets, sidout::VolumeRegister::Zero);
    const std::vector<Bytes> packages = encode(reset.span());
    REQUIRE(packages.size() == 1);

    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.warmOpen();

    SUBCASE("the status read before it times out once")
    {
        script.statusFails(UsbResult::Timeout);
        script.status(0);
        script.out();
        CHECK(device.open(params) == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == packages[0]);
        CHECK(device.stats().timeouts == 1);
        CHECK(script.clock.sleeps == 1);
        CHECK_FALSE(device.hasUnsent());
        script.close();
    }
    SUBCASE("its bulk OUT times out once with nothing sent")
    {
        script.status(0);
        script.out(512, UsbTransfer{UsbResult::Timeout, 0});
        script.status(0);
        script.out();
        CHECK(device.open(params) == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 2);
        CHECK(script.sent[0] == packages[0]);
        CHECK(script.sent[1] == packages[0]);
        CHECK(device.stats().packagesSent == 1);
        CHECK(device.stats().cyclesSent == reset.cycles());
        script.close();
    }
    SUBCASE("the unit is busy for a few polls")
    {
        // Eight packages of another's in the unit for two polls, then room. (pkgCount plays
        // no part, 0xFFFF included: #423.)
        Unit unit = Unit::idle();
        unit.receive(8);
        script.status(unit);
        unit.pkgCount = hardsid::pkgCountAborting;
        script.status(unit);
        unit.finish();
        REQUIRE(unit.inUnit() == 7);
        script.status(unit);
        script.out();
        CHECK(device.open(params) == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == packages[0]);
        CHECK(device.stats().busy == 2);
        CHECK(script.clock.sleeps == 2);
        CHECK(script.clock.lastSleepUs == hardsid::pollIntervalUs);
        script.close();
    }
    SUBCASE("three timeouts in a row still mean a wedged unit")
    {
        script.statusFails(UsbResult::Timeout);
        script.statusFails(UsbResult::Timeout);
        script.statusFails(UsbResult::Timeout);
        script.close();
        CHECK(device.open(params) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::NotResponding);
        CHECK(script.sent.empty());
    }
    SUBCASE("busy for the whole poll time: the reset couldn't be queued")
    {
        Unit unit = Unit::idle();
        unit.receive(8);
        const Bytes full = unit.bytes();
        int polls = 0;
        ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
            .IN_SEQUENCE(script.order)
            .LR_SIDE_EFFECT(std::copy(full.begin(), full.end(), _2.begin()))
            .LR_SIDE_EFFECT(++polls)
            .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
        script.close();

        const std::int64_t start = script.clock.now;
        CHECK(device.open(params) == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::QueueStuck);
        CHECK(device.state() == DeviceState::Failed);
        CHECK(script.sent.empty());
        // Polled every 2 ms for the poll time, not once.
        CHECK(polls == 500'000 / hardsid::pollIntervalUs + 1);
        CHECK(script.clock.now - start >= 500'000);
        CHECK(script.clock.now - start < 500'000 + hardsid::pollIntervalUs);
    }
}

TEST_CASE("hardsid: device: a four-socket reset is tried again at its second package too")
{
    OpenParams params;
    params.sockets = {true, true, true, true};
    const sidout::SocketState sockets[] = {{.socket = 0}, {.socket = 1}, {.socket = 2}, {.socket = 3}};
    const sidout::OpSequence reset = sidout::resetSequence(sockets, sidout::VolumeRegister::Zero);
    const std::vector<Bytes> packages = encode(reset.span());
    REQUIRE(packages.size() == 2);

    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.warmOpen();
    Unit unit = Unit::idle();
    script.status(unit);
    script.out();                             // the first, sent as it filled
    unit.receive();
    script.statusFails(UsbResult::Timeout);   // before the second, in the flush
    script.status(unit);
    script.out();

    CHECK(device.open(params) == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 2);
    CHECK(script.sent[0] == packages[0]);
    CHECK(script.sent[1] == packages[1]);
    CHECK(device.stats().cyclesSent == reset.cycles());
    script.close();
}

// From the reference code alone (#304): nobody has run this on a Uno.
TEST_CASE("hardsid: device: a Uno is switched on before its reset, and off at the close")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    device.setModel(hardsid::Model::Uno);

    OpenParams params;
    params.sockets = {true, false, false, false};
    script.warmOpen();
    script.status(0);
    script.out();
    REQUIRE(device.open(params) == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 1);
    const Bytes& first = script.sent[0];
    // Wait 4; 5 ms, 5 V on with the reset held; 60 ms, the reset let go; 10 cycles.
    const Bytes powerOn{0x04, 0xEE, 0x13, 0xEF, 0x88, 0xEE, 0x04, 0xF0,
                        0xEA, 0xEF, 0x60, 0xEE, 0x02, 0xF0, 0x0A, 0xEE};
    CHECK(Bytes(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(powerOn.size())) == powerOn);
    // Then the reset's writes, each as $80 | register.
    bool writes = false;
    for (std::size_t at = powerOn.size(); at + 1 < first.size(); at += 2) {
        if (first[at] == 0xFF && first[at + 1] == 0xFF) {
            break;
        }
        const std::uint8_t command = first[at + 1];
        if (command != 0xEE && command != 0xEF) {
            CHECK((command & 0xE0) == 0x80);
            writes = true;
        }
    }
    CHECK(writes);

    script.status(0);
    script.out();
    script.close();
    device.powerOff();
    REQUIRE(script.sent.size() == 2);
    const Bytes powerOff{0x13, 0xEF, 0x88, 0xEE, 0x06, 0xF0, 0xEA, 0xEF, 0x60, 0xEE, 0x07, 0xF0, 0xFF, 0xFF};
    CHECK(Bytes(script.sent[1].begin(), script.sent[1].begin() + static_cast<std::ptrdiff_t>(powerOff.size()))
          == powerOff);
    device.close();
}

TEST_CASE("hardsid: device: a 4U gets no power words")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    device.powerOff();
    CHECK(script.sent.empty());
    script.close();
    device.close();
}

TEST_CASE("hardsid: device: a reopen starts the reckoning from nothing")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    // Eight packages of 100 ms, all still in the unit by the host's count.
    Unit unit = Unit::idle();
    for (int i = 0; i < 8; ++i) {
        const DeviceOp op = delayOp(100'000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(unit);
        script.out();
        unit.receive();
        REQUIRE(device.flush() == DeviceResult::Ok);
    }
    REQUIRE(unit.inUnit() == 8);
    REQUIRE(device.reckonedPending() == 8);
    // As of the status before the eighth went out.
    REQUIRE(device.queuedCycles() == 700'000);

    // The unit was switched off and on, and something else set its mode: 30 ms later it
    // reads idle with pkgCount 0, so no abort is sent, and the old count must not hold the
    // reset back.
    script.clock.now += 30'000;
    script.close();
    script.usbOpen();
    script.configuration(1);
    script.claim();
    script.status(Unit::idle());
    script.status(Unit::idle());
    script.out();

    OpenParams params;
    params.sockets = {false, false, true, false};
    const std::int64_t start = script.clock.now;
    CHECK(device.open(params) == DeviceResult::Ok);
    CHECK(script.clock.now == start);
    CHECK(device.stats().busy == 0);
    CHECK(device.stats().aborts == 0);
    CHECK(device.reckonedPending() == 1);  // the reset's own package
    CHECK(device.queuedCycles() == 0);
    CHECK(device.position() == 800'000);
    script.close();
}

TEST_CASE("hardsid: device: abort is sent only when pkgCount isn't 0")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    SUBCASE("nothing received since the last abort: no block")
    {
        script.status(0);
        CHECK(device.abort() == DeviceResult::Ok);
        CHECK(script.sent.empty());
        CHECK(device.lastAbortUs() == -1);
    }
    SUBCASE("queued: the block, then a poll to 0")
    {
        Unit unit = Unit::idle();
        unit.receive(2);
        script.status(unit);
        script.out();
        unit.abortBlock();
        script.status(unit);
        unit.abortDone();
        script.status(unit);
        CHECK(device.abort() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
        CHECK(device.lastAbortUs() == hardsid::pollIntervalUs);
    }
    SUBCASE("an idle unit whose pkgCount isn't 0 gets the block too: the words of run 8")
    {
        // Run 7 left it idle on its last slot with 12 received. The block took 0x3800.
        script.status(12, 0x0081, 0x3600, 0x3800);
        script.out();
        script.status(0xFFFF, 0x0081, 0x3600, 0x3800);
        script.status(0, 0x0081, 0x3800, 0x3A00);
        CHECK(device.abort() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
        CHECK(device.stats().aborts == 1);
        CHECK(device.packagesInUnit() == 1);
        CHECK(device.queueEmpty());

        // And the unit is as good as any idle one: the next package goes out.
        const DeviceOp op = delayOp(5000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(0, 0x0081, 0x3800, 0x3A00);
        script.out();
        CHECK(device.flush() == DeviceResult::Ok);
    }
    SUBCASE("it drops what wasn't sent yet")
    {
        const DeviceOp op = writeOp(8, 2, 0x18, 0x0F);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        REQUIRE(device.hasUnsent());
        script.status(0);
        CHECK(device.abort() == DeviceResult::Ok);
        CHECK_FALSE(device.hasUnsent());
        CHECK(device.flush() == DeviceResult::Ok);  // nothing left: no I/O
        CHECK(script.sent.empty());
    }
    script.close();
}

TEST_CASE("hardsid: device: pkgCount's 16 bits running over don't stop the sends or an abort (#423)")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    // 65,535 packages since the last abort: 16 min 22 s of play. Refusing at 0xFFFF
    // stopped the unit for good, since nothing more went out to move the count on.
    Unit unit = Unit::idle();
    unit.receive(3);
    unit.pkgCount = hardsid::pkgCountAborting;
    const DeviceOp op = delayOp(5000);
    REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
    script.status(unit);
    script.out();
    CHECK(device.flush() == DeviceResult::Ok);
    CHECK(script.sent.size() == 1);
    CHECK(device.stats().busy == 0);

    // One more and it reads 0 with packages queued: an abort still sends its block.
    unit.receive();
    unit.pkgCount = 0;
    REQUIRE(unit.inUnit() == 4);
    script.status(unit);
    script.out();
    unit.abortBlock();
    script.status(unit);
    unit.abortDone();
    script.status(unit);
    CHECK(device.abort() == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 2);
    CHECK(script.sent[1] == bytesOf(hardsid::abortBlock()));
    CHECK(device.stats().aborts == 1);
    script.close();
}

TEST_CASE("hardsid: device: an abort that doesn't empty the queue fails after the poll time")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    script.status(5);
    script.out();
    // Neither 0xFFFF nor 0: whatever that would be, it isn't a finished abort.
    const Bytes stuck = statusBytes(5, 0x0081);
    ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
        .IN_SEQUENCE(script.order)
        .LR_SIDE_EFFECT(std::copy(stuck.begin(), stuck.end(), _2.begin()))
        .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
    script.close();

    const std::int64_t start = script.clock.now;
    CHECK(device.abort() == DeviceResult::Failed);
    CHECK(device.failure() == DeviceFailure::AbortTimeout);
    CHECK(device.state() == DeviceState::Failed);
    CHECK(script.clock.now - start >= 500'000);
    CHECK(script.clock.now - start < 500'000 + hardsid::pollIntervalUs);
}

TEST_CASE("hardsid: device: a package goes out with 7 in the unit and not with 8")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    const DeviceOp ops[] = {delayOp(5000), writeOp(8, 3, 0x04, 0x21)};
    const std::vector<Bytes> expected = encode(ops);
    REQUIRE(expected.size() == 1);
    // Into the open package: no status read, no send.
    CHECK(device.submit(ops) == hardsid::SubmitResult{DeviceResult::Ok, 2});
    CHECK(device.stats().statusReads == 1);

    Unit unit = Unit::idle();
    SUBCASE("at the ring's base") {}
    SUBCASE("across the ring's wrap from 0x3E00 to 0x2000")
    {
        unit = Unit::idleAt(0x3400);
    }
    unit.receive(8);
    REQUIRE(unit.inUnit() == 8);
    script.status(unit);
    CHECK(device.flush() == DeviceResult::Busy);
    CHECK(device.packagesInUnit() == 8);
    CHECK(device.hasUnsent());
    CHECK(script.sent.empty());
    CHECK(device.stats().busy == 1);
    CHECK(device.state() == DeviceState::Ready);

    // pkgCount stays at what was received: it plays no part.
    unit.finish();
    REQUIRE(unit.inUnit() == 7);
    REQUIRE(unit.pkgCount == 8);
    script.status(unit);
    script.out();
    CHECK(device.flush() == DeviceResult::Ok);
    CHECK(device.packagesInUnit() == 7);
    CHECK_FALSE(device.hasUnsent());
    REQUIRE(script.sent.size() == 1);
    CHECK(script.sent[0] == expected[0]);
    CHECK(device.stats().packagesSent == 1);
    CHECK(device.stats().cyclesSent == 5008);
    CHECK(device.stats().writesSent == 1);

    // Nothing to send: no status read either.
    CHECK(device.flush() == DeviceResult::Ok);
    script.close();
}

TEST_CASE("hardsid: device: submit sends a package when it fills, and stops at Busy")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    // 127 writes with a delay each fill shape A's 254 words.
    std::vector<DeviceOp> ops;
    for (int i = 0; i < 300; ++i) {
        ops.push_back(writeOp(8, 2, 0x02, static_cast<std::uint8_t>(i)));
    }
    const std::vector<Bytes> expected = encode(ops);
    REQUIRE(expected.size() == 3);

    Unit unit = Unit::idle();
    script.status(unit);
    script.out();
    unit.receive();
    // The second package is due, and refused: eight in the unit at that moment.
    Unit full = unit;
    full.receive(7);
    script.status(full);
    const hardsid::SubmitResult first = device.submit(ops);
    CHECK(first.result == DeviceResult::Busy);
    // Two packages of 127, and the op that found the second one full: the encoder holds
    // it over for the third and never hands it back.
    CHECK(first.accepted == 255);

    script.status(unit);
    script.out();
    unit.receive();
    const hardsid::SubmitResult second =
        device.submit(std::span<const DeviceOp>(ops).subspan(first.accepted));
    CHECK(second == hardsid::SubmitResult{DeviceResult::Ok, 300 - 255});

    script.status(unit);
    script.out();
    CHECK(device.flush() == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 3);
    CHECK(script.sent[0] == expected[0]);
    CHECK(script.sent[1] == expected[1]);
    CHECK(script.sent[2] == expected[2]);
    CHECK(device.stats().writesSent == 300);
    script.close();
}

TEST_CASE("hardsid: device: the reckoning stops a ninth package whatever the status says")
{
    const auto sendOne = [](HardSidDevice& device) {
        const DeviceOp op = delayOp(100'000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        return device.flush();
    };

    SUBCASE("on")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        openWarm(script, device);
        for (int i = 0; i < 8; ++i) {
            script.status(0);  // a status that never shows what was sent
            script.out();
            REQUIRE(sendOne(device) == DeviceResult::Ok);
        }
        CHECK(device.reckonedPending() == 8);
        script.status(0);
        CHECK(sendOne(device) == DeviceResult::Busy);
        CHECK(script.sent.size() == 8);

        // The first of them ends 100 ms after it was sent.
        script.clock.now += 100'000;
        CHECK(device.reckonedPending() == 7);
        script.status(0);
        script.out();
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent.size() == 9);
        script.close();
    }
    SUBCASE("off")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        openWarm(script, device, PackageShape::A, false);
        for (int i = 0; i < 9; ++i) {
            script.status(0);
            script.out();
            REQUIRE(sendOne(device) == DeviceResult::Ok);
        }
        script.close();
    }
}

TEST_CASE("hardsid: device: three timeouts in a row mean a wedged unit")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    Status status;

    script.statusFails(UsbResult::Timeout);
    CHECK(device.readStatus(status) == DeviceResult::Timeout);
    script.statusFails(UsbResult::Timeout);
    CHECK(device.readStatus(status) == DeviceResult::Timeout);
    CHECK(device.state() == DeviceState::Ready);

    SUBCASE("the third closes it")
    {
        script.statusFails(UsbResult::Timeout);
        script.close();
        CHECK(device.readStatus(status) == DeviceResult::Failed);
        CHECK(device.state() == DeviceState::Failed);
        CHECK(device.failure() == DeviceFailure::NotResponding);
        CHECK(device.stats().timeouts == 3);
    }
    SUBCASE("an answer in between starts the count again")
    {
        script.status(0);
        CHECK(device.readStatus(status) == DeviceResult::Ok);
        script.statusFails(UsbResult::Timeout);
        CHECK(device.readStatus(status) == DeviceResult::Timeout);
        script.statusFails(UsbResult::Timeout);
        CHECK(device.readStatus(status) == DeviceResult::Timeout);
        CHECK(device.state() == DeviceState::Ready);
        script.close();
    }
    SUBCASE("a send that times out with nothing sent keeps its package for the next try")
    {
        const DeviceOp op = delayOp(1000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(0);
        script.out(hardsid::packageSize, UsbTransfer{UsbResult::Timeout, 0});
        CHECK(device.flush() == DeviceResult::Timeout);
        CHECK(device.hasUnsent());
        script.status(0);
        script.out(hardsid::packageSize, UsbTransfer{UsbResult::Timeout, 0});
        CHECK(device.flush() == DeviceResult::Timeout);
        script.status(0);
        script.out();
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(device.stats().packagesSent == 1);
        REQUIRE(script.sent.size() == 3);
        CHECK(script.sent[0] == script.sent[2]);
        script.close();
    }
    SUBCASE("three sends time out while the status still answers")
    {
        const DeviceOp op = delayOp(1000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        for (int i = 0; i < 2; ++i) {
            script.status(0);
            script.out(hardsid::packageSize, UsbTransfer{UsbResult::Timeout, 0});
            CHECK(device.flush() == DeviceResult::Timeout);
        }
        script.status(0);
        script.out(hardsid::packageSize, UsbTransfer{UsbResult::Timeout, 0});
        script.close();
        CHECK(device.flush() == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::NotResponding);
    }
}

TEST_CASE("hardsid: device: an unplug closes the device")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    SUBCASE("seen by a status read")
    {
        script.statusFails(UsbResult::Gone);
        script.close();
        Status status;
        CHECK(device.readStatus(status) == DeviceResult::Gone);
        CHECK(device.state() == DeviceState::NotConnected);
    }
    SUBCASE("seen in the middle of a send: the rest isn't tried")
    {
        const DeviceOp op = delayOp(1000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(0);
        script.out(hardsid::packageSize, UsbTransfer{UsbResult::Gone, 128});
        script.close();
        CHECK(device.flush() == DeviceResult::Gone);
        CHECK(device.state() == DeviceState::NotConnected);
        CHECK_FALSE(device.hasUnsent());
        CHECK(device.stats().packagesSent == 0);
    }
    SUBCASE("seen by the wait for an empty queue")
    {
        script.status(2, 0x0081, 0x2000, 0x2400);  // two in the unit
        script.statusFails(UsbResult::Gone);
        script.close();
        CHECK(device.waitEmpty(500) == DeviceResult::Gone);
    }
}

TEST_CASE("hardsid: device: a package that stops part-way gets exactly its rest")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    const DeviceOp ops[] = {writeOp(8, 2, 0x00, 0xD6), writeOp(8, 2, 0x01, 0x1C), delayOp(15'000)};
    const Bytes whole = encode(ops).at(0);
    REQUIRE(device.submit(ops).result == DeviceResult::Ok);
    script.status(0);

    SUBCASE("a timeout that reports 200 bytes: the other 312 follow")
    {
        script.out(512, UsbTransfer{UsbResult::Timeout, 200});
        script.out(312);
        CHECK(device.flush() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 2);
        CHECK(script.sent[0] == whole);
        CHECK(script.sent[1] == Bytes(whole.begin() + 200, whole.end()));
        CHECK(device.stats().partialSends == 1);
        CHECK(device.stats().packagesSent == 1);
        CHECK(device.stats().timeouts == 0);
        CHECK(device.state() == DeviceState::Ready);
        script.close();
    }
    SUBCASE("a timeout that reports all 512 bytes: complete, and no empty transfer follows")
    {
        // A rest of nothing would go out as a zero-length packet. The script expects no
        // second bulk OUT, so one would fail here.
        script.out(512, UsbTransfer{UsbResult::Timeout, 512});
        CHECK(device.flush() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == whole);
        CHECK(device.stats().partialSends == 0);
        CHECK(device.stats().packagesSent == 1);
        CHECK(device.stats().transfersOut == 1);
        CHECK(device.stats().timeouts == 0);
        CHECK_FALSE(device.hasUnsent());
        CHECK(device.state() == DeviceState::Ready);
        script.close();
    }
    SUBCASE("a short transfer without an error: the same")
    {
        script.out(512, UsbTransfer{UsbResult::Ok, 64});
        script.out(448);
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent[1] == Bytes(whole.begin() + 64, whole.end()));
        script.close();
    }
    SUBCASE("the rest fails: failed and closed, with one try only")
    {
        script.out(512, UsbTransfer{UsbResult::Timeout, 200});
        script.out(312, UsbTransfer{UsbResult::Timeout, 100});
        script.close();
        CHECK(device.flush() == DeviceResult::Failed);
        CHECK(device.failure() == DeviceFailure::PartialSend);
        CHECK(device.state() == DeviceState::Failed);
        CHECK_FALSE(device.hasUnsent());
        CHECK(device.stats().packagesSent == 0);

        // The way back is the whole open sequence, which aborts whatever the unit made of
        // half a package: here pkgCount says 1.
        script.usbOpen();
        script.configuration(1);
        script.claim();
        script.status(1);
        script.out();
        script.status(0);
        CHECK(device.open({}) == DeviceResult::Ok);
        CHECK(script.sent.back() == bytesOf(hardsid::abortBlock()));
        CHECK(device.failure() == DeviceFailure::None);
        script.close();
    }
    SUBCASE("the rest meets an unplug")
    {
        script.out(512, UsbTransfer{UsbResult::Timeout, 200});
        script.out(312, UsbTransfer{UsbResult::Gone, 0});
        script.close();
        CHECK(device.flush() == DeviceResult::Gone);
    }
}

TEST_CASE("hardsid: device: a transfer error with nothing sent fails the device")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    const DeviceOp op = delayOp(1000);
    REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
    script.status(0);
    script.out(512, UsbTransfer{UsbResult::Stall, 0});
    script.close();
    CHECK(device.flush() == DeviceResult::Failed);
    CHECK(device.failure() == DeviceFailure::Transfer);
    CHECK(device.lastUsbResult() == UsbResult::Stall);
}

TEST_CASE("hardsid: device: shape B packages are full, and the vendor's shape goes four at a time")
{
    SUBCASE("shape B")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        openWarm(script, device, PackageShape::B);
        const DeviceOp ops[] = {writeOp(8, 3, 0x18, 0x0F), delayOp(15'000)};
        const Bytes expected = encode(ops, PackageShape::B).at(0);
        REQUIRE(device.submit(ops).result == DeviceResult::Ok);
        script.status(0);
        script.out();
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent[0] == expected);
        // 256 words and no end marker: the last word is a delay.
        CHECK(script.sent[0][511] == hardsid::commandDelayLow);
        script.close();
    }
    SUBCASE("the vendor's shape")
    {
        Script script;
        HardSidDevice device(script.usb, script.clock);
        openWarm(script, device, PackageShape::Stream);
        // 128 writes with a delay each are 256 words: one full package.
        std::vector<DeviceOp> ops;
        for (int i = 0; i < 4 * 128 + 10; ++i) {
            ops.push_back(writeOp(100, 2, 0x02, static_cast<std::uint8_t>(i)));
        }
        const std::vector<Bytes> expected = encode(ops, PackageShape::Stream);
        REQUIRE(expected.size() == 5);

        // Four packages are four slots: room for them only with 4 in the unit or fewer.
        Unit unit = Unit::idle();
        unit.receive(5);
        script.status(unit);
        const hardsid::SubmitResult first = device.submit(ops);
        CHECK(first.result == DeviceResult::Busy);
        CHECK(script.sent.empty());

        unit.finish();
        REQUIRE(unit.inUnit() == 4);
        script.status(unit);
        script.out(hardsid::vendorTransferSize);
        unit.receive(4);
        REQUIRE(unit.inUnit() == 8);
        const hardsid::SubmitResult second =
            device.submit(std::span<const DeviceOp>(ops).subspan(first.accepted));
        CHECK(second.result == DeviceResult::Ok);
        CHECK(first.accepted + second.accepted == ops.size());
        REQUIRE(script.sent.size() == 1);
        Bytes four;
        for (int i = 0; i < 4; ++i) {
            four.insert(four.end(), expected[i].begin(), expected[i].end());
        }
        CHECK(script.sent[0] == four);
        CHECK(device.stats().packagesSent == 4);

        // The flush: the part-filled package alone, with its end marker.
        script.clock.now += 1'000'000;
        unit.finish(8);
        script.status(unit);
        script.out(hardsid::packageSize);
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent[1] == expected[4]);
        script.close();
    }
}

TEST_CASE("hardsid: device: a vendor-shape flush sends what is closed as one shorter transfer")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device, PackageShape::Stream);

    const auto writes = [](int count) {
        std::vector<DeviceOp> ops;
        for (int i = 0; i < count; ++i) {
            ops.push_back(writeOp(100, 2, 0x02, static_cast<std::uint8_t>(i)));
        }
        return ops;
    };
    const auto joined = [](const std::vector<Bytes>& packages) {
        Bytes all;
        for (const Bytes& package : packages) {
            all.insert(all.end(), package.begin(), package.end());
        }
        return all;
    };

    SUBCASE("two full packages and a part-filled one: 1,536 bytes, under the fill rule for three")
    {
        const std::vector<DeviceOp> ops = writes(2 * 128 + 10);
        const std::vector<Bytes> expected = encode(ops, PackageShape::Stream);
        REQUIRE(expected.size() == 3);
        // Short of a transfer's four: nothing is read or sent yet.
        CHECK(device.submit(ops) == hardsid::SubmitResult{DeviceResult::Ok, ops.size()});
        CHECK(device.stats().statusReads == 1);

        Unit unit = Unit::idle();
        unit.receive(6);
        script.status(unit);  // 6 + 3 would be 9 in the unit
        CHECK(device.flush() == DeviceResult::Busy);
        CHECK(script.sent.empty());
        CHECK(device.hasUnsent());

        unit.finish();
        script.status(unit);
        script.out(3 * hardsid::packageSize);
        CHECK(device.flush() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == joined(expected));
        // Only the last, part-filled one has the end marker.
        CHECK(script.sent[0][511] != 0xFF);
        CHECK(script.sent[0][1023] != 0xFF);
        CHECK(script.sent[0][1024 + 40] == 0xFF);  // after its 10 delay and write pairs
        CHECK(script.sent[0][1024 + 41] == 0xFF);
        CHECK(device.stats().packagesSent == 3);
        CHECK(device.stats().transfersOut == 1);
        CHECK(device.stats().writesSent == ops.size());
        CHECK_FALSE(device.hasUnsent());
    }
    SUBCASE("one full package and a part-filled one: 1,024 bytes")
    {
        const std::vector<DeviceOp> ops = writes(128 + 1);
        const std::vector<Bytes> expected = encode(ops, PackageShape::Stream);
        REQUIRE(expected.size() == 2);
        REQUIRE(device.submit(ops).result == DeviceResult::Ok);
        script.status(0);
        script.out(2 * hardsid::packageSize);
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent[0] == joined(expected));
        CHECK(device.stats().packagesSent == 2);
    }
    SUBCASE("exactly two full packages: 1,024 bytes with no end marker at all")
    {
        const std::vector<DeviceOp> ops = writes(2 * 128);
        REQUIRE(device.submit(ops).result == DeviceResult::Ok);
        script.status(0);
        script.out(2 * hardsid::packageSize);
        CHECK(device.flush() == DeviceResult::Ok);
        CHECK(script.sent[0] == joined(encode(ops, PackageShape::Stream)));
        CHECK(script.sent[0][1023] == 0x42);  // the last write's command: socket 2, $02
        CHECK(device.stats().packagesSent == 2);
    }
    script.close();
}

// One package of a single delay, sent to a unit that has room: the status read before the
// send shows the unit as it is, and afterwards the unit has the package.
void sendDelay(Script& script, HardSidDevice& device, Unit& unit, std::uint32_t cycles)
{
    const DeviceOp op = delayOp(cycles);
    REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
    script.status(unit);
    script.out();
    REQUIRE(device.flush() == DeviceResult::Ok);
    unit.receive();
}

void readStatus(Script& script, HardSidDevice& device, const Unit& unit)
{
    Status status;
    script.status(unit);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    REQUIRE(status.playCursor == unit.play);
}

TEST_CASE("hardsid: device: the position follows the play cursor, to one package")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    Unit unit = Unit::idle();
    for (const std::uint32_t cycles : {1000u, 2000u, 3000u}) {
        sendDelay(script, device, unit, cycles);
    }
    CHECK(device.stats().cyclesSent == 6000);
    // As of the last status: read before the third package went out, with the first one
    // running and the second behind it.
    CHECK(device.position() == 0);
    CHECK(device.queuedCycles() == 3000);

    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 3);
    CHECK(device.lastStatus().playCursor == 0x2000);  // where the first one landed
    CHECK(device.position() == 0);
    CHECK(device.queuedCycles() == 6000);

    // The cursor goes on to the second: the first counts as executed.
    script.clock.now += 1000;
    unit.finish();
    readStatus(script, device, unit);
    CHECK(device.position() == 1000);
    CHECK(device.queuedCycles() == 5000);

    script.clock.now += 2000;
    unit.finish();
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.position() == 3000);
    CHECK(device.queuedCycles() == 3000);
    CHECK_FALSE(device.queueEmpty());

    // The cursor stays on the last package's slot when it ends, so only the reckoning
    // can say that it has: 3,000 cycles after it began.
    script.clock.now += 2999;
    readStatus(script, device, unit);
    CHECK(device.position() == 3000);
    CHECK_FALSE(device.queueEmpty());
    script.clock.now += 1;
    unit.finish();
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.position() == 6000);
    CHECK(device.queuedCycles() == 0);
    CHECK(device.queueEmpty());

    // An abort drops what is queued; the timeline goes on from everything sent.
    sendDelay(script, device, unit, 4000);
    sendDelay(script, device, unit, 5000);
    script.status(unit);
    script.out();
    unit.abortBlock();
    script.status(unit);
    unit.abortDone();
    script.status(unit);
    REQUIRE(device.abort() == DeviceResult::Ok);
    CHECK(device.position() == 15'000);
    CHECK(device.queuedCycles() == 0);
    CHECK(device.reckonedPending() == 0);
    // The abort block's own slot: one in the unit, and none of ours.
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.queueEmpty());

    readStatus(script, device, unit);
    CHECK(device.position() == 15'000);

    // The first package after the abort takes the place of the abort's slot.
    sendDelay(script, device, unit, 700);
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.position() == 15'000);
    CHECK(device.queuedCycles() == 700);
    script.close();
}

TEST_CASE("hardsid: device: the position never steps back between a send and the cursor's move")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    Unit unit = Unit::idle();
    sendDelay(script, device, unit, 1000);
    script.clock.now += 1000;
    unit.finish();
    readStatus(script, device, unit);
    REQUIRE(device.position() == 1000);
    REQUIRE(device.queueEmpty());

    // The next package has arrived (circ moved at once), but this status still has the
    // play cursor on the slot it rested on: two in the unit, one of them long executed.
    const DeviceOp op = delayOp(2000);
    REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
    script.status(unit);
    script.out();
    REQUIRE(device.flush() == DeviceResult::Ok);
    Unit lagging = unit;
    lagging.circ = Unit::slotAfter(unit.circ);
    ++lagging.pkgCount;
    REQUIRE(lagging.inUnit() == 2);
    readStatus(script, device, lagging);
    CHECK(device.position() == 1000);
    CHECK(device.queuedCycles() == 2000);
    CHECK_FALSE(device.queueEmpty());
    CHECK(device.cursorStillUs() == 0);

    unit.receive();
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.position() == 1000);
    CHECK(device.queuedCycles() == 2000);
    script.close();
}

TEST_CASE("hardsid: device: what another process left in the unit is none of this device's")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.usbOpen();
    script.configuration(1);
    script.claim();
    REQUIRE(device.claim() == DeviceResult::Ok);

    // A new process finds the unit with three packages to go, of 40 received.
    Unit unit = Unit::idleAt(0x2C00);
    unit.receive(40);
    unit.finish(37);
    REQUIRE(unit.inUnit() == 3);
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 3);
    CHECK(device.position() == 0);
    CHECK(device.queuedCycles() == 0);
    CHECK(device.reckonedPending() == 0);
    CHECK_FALSE(device.queueEmpty());

    // With one left, the cursors can't tell a running package from a finished one, and
    // the reckoning knows nothing of it: "empty". The open sequence doesn't go by this:
    // pkgCount isn't 0, so it aborts.
    unit.finish(2);
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.queueEmpty());
    script.close();
}

TEST_CASE("hardsid: device: the queue is empty with one slot left and the last package over")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    // Idle: the play cursor rests one slot behind.
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.queueEmpty());

    // Two in the unit aren't empty, though the reckoning knows of none.
    Unit other = Unit::idle();
    other.receive(2);
    readStatus(script, device, other);
    CHECK(device.reckonedPending() == 0);
    CHECK_FALSE(device.queueEmpty());

    Unit unit = Unit::idle();
    sendDelay(script, device, unit, 10'000);
    // No status since the send: the reckoning alone says no.
    CHECK_FALSE(device.queueEmpty());
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.reckonedPending() == 1);
    CHECK_FALSE(device.queueEmpty());

    script.clock.now += 9'999;
    readStatus(script, device, unit);
    CHECK_FALSE(device.queueEmpty());
    script.clock.now += 1;
    unit.finish();
    readStatus(script, device, unit);
    CHECK(device.packagesInUnit() == 1);
    CHECK(device.queueEmpty());

    // A cold unit's equal cursors are empty too.
    readStatus(script, device, Unit::cold());
    CHECK(device.packagesInUnit() == 0);
    CHECK(device.queueEmpty());
    script.close();
}

TEST_CASE("hardsid: device: how long the play cursor stood still with more than one package")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    CHECK(device.cursorStillUs() == 0);

    Unit unit = Unit::idle();
    SUBCASE("one package in the unit: a cursor at rest is what an idle unit looks like")
    {
        unit.receive();
        readStatus(script, device, unit);
        script.clock.now += 900'000;
        readStatus(script, device, unit);
        CHECK(device.packagesInUnit() == 1);
        CHECK(device.cursorStillUs() == 0);
        unit.finish();
        script.clock.now += 900'000;
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 0);
    }
    SUBCASE("three: it counts until the cursor moves")
    {
        unit.receive(3);
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 0);

        script.clock.now += 300'000;
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 300'000);

        script.clock.now += 300'000;
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 600'000);

        script.clock.now += 10'000;
        unit.finish();
        readStatus(script, device, unit);
        CHECK(device.packagesInUnit() == 2);
        CHECK(device.cursorStillUs() == 0);

        script.clock.now += 50'000;
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 50'000);

        // Down to the last one: nothing is waiting behind the cursor any more.
        script.clock.now += 10'000;
        unit.finish();
        readStatus(script, device, unit);
        CHECK(device.packagesInUnit() == 1);
        CHECK(device.cursorStillUs() == 0);
        script.clock.now += 900'000;
        readStatus(script, device, unit);
        CHECK(device.cursorStillUs() == 0);
    }
    script.close();
}

TEST_CASE("hardsid: device: waiting for the queue to empty")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    SUBCASE("it empties: by the cursors first, then by the reckoning")
    {
        Unit unit = Unit::idle();
        sendDelay(script, device, unit, 3000);
        sendDelay(script, device, unit, 3000);
        // Polled every 2 ms: two in the unit at 0 and at 2 ms; one, still running, at
        // 4 ms; over at 6 ms.
        script.status(unit);
        script.status(unit);
        unit.finish();
        script.status(unit);
        script.status(unit);
        const std::int64_t start = script.clock.now;
        CHECK(device.waitEmpty(500) == DeviceResult::Ok);
        CHECK(script.clock.sleeps == 3);
        CHECK(script.clock.now - start == 6000);
        CHECK(device.queueEmpty());
        CHECK(device.position() == 6000);
    }
    SUBCASE("it doesn't: a timeout, and the device stays open")
    {
        const Bytes busy = statusBytes(2, 0x0081, 0x2000, 0x2400);
        ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
            .IN_SEQUENCE(script.order)
            .LR_SIDE_EFFECT(std::copy(busy.begin(), busy.end(), _2.begin()))
            .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
        CHECK(device.waitEmpty(100) == DeviceResult::Timeout);
        CHECK(device.state() == DeviceState::Ready);
    }
    script.close();
}

// --- The reckoning against a unit whose clock isn't the host's ---------------------------

// A unit that runs by itself on the test's clock, at a rate of the test's choosing: it
// executes the delays of the packages it gets and answers with `Unit`'s status words. For
// the long runs, where a script of single calls would be the test's own guess of what the
// device does.
class RunningUnit final : public hardsid::UsbTransport {
public:
    RunningUnit(FakeClock& clock, double usPerCycle) : clock_(clock), usPerCycle_(usPerCycle) {}

    UsbResult open() override { return UsbResult::Ok; }
    UsbResult configuration(int& value) override
    {
        value = hardsid::usbConfiguration;
        return UsbResult::Ok;
    }
    UsbResult setConfiguration(int) override { return UsbResult::Ok; }
    UsbResult claim(int) override { return UsbResult::Ok; }
    void close() noexcept override {}

    // What the unit does wrong from now on (#312).
    enum class Fault {
        None,
        Unplugged,  // every transfer says Gone
        Deaf,       // every transfer times out
        OutDeaf,    // the status answers, every send times out
        Frozen      // it takes packages and answers, but executes nothing more
    };
    Fault fault = Fault::None;
    unsigned outs = 0;  // transfers asked for, whatever came of them
    unsigned ins = 0;

    UsbTransfer bulkOut(std::uint8_t, std::span<const std::uint8_t> data, unsigned) override
    {
        ++outs;
        if (fault == Fault::Unplugged) {
            return {UsbResult::Gone, 0};
        }
        if (fault == Fault::Deaf || fault == Fault::OutDeaf) {
            return {UsbResult::Timeout, 0};
        }
        run();
        for (std::size_t at = 0; at + hardsid::packageSize <= data.size(); at += hardsid::packageSize) {
            // The two command blocks, as the unit takes them (runs 5-10): an abort drops
            // what is queued at once here (6-12 ms on the unit), a mode block sets the mode.
            if (data[at] == 0xFF && data[at + 1] == 0xFF) {
                ends_.clear();
                lastEnd_ = static_cast<double>(clock_.now);
                if (data[at + 2] == 0xFF && data[at + 3] == 0xFF) {
                    unit.abortBlock();
                    unit.abortDone();
                    ++aborts;
                } else {
                    unit.modeBlock();
                }
                continue;
            }
            double cycles = 0;
            for (std::size_t word = 0; word < hardsid::wordsPerPackage; ++word) {
                const std::uint8_t value = data[at + 2 * word];
                const std::uint8_t command = data[at + 2 * word + 1];
                if (command == hardsid::commandEnd) {
                    break;
                }
                if (command == hardsid::commandDelayLow) {
                    cycles += value;
                } else if (command == hardsid::commandDelayHigh) {
                    cycles += value * 256.0;
                }
            }
            REQUIRE(unit.inUnit() < hardsid::ringPackages - 1);  // never near a full ring
            const double start = std::max(lastEnd_, static_cast<double>(clock_.now));
            lastEnd_ = start + cycles * usPerCycle_;
            ends_.push_back(lastEnd_);
            unit.receive();
            mostInUnit = std::max(mostInUnit, unit.inUnit());
        }
        return {UsbResult::Ok, data.size()};
    }

    UsbTransfer bulkIn(std::uint8_t, std::span<std::uint8_t> data, unsigned) override
    {
        ++ins;
        if (fault == Fault::Unplugged) {
            return {UsbResult::Gone, 0};
        }
        if (fault == Fault::Deaf) {
            return {UsbResult::Timeout, 0};
        }
        run();
        const Bytes bytes = unit.bytes();
        std::copy(bytes.begin(), bytes.end(), data.begin());
        return {UsbResult::Ok, hardsid::statusSize};
    }

    // Up to now on the clock: what has ended, has.
    void run()
    {
        if (fault == Fault::Frozen) {
            return;
        }
        while (!ends_.empty() && ends_.front() <= static_cast<double>(clock_.now)) {
            ends_.erase(ends_.begin());
            unit.finish();
        }
    }
    // Switched off and on: an idle unit that holds nothing.
    void powerCycle()
    {
        fault = Fault::None;
        unit = Unit::idle();
        ends_.clear();
        lastEnd_ = 0;
    }
    // When the last package it got ends.
    std::int64_t lastEndUs() const { return static_cast<std::int64_t>(lastEnd_); }

    Unit unit = Unit::idle();
    unsigned mostInUnit = 0;
    unsigned aborts = 0;

private:
    FakeClock& clock_;
    double usPerCycle_;
    std::vector<double> ends_;
    double lastEnd_ = 0;
};

// Sends `packages` of one 10,000-cycle delay as fast as the device lets them go, polling
// every 2 ms while it says Busy. Returns the fewest packages the unit had left to run at
// any poll after the first eight were in.
unsigned streamTo(RunningUnit& usb, FakeClock& clock, HardSidDevice& device, int packages)
{
    unsigned fewest = hardsid::ringPackages;
    for (int sent = 0; sent < packages;) {
        const DeviceOp op = delayOp(10'000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        for (;;) {
            const DeviceResult result = device.flush();
            if (result == DeviceResult::Ok) {
                break;
            }
            REQUIRE(result == DeviceResult::Busy);
            clock.sleepUs(hardsid::pollIntervalUs);
            usb.run();
            fewest = std::min(fewest, usb.unit.live);
        }
        ++sent;
    }
    return fewest;
}

TEST_CASE("hardsid: device: the reckoning follows a unit that isn't at 1 MHz")
{
    FakeClock clock;
    constexpr int packages = 2000;  // 20 s: 0.5 % of it is ten packages

    SUBCASE("a fast unit isn't held to the host's clock by the guard")
    {
        // 0.5 % fast. Left alone, the reckoning would fall 100 ms behind it, hold 8
        // packages for pending that the unit has long executed, and starve it.
        RunningUnit usb(clock, 0.995);
        HardSidDevice device(usb, clock);
        REQUIRE(device.open({}) == DeviceResult::Ok);
        const unsigned fewest = streamTo(usb, clock, device, packages);
        CHECK(fewest >= 6);
        CHECK(usb.mostInUnit == hardsid::maxPendingPackages);
        // And the end is told within a poll or two of the unit's.
        REQUIRE(device.waitEmpty(1000) == DeviceResult::Ok);
        CHECK(clock.now >= usb.lastEndUs());
        CHECK(clock.now - usb.lastEndUs() < 10'000);
        CHECK(device.position() == device.stats().cyclesSent);
    }
    SUBCASE("a slow unit's last package isn't taken for over while it runs")
    {
        // 0.5 % slow. Left alone, the reckoning would be 100 ms ahead of it at the end,
        // and call the queue empty as soon as the cursors read one package.
        RunningUnit usb(clock, 1.005);
        HardSidDevice device(usb, clock);
        REQUIRE(device.open({}) == DeviceResult::Ok);
        const unsigned fewest = streamTo(usb, clock, device, packages);
        CHECK(fewest >= 7);
        CHECK(usb.mostInUnit == hardsid::maxPendingPackages);
        REQUIRE(device.waitEmpty(1000) == DeviceResult::Ok);
        // Good to a poll: the last correction came up to 2 ms before the package began.
        CHECK(clock.now - usb.lastEndUs() > -2'200);
        CHECK(clock.now - usb.lastEndUs() < 2'200);
    }
    SUBCASE("at exactly 1 MHz nothing is corrected")
    {
        RunningUnit usb(clock, 1.0);
        HardSidDevice device(usb, clock);
        REQUIRE(device.open({}) == DeviceResult::Ok);
        const unsigned fewest = streamTo(usb, clock, device, 200);
        CHECK(fewest >= 7);
        REQUIRE(device.waitEmpty(1000) == DeviceResult::Ok);
        CHECK(clock.now - usb.lastEndUs() >= 0);
        CHECK(clock.now - usb.lastEndUs() < hardsid::pollIntervalUs);
    }
}

TEST_CASE("hardsid: device: a status that reads low can't talk the guard away")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    // Eight packages of a second each, sent to a unit whose status goes on reading idle.
    for (int i = 0; i < 8; ++i) {
        const DeviceOp op = delayOp(1'000'000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(0);
        script.out();
        REQUIRE(device.flush() == DeviceResult::Ok);
    }
    const DeviceOp op = delayOp(1'000'000);
    REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
    // 100 polls over 200 ms, each allowed to move the end times by 15 us: the first of the
    // eight still has 0.8 s to run by the reckoning, and nothing goes out.
    for (int i = 0; i < 100; ++i) {
        script.clock.now += hardsid::pollIntervalUs;
        script.status(0);
        CHECK(device.flush() == DeviceResult::Busy);
    }
    CHECK(device.reckonedPending() == 8);
    CHECK(script.sent.size() == 8);
    script.close();
}

TEST_CASE("hardsid: transport: locations and product names")
{
    hardsid::UsbDeviceInfo info;
    info.bus = 1;
    CHECK(info.location() == "1");
    info.ports = {2, 3, 1};
    info.portCount = 3;
    CHECK(info.location() == "1-2.3.1");
    info.bus = 20;
    info.portCount = 1;
    CHECK(info.location() == "20-2");

    CHECK(std::string(hardsid::productName(hardsid::productId4U)) == "HardSID 4U");
    CHECK(hardsid::productName(0x1234) == nullptr);
    CHECK(hardsid::isSupportedProduct(hardsid::productId4U));
    // The whole family since #304.
    CHECK(std::string(hardsid::productName(hardsid::productIdUPlay)) == "HardSID UPlay");
    CHECK(hardsid::isSupportedProduct(hardsid::productIdUPlay));
    CHECK(hardsid::isSupportedProduct(hardsid::productIdUno));
    CHECK_FALSE(hardsid::isSupportedProduct(0x8583));
}

// --- The scheduler on the real driver ----------------------------------------------------

TEST_CASE("hardsid: device: core/sidout's scheduler plays through the driver into a running unit")
{
    // The whole chain short of USB: stream, scheduler, HardSidOutput, HardSidDevice, the
    // package encoder, and a unit that executes on the test's clock. The scheduler's own
    // tests use a simulated SidDevice; this one checks that the driver means the same by
    // position, sentCycles and Busy.
    constexpr double c64Hz = 17'734'475.0 / 18.0;
    constexpr std::int64_t period = 197;  // a write every 197 cycles: 5,000 a second
    FakeClock clock;
    RunningUnit usb(clock, 1.0);
    HardSidDevice device(usb, clock);
    hardsid::HardSidOutput output(device);
    CHECK(output.socketCount() == 4);
    CHECK_FALSE(output.ready());

    const auto stream = std::make_unique<sidout::SidStream>();
    sidout::SidStreamWriter writer(*stream);
    sidout::Scheduler scheduler(*stream, output);
    sidout::SchedulerConfig config;
    config.sockets = {sidout::SocketChip::Mos6581, sidout::SocketChip::Mos6581,
                      sidout::SocketChip::NotUsed, sidout::SocketChip::NotUsed};
    scheduler.configure(config);

    REQUIRE(output.open({true, true, false, false}) == DeviceResult::Ok);
    CHECK(output.ready());
    scheduler.deviceOpened(clock.now * 1000);
    CHECK(writer.beginOwed());

    const sidout::StreamFormat format{985'248'611, 1, {sidout::SidModel::Mos6581}};
    sidout::RegisterImage image{};
    image[0x01] = 0x1D;
    image[0x04] = 0x41;
    image[0x06] = 0xA0;
    image[0x18] = 0x0F;
    REQUIRE(writer.begin(0, format, std::span<const sidout::RegisterImage>(&image, 1)));

    const std::int64_t startUs = clock.now + 20'000;  // running from here
    std::int64_t nextWrite = period;
    std::uint64_t written = 0;
    const auto step = [&] {
        clock.now += 2'000;
        const bool running = clock.now >= startUs;
        const std::int64_t audible =
            running ? std::llround(static_cast<double>(clock.now - startUs) * c64Hz / 1e6) : 0;
        const std::int64_t rendered = audible + std::llround(0.150 * c64Hz);
        for (; nextWrite <= rendered; nextWrite += period) {
            REQUIRE(writer.write(0, static_cast<std::uint64_t>(nextWrite), 0x18,
                                 static_cast<std::uint8_t>(written++ & 0x0F)));
        }
        writer.clock(static_cast<std::uint64_t>(rendered));
        writer.publishClock(running, static_cast<std::uint64_t>(audible), clock.now * 1000);
        scheduler.tick(clock.now * 1000);
        usb.run();
    };

    for (int i = 0; i < 2'500; ++i) {  // five seconds
        step();
    }
    const sidout::SchedulerStatus& status = scheduler.status();
    CHECK(status.state == sidout::SchedulerState::Playing);
    CHECK(status.underruns == 0);
    CHECK(status.lateWrites == 0);
    CHECK(status.droppedRecords == 0);
    CHECK(status.aborts == 0);
    CHECK(status.primes == 1);
    CHECK(usb.mostInUnit <= hardsid::maxPendingPackages);
    CHECK(usb.mostInUnit >= 6);
    // The unit is where the audible clock wants it, to a package.
    CHECK(std::abs(status.driftCycles) <= 16'000);
    // Everything up to audible - P + D went to the unit, bar the open package.
    const double audible = static_cast<double>(clock.now - startUs) * c64Hz / 1e6;
    const double handedOver = (audible + 0.070 * c64Hz) / static_cast<double>(period);
    CHECK(static_cast<double>(device.stats().writesSent) > handedOver - 100.0);
    CHECK(static_cast<double>(device.stats().writesSent) < handedOver + 100.0);

    // The tune's end, past what is queued: the silence follows it, with no abort.
    REQUIRE(writer.end(static_cast<std::uint64_t>(audible + 0.120 * c64Hz)));
    for (int i = 0; i < 200; ++i) {
        step();
    }
    CHECK(status.state == sidout::SchedulerState::Ended);
    CHECK(status.silences == 1);
    CHECK(status.aborts == 0);
    CHECK(usb.unit.live == 0);
    REQUIRE(output.poll() == DeviceResult::Ok);
    CHECK(output.queueEmpty());
    CHECK(output.position() == output.sentCycles());
}

// --- Failures mid-tune, on the real driver (#312) ----------------------------------------

// The chain of the case above with a tune of 5,000 writes a second, stepped 2 ms at a time.
struct TuneChain {
    static constexpr double c64Hz = 17'734'475.0 / 18.0;
    static constexpr std::int64_t period = 197;

    FakeClock clock;
    RunningUnit usb{clock, 1.0};
    HardSidDevice device{usb, clock};
    hardsid::HardSidOutput output{device};
    std::unique_ptr<sidout::SidStream> stream = std::make_unique<sidout::SidStream>();
    sidout::SidStreamWriter writer{*stream};
    sidout::Scheduler scheduler{*stream, output};
    sidout::StreamFormat format{985'248'611, 1, {sidout::SidModel::Mos6581}};
    sidout::RegisterImage image{};
    std::int64_t startUs = 0;
    std::int64_t nextWrite = period;
    std::uint64_t written = 0;

    TuneChain()
    {
        sidout::SchedulerConfig config;
        config.sockets = {sidout::SocketChip::Mos6581, sidout::SocketChip::Mos6581,
                          sidout::SocketChip::NotUsed, sidout::SocketChip::NotUsed};
        scheduler.configure(config);
        image[0x01] = 0x1D;
        image[0x04] = 0x41;
        image[0x18] = 0x0F;
        startUs = clock.now + 20'000;
    }

    std::int64_t audible() const
    {
        return clock.now >= startUs
                   ? std::llround(static_cast<double>(clock.now - startUs) * c64Hz / 1e6) : 0;
    }
    // As the service does after a unit was found: the open sequence, then the scheduler.
    DeviceResult open()
    {
        const DeviceResult result = output.open({true, true, false, false});
        if (result == DeviceResult::Ok) {
            scheduler.deviceOpened(clock.now * 1000);
        }
        return result;
    }
    // The render thread's side of a tick, then the service's.
    void step()
    {
        clock.now += 2'000;
        if (writer.beginOwed()) {
            // Where the tune is heard, with its registers: a new epoch.
            REQUIRE(writer.begin(static_cast<std::uint64_t>(audible()), format,
                                 std::span<const sidout::RegisterImage>(&image, 1)));
        }
        const std::int64_t rendered = audible() + std::llround(0.150 * c64Hz);
        for (; nextWrite <= rendered; nextWrite += period) {
            if (writer.write(0, static_cast<std::uint64_t>(nextWrite), 0x18,
                             static_cast<std::uint8_t>(written & 0x0F))) {
                ++written;
            }
        }
        writer.clock(static_cast<std::uint64_t>(rendered));
        writer.publishClock(clock.now >= startUs, static_cast<std::uint64_t>(audible()),
                            clock.now * 1000);
        if (scheduler.status().state != sidout::SchedulerState::NoDevice) {
            scheduler.tick(clock.now * 1000);
        }
        usb.run();
    }
    void run(int ticks)
    {
        for (int i = 0; i < ticks; ++i) {
            step();
        }
    }
};

TEST_CASE("hardsid: device: a tune plays on past pkgCount's 16 bits, with nothing late, lost or restarted (#423)")
{
    // A soak of the whole chain: about half an hour of this tune without a pause, so the
    // unit's pkgCount reads 0xFFFF on the 65,535th package and wraps to 0 on the next, as
    // it did at 16:22 of Miami Vice on a 4U (where the fill rule then stopped for good).
    TuneChain c;
    REQUIRE(c.open() == DeviceResult::Ok);
    constexpr std::uint64_t past = 65'536 + 2'000;
    bool sawFfff = false;
    for (int tick = 0; c.device.stats().packagesSent < past && tick < 2'000'000; ++tick) {
        c.step();
        sawFfff = sawFfff || c.usb.unit.pkgCount == hardsid::pkgCountAborting;
    }
    REQUIRE(c.device.stats().packagesSent >= past);
    CHECK(sawFfff);
    CHECK(c.usb.unit.pkgCount < 4'000); // wrapped
    const sidout::SchedulerStatus& status = c.scheduler.status();
    CHECK(status.state == sidout::SchedulerState::Playing);
    CHECK(status.underruns == 0);
    CHECK(status.lateWrites == 0);
    CHECK(status.stuckRestarts == 0);
    CHECK(status.aborts == 0);
    CHECK(status.primes == 1);
    CHECK(status.droppedRecords == 0);
    CHECK(status.timeouts == 0);
    CHECK(std::abs(status.driftCycles) <= 16'000);
    CHECK(c.usb.mostInUnit <= hardsid::maxPendingPackages);
    // (An abort after the wrap: "pkgCount's 16 bits running over don't stop the sends or an
    // abort" above. This unit doesn't model the abort block.)
}

// --- Two units through the provider (#424) -------------------------------------------------

// A transport onto a RunningUnit the test keeps, so that each unit's packages can be told
// apart after the provider made and dropped transports for it.
class UnitTransport final : public hardsid::UsbTransport {
public:
    explicit UnitTransport(RunningUnit& unit) : unit_(unit) {}
    UsbResult open() override { return unit_.open(); }
    UsbResult configuration(int& value) override { return unit_.configuration(value); }
    UsbResult setConfiguration(int value) override { return unit_.setConfiguration(value); }
    UsbResult claim(int interfaceNumber) override { return unit_.claim(interfaceNumber); }
    UsbTransfer bulkOut(std::uint8_t endpoint, std::span<const std::uint8_t> data, unsigned timeoutMs) override
    {
        return unit_.bulkOut(endpoint, data, timeoutMs);
    }
    UsbTransfer bulkIn(std::uint8_t endpoint, std::span<std::uint8_t> data, unsigned timeoutMs) override
    {
        return unit_.bulkIn(endpoint, data, timeoutMs);
    }
    void close() noexcept override { unit_.close(); }

private:
    RunningUnit& unit_;
};

// Two 4U Studio Editions on ports 1-1 and 1-2, as at the user's event; the one at 1-2 can be
// listed no more and refused by the system instead (Windows: Code 10, no bandwidth).
class TwoUnitHost final : public hardsid::UsbHost {
public:
    TwoUnitHost(RunningUnit& first, RunningUnit& second, const bool& secondRefused)
        : first_(first), second_(second), secondRefused_(secondRefused)
    {
    }
    UsbResult list(std::vector<hardsid::UsbDeviceInfo>& out) override
    {
        out.clear();
        out.push_back(info(1));
        if (!secondRefused_) {
            out.push_back(info(2));
        }
        return UsbResult::Ok;
    }
    std::unique_ptr<hardsid::UsbTransport> transport(std::string_view location) override
    {
        ++transports;
        return std::make_unique<UnitTransport>(location == "1-2" ? second_ : first_);
    }
    std::vector<hardsid::UnusableUnit> unusable() override
    {
        if (!secondRefused_) {
            return {};
        }
        return {{hardsid::productId4U, hardsid::UnusableReason::NoBandwidth}};
    }
    bool hotplugSupported() const noexcept override { return false; }
    hardsid::HotplugEvents pollHotplug(unsigned) override { return {}; }
    void wake() noexcept override {}

    int transports = 0;

private:
    static hardsid::UsbDeviceInfo info(std::uint8_t port)
    {
        hardsid::UsbDeviceInfo device;
        device.vendorId = hardsid::vendorId;
        device.productId = hardsid::productId4U;
        device.bus = 1;
        device.ports[0] = port;
        device.portCount = 1;
        return device;
    }
    RunningUnit& first_;
    RunningUnit& second_;
    const bool& secondRefused_;
};

TEST_CASE("hardsid: provider: two 4Us by port, the next one between tunes, and one refused (#424)")
{
    FakeClock clock;
    RunningUnit first(clock, 1.0);
    RunningUnit second(clock, 1.0);
    bool secondRefused = false;
    TwoUnitHost* host = nullptr;
    const auto provider = hardsid::makeHardSidProvider([&](std::string&) {
        auto made = std::make_unique<TwoUnitHost>(first, second, secondRefused);
        host = made.get();
        return made;
    });
    std::string error;
    REQUIRE(provider->start(error));

    // Both are listed, each at its port.
    const std::vector<sidout::UnitInfo> units = provider->list();
    REQUIRE(units.size() == 2);
    CHECK(units[0].location == "1-1");
    CHECK(units[1].location == "1-2");
    CHECK(units[0].model == "hardsid4u");

    // The entry for 1-1 gets the unit there, and it is that unit that is opened.
    sidout::UnitInfo a = provider->find("1-1", "hardsid4u", {});
    REQUIRE(a.presence == sidout::UnitPresence::Present);
    REQUIRE(a.device != nullptr);
    CHECK(a.location == "1-1");
    REQUIRE(a.device->open({true, true, true, true}) == DeviceResult::Ok);
    const unsigned firstOuts = first.outs;
    CHECK(firstOuts > 0);
    CHECK(second.outs == 0);
    a.device->close();

    // Between tunes the next entry, for 1-2: another transport, onto the other unit.
    sidout::UnitInfo b = provider->find("1-2", "hardsid4u", {});
    REQUIRE(b.presence == sidout::UnitPresence::Present);
    CHECK(b.location == "1-2");
    CHECK(host->transports == 2);
    REQUIRE(b.device->open({true, true, true, true}) == DeviceResult::Ok);
    CHECK(second.outs > 0);
    CHECK(first.outs == firstOuts);
    b.device->close();

    // An entry with no port yet skips the unit another entry names.
    CHECK(provider->find("", "hardsid4u", std::vector<std::string>{"1-1"}).location == "1-2");
    CHECK(provider->find("", "hardsid4u", {}).location == "1-1");

    // The second didn't start for lack of bandwidth (another 4U or a sound card on its
    // controller): its entry says so, and the first's entry still gets the first.
    secondRefused = true;
    CHECK(provider->find("1-2", "hardsid4u", {}).presence == sidout::UnitPresence::NoBandwidth);
    CHECK(provider->find("1-1", "hardsid4u", {}).presence == sidout::UnitPresence::Present);
    const std::vector<sidout::UnitInfo> listed = provider->list();
    REQUIRE(listed.size() == 2);
    CHECK(listed[1].presence == sidout::UnitPresence::NoBandwidth);
    CHECK(listed[1].location.empty());
    provider->stop();
}

// An evening of tunes on two 4Us (#424), as the service drives them: one unit at a time,
// a tune's unit opened at its start (the other let go of first, as closeDevice() does),
// each tune a new epoch that ends at its song length. On a fake clock, 2 ms a tick.
struct Evening {
    static constexpr double c64Hz = 17'734'475.0 / 18.0;

    FakeClock clock;
    std::array<std::unique_ptr<RunningUnit>, 2> units{std::make_unique<RunningUnit>(clock, 1.0),
                                                      std::make_unique<RunningUnit>(clock, 1.0)};
    std::array<std::unique_ptr<HardSidDevice>, 2> devices{
        std::make_unique<HardSidDevice>(*units[0], clock), std::make_unique<HardSidDevice>(*units[1], clock)};
    std::array<std::unique_ptr<hardsid::HardSidOutput>, 2> outputs{
        std::make_unique<hardsid::HardSidOutput>(*devices[0]),
        std::make_unique<hardsid::HardSidOutput>(*devices[1])};
    std::unique_ptr<sidout::SidStream> stream = std::make_unique<sidout::SidStream>();
    sidout::SidStreamWriter writer{*stream};
    std::unique_ptr<sidout::Scheduler> scheduler;
    int driven = -1;
    sidout::StreamFormat format{985'248'611, 1, {sidout::SidModel::Mos6581}};
    sidout::RegisterImage image{};
    sidout::SchedulerStatus totals; // summed over the schedulers of the evening

    // The tune that plays: when its cycle 0 is heard, how often it writes, how long it is.
    std::int64_t startUs = 0;
    std::int64_t period = 197;
    std::int64_t nextWrite = 0;
    std::uint64_t written = 0;
    std::int64_t lengthCycles = 0;
    bool ended = false;
    bool paused = false;
    std::int64_t pausedAtUs = 0;

    Evening()
    {
        image[0x01] = 0x1D;
        image[0x04] = 0x41;
        image[0x18] = 0x0F;
    }

    std::int64_t audible() const
    {
        const std::int64_t now = paused ? pausedAtUs : clock.now;
        return now >= startUs ? std::llround(static_cast<double>(now - startUs) * c64Hz / 1e6) : 0;
    }
    void addUp()
    {
        const sidout::SchedulerStatus& s = scheduler->status();
        totals.underruns += s.underruns;
        totals.lateWrites += s.lateWrites;
        totals.stuckRestarts += s.stuckRestarts;
        totals.droppedRecords += s.droppedRecords;
        totals.timeouts += s.timeouts;
        totals.primes += s.primes;
    }
    // The tune's unit, as the service opens it; the other one silenced and closed first.
    void drive(int unit)
    {
        if (driven == unit) {
            return;
        }
        if (scheduler) {
            REQUIRE(scheduler->quiesce(clock.now * 1000) == DeviceResult::Ok);
            for (int i = 0; i < 30; ++i) { // the wait for the queue, about 41 ms
                tick();
            }
            addUp();
            outputs[driven]->close();
            REQUIRE(units[driven]->unit.live == 0);
        }
        scheduler = std::make_unique<sidout::Scheduler>(*stream, *outputs[unit]);
        sidout::SchedulerConfig config;
        config.sockets = {sidout::SocketChip::Mos6581, sidout::SocketChip::Mos6581,
                          sidout::SocketChip::NotUsed, sidout::SocketChip::NotUsed};
        scheduler->configure(config);
        REQUIRE(outputs[unit]->open({true, true, false, false}) == DeviceResult::Ok);
        scheduler->deviceOpened(clock.now * 1000);
        driven = unit;
    }
    // A new tune: a new epoch from its cycle 0, heard 20 ms from now.
    void start(std::int64_t writePeriod, double seconds)
    {
        period = writePeriod;
        nextWrite = period;
        lengthCycles = std::llround(seconds * c64Hz);
        startUs = clock.now + 20'000;
        ended = false;
        REQUIRE(writer.begin(0, format, std::span<const sidout::RegisterImage>(&image, 1)));
    }
    void pause()
    {
        paused = true;
        pausedAtUs = clock.now;
    }
    void resume()
    {
        startUs += clock.now - pausedAtUs;
        paused = false;
    }
    // The render thread's side of a tick, then the service's.
    void tick()
    {
        clock.now += 2'000;
        if (writer.beginOwed()) {
            REQUIRE(writer.begin(static_cast<std::uint64_t>(audible()), format,
                                 std::span<const sidout::RegisterImage>(&image, 1)));
        }
        const std::int64_t rendered = std::min<std::int64_t>(audible() + std::llround(0.150 * c64Hz), lengthCycles);
        for (; nextWrite <= rendered; nextWrite += period) {
            if (writer.write(0, static_cast<std::uint64_t>(nextWrite), 0x18,
                             static_cast<std::uint8_t>(written & 0x0F))) {
                ++written;
            }
        }
        writer.clock(static_cast<std::uint64_t>(rendered));
        if (!ended && rendered >= lengthCycles) {
            REQUIRE(writer.end(static_cast<std::uint64_t>(lengthCycles)));
            ended = true;
        }
        writer.publishClock(!paused && clock.now >= startUs, static_cast<std::uint64_t>(audible()),
                            clock.now * 1000);
        if (scheduler && scheduler->status().state != sidout::SchedulerState::NoDevice) {
            scheduler->tick(clock.now * 1000);
        }
        units[0]->run();
        units[1]->run();
    }
    void run(double seconds)
    {
        for (int i = 0; i < std::lround(seconds * 500.0); ++i) {
            tick();
        }
    }
};

TEST_CASE("hardsid: device: an evening of tunes on two 4Us: each on its unit, nothing late or lost (#424)")
{
    Evening e;
    // Twenty tunes, mostly alternating between the units, twice on the same one in a row;
    // each of its own pace (a write every 150-283 cycles) and 20-49 s long, ended by its
    // song length. A pause in one, as on the night.
    const int units[] = {0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0};
    std::array<std::uint64_t, 2> before{e.devices[0]->stats().writesSent, e.devices[1]->stats().writesSent};
    std::array<int, 2> tunesOn{};
    for (int tune = 0; tune < 20; ++tune) {
        CAPTURE(tune);
        const int unit = units[tune];
        e.drive(unit);
        const double seconds = 20.0 + (tune * 7) % 30;
        e.start(150 + (tune * 37) % 134, seconds);
        const std::uint64_t sentBefore = e.devices[unit]->stats().writesSent;
        const std::uint64_t otherBefore = e.devices[1 - unit]->stats().writesSent;
        if (tune == 7) {
            e.run(seconds / 2);
            e.pause();
            e.run(3.0);
            e.resume();
            e.run(seconds / 2 + 0.5);
        } else {
            e.run(seconds + 0.5);
        }
        // Played to its end on its own unit, and nothing on the other.
        CHECK(e.scheduler->status().state == sidout::SchedulerState::Ended);
        const std::uint64_t writes = e.devices[unit]->stats().writesSent - sentBefore;
        const auto expected = static_cast<double>(e.lengthCycles) / static_cast<double>(e.period);
        CHECK(static_cast<double>(writes) > expected - 50.0);
        CHECK(e.devices[1 - unit]->stats().writesSent == otherBefore);
        CHECK(e.scheduler->status().underruns == 0);
        CHECK(e.scheduler->status().lateWrites == 0);
        CHECK(e.scheduler->status().stuckRestarts == 0);
        ++tunesOn[unit];
    }
    e.addUp();
    CHECK(tunesOn[0] == 10);
    CHECK(tunesOn[1] == 10);
    CHECK(e.devices[0]->stats().writesSent > before[0]);
    CHECK(e.devices[1]->stats().writesSent > before[1]);
    CHECK(e.totals.underruns == 0);
    CHECK(e.totals.lateWrites == 0);
    CHECK(e.totals.stuckRestarts == 0);
    CHECK(e.totals.timeouts == 0);
    CHECK(e.units[0]->mostInUnit <= hardsid::maxPendingPackages);
    CHECK(e.units[1]->mostInUnit <= hardsid::maxPendingPackages);
    // Every reopen of a unit that had played aborts first, and the pause did too.
    CHECK(e.units[0]->aborts >= 5);
    CHECK(e.units[1]->aborts >= 5);
    CHECK(e.devices[0]->stats().aborts + e.devices[1]->stats().aborts
          == e.units[0]->aborts + e.units[1]->aborts);

    // The night's end: the driven unit silenced and closed, the other closed already.
    REQUIRE(e.scheduler->quiesce(e.clock.now * 1000) == DeviceResult::Ok);
    e.run(0.06);
    e.outputs[e.driven]->close();
    CHECK(e.units[0]->unit.live == 0);
    CHECK(e.units[1]->unit.live == 0);
}

TEST_CASE("hardsid: device: a unit that fails mid-tune ends the scheduler's stream, and a reopen starts it once")
{
    using Fault = RunningUnit::Fault;
    TuneChain c;
    REQUIRE(c.open() == DeviceResult::Ok);
    c.run(500);  // a second
    const sidout::SchedulerStatus& status = c.scheduler.status();
    REQUIRE(status.state == sidout::SchedulerState::Playing);
    REQUIRE(status.primes == 1);
    const std::uint32_t epoch = status.epoch;
    const unsigned outs = c.usb.outs;
    const unsigned ins = c.usb.ins;

    SUBCASE("unplugged: the first transfer says so")
    {
        c.usb.fault = Fault::Unplugged;
        c.run(20);
        CHECK(status.state == sidout::SchedulerState::NoDevice);
        CHECK(status.deviceResult == DeviceResult::Gone);
        CHECK_FALSE(status.wedged);
        CHECK(c.device.state() == DeviceState::NotConnected);
        CHECK_FALSE(c.output.ready());
        // One transfer found it out; nothing was tried after.
        CHECK(c.usb.outs + c.usb.ins == outs + ins + 1);
    }
    SUBCASE("it answers nothing: three timeouts in a row")
    {
        c.usb.fault = Fault::Deaf;
        c.run(50);
        CHECK(status.state == sidout::SchedulerState::NoDevice);
        CHECK(status.deviceResult == DeviceResult::Failed);
        CHECK(c.device.failure() == hardsid::DeviceFailure::NotResponding);
        CHECK(std::string(hardsid::deviceFailureText(c.device.failure()))
              == "not responding: switch the HardSID off and on");
        CHECK(status.timeouts >= 2);
        CHECK(c.usb.outs + c.usb.ins <= outs + ins + 6);
    }
    SUBCASE("its status answers but it takes no package: three send timeouts in a row")
    {
        c.usb.fault = Fault::OutDeaf;
        c.run(100);
        CHECK(status.state == sidout::SchedulerState::NoDevice);
        CHECK(status.deviceResult == DeviceResult::Failed);
        CHECK(c.device.failure() == hardsid::DeviceFailure::NotResponding);
        CHECK(c.usb.outs == outs + 3);
    }
    SUBCASE("it takes packages and plays none: the still cursor, after half a second")
    {
        c.usb.fault = Fault::Frozen;
        const std::int64_t frozenAt = c.clock.now;
        while (status.state != sidout::SchedulerState::NoDevice && c.clock.now - frozenAt < 2'000'000) {
            c.step();
        }
        CHECK(status.state == sidout::SchedulerState::NoDevice);
        CHECK(status.wedged);
        // (The cursor last moved up to a package, 15 ms, before it froze.)
        CHECK(c.clock.now - frozenAt >= 480'000);
        CHECK(c.clock.now - frozenAt < 800'000);
        // Never more than the fill rule's eight in the unit while it stood.
        CHECK(c.usb.unit.inUnit() <= hardsid::maxPendingPackages);
    }

    // No call reaches the unit until it is opened again (the service closes it first).
    const unsigned quietOuts = c.usb.outs;
    const unsigned quietIns = c.usb.ins;
    c.run(100);
    CHECK(c.usb.outs == quietOuts);
    CHECK(c.usb.ins == quietIns);

    // Plugged in again, or switched off and on: a fresh unit. The open sequence resets the
    // sockets, the scheduler asks for a Begin, and the tune starts once, where it is heard.
    c.output.close();
    c.scheduler.deviceClosed();
    c.usb.powerCycle();
    const std::uint64_t aborts = status.aborts;
    const std::uint64_t packages = c.device.stats().packagesSent;
    REQUIRE(c.open() == DeviceResult::Ok);
    CHECK(c.device.stats().packagesSent > packages);  // the open's reset of both sockets
    CHECK(c.writer.beginOwed());
    c.run(500);
    CHECK(status.state == sidout::SchedulerState::Playing);
    CHECK(status.epoch != epoch);
    CHECK(status.primes == 2);       // one start, not two (the fault of #310's run 22)
    CHECK(status.aborts == aborts);  // and no abort between
    CHECK(status.underruns == 0);
    CHECK(status.lateWrites == 0);
    CHECK(std::abs(status.driftCycles) <= 16'000);
}

} // namespace
} // namespace flipsid
