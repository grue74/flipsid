#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
"""Analyses sid_record's recordings for the playback comparisons (#438, DESIGN §7.3).

    python tools/sid_analysis/sid_analysis.py session RECORDINGS_DIR [--reference c64]
    python tools/sid_analysis/sid_analysis.py pair A.wav B.wav [--png diff.png]
    python tools/sid_analysis/sid_analysis.py scale TAKE.wav
    python tools/sid_analysis/sid_analysis.py click TAKE.wav

Needs numpy and scipy (pip install numpy scipy); a developer tool, never shipped.

- scale: the pitch test tune (tools/test_tunes/pitch_scale.sid): each note's pitch
  against the frequency its register asks for at PAL, in cents.
- click: the timing test tune: the bursts' onsets give the player's clock against the
  recording's in ppm, and how steady it is.
- pair: two takes of the same tune: the start offset and the drift between them, the
  level, and a spectrogram difference (an image with --png).
- session: every pair in a session's output folder, each side against the reference
  side and take 1 against take 2 of each side (the noise between takes); writes
  report.json and report.md there.
"""

import argparse
import json
import math
import os
import struct
import sys
import zlib

import numpy as np
from scipy import signal

PAL_CLOCK = 985248.0
PAL_FRAME_HZ = PAL_CLOCK / (63 * 312)  # 50.1245 Hz
# The test tunes, as tools/test_tunes/make_test_tunes.py writes them.
SCALE_MARKER_FRAMES = (25, 25)
SCALE_NOTE_FRAMES = 100
SCALE_FIRST_SEMITONE = -57  # C0, from A4
SCALE_NOTES = 95
CLICK_PERIOD_FRAMES = 50


# --- Reading -------------------------------------------------------------------------------

def read_wav(path):
    """(rate, samples as float64 [frames, channels]) for 16/24/32-bit PCM and 32-bit float,
    plain or WAVE_FORMAT_EXTENSIBLE, as sid_record writes them."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a WAV file")
    pos = 12
    fmt = None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, channels, rate = struct.unpack("<HHI", body[:8])
            bits = struct.unpack("<H", body[14:16])[0]
            if tag == 0xFFFE:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, channels, rate, bits)
        elif cid == b"data":
            if fmt is None:
                raise ValueError(f"{path}: data before fmt")
            tag, channels, rate, bits = fmt
            if tag == 3 and bits == 32:
                x = np.frombuffer(body, dtype="<f4").astype(np.float64)
            elif tag == 1 and bits == 16:
                x = np.frombuffer(body, dtype="<i2") / 32768.0
            elif tag == 1 and bits == 32:
                x = np.frombuffer(body, dtype="<i4") / 2147483648.0
            elif tag == 1 and bits == 24:
                raw = np.frombuffer(body[:len(body) // 3 * 3], dtype=np.uint8).reshape(-1, 3)
                v = raw[:, 0].astype(np.int32) | (raw[:, 1].astype(np.int32) << 8) | \
                    (raw[:, 2].astype(np.int32) << 16)
                v = np.where(v & 0x800000, v - 0x1000000, v)
                x = v / 8388608.0
            else:
                raise ValueError(f"{path}: unsupported format {tag}/{bits}")
            frames = len(x) // channels
            return rate, x[:frames * channels].reshape(frames, channels)
        pos += 8 + size + (size & 1)
    raise ValueError(f"{path}: no data")


def pick_channel(x, channel=None):
    """One channel: the one asked for (1-based), else the loudest."""
    if channel:
        return x[:, channel - 1]
    rms = np.sqrt(np.mean(x ** 2, axis=0))
    return x[:, int(np.argmax(rms))]


def dbfs(value):
    return 20.0 * math.log10(value) if value > 0 else -200.0


# --- Building blocks -----------------------------------------------------------------------

def envelope(x, rate, out_rate=1000):
    """The level at out_rate Hz: RMS over 1/out_rate windows."""
    step = max(1, int(round(rate / out_rate)))
    n = len(x) // step
    return np.sqrt(np.mean(x[:n * step].reshape(n, step) ** 2, axis=1)), rate / step


def onset(x, rate, threshold_db=-30.0):
    """The time (s) the sound starts: the envelope first within threshold_db of its peak."""
    env, env_rate = envelope(x, rate)
    peak = env.max() if len(env) else 0.0
    if peak <= 0:
        return None
    above = np.nonzero(env >= peak * 10 ** (threshold_db / 20.0))[0]
    if len(above) == 0:
        return None
    i = above[0]
    # Down to the sample, inside the 1 ms window.
    step = int(round(rate / env_rate))
    seg = np.abs(x[i * step:(i + 1) * step + step])
    level = peak * 10 ** (threshold_db / 20.0)
    hit = np.nonzero(seg >= level)[0]
    return (i * step + (hit[0] if len(hit) else 0)) / rate


def burst_onsets(x, rate, threshold_db=-20.0, min_gap=0.5):
    """The start of every burst (s), at the sample where |x| first crosses the threshold."""
    peak = np.max(np.abs(x)) if len(x) else 0.0
    if peak <= 0:
        return np.array([])
    level = peak * 10 ** (threshold_db / 20.0)
    above = np.abs(x) >= level
    idx = np.nonzero(above)[0]
    if len(idx) == 0:
        return np.array([])
    starts = [idx[0]]
    gap = int(min_gap * rate)
    for i in idx[1:]:
        if i - starts[-1] >= gap:
            starts.append(i)
    # Sub-sample: the crossing between the sample before and the first above.
    out = []
    for s in starts:
        if s == 0:
            out.append(0.0)
            continue
        a, b = abs(x[s - 1]), abs(x[s])
        frac = (level - a) / (b - a) if b != a else 0.0
        out.append((s - 1 + frac) / rate)
    return np.array(out)


def peak_frequency(x, rate, expected, search_cents=150.0):
    """The strongest frequency within search_cents of expected, by an FFT with a Hann window,
    zero-padded 8x, and a parabola through the peak's bins (log magnitude)."""
    n = len(x)
    window = np.hanning(n)
    nfft = 1 << int(math.ceil(math.log2(n * 8)))
    spectrum = np.abs(np.fft.rfft((x - np.mean(x)) * window, nfft))
    freqs = np.fft.rfftfreq(nfft, 1.0 / rate)
    lo = expected * 2 ** (-search_cents / 1200.0)
    hi = expected * 2 ** (search_cents / 1200.0)
    band = np.nonzero((freqs >= lo) & (freqs <= hi))[0]
    if len(band) < 3:
        return None, 0.0
    k = band[np.argmax(spectrum[band])]
    if k <= 0 or k >= len(spectrum) - 1:
        return freqs[k], spectrum[k]
    a, b, c = np.log(spectrum[k - 1:k + 2] + 1e-30)
    shift = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) != 0 else 0.0
    return (k + shift) * rate / nfft, spectrum[k]


