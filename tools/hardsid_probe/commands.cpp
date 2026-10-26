// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hardsid_probe's commands: one for each step of the bring-up checklist that the probe
// runs (DESIGN §7.3, "Bring-up checklist", steps 2-14), and `silence`, the remedy by hand
// for a droning chip. Each says what it sends and reads, then gives a verdict where the
// status can give one (PASS / FAIL) and names what the user has to judge by ear (LISTEN)
// or write down (NOTE DOWN).

#include "probe.h"

#include <flipsid/sidout/sequences.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace flipsid::probe {

using hardsid::DeviceResult;
using hardsid::PackageShape;
using hardsid::Status;
using sidout::delayOp;
using sidout::DeviceOp;
using sidout::writeOp;

namespace {

// --- SID registers, voice 1 --------------------------------------------------------------

constexpr std::uint8_t regFreqLo = 0x00;
constexpr std::uint8_t regFreqHi = 0x01;
constexpr std::uint8_t regPulseLo = 0x02;
constexpr std::uint8_t regPulseHi = 0x03;
constexpr std::uint8_t regControl = 0x04;
constexpr std::uint8_t regAttackDecay = 0x05;
constexpr std::uint8_t regSustainRelease = 0x06;
constexpr std::uint8_t regVolume = 0x18;
constexpr std::uint8_t gateBit = 0x01;
// The sequences' spacing: twice the 4 cycles the hardware asks for, until step 13 has
// shown that 4 is enough.
constexpr std::uint32_t writeGap = sidout::sequenceWriteGap;

// A4 on a chip clocked at 1 MHz: 440 Hz x 2^24 / 1,000,000. The PAL value, 7493, sounds
// 446.6 Hz there.
constexpr unsigned fnA4At1MHz = 7382;

double hzAt1MHz(unsigned fn)
{
    return static_cast<double>(fn) * 1e6 / 16777216.0;
}

struct Wave {
    const char* name;
    std::uint8_t bits;
};
constexpr Wave waves[] = {{"tri", 0x10}, {"saw", 0x20}, {"pulse", 0x40}, {"noise", 0x80}};

const Wave* findWave(const std::string& name, const char* fallback)
{
    const std::string wanted = name.empty() ? fallback : name;
    for (const Wave& wave : waves) {
        if (wanted == wave.name) {
            return &wave;
        }
    }
    return nullptr;
}

// Volume 15 with the filter off, the note's registers, and the gate last. Sustain 15 and
// the fastest attack, so the level is the same for as long as the gate is on.
std::vector<DeviceOp> noteOn(std::uint8_t socket, unsigned fn, std::uint8_t waveBits)
{
    return {
        writeOp(writeGap, socket, regVolume, 0x0F),
        writeOp(writeGap, socket, regFreqLo, static_cast<std::uint8_t>(fn & 0xFF)),
        writeOp(writeGap, socket, regFreqHi, static_cast<std::uint8_t>((fn >> 8) & 0xFF)),
        writeOp(writeGap, socket, regPulseLo, 0x00),
        writeOp(writeGap, socket, regPulseHi, 0x08),
        writeOp(writeGap, socket, regAttackDecay, 0x00),
        writeOp(writeGap, socket, regSustainRelease, 0xF0),
        writeOp(writeGap, socket, regControl, static_cast<std::uint8_t>(waveBits | gateBit)),
    };
}

// --- Common pieces -----------------------------------------------------------------------

SocketSet noSockets()
{
    return {};
}

SocketSet onlySocket(int socket)
{
    SocketSet set{};
    set[static_cast<std::size_t>(socket - 1)] = true;
    return set;
}

std::uint8_t wireIndex(const Options& options)
{
    return static_cast<std::uint8_t>(options.socket - 1);
}

bool haveSocket(const Options& options)
{
    if (options.socket >= 1 && options.socket <= static_cast<int>(socketCount)) {
        return true;
    }
    std::fprintf(stderr,
                 "'%s' makes sound, so it needs the socket named: --socket 1..4 (as numbered on "
                 "the unit).\n",
                 options.command.c_str());
    return false;
}

// Before any write: which socket and chip the command is about to drive.
void announce(const Options& options, const char* what)
{
    std::printf("%s on socket %d of 4 (wire index %d), chip %s (as --chips says: nothing detects "
                "it).\n",
                what, options.socket, options.socket - 1,
                options.chips[static_cast<std::size_t>(options.socket - 1)].c_str());
    std::printf("Sockets 1 and 2 are on dry jack 1, sockets 3 and 4 on dry jack 2: the plug has "
                "to be on socket %d's jack.\n\n",
                options.socket);
    if (options.shape == PackageShape::Stream) {
        // Said before the first write, because it changes what Ctrl-C can do.
        std::printf("NOTE: with --shape vendor a package only ends when it is full, so a whole "
                    "note can sit in the unit as\none package, its end included. Run to the end, "
                    "the command waits for it and sends the plain silence.\nStopped early "
                    "(Ctrl-C), the note can only be cut by the abort block, which step 10 "
                    "('abort') checks:\nuntil that has passed on this unit, keep vendor-shape "
                    "notes short and the power switch within reach.\n\n");
    }
}

double seconds(const Options& options, double fallback, double most)
{
    return std::clamp(options.seconds > 0.0 ? options.seconds : fallback, 0.05, most);
}

const char* shapeName(PackageShape shape)
{
    switch (shape) {
    case PackageShape::A: return "A (up to 254 words, FF FF, zeros)";
    case PackageShape::B: return "B (256 words, no FF FF)";
    case PackageShape::Stream: return "vendor (2,048-byte transfers, FF FF only on a flush)";
    }
    return "?";
}

// Nothing after a stop request: a run that was cut short proves neither.
void verdict(bool pass, const char* text)
{
    if (!stopRequested()) {
        std::printf("%s: %s\n", pass ? "PASS" : "FAIL", text);
    }
}

// Silences and closes, then turns what happened into the exit code.
int conclude(Session& session, bool pass)
{
    // A command that got through all its sends leaves what is queued to play out.
    const int code = session.finish(pass);
    if (code != exitPass) {
        return code;
    }
    if (stopRequested()) {
        std::printf("STOPPED before the end: no verdict.\n");
        return 130;
    }
    if (const SimulatedUnit* unit = session.simulated()) {
        if (unit->overfills() != 0) {
            std::printf("FAIL: the simulated ring was overfilled %u times.\n", unit->overfills());
            return exitFail;
        }
        std::printf("(Dry run: the verdict is the simulated unit's, not the HardSID's.)\n");
    }
    return pass ? exitPass : exitFail;
}

void printStatusLine(const char* label, const Status& status)
{
    std::printf("%s: pkgCount 0x%04X  playCursor 0x%04X  circBuffCursor 0x%04X  sysMode 0x%04X  "
                "(0x12: 0x%04X, 0x16: 0x%04X)\n",
                label, status.pkgCount, status.playCursor, status.circBuffCursor, status.sysMode,
                status.word(0x12), status.word(0x16));
}

unsigned inUnit(const Status& status)
{
    return hardsid::packagesInUnit(status.playCursor, status.circBuffCursor);
}

void printCursorNotes(const RateMeter& meter)
{
    std::printf("NOTE DOWN: most packages in the unit at once %u (by the cursors, the executing "
                "one included); the play cursor moved %llu times, by 0x%04X at least and 0x%04X "
                "at most (0x0200 a package on the unit, run 7).\n",
                meter.mostInUnit, static_cast<unsigned long long>(meter.cursorMoves),
                meter.smallestStep, meter.largestStep);
}

// --- list (step 2) -----------------------------------------------------------------------

const char* endpointKind(const hardsid::UsbEndpointInfo& endpoint)
{
    switch (endpoint.attributes & 0x03) {
    case 0: return "control";
    case 1: return "isochronous";
    case 2: return "bulk";
    default: return "interrupt";
    }
}

bool hasEndpoint(const hardsid::UsbDeviceInfo& info, std::uint8_t address, std::uint8_t kind)
{
    for (std::size_t i = 0; i < info.endpointCount; ++i) {
        if (info.endpoints[i].address == address && (info.endpoints[i].attributes & 0x03) == kind) {
            return true;
        }
    }
    return false;
}

int commandList(const Options& options)
{
    if (options.dryRun) {
#if defined(__APPLE__)
        std::printf("DRY RUN: 'list' would print the HardSID devices from the descriptors IOKit "
                    "has cached.\nIt opens no device, claims nothing and sends no request at all "
                    "(run 4 of the bring-up log).\nNot done in a dry run.\n");
#else
        std::printf("DRY RUN: 'list' would start libusb and print the HardSID devices from the "
                    "descriptors the\nsystem and libusb hold. It claims nothing and sends no "
                    "package and no string, BOS or MS OS request.\nNot done in a dry run.\n");
#endif
        return exitPass;
    }
    std::string error;
    const std::unique_ptr<hardsid::UsbHost> host = hardsid::createUsbHost(error);
    if (!host) {
        std::fprintf(stderr, "FAIL: the USB layer didn't start: %s\n", error.c_str());
        return exitFail;
    }
    std::vector<hardsid::UsbDeviceInfo> devices;
    const hardsid::UsbResult result = host->list(devices);
    if (result != hardsid::UsbResult::Ok) {
        std::printf("FAIL: the device list couldn't be read: %s\n", hardsid::usbResultName(result));
        return exitFail;
    }
    std::printf("Hotplug notices: %s.\n", host->hotplugSupported() ? "available" : "not available");
    if (devices.empty()) {
        std::printf("FAIL: no device with vendor id 0x%04X.\n"
                    "Is the unit powered (its own supply) and cabled? On macOS, compare with "
                    "`ioreg -p IOUSB -l` (step 1).\n",
                    hardsid::vendorId);
        return exitFail;
    }

    bool pass = false;
    for (const hardsid::UsbDeviceInfo& info : devices) {
        const char* name = hardsid::productName(info.productId);
        std::printf("\n%04X:%04X %s, at port %s (bus %u, address %u), %s\n", info.vendorId,
                    info.productId, name ? name : "unknown product", info.location().c_str(),
                    info.bus, info.address, hardsid::usbSpeedName(info.speed));
        std::printf("  bcdUSB %x.%02x, bcdDevice 0x%04X, device class %02X/%02X/%02X, %u "
                    "configuration(s)\n",
                    info.bcdUsb >> 8, info.bcdUsb & 0xFF, info.bcdDevice, info.deviceClass,
                    info.deviceSubClass, info.deviceProtocol, info.configurations);
        if (!info.hasConfiguration) {
            std::printf("  no configuration descriptor from the system\n");
        } else {
            std::printf("  configuration %u: %u interface(s), %s, %u mA\n", info.configurationValue,
                        info.interfaces, info.selfPowered ? "self-powered" : "bus-powered",
                        info.maxPowerMa);
            std::printf("  interface 0: class %02X/%02X/%02X, %u endpoints\n", info.interfaceClass,
                        info.interfaceSubClass, info.interfaceProtocol, info.endpointCount);
            for (std::size_t i = 0; i < info.endpointCount; ++i) {
                const hardsid::UsbEndpointInfo& endpoint = info.endpoints[i];
                std::printf("    0x%02X %s %s, %u-byte packets\n", endpoint.address,
                            endpointKind(endpoint), (endpoint.address & 0x80) ? "IN" : "OUT",
                            endpoint.maxPacketSize);
            }
        }
        if (!hardsid::isSupportedProduct(info.productId)) {
            std::printf("  Recognised, but not supported yet: only the 4U is driven.\n");
            continue;
        }
        // The capture's values (DESIGN §7.3, the protocol table).
        const bool vendorClass =
            (info.deviceClass == 0xFF && info.deviceSubClass == 0x00 && info.deviceProtocol == 0xFF)
            || (info.interfaceClass == 0xFF && info.interfaceSubClass == 0x00
                && info.interfaceProtocol == 0xFF);
        const bool endpoints = info.endpointCount == 4
                               && hasEndpoint(info, hardsid::endpointOut, 2)
                               && hasEndpoint(info, hardsid::endpointIn, 2)
                               && hasEndpoint(info, hardsid::endpointIsoOut, 1)
                               && hasEndpoint(info, hardsid::endpointIsoIn, 1);
        std::printf("  class FF/00/FF: %s; four endpoints (0x02 and 0x81 bulk, 0x04 and 0x83 "
                    "isochronous): %s;\n  bcdDevice 0x0001: %s; full speed: %s\n",
                    vendorClass ? "yes" : "NO", endpoints ? "yes" : "NO",
                    info.bcdDevice == 0x0001 ? "yes" : "NO",
                    info.speed == hardsid::UsbSpeed::Full ? "yes" : "NO");
        pass = pass || (vendorClass && endpoints);
    }
    std::printf("\n");
    verdict(pass, pass ? "a HardSID 4U with the descriptors of the protocol table."
                       : "no HardSID 4U with class FF/00/FF and the four endpoints.");
    std::printf("NOTE DOWN: the port location, and any line above that says NO.\n");
    return pass ? exitPass : exitFail;
}

// --- open (step 3) -----------------------------------------------------------------------

int commandOpen(const Options& options)
{
    std::printf("open: the configuration and the claim, nothing more (no mode block, no abort, "
                "no SID write).\n\n");
    Session session(options);
    if (!session.usable()) {
        return exitFail;
    }
    if (!session.claim()) {
        std::printf("(From a second process while the first holds the claim, IN USE at once is "
                    "the PASS of step 3.)\n");
        session.finish();
        return exitFail;
    }
    verdict(true, "claimed.");
    std::printf("NOTE DOWN: whether the configuration had to be set.\n");
    const double hold = options.hold > 0.0 ? std::min(options.hold, 600.0) : 0.0;
    if (hold > 0.0) {
        std::printf("Holding the claim for %.0f s: run 'hardsid_probe open' in a second terminal "
                    "now; it must say IN USE at once.\n",
                    hold);
        session.sleepMs(hold * 1000.0);
    }
    return conclude(session, true);
}

// --- status (step 4) ---------------------------------------------------------------------

int commandStatus(const Options& options)
{
    std::printf("status: the claim, then two status reads back to back. Nothing is sent.\n\n");
    Session session(options);
    if (!session.usable() || !session.claim()) {
        return exitFail;
    }
    Status first;
    Status second;
    if (!session.status(first) || !session.status(second)) {
        session.finish();
        return exitFail;
    }
    std::printf("\n");
    printStatusLine("first ", first);
    printStatusLine("second", second);
    // An idle unit that ever got a package reads one in the unit for good (its play cursor
    // rests on the last slot), and its pkgCount is whatever it has received since the last
    // abort or mode block: neither is a sign of anything queued.
    const bool modeKnown = first.sysMode == 0x0000 || first.sysMode == hardsid::sysModeReady;
    const bool idle = inUnit(first) <= 1 && first.pkgCount != hardsid::pkgCountAborting;
    const bool pass = modeKnown && idle && first == second;
    std::printf("sysMode 0x0000 (cold) or 0x0081 (warm): %s; at most one package in the unit by "
                "the cursors (%u): %s;\nboth reads the same, all 64 bytes: %s\n",
                modeKnown ? "yes" : "NO", inUnit(first), idle ? "yes" : "NO",
                first == second ? "yes" : "NO");
    std::printf("pkgCount %u: packages received since the last abort or mode block, not a queue "
                "length.\n",
                first.pkgCount);
    verdict(pass, pass ? "an idle unit with a status as measured."
                       : !idle ? "the unit isn't idle: something is queued or executing (run "
                                 "'silence' to abort it), or the cursors mean something else."
                               : "the status isn't what the protocol table says: write both "
                                 "reads down.");
    return conclude(session, pass);
}

// --- mode (step 5) -----------------------------------------------------------------------

int commandMode(const Options& options)
{
    std::printf("mode: the claim, a status read, the mode block (FF FF 01 00) unless the mode is "
                "1 already, then a poll for 0x0081.\nIf a block is due and pkgCount isn't 0 "
                "(something was received since the last abort), the abort block goes first.\n\n");
    Session session(options);
    if (!session.usable() || !session.claim()) {
        return exitFail;
    }
    const DeviceResult result = session.device().ensureMode();
    if (result != DeviceResult::Ok) {
        session.explain(result);
        printStatusLine("last status", session.device().lastStatus());
        verdict(false, "the mode didn't read 0x0081 within 500 ms.");
        session.finish();
        return exitFail;
    }
    std::printf("\n");
    printStatusLine("status", session.device().lastStatus());
    if (session.device().lastModeUs() >= 0) {
        if (session.device().lastAbortUs() >= 0) {
            std::printf("NOTE DOWN: pkgCount wasn't 0, so an abort block went out before the "
                        "mode block (the vendor's order); pkgCount read 0 %.1f ms later.\n",
                        static_cast<double>(session.device().lastAbortUs()) / 1000.0);
        }
        std::printf("NOTE DOWN: the mode block was sent; 0x0081 read %.1f ms later.\n",
                    static_cast<double>(session.device().lastModeUs()) / 1000.0);
    } else {
        std::printf("The mode was set already (a warm unit): no block was sent. Power-cycle the "
                    "unit to see the cold case.\n");
    }
    const bool pass = session.device().lastStatus().sysMode == hardsid::sysModeReady;
    verdict(pass, pass ? "sysMode 0x0081." : "sysMode has its low nibble at 1 but isn't 0x0081.");
    return conclude(session, pass);
}

// --- tail and drift (steps 6 and 12): packages of the same span, timed --------------------

struct Run {
    const char* name;
    std::uint64_t packages;
    std::uint64_t cyclesEach;
    double tolerance;  // on device cycles per host second, as a fraction
};

template <typename AddPackage> int runTimed(Session& session, const Run& run, AddPackage&& addPackage)
{
    const double spanSeconds = static_cast<double>(run.packages * run.cyclesEach) / 1e6;
    std::printf("%s: %llu times %llu cycles, %.0f s on the unit's timeline, shape %s.\n"
                "Sent by the fill rule: only while the unit then holds at most 8 packages, by its "
                "two cursors.\n\n",
                run.name, static_cast<unsigned long long>(run.packages),
                static_cast<unsigned long long>(run.cyclesEach), spanSeconds,
                shapeName(session.options().shape));

    session.setSpan(0);
    session.trace().budget(2, 6);
    session.trace().mark();
    session.meter() = RateMeter{};
    const bool whole = session.options().shape != PackageShape::Stream;
    const std::int64_t start = session.clock().nowUs();
    std::int64_t nextReport = start + 10'000'000;
    std::uint64_t sent = 0;
    std::uint64_t emptyAtStart = 0;
    // The open sequence's reset has been counted already when a socket was named.
    const std::uint64_t sentBefore = session.device().stats().packagesSent;
    bool started = false;
    bool ok = true;
    for (; sent < run.packages && ok; ++sent) {
        ok = addPackage() && (!whole || session.flush());
        if (!started && session.device().stats().packagesSent != sentBefore) {
            // The reads up to the first send found an idle unit, as they should.
            started = true;
            emptyAtStart = session.meter().emptySeen;
        }
        if (session.meter().modeNotReady != 0) {
            std::printf("FAIL: sysMode read 0x%04X after %llu packages: stopping.\n",
                        session.meter().firstBadMode, static_cast<unsigned long long>(sent));
            ok = false;
        }
        if (session.clock().nowUs() >= nextReport) {
            nextReport += 10'000'000;
            std::printf("[%10.3f ms] %llu of %llu queued, %u packages in the unit\n",
                        session.trace().sinceMarkMs(), static_cast<unsigned long long>(sent + 1),
                        static_cast<unsigned long long>(run.packages),
                        session.device().packagesInUnit());
        }
    }
    ok = ok && session.flush();
    if (!started) {
        // The whole run fitted into what the device holds back until a flush (the vendor's
        // shape, a short run): every read so far came before the first send.
        emptyAtStart = session.meter().emptySeen;
    }
    // Reads that found the unit idle (one slot at most between the cursors, and its
    // package ended by the reckoning) while packages were still to come: the host fell
    // behind, the unit idled, and the timing below is too long by that much.
    const std::uint64_t underruns = session.meter().emptySeen - emptyAtStart;
    // A status from after the last send: the one before it doesn't count what that send
    // added, which is up to four packages of 256 delays with the vendor's shape.
    Status afterLast;
    ok = ok && session.status(afterLast);
    const double drainMs = 3000.0 + static_cast<double>(session.device().queuedCycles()) / 1000.0
                           + static_cast<double>(run.cyclesEach) * 16.0 / 1000.0;
    const bool drained =
        ok && session.drain(drainMs, static_cast<double>(hardsid::pollIntervalUs) / 1000.0);
    session.trace().all();

    const RateMeter& meter = session.meter();
    const hardsid::DeviceStats& stats = session.device().stats();
    std::printf("\nSent %llu packages (%llu device cycles) in %.3f s of host time; %llu status "
                "reads, %llu sends put off by the fill rule.\n",
                static_cast<unsigned long long>(stats.packagesSent),
                static_cast<unsigned long long>(stats.cyclesSent),
                static_cast<double>(session.clock().nowUs() - start) / 1e6,
                static_cast<unsigned long long>(stats.statusReads),
                static_cast<unsigned long long>(stats.busy));
    printCursorNotes(meter);
    std::printf("Unit found idle while sending: %llu times%s. Timeouts: %llu. Partial sends: "
                "%llu.\n",
                static_cast<unsigned long long>(underruns),
                underruns != 0 ? " (the host fell behind: the timing is not valid)" : "",
                static_cast<unsigned long long>(stats.timeouts),
                static_cast<unsigned long long>(stats.partialSends));

    bool pass = drained && underruns == 0 && meter.modeNotReady == 0;
    if (!meter.valid()) {
        std::printf("The play cursor wasn't seen moving on twice: nothing to time.\n");
        pass = false;
    } else {
        const double elapsed = static_cast<double>(meter.lastUs - meter.firstUs) / 1e6;
        const double rate = meter.cyclesPerSecond();
        const double ppm = (rate / 1e6 - 1.0) * 1e6;
        // A boundary is seen by the first status read after it, at both ends of the run.
        const double resolution = 2.0 * static_cast<double>(meter.longestGapUs) / 1e6 / elapsed;
        std::printf("Between the first and the last move of the play cursor seen: %llu device "
                    "cycles in %.6f s of host time.\n",
                    static_cast<unsigned long long>(meter.lastPosition - meter.firstPosition),
                    elapsed);
        std::printf("NOTE DOWN: %.1f device cycles per host second, %+.0f ppm against 1 MHz "
                    "(good to about %.0f ppm: the longest gap between two status reads was "
                    "%.1f ms).\n",
                    rate, ppm, resolution * 1e6, static_cast<double>(meter.longestGapUs) / 1000.0);
        std::printf("NOTE DOWN: host time per %llu device cycles (one package): %.3f us.\n",
                    static_cast<unsigned long long>(run.cyclesEach),
                    elapsed * 1e6 * static_cast<double>(run.cyclesEach)
                        / static_cast<double>(meter.lastPosition - meter.firstPosition));
        pass = pass && std::fabs(rate / 1e6 - 1.0) <= run.tolerance + resolution;
    }
    verdict(pass, pass ? "sysMode stayed 0x0081, the unit never ran empty and it executed the "
                         "delays at 1 MHz within the tolerance."
                       : "see the lines above. If the unit stopped answering: power-cycle it, "
                         "then try --shape b, then --shape vendor.");
    return conclude(session, pass);
}

int commandTail(const Options& options)
{
    const std::uint32_t delay = options.delay != 0 ? options.delay : 5000;
    // A package may not be shorter than this: 250 a second, twice what the scheduler ever
    // sends (DESIGN 7.3: 67-125 a second). Shorter ones would have the probe send as fast
    // as USB allows, and a third-party note has a unit wedging at high package rates.
    constexpr std::uint64_t shortestPackage = 4000;
    const bool vendor = options.shape == PackageShape::Stream;
    const std::uint64_t perPackage =
        vendor ? static_cast<std::uint64_t>(delay) * hardsid::wordsPerPackage : delay;
    if (delay < hardsid::minDelay || perPackage < shortestPackage || delay > 1'000'000) {
        std::fprintf(stderr,
                     "tail: --delay must be %u..1000000 cycles with this shape (no package "
                     "shorter than %llu cycles).\n",
                     vendor ? 16u : static_cast<unsigned>(shortestPackage),
                     static_cast<unsigned long long>(shortestPackage));
        return exitUsage;
    }
    const double length = seconds(options, 60.0, 3600.0);
    Run run;
    run.name = "tail (silent: delays only, no SID write)";
    run.packages = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(length * 1e6 / delay));
    run.cyclesEach = delay;
    run.tolerance = 0.001;  // the checklist's 0.1 %
    if (vendor) {
        std::printf("With the vendor's shape a package is 256 words of these delays and a "
                    "transfer is four packages:\nthe count below is of delays, not of packages, "
                    "and the unit gets up to %.1f s in one transfer.\n",
                    static_cast<double>(delay) * 1024.0 / 1e6);
    }

