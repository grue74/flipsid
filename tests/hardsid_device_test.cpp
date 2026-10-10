// SPDX-License-Identifier: GPL-2.0-or-later
//
// HardSidDevice over a mocked UsbTransport and a clock of the test's own (DESIGN §7.3,
// "Protocol as we will implement it" and "Failures"): the open sequence and its order, the
// claim's retry rules, the mode and abort blocks with their polls, the fill rule, the
// timeouts, an unplug and the partial-send rule. No USB anywhere: the expected bytes and
// orders are the documented protocol's, which wasn't tested on a device yet.

#include <flipsid/hardsid/device.h>
#include <flipsid/hardsid/protocol.h>
#include <flipsid/hardsid/transport.h>
#include <flipsid/sidout/sequences.h>

#include <doctest/doctest.h>
#include <doctest/trompeloeil.hpp>

#include <algorithm>
#include <array>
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

Bytes statusBytes(std::uint16_t pkgCount, std::uint16_t sysMode, std::uint16_t playCursor = 0x2000,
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

    // A status read that answers with these 64 bytes.
    void status(std::uint16_t pkgCount, std::uint16_t sysMode = hardsid::sysModeReady,
                std::uint16_t playCursor = 0x2000, std::uint16_t circBuffCursor = 0x2000)
    {
        const Bytes bytes = statusBytes(pkgCount, sysMode, playCursor, circBuffCursor);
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

    // The open sequence on a warm, idle unit: configuration 1, mode 0x0081, nothing queued.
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
    params.sockets = {false, false, true, true};
    const sidout::SocketState sockets[] = {{.socket = 2}, {.socket = 3}};
    const sidout::OpSequence reset = sidout::resetSequence(sockets, sidout::VolumeRegister::Zero);
    const std::vector<Bytes> packages = encode(reset.span());
    REQUIRE(packages.size() >= 1);

    script.usbOpen();
    script.configuration(0);
    script.setConfiguration();
    script.claim();
    script.status(0, 0x0000);
    script.out();               // the mode block
    script.status(0, 0x0000);   // not yet
    script.status(0, 0x0081);
    // pkgCount is 0: no abort block. Then the reset, each package after a status read.
    for (std::size_t i = 0; i < packages.size(); ++i) {
        script.status(static_cast<std::uint16_t>(i));
        script.out();
    }

    CHECK(device.open(params) == DeviceResult::Ok);
    CHECK(device.state() == DeviceState::Ready);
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
    script.status(0, 0x0000);
    script.out();
    const Bytes cold = statusBytes(0, 0x0000);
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

TEST_CASE("hardsid: device: the open sequence aborts what a unit still has queued")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    script.usbOpen();
    script.configuration(1);
    script.claim();
    script.status(3);
    script.out();              // the abort block
    script.status(0xFFFF);     // shows briefly
    script.status(1);
    script.status(0);

    CHECK(device.open({}) == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 1);
    CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
    CHECK(device.stats().aborts == 1);
    CHECK(device.lastAbortUs() == 2 * hardsid::pollIntervalUs);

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
    SUBCASE("packages that show only after the mode block are aborted then")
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
    // Sockets 3 and 4, the user's unit: the whole reset is one part-filled package, so it
    // only ever goes out in the flush that ends the sequence.
    OpenParams params;
    params.sockets = {false, false, true, true};
    const sidout::SocketState sockets[] = {{.socket = 2}, {.socket = 3}};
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
        script.status(8);
        script.status(0xFFFF);
        script.status(7);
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
        const Bytes full = statusBytes(8, 0x0081);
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
    script.status(0);
    script.out();                             // the first, sent as it filled
    script.statusFails(UsbResult::Timeout);   // before the second, in the flush
    script.status(1);
    script.out();

    CHECK(device.open(params) == DeviceResult::Ok);
    REQUIRE(script.sent.size() == 2);
    CHECK(script.sent[0] == packages[0]);
    CHECK(script.sent[1] == packages[1]);
    CHECK(device.stats().cyclesSent == reset.cycles());
    script.close();
}

TEST_CASE("hardsid: device: a reopen starts the reckoning from nothing")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    // Eight packages of 100 ms, all still pending by the host's count.
    for (int i = 0; i < 8; ++i) {
        const DeviceOp op = delayOp(100'000);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(static_cast<std::uint16_t>(i));
        script.out();
        REQUIRE(device.flush() == DeviceResult::Ok);
    }
    REQUIRE(device.reckonedPending() == 8);
    REQUIRE(device.queuedCycles() == 700'000);

    // The unit was switched off and on: 30 ms later it reads empty, so no abort is sent,
    // and the old count must not hold the reset back.
    script.clock.now += 30'000;
    script.close();
    script.usbOpen();
    script.configuration(1);
    script.claim();
    script.status(0);
    script.status(0);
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

TEST_CASE("hardsid: device: abort is sent only when something is queued")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    SUBCASE("idle: no block")
    {
        script.status(0);
        CHECK(device.abort() == DeviceResult::Ok);
        CHECK(script.sent.empty());
        CHECK(device.lastAbortUs() == -1);
    }
    SUBCASE("queued: the block, then a poll to 0")
    {
        script.status(2);
        script.out();
        script.status(0);
        CHECK(device.abort() == DeviceResult::Ok);
        REQUIRE(script.sent.size() == 1);
        CHECK(script.sent[0] == bytesOf(hardsid::abortBlock()));
        CHECK(device.lastAbortUs() == 0);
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

TEST_CASE("hardsid: device: an abort that doesn't empty the queue fails after the poll time")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    script.status(5);
    script.out();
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

TEST_CASE("hardsid: device: a package goes out at pkgCount 7 and not at 8")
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

    script.status(8);
    CHECK(device.flush() == DeviceResult::Busy);
    CHECK(device.hasUnsent());
    script.status(0xFFFF);
    CHECK(device.flush() == DeviceResult::Busy);
    CHECK(script.sent.empty());
    CHECK(device.stats().busy == 2);
    CHECK(device.state() == DeviceState::Ready);

    script.status(7);
    script.out();
    CHECK(device.flush() == DeviceResult::Ok);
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

    script.status(0);
    script.out();
    script.status(8);  // the second package is due, and refused
    const hardsid::SubmitResult first = device.submit(ops);
    CHECK(first.result == DeviceResult::Busy);
    // Two packages of 127, and the op that found the second one full: the encoder holds
    // it over for the third and never hands it back.
    CHECK(first.accepted == 255);

    script.status(1);
    script.out();
    const hardsid::SubmitResult second =
        device.submit(std::span<const DeviceOp>(ops).subspan(first.accepted));
    CHECK(second == hardsid::SubmitResult{DeviceResult::Ok, 300 - 255});

    script.status(2);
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
            script.status(0);  // a pkgCount that never counts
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
        script.status(1);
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

        // The way back is the whole open sequence, which finds half a package's worth
        // queued or not: here the unit says 1, so it is aborted.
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

        // Four packages are four slots: room for them only up to pkgCount 4.
        script.status(5);
        const hardsid::SubmitResult first = device.submit(ops);
        CHECK(first.result == DeviceResult::Busy);
        CHECK(script.sent.empty());

        script.status(4);
        script.out(hardsid::vendorTransferSize);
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
        script.status(0);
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

        script.status(6);  // 6 + 3 would be 9 pending
        CHECK(device.flush() == DeviceResult::Busy);
        CHECK(script.sent.empty());
        CHECK(device.hasUnsent());

        script.status(5);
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

TEST_CASE("hardsid: device: the position follows pkgCount, to one package")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    for (const std::uint32_t cycles : {1000u, 2000u, 3000u}) {
        const DeviceOp op = delayOp(cycles);
        REQUIRE(device.submit(std::span<const DeviceOp>(&op, 1)).result == DeviceResult::Ok);
        script.status(0);
        script.out();
        REQUIRE(device.flush() == DeviceResult::Ok);
    }
    CHECK(device.stats().cyclesSent == 6000);
    // As of the last status: read before the third package went out, with nothing pending.
    CHECK(device.position() == 3000);
    CHECK(device.queuedCycles() == 0);

    Status status;
    script.status(2, 0x0081, 0x2200, 0x2600);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(status.playCursor == 0x2200);
    CHECK(device.queuedCycles() == 5000);
    CHECK(device.position() == 1000);

    script.status(0xFFFF);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.position() == 0);

    // An abort drops what is queued; the timeline goes on from everything sent.
    script.status(2);
    script.out();
    script.status(0);
    REQUIRE(device.abort() == DeviceResult::Ok);
    CHECK(device.position() == 6000);
    CHECK(device.queuedCycles() == 0);
    CHECK(device.reckonedPending() == 0);

    script.status(0, 0x0081, 0x2600, 0x2600);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.position() == 6000);
    script.close();
}

TEST_CASE("hardsid: device: how long the play cursor stood still with packages pending")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);
    Status status;
    CHECK(device.cursorStillUs() == 0);

    script.status(2, 0x0081, 0x2200);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.cursorStillUs() == 0);

    script.clock.now += 300'000;
    script.status(2, 0x0081, 0x2200);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.cursorStillUs() == 300'000);

    script.clock.now += 300'000;
    script.status(2, 0x0081, 0x2200);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.cursorStillUs() == 600'000);

    script.clock.now += 10'000;
    script.status(1, 0x0081, 0x2400);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.cursorStillUs() == 0);

    // An empty queue has nothing to move.
    script.clock.now += 900'000;
    script.status(0, 0x0081, 0x2400);
    REQUIRE(device.readStatus(status) == DeviceResult::Ok);
    CHECK(device.cursorStillUs() == 0);
    script.close();
}

