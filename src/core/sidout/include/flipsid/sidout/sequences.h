// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// How flipSID silences and resets a real SID: plain register lists of our own, derived
// from how the chip works and not taken from another player, so the binary stays
// GPL-2.0-or-later (DESIGN §7.3, "Protocol as we will implement it"; user decision,
// 2026-10-10). Not tried by ear yet: the bring-up probe (#261) is the first to play them.
//
// Both are pure functions with no stream dependency, so the probe can play "reset, a
// note, silence" before the scheduler exists:
//
//     const SocketState sockets[] = {{.socket = 2}, {.socket = 3}};
//     const OpSequence reset = resetSequence(sockets, VolumeRegister::Zero);  // on open
//     device.submit(reset.span());
//
// Rules both keep:
// - Writes are 8 device cycles apart (the hardware asks for 4 at least; whether that is
//   enough is still to be measured), the first one included, so sequences can follow
//   each other or any other write.
// - Registers $19-$1F are never written.
// - $18 (volume and filter mode) is left alone unless the caller asks: a volume step
//   clicks on a 6581. It is zeroed only when a unit is opened and on quit.
// - Nothing is pitch-corrected: the only frequency written is 0, and the delays are
//   device cycles as they stand, so the sequences bypass the clock adapter.

#pragma once

#include <flipsid/sidout/device_op.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace flipsid::sidout {

inline constexpr std::uint32_t sequenceWriteGap = 8;
// The wait between the two halves of the silence. The envelope's rate counter has 15
// bits, so after a rate change it can run up to 32,768 cycles before it matches again
// (the ADSR delay bug); the fastest release then takes about 6,000 more. Rounded up.
inline constexpr std::uint32_t silenceSettleCycles = 40'000;
inline constexpr std::size_t silenceWritesPerSocket = 18;
inline constexpr std::size_t resetWritesPerSocket = 15;

enum class VolumeRegister : std::uint8_t {
    Keep,  // $18 isn't touched
    Zero   // one more write a socket: $18 = 0 (open and quit only)
};

// One socket to act on, with what its chip last got.
struct SocketState {
    std::uint8_t socket = 0;  // 0-3
    // The three control registers ($04, $0B, $12) as last written, so the silence can
    // clear the gate bit and nothing else. Zero when unknown (a unit just opened, or left
    // droning by a crash): the voices then lose their waveform at once, while the
    // envelope still ramps down.
    std::array<std::uint8_t, 3> control{};
    // The silence has run since the chip last sounded, so the reset skips it. Only
    // resetSequence() looks at this.
    bool silent = false;
};

// From the scheduler's `chip` image of a socket. Silent means the image is in the state
// the silence leaves: every voice with frequency, control, attack/decay and
// sustain/release at 0. (That says nothing about a release still running: the caller
// knows when it queued the silence.)
SocketState socketStateFromImage(std::uint8_t socket,
                                 std::span<const std::uint8_t, sidRegisterCount> image) noexcept;

// The silence and the reset for one socket, plus the $18 write once.
inline constexpr std::size_t maxSequenceOps =
    maxSockets * (silenceWritesPerSocket + resetWritesPerSocket + 1);

// A sequence by value, so making one never allocates.
struct OpSequence {
    std::array<DeviceOp, maxSequenceOps> ops{};
    std::size_t size = 0;

    std::span<const DeviceOp> span() const noexcept { return {ops.data(), size}; }
    const DeviceOp* begin() const noexcept { return ops.data(); }
    const DeviceOp* end() const noexcept { return ops.data() + size; }
    const DeviceOp& operator[](std::size_t index) const noexcept { return ops[index]; }
    // How long the sequence takes on the device, in its cycles.
    std::uint64_t cycles() const noexcept { return totalDelay(span()); }
};

// Silences every socket given, whatever its `silent` flag says: 18 writes a socket and
// one 40,000-cycle wait for all of them together (40.6 ms on four sockets).
//
// Per voice: attack/decay and sustain/release to 0, the fastest rates, then the control
// register with only its gate bit cleared, so the envelope ramps down instead of
// clicking. After the wait: frequency 0 and control 0, which stops a 6581 leaking the
// waveform at envelope 0.
//
// Sockets above 3 and repeated sockets are skipped.
OpSequence silenceSequence(std::span<const SocketState> sockets,
                           VolumeRegister volume = VolumeRegister::Keep) noexcept;

// Resets every socket given, once per new subtune and when a unit is opened: the silence
// for the sockets that aren't `silent` (none of it when all are), then 15 writes a socket.
//
// Per voice the test bit, which zeroes the oscillator so that every start has the same
// phase, as the emulation's has; pulse width and the filter registers $15-$17 to 0; then
// control 0. There is no second wait: the test bit acts at once, and it stays set for the
// nine writes in between (72 cycles or more). The one thing a longer hold could do is
// restore a noise register that a tune locked, and that takes about 58,000 cycles on a
// 6581 and 9.8 s on an 8580 by reSID's model: too long for a tune start, so a locked
// noise register isn't restored.
//
// Afterwards $00-$17 hold 0 (the frequency and envelope registers from the silence, which
// a `silent` flag vouches for), and $18 too with VolumeRegister::Zero.
OpSequence resetSequence(std::span<const SocketState> sockets,
                         VolumeRegister volume = VolumeRegister::Keep) noexcept;

// The control register a test tone leaves in voice 1: a sawtooth with the gate on.
inline constexpr std::uint8_t testToneControl = 0x21;
// A4 on a chip clocked at 1 MHz: 440 Hz x 2^24 / 1,000,000 (the probe's `note`).
inline constexpr std::uint16_t testToneFrequency = 7382;

// The start of a socket's test tone (the Output tab's socket Test): volume 15 with the
// filter off, voice 1's frequency, the fastest attack with sustain 15, and the gate last,
// so the level stays the same until the silence. Eight writes, 8 cycles apart. The caller
// lets it sound and then sends silenceSequence() with the control value above.
OpSequence testToneSequence(std::uint8_t socket) noexcept;

} // namespace flipsid::sidout