    Session session(options);
    if (!session.usable() || !session.open(noSockets())) {
        return exitFail;
    }
    return runTimed(session, run, [&session, delay] { return session.send(delayOp(delay)); });
}

int commandDrift(const Options& options)
{
    const bool withWrites = options.variant == "b";
    // c: b's delay words without its writes, to tell what a delay word costs from what a
    // write costs.
    const bool manyDelays = options.variant == "c";
    // As many as fit a package's span and its 254 words (a delay over 255 cycles is two).
    const std::uint32_t gap = options.gap;
    const unsigned pairs = gap < hardsid::minDelay
                               ? 0
                               : static_cast<unsigned>(std::min<std::uint64_t>(
                                     gap > 255 ? 80 : 126, (packageSpan - hardsid::minDelay) / gap));
    if (!withWrites && !manyDelays && options.variant != "a") {
        std::fprintf(stderr, "drift: --variant is a, b or c.\n");
        return exitUsage;
    }
    if (pairs == 0) {
        std::fprintf(stderr, "drift: --gap is 4 to %u cycles.\n",
                     static_cast<unsigned>(packageSpan - hardsid::minDelay));
        return exitUsage;
    }
    if (withWrites && !haveSocket(options)) {
        return exitUsage;
    }
    Run run;
    run.packages = options.packages != 0 ? options.packages : 40'000;
    run.cyclesEach = packageSpan;
    // No verdict on the clock itself: this measures it. Only a gross error fails.
    run.tolerance = 0.01;

    if (withWrites) {
        run.name = "drift b (N x [--gap cycles of delay + write of 0 to $02], then one delay up "
                   "to 15,000 cycles)";
        std::printf("Writes 0 to $02 (pulse width low) of ");
        announce(options, "voice 1");
        std::printf("The register is 0 after the reset, so nothing should be heard.\n\n");
    } else if (manyDelays) {
        run.name = "drift c (N delays of --gap cycles, then one delay up to 15,000 "
                   "cycles; silent, no SID write)";
    } else {
        run.name = "drift a (one 15,000-cycle delay a package; silent, no SID write)";
    }
    if (withWrites || manyDelays) {
        std::printf("--gap %u cycles, %u times a package.\n", static_cast<unsigned>(gap), pairs);
    }

    Session session(options);
    if (!session.usable()
        || !session.open(withWrites ? onlySocket(options.socket) : noSockets())) {
        return exitFail;
    }
    if (withWrites && !session.drain(1000.0)) {
        return conclude(session, false);
    }
    const std::uint8_t socket = withWrites ? wireIndex(options) : std::uint8_t{0};
    const int code = runTimed(session, run, [&session, withWrites, manyDelays, socket, gap, pairs] {
        if (!withWrites && !manyDelays) {
            return session.send(delayOp(packageSpan));
        }
        for (unsigned i = 0; i < pairs; ++i) {
            if (!session.send(withWrites ? writeOp(gap, socket, regPulseLo, 0x00) : delayOp(gap))) {
                return false;
            }
        }
        return session.send(delayOp(packageSpan - pairs * gap));
    });
    std::printf("Step 12: (a) gives the unit's clock, with its sign. With the same --packages for "
                "both,\n((b) host time per 15000 cycles - (a) host time per 15000 cycles) / 126 is "
                "what a delay and write pair costs, in us (expected 0).\n");
    return code;
}

