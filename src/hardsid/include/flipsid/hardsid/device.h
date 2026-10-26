// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// A HardSID 4U (or, untested, a UPlay or a Uno: setModel()) over a UsbTransport (DESIGN
// §7.3, "Protocol as we will implement it"): the open sequence, the status read, package
// submission under the fill rule, the partial-send rule, the abort and the mode block. It decides nothing about timing: the
// scheduler (later, in core/sidout) hands it device ops and asks where the unit is.
//
// Every call is bounded: a transfer by 250 ms, a poll loop by 500 ms. One thread uses a
// device. Nothing in submit(), flush() or the status read allocates.
//
// How the unit's status is read here was measured on a 4U (docs/hardsid-bringup-log.md,
// runs 3-11): the two cursors say what is in the unit, pkgCount only that something was
// received since the last abort or mode block. The bring-up probe (tools/hardsid_probe,
// #261) is the first user, and it calls the steps one at a time:
//
//     HardSidDevice device(transport);
//     device.claim();              // checklist step 3: stops after the claim
//     device.readStatus(status);   // step 4
//     device.ensureMode();         // step 5
//
// The player's path is the whole sequence:
//
//     OpenParams params;
//     params.sockets = {true, true, false, false};
//     if (device.open(params) == DeviceResult::Ok) {
//         SubmitResult sent = device.submit(ops);   // Busy: the unit holds 8 packages
//     }

#pragma once

#include <flipsid/hardsid/protocol.h>
#include <flipsid/hardsid/transport.h>
#include <flipsid/sidout/device_op.h>
#include <flipsid/sidout/sid_device.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace flipsid::hardsid {

// Host time for the poll loops and the dead-reckoned queue, passed in so tests run on a
// clock of their own.
class DeviceClock {
public:
    virtual std::int64_t nowUs() noexcept = 0;
    virtual void sleepUs(std::int64_t us) noexcept = 0;

protected:
    ~DeviceClock() = default;
};

// std::chrono::steady_clock and std::this_thread::sleep_for.
DeviceClock& steadyDeviceClock() noexcept;

enum class DeviceState : std::uint8_t {
    Closed,
    Claimed,       // the interface is ours; no mode block, abort or reset yet
    Ready,         // the open sequence ran: packages may be sent
    NotConnected,  // not found at the open, or unplugged since
    InUse,         // another program has the unit
    Failed         // see failure(); reopen with the whole open sequence
};

// The results every SID device driver gives (sidout's SidDevice): Ok, Busy (the fill rule
// says no: nothing was sent, try again later), Timeout (one transfer timed out and
// nothing went out; the unit is still open), Gone (unplugged; closed), InUse (the claim
// was refused; closed), Failed (closed; failure() says why) and NotOpen (the call needs a
// claimed or ready device).
using sidout::DeviceResult;

enum class DeviceFailure : std::uint8_t {
    None,
    OpenRefused,    // the system wouldn't open the unit (on Linux: no udev rule)
    Configuration,  // reading or setting the configuration
    Claim,          // the claim failed for another reason than "in use", after the retries
    Transfer,       // a transfer failed with something else than a timeout or an unplug
    ShortStatus,    // a status read gave fewer than 64 bytes
    ModeTimeout,    // sysMode didn't read 0x0081 within the poll time
    AbortTimeout,   // pkgCount didn't read 0 within the poll time after an abort block
    PartialSend,    // the rest of a package that stopped part-way didn't go out either
    NotResponding,  // three timeouts in a row
    QueueStuck      // the open sequence's reset couldn't be queued
};

const char* deviceStateName(DeviceState state) noexcept;
const char* deviceResultName(DeviceResult result) noexcept;
// A short English reason, for the log and the probe; the UI words its own.
const char* deviceFailureText(DeviceFailure failure) noexcept;

