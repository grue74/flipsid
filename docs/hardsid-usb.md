# HardSID 4U over USB

A user and developer note for flipSID's HardSID 4U output. The design and its reasons
are in `docs/DESIGN.md` §7.3; this file has what is implemented, how to run the bring-up
tool, and (to be filled in) what the hardware did.

## Status

- **Nothing here was verified on hardware yet.** The code was built and unit-tested
  with a mocked USB layer, and the probe was run only with `--dry-run`. The table at the
  end is empty until the bring-up session.
- **Evidence for the protocol**: a single vendor lineage (every implementation found
  descends from the vendor's client library) plus one third-party USB capture of ACID64
  driving a real 4U, which agrees with it. There is no independent second source. Every
  constant below is a starting value.
- Implemented so far: the wire codec (`src/hardsid/protocol.*`), the USB transport over
  libusb 1.0.30 (`transport*`), the device logic (`device.*`), our own silence and reset
  sequences (`src/core/sidout/sequences.*`) and the probe (`tools/hardsid_probe/`).
  Not yet: the stream, the scheduler, the service and anything in the app.

## Setup

| Platform | Needed | Verified |
|---|---|---|
| macOS | Nothing: a vendor-class device and an unsandboxed app | No. Two reports from 2026-10-10 disagree and neither was checked for this note: DESIGN §7.3 has the unit seen that day (full speed, location 0x00120000 under a "USB2.1 Hub"), and a later one says macOS did not enumerate it at all. Step 1 (`ioreg -p IOUSB -l`) settles it |
| Linux | A udev rule for `6581:858x` with `uaccess` | No |
| Windows | Remove the vendor driver, reboot, bind WinUSB with Zadig | No (the unit's owner reports ACID64 working this way on Windows 11) |

The unit has its own 12 V supply: it keeps its registers, and may keep sounding, when
the USB cable is out or the computer sleeps. `hardsid_probe silence` is the remedy by
hand; the power switch is the last resort.

## Protocol inventory, as implemented

| Item | Value | Code | Evidence |
|---|---|---|---|
| Identity | VID 0x6581; PID 0x8580 (4U). 0x8581 (UPlay) and 0x8582 (Uno) are recognised and not driven | `protocol.h`, `productName()` | Vendor code, the driver's `.inf` |
| Endpoints | Bulk OUT 0x02, bulk IN 0x81, 64-byte packets; interface 0, configuration 1 | `protocol.h` | Vendor code and capture |
| Word | 2 bytes: data, then command | `PackageEncoder` | Both |
| SID write | `command = (socket << 5) \| reg`, socket 0–3, reg `$00`–`$18` | `writeCommand()` | Both |
| Delay | `n EE` (n cycles), `hi EF` (hi × 256); a pair for other values; above 65,535 `FF EF` words first | `PackageEncoder` | Vendor code |
| Delay floor | No `EE` word under 4 cycles; the padding is repaid from later delays | `PackageEncoder` | Ours, from the vendor's notes |
| Package | 512 bytes, one slot of the unit's 16-slot ring; a hi/lo pair never straddles two | `PackageEncoder` | Both |
| Shape A | Up to 254 words, `FF FF`, zeros (the default) | `PackageShape::A` | Ours |
| Shape B | Exactly 256 words, no `FF FF` | `PackageShape::B` | Ours |
| Vendor shape | Full packages of 256 words, four to a 2,048-byte transfer; `FF FF` only in a flushed, part-filled one, which goes out as a shorter transfer (512–1,536 bytes, no padding) | `PackageShape::Stream`, `HardSidDevice` | Vendor code; the short flush transfer is ours |
| Mode block | `FF FF 01 00` + zeros, skipped when `(sysMode & 0x0F) == 1`; then poll for `sysMode == 0x0081`, 500 ms | `modeBlock()`, `ensureMode()` | Both |
| Abort block | `FF FF FF FF` + zeros, only when `pkgCount != 0`; then poll `pkgCount` to 0, 500 ms | `abortBlock()`, `abort()` | Both |
| Status | 64 bytes, little-endian: 0x18 `pkgCount`, 0x1A `playCursor`, 0x1C `circBuffCursor`, 0x1E `sysMode`. 0x12, 0x16 and 0x20–0x3F are kept raw | `parseStatus()` | Both |
| Timeouts | 250 ms a transfer, 500 ms a poll loop, 2 ms between polls | `protocol.h`, `device.h` | Ours |

## Driver behaviour, as implemented

`HardSidDevice` (in `device.h`) sits on a `UsbTransport`; `transport_libusb.cpp` is the
only file that includes `libusb.h`. Where this differs from or adds to DESIGN §7.3 it is
marked **(added)**; DESIGN has the same text.

- **Open sequence**: open the unit; read the configuration and set it to 1 only if it
  isn't; claim interface 0; read the status; if the mode needs setting, abort when
  `pkgCount != 0` and then the mode block (the vendor's order: a mode block never goes
  into a queue that isn't empty); abort if `pkgCount != 0`; reset every socket that has a
  chip set (silence, then reset, with `$18 = 0`). The reset is tried again after Busy or
  a lone timeout, for 500 ms. `claim()` alone stops after the claim.
- **Claim**: `Access` or `Busy` means another program has the unit: "in use", not
  retried. Other errors are tried 3 times, 20 ms apart **(added)**. A kernel driver is
  never detached.
- **Fill rule**: before each transfer the status is read; nothing is sent unless
  `pkgCount + packages in the transfer <= 8`.
- **Reckoning (added)**: a second limit that doesn't trust the status. Each package
  sent gets an end time on the host clock as if the unit ran at 1 MHz; nothing is sent
  while 8 are still pending by that count. So a `pkgCount` that means something else
  than we think can't fill the 16-slot ring (writing to a full ring was never tested).
  The count starts from nothing at every claim: what a unit did while it was closed
  (a power cycle) can't be known, and the open sequence's status and abort say what is
  queued.
- **Partial send**: a transfer that stops after some bytes gets exactly its rest, once.
  If that fails: Failed and closed; the way back is the whole open sequence. A transfer
  that reports its whole length is complete even when its result is a timeout, so a
  zero-length packet is never sent.
- **Vendor shape**: a flush at exactly 255 words is filled to 256 (as shape B fills), so
  `FF FF` is never the last word of a package: a zero word always follows it.
- **Timeouts**: one that sent nothing leaves the package for the next try. Three in a
  row mean a wedged unit: Failed, "switch the HardSID off and on". Status reads and
  sends are counted separately **(added)**: a unit that answers its status while
  refusing every package is wedged too.
- **Unplug**: `Gone` from any call closes the device ("not connected"). The hotplug
  callback only sets a flag, read with `UsbHost::pollHotplug()`.
- **Position**: `position()` is everything sent less the packages the last status said
  were pending. Good to one package, and only if `pkgCount` counts the executing
  package too (unverified).
- **Not in the device**: the "play cursor still for 500 ms" wedge test. The device
  reports `cursorStillUs()`; the scheduler applies the limit, because only it knows how
  long its packages are.
- `configuration()`, `setConfiguration()` and `claim()` take no timeout: libusb has none
  for them.

## The probe

`tools/hardsid_probe` is built with the tests:

```
cmake --preset debug && cmake --build --preset debug --target hardsid_probe
build/debug/tools/hardsid_probe/hardsid_probe --help
```

Safety:

- **`--dry-run`** does no USB I/O at all: a simulated unit (a 16-slot ring at exactly
  1 MHz, on a virtual clock) answers, and the probe prints the bytes it would send. Use
  it to read a command before running it.
- A command that makes sound needs **`--socket N`** (1–4, as numbered on the unit; the
  wire index is N − 1), and says which socket and chip it drives before it writes.
- Every command leaves the chips silent when it ends, also on Ctrl-C and after an
  error: it queues our silence with `$18 = 0` and waits for the queue to empty. If that
  fails it opens the unit again (the open sequence aborts and resets), and if that
  fails too it says so loudly and exits with code 3. A third Ctrl-C quits at once.
- The same goes for the other ways a terminal ends a program: SIGTERM, a closed terminal
  or a dropped ssh session (SIGHUP), Ctrl-\ (SIGQUIT) and Ctrl-Z (SIGTSTP, which stops
  the command instead of suspending it with a note held). A closed pipe (`| tee`,
  `| head`) is ignored, so the silence still goes out when the reader has gone. Not
  covered: `kill -9` and a crash; then run `silence`.
- **The abort block is sent only to cut something short**: by the `abort` command, by a
  stop request or a failure with more than 250 ms queued, and by an open sequence that
  finds packages queued. A command that runs to its end waits for its queue and sends
  the plain silence.
- **`--shape vendor`**: a package only ends when it is full, so a whole note can be one
  package in the unit. Run to its end, the command waits for it. Stopped early, the
  note can only be cut by the abort block, which step 10 checks: until that has passed
  on the unit, keep vendor-shape notes short. Each sounding command says so first.
- **Starting libusb touches the unit on macOS.** Every command without `--dry-run`,
  `list` and a second `open` included, makes libusb open each USB device for a moment
  and ask for its device descriptor (read in libusb's source; whether the request goes
  on the wire is unverified). So don't run the probe while another program plays
  through the unit, unless that is the test.
- Sounding commands are short by default (1–10 s); `replug` holds its note until the
  cable is pulled, 60 s at most. `tail` and `drift` are silent and default to the
  checklist's lengths; Ctrl-C ends them with the figures so far.
- `fill` never sends more than 8 packages. No command writes to a full ring. `tail`
  takes no package shorter than 4,000 cycles (250 a second, twice the scheduler's
  fastest), and a busy unit is polled every 2 ms.
- The speaker is on the jack of sockets 1 and 2 (two 6581s; corrected 2026-10-10, so
  use `--socket 1` or `2` where the table below says 3, until the plug is moved). Keep its gain low the first time.

Global options: `--dry-run`, `--shape a|b|vendor`, `--chips 6581,6581,6581,8580` (for
the texts only; nothing detects a chip), `--port P` (as `list` prints it), `--verbose`.

Output: every transfer with a time stamp; a status as its four named words, and all 64
bytes in hex whenever an unnamed byte changes. Lines that start with **PASS** / **FAIL**
are judged from the status; **LISTEN** is for the ear; **NOTE DOWN** is a figure for the
table below. Exit codes: 0 pass, 1 fail, 2 usage, 3 not silenced, 130 stopped.

### Commands, in checklist order

Steps 0a and 0b (jumpers and capacitors with the unit unpowered; then power without
USB) come first and need no tool. Step 1 is `ioreg -p IOUSB -l`.

| Step | Command | What it does | Expected |
|---|---|---|---|
| 2 | `list` | Prints the descriptors and the port from what the system and libusb hold. Claims nothing; no string, BOS or MS OS request (but see "Starting libusb" above) | 6581:8580, class FF/00/FF, endpoints 0x02 and 0x81 bulk, 0x04 and 0x83 isochronous, bcdDevice 0x0001, full speed |
| 3 | `open --hold 20`, and `open` in a second terminal meanwhile | Configuration and claim only: no mode block, no abort, no SID write | First: PASS, and whether the configuration had to be set. Second: `IN USE` at once (exit 1) |
| 4 | `status` | Two status reads back to back; nothing is sent | `sysMode` 0x0000 (cold) or 0x0081 (warm), `pkgCount` 0, both reads identical |
| 5 | `mode` | The mode block unless the mode is 1 already (after an abort block if `pkgCount` isn't 0); poll | 0x0081 within 500 ms; the time is printed |
| 6 | `tail` (5,000-cycle delays, 60 s), then `tail --delay 15000 --seconds 600` | Silent. Packages of one delay, sent by the fill rule | `sysMode` stays 0x0081; device cycles per host second within 0.1 % of 1 MHz; the queue never found empty. If not: power-cycle, `--shape b`, then `--shape vendor` |
| 7 | `fill` | Silent. 8 packages of a 0.5 s delay, a status after each, then the drain | `pkgCount` after each send and the cursor steps, to write down. PASS when it drains to 0 with the mode intact |
| 8 | `note --socket 3`, `note --socket 4`; with the plug moved, 1 and 2 | Reset, a 1 s sawtooth A4, silence. No arming writes | A clean note (a 6581's from 3, an 8580's from 4), then silence. The trace shows when the play cursor first moved |
| 9 | `pitch --socket 3 --seconds 30`, then with `--fn 7493`, while `audio_probe --frequency 440 --seconds 40` plays | A triangle A4 to beat against the Mac's sine | Fn 7382: a beat slower than 1 Hz. Fn 7493: about 6.6 Hz |
| 10 | `abort --socket 3` | One package: note on, 5 s delay, gate off. Abort after 1 s, two status reads, then the silence | The note stops at about 1 s. `pkgCount` 0 (its time printed), mode 0x0081 |
| 11 | `underrun --socket 3` | A note-on and nothing after it for 2 s, then the silence | The note holds, then stops; the unit takes the silence package: no wedge |
| 12 | `drift`, then `drift --variant b --socket 3` (40,000 packages, 10 min each) | (a) one 15,000-cycle delay a package; (b) 126 × (4-cycle delay + write of 0 to `$02`) plus one delay, 254 words | (a): the clock in ppm, with its sign. ((b) − (a)) host time per package ÷ 126: the cost of a delay and write pair, expected 0 |
| 13 | `gap --socket 3 --seconds 10`; `digi --socket 3 --seconds 10` | Gate on then off 4 cycles later, 10 times a second; then off then on; `digi`: a 1 kHz tone from 8,000 `$18` writes a second | Silence, then a steady tone; a clean tone from `digi`. If not, `gap --gap 8`. On an 8580 the `digi` tone is faint |
| 14 | `replug --socket 3` | A held note; prompts to unplug, then to re-plug; opens the unit again | Gone within 250 ms; the re-plug is seen and reopens. Whether the note drones with the cable out: write it down |
| – | `silence` (or `silence --socket N`) | The open sequence (aborts what is queued), then silence and reset with `$18 = 0` on all four sockets | The chips are silent. Works after a crash and from a cold unit |

What each command settles of DESIGN §7.3's "To verify on the hardware":

| Item | Settled by |
|---|---|
| 1, 2 (`FF FF`, shape A at rate) | `tail`, and every later command |
| 3 (cursor step, `pkgCount`) | `fill` |
| 4 (is the status live) | `status`, `fill` |
| 5 (underrun) | `underrun` |
| 6 (abort) | `abort` |
| 7 (`SET_CONFIGURATION`) | `open` |
| 8 (no arming writes) | `note` |
| 9 (1 MHz, ppm) | `drift`, `pitch` |
| 10 (cost of a delay; first delay after idle) | `drift` a and b |
| 11 (4 cycles between writes) | `gap` |
| 12 (start latency) | `note` |
| 13 (the 40,000-cycle settle) | `note`, by ear |
| 14 (drone after an unplug) | `replug` |
| 15 (status bytes 0x12, 0x16, 0x20–0x3F) | Any trace: the hex block is printed when they change |
| 16 (left and right) | Not on this speaker |
| 17 (full ring) | Not tested, on purpose |

## Bring-up results

To be filled in during the bring-up session (#261). "Unit" is the user's 4U: 6581 in
sockets 1–3, 8580 in socket 4.

| Step | Date | Command and options | Result (PASS / FAIL / heard) | Figures written down |
|---|---|---|---|---|
| 0a | | (jumpers, capacitors) | | |
| 0b | | (power, LED) | | |
| 1 | 2026-10-10 | `ioreg -p IOUSB -l` | PASS | 6581:8580, bcdDevice 0x0001, class FF/00/FF, bcdUSB 0x0200, full speed, no serial string, on a USB-C hub (location 0x00120000). macOS leaves the unit unconfigured: no interface is listed |
| 2 | | `list` | | |
| 3 | 2026-10-10 | `open` | **FAIL: macOS kernel panic** | See "The claim panics macOS" below |
| 4 | | `status` | | |
| 5 | | `mode` | | |
| 6 | | `tail`; `tail --delay 15000 --seconds 600` | | |
| 7 | | `fill` | | |
| 8 | | `note --socket N` | | |
| 9 | | `pitch --socket N` | | |
| 10 | | `abort --socket N` | | |
| 11 | | `underrun --socket N` | | |
| 12 | | `drift`; `drift --variant b --socket N` | | |
| 13 | | `gap --socket N`; `digi --socket N` | | |
| 14 | | `replug --socket N` | | |

### The claim panics macOS (2026-10-10)

**Do not run a probe command that claims the unit on macOS until this is solved.** Every
command but `--help` and `--dry-run` runs does.

- `hardsid_probe open` on macOS 26.6.2 (25G83, arm64, Mac mini) restarted the machine at
  17:11:43: "Kernel data abort" in `com.apple.iokit.IOUSBHostFamily` (far 0x3), panicked
  task `hardsid_probe`.
- The user-space stack: `libusb_claim_interface` → `darwin_claim_interface` →
  `get_endpoints` → `darwin_get_pipe_properties` at `darwin_usb.c:274`, which is the
  `GetEndpointPropertiesV3` call after a successful `GetPipePropertiesV3`.
- So the interface was claimed (and the configuration set); the panic came while libusb
  listed the endpoints. No block or register write was sent to the unit.
- Which of the four endpoints it was isn't known. A guess, not checked: one of the two
  isochronous endpoints (0x04, 0x83), which we never use.
- Next: a claim path that never makes that query (libusb's older query path, or a small
  IOKit transport of our own that opens only the two bulk pipes).

## Sizes

Release, arm64, AppleClang 17, macOS 11 target, measured 2026-10-10 from the probe's
link map (before the review fixes of the same day, which add a few hundred bytes):

| Part | As the probe links | With `-dead_strip` |
|---|---|---|
| `hardsid_probe` (file) | 238,960 B | 216,208 B (201,864 B stripped) |
| libusb's share | 55,020 B | 45,237 B |
| `flipsid::hardsid` | 17,748 B | 15,977 B |
| `flipsid::sidout` | 3,572 B | 3,572 B |

The app doesn't link `flipsid::hardsid` yet, so its size is unchanged. An estimate from
the dead-stripped column: about 65 KB per architecture when it does (libusb, the driver
and the sequences; the scheduler and the service come on top).