// --- fill (step 7) -----------------------------------------------------------------------

int commandFill(const Options& options)
{
    const std::uint32_t count = options.packages != 0 ? options.packages : hardsid::maxPendingPackages;
    if (count > hardsid::maxPendingPackages) {
        std::fprintf(stderr,
                     "fill: at most %u packages. That is the fill rule's limit, half the unit's "
                     "ring; writing to a full ring was never tested and isn't tried here.\n"
                     "(An idle unit already reads one in the unit, but the first package takes "
                     "that place.)\n",
                     hardsid::maxPendingPackages);
        return exitUsage;
    }
    if (options.shape == PackageShape::Stream) {
        std::fprintf(stderr, "fill: sends single packages; use --shape a or b.\n");
        return exitUsage;
    }
    const std::uint32_t delay = options.delay != 0 ? options.delay : 500'000;
    if (delay < 1000 || delay > 2'000'000) {
        std::fprintf(stderr, "fill: --delay must be 1000..2000000 cycles.\n");
        return exitUsage;
    }
    std::printf("fill (silent: delays only): %u packages of one %u-cycle delay, a status read "
                "after each,\nthen the drain. Never more than %u in the unit.\n\n",
                count, delay, hardsid::maxPendingPackages);

    Session session(options);
    if (!session.usable() || !session.open(noSockets())) {
        return exitFail;
    }
    session.setSpan(0);
    session.trace().mark();
    session.meter() = RateMeter{};
    std::uint32_t sent = 0;
    bool ok = true;
    std::vector<Status> after;
    while (sent < count && ok && !stopRequested()) {
        ok = session.send(delayOp(delay));
        if (!ok) {
            break;
        }
        // Once, without waiting: a refusal is a result here.
        const DeviceResult result = session.device().flush();
        if (result == DeviceResult::Busy) {
            std::printf("The fill rule put package %u off: %u in the unit by its cursors, %u by "
                        "the host's reckoning.\n",
                        sent + 1, session.device().packagesInUnit(),
                        session.device().reckonedPending());
            session.device().discardUnsent();
            break;
        }
        if (result != DeviceResult::Ok) {
            session.explain(result);
            ok = false;
            break;
        }
        ++sent;
        Status now;
        ok = session.status(now);
        if (ok) {
            after.push_back(now);
        }
    }
    if (ok && !after.empty()) {
        std::printf("\n%u packages sent. After each:\n", sent);
        for (std::size_t i = 0; i < after.size(); ++i) {
            std::printf("  %zu: pkgCount 0x%04X  play 0x%04X  circ 0x%04X  %u in the unit\n", i + 1,
                        after[i].pkgCount, after[i].playCursor, after[i].circBuffCursor,
                        inUnit(after[i]));
        }
        std::printf("A further send now would be %s by the fill rule. It isn't tried.\n\n",
                    hardsid::mayTakePackages(after.back()) ? "ALLOWED" : "refused");
    }
    session.trace().budget(0, 64);
    const bool drained =
        ok && session.drain(3000.0 + static_cast<double>(sent) * delay / 1000.0, 5.0);
    session.trace().all();
    Status last = session.device().lastStatus();
    std::printf("\n");
    printStatusLine("at the end", last);
    printCursorNotes(session.meter());
    std::printf("NOTE DOWN: the lines after each send. As measured (run 7): circ one slot on at "
                "once, play on the slot that is executing, pkgCount one up each time and never "
                "down.\n");
    const bool pass = drained && sent != 0 && inUnit(last) <= 1
                      && last.sysMode == hardsid::sysModeReady;
    verdict(pass, pass ? "the unit took the packages, executed them all (one slot left between "
                         "the cursors) and the mode is still 0x0081."
                       : "see the lines above.");
    return conclude(session, pass);
}

