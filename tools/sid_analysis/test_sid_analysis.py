#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
"""Tests of sid_analysis.py on made-up signals with known answers.

    python -m unittest discover tools/sid_analysis

The ones with flipsid-render's output of the test tunes run when a build is there
(build/*/tools/flipsid_render) and skip otherwise.
"""

import glob
import os
import subprocess
import tempfile
import unittest

import numpy as np

import sid_analysis as sa

RATE = 48000
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def triangle(freq, seconds, rate=RATE, amplitude=0.3):
    t = np.arange(int(seconds * rate)) / rate
    return amplitude * (2 * np.abs(2 * ((freq * t) % 1) - 1) - 1)


def scale_signal(clock_ratio=1.0, cents_off=0.0, lead=0.25):
    """The pitch scale as the tune plays it, by a player whose frames come clock_ratio
    times as long, with every pitch cents_off away."""
    frame = clock_ratio / sa.PAL_FRAME_HZ
    factor = 2 ** (cents_off / 1200.0)
    parts = [np.zeros(int(lead * RATE))]
    parts.append(triangle(sa.register_hz(440.0) * factor, sa.SCALE_MARKER_FRAMES[0] * frame))
    parts.append(np.zeros(int(sa.SCALE_MARKER_FRAMES[1] * frame * RATE)))
    for i in range(12):  # enough notes to check, not the whole scale
        semitone = sa.SCALE_FIRST_SEMITONE + i
        parts.append(triangle(sa.register_hz(440.0 * 2 ** (semitone / 12.0)) * factor,
                              sa.SCALE_NOTE_FRAMES * frame))
    return np.concatenate(parts)


def click_signal(seconds, ppm=0.0, lead=0.4):
    period = sa.CLICK_PERIOD_FRAMES / sa.PAL_FRAME_HZ * (1 + ppm * 1e-6)
    x = np.zeros(int(seconds * RATE))
    burst = triangle(2000.0, 0.02)
    t = lead
    while t + 0.03 < seconds:
        i = int(round(t * RATE))
        x[i:i + len(burst)] += burst
        t += period
    return x


def music_signal(seconds, seed=1):
    """Notes of random pitch and length, with an envelope: something to align."""
    rng = np.random.default_rng(seed)
    parts = []
    total = 0.0
    while total < seconds:
        length = rng.uniform(0.08, 0.4)
        note = triangle(rng.uniform(80, 1200), length)
        note *= np.exp(-np.arange(len(note)) / (RATE * length / 3))
        parts.append(note)
        total += length
    return np.concatenate(parts)[:int(seconds * RATE)]


def stretched(x, ppm, delay, gain_db=0.0):
    """x played with a clock ppm slow, starting delay seconds later."""
    n = len(x) + int(delay * RATE) + int(len(x) * ppm * 1e-6) + 10
    t = np.arange(n) / RATE
    source = (t - delay) / (1 + ppm * 1e-6)
    y = np.interp(source * RATE, np.arange(len(x)), x, left=0.0, right=0.0)
    return y * 10 ** (gain_db / 20.0)


class ScaleTest(unittest.TestCase):
    def test_exact_pitch_reads_zero(self):
        r = sa.analyse_scale(scale_signal(), RATE)
        self.assertAlmostEqual(r["markerCents"], 0.0, delta=0.01)
        self.assertLess(r["maxAbsCents"], 0.01)

    def test_a_pitch_offset_is_measured(self):
        r = sa.analyse_scale(scale_signal(cents_off=-5.0), RATE)
        self.assertAlmostEqual(r["meanCents"], -5.0, delta=0.02)

    def test_a_slow_clock_keeps_the_notes_found(self):
        # 0.2 % slow: the notes start later and later, but the windows stay inside them.
        r = sa.analyse_scale(scale_signal(clock_ratio=1.002), RATE)
        self.assertLess(r["maxAbsCents"], 0.01)


class ClickTest(unittest.TestCase):
    def test_the_clock_is_measured_in_ppm(self):
        for ppm in (0.0, 50.0, -46.0):
            r = sa.analyse_click(click_signal(60.0, ppm), RATE)
            self.assertAlmostEqual(r["ppm"], ppm, delta=1.0, msg=f"{ppm} ppm")
            self.assertEqual(r["missing"], 0)
            self.assertLess(r["maxJitterMs"], 0.05)

    def test_a_missing_burst_is_counted(self):
        x = click_signal(20.0)
        period = sa.CLICK_PERIOD_FRAMES / sa.PAL_FRAME_HZ
        i = int((0.4 + 5 * period) * RATE)
        x[i - 100:i + int(0.03 * RATE)] = 0.0
        self.assertEqual(sa.analyse_click(x, RATE)["missing"], 1)


