// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// The HardSID 4U's wire protocol as flipSID speaks it (DESIGN §7.3, "Protocol as we will
// implement it"), and the UPlay's and the Uno's, which differ in their writes and add
// power and relay words (#304, untested): the constants, the encoder that packs device ops into 512-byte
// packages, the two command blocks and the status parser. No USB and no I/O: the
// transport sends what this makes.
//
// An independent implementation from protocol facts. They have a single origin (the
// vendor's client library and one USB capture that agrees with it). Measured on a unit
// since (docs/hardsid-bringup-log.md, 2026-10-10): the ids and endpoints, the status
// words, the mode and abort blocks, shape A at 200 packages a second and SID writes. Not
// run on a unit yet: shapes B and Stream.
//
//     PackageEncoder encoder(PackageShape::A);
//     Package package;
//     for (const sidout::DeviceOp& op : ops) {
//         while (!encoder.add(op)) {      // full: send the package, then the op goes in
//             encoder.take(package);
//             send(package);
//         }
//     }
//     if (encoder.take(package)) {        // flush the part-filled one
//         send(package);
//     }

#pragma once

#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace flipsid::hardsid {

// --- Identity and endpoints -------------------------------------------------------------

inline constexpr std::uint16_t vendorId = 0x6581;
inline constexpr std::uint16_t productId4U = 0x8580;
// The same family with other write and power commands (#304): built from the reference
// code alone (JSIDPlay2's hardsid.js), never run on a unit.
inline constexpr std::uint16_t productIdUPlay = 0x8581;
inline constexpr std::uint16_t productIdUno = 0x8582;

enum class Model : std::uint8_t {
    FourU,  // four sockets, all sounding at once
    UPlay,  // two sockets; a relay connects one of them at a time
    Uno     // one socket, its 5 V off until it is switched on
};

// Nullopt for a product id outside the family.
constexpr std::optional<Model> modelOf(std::uint16_t productId) noexcept
{
    switch (productId) {
    case productId4U: return Model::FourU;
    case productIdUPlay: return Model::UPlay;
    case productIdUno: return Model::Uno;
    default: return std::nullopt;
    }
}

constexpr unsigned socketCount(Model model) noexcept
{
    return model == Model::FourU ? 4 : model == Model::UPlay ? 2 : 1;
}

// Sockets that can sound at the same time: a UPlay's relay connects one of its two.
constexpr unsigned liveSocketCount(Model model) noexcept
{
    return model == Model::FourU ? 4 : 1;
}

inline constexpr int usbConfiguration = 1;
inline constexpr int usbInterface = 0;
inline constexpr std::uint8_t endpointOut = 0x02;  // bulk: packages and command blocks
inline constexpr std::uint8_t endpointIn = 0x81;   // bulk: the status
// Isochronous, unused; named so the probe can check the descriptors.
inline constexpr std::uint8_t endpointIsoOut = 0x04;
inline constexpr std::uint8_t endpointIsoIn = 0x83;
inline constexpr std::size_t usbPacketSize = 64;

inline constexpr unsigned transferTimeoutMs = 250;
inline constexpr unsigned pollTimeoutMs = 500;

// --- Words ------------------------------------------------------------------------------
//
// A word is two bytes: data, then command. A SID write's command is
// (socket << 5) | register, so it never reaches the three below.

inline constexpr std::uint8_t commandDelayLow = 0xEE;   // wait `data` cycles
inline constexpr std::uint8_t commandDelayHigh = 0xEF;  // wait `data` * 256 cycles
inline constexpr std::uint8_t commandEnd = 0xFF;        // FF FF: the end of a package

// The vendor's notes: "never use delays shorter than 4 cycles". Every EE word the encoder
// emits is at least this.
inline constexpr std::uint32_t minDelay = 4;
// Measured (bring-up runs 14-16): the delay before a write runs as 6 cycles when it is
// 4 or 5, and as itself from 6 up, an EF word before the EE one included. A delay word
// with no write after it is exact from 4. So a write's whole delay is never under this.
inline constexpr std::uint32_t minWriteDelay = 6;
inline constexpr std::uint32_t maxPairDelay = 0xFFFF;  // one hi/lo pair

constexpr std::uint8_t writeCommand(std::uint8_t socket, std::uint8_t reg) noexcept
{
    return static_cast<std::uint8_t>((socket << 5) | reg);
}