// How many times the claim is tried, and how far apart. Only for errors that may pass
// (the interface not there yet after a re-plug or a SET_CONFIGURATION; it was there at
// once on macOS, run 2, so this may never happen). Access and Busy mean another program
// has the unit and are final.
inline constexpr unsigned claimAttempts = 3;
inline constexpr std::int64_t claimRetryUs = 20'000;
// Between two status reads of a poll loop.
inline constexpr std::int64_t pollIntervalUs = 2'000;
// "Three timeouts in a row", on the status reads or on the sends: the unit is wedged, and
// by third-party notes only its power switch recovers it.
inline constexpr unsigned maxTimeoutsInARow = 3;
// What one status read may move the reckoning's end times forward by: 1/128 (0.78 %) of
// the time since the read before it, and 2 ms at most. A crystal is off by a fraction of
// that; see reckonedPending().
inline constexpr std::int64_t reckonPullDivisor = 128;
inline constexpr std::int64_t reckonPullMaxUs = 2'000;

struct OpenParams {
    PackageShape shape = PackageShape::A;
    // The sockets that have a chip set: each is reset (with $18 = 0) at the end of the
    // open sequence. None set: no SID write is sent at all.
    std::array<bool, sidout::maxSockets> sockets{};
    // A second fill limit, by the host's clock (see reckonedPending()).
    bool reckonGuard = true;
};

// How far a submit() got: the ops it took are never handed back, also when the result is
// Busy.
using sidout::SubmitResult;

struct DeviceStats {
    std::uint64_t packagesSent = 0;
    std::uint64_t transfersOut = 0;    // packages and command blocks; a resumed one counts once
    std::uint64_t cyclesSent = 0;      // the delay sum of the packages sent
    std::uint64_t writesSent = 0;
    std::uint64_t statusReads = 0;
    std::uint64_t busy = 0;            // sends the fill rule put off
    std::uint64_t timeouts = 0;
    std::uint64_t partialSends = 0;    // transfers that stopped part-way and were resumed
    std::uint64_t modeBlocks = 0;
    std::uint64_t aborts = 0;          // abort blocks sent
};

class HardSidDevice {
public:
    explicit HardSidDevice(UsbTransport& transport,
                           DeviceClock& clock = steadyDeviceClock()) noexcept;
    // Closes the transport. No transfer: silence is the caller's, before this.
    ~HardSidDevice();

    HardSidDevice(const HardSidDevice&) = delete;
    HardSidDevice& operator=(const HardSidDevice&) = delete;

    // Which of the family it is (#304): how SID writes are encoded, and a Uno's power at
    // the open. Set before open(); the 4U by default.
    void setModel(Model model) noexcept { model_ = model; }
    Model model() const noexcept { return model_; }

    // --- The open sequence, as one call and as its steps --------------------------------

    // Opens the unit, reads the configuration and sets it to 1 only if it isn't, and
    // claims interface 0. No transfer. Ok leaves the device Claimed.
    DeviceResult claim();

    // The whole sequence: claim(); read the status; if the mode isn't 1, abort when
    // pkgCount isn't 0 (the vendor's order), send the mode block and poll for 0x0081;
    // abort if pkgCount isn't 0 (still, or with the mode set already); reset every socket
    // in `params.sockets`. pkgCount isn't 0 on any unit that got a package since its last
    // abort, idle or not, so a warm unit nearly always gets the abort block. Ok leaves the
    // device Ready, with the reset queued (about 41 ms on the unit's timeline; waitEmpty()
    // waits for it). Starts from scratch whatever the state was, so it is also the reopen.
    // The reckoning starts from nothing too: after the abort nothing of anyone's is left
    // in the unit.
    DeviceResult open(const OpenParams& params);

    // --- Status --------------------------------------------------------------------------

    // One status read. The unit answers with its state now: a read right after a send
    // shows circBuffCursor moved (run 7).
    DeviceResult readStatus(Status& out);
    // The last one read, by any call.
    const Status& lastStatus() const noexcept { return status_; }

    // --- Command blocks ------------------------------------------------------------------