// --- note and pitch (steps 8 and 9) -------------------------------------------------------

// A socket the model has (#304): a UPlay has 2, a Uno 1.
bool socketOnModel(Session& session, const Options& options)
{
    const unsigned sockets = hardsid::socketCount(session.model());
    if (options.socket >= 1 && static_cast<unsigned>(options.socket) <= sockets) {
        return true;
    }
    std::fprintf(stderr, "This model has %u socket%s: --socket 1%s.\n", sockets,
                 sockets == 1 ? "" : "s", sockets == 1 ? "" : "..2");
    return false;
}

// A UPlay connects the socket's chip with its relay first: power off, the switch, power
// on and a reset, about 250 ms of the unit's time. Nothing on the other models.
bool connectSocket(Session& session, const Options& options)
{
    if (session.model() != hardsid::Model::UPlay) {
        return true;
    }
    std::array<DeviceOp, hardsid::maxControlOps> ops{};
    const std::size_t count = hardsid::relayOps(static_cast<std::uint8_t>(options.socket - 1), ops);
    std::printf("Relay: connecting SID %d (power off, the switch, power on and a reset: 250 ms).\n",
                options.socket);
    return session.send(std::span<const DeviceOp>(ops.data(), count)) && session.flush();
}

int playNote(const Options& options, unsigned fn, const Wave& wave, double length)
{
    Session session(options);
    if (!session.usable() || !socketOnModel(session, options) || !session.open(onlySocket(options.socket))
        || !connectSocket(session, options)) {
        return exitFail;
    }
    // The reset is queued (about 41 ms). Let it run out, so the note starts on an idle
    // unit and the time from the send to a moving cursor can be read off the trace.
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    std::printf("\nNote on: Fn %u (%.2f Hz at 1 MHz), %s, for %.1f s, in packages of %u cycles.\n",
                fn, hzAt1MHz(fn), wave.name, length, packageSpan);
    session.trace().budget(2, 12);
    session.trace().mark();
    const std::vector<DeviceOp> on = noteOn(wireIndex(options), fn, wave.bits);
    bool ok = session.send(on);
    ok = ok && session.idle(static_cast<std::uint64_t>(length * 1e6));
    ok = ok && session.flush();
    session.trace().all();
    std::printf("NOTE DOWN: in the trace above, the time from the first OUT to the first status "
                "with a moved play cursor.\n");
    return conclude(session, ok);
}

