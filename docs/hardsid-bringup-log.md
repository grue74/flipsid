# HardSID 4U bring-up log (macOS)

A run-by-run record of what was tried on the real unit, written so that a kernel panic
leaves a trail: **each run's plan is written and synced here before the run**, and the
tool journals every call to `build/hardsid-bringup/logs/` with `F_FULLFSYNC` before
making it. After a panic, the last `BEGIN` line without an `END` names the call.

- Unit: HardSID 4U (on loan), 6581 in sockets 1–3, 8580 in socket 4, on a USB-C hub.
  The speaker is on the dry jack of sockets 1 and 2 (found in run 11).
- Host: Mac mini (Mac14,3), macOS 26.6.2 (25G83), arm64.
- Tool: `tools/hardsid_probe/iokit_stage.c` (IOKit directly, one call per step; it never
  writes to the unit). Build line in its header.
- Background: `docs/hardsid-usb.md`, "The claim panics macOS".

## Run 0 — 2026-10-10 17:11 — `hardsid_probe open` (libusb 1.0.30)

- **Result: kernel panic** (data abort in IOUSBHostFamily, far 0x3).
- Last user-space call: `GetEndpointPropertiesV3`, after `GetPipePropertiesV3` returned,
  inside `libusb_claim_interface` (`darwin_usb.c:274`). Which pipe isn't known.
- So with libusb these had already worked: open, set configuration, interface open,
  `GetNumEndpoints`, and at least one `GetPipePropertiesV3`.

## Run 1 — 2026-10-10 — `iokit_stage --upto 3`

- **Plan**: find the unit, create the device plug-in, read the cached descriptors
  (ids and the configuration descriptor through `GetConfigurationDescriptorPtr`). No
  open, no device request, nothing sent.
- **Why**: get the real endpoint descriptors (are the isochronous ones odd?).
- **Risk**: low; libusb did the same at start-up in run 0 before the claim.
- **Journal**: `build/hardsid-bringup/logs/run1.log`
- **Result: PASS**, no panic. The configuration descriptor (46 bytes):
  `09 02 2e 00 01 01 00 c0 69 | 09 04 00 00 04 ff 00 ff 00 | 07 05 81 02 40 00 00 |
  07 05 02 02 40 00 00 | 07 05 83 01 40 00 01 | 07 05 04 01 00 02 01`
  - One interface, alternate 0 only, class FF/00/FF, self-powered, 210 mA.
  - Endpoints in order (so pipes 1–4): 0x81 bulk IN 64; 0x02 bulk OUT 64; 0x83
    isochronous IN 64, interval 1; 0x04 isochronous OUT **512**, interval 1.
  - Nothing malformed at first sight; the 512-byte isochronous OUT is the odd one.

## Run 2 — 2026-10-10 — `iokit_stage --upto 8`

- **Plan**: steps 4–8: `USBDeviceOpen`, `GetConfiguration` and `SetConfiguration(1)` if
  needed, interface plug-in, `USBInterfaceOpen`, `GetNumEndpoints`; then close both.
  No pipe query, no transfer.
- **Why**: confirm our own open path up to the point where libusb panicked.
- **Risk**: medium-low; libusb got through the same calls in run 0, though through the
  newer interface versions.
- **Journal**: `build/hardsid-bringup/logs/run2.log`
- **Result: PASS**, no panic. `GetConfiguration` read 0 (unconfigured), so
  `SetConfiguration(1)` was sent and returned success; the interface appeared at once;
  `USBInterfaceOpen` succeeded although Brave and Spotify hold device user clients;
  `GetNumEndpoints` = 4; both closes returned success.

## Run 3 — 2026-10-10 — `iokit_stage --upto 10 --skip-pipe-props --read-status`

- **Plan**: as run 2, then one `ReadPipeTO` of 64 bytes from pipe 1 (bulk IN 0x81, from
  the descriptor order), 250 ms timeouts: the unit's status. **No pipe property query
  at all.** Nothing is sent to the unit.
- **Why**: the first real transfer, by a path that never makes the call that panicked.
- **Risk**: medium; a transfer on this pipe is new ground on this macOS.
- **Expect**: 64 bytes; `sysMode` 0x0000 (cold) or 0x0081; `pkgCount` 0.
- **Journal**: `build/hardsid-bringup/logs/run3.log`
- **Result: PASS**, no panic: the first data from the unit. 64 bytes in about 1 ms:
  ```
  0000: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
  0010: 00 00 00 20 00 00 d0 07 00 00 00 20 00 20 00 00
  0020: ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff
  0030: ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff
  ```
  `pkgCount` 0x0000, `playCursor` 0x2000, `circBuffCursor` 0x2000, `sysMode` 0x0000
  (cold); word 0x12 = 0x2000 and word 0x16 = 0x07D0, as in the capture the protocol
  table rests on. Bytes 0x20–0x3F are 0xFF, not an echo. The configuration read 1 this
  time: run 2's `SetConfiguration` stayed in force after its close.
- **So**: a claim and a bulk transfer work on this macOS when no pipe property query is
  made. Pipe numbers follow the descriptor order (pipe 1 = 0x81).

## Decision after run 3 — macOS uses IOKit directly

`src/hardsid/transport_iokit.cpp` replaces libusb on macOS: same seam (`UsbTransport`,
`UsbHost`), no pipe property query of any kind, pipes from the descriptor order,
asynchronous transfers with kernel timeouts (so a timed-out send still reports its byte
count). With `FLIPSID_USB_JOURNAL=<file>` it journals every IOKit call like the stage
tool. libusb stays for Linux and Windows.

## Run 4 — 2026-10-10 — `hardsid_probe list`, `open`, `status` (IOKit transport)

- **Plan**, one command at a time, each with `FLIPSID_USB_JOURNAL`:
  1. `list`: descriptors from IOKit's cache; opens nothing.
  2. `open`: `USBDeviceOpen`, `GetConfiguration`, claim (interface open + the async
     event source), close.
  3. `status`: the same, then two 64-byte reads from 0x81 (`ReadPipeAsyncTO`).