// A UPlay or a Uno takes every SID write as the 4U's socket 4 would: the relay, not the
// command, says which chip gets it.
constexpr std::uint8_t writeCommand(Model model, std::uint8_t socket, std::uint8_t reg) noexcept
{
    return model == Model::FourU ? writeCommand(socket, reg) : static_cast<std::uint8_t>(0x80 | reg);
}

// --- The UPlay's and the Uno's control words (#304) -------------------------------------
//
// From the reference code only. The power word's data is three bits: 5 V off, reset
// released, output muted. The relay words pick the UPlay's chip; the coil is let go of
// with a word that is also a write of 0 to register $00, sent while the chip has no power.

inline constexpr std::uint8_t commandPower = 0xF0;
inline constexpr std::uint8_t powerOffBit = 0x01;
inline constexpr std::uint8_t resetReleasedBit = 0x02;
inline constexpr std::uint8_t muteBit = 0x04;
inline constexpr std::uint8_t commandRelaySid1 = 0xA0;
inline constexpr std::uint8_t commandRelaySid2 = 0xC0;
inline constexpr std::uint8_t commandRelayRelease = 0x80;

// Delays in the sequences, in device cycles (1 MHz).
inline constexpr std::uint32_t powerSettleCycles = 60'000;
inline constexpr std::uint32_t relaySettleCycles = 30'000;
inline constexpr std::uint32_t powerLeadCycles = 5'000;
// The reference allows one relay switch per 250 ms; the switch itself takes about 210 ms
// of the unit's time, and the rest is waited at its end.
inline constexpr std::uint32_t relayIntervalCycles = 250'000;

// The longest sequence below.
inline constexpr std::size_t maxControlOps = 10;

// 5 V on and a hardware reset (a Uno at its open): the chip's registers are 0 afterwards.
std::size_t powerOnOps(std::span<sidout::DeviceOp, maxControlOps> out) noexcept;
// Muted, then 5 V off: a UPlay or a Uno at its close.
std::size_t powerOffOps(std::span<sidout::DeviceOp, maxControlOps> out) noexcept;
// A UPlay's chip in `socket` (0 or 1) connected: power off, the relay switched, power on
// and a reset, then the rest of relayIntervalCycles. Nothing for another socket.
std::size_t relayOps(std::uint8_t socket, std::span<sidout::DeviceOp, maxControlOps> out) noexcept;

// --- Packages and the device's ring -----------------------------------------------------

inline constexpr std::size_t packageSize = 512;  // one slot of the device's ring
inline constexpr std::size_t wordsPerPackage = packageSize / 2;
inline constexpr std::size_t shapeAMaxWords = 254;
// The vendor's transfer: four slots at once.
inline constexpr std::size_t vendorTransferSize = 4 * packageSize;

inline constexpr std::uint16_t ringSize = 0x2000;  // 8,192 bytes
inline constexpr std::size_t ringPackages = ringSize / packageSize;
// Both cursors run from here to ringBase + ringSize - packageSize (0x3E00), in steps of
// packageSize, and wrap.
inline constexpr std::uint16_t ringBase = 0x2000;
// The fill rule: at most this many packages in the unit, the executing one included. Half
// the ring, which is where the vendor reports busy; writing into a full ring was never
// tested.
inline constexpr unsigned maxPendingPackages = 8;

using Package = std::array<std::uint8_t, packageSize>;

// How a package is laid out. The probe picks (checklist step 6); A comes first.
enum class PackageShape : std::uint8_t {
    // Up to 254 words, then FF FF, then zeros.
    A,
    // Exactly 256 words and no FF FF: a part-filled package is filled by splitting its
    // delays into words of 4 cycles or more, and with 4-cycle words on credit when it
    // holds too little delay (1,024 cycles fill an empty one).
    B,
    // The vendor's way: a full package is 256 words with no FF FF, so the transport can
    // send four as one 2,048-byte transfer; only a part-filled one, a flush, ends with
    // FF FF and zeros. A flush at 255 words is filled to 256 as in shape B, so FF FF is
    // never a package's last word: a zero word always follows it, as in shape A.
    Stream
};

struct PackageInfo {
    std::uint16_t words = 0;   // without the FF FF
    std::uint16_t writes = 0;
    std::uint64_t cycles = 0;  // the sum of its delay words: what it adds to the device's timeline
    bool operator==(const PackageInfo&) const = default;
};