    // Reads the status and sends the mode block unless the mode's low nibble is 1 already,
    // then polls for 0x0081. Before the block, the abort block if pkgCount isn't 0: a mode
    // block never goes into a queue that isn't empty.
    DeviceResult ensureMode();
    // Reads the status and sends the abort block, but only when pkgCount isn't 0 (with 0
    // nothing was received since the last abort or mode block, so nothing is there to
    // drop), then polls pkgCount back to 0: about 12 ms on the unit. Drops what submit()
    // holds unsent either way.
    DeviceResult abort();

    // --- Packages ------------------------------------------------------------------------

    // Packs ops into packages and sends each one that fills, under the fill rule: before a
    // send the status is read, and if the unit would hold more than 8 packages with what
    // is due (mayTakePackages() in protocol.h) nothing goes out and the result is Busy.
    // The status is read only then, never for an op that just goes into the open package. A call that finds a transfer still due from the last one
    // sends that first, and takes nothing while it can't.
    SubmitResult submit(std::span<const sidout::DeviceOp> ops);
    // Closes the open package and sends it, under the same rule. Ok means nothing is held
    // back any more; with nothing to send it does no USB I/O at all.
    DeviceResult flush();
    // Something accepted by submit() hasn't gone out yet.
    bool hasUnsent() const noexcept { return pendingPackages_ != 0 || !encoder_.empty(); }
    // Forgets it, with no USB I/O: what the unit already has plays on.
    void discardUnsent() noexcept { dropUnsent(); }

    // Polls the status until queueEmpty(). Timeout when it isn't by then, with the device
    // left as it is: the caller knows how long its queue should take.
    DeviceResult waitEmpty(unsigned timeoutMs);
    // Packages in the unit as of the last status read, the executing one included; an idle
    // unit reads 1 (see packagesInUnit() in protocol.h).
    unsigned packagesInUnit() const noexcept;
    // Nothing queued and nothing executing: at most the one slot the play cursor rests on
    // as of the last status read, and by the reckoning every package this device sent has
    // ended. The cursors alone can't say whether the last package is still running. What
    // another process left executing isn't seen here; open() aborts that.
    bool queueEmpty() const noexcept;

    // --- Position ------------------------------------------------------------------------

    // Device cycles executed, as of the last status read: the start of the package the
    // play cursor is on, so it steps when the cursor does and is good to one package. The
    // last package of a queue counts as executed once the reckoning says it has ended,
    // because the cursor stays on it. Never steps back. After an abort the dropped
    // packages count as executed, so a caller starts its timeline again there.
    std::uint64_t position() const noexcept { return position_; }
    // The delay sum of the packages sent that position() doesn't count yet.
    std::uint64_t queuedCycles() const noexcept { return queuedCycles_; }

    // Packages of this device's that should still be in the unit by the host's clock,
    // the executing one included. Each one sent gets an end time as if the unit ran at
    // 1 MHz from the moment it got it, and every status read corrects those times by the
    // cursors, so a unit a few hundred ppm off can't drift away from them over a long
    // run: later without limit when the unit is behind, earlier by at most
    // 1/reckonPullDivisor of the time since the status read before when it is ahead.
    //
    // Two uses. It tells an idle unit from one executing its last package, which read the
    // same in the cursors. And with OpenParams::reckonGuard it is a second fill limit:
    // the cursors' distance is taken modulo the ring, so 16 packages read as none, and a
    // status that read low for any reason would let the ring fill. Writing into a full
    // ring was never tested and may wedge the unit or play garbage. The limit on the
    // correction is what keeps that guard: one wrong status moves it by 2 ms at most.
    unsigned reckonedPending() const noexcept;

    // How long the play cursor has stood still with more than one package in the unit,
    // across the status reads so far; 0 when it moved at the last one, or when the unit
    // holds one package or none (an idle unit's cursor rests on its last slot for good).
    // A unit whose cursor stays put for 500 ms with packages of 15 ms is wedged; the
    // caller judges, because only it knows how long its packages are.
    std::int64_t cursorStillUs() const noexcept;

    // --- State ---------------------------------------------------------------------------