int commandNote(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    const Wave* wave = findWave(options.wave, "saw");
    if (!wave || options.fn > 0xFFFF) {
        std::fprintf(stderr, "note: --wave is tri, saw, pulse or noise; --fn is 1..65535.\n");
        return exitUsage;
    }
    const unsigned fn = options.fn != 0 ? options.fn : fnA4At1MHz;
    const double length = seconds(options, 1.0, 60.0);
    announce(options, "note: a reset, one note and the silence");
    const int code = playNote(options, fn, *wave, length);
    if (code == exitPass) {
        std::printf("LISTEN: one clean note of about %.1f s from socket %d (a %s), then silence. No "
                    "arming writes were sent.\n",
                    length, options.socket,
                    options.chips[static_cast<std::size_t>(options.socket - 1)].c_str());
    }
    return code;
}

int commandPitch(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    const Wave* wave = findWave(options.wave, "tri");
    if (!wave || options.fn > 0xFFFF) {
        std::fprintf(stderr, "pitch: --wave is tri, saw, pulse or noise; --fn is 1..65535.\n");
        return exitUsage;
    }
    const unsigned fn = options.fn != 0 ? options.fn : fnA4At1MHz;
    const double length = seconds(options, 10.0, 120.0);
    announce(options, "pitch: A4 for beating against a 440 Hz sine");
    std::printf("Start the sine on the Mac first, in another terminal, a little longer than this "
                "note:\n  audio_probe --frequency 440 --seconds %.0f\n\n",
                std::min(60.0, length + 10.0));
    const int code = playNote(options, fn, *wave, length);
    std::printf("LISTEN: the beat between the two tones. Fn 7382 (corrected for 1 MHz): slower "
                "than 1 Hz.\nFn 7493 (the PAL value, uncorrected): about 6.6 Hz. This one was Fn "
                "%u, %.2f Hz at exactly 1 MHz.\n",
                fn, hzAt1MHz(fn));
    std::printf("NOTE DOWN: beats counted over the note / its seconds = Hz off; Hz off / 440 x "
                "1,000,000 = the size of\nthe clock offset in ppm (to about 100 ppm over 30 s). "
                "Its sign comes from 'drift', not from here.\n");
    return code;
}

// --- abort (step 10) ---------------------------------------------------------------------