TEST_CASE("hardsid: device: waiting for the queue to empty")
{
    Script script;
    HardSidDevice device(script.usb, script.clock);
    openWarm(script, device);

    SUBCASE("it empties")
    {
        script.status(2);
        script.status(1);
        script.status(0);
        CHECK(device.waitEmpty(500) == DeviceResult::Ok);
        CHECK(script.clock.sleeps == 2);
    }
    SUBCASE("it doesn't: a timeout, and the device stays open")
    {
        const Bytes busy = statusBytes(1, 0x0081);
        ALLOW_CALL(script.usb, bulkIn(hardsid::endpointIn, _, hardsid::transferTimeoutMs))
            .IN_SEQUENCE(script.order)
            .LR_SIDE_EFFECT(std::copy(busy.begin(), busy.end(), _2.begin()))
            .RETURN(UsbTransfer{UsbResult::Ok, hardsid::statusSize});
        CHECK(device.waitEmpty(100) == DeviceResult::Timeout);
        CHECK(device.state() == DeviceState::Ready);
    }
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
    // Recognised, not driven.
    CHECK(hardsid::productName(hardsid::productIdUPlay) != nullptr);
    CHECK_FALSE(hardsid::isSupportedProduct(hardsid::productIdUPlay));
    CHECK_FALSE(hardsid::isSupportedProduct(hardsid::productIdUno));
}

} // namespace
} // namespace flipsid