    // A UPlay or a Uno: queues its power-off (muted, then 5 V off) and sends it, without
    // waiting for the unit. Nothing on a 4U, or on a device that isn't Ready.
    void powerOff() noexcept;
    // Releases the interface and closes the unit. Forgets what was unsent.
    void close() noexcept;

    DeviceState state() const noexcept { return state_; }
    DeviceFailure failure() const noexcept { return failure_; }
    // The transport's result behind the last failure, for the log.
    UsbResult lastUsbResult() const noexcept { return lastUsb_; }
    const DeviceStats& stats() const noexcept { return stats_; }
    PackageShape shape() const noexcept { return encoder_.shape(); }
    // Claim() found another configuration than 1 and set it.
    bool configurationWasSet() const noexcept { return configurationWasSet_; }
    // The configuration claim() read before that.
    int configurationRead() const noexcept { return configurationRead_; }
    // What the last abort block and the last mode block took, from the block to the status
    // that ended its poll; -1 when the last open(), abort() or ensureMode() sent none.
    std::int64_t lastAbortUs() const noexcept { return lastAbortUs_; }
    std::int64_t lastModeUs() const noexcept { return lastModeUs_; }
    const PackageEncoder& encoder() const noexcept { return encoder_; }

private:
    struct Sent {
        std::uint64_t cycles = 0;
        std::int64_t endUs = 0;  // reckoned, and corrected by the cursors
    };

    bool isOpen() const noexcept
    {
        return state_ == DeviceState::Claimed || state_ == DeviceState::Ready;
    }
    std::size_t transferPackages() const noexcept;

    DeviceResult fail(DeviceFailure failure, UsbResult usb) noexcept;
    DeviceResult gone() noexcept;
    DeviceResult inUse(UsbResult usb) noexcept;
    DeviceResult timedOut(unsigned& inARow) noexcept;
    void dropUnsent() noexcept;
    // Nothing of ours counts as in the unit any more: after an abort, and at a claim.
    void forgetQueue() noexcept;
    void correctReckoning(std::int64_t nowUs, std::int64_t sinceLastUs) noexcept;

    DeviceResult readStatusNow();
    DeviceResult sendBytes(std::span<const std::uint8_t> bytes);
    DeviceResult modeFromStatus();
    DeviceResult abortFromStatus();
    DeviceResult stage(bool flushing);
    DeviceResult sendPending();
    void noteSent(const PackageInfo& info, std::int64_t nowUs) noexcept;

    UsbTransport& transport_;
    DeviceClock& clock_;
    Model model_ = Model::FourU;
    DeviceState state_ = DeviceState::Closed;
    DeviceFailure failure_ = DeviceFailure::None;
    UsbResult lastUsb_ = UsbResult::Ok;
    DeviceStats stats_;
    Status status_;
    bool hasStatus_ = false;
    // Counted for each direction on its own: the status may still answer while the OUT
    // endpoint refuses every package, and that unit is wedged all the same.
    unsigned inTimeouts_ = 0;
    unsigned outTimeouts_ = 0;
    bool configurationWasSet_ = false;
    int configurationRead_ = 0;
    bool reckonGuard_ = true;
    std::int64_t lastAbortUs_ = -1;
    std::int64_t lastModeUs_ = -1;
    std::int64_t cursorMovedUs_ = 0;
    std::int64_t statusUs_ = 0;

    PackageEncoder encoder_;
    // Closed packages waiting for their transfer: one, or four with the vendor's shape.
    std::array<std::uint8_t, vendorTransferSize> pending_{};
    std::array<PackageInfo, vendorTransferSize / packageSize> pendingInfo_{};
    std::size_t pendingPackages_ = 0;

    // The last packages sent, newest last: what position() and the reckoning go by.
    std::array<Sent, ringPackages> sent_{};
    std::size_t sentCount_ = 0;
    std::int64_t reckonedEndUs_ = 0;
    std::uint64_t position_ = 0;
    std::uint64_t queuedCycles_ = 0;
};

} // namespace flipsid::hardsid