int commandAbort(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    constexpr std::uint32_t noteOffAfter = 5'000'000;
    const Wave saw = *findWave("", "saw");
    announce(options, "abort: a note whose note-off is queued 5 s away, aborted after 1 s");

    Session session(options);
    if (!session.usable() || !session.open(onlySocket(options.socket))) {
        return exitFail;
    }
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    const std::uint8_t socket = wireIndex(options);
    session.setSpan(0);
    session.trace().mark();
    std::printf("\nOne package: the note on, a 5,000,000-cycle delay, the gate off.\n");
    bool ok = session.send(noteOn(socket, fnA4At1MHz, saw.bits));
    ok = ok && session.send(writeOp(noteOffAfter, socket, regControl, saw.bits));
    ok = ok && session.flush();
    if (!ok) {
        return conclude(session, false);
    }
    session.trace().budget(0, 8);
    ok = session.watch(1000.0, 50.0);
    session.trace().all();
    if (!ok) {
        return conclude(session, false);
    }

    std::printf("\nAbort (the block goes out only if pkgCount isn't 0, which it is after any "
                "package):\n");
    const double before = session.trace().sinceMarkMs();
    const DeviceResult result = session.device().abort();
    if (result != DeviceResult::Ok) {
        session.explain(result);
        verdict(false, "the abort didn't empty the queue within 500 ms.");
        return conclude(session, false);
    }
    Status first;
    Status second;
    if (!session.status(first) || !session.status(second)) {
        return conclude(session, false);
    }
    std::printf("\n");
    printStatusLine("after the abort, first ", first);
    printStatusLine("after the abort, second", second);
    const std::int64_t took = session.device().lastAbortUs();
    if (took >= 0) {
        std::printf("NOTE DOWN: the abort block went out %.0f ms after the note; pkgCount read 0 "
                    "%.1f ms after the block.\n",
                    before, static_cast<double>(took) / 1000.0);
    } else {
        std::printf("NOTE DOWN: pkgCount read 0 after a package was sent, so no abort block went "
                    "out: that isn't the running count of runs 6-8. The note-off is still in the "
                    "unit and comes at 5 s.\n");
    }
    // The abort block takes a slot itself, so one package in the unit is what an aborted
    // unit reads.
    const bool pass = took >= 0 && first.pkgCount == 0 && second.pkgCount == 0
                      && inUnit(first) <= 1 && inUnit(second) <= 1
                      && first.sysMode == hardsid::sysModeReady
                      && second.sysMode == hardsid::sysModeReady;
    verdict(pass, pass ? "pkgCount 0, nothing in the unit but the abort's own slot, and sysMode "
                         "0x0081 after the abort."
                       : "see the two status lines.");
    // The abort only drops the queue: the chip still has its gate on. The silence that
    // follows is what stops the note.
    const int code = conclude(session, pass);
    std::printf("LISTEN: the note stops about 1 s after it began, not 5 s.\n");
    return code;
}

// --- underrun (step 11) ------------------------------------------------------------------

int commandUnderrun(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    const double hold = std::clamp(options.hold > 0.0 ? options.hold : 2.0, 0.2, 30.0);
    const Wave saw = *findWave("", "saw");
    announce(options, "underrun: a note-on with nothing queued after it, then the silence");

    Session session(options);
    if (!session.usable() || !session.open(onlySocket(options.socket))) {
        return exitFail;
    }
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    session.setSpan(0);
    session.trace().mark();
    std::printf("\nOne package: the note on and a %u-cycle delay. Then nothing for %.1f s.\n",
                packageSpan, hold);
    bool ok = session.send(noteOn(wireIndex(options), fnA4At1MHz, saw.bits));
    ok = ok && session.idle(packageSpan);
    ok = ok && session.flush();
    session.trace().budget(0, 16);
    ok = ok && session.watch(hold * 1000.0, 50.0);
    session.trace().all();
    if (!ok) {
        return conclude(session, false);
    }
    Status during;
    if (!session.status(during)) {
        return conclude(session, false);
    }
    // Run out: the play cursor rests on the note's slot, and the note's package has ended.
    const bool ranOut = session.device().queueEmpty();
    std::printf("\n");
    printStatusLine("with the queue run out", during);

    std::printf("\nNow the silence:\n");
    if (!session.silence()) {
        verdict(false, "the silence didn't go through after the underrun.");
        return conclude(session, false);
    }
    Status after;
    if (!session.status(after)) {
        return conclude(session, false);
    }
    printStatusLine("after the silence     ", after);
    const bool moved = after.playCursor != during.playCursor;
    const bool idleAgain = session.device().queueEmpty();
    const bool pass = ranOut && during.sysMode == hardsid::sysModeReady && idleAgain
                      && after.sysMode == hardsid::sysModeReady && moved;
    std::printf("Unit idle during the hold (%u in the unit by the cursors): %s; play cursor "
                "moved by the silence: %s; idle again after it: %s; sysMode 0x0081 throughout: "
                "%s\n",
                inUnit(during), ranOut ? "yes" : "NO", moved ? "yes" : "NO",
                idleAgain ? "yes" : "NO",
                during.sysMode == hardsid::sysModeReady && after.sysMode == hardsid::sysModeReady
                    ? "yes"
                    : "NO");
    verdict(pass, pass ? "the unit took packages again after running empty: no wedge."
                       : "see the lines above.");
    const int code = conclude(session, pass);
    std::printf("LISTEN: the note holds for about %.1f s, then stops.\n", hold);
    return code;
}

// --- gap and digi (step 13) --------------------------------------------------------------