- **New compared with run 3**: `GetInterfaceNumber`, `CreateInterfaceAsyncEventSource`,
  and the asynchronous read. Nothing is sent to the unit.
- **Risk**: medium-low.
- **Journal**: `build/hardsid-bringup/logs/run4.log`; output in `run4.out`.
- **Result: PASS** for all three, no panic (after one fix: an IOKit matching dictionary
  with `idVendor` alone finds nothing, so the transport now matches every USB device
  and checks the vendor itself).
  - `list`: 6581:8580 at port `0-1.2`, full speed, bcdUSB 2.00, the four endpoints.
  - `open`: open, configuration 1 (nothing set), claim in 12 ms, close.
  - `status`: two identical reads through the asynchronous path, the same 64 bytes as
    run 3; `sysMode` 0x0000, `pkgCount` 0.
- Checklist steps 2, 3 (first half) and 4 are passed.

## Run 5 — 2026-10-10 — `hardsid_probe mode`

- **Plan**: checklist step 5. The first bytes ever sent to the unit by us: one 512-byte
  bulk OUT on 0x02, the vendor's mode block `FF FF 01 00` + 508 zeros, then status
  polls until `sysMode` reads 0x0081 (500 ms limit). No SID write, no sound expected.
- **New**: `WritePipeAsyncTO`; the unit's firmware reacting to a command.
- **Risk**: medium: a new kernel path (bulk OUT), and the firmware could wedge (then
  only its power switch recovers it).
- **Journal**: `build/hardsid-bringup/logs/run5.log`; output in `run5.out`.
- **Result: PASS**, no panic, no wedge. The 512-byte OUT was taken whole in 3.8 ms;
  `sysMode` read 0x0081 3.2 ms later. After the block `playCursor` read 0x3E00
  (`circBuffCursor` still 0x2000) and status bytes 0x20–0x3F echoed the head of the
  block (`FF FF 01 00`, then zeros): the "echo" of the capture is the last package's
  first bytes. Checklist step 5 passed.
  (Later reading of all the dumps: bytes 0x20–0x3F fit the first 32 bytes of ring slot
  0x2000, i.e. whatever landed there last, and 0xFF when cold or after an abort.
  Inferred, not tested.)

## Run 6 — 2026-10-10 — `hardsid_probe tail --seconds 5`

- **Plan**: checklist step 6, shortened from 60 s to 5 s for the first try: silent
  packages in shape A (one 5,000-cycle delay, `FF FF`, zeros), about 200 a second, sent
  under the fill rule; the tool compares the device's consumed cycles with host time.
  No SID write, no sound.
- **Why**: shape A (short packages with an `FF FF` tail) is what our pacing is built on
  and no known player sends it this way; a third-party note says the firmware can wedge.
- **Risk**: medium: the firmware may wedge (power switch recovers it).
- **Journal**: `build/hardsid-bringup/logs/run6.log`; output in `run6.out`.
- **Result: FAIL, but no wedge and no panic.** Eight packages were taken (3–4 ms each),
  then the fill rule stopped everything: `pkgCount` went 1, 2, … 8 as packages were
  sent and **stayed at 8**, also seconds later, while the cursors showed the packages
  done (`play` always one slot behind `circ`: 0x2E00 / 0x3000 at the end).
- **So `pkgCount` isn't "packages pending"**: it looks like a count of packages received
  (since the last abort or mode block?). The fill rule built on it is wrong; the vendor
  code goes by the two cursors. Shape A itself was accepted.

## Run 7 — 2026-10-10 — `iokit_queue --packages 4 --ms 250`

- **Plan**: a new experiment tool (`tools/hardsid_probe/iokit_queue.c`): claim, status,
  then 4 silent packages of 250 ms of delay each (delay words, `FF FF`, zeros), a status
  read after each send, then a status read every 50 ms for 2 s. No SID write, no sound.
- **Why**: see what `pkgCount`, `playCursor` and `circBuffCursor` do while packages
  really wait in the unit: does `play` trail `circ` by the number queued, and does
  `pkgCount` ever go down?
- **Risk**: low; the same calls as runs 5 and 6, at most 4 packages in a ring of 16.
- **Journal**: `build/hardsid-bringup/logs/run7.log`
- **Result: PASS**, and the status is understood now:
  - Each 512-byte OUT took 3–4 ms. `circBuffCursor` moved 0x200 per package at once
    (0x3000 → 0x3800 for four).
  - `playCursor` is **the slot of the package that is executing (or was executed
    last)**: 0x3000 right after the first send, then 0x3200, 0x3400, 0x3600 at about
    270, 540 and 810 ms, i.e. one step per 250 ms package, and it then stays on the last
    slot (0x3600 with `circ` 0x3800) for good. So an idle unit reads "one slot apart",
    and a cold one reads both at 0x2000.
  - Packages in the unit, the executing one included = (`circ` − `play`) / 0x200.
  - `pkgCount` is a **running count of packages received** (8 → 12), never going down.
  - The unit executes delays in real time; the echo at 0x20 still showed run 6's last
    package head, so it isn't simply "the last package".

## Run 8 — 2026-10-10 — `iokit_queue --abort-first --packages 0`

- **Plan**: on the idle unit (`pkgCount` 12), send the vendor's abort block
  (`FF FF FF FF` + 508 zeros) and read the status every 10 ms for 200 ms. No packages
  after it, no SID write.
- **Why**: what does an abort do to `pkgCount` and the cursors? The driver's abort and
  open sequence poll `pkgCount` back to 0.
- **Risk**: medium: the abort block is known from one source lineage only, and was
  never sent to an idle unit by the vendor code when `pkgCount` was 0 (here it is 12).
- **Journal**: `build/hardsid-bringup/logs/run8.log`
- **Result: PASS.** The 512-byte OUT took 4 ms. 1.5 ms later `pkgCount` read 0xFFFF,
  and 12 ms after that 0x0000, where it stayed. The abort block took a slot itself
  (`play` 0x3800, `circ` 0x3A00: idle, one apart), and the echo at 0x20 became
  `FF FF FF FF`. No wedge on an idle unit.
