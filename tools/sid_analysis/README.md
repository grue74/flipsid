# sid_analysis

Analyses `sid_record`'s recordings for the playback comparisons (#438, DESIGN §7.3).
Python 3 with numpy and scipy (`pip install numpy scipy`); a developer tool, never
shipped.

```
python tools/sid_analysis/sid_analysis.py session RECORDINGS_DIR [--reference c64]
python tools/sid_analysis/sid_analysis.py pair A.wav B.wav [--png diff.png]
python tools/sid_analysis/sid_analysis.py scale TAKE.wav
python tools/sid_analysis/sid_analysis.py click TAKE.wav
python tools/sid_analysis/sid_analysis.py gaps TAKE.wav [--tolerance-ms 5]
python -m unittest discover tools/sid_analysis
```

- **session** pairs every side with the reference side (same take number) and take 1
  with take 2 of each side (the noise between takes), and writes `report.md`,
  `report.json` and a difference image per pair into the session's folder.
- **pair**: B's start offset and drift against A (window by window cross-correlation of
  the envelopes, then the waveforms near the start), the levels, and the spectra once
  the offset, the drift and the level are taken out: the mean |dB| difference in the
  bass (20–250 Hz), mid (250 Hz–4 kHz) and high (4–16 kHz) bands. The image runs left to
  right in time, frequency up on a log scale; red where B is louder, blue where it's
  quieter, white where they agree (±12 dB full scale).
- **scale** (`tools/test_tunes/pitch_scale.sid`): each note against the frequency its
  register asks for at PAL, in cents, and the 440 Hz marker's.
- **click** (`tools/test_tunes/timing_click.sid`): the player's frame clock against the
  recording's, in ppm, from the bursts' onsets, with their jitter and any missing burst.
- **gaps** (the same tune, for takes under load, `tools/load_test`): every burst spacing
  more than the tolerance off its period. A stall is one late gap, which the clock fit of
  `click` would spread over the take.

How exact (2026-10-29, `flipsid-render`, 48 kHz): reSID and Lankila read +0.002 cents
and within 1 ppm of PAL, with 0.7 µs jitter between bursts; on synthetic signals, a
known 80 ppm drift reads 79–80 ppm and an offset to 0.1 ms. The same tools found that
reSIDfp plays 0.38 cents flat at 48 kHz (#440).

`tools/test_tunes/make_test_tunes.py` writes the two test tunes (#437).
