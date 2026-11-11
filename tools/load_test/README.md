# load_test

Tools for playback tests under load (DESIGN §2.1, "Underruns under full CPU load", #425):
the HardSID and the emulated sound, recorded through an audio interface while busy
threads compete with flipSID's. A developer tool, built with the tests
(`FLIPSID_BUILD_TESTS`), never shipped.

```
load_spin THREADS [--seconds S] [--priority default|low|high|realtime]
tools/load_test/take.sh --out DIR --settings SETTINGS.json --device ID --channels N \
    --channel C [--output HardSID|emulation] [--seconds S] [--tune FILE] [-- LOAD...]
python tools/sid_analysis/sid_analysis.py gaps TAKE.wav --channel C [--tolerance-ms 5]
```

## load_spin

Busy threads at one priority. They start together, which matters: on macOS 32 threads
at our QoS, as they started, stalled the HardSID's tick for 170–270 ms, while a steady
load did little (#463).

| `--priority` | macOS | Linux | Windows |
|---|---|---|---|
| `low` | QoS utility | nice 10 | BELOW_NORMAL class |
| `high` | QoS user-interactive, as flipSID's threads had before #427 | nice -11 (needs `RLIMIT_NICE`) | HIGH class (base 13, above flipSID's HIGHEST) |
| `realtime` | time-constraint 10/5 ms, never blocking | SCHED_FIFO 10 (needs `RLIMIT_RTPRIO`) | REALTIME class (admin; else Windows gives HIGH) |

It prints what its threads got. Real-time loads on every core starve the kernel's own
threads, which no priority beats; half the cores is the useful test. On the Intel
MacBook Pro 12 or more real-time threads (of 16) starved the recording too: `sid_record`
said `FAILED` (frames lost, tens of thousands of ppm off), and only the log counted.

## take.sh (macOS, Linux)

One take: the capture (`sid_record`), flipSID's scripted run (`--play-seconds`), the
load started `--load-after` seconds (3) into it, then a report: the capture's line, the
bursts' gaps, the log's priority, stale-clock, trouble and underrun lines, and the worst
5 s line.

- **Build an optimised flipSID without `NDEBUG`**: the scripted run reads
  `FLIPSID_PREF_DIR` only then, and the debug build is too slow to judge (its emulation
  underran 244 times under a load the -O2 build played clean). take.sh looks in
  `build/perf`:

  ```
  cmake --preset release -B build/perf -DCMAKE_CXX_FLAGS_RELEASE=-O2 \
      -DCMAKE_C_FLAGS_RELEASE=-O2 -DFLIPSID_BUILD_TESTS=ON
  cmake --build build/perf --target flipsid sid_record load_spin
  ```
- **Settings**: a `settings.json` for the take, copied into a fresh folder each time. Keep
  the HVSC path out (`"paths": {"hvsc": null}`): with a fresh folder each take would build
  the index, a load of its own. For the HardSID, its `usbSid` entry and `"output":
  {"localOutput": false, "muted": true}`. For the emulated sound, no `usbSid` entries (or
  the unit pops at the start), the interface as `"device"` and a low `"volume"` (0.1 is
  plenty; the speakers are on the same outputs).
- **Python**: `sid_analysis` needs numpy and scipy (`PYTHON=…/venv/bin/python`).

### With a Scarlett 8i6 on macOS

Core Audio shows it as one 10-input device: record all 10 (`--channels 10`). The 4U on
inputs 3/4 is `--channel 3`. Inputs 9/10 are its loopback, what the Mac plays on it, so
the emulated sound needs no cable: `--channel 9`.

```
SC="coreaudio:AppleUSBAudioEngine:Focusrite:Scarlett 8i6 USB:<serial>:1,2"   # sid_record devices
tools/load_test/take.sh --out rec/hs-ui --settings hardsid.json --device "$SC" \
    --channels 10 --channel 3 -- build/perf/tools/load_test/load_spin 32 --priority high
tools/load_test/take.sh --out rec/emu-ui --settings emulation.json --device "$SC" \
    --channels 10 --channel 9 --output emulation -- build/perf/tools/load_test/load_spin 32 --priority high
```

On Linux with PipeWire switch the Scarlett to its Pro Audio profile first
(`tools/sid_record/README.md`).

## Reading a take

- `gaps` lists every burst spacing of `timing_click.sid` more than 5 ms off its period. A
  stall is one late gap (and the next early); a lost burst is a gap of 2 periods.
- **The first gap after the start is often 5–15 ms off**, the emulated sound's too, so it
  comes from the tune's start, not from playback (unverified why). A short last gap is the
  player's silence when it quits.
- The log says more than the recording: `stale clock` (the HardSID's clock went over
  50 ms old, so its queue was aborted), `since the last such line` (late writes,
  underruns), and the 5 s line's `worst wake N ms late, clock N ms old`. The HardSID
  holds about 100 ms. With music a stale clock is heard; `timing_click.sid` is silent
  between bursts, so its log is the better witness.
- To log display or USB plugs during a take (macOS):
  `ioreg -r -c IODisplayConnect | grep -c '+-o'` and `ioreg -p IOUSB -w0 | grep -c '+-o'`,
  polled a few times a second.