- **Driver change after runs 6–8**: the fill rule, the position and "queue empty" go by
  the cursors (packages in the unit = (`circ` − `play`) / 0x200; send only while that
  plus what is sent stays ≤ 8); `pkgCount` is only "something was sent since the last
  abort" and the abort's own acknowledgement.

## Run 9 — 2026-10-10 — `hardsid_probe tail --seconds 5` again

- **Plan**: run 6 again with the cursor-based fill rule: 1,000 silent 5,000-cycle
  packages in shape A. No SID write, no sound.
- **Expect**: all sent in about 5 s; the unit's rate near 1,000,000 cycles a second. The
  command's own PASS/FAIL texts still assume the old `pkgCount` meaning in places.
- **Risk**: medium-low (200 packages a second is new).
- **Journal**: none per call (the journal's sync would spoil the timing); output in
  `build/hardsid-bringup/logs/run9.out`.
- **Result: PASS.** 1,000 packages (5,000,000 device cycles) in 5.002 s; 0 timeouts,
  0 partial sends; `sysMode` stayed 0x0081; the play cursor moved 1,000 times by 0x200.
  Rate: 999,284 device cycles per host second (−716 ppm, good to about ±1,700 ppm
  only, from 5 s). Shape A (short packages, `FF FF`, zeros) at 200 packages a second
  works. Checklist step 6 passed in its short form.
- **Correction (later the same day)**: that rate isn't a measurement of the unit. The
  interval the probe timed ended at the host's own reckoned end of the last package,
  so the −716 ppm is the 1.4 ms start offset over 5 s. The run only shows the unit isn't
  much more than 1,800 ppm slow. The fixed probe times moves of the play cursor only;
  `drift` (step 12) is the measurement.
- Also seen in this run's output: the play cursor left the first 5,000-cycle package
  within 1.2 ms of its arrival, while the second took its 5 ms. So the first delay
  after an abort may not count (one observation).

## Run 10 — 2026-10-10 — `hardsid_probe note --socket 3`

- **Plan**: checklist step 8, **the first sound**: the open sequence with our reset of
  socket 3 (the 6581 on the cabled jack), a 1 s sawtooth A4 (Fn 7382), then our silence
  sequence. Registers `$00`–`$18` of one socket only.
- **Listen for**: one clean 1 s note, then silence (no drone, no thump).
- **Risk**: medium: the first SID writes; our own reset and silence sequences have
  never been heard. `hardsid_probe silence` is the emergency command.
- **Journal**: `build/hardsid-bringup/logs/run10.log`; output in `run10.out`.
- **Result (tool side): ran to its end**, exit 0, no panic: abort block, reset of
  socket 3, note on, 1 s, silence sequence, queue empty; every OUT taken whole.
  **Heard: nothing from socket 3, because the speaker turned out to be on the jack of
  sockets 1 and 2.**

## Run 11 — 2026-10-10 — the user's own `note --socket 1` and `--socket 2`

- Run by the user in a terminal. **Result: PASS, the first sound: "they make a beep".**
  Both are 6581s. So the open sequence, our reset and silence sequences, the write
  encoding and the socket bits (wire index = socket − 1) work on the unit.
- Correction to the cabling: the speaker is on the dry jack of SIDs 1 and 2. Sockets 3
  and 4 (the 8580) need the plug moved.

## Research on the panic (2026-10-10, from the web and this Mac's kernelcache)

Read by a research agent; nothing here was tested beyond what the runs above did.

- **It is a known macOS regression**: libusb issue #1762, "Kernel Panic in
  libusb_claim_interface on macOS Tahoe 26.3.1" (closed as not a libusb bug), same
  signature (`far 0x3`, IOUSBHostFamily). Reported fine on 26.3.0, so it arrived with
  26.3.1, and it is still in 26.6.2. Also EspoTek Labrador #427 / PR #445.
- **Trigger**: a low- or full-speed device with an **isochronous endpoint** in the
  queried alternate setting, and a call to `GetEndpointPropertiesV3` for it. The kernel's
  "mult" helper reads a SuperSpeed companion descriptor that isn't there (NULL + 3). Not
  the hub, not the packet sizes. libusb makes that call since 1.0.28; on the 4U it
  would have been pipe 3 (0x83).
- From the disassembly: bulk pipes never reach that helper, nor do pipe creation and the
  transfer paths. So the unit is safe to use as long as nothing asks for the properties
  of its two isochronous endpoints: what `transport_iokit.cpp` does.
- **Pipe order = descriptor order** isn't documented by Apple, but the open-source
  IOUSBFamily fills its pipe list that way, and Chrome's former IOKit backend and
  libusb's own fallback rely on it. Runs 3–10 agree. A wrong guess would give an I/O
  error, not a panic.
- **Other macOS code for the 4U**: `github.com/pjthulin/hardsid4u` (Python, MIT, libusb
  through Homebrew; claims to work on macOS, version not stated; has USB captures whose
  descriptors match ours byte for byte). JSIDPlay2's desktop build says macOS is
  untested. ACID64's library is a Windows DLL. No vendor macOS driver since 2009.
- **If libusb is ever wanted on macOS again**: a force-included header that hides the
  newer `kIOUSBInterfaceInterfaceID550…800` macros makes libusb 1.0.30 use the old
  `GetPipeProperties` calls, which never reach the helper (checked by compiling only,
  not run). Not needed now.
- Worth sending to Apple (Feedback Assistant), citing libusb #1762.

## Run 12 — 2026-10-10 — the user's own waveform, `abort`, `underrun` and `digi` runs

Run by the user in a terminal on socket 1 (6581), judged by ear:

- `note --wave tri|saw|pulse|noise`: the waveforms sound different from each other;
  whether each is right wasn't judged.
- `abort`: "seems to be okay" (a 5 s note cut short by the abort block with packages
  queued: the first abort of a playing queue).
- `underrun`: okay (a held note, then silence; the unit took packages again after
  running empty).
- `digi`: okay (8,000 `$18` writes a second).
- No wedge, no panic. The commands' own PASS/FAIL lines still assumed the old
  `pkgCount` meaning and aren't recorded.

## Test tunes for the first music (user's choice, 2026-10-10)

Paths under the local `C64Music/` (never copied into the repo). All are known well by
the user on a 6581.

| Tune | For | Header |
|---|---|---|
| `/MUSICIANS/F/Follin_Tim/Bionic_Commando.sid`, subtune 6 | 6581 filter | PSID, PAL, 6581, 10 subtunes |
| `/MUSICIANS/A/Agemixer/Robocop_3_remake.sid` | A good all-round song | PSID, PAL, 6581 or 8580 |
| `/MUSICIANS/H/Hubbard_Rob/Skate_or_Die_intro.sid` | 6581 digi | RSID, PAL or NTSC, 6581 |
| `/MUSICIANS/M/Mahoney/Kapla_Caves.sid` | 6581 digi | RSID, PAL, 6581 |

## Run 13 — 2026-10-10 — `hardsid_play`, the first music

- **Plan**: `hardsid_play --socket 1 --subtune 6 --seconds 20
  C64Music/MUSICIANS/F/Follin_Tim/Bionic_Commando.sid` (Release build): the emulated
  C64 through the write tee, tempo and pitch corrected for 1 MHz, shape A packages of
  15 ms, the emulation kept 100 ms ahead. Then silence.
- **New on the unit**: real-time pacing by the unit's queue with music (about 67
  packages and 520 writes a second in the dry run), pitch-corrected frequency writes.