// Packs device ops into packages. A stream encoder: it carries the delay debt, and what
// didn't fit, from one package to the next. Nothing here allocates.
//
// Delays (the vendor's encoding, with our floor):
// - 0 sends nothing; below 256 `n EE`; a low byte of 0 `hi EF`; otherwise `hi EF`,
//   `lo EE`. Above 65,535 `FF EF` words (65,280 cycles each) come first.
// - Floor: an EE word is never under 4 cycles, so 1-3 cycles go out as 4 (0x0102 becomes
//   `01 EF 04 EE`). A write's delay of 1-5 cycles goes out as 6, which is what the unit
//   takes for it anyway. The cycles added are a debt, repaid from later delays, which
//   are shortened but never below their floor.
// - A hi/lo pair never straddles two packages. With one word of room, the delay is split
//   instead: one EE word here, and the rest, 4 cycles or more, opens the next package.
//
// A write is never reordered or dropped, with one exception: an op that isValid() says
// no to keeps its delay and loses its write (see rejected()).
class PackageEncoder {
public:
    explicit PackageEncoder(PackageShape shape = PackageShape::A, Model model = Model::FourU) noexcept;

    PackageShape shape() const noexcept { return shape_; }
    // How SID writes are encoded, and whether control words are taken (not on a 4U).
    Model model() const noexcept { return model_; }
    // For the next package; the open one keeps its shape unless it is still empty.
    void setShape(PackageShape shape) noexcept;

    // Adds an op to the open package. False, with nothing taken, when the package is
    // full: take() it first. An op that was accepted is never handed back: what didn't
    // fit of it opens the next package.
    bool add(const sidout::DeviceOp& op) noexcept;
    // Adds ops while they are accepted and returns how many were.
    std::size_t add(std::span<const sidout::DeviceOp> ops) noexcept;

    // Nothing to send: take() would return nullopt.
    bool empty() const noexcept { return words_ == 0; }
    // add() would refuse.
    bool full() const noexcept { return full_; }
    std::size_t words() const noexcept { return words_; }

    // Closes the open package into `out`, always all 512 bytes of it, and opens the next
    // with whatever was held over. Nullopt, and `out` untouched, when there is nothing to
    // send: an empty package is never made, because its first word would be FF FF, which
    // the device reads as a command ("set mode") there.
    std::optional<PackageInfo> take(Package& out) noexcept;

    // Cycles the encoder added that later delays haven't repaid yet: the device's
    // timeline is this far behind the ops'.
    std::uint64_t debt() const noexcept { return debt_; }
    // Delay accepted but not in a package yet (the rest of a split delay).
    std::uint64_t heldCycles() const noexcept { return carry_; }
    // Writes dropped because their socket or register was out of range for the model,
    // and control words for a 4U.
    std::uint64_t rejected() const noexcept { return rejected_; }

    // After an abort: forgets the open package, what was held over and the debt.
    void reset() noexcept;

private:
    std::size_t capacity() const noexcept;
    void put(std::uint8_t data, std::uint8_t command) noexcept;
    bool emitCarry() noexcept;
    void advance() noexcept;
    void fillToCapacity() noexcept;

    Package buffer_{};
    std::size_t words_ = 0;
    std::uint16_t writes_ = 0;
    std::uint64_t cycles_ = 0;
    std::uint64_t carry_ = 0;  // delay still to emit before heldWrite_
    std::uint64_t debt_ = 0;
    std::uint64_t rejected_ = 0;
    std::uint8_t heldData_ = 0;
    std::uint8_t heldCommand_ = 0;
    bool hasHeldWrite_ = false;
    bool full_ = false;
    PackageShape shape_;
    PackageShape nextShape_;
    Model model_;
};

// --- Command blocks ---------------------------------------------------------------------
//
// The only two packages whose first word is FF FF.

// Measured (bring-up log, runs 5, 6, 8 and 10): the cursors read "one package in the
// unit" after either, and pkgCount counts from 0 again. The abort block takes the slot at
// circBuffCursor and the play cursor goes onto it; after the mode block on a cold unit
// the play cursor read 0x3E00, one slot behind a circBuffCursor that stayed at 0x2000.

// FF FF 01 00 and zeros: "set mode 1". Sent when modeNeedsSetting() says so; the status
// then reads sysModeReady within the poll timeout (3 ms on the unit).
Package modeBlock() noexcept;
// FF FF FF FF and zeros: drops what is queued. Sent only when pkgCount isn't 0, which
// means "something was received since the last abort or mode block", not "something is
// queued": an idle unit takes it without harm. pkgCount is then polled back to 0: it
// reads pkgCountAborting first, with the cursors as they were, and 0 some 6-12 ms later,
// with the cursors moved.
Package abortBlock() noexcept;