class GapsTest(unittest.TestCase):
    def test_a_steady_take_has_no_irregular_gap(self):
        r = sa.analyse_gaps(click_signal(20.0), RATE)
        self.assertEqual(r["irregular"], [])
        self.assertLess(r["maxGapErrorMs"], 0.1)

    def test_a_stall_shows_as_one_late_gap(self):
        period = sa.CLICK_PERIOD_FRAMES / sa.PAL_FRAME_HZ
        x = click_signal(20.0)
        # Everything from the 6th burst on comes 40 ms late, as after a stall.
        i = int((0.4 + 5.5 * period) * RATE)
        shift = int(0.040 * RATE)
        x = np.concatenate([x[:i], np.zeros(shift), x[i:-shift]])
        r = sa.analyse_gaps(x, RATE)
        self.assertEqual(len(r["irregular"]), 1)
        self.assertAlmostEqual(r["irregular"][0]["errorMs"], 40.0, delta=0.5)

    def test_a_lost_burst_is_a_gap_of_two_periods(self):
        period = sa.CLICK_PERIOD_FRAMES / sa.PAL_FRAME_HZ
        x = click_signal(20.0)
        i = int((0.4 + 5 * period) * RATE)
        x[i - 100:i + int(0.03 * RATE)] = 0.0
        r = sa.analyse_gaps(x, RATE)
        self.assertEqual([g["periods"] for g in r["irregular"]], [2])


class PairTest(unittest.TestCase):
    def test_offset_drift_and_level(self):
        a = np.concatenate([np.zeros(RATE), music_signal(60.0)])
        b = stretched(a, ppm=80.0, delay=0.3125, gain_db=-1.5)
        r = sa.analyse_pair(a, b, RATE)
        self.assertAlmostEqual(r["offsetSeconds"], 0.3125 + 1.0 * 80e-6, delta=0.0002)
        self.assertAlmostEqual(r["driftPpm"], 80.0, delta=5.0)
        self.assertAlmostEqual(r["levelDifferenceDb"], -1.5, delta=0.05)
        # Gain removed, drift removed: the spectra agree.
        self.assertLess(r["spectrumMeanAbsDb"]["mid"], 1.0)

    def test_the_png_is_written(self):
        a = music_signal(25.0)
        b = stretched(a, 0.0, 0.05)
        with tempfile.TemporaryDirectory() as tmp:
            png = os.path.join(tmp, "d.png")
            sa.analyse_pair(a, b, RATE, png)
            with open(png, "rb") as f:
                self.assertEqual(f.read(8), b"\x89PNG\r\n\x1a\n")


class WavTest(unittest.TestCase):
    def test_24_bit_extensible(self):
        # As sid_record writes it: WAVE_FORMAT_EXTENSIBLE, PCM, 24 bits, 2 channels.
        import struct
        samples = np.array([[0, 1], [-8388608, 8388607]], dtype=np.int64)
        data = b"".join(int(v & 0xFFFFFF).to_bytes(3, "little") for v in samples.flatten())
        fmt = struct.pack("<HHIIHHHHI", 0xFFFE, 2, 48000, 48000 * 6, 6, 24, 22, 24, 3)
        fmt += struct.pack("<H", 1) + bytes([0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71])
        riff = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "t.wav")
            with open(path, "wb") as f:
                f.write(b"RIFF" + struct.pack("<I", len(riff)) + riff)
            rate, x = sa.read_wav(path)
        self.assertEqual(rate, 48000)
        self.assertEqual(x.shape, (2, 2))
        self.assertEqual(x[1, 0], -1.0)
        self.assertAlmostEqual(x[0, 1], 1 / 8388608.0)


def find_render():
    for exe in glob.glob(os.path.join(ROOT, "build", "*", "tools", "flipsid_render", "flipsid-render*")):
        if os.access(exe, os.X_OK) and not exe.endswith((".pdb", ".ilk")):
            return exe
    return None


@unittest.skipIf(find_render() is None, "no flipsid-render build")
class RenderedTuneTest(unittest.TestCase):
    """The test tunes through reSID, whose clock is exact: what a real C64 should give."""

    def render(self, tune, seconds, tmp):
        out = os.path.join(tmp, os.path.basename(tune) + ".wav")
        subprocess.run([find_render(), "--engine", "resid", "--seconds", str(seconds), "--float", "--quiet",
                        os.path.join(ROOT, "tools", "test_tunes", tune), out], check=True, capture_output=True)
        rate, x = sa.read_wav(out)
        return rate, x[:, 0]

    def test_pitch_scale(self):
        with tempfile.TemporaryDirectory() as tmp:
            rate, x = self.render("pitch_scale.sid", 200, tmp)
        r = sa.analyse_scale(x, rate)
        self.assertEqual(len(r["notes"]), sa.SCALE_NOTES)
        self.assertLess(r["maxAbsCents"], 0.05)

    def test_timing_click(self):
        with tempfile.TemporaryDirectory() as tmp:
            rate, x = self.render("timing_click.sid", 40, tmp)
        r = sa.analyse_click(x, rate)
        self.assertLess(abs(r["ppm"]), 3.0)
        self.assertEqual(r["missing"], 0)
        self.assertLess(r["maxJitterMs"], 0.01)


if __name__ == "__main__":
    unittest.main()