- **Listen for**: the tune at the right speed and pitch, no stutter; silence at the end.
- **Risk**: low-medium; the same packages and calls as runs 9–12.
- **Output**: `build/hardsid-bringup/logs/run13.out`
- **Result (tool side): PASS.** 20.1 s of the tune went to the real unit: 1,340
  packages (66.7 a second), 10,466 writes (521 a second, 656 in the busiest second), 5–6
  packages in the unit, lead 92–106 ms. Busy 0, late writes 0, underruns 0, overflows 0,
  timeouts 0. Each OUT took about 1.3 ms on the hub. Silence at the end executed.
  Unit clock over 20 s: 999,474 cycles a second (−526 ppm, good to about ±1,260 ppm
  only).
- **How it sounded (user, small speaker)**: promising. Robocop 3 remake, played by the
  user afterwards, "might have had some timing/filter issues", or it was the speaker.

## Run 14 — 2026-10-10 — `hardsid_probe drift`, a then b (does a write cost time?)

- **Why**: run 13 read the unit 526 ppm slow while sending 521 writes a second. If a
  write costs the unit one cycle beyond its delay word, that is the same number. The
  reading was only good to ±1,260 ppm, so this run measures it.
- **Plan**: `drift --variant a --packages 2000` (30 s, delays only), then
  `drift --variant b --socket 1 --packages 2000` (30 s, 126 writes of 0 to $02 a
  package, each after a 4-cycle delay: 8,400 writes a second). Both silent.
- **Expect**: a gives the unit's clock. If a write is free, b reads the same; one cycle
  a write would make b 8,400 ppm slower.
- **Risk**: low; the same packages and calls as runs 9–13.
- **Output**: `build/hardsid-bringup/logs/run14a.out`, `run14b.out`

- **Result: a write costs the unit time that we don't count.**

  | Variant | Host time per 15,000-cycle package | Unit clock as read |
  |---|---|---|
  | a, delays only | 14,991.5 µs | 1,000,568 /s (+568 ppm, good to ±2,071) |
  | b, 126 writes a package | 15,235.8 µs | 984,523 /s (−15,477 ppm, good to ±1,444) |

  (b − a) / 126 = **1.94 µs a write**, good to about ±0.2: two cycles. Run 13 agrees:
  521 writes a second × 2 = 1,042 ppm, and it read 1,093 ppm slower than variant a.
  The probe printed FAIL for b because it expects 1 MHz; the unit behaved.
- **Not yet separated**: whether the 2 cycles belong to every write, or to a write
  after a short (4-cycle) delay. A b-run with longer delays would tell.
- **Effect today**: the unit plays 2 ppm slow per write a second: Bionic Commando
  0.1 %, Robocop 3 0.18 %, Kapla Caves 2.3 % (tempo and digi pitch). Writes in a
  burst land 2 cycles later each. The player follows the unit, so nothing overflows.
- **Fix (to do)**: the encoder counts a write as 2 device cycles and takes them off
  the delay that follows.

## Run 15 — 2026-10-10 — `drift` with longer delays, and delay words without writes

- **Why**: run 14 can't tell "every write costs 2 cycles" from "a write after a
  4-cycle delay costs 2" or "a delay word costs time".
- **Plan**: 2,000 packages (30 s) each, all silent, `--socket 1` where it writes:
  `a`; `b --gap 4`; `b --gap 100`; `c --gap 4`; `c --gap 100`. Variant c (new) is b's
  126 delay words a package without the writes.
- **Expect**: per-write cost = (b − a) / 126 for each gap; per-delay-word cost =
  (c − a) / 126.
- **Risk**: low; run 14's packages with other delay values.
- **Output**: `build/hardsid-bringup/logs/run15-*.out`
- **Result**: per package of 15,000 cycles, host time:

  | Run | µs a package | against a, per pair or word |
  |---|---|---|
  | a | 14,997.2 and 14,995.7 | (baseline; run 14: 14,991.5) |
  | b, gap 4 | 15,232.1 | +1.87 µs a write |
  | b, gap 100 | 14,997.3 | 0.00 µs a write |
  | c, gap 4 (no writes) | 21,020.8 | +47.8 µs a delay word |
  | c, gap 100 (no writes) | 17,142.1 | +17.0 µs a delay word |

  A write after a 100-cycle delay is free: the 2 cycles belong to the short delay, not
  to the write. Delay words that follow each other without a write are slow, and not
  by a constant. (The c runs had status-read gaps of 60 ms: less exact.)

## Run 16 — 2026-10-10 — `drift b` and `c` over a series of delay lengths

- **Why**: to find the rule: from which delay length a write is on time, and what an
  `EF` + `EE` pair before a write costs (music has one at every gap over 255 cycles).
