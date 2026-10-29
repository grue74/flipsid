#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
"""Writes the playback comparison's two test tunes (#437, DESIGN §7.3, "Test set").

    python3 tools/test_tunes/make_test_tunes.py

pitch_scale.sid   a 440 Hz marker, then a chromatic scale on voice 1 from C0 up to A#7
                  (B7 is past the SID's top at PAL), pure triangle, no filter, 2 s
                  (100 frames) a note with the gate held. The analysis measures each
                  note's pitch in cents.
timing_click.sid  a 20 ms, 2 kHz triangle burst every 50 frames, forever, the first one
                  50 frames after init (on a frame like the others, not straight after
                  init), each from the oscillator's reset. The analysis takes the drift
                  between two clocks from the bursts' onsets.

Both are PSID v2, PAL, 6581, played on the vertical blank, at $1000. Envelopes have
attack, decay and release 0 so the ADSR delay bug can't move a note (it needs a change
of rate). The tables hold the frequency registers as reSID would want them at the PAL
clock (985,248 Hz); the HardSID's pitch correction rescales them for its 1 MHz.

The files are small and checked in; run this again only after changing it.
"""

import os
import struct

PAL_CLOCK = 985248.0
FRAMES_PER_NOTE = 100
CLICK_PERIOD = 50
CLICK_FRAMES = 1
CLICK_HZ = 2000.0
LOAD = 0x1000

OPCODES = {
    ("lda", "imm"): 0xA9, ("lda", "abs"): 0xAD, ("lda", "absx"): 0xBD,
    ("ldx", "imm"): 0xA2, ("ldx", "abs"): 0xAE,
    ("sta", "abs"): 0x8D, ("sta", "absx"): 0x9D,
    ("inc", "abs"): 0xEE, ("dex", ""): 0xCA,
    ("cmp", "imm"): 0xC9, ("cmp", "abs"): 0xCD, ("cmp", "absx"): 0xDD,
    ("bne", "rel"): 0xD0, ("beq", "rel"): 0xF0, ("bpl", "rel"): 0x10, ("bcs", "rel"): 0xB0,
    ("jsr", "abs"): 0x20, ("jmp", "abs"): 0x4C, ("rts", ""): 0x60,
}
SIZES = {"imm": 2, "abs": 3, "absx": 3, "rel": 2, "": 1}


def assemble(program, origin):
    """A two-pass assembler for the few instructions the tunes use.

    program: a list of labels (str ending in ':'), instructions as tuples
    (mnemonic, mode, operand), and data as bytes. Operands are numbers or label names.
    """
    labels = {}
    pc = origin
    for item in program:
        if isinstance(item, str):
            labels[item.rstrip(":")] = pc
        elif isinstance(item, (bytes, bytearray)):
            pc += len(item)
        else:
            pc += SIZES[item[1]]
    out = bytearray()
    pc = origin
    for item in program:
        if isinstance(item, str):
            continue
        if isinstance(item, (bytes, bytearray)):
            out += item
            pc += len(item)
            continue
        mnemonic, mode, *rest = item
        operand = rest[0] if rest else None
        value = labels[operand] if isinstance(operand, str) else operand
        out.append(OPCODES[(mnemonic, mode)])
        if mode == "imm":
            out.append(value & 0xFF)
        elif mode in ("abs", "absx"):
            out += struct.pack("<H", value)
        elif mode == "rel":
            offset = value - (pc + 2)
            assert -128 <= offset <= 127, f"branch to {operand} too far"
            out.append(offset & 0xFF)
        pc += SIZES[mode]
    return bytes(out), labels


def register(hz):
    value = round(hz * 16777216.0 / PAL_CLOCK)
    assert 0 < value <= 0xFFFF, hz
    return value


def sequencer(steps):
    """A tune that steps through `steps`, (frequency register, control, frames) each, one
    frame at a time, and holds the last one. Voice 1, AD = $00, SR = $F0."""
    count = len(steps)
    assert count <= 255
    program = [
        "init:",
        ("ldx", "imm", 0x18), ("lda", "imm", 0x00),
        "clear:",
        ("sta", "absx", 0xD400), ("dex", ""), ("bpl", "rel", "clear"),
        ("lda", "imm", 0x00), ("sta", "abs", 0xD405),   # attack 0, decay 0
        ("lda", "imm", 0xF0), ("sta", "abs", 0xD406),   # sustain 15, release 0
        ("lda", "imm", 0x0F), ("sta", "abs", 0xD418),   # volume 15, no filter
        ("lda", "imm", 0x00), ("sta", "abs", "step"),
        ("jsr", "abs", "apply"),
        ("rts", ""),
        "play:",
        ("lda", "abs", "step"), ("cmp", "imm", count), ("bcs", "rel", "done"),
        ("inc", "abs", "frame"),
        ("ldx", "abs", "step"),
        ("lda", "abs", "frame"), ("cmp", "absx", "frames"), ("bne", "rel", "done"),
        ("inc", "abs", "step"),
        ("lda", "abs", "step"), ("cmp", "imm", count), ("bcs", "rel", "done"),
        ("jsr", "abs", "apply"),
        "done:",
        ("rts", ""),
        "apply:",
        ("lda", "imm", 0x00), ("sta", "abs", "frame"),
        ("ldx", "abs", "step"),
        ("lda", "absx", "freqlo"), ("sta", "abs", 0xD400),
        ("lda", "absx", "freqhi"), ("sta", "abs", 0xD401),
        ("lda", "absx", "control"), ("sta", "abs", 0xD404),
        ("rts", ""),
        "step:", bytes([0]),
        "frame:", bytes([0]),
        "freqlo:", bytes(s[0] & 0xFF for s in steps),
        "freqhi:", bytes(s[0] >> 8 for s in steps),
        "control:", bytes(s[1] for s in steps),
        "frames:", bytes(s[2] for s in steps),
    ]
    return program