def cents(measured, expected):
    return 1200.0 * math.log2(measured / expected)


def register_hz(hz, clock=PAL_CLOCK):
    """What the SID plays for the register the test tunes compute for hz."""
    reg = round(hz * 16777216.0 / clock)
    return reg * clock / 16777216.0


def cross_offset(a, b, rate, max_lag):
    """The lag (s) of b against a that lines them up best: b(t + lag) ~ a(t)."""
    n = 1 << int(math.ceil(math.log2(len(a) + len(b))))
    corr = np.fft.irfft(np.fft.rfft(b - b.mean(), n) * np.conj(np.fft.rfft(a - a.mean(), n)), n)
    lags = np.concatenate([np.arange(0, n // 2), np.arange(-n // 2, 0)])
    limit = int(max_lag * rate)
    ok = np.abs(lags) <= limit
    k = np.argmax(np.where(ok, corr, -np.inf))
    # A parabola through the peak.
    if 0 < k < n - 1:
        y0, y1, y2 = corr[k - 1], corr[k], corr[(k + 1) % n]
        d = y0 - 2 * y1 + y2
        shift = 0.5 * (y0 - y2) / d if d != 0 else 0.0
    else:
        shift = 0.0
    return (lags[k] + shift) / rate


# --- Analyses ------------------------------------------------------------------------------

def analyse_scale(x, rate):
    """Each note of the pitch scale: expected and measured Hz, and the error in cents."""
    start = onset(x, rate)
    if start is None:
        raise ValueError("no sound")
    frame = 1.0 / PAL_FRAME_HZ
    notes = []
    first = start + sum(SCALE_MARKER_FRAMES) * frame
    # The marker's own pitch, which tells the clock as a whole.
    marker = x[int((start + 0.1) * rate):int((start + SCALE_MARKER_FRAMES[0] * frame - 0.05) * rate)]
    marker_hz, _ = peak_frequency(marker, rate, register_hz(440.0))
    for i in range(SCALE_NOTES):
        semitone = SCALE_FIRST_SEMITONE + i
        expected = register_hz(440.0 * 2 ** (semitone / 12.0))
        t0 = first + i * SCALE_NOTE_FRAMES * frame
        # The middle of the note: clear of its edges even with a clock 0.2 % off.
        a = int((t0 + 0.35) * rate)
        b = int((t0 + SCALE_NOTE_FRAMES * frame - 0.35) * rate)
        if b > len(x):
            break
        hz, _ = peak_frequency(x[a:b], rate, expected)
        notes.append({
            "semitone": semitone,
            "name": note_name(semitone),
            "expectedHz": expected,
            "measuredHz": hz,
            "cents": cents(hz, expected) if hz else None,
        })
    valid = [n["cents"] for n in notes if n["cents"] is not None]
    return {
        "onset": start,
        "markerHz": marker_hz,
        "markerCents": cents(marker_hz, register_hz(440.0)) if marker_hz else None,
        "notes": notes,
        "meanCents": float(np.mean(valid)) if valid else None,
        "maxAbsCents": float(np.max(np.abs(valid))) if valid else None,
    }


def note_name(semitone_from_a4):
    names = ["A", "A#", "B", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#"]
    n = semitone_from_a4 + 9 + 48  # C0 = 0
    return names[(semitone_from_a4) % 12] + str(n // 12)


def analyse_click(x, rate):
    """The bursts' onsets against a steady PAL frame clock: the player's clock in ppm
    against the recording's, and the jitter of single bursts."""
    times = burst_onsets(x, rate)
    period = CLICK_PERIOD_FRAMES / PAL_FRAME_HZ
    # The init's volume write clicks too, under a period before the first burst: only
    # onsets a period (within 5 %) after another one count, and the one before the first.
    gaps = np.diff(times)
    regular = np.abs(gaps / period - np.round(gaps / period)) < 0.05
    first = int(np.argmax(regular)) if np.any(regular) else len(times)
    times = times[first:]
    if len(times) < 3:
        raise ValueError("fewer than 3 bursts")
    index = np.round((times - times[0]) / period)
    # A fit, then again without the onsets over 1 ms off it: the init's click is on the
    # grid of frames from the init, not on the play routine's.
    slope, intercept = np.polyfit(index, times, 1)
    keep = np.abs(times - (slope * index + intercept)) < 1e-3
    rejected = int(len(times) - np.count_nonzero(keep))
    if np.count_nonzero(keep) >= 3:
        times, index = times[keep], index[keep]
        slope, intercept = np.polyfit(index, times, 1)
    residual = times - (slope * index + intercept)
    return {
        "bursts": int(len(times)),
        "rejected": rejected,
        "firstOnset": float(times[0]),
        "periodSeconds": float(slope),
        # Above 0: the player's frames come slower than PAL's as the recording's clock
        # measures them.
        "ppm": float((slope / period - 1.0) * 1e6),
        "jitterMs": float(np.std(residual) * 1000.0),
        "maxJitterMs": float(np.max(np.abs(residual)) * 1000.0),
        "missing": int(index[-1] - index[0] + 1 - len(times)),
    }


def analyse_gaps(x, rate, tolerance_ms=5.0):
    """Each burst's spacing against the period (timing_click.sid), for takes under load: a
    stall shows as one gap off by its length, which the clock fit spreads out. The init's
    click before the first burst is left out, as in analyse_click; a click at the end (the
    player's silence when it quits) shows as a short last gap."""
    times = burst_onsets(x, rate)
    period = CLICK_PERIOD_FRAMES / PAL_FRAME_HZ
    gaps = np.diff(times)
    regular = np.abs(gaps / period - np.round(gaps / period)) < 0.05
    first = int(np.argmax(regular)) if np.any(regular) else len(times)
    times = times[first:]
    if len(times) < 2:
        raise ValueError("fewer than 2 bursts")
    gaps = np.diff(times)
    periods = np.maximum(1, np.round(gaps / period))
    errors = gaps - periods * period
    irregular = [
        {"at": float(times[i]), "gapSeconds": float(gaps[i]), "periods": int(periods[i]),
         "errorMs": float(errors[i] * 1000.0)}
        for i in range(len(gaps))
        if abs(errors[i]) * 1000.0 > tolerance_ms or periods[i] != 1
    ]
    return {
        "bursts": int(len(times)),
        "spanSeconds": float(times[-1] - times[0]),
        "maxGapErrorMs": float(np.max(np.abs(errors)) * 1000.0),
        "toleranceMs": tolerance_ms,
        "irregular": irregular,
    }


def level(x):
    return {"peakDbfs": dbfs(float(np.max(np.abs(x)))), "rmsDbfs": dbfs(float(np.sqrt(np.mean(x ** 2))))}


def analyse_pair(a, b, rate, png=None, label=""):
    """Two takes of a tune: b's offset and drift against a, the levels, the spectra."""
    env_a, env_rate = envelope(a, rate)
    env_b, _ = envelope(b, rate)
    oa, ob = onset(a, rate), onset(b, rate)
    if oa is None or ob is None:
        raise ValueError("a take is silent")
    coarse = ob - oa
    # Fine offset and drift: the envelopes' cross-correlation in windows along the take.
    window = 10.0
    points = []
    length = min(len(env_a) / env_rate - oa, len(env_b) / env_rate - ob)
    t = 0.0
    while t + window <= length:
        ia, ib = int((oa + t) * env_rate), int((ob + t) * env_rate)
        n = int(window * env_rate)
        seg_a, seg_b = env_a[ia:ia + n], env_b[ib:ib + n]
        if np.std(seg_a) > 1e-6 and np.std(seg_b) > 1e-6:
            lag = cross_offset(seg_a, seg_b, env_rate, 0.5)
            points.append((oa + t + window / 2, coarse + lag))
        t += window
    if len(points) >= 2:
        ts, offs = np.array(points).T
        slope, intercept = np.polyfit(ts, offs, 1)
        offset_at_start = float(slope * oa + intercept)
        drift_ppm = float(slope * 1e6)
        spread = float(np.std(offs - (slope * ts + intercept)) * 1000.0)
    else:
        offset_at_start = coarse
        drift_ppm = None
        spread = None

    # Sample-exact offset near the start, from the waveforms themselves.
    span = int(min(5.0, length) * rate)
    ia = int(oa * rate)
    ib = int((oa + offset_at_start) * rate)
    fine = None
    if span > rate // 10 and ib >= 0:
        lag = cross_offset(a[ia:ia + span], b[ib:ib + span], rate, 0.01)
        # The correlation finds the offset at the window's middle; the drift moves it there.
        fine = offset_at_start + lag - (drift_ppm or 0.0) * 1e-6 * span / rate / 2

    result = {
        "offsetSeconds": fine if fine is not None else offset_at_start,
        "driftPpm": drift_ppm,
        "alignmentSpreadMs": spread,
        "levelA": level(a), "levelB": level(b),
    }
    result["levelDifferenceDb"] = result["levelB"]["rmsDbfs"] - result["levelA"]["rmsDbfs"]
    result.update(spectral_difference(a, b, rate, result["offsetSeconds"], drift_ppm or 0.0, oa, png, label))
    return result


def stft_db(x, rate, nfft=4096, hop=2048):
    f, t, z = signal.stft(x, rate, nperseg=nfft, noverlap=nfft - hop, boundary=None, padded=False)
    return f, t, 20.0 * np.log10(np.abs(z) + 1e-9)


def spectral_difference(a, b, rate, offset, drift_ppm, start, png=None, label=""):
    """b resampled onto a's time (offset and drift removed), then the spectrograms in dB
    compared over the bins where either has sound."""
    # a's own samples, by index: times rounded to samples would now and then repeat one.
    first = int(round(start * rate))
    ia = np.arange(first, len(a))
    t = ia / rate
    tb = start + offset + (t - start) * (1.0 + drift_ppm * 1e-6)
    keep = (tb >= 0) & (tb < (len(b) - 1) / rate)
    ia, tb = ia[keep], tb[keep]
    a2 = a[ia]
    b2 = np.interp(tb * rate, np.arange(len(b)), b)
    # The same gain, so the level difference doesn't fill the picture.
    ra, rb = np.sqrt(np.mean(a2 ** 2)), np.sqrt(np.mean(b2 ** 2))
    if rb > 0:
        b2 = b2 * (ra / rb)
    f, _, sa = stft_db(a2, rate)
    _, _, sb = stft_db(b2, rate)
    floor = max(sa.max(), sb.max()) - 80.0
    active = (sa > floor) | (sb > floor)
    diff = np.where(active, sb - sa, 0.0)
    bands = {}
    for name, lo, hi in (("bass", 20, 250), ("mid", 250, 4000), ("high", 4000, 16000)):
        sel = (f >= lo) & (f < hi)
        vals = np.abs(diff[sel])[active[sel]]
        bands[name] = float(np.mean(vals)) if vals.size else None
    out = {"spectrumMeanAbsDb": bands}
    if png:
        write_diff_png(png, diff, f, rate)
        out["png"] = png
    return out


def write_diff_png(path, diff, freqs, rate, limit_db=12.0):
    """The difference (b - a) as an image: time to the right, frequency up on a log scale,
    red where b is louder, blue where it's quieter, white where they agree."""
    rows = 256
    fmin, fmax = 20.0, min(20000.0, rate / 2)
    edges = np.geomspace(fmin, fmax, rows + 1)
    img = np.zeros((rows, diff.shape[1]))
    for r in range(rows):
        sel = (freqs >= edges[r]) & (freqs < edges[r + 1])
        if np.any(sel):
            img[rows - 1 - r] = diff[sel].mean(axis=0)
        elif r > 0:
            img[rows - 1 - r] = img[rows - r]
    v = np.clip(img / limit_db, -1.0, 1.0)
    red = np.where(v > 0, 255, 255 * (1 + v))
    blue = np.where(v < 0, 255, 255 * (1 - v))
    green = 255 * (1 - np.abs(v))
    pixels = np.stack([red, green, blue], axis=-1).astype(np.uint8)
    height, width = pixels.shape[:2]
    raw = b"".join(b"\x00" + pixels[y].tobytes() for y in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


# --- Sessions ------------------------------------------------------------------------------

def kind_of(tune_path):
    name = os.path.basename(tune_path.replace("\\", "/"))
    if name == "pitch_scale.sid":
        return "scale"
    if name == "timing_click.sid":
        return "click"
    return "music"


def analyse_take(path, kind, channel=None):
    rate, x = read_wav(path)
    if x.size == 0:
        raise ValueError("an empty recording")
    mono = pick_channel(x, channel)
    out = {"file": path, "rate": rate, "level": level(mono)}
    if kind == "scale":
        out["scale"] = analyse_scale(mono, rate)
    elif kind == "click":
        out["click"] = analyse_click(mono, rate)
    return out, rate, mono


def analyse_session(folder, reference, channel=None, pngs=True):
    takes = {}
    for root, _, files in os.walk(folder):
        for name in sorted(files):
            if not name.endswith(".json") or name == "session.json" or name.startswith("report"):
                continue
            with open(os.path.join(root, name), encoding="utf-8") as f:
                manifest = json.load(f)
            if not manifest.get("complete"):
                continue
            wav = os.path.join(root, name[:-5] + ".wav")
            key = os.path.relpath(root, folder)
            takes.setdefault(key, []).append((manifest, wav))
    report = {"folder": folder, "reference": reference, "tunes": []}
    for key in sorted(takes):
        entries = takes[key]
        kind = kind_of(entries[0][0]["tune"]["path"])
        tune = {"folder": key, "path": entries[0][0]["tune"]["path"],
                "purpose": entries[0][0]["tune"].get("purpose", ""), "kind": kind,
                "takes": [], "pairs": []}
        loaded = {}
        for manifest, wav in entries:
            try:
                info, rate, mono = analyse_take(wav, kind, channel)
            except ValueError as e:
                tune["takes"].append({"side": manifest["side"], "take": manifest["take"], "error": str(e)})
                continue
            info.update({"side": manifest["side"], "take": manifest["take"]})
            tune["takes"].append(info)
            loaded[(manifest["side"], manifest["take"])] = (rate, mono)
        pairs = []
        sides = sorted({s for s, _ in loaded})
        for (side, take) in sorted(loaded):
            if side != reference and (reference, take) in loaded:
                pairs.append(((reference, take), (side, take)))
        for side in sides:
            if (side, 1) in loaded and (side, 2) in loaded:
                pairs.append(((side, 1), (side, 2)))
        for ka, kb in pairs:
            (rate, a), (rate_b, b) = loaded[ka], loaded[kb]
            if rate != rate_b:
                continue
            png = os.path.join(folder, key, f"diff-{ka[0]}{ka[1]}-{kb[0]}{kb[1]}.png") if pngs else None
            try:
                result = analyse_pair(a, b, rate, png)
            except ValueError as e:
                result = {"error": str(e)}
            result.update({"a": f"{ka[0]}-{ka[1]}", "b": f"{kb[0]}-{kb[1]}"})
            tune["pairs"].append(result)
        report["tunes"].append(tune)
    return report


def fmt(value, spec, none="-"):
    return none if value is None else format(value, spec)


def report_markdown(report):
    lines = [f"# Playback comparison: {report['folder']}", "",
             f"Reference side: **{report['reference']}**. Offsets and drift are the second take's "
             "against the first; level differences are RMS, dB.", ""]
    for tune in report["tunes"]:
        lines += [f"## {tune['folder']}", "", f"`{tune['path']}` {tune['purpose']}", ""]
        for take in tune["takes"]:
            label = f"{take['side']}-{take['take']}"
            if "error" in take:
                lines.append(f"- {label}: {take['error']}")
                continue
            extra = ""
            if "scale" in take:
                s = take["scale"]
                extra = (f", marker {fmt(s['markerCents'], '+.2f')} cents, notes mean "
                         f"{fmt(s['meanCents'], '+.2f')} cents, worst {fmt(s['maxAbsCents'], '.2f')}")
            if "click" in take:
                c = take["click"]
                extra = (f", {c['bursts']} bursts, clock {c['ppm']:+.1f} ppm, jitter "
                         f"{c['jitterMs']:.3f} ms (max {c['maxJitterMs']:.3f}), missing {c['missing']}")
            lines.append(f"- {label}: RMS {take['level']['rmsDbfs']:.2f} dBFS, peak "
                         f"{take['level']['peakDbfs']:.2f} dBFS{extra}")
        if tune["pairs"]:
            lines += ["", "| A | B | offset s | drift ppm | level dB | bass dB | mid dB | high dB |",
                      "|---|---|---|---|---|---|---|---|"]
            for p in tune["pairs"]:
                if "error" in p:
                    lines.append(f"| {p['a']} | {p['b']} | {p['error']} | | | | | |")
                    continue
                bands = p["spectrumMeanAbsDb"]
                lines.append(f"| {p['a']} | {p['b']} | {p['offsetSeconds']:.4f} | {fmt(p['driftPpm'], '+.1f')} | "
                             f"{p['levelDifferenceDb']:+.2f} | {fmt(bands['bass'], '.2f')} | "
                             f"{fmt(bands['mid'], '.2f')} | {fmt(bands['high'], '.2f')} |")
        if any("scale" in t for t in tune["takes"]):
            lines += ["", "Cents per note (measured against the register's frequency):", "",
                      "| note | Hz | " + " | ".join(f"{t['side']}-{t['take']}" for t in tune["takes"] if "scale" in t) + " |",
                      "|---|---|" + "---|" * sum(1 for t in tune["takes"] if "scale" in t)]
            scales = [t["scale"]["notes"] for t in tune["takes"] if "scale" in t]
            for i, note in enumerate(scales[0]):
                cells = [fmt(s[i]["cents"] if i < len(s) else None, "+.2f") for s in scales]
                lines.append(f"| {note['name']} | {note['expectedHz']:.2f} | " + " | ".join(cells) + " |")
        lines.append("")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("session")
    p.add_argument("folder")
    p.add_argument("--reference", default="c64")
    p.add_argument("--channel", type=int)
    p.add_argument("--no-png", action="store_true")
    p = sub.add_parser("pair")
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--channel", type=int)
    p.add_argument("--png")
    for name in ("scale", "click", "gaps"):
        p = sub.add_parser(name)
        p.add_argument("file")
        p.add_argument("--channel", type=int)
        if name == "gaps":
            p.add_argument("--tolerance-ms", type=float, default=5.0)
    args = parser.parse_args(argv)

    if args.command == "session":
        report = analyse_session(args.folder, args.reference, args.channel, not args.no_png)
        with open(os.path.join(args.folder, "report.json"), "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2)
        text = report_markdown(report)
        with open(os.path.join(args.folder, "report.md"), "w", encoding="utf-8") as f:
            f.write(text)
        print(text)
        return 0
    if args.command == "pair":
        ra, a = read_wav(args.a)
        rb, b = read_wav(args.b)
        if ra != rb:
            print("the takes have different rates", file=sys.stderr)
            return 1
        result = analyse_pair(pick_channel(a, args.channel), pick_channel(b, args.channel), ra, args.png)
        print(json.dumps(result, indent=2))
        return 0
    rate, x = read_wav(args.file)
    mono = pick_channel(x, args.channel)
    if args.command == "gaps":
        result = analyse_gaps(mono, rate, args.tolerance_ms)
    else:
        result = analyse_scale(mono, rate) if args.command == "scale" else analyse_click(mono, rate)
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