int commandGap(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    if (options.gap < hardsid::minDelay || options.gap > 255) {
        std::fprintf(stderr, "gap: --gap is 4..255 cycles (4 is the least the unit takes).\n");
        return exitUsage;
    }
    const double length = seconds(options, 3.0, 60.0);
    const std::uint32_t gap = options.gap;
    constexpr std::uint32_t period = 100'000;  // 10 pairs a second
    const auto pairs = static_cast<unsigned>(length * 10.0);
    const std::uint8_t socket = wireIndex(options);
    const std::uint8_t saw = findWave("", "saw")->bits;
    announce(options, "gap: two writes to one register a few cycles apart");

    Session session(options);
    if (!session.usable() || !session.open(onlySocket(options.socket))) {
        return exitFail;
    }
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    session.trace().mark();
    session.trace().budget(3, 4);
    // The note of 'note', but with the gate still off.
    std::vector<DeviceOp> setup = noteOn(socket, fnA4At1MHz, saw);
    setup.back().value = saw;
    bool ok = session.send(setup);

    const auto phase = [&](std::uint8_t first, std::uint8_t second) {
        for (unsigned i = 0; i < pairs && ok; ++i) {
            // Each pair opens a package, so no package end falls between the two writes.
            ok = session.flush();
            ok = ok && session.send(writeOp(writeGap, socket, regControl, first));
            ok = ok && session.send(writeOp(gap, socket, regControl, second));
            ok = ok && session.idle(period - gap - writeGap);
        }
    };

    std::printf("\nPhase 1, %.1f s: gate on, gate off %u cycles later, 10 times a second.\n"
                "LISTEN: silence (faint ticks at most). A steady tone means the second write was "
                "lost.\n",
                length, gap);
    phase(static_cast<std::uint8_t>(saw | gateBit), saw);
    ok = ok && session.idle(500'000);
    std::printf("\nPhase 2, %.1f s: gate off, gate on %u cycles later, 10 times a second.\n"
                "LISTEN: a steady tone. Silence means the second write was lost.\n",
                length, gap);
    phase(saw, static_cast<std::uint8_t>(saw | gateBit));
    ok = ok && session.flush();
    session.trace().all();
    const int code = conclude(session, ok);
    std::printf("LISTEN: silence for %.1f s, half a second's pause, a steady tone for %.1f s, "
                "silence. If not, again with --gap 8.\n",
                length, length);
    return code;
}

int commandDigi(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    const double length = seconds(options, 3.0, 60.0);
    constexpr std::uint32_t samplePeriod = 125;  // 8 kHz at 1 MHz
    // One period of a 1 kHz sine in the volume register's 4 bits.
    constexpr std::uint8_t sine[8] = {8, 13, 15, 13, 8, 2, 0, 2};
    const auto samples = static_cast<std::uint64_t>(length * 8000.0);
    const std::uint8_t socket = wireIndex(options);
    announce(options, "digi: a 1 kHz tone made of 8,000 volume writes a second ($18)");
    if (options.chips[static_cast<std::size_t>(options.socket - 1)] == "8580") {
        std::printf("An 8580 plays volume samples very quietly: expect a faint tone here.\n\n");
    }

    Session session(options);
    if (!session.usable() || !session.open(onlySocket(options.socket))) {
        return exitFail;
    }
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    session.trace().mark();
    session.trace().budget(1, 6);
    // From here on a read that finds the unit idle is an underrun.
    session.meter() = RateMeter{};
    bool ok = true;
    for (std::uint64_t i = 0; i < samples && ok; ++i) {
        ok = session.send(writeOp(samplePeriod, socket, regVolume, sine[i % 8]));
    }
    ok = ok && session.flush();
    session.trace().all();
    const hardsid::DeviceStats& stats = session.device().stats();
    std::printf("\n%llu writes in %llu packages; %llu sends put off by the fill rule; unit found "
                "idle while sending %llu times.\n",
                static_cast<unsigned long long>(stats.writesSent),
                static_cast<unsigned long long>(stats.packagesSent),
                static_cast<unsigned long long>(stats.busy),
                static_cast<unsigned long long>(session.meter().emptySeen));
    const int code = conclude(session, ok);
    std::printf("LISTEN: a clean, steady 1 kHz tone for %.1f s, then silence. Crackle or a "
                "wavering pitch means writes came late or were lost.\n",
                length);
    return code;
}

// --- replug (step 14) --------------------------------------------------------------------

bool unitPresent(Session& session, bool& byHotplug)
{
    byHotplug = false;
    if (SimulatedUnit* unit = session.simulated()) {
        session.clock().sleepUs(250'000);
        return unit->present();
    }
    hardsid::UsbHost* host = session.host();
    if (host->pollHotplug(250).arrived) {
        byHotplug = true;
        return true;
    }
    std::vector<hardsid::UsbDeviceInfo> devices;
    if (host->list(devices) != hardsid::UsbResult::Ok) {
        return false;
    }
    return std::any_of(devices.begin(), devices.end(), [&](const hardsid::UsbDeviceInfo& info) {
        return hardsid::isSupportedProduct(info.productId)
               && (session.options().port.empty() || info.location() == session.options().port);
    });
}

int commandReplug(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    const double patience = std::clamp(options.wait, 5.0, 600.0);
    const Wave saw = *findWave("", "saw");
    announce(options, "replug: a held note, for unplugging and re-plugging the USB cable");

    Session session(options);
    if (!session.usable() || !session.open(onlySocket(options.socket))) {
        return exitFail;
    }
    if (!session.drain(1000.0)) {
        return conclude(session, false);
    }
    session.setSpan(0);
    session.trace().mark();
    bool ok = session.send(noteOn(wireIndex(options), fnA4At1MHz, saw.bits));
    ok = ok && session.idle(packageSpan);
    ok = ok && session.flush();
    if (!ok) {
        return conclude(session, false);
    }
    if (SimulatedUnit* unit = session.simulated()) {
        const std::int64_t now = session.clock().nowUs();
        unit->unplugBetween(now + 1'000'000,
                            now + 1'000'000
                                + static_cast<std::int64_t>(options.simulatedUnplug * 1e6));
    }

    std::printf("\n>>> The note is held. UNPLUG the USB cable now (the unit keeps its own power). "
                "Waiting up to %.0f s.\n",
                patience);
    session.trace().budget(0, 4);
    const std::int64_t start = session.clock().nowUs();
    std::int64_t lastGoodUs = start;
    DeviceResult seen = DeviceResult::Ok;
    double failingReadMs = 0.0;
    while (static_cast<double>(session.clock().nowUs() - start) < patience * 1e6) {
        if (stopRequested()) {
            return conclude(session, false);
        }
        if (session.host() && session.host()->pollHotplug(0).left) {
            std::printf("[%10.3f ms] hotplug notice: a HardSID left\n", session.trace().sinceMarkMs());
        }
        Status now;
        const std::int64_t before = session.clock().nowUs();
        const DeviceResult result = session.device().readStatus(now);
        if (result == DeviceResult::Ok) {
            lastGoodUs = session.clock().nowUs();
        } else if (result != DeviceResult::Timeout) {
            seen = result;
            failingReadMs = static_cast<double>(session.clock().nowUs() - before) / 1000.0;
            break;
        }
        session.clock().sleepUs(50'000);
    }
    session.trace().all();
    if (seen == DeviceResult::Ok) {
        std::printf("No unplug was seen in %.0f s.\n", patience);
        verdict(false, "nothing to judge.");
        return conclude(session, false);
    }
    std::printf("\nThe unplug was seen as: ");
    session.explain(seen);
    std::printf("NOTE DOWN: seen %.0f ms after the last good status (polled every 50 ms); the "
                "read that failed took %.1f ms.\n",
                static_cast<double>(session.clock().nowUs() - lastGoodUs) / 1000.0, failingReadMs);
    std::printf("NOTE DOWN: does the note still sound now, with the cable out?\n");

    std::printf("\n>>> RE-PLUG the cable now. Waiting up to %.0f s.\n", patience);
    const std::int64_t waitStart = session.clock().nowUs();
    bool back = false;
    bool byHotplug = false;
    while (!back && static_cast<double>(session.clock().nowUs() - waitStart) < patience * 1e6) {
        if (stopRequested()) {
            break;
        }
        back = unitPresent(session, byHotplug);
    }
    if (!back) {
        std::printf("The unit didn't come back.\n");
        verdict(false, "no re-plug seen.");
        return conclude(session, false);
    }
    std::printf("The unit is back after %.1f s, seen by %s.\n",
                static_cast<double>(session.clock().nowUs() - waitStart) / 1e6,
                byHotplug ? "a hotplug notice" : "the device list");
    // The system needs a moment to configure a device it has just found.
    session.sleepMs(500.0);
    const bool reopened = session.open(onlySocket(options.socket)) && session.drain(1000.0);
    const bool pass = seen == DeviceResult::Gone && reopened;
    verdict(pass, pass ? "the unplug read as Gone, and the unit opened again (its reset silences "
                         "the socket)."
                       : reopened ? "the unit opened again, but the unplug didn't read as Gone."
                                  : "the unit didn't open again.");
    return conclude(session, pass);
}

// --- silence -----------------------------------------------------------------------------

int commandSilence(const Options& options)
{
    if (options.socket != 0 && !haveSocket(options)) {
        return exitUsage;
    }
    SocketSet sockets;
    sockets.fill(options.socket == 0);
    if (options.socket != 0) {
        sockets = onlySocket(options.socket);
    }
    std::printf("silence: the open sequence (it aborts whatever is queued), then our silence and "
                "reset with $18 = 0 on %s.\n\n",
                options.socket == 0 ? "all four sockets" : "the one socket named");
    Session session(options);
    const bool ok = session.usable() && session.open(sockets) && session.drain(1500.0);
    if (!ok) {
        if (session.usable()) {
            session.finish();
        }
        std::printf("\n*** COULD NOT SILENCE THE UNIT. If a note still sounds, switch the HardSID "
                    "off. ***\n\n");
        return exitNotSilenced;
    }
    // The reset was the silence: nothing is left to do at the end.
    session.forgetTouched();
    std::printf("\n");
    printStatusLine("status", session.device().lastStatus());
    const bool pass = session.device().lastStatus().sysMode == hardsid::sysModeReady;
    verdict(pass, pass ? "the silence and reset were executed and the queue is empty."
                       : "the queue is empty, but sysMode isn't 0x0081.");
    return conclude(session, pass);
}

} // namespace

// --- Dispatch ----------------------------------------------------------------------------

void printUsage()
{
    std::puts(
        "Usage: hardsid_probe [global options] <command> [options]\n"
        "\n"
        "The bring-up tool for a HardSID 4U, UPlay or Uno (DESIGN 7.3, docs/hardsid-usb.md). One\n"
        "command for each checklist step, in this order. Every command prints what it sends\n"
        "and reads.\n"
        "\n"
        "  list                       2  the descriptors and the port; claims nothing\n"
        "  open [--hold S]            3  configuration and claim only; --hold keeps the claim\n"
        "  status                     4  two status reads; nothing is sent\n"
        "  mode                       5  the mode block if needed, poll for 0x0081\n"
        "  tail [--delay C] [--seconds S]\n"
        "                             6  silent: packages of one delay (5000 cycles, 60 s;\n"
        "                                no package under 4000 cycles)\n"
        "  fill [--packages N] [--delay C]\n"
        "                             7  silent: up to 8 packages in the unit, never more\n"
        "  note --socket N [--fn F] [--wave tri|saw|pulse|noise] [--seconds S]\n"
        "                             8  reset, a note (1 s), silence\n"
        "  pitch --socket N [--fn F] [--seconds S]\n"
        "                             9  A4 (Fn 7382, 10 s) to beat against a 440 Hz sine\n"
        "  abort --socket N          10  a note with its note-off 5 s away, aborted at 1 s\n"
        "  underrun --socket N [--hold S]\n"
        "                            11  a note-on and nothing after it (2 s), then silence\n"
        "  drift [--variant a|b|c] [--socket N] [--packages N] [--gap C]\n"
        "                            12  the clock: a is silent; b writes 0 to $02 of a socket\n"
        "  gap --socket N [--gap C] [--seconds S]\n"
        "                            13  two writes 4 cycles apart (3 s a phase)\n"
        "  digi --socket N [--seconds S]\n"
        "                            13  a 1 kHz tone of 8,000 $18 writes a second (3 s)\n"
        "  replug --socket N [--wait S]\n"
        "                            14  a held note while the cable is pulled and put back\n"
        "  silence [--socket N]          the emergency command: abort, silence, reset, $18 = 0\n"
        "  relay --socket N              a UPlay: connect SID N (1 or 2) with the relay\n"
        "  power [--seconds S]           a UPlay or a Uno: switch the chip on, hold (2 s), off\n"
        "\n"
        "Global options:\n"
        "  --dry-run       no USB I/O: prints the bytes; a simulated unit answers\n"
        "  --shape S       a (default), b, or vendor (2,048-byte transfers)\n"
        "  --chips LIST    what is in sockets 1-4, for the texts (default 6581,6581,6581,8580)\n"
        "  --port P        the unit at this port, as 'list' prints it (default: the first one)\n"
        "  --model M       4u, uplay or uno (default: the model of the unit found; 4u on a dry\n"
        "                  run). The UPlay and the Uno are untested: please report what happens\n"
        "  --verbose       print every transfer of a long loop too\n"
        "  --help\n"
        "\n"
        "Sockets are numbered 1-4 as on the unit. A command that makes sound needs --socket,\n"
        "says which socket and chip it drives before it writes, and leaves the chips silent\n"
        "when it ends, also on an error, on Ctrl-C, Ctrl-\\, Ctrl-Z (which stops it too: it is\n"
        "never suspended), a closed terminal and a closed pipe. Not on kill -9: then run\n"
        "'silence'. Keep the speaker low the first time. On the unit this was written with,\n"
        "the speaker is on the jack of sockets 1 and 2 (try --socket 1 first).\n"
        "USB: on macOS the probe uses IOKit directly and opens nothing but the HardSID ('list'\n"
        "opens nothing at all); on Linux and Windows it uses libusb.\n"
        "Exit codes: 0 pass, 1 fail, 2 usage, 3 the unit could not be silenced, 130 stopped.");
}

// --- The UPlay's and the Uno's power and relay (#304) --------------------------------------

int commandRelay(const Options& options)
{
    if (!haveSocket(options)) {
        return exitUsage;
    }
    Session session(options);
    if (!session.usable()) {
        return exitFail;
    }
    if (session.model() != hardsid::Model::UPlay) {
        std::fprintf(stderr, "relay: only a UPlay has a relay (use --model uplay on a dry run).\n");
        return exitUsage;
    }
    if (!socketOnModel(session, options) || !session.open(SocketSet{}) || !connectSocket(session, options)) {
        return conclude(session, false);
    }
    const bool ok = session.drain(1000.0);
    std::printf("LISTEN: the relay clicks (maybe twice: on, and its coil let go), with no pop from the "
                "output.\nThen try 'note --socket %d': the note must come from SID %d.\n",
                options.socket, options.socket);
    return conclude(session, ok);
}

int commandPower(const Options& options)
{
    Session session(options);
    if (!session.usable()) {
        return exitFail;
    }
    if (session.model() == hardsid::Model::FourU) {
        std::fprintf(stderr, "power: a 4U has no power words (use --model uplay or uno on a dry run).\n");
        return exitUsage;
    }
    // A Uno is switched on by the open itself, before its reset; a UPlay by the relay
    // switch, which powers its chip on behind the relay.
    SocketSet sockets{};
    sockets[0] = true;
    if (!session.open(sockets)) {
        return exitFail;
    }
    Options first = options;
    first.socket = 1;
    bool ok = connectSocket(session, first) && session.drain(1000.0);
    const double hold = seconds(options, 2.0, 60.0);
    std::printf("On: holding for %.1f s.\n", hold);
    ok = ok && session.sleepMs(hold * 1000.0);
    std::printf("Off: muted, then 5 V off.\n");
    session.device().powerOff();
    ok = ok && session.drain(1000.0);
    std::printf("LISTEN: no pop or hum when it was switched on and off. NOTE DOWN: anything heard.\n");
    return conclude(session, ok);
}

int runCommand(const Options& options)
{
    struct Entry {
        const char* name;
        int (*run)(const Options&);
    };
    static constexpr Entry entries[] = {
        {"list", commandList},       {"open", commandOpen},     {"status", commandStatus},
        {"mode", commandMode},       {"tail", commandTail},     {"fill", commandFill},
        {"note", commandNote},       {"pitch", commandPitch},   {"abort", commandAbort},
        {"underrun", commandUnderrun}, {"drift", commandDrift}, {"gap", commandGap},
        {"digi", commandDigi},       {"replug", commandReplug}, {"silence", commandSilence},
        {"relay", commandRelay},     {"power", commandPower},
    };
    for (const Entry& entry : entries) {
        if (options.command == entry.name) {
            return entry.run(options);
        }
    }
    std::fprintf(stderr, "Unknown command '%s'.\n\n", options.command.c_str());
    printUsage();
    return exitUsage;
}

} // namespace flipsid::probe