- **Plan**: 1,000 packages (15 s) each, silent: `a`; `b --gap` 5, 6, 8, 12, 20, 50,
  255, 256, 300, 1000; `c --gap` 300. `--gap` over 255 is new (fewer pairs a package).
- **Risk**: low.
- **Output**: `build/hardsid-bringup/logs/run16-*.out`
- **Result: a delay and its write take 6 cycles at least.** Host time per package
  against the mean of five `a` runs (14,991.6 µs; they spread 14,985.6–14,997.2):

  | `b --gap` | µs a package | per write |
  |---|---|---|
  | 4 (runs 14, 15) | 15,235.8, 15,232.1 | +1.9 µs |
  | 5 | 15,107.2 | +0.9 µs |
  | 6, 8, 12, 20, 50, 100, 255 | 14,991.5–15,003.7 | 0 (within ±0.1) |
  | 256, 260, 300, 512, 1000 (`EF` words) | 14,992.7–14,995.9 | 0 |

  `c` (delay words, no writes) at 4, 6, 20, 50, 100, 255, 256 and 300 cycles:
  14,988.1–14,999.0 µs. A delay word alone is exact, at 4 cycles too.
- **Three runs were spoilt, not the unit**: `c --gap 4` and `c --gap 100` of run 15 and
  the first `b --gap 256` read 17–40 % slow, each with status reads 60 ms apart. All
  three were exact when repeated. The host stalled and the unit ran empty; with
  100 ms of lead a 60 ms stall is close to an underrun in music too. **To watch.**