def clicker():
    """A burst every CLICK_PERIOD frames, the gate on for CLICK_FRAMES of them."""
    reg = register(CLICK_HZ)
    return [
        "init:",
        ("ldx", "imm", 0x18), ("lda", "imm", 0x00),
        "clear:",
        ("sta", "absx", 0xD400), ("dex", ""), ("bpl", "rel", "clear"),
        ("lda", "imm", 0x00), ("sta", "abs", 0xD405),
        ("lda", "imm", 0xF0), ("sta", "abs", 0xD406),
        ("lda", "imm", 0x0F), ("sta", "abs", 0xD418),
        ("lda", "imm", reg & 0xFF), ("sta", "abs", 0xD400),
        ("lda", "imm", reg >> 8), ("sta", "abs", 0xD401),
        ("lda", "imm", 0x10), ("sta", "abs", 0xD404),  # triangle, gate off
        ("lda", "imm", 0x00), ("sta", "abs", "frame"),
        ("rts", ""),
        "play:",
        ("inc", "abs", "frame"),
        ("lda", "abs", "frame"), ("cmp", "imm", CLICK_PERIOD), ("bne", "rel", "off"),
        ("lda", "imm", 0x00), ("sta", "abs", "frame"),
        # The test bit holds the oscillator at 0, so every burst starts at the same phase
        # of its wave; a free-running one would move the onset by up to half a period.
        ("lda", "imm", 0x18), ("sta", "abs", 0xD404),
        ("lda", "imm", 0x11), ("sta", "abs", 0xD404),  # gate on: the burst starts
        ("rts", ""),
        "off:",
        ("cmp", "imm", CLICK_FRAMES), ("bne", "rel", "done"),
        ("lda", "imm", 0x10), ("sta", "abs", 0xD404),  # gate off
        "done:",
        ("rts", ""),
        "frame:", bytes([0]),
    ]


def psid(code, labels, name, author):
    def text(value):
        data = value.encode("latin-1")[:32]
        return data + bytes(32 - len(data))

    flags = 0x0004 | 0x0010  # PAL, 6581
    header = b"PSID" + struct.pack(
        ">HHHHHHHI", 2, 0x7C, 0, labels["init"], labels["play"], 1, 1, 0)
    header += text(name) + text(author) + text("2026 flipSID test tune")
    header += struct.pack(">HBBBB", flags, 0, 0, 0, 0)
    assert len(header) == 0x7C
    return header + struct.pack("<H", LOAD) + code


def note_hz(semitone_from_a4):
    return 440.0 * 2.0 ** (semitone_from_a4 / 12.0)


def main():
    here = os.path.dirname(os.path.abspath(__file__))

    # The marker (half a second of A4, half a second of silence), then C0 (57 semitones
    # below A4) to A#7 (37 above).
    steps = [(register(440.0), 0x11, 25), (register(440.0), 0x10, 25)]
    for semitone in range(-57, 38):
        steps.append((register(note_hz(semitone)), 0x11, FRAMES_PER_NOTE))
    steps.append((register(440.0), 0x10, 1))  # the gate off after the last note
    code, labels = assemble(sequencer(steps), LOAD)
    with open(os.path.join(here, "pitch_scale.sid"), "wb") as f:
        f.write(psid(code, labels, "Pitch scale", "flipSID"))

    code, labels = assemble(clicker(), LOAD)
    with open(os.path.join(here, "timing_click.sid"), "wb") as f:
        f.write(psid(code, labels, "Timing click", "flipSID"))

    print(f"pitch_scale.sid: {len(steps)} steps, "
          f"{sum(s[2] for s in steps) / 50.125:.1f} s at PAL")
    print("timing_click.sid: a burst every", CLICK_PERIOD, "frames")


if __name__ == "__main__":
    main()
