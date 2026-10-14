// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/sidout/sequences.h>

namespace flipsid::sidout {

namespace {

constexpr unsigned voiceCount = 3;
// A voice's registers, from its base ($00, $07, $0E).
constexpr std::uint8_t voiceStride = 7;
constexpr std::uint8_t regFreqLo = 0;
constexpr std::uint8_t regFreqHi = 1;
constexpr std::uint8_t regPulseLo = 2;
constexpr std::uint8_t regPulseHi = 3;
constexpr std::uint8_t regControl = 4;
constexpr std::uint8_t regAttackDecay = 5;
constexpr std::uint8_t regSustainRelease = 6;
constexpr std::uint8_t regFilterCutoffLo = 0x15;
constexpr std::uint8_t regFilterCutoffHi = 0x16;
constexpr std::uint8_t regFilterControl = 0x17;
constexpr std::uint8_t regVolume = 0x18;

constexpr std::uint8_t gateBit = 0x01;
constexpr std::uint8_t testBit = 0x08;

constexpr std::uint8_t voiceReg(unsigned voice, std::uint8_t reg) noexcept
{
    return static_cast<std::uint8_t>(voice * voiceStride + reg);
}

// The sockets to act on: in the caller's order, without bad or repeated ones, so a
// sequence can't outgrow OpSequence or reach the wire as another command.
struct SocketList {
    std::array<const SocketState*, maxSockets> items{};
    std::size_t size = 0;
};

SocketList validSockets(std::span<const SocketState> sockets, bool onlySounding) noexcept
{
    SocketList list;
    unsigned seen = 0;
    for (const SocketState& state : sockets) {
        if (state.socket >= maxSockets || (seen & (1u << state.socket)) != 0) {
            continue;
        }
        seen |= 1u << state.socket;
        if (onlySounding && state.silent) {
            continue;
        }
        list.items[list.size++] = &state;
    }
    return list;
}

class Writer {
public:
    explicit Writer(OpSequence& sequence) noexcept : sequence_(sequence) {}

    void write(std::uint8_t socket, std::uint8_t reg, std::uint8_t value) noexcept
    {
        sequence_.ops[sequence_.size++] = writeOp(nextDelay_, socket, reg, value);
        nextDelay_ = sequenceWriteGap;
    }

    // The next write waits this long instead of the usual gap.
    void waitBeforeNext(std::uint32_t cycles) noexcept { nextDelay_ = cycles; }

private:
    OpSequence& sequence_;
    std::uint32_t nextDelay_ = sequenceWriteGap;
};

void appendSilence(Writer& out, const SocketList& sockets, VolumeRegister volume) noexcept
{
    if (sockets.size == 0) {
        return;
    }
    // Rates first, so the release that the gate write starts is the fastest one.
    for (std::size_t i = 0; i < sockets.size; ++i) {
        const SocketState& state = *sockets.items[i];
        for (unsigned voice = 0; voice < voiceCount; ++voice) {
            out.write(state.socket, voiceReg(voice, regAttackDecay), 0);
            out.write(state.socket, voiceReg(voice, regSustainRelease), 0);
            out.write(state.socket, voiceReg(voice, regControl),
                      static_cast<std::uint8_t>(state.control[voice] & ~gateBit));
        }
    }
    // One wait for all sockets, counted from the last gate write: every voice then gets
    // the settle time or a little more.
    out.waitBeforeNext(silenceSettleCycles);
    for (std::size_t i = 0; i < sockets.size; ++i) {
        const SocketState& state = *sockets.items[i];
        for (unsigned voice = 0; voice < voiceCount; ++voice) {
            out.write(state.socket, voiceReg(voice, regFreqLo), 0);
            out.write(state.socket, voiceReg(voice, regFreqHi), 0);
            out.write(state.socket, voiceReg(voice, regControl), 0);
        }
        // Last, with the envelopes at 0, so the step is the only thing heard.
        if (volume == VolumeRegister::Zero) {
            out.write(state.socket, regVolume, 0);
        }
    }
}

void appendReset(Writer& out, const SocketList& sockets, VolumeRegister volume) noexcept
{
    for (std::size_t i = 0; i < sockets.size; ++i) {
        const std::uint8_t socket = sockets.items[i]->socket;
        for (unsigned voice = 0; voice < voiceCount; ++voice) {
            out.write(socket, voiceReg(voice, regControl), testBit);
        }
        // These nine writes are also what holds the test bit: no wait of its own.
        for (unsigned voice = 0; voice < voiceCount; ++voice) {
            out.write(socket, voiceReg(voice, regPulseLo), 0);
            out.write(socket, voiceReg(voice, regPulseHi), 0);
        }
        out.write(socket, regFilterCutoffLo, 0);
        out.write(socket, regFilterCutoffHi, 0);
        out.write(socket, regFilterControl, 0);
        if (volume == VolumeRegister::Zero) {
            out.write(socket, regVolume, 0);
        }
        for (unsigned voice = 0; voice < voiceCount; ++voice) {
            out.write(socket, voiceReg(voice, regControl), 0);
        }
    }
}

} // namespace

SocketState socketStateFromImage(std::uint8_t socket,
                                 std::span<const std::uint8_t, sidRegisterCount> image) noexcept
{
    SocketState state;
    state.socket = socket;
    state.silent = true;
    for (unsigned voice = 0; voice < voiceCount; ++voice) {
        state.control[voice] = image[voiceReg(voice, regControl)];
        for (const std::uint8_t reg :
             {regFreqLo, regFreqHi, regControl, regAttackDecay, regSustainRelease}) {
            if (image[voiceReg(voice, reg)] != 0) {
                state.silent = false;
            }
        }
    }
    return state;
}

OpSequence silenceSequence(std::span<const SocketState> sockets, VolumeRegister volume) noexcept
{
    OpSequence sequence;
    Writer out(sequence);
    appendSilence(out, validSockets(sockets, false), volume);
    return sequence;
}

OpSequence resetSequence(std::span<const SocketState> sockets, VolumeRegister volume) noexcept
{
    OpSequence sequence;
    Writer out(sequence);
    // The reset writes $18 itself, so the silence in front of it never does.
    appendSilence(out, validSockets(sockets, true), VolumeRegister::Keep);
    appendReset(out, validSockets(sockets, false), volume);
    return sequence;
}

OpSequence testToneSequence(std::uint8_t socket) noexcept
{
    OpSequence sequence;
    if (socket >= maxSockets) {
        return sequence;
    }
    Writer out(sequence);
    out.write(socket, regVolume, 0x0F);
    out.write(socket, voiceReg(0, regFreqLo), static_cast<std::uint8_t>(testToneFrequency & 0xFF));
    out.write(socket, voiceReg(0, regFreqHi), static_cast<std::uint8_t>(testToneFrequency >> 8));
    out.write(socket, voiceReg(0, regPulseLo), 0x00);
    out.write(socket, voiceReg(0, regPulseHi), 0x08);
    out.write(socket, voiceReg(0, regAttackDecay), 0x00);
    out.write(socket, voiceReg(0, regSustainRelease), 0xF0);
    out.write(socket, voiceReg(0, regControl), testToneControl);
    return sequence;
}

} // namespace flipsid::sidout