- **Unit clock**: about +560 ppm against this Mac (a's mean), good to a few hundred.
- **Fix**: `sidout::minWriteGap` 4 → 6 and `hardsid::minWriteDelay` 6 in the encoder.

## More test tunes (user, 2026-10-10)

| Tune | Why |
|---|---|
| `/MUSICIANS/T/Tel_Jeroen/Kinetix.sid` subtune 1 | Long: 12:23 (PAL, 6581; 3 subtunes, the default is 2) |

## Run 17 — 2026-10-10 — `hardsid_play` with the 6-cycle write floor

- **Plan**: the rebuilt player on socket 1: Bionic Commando subtune 6 for 20 s (run
  13's command), then Kapla Caves for 30 s (11,700 writes a second, first time on the
  unit). Audible.
- **Expect**: the unit clock line reads about +560 ppm (run 16's `a`) for both, where
  run 13 read −526 ppm. No late writes, no underruns.
- **Risk**: low-medium; Kapla Caves needs 94 packages a second, new on the unit.
- **Output**: `build/hardsid-bringup/logs/run17-bionic.out`, `run17-kapla.out`
- **Result: PASS, after one spoilt run.**
  - Bionic Commando, 20 s: 1,339 packages, 10,455 writes, late 0, underruns 0; unit
    clock −126 ppm (good to ±1,751 only; a 30 s repeat read −441).
  - Kapla Caves with `FLIPSID_USB_JOURNAL` set: **18 % slow**, the unit down to one
    package, lead 16 ms. The journal's `F_FULLFSYNC` per line made each package take
    15 ms of host time against the 10.7 ms it plays for. The journal is for bring-up of
    new USB calls, not for playing.
  - Kapla Caves without the journal, 30 s: 2,802 packages (93 a second), 351,378
    writes (11,678 a second), 7 packages in the unit, lead 90–93 ms, late 0, underruns
    0, timeouts 0; unit clock **+140 ppm** (good to ±681). First digi tune at full
    rate on the unit.
  - The player's underrun counter stayed 0 in the spoilt run: it only counts once the
    lead was reached. To fix.
- **How it sounded (user)**: a first listen on several tunes sounded good on the small
  speaker. The findings are written up in `docs/hardsid-usb.md`, "Correct playback:
  what we found".

## Run 18 — 2026-10-11 — flipSID itself, the first tune through the app (step 15)

- **What is new on the unit**: everything above `HardSidDevice`. The scheduler (release
  against the audible clock, abort and silence on a hold, restore, priming, the reset
  at a tune start, the drift trim), the service thread with its 2 ms tick, the
  provider's list-then-open in one process, and the IOKit hotplug notification
  (`IOServiceAddMatchingNotification`), which never ran on this Mac. All of it was
  tested against a simulated unit only.
- **Plan** (the user runs it; the app is a GUI): the Release build
  `build/wf-play-rel/apps/flipsid/flipSID.app` with the `usbSid` entry of
  `docs/hardsid-usb.md`, "Trying it in the app" (sockets 1 and 2 as 6581). Play a tune,
  stop, play another, change subtune, quit. Pause and seek are off by design (#310).
- **Watch**: `~/Library/Application Support/flipSID/logs/flipsid.log`, lines starting
  `sid out:`. The state should go NotConnected or Opening → Ready → Playing; every 5 s
  a line with the measured clock, queue ms, drift, trim and counters.
- **Expect**: the tune from the unit in step with the emulation's sound (the unit about
  30 ms behind it); silence within a moment of stop and of quit; a few late writes at a
  tune's first package at most; no underruns.
- **Risks**: a kernel panic is not expected (no new pipe or endpoint queries; the
  notification only reads the registry), but this is new IOKit contact. A stuck note:
  `hardsid_probe silence` with the app closed, or the power switch. The quit and the
  untick write silence to all four sockets, 3 and 4 included.
- **No USB journal**: it would starve the unit (run 17). The app's own log is the record.
- **Result** (2026-10-11, 01:35–01:38, user at the unit, listening on the mix of all four
  SIDs): **works, "very successful"**. No panic. The hotplug notification, list-then-open
  and the service thread all ran: opened 10 ms after the service started (USB 1-1.2,
  through the hub), then Ready.
- 24 tune starts in 3 minutes, most played for 2–20 s, so mostly start and stop paths.
  Final counters: 91,667 writes, **late 0, underruns 0, timeouts 0, dropped 0, lost 0**,
  busy 17 (retried), aborts 18 (one per hold with packages still in the unit). Queue
  97–105 ms against the 100 ms target. No warning or error line.
- Measured clock: 998,973–1,000,210 cycles/s, but only over 5–15 s windows, so no better
  than ± 1000 ppm. Not a calibration; that still needs a 10-minute run.
- 8580 tunes played on socket 1 (6581), logged as "other model", as planned with only
  sockets 1 and 2 configured.
- **Not covered**: quit and untick (the log ends with the app still running), a tune
  played to its end, long play, replug, pause and seek (off until #310).
- **Quit** (01:42, the same session): "closed HardSID 4U, every socket silent with
  $18 = 0 (66 ms)", then inactive. The quit path works; untick is still not covered.

## Run 19 — 2026-10-11 — `drift a` for 10 minutes: the unit's clock against this Mac

- **Why**: every clock figure so far is from 30 s or less (± a few hundred ppm). The
  default `clockPpm` needs a longer run. Speaker off (user), so silent or not is moot;
  variant a sends delays only anyway.
- **Plan**: `hardsid_probe drift --variant a --packages 40000` (15 ms each, 600 s). No
  USB journal. Output to the session scratchpad, the figures copied here.
- **Expect**: about +560 ppm (run 14–16), now to ± 10 ppm or so. A host stall shows as
  a run reading far slow; then repeat.
- **Result**: PASS. 40,000 packages in 600.015 s, never empty, no timeout, 7–8 packages
  in the unit throughout. **999,954.0 device cycles per host second: −46 ppm against
  1 MHz**, good to about ± 66 ppm by the tool's worst-case bound (longest gap between
  two status reads 19.8 ms; the real error over 600 s is nearer ± 35 ppm).
- **Conclusion**: the unit's clock is 1 MHz within what this Mac can tell. The
  "+560 ppm" of runs 14–16 was short-run noise (30 s, ± a few hundred ppm). The
  default `clockPpm` stays 0; −46 ppm is 2.8 ms a minute, which the drift trim absorbs.

## Run 20 — 2026-10-11 — the Output tab's paths on the unit (#309), by debug actions

- **What is new on the unit**: the row Test of an unticked entry (open with no socket,
  status read, close), the socket test tone (1 s of A4 sawtooth, then silence), the
  tick and untick from the UI's command path, a Test while a tune plays, a second
  ticked entry waiting. No new USB call: all through `SidDevice`.
- **Plan**: the Debug build with `FLIPSID_PREF_DIR` in the session scratchpad (the
  user's settings are not used), entry "4U 6581" unticked, one tune on the command
  line (Commando). Actions by SIGUSR2 to our own pid: `usbsid:check`, `usbsid:test:1`,
  `usbsid:test:2`, `usbsid:on`, 12 s of play, `usbsid:check`, `usbsid:test:1` (must be
  refused), `stop`, `usbsid:test:1`, `play`, `usbsid:off`, `quit`. Speaker off (user);
  the record is the scratch log's `sid out:` lines and one screenshot while playing.
- **Expect**: each test "passed"; the refusal "a tune is playing"; Playing with
  underruns 0; "closed ... every socket silent" at the untick.
- **Result** (02:23–02:24): PASS, every step as expected, no warning beyond the two
  planned ones.
  - Row Test, unticked: passed in 10 ms. Socket tones 1 and 2: 1.09 s each, passed.
  - Tick: opened in 10 ms, Ready; the second ticked entry showed "Waiting".
  - Playing: queue 99–102 ms, late 0, underruns 0, timeouts 0. Row Test while playing:
    passed, no glitch in the counters. Socket Test while playing: refused, "a tune is
    playing: stop it first".
  - Socket Test with the row ticked and stopped: unit let go (silent, 43 ms), tone,
    reopened in 8 ms, next tune played.
  - **Untick while playing: "closed, every socket silent with $18 = 0" in 47 ms.** That
    covers the untick path.
  - Screenshot while playing: state, plan with the SID's name, health line and the
    last test result all on the row.
- **Seen**: after the tick, a tune already playing reached the unit 4.9 s later (Debug
  build, tune at 0:15). Probably the session being rebuilt and run forward to the
  position; to be measured in the Release build under #310 (seek on the unit).
- **Not covered**: by ear (speaker off), the editor by hand, keyboard in the list.

## Run 21 — 2026-10-11 — the transport on the unit (#310): pause, seek, subtune, engine, song end

- **What is new on the unit**: nothing below the scheduler. New in the app: the pause and
  seek gate no longer covers a HardSID, so the scheduler's pause (abort and silence),
  resume (restore and prime), seek (`Stop`, then `Begin` + snapshot), `End` and `Sync`
  paths run on the hardware for the first time. No new USB call.
- **Plan**: the Debug build, `FLIPSID_PREF_DIR` in the session scratchpad, entry
  "4U 6581" (sockets 1 and 2 as 6581), Commando on the command line. Actions by SIGUSR2
  to our own pid: `usbsid:on` at 0:03 (the tick-while-playing delay again), `pause`,
  `play`, `seek:60000` (forward), `seek:10000` (backward), `subtune:2`, `next`, `engine`
  (an engine switch, same model), `seek:175000` and a wait across the 3:00 default
  length (song end, then the next subtune), `stop`, `quit`. Speaker off (user): the
  record is the scratch log's `sid out:` lines.
- **Expect**: `playing -> held` within about 12 ms of each pause and a `held -> playing`
  after each resume; one abort per hold; after each seek and subtune a new `tune N` line
  and playing again; `playing -> ending -> ended` at the song end; late writes only at
  a start, underruns 0, timeouts 0; "every socket silent" at the quit.
- **Risk**: low. A stuck note: `hardsid_probe silence`.
- **Result** (02:31–02:32): PASS, with one fault found. No warning line; final counters
  late 0, underruns 0, timeouts 0, dropped 0, lost 0, aborts 9 (one per hold with
  packages in the unit), busy 31 (retried).
  - Tick at 0:02: the tune reached the unit 0.87 s later (`tune 1` line), playing 81 ms
    after that. The session was recreated and run forward (a Debug build emulates at
    3–4 times real time).
  - Pause: `playing -> held` logged 12–13 ms after the action. Resume: playing 14 ms
    after it. Stop: held after 14 ms.
  - Seek forward (0:15 to 0:25): unit idle 10 ms after the action, playing again after
    2,585 ms, of which 2,499 ms were the emulation running forward (4x real time in
    Debug). Backward to 0:02: 638 ms. No reset in either.
  - Subtune change and next: held after 11–13 ms, the new tune's line 58 ms later,
    playing 154–162 ms after the action.
  - Song end (the 0:30 default length, and twice by the silence detector): `playing ->
    ending`, the player's "ended" 41–46 ms later, the next subtune playing 168–209 ms
    after the end.
  - **Fault: the engine switch (reSIDfp to reSID, same chip) went `playing -> held ->
    starting -> playing` in 37 ms**: an abort, the silence and a restore, so every note
    restarts. Cause: between the two sessions of a switch neither feeds the stream for up
    to a chunk, and the render thread published the SID clock as not running there.
    Fixed in the player (the clock runs on through the hand-over); run 22 checks it.
  - Quit while playing: "closed, every socket silent with $18 = 0" in 47 ms.
- **Not covered**: by ear (speaker off), 2SID, a model change, the Release build.

## Run 22 — 2026-10-11 — engine switch again, a tick mid-tune, 2SID tunes (#310)

- **What is new on the unit**: a tune with two SIDs, on sockets 1 and 2 at once. The
  rest is run 21's paths after two fixes: the SID clock runs on through an engine
  switch, and sessions get the write tee while the list has a HardSID entry, so a tick
  mid-tune joins without recreating the session. No new USB call.
- **Plan**: the Debug build, the scratch settings, three launches.
  - a: Commando; `usbsid:on` at 0:15 (run 20 measured 4.9 s here); `engine` three times
    (reSID, Lankila, reSIDfp in turn); `ab` twice (Compare and back); `pause`, `play`;
    `quit`.
  - b: `MUSICIANS/M/Mahoney/Stereophonik_6581_2SID.sid` (two 6581s, PAL); `pause`,
    `play`, `seek:20000`, a screenshot of the Output tab, `stop`, `quit`.
  - c: `MUSICIANS/J/Jammer/Two_Times_Better_2SID.sid` (two 8580s, PAL): both must land on the 6581s of sockets 1 and 2, with
    the warning in the log, on the row and in the status bar (screenshot).
- **Expect**: a: the `tune` line within about 0.1 s of the tick; no `held` at an engine
  switch, aborts unchanged across it. b: `SID 1 (6581) on socket 1, SID 2 (6581) on
  socket 2`, late 0, underruns 0. c: `(other model)` twice and a WARN line.
- **Risk**: low. Two sockets double the write rate at most; run 17 had 11,700 writes a
  second on one.
- **Result, a** (02:48–02:49): the two fixes PASS, and two more faults found.
  - Tick at 0:15: the `tune` line 17 ms after the tick (7 ms of it the open), playing
    60 ms after it. Run 20 took 4.9 s here.
  - Three engine switches and a Compare (same chip model): no `held`, aborts unchanged
    (1), queue 100–104 ms, late 0, underruns 0.
  - Pause: held 7 ms after the action. Resume: playing after 13 ms, with **4 late
    writes** (the records between where the unit was cut and where the audio stopped,
    sent in one burst behind the restore; not a fault, but a resume isn't always 0).
  - Quit: closed and silent in 63 ms.
  - **Fault 1: the tune started twice at the tick**: `tune 1`, and `tune 2` 8 ms later
    with an abort. The stream held the Begin of the attach; the open then asked for
    another. Fixed: the scheduler drops what the stream holds when the unit opens.
  - **Fault 2: after that second start the unit ran 33 ms behind** (`drift -23680
    cycles` at 5 s with `trim -10079`; `queue 124 ms`, `busy 2392`), and the trim needed
    15 s to bring it back. The restart came in the tick of its abort, and the timeline
    was placed by the tick's clock, not allowing for the time the abort took. Fixed in
    `Scheduler::prime()`; the launch below checks it with a forced clock change (a Sync
    with another format restarts in the tick of its abort too).
- **Plan, a again**: as a, plus `clock` three times (Auto, PAL, NTSC, Auto) after the
  engine switches. Expect one `tune` line at the tick, and a drift within a package
  (15,000 cycles) in the first 5 s line after each restart, with `busy` not climbing.
- **Result, a again** (02:53–02:54, two launches): PASS.
  - Tick at 0:15: one `tune` line, 20 ms after the tick; playing 56 ms after it; the
    first 5 s line reads drift -1992 cycles, trim -1386, busy 0, aborts 0.
  - A restart in the tick of its abort (the forced clock PAL to NTSC and back, each a
    Sync with another format): `playing -> starting -> playing` in 34–40 ms, which is
    the silence. The 5 s line after it: drift -847 cycles with trim +3294, and drift
    +1632 with trim -9144; busy +4, late 0, underruns 0. So the start is within about
    10 ms now (33 ms before), inside the one package the position is good to.
  - A resume counted 13 late writes this time (4 in a).
  - In a Debug build an engine or clock switch at 0:35 is heard 12 s later: the new
    session is run forward from 0:00 at 3 times real time while the old one plays on.
- **Result, b** (02:55): PASS. `tune 1: 985248.611 Hz, SID 1 (6581) on socket 1, SID 2
  (6581) on socket 2`; the row shows the same plan with the SID's name, and Pause and
  the seek bar are enabled with the entry ticked (screenshot).
  - Stereophonik is a digi tune on both chips: **23,000 writes a second** (115,264 in
    the first 5 s; run 17's Kapla Caves had 11,700 on one socket). Late 0, underruns 0,
    timeouts 0, lost 0 while it plays. The 8-package cap binds, as the design says it
    does at digi rates: queue 22–25 ms, not 100, and `busy` rises by about 500 a second
    (a send that waits for a slot, retried).
  - Pause: held after 11 ms. Resume: playing after 34 ms, with **728 late writes**:
    the 30 ms of the tune between where the unit was cut (it runs P behind) and where
    the audio stopped, sent in one burst of about 4 ms behind the restore.
  - Seek 0:15 to 0:20: unit idle after 12 ms; the emulation ran forward for 2,286 ms
    (2x real time in Debug with two chips); playing 2,419 ms after the action. Drift
    -644 cycles in the 5 s line after it.
  - Stop: held after 18 ms. Quit: closed and silent in 45 ms.
- **Result, c** (02:56): PASS. `tune 1: 985248.611 Hz, SID 1 (8580) on socket 1 (other
  model), SID 2 (8580) on socket 2 (other model)`, the WARN line "tune 1 doesn't get the
  chips it asks for: 2 of its SIDs on the other model, 0 without a socket", both
  warnings on the row, and the status bar reads "HardSID: SID 1 (8580) plays on the
  6581 in socket 1. SID 2 (8580) plays on the 6581 in socket 2." (screenshot). Queue
  100–102 ms, late 0 (also after the resume here), underruns 0, busy 0.
- **Not covered in runs 21 and 22**: by ear (the speaker is off, so nothing was heard:
  not the pause's silence, not the restart of notes at a resume, not the 2SID balance);
  the Release build; a Compare with a profile of the other chip model on a unit that has
  both models set (sockets 3 and 4 are "not used" in the scratch entry); a tune change
  from a playlist; a 3SID tune.

## Run 23 — 2026-10-11 — a unit another program has: who the refusal names

- **What is new**: on macOS a refused `USBDeviceOpen` now reads the device's registry
  property `UsbExclusiveOwner` (a registry read on the service matched anyway; no new
  call on the device or an interface, no pipe query) and reports In use with the owner.
  `ioreg` shows `"UsbExclusiveOwner" = "pid 71004, flipSID"` right now: the user's own
  flipSID has the unit, which this run must not disturb.
- **Plan**: the Debug build, the scratch settings, Commando. `usbsid:check` (the row's
  Test of the unticked entry), then `usbsid:on`, `usbsid:off`, `quit`. Our open is
  refused each time, so nothing is sent to the unit; the other program is never
  signalled.
- **Expect**: `test failed: in use by flipSID (pid 71004)` and `in use: in use by flipSID
  (pid 71004)`, where it read "the system refused to open the unit (USB: access denied)"
  before. The owner unchanged in `ioreg` afterwards.
- **Risk**: low: a second program's refused open, as in checklist step 3.
- **Result** (03:10): PASS. The row's Test: `test failed: in use by flipSID (pid
  71004)`, 4 ms after it started. The tick: `opening`, then `in use: in use by flipSID
  (pid 71004)` in under 1 ms. Nothing was sent to the unit; `ioreg` shows the same
  owner afterwards and the other flipSID still runs. So the registry read is verified
  for this case (another flipSID, macOS 26.6.2); what the property reads for a browser
  or another kind of holder wasn't seen.
- **Repeated** from the main session with `usbsid:check` only: the same text, 4 ms
  after the test started; the owner unchanged before and after.

## Planned, not run — 2026-10-11 — the clock measurement and the pitch option (#311)

**Not run**: `ioreg` showed `"UsbExclusiveOwner" = "pid 71004, flipSID"` (the user's own
flipSID) before and after the work, so nothing of #311 touched the unit. The plan stands
for the next free moment; it gets the next run number when it runs.

- **What is new on the unit**: the service's `Calibrate` request: an open with no
  socket, packages of one 15,000-cycle delay by the fill rule for 3 minutes with a status
  read every 2 ms, then the queue played out and a close; a cancel aborts instead. No
  SID register is written. Also a pitch mode and a clock offset changed while a tune
  plays (the scheduler's restart: abort, silence, `Begin` and snapshot). No new USB
  call: all through `SidDevice`, the calls `hardsid_probe drift a` made in run 19.
- **Plan**: the Debug build, `FLIPSID_PREF_DIR` in the session scratchpad, entry
  "4U 6581" unticked, Commando on the command line, actions by SIGUSR2 to our own pid.
  1. `usbsid:measure:30`, wait: a short run first.
  2. `usbsid:measure` (3 minutes), wait; `usbsid:use`.
  3. `usbsid:measure`, `usbsid:cancel` after 10 s; `usbsid:check`.
  4. `usbsid:on`, 10 s of play, `usbsid:measure` (must be refused), `usbsid:pitch:raw`,
     10 s, `usbsid:pitch:corrected`, 10 s, `usbsid:ppm:0`, `pause`, `usbsid:measure:30`,
     wait, `play`, 10 s, `quit`.
- **Expect**: step 1 a figure with a bound near ±130 ppm and "too rough to store".
  Step 2 near −46 ppm (run 19; nearer −75 if the probe reads a package fast), good to
  about ±20 ppm, `the unit ran empty 0 times`, and the entry's `clockPpm` set by `use`.
  Step 3 `cancelled` within a second and the Test passing. Step 4 `a tune is playing:
  stop it first`; for each pitch change `new settings ... pitch raw` (or `corrected`),
  `scheduler playing -> starting -> playing` within about 40 ms, late 0 and underruns 0
  afterwards; the paused measurement passing, then `playing` again.
- **Risk**: low. Delays only, as run 19's 10 minutes; the pitch change makes the device
  calls of a pause and a resume (abort, silence, restore), which ran in runs 21 and 22.

## User's hands-on results — 2026-10-11 (their own build, speaker on)

- **Clock Measure**: −45 ppm, agreeing with run 19's −46. The probe does not read fast.
- **Unplug and replug, and power off and on, mid-tune**: flipSID saw the unit come
  back each time and played on "seamlessly" (user's word). Checklist step 20's unplug
  part passes by ear. Not reported: the notice text, the pause rule with the computer's
  output off, whether a note droned while unplugged.
- **A 2 × 8580 tune** played on sockets 1 and 2 (6581s) though socket 4 holds an 8580:
  the plan put a one-model tune wholly on the other model when its own ran short. The
  user wants the 8580 used. Changed: each SID takes its own model first, then any.