// --- Status -----------------------------------------------------------------------------

inline constexpr std::size_t statusSize = 64;
inline constexpr std::size_t statusOffsetPkgCount = 0x18;
inline constexpr std::size_t statusOffsetPlayCursor = 0x1A;
inline constexpr std::size_t statusOffsetCircBuffCursor = 0x1C;
inline constexpr std::size_t statusOffsetSysMode = 0x1E;
inline constexpr std::uint16_t sysModeReady = 0x0081;
// pkgCount while the unit carries out an abort block.
inline constexpr std::uint16_t pkgCountAborting = 0xFFFF;

struct Status {
    // Measured on the unit (docs/hardsid-bringup-log.md, runs 6-8):
    // a running count of the packages received since the last abort or mode block. It
    // never goes down by itself; an abort shows 0xFFFF for a moment, then 0.
    std::uint16_t pkgCount = 0;
    // The slot of the package that is executing, or that was executed last: it stays on
    // the last slot when the unit runs empty. Both cursors read ringBase on a cold unit.
    std::uint16_t playCursor = 0;
    // Where the next package lands; it moves as soon as a package is received.
    std::uint16_t circBuffCursor = 0;
    std::uint16_t sysMode = 0;
    // All of it. Word 0x12 read 0x2000 and word 0x16 0x07D0 in every block so far; what
    // they mean isn't known. 0x20-0x3F fit, in every block of runs 3-10, the first 32
    // bytes of the ring's first slot (0x2000): 0xFF on a cold unit and after an abort,
    // else the head of whatever landed in that slot last. Inferred, not tested on purpose.
    std::array<std::uint8_t, statusSize> raw{};

    // A little-endian word of the block, for the bytes without a name.
    std::uint16_t word(std::size_t offset) const noexcept;
    bool operator==(const Status&) const = default;
};

// Nullopt unless there are exactly 64 bytes: a short read is the transport's failure, not
// a status to guess from.
std::optional<Status> parseStatus(std::span<const std::uint8_t> bytes) noexcept;

// The mode block is skipped when the low nibble already reads 1.
constexpr bool modeNeedsSetting(std::uint16_t sysMode) noexcept
{
    return (sysMode & 0x0F) != 1;
}

// Packages in the unit, the one that is executing included: the distance between the two
// cursors. An idle unit reads 1 (the play cursor stays on the last slot it executed), a
// cold one 0, so 1 means "one executing, or none": only time tells those apart.
constexpr unsigned packagesInUnit(std::uint16_t playCursor, std::uint16_t circBuffCursor) noexcept
{
    return static_cast<unsigned>((circBuffCursor - playCursor) & (ringSize - 1)) / packageSize;
}

// The fill rule's first half (the other, the queue under D, is the scheduler's): `count`
// more packages may go while the unit then holds at most maxPendingPackages. An idle unit
// counts as holding one, so it takes 7. By the cursors only: pkgCount is a 16-bit running
// count, and it reads pkgCountAborting after 65,535 packages too (16 min 22 s of play
// without an abort). Refusing then stopped the unit for good, since nothing more was sent
// to move the count on (#423, seen on the unit, 2026-10-27). The driver's own abort is
// waited out before anything else goes (HardSidDevice::abortFromStatus()).
constexpr bool mayTakePackages(const Status& status, unsigned count = 1) noexcept
{
    return packagesInUnit(status.playCursor, status.circBuffCursor) + count <= maxPendingPackages;
}

// Free bytes in the device's ring, from the two cursors (the vendor's arithmetic; nothing
// of ours goes by it). With the cursors equal it says the whole ring: right for a cold
// unit, but 16 packages in the unit would read the same, like packagesInUnit()'s 0. That
// is why the fill rule stops at half the ring. An idle unit reads one slot less than the
// whole ring, because the play cursor rests on the last slot it executed.
constexpr std::uint16_t ringFreeBytes(std::uint16_t playCursor, std::uint16_t circBuffCursor) noexcept
{
    if (playCursor < circBuffCursor) {
        return static_cast<std::uint16_t>(playCursor + ringSize - circBuffCursor);
    }
    if (playCursor > circBuffCursor) {
        return static_cast<std::uint16_t>(playCursor - circBuffCursor);
    }
    return ringSize;
}

constexpr std::uint16_t ringFreeBytes(const Status& status) noexcept
{
    return ringFreeBytes(status.playCursor, status.circBuffCursor);
}

} // namespace flipsid::hardsid
