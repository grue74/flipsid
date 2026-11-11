# HardSID 4U over USB

A user and developer note for flipSID's HardSID 4U output, and since #304 the UPlay's
and the Uno's (built blind: "HardSID UPlay and Uno" below). The design and its reasons
are in `docs/DESIGN.md` §7.3; this file has what is implemented, how to run the bring-up
tool, and what the hardware did. The run-by-run record is `docs/hardsid-bringup-log.md`.

## Status

- **Checklist steps 1–6 and 8 passed on the user's 4U on 2026-10-10** (macOS 26.6.2,
  arm64): descriptors, claim, status, mode block, 1,000 shape A packages at 200 a
  second, and the first notes, heard from sockets 1 and 2. The table at the end has the
  figures. Steps 7 and 9–14 are still to run.
- **macOS talks to the unit through IOKit directly**, not libusb: libusb's interface
  claim panicked the kernel (below). libusb 1.0.30 stays for Linux and Windows, where the
  4U has run since (DESIGN §2.1's test tables).
- **Evidence for the protocol**: a single vendor lineage (every implementation found
  descends from the vendor's client library) plus one third-party USB capture of ACID64
  driving a real 4U, which agrees with it, and now our own runs. What the status words
  mean was measured and differs from what we first assumed ("Status, as measured").
- **Music plays correctly (2026-10-10, runs 13–17)**: `tools/hardsid_play` played
  several tunes on sockets 1 and 2, digi tunes at 11,700 writes a second included. The
  user's first listen, on a small speaker: sounded good. "Correct playback: what we
  found" below is the reference for it.
- **The status bar's HardSID item and the quick SID switch (#333, 2026-10-11)** are
  built and tested against the simulated unit only; "The status bar and the SID switch"
  below has what to try.
- **"Play on" as buttons on the entry's row, and the defaults per kind of tune (#334,
  2026-10-11)** are built and tested against the simulated unit only; "Play on in the
  row, and the defaults" below has what to try.
- **Not run on the unit yet**: shapes B and vendor, the fill limit (`fill`), the clock
  over 10 minutes with writes, the `gap` test (is a close second write lost?), an
  unplug, sockets 3 and 4 (the 8580), a direct connection without the hub.
- Implemented so far: the wire codec (`src/hardsid/protocol.*`), the USB transports
  (`transport_iokit.cpp` on macOS, `transport_libusb.cpp` elsewhere), the device logic
  (`device.*`), the silence and reset sequences, the clock adapter and the write
  conversion (`src/core/sidout/`), the write tee (`src/core/engines/write_tee.cpp`),
  the probe (`tools/hardsid_probe/`) and the command-line player
  (`tools/hardsid_play/`), the stream and the player's side of it, the scheduler, the
  settings group `usbSid.devices`, the SID-out service with its HardSID provider, and
  the app's lifecycle (start, play, stop, silent quit), the Output tab's rows and editor
  (#309), the transport (#310), and the pitch option, the clock offset and its
  measurement in the editor (#311), the null audio device (#297), and the failures
  (#312).
- **Failures (#312, 2026-10-11): built and tested without the unit.** A lost unit
  (unplugged, not responding, taken) gets a status bar notice and pauses the player
  when nothing else is audible; a unit another program had is picked up when it lets go
  (macOS); the unit is silenced and closed before the computer sleeps and opened again
  after; App Nap and idle sleep are held off while it plays. Tested by doctest against
  the simulated unit and a mocked transport. The unit was in use by another flipSID for
  the whole task, and no real sleep was tried. "What to try for #312" below is the
  list.
- **No audio device (#297, 2026-10-11): built; tried with the unit under load on Linux
  (2026-11-09) and macOS (2026-11-11), "Play through this computer" off (DESIGN §2.1).**
  On macOS the null device's thread takes a time-constraint policy (10/2 ms, #427): at
  the default QoS it went stale under load. When no audio
  device opens (or it is lost twice in a row) while a HardSID entry is ticked, flipSID
  opens a null audio device: the computer is silent, the player keeps its time and the
  unit plays on. The status bar says "No audio device" and the Output panel has Try
  again; flipSID goes back to a real device by itself when the system's list of audio
  devices gains one. Tested by doctest and by the `nulldevice:on` / `nulldevice:once` /
  `nulldevice:off` debug actions with a working audio device and no entry ticked:
  30,310 ms of playback in 30,313 ms. The null device's callbacks come 10–15 ms apart
  (Core Audio: every 10.0 ms), so the clock the scheduler follows wobbles by −10 to
  +5 ms; what that does on the unit is step 20 of the checklist, not run.
- **Pitch and clock offset (#311, 2026-10-11): built and tested against the simulated
  unit only.** The unit was in use by another flipSID for the whole task, so the
  editor's Measure has never run on the 4U and the pitch option was never heard. "What
  to check for #311" below is the list.
- **The app's path ran on the unit** (2026-10-11, bring-up log run 18): 24 tune starts
  in 3 minutes, 91,667 writes, no late write, underrun, timeout or lost record. Not yet
  covered there: quit and untick, a tune played to its end, long play, replug.
- **The transport works in the app (#310, 2026-10-11, runs 21 and 22)**: pause, resume,
  seek, subtune and tune changes, the song end, switching the emulation engine mid-tune,
  and 2SID tunes on sockets 1 and 2, one at 23,000 writes a second. Run by debug
  actions in a Debug build with the speaker off: **the log says each works; nobody has
  heard them yet**. "What to listen for" below is the list for the first listen.

## Setup

| Platform | Needed | Verified |
|---|---|---|
| macOS | Nothing: a vendor-class device and an unsandboxed app | Yes, on macOS 26.6.2 (arm64), on a USB-C hub. macOS leaves a cold unit unconfigured; the driver sets configuration 1 once, and it stays set after the close (runs 2 and 3) |
| Linux | A udev rule for `6581:8580`, `8581` and `8582` with `uaccess`: `assets/dist/linux/70-hardsid.rules`, shipped in the package; the app's **Help > HardSID USB Setup...** (#419) has the commands | Yes, on Garuda (Arch Linux, PipeWire 1.6.8), 2026-10-26: the 4U opened and played. Its slowdown there was the machine's USB bus: a USB sound card on the same root hub lost its bandwidth once the 4U was plugged in (`Not enough bandwidth for altsetting` in the kernel log), its stream kept moving, and the stalls starved the 4U's feed (#421). The 4U declares two isochronous endpoints it doesn't use (0x04 OUT 512 bytes/ms, 0x83 IN 64 bytes/ms) in its only setting, so the controller reserves that bandwidth from plug-in. The remedy that worked: the sound card behind a USB 2.0 hub (its own transaction translator), the 4U on the root port: 115 s with the queue at ~100 ms and no underrun |
| Windows | Remove the vendor driver, reboot, bind WinUSB with Zadig, once for each model plugged in (4U, UPlay and Uno are three entries in Zadig) | Yes, on Windows 11: the 4U opens and plays with WinUSB bound by Zadig (from 2026-10-27; confirmed by the user, 2026-11-10). The unit's owner reports ACID64 working this way too |

The unit has its own 12 V supply: it keeps its registers, and may keep sounding, when
the USB cable is out or the computer sleeps. `hardsid_probe silence` is the remedy by
hand; the power switch is the last resort.

## HardSID UPlay and Uno (#304): untested

Built on 2026-10-26 from the reference code alone (JSIDPlay2's `hardsid.js`); nobody has
run it on a unit. DESIGN §7.3 "The UPlay and the Uno as built" has the protocol.

- **UPlay**: two sockets, but a relay connects one at a time, so 2SID and 3SID tunes are
  skipped with a notice. Moving to the other socket switches the relay: about 250 ms,
  and it power-cycles and resets that chip.
- **Uno**: one socket; its chip has no power until flipSID switches it on at the open,
  and it is switched off again at the close.
- Each is its own kind of entry: Output tab, **Add device... > HardSID UPlay (USB)...**
  or **HardSID Uno (USB)...**. An entry finds only a unit of its own model.

### For a tester with a UPlay or a Uno

Keep the volume low at first. Report what you hear and the log
(`logs/flipsid.log` in the settings directory) to the author.

1. Windows only: bind WinUSB to the unit with Zadig (Setup above). Linux: the udev
   rule.
2. `hardsid_probe list`: the unit, its USB id (6581:8581 or 6581:8582) and its port.
3. `hardsid_probe status`, then `hardsid_probe mode`: the status reads, mode 0x0081.
4. `hardsid_probe power`: the chip switched on for 2 s, then off. Any pop or hum?
5. A UPlay: `hardsid_probe relay --socket 1`, then `--socket 2`: the relay clicks.
6. `hardsid_probe note --socket 1` (and `--socket 2` on a UPlay): one clean note, then
   silence. On a UPlay the note must come from the SID named.
7. In flipSID: add the entry, set the socket's chip, Test it, tick it and play a 1SID
   tune. On a UPlay, change "Play on" between the two sockets between tunes.
8. A 2SID tune: it is skipped, and the status bar says why.

## Protocol inventory, as implemented

| Item | Value | Code | Evidence |
|---|---|---|---|
| Identity | VID 0x6581; PID 0x8580 (4U), 0x8581 (UPlay), 0x8582 (Uno) | `protocol.h`, `modelOf()`, `productName()` | Vendor code, the driver's `.inf` |
| Endpoints | Bulk OUT 0x02, bulk IN 0x81, 64-byte packets; interface 0, configuration 1 | `protocol.h` | Vendor code and capture |
| Word | 2 bytes: data, then command | `PackageEncoder` | Both |
| SID write | `command = (socket << 5) \| reg`, socket 0–3, reg `$00`–`$18` | `writeCommand()` | Both |
| Delay | `n EE` (n cycles), `hi EF` (hi × 256); a pair for other values; above 65,535 `FF EF` words first | `PackageEncoder` | Vendor code |
| Delay floor | No `EE` word under 4 cycles; the padding is repaid from later delays | `PackageEncoder` | Ours, from the vendor's notes |
| Write floor | A write's whole delay is 6 cycles or more; 1–5 go out as 6 and are repaid | `PackageEncoder`, `ClockAdapter` (`minWriteGap`) | Measured, runs 14–16 |
| Package | 512 bytes, one slot of the unit's 16-slot ring; a hi/lo pair never straddles two | `PackageEncoder` | Both |
| Shape A | Up to 254 words, `FF FF`, zeros (the default) | `PackageShape::A` | Ours |
| Shape B | Exactly 256 words, no `FF FF` | `PackageShape::B` | Ours |
| Vendor shape | Full packages of 256 words, four to a 2,048-byte transfer; `FF FF` only in a flushed, part-filled one, which goes out as a shorter transfer (512–1,536 bytes, no padding) | `PackageShape::Stream`, `HardSidDevice` | Vendor code; the short flush transfer is ours |
| Mode block | `FF FF 01 00` + zeros, skipped when `(sysMode & 0x0F) == 1`; then poll for `sysMode == 0x0081`, 500 ms | `modeBlock()`, `ensureMode()` | Both; measured: 0x0081 read 3.2 ms after the block (run 5) |
| Abort block | `FF FF FF FF` + zeros, only when `pkgCount != 0`; then poll `pkgCount` to 0, 500 ms | `abortBlock()`, `abort()` | Both; measured: 0xFFFF at once, 0 after 6–12 ms, mode still 0x0081 (runs 8, 10) |
| Status | 64 bytes, little-endian: 0x18 `pkgCount`, 0x1A `playCursor`, 0x1C `circBuffCursor`, 0x1E `sysMode`. All 64 bytes are kept raw | `parseStatus()` | Both; meanings measured, see below |
| Packages in the unit | `((circ − play) & 0x1FFF) / 0x200`, the executing one included | `packagesInUnit()` | Measured (run 7) |
| Fill rule | Send `n` packages only while packages in the unit + `n` ≤ 8, and never while `pkgCount` reads 0xFFFF | `mayTakePackages()`, `maxPendingPackages` | Ours, on the measured cursors |
| Timeouts | 250 ms a transfer, 500 ms a poll loop, 2 ms between polls | `protocol.h`, `device.h` | Ours |

### Status, as measured

From runs 3–10 on the user's unit. Nothing here comes from the vendor code, which only
has the offsets.

| Word | Meaning | Seen |
|---|---|---|
| `pkgCount` (0x18) | A **running count of packages received** since the last abort or mode block. It never goes down by itself: an idle unit read 8, 12 and 1,000. After an abort block it reads 0xFFFF at once, then 0 | Runs 6–10 |
| `playCursor` (0x1A) | The slot of the package that is **executing, or that was executed last**. It stays on the last slot when the unit runs empty | Run 7: one step of 0x200 per 250 ms package, then at rest |
| `circBuffCursor` (0x1C) | Where the next package lands. It moves 0x200 as soon as a package is received; 0x3E00 wraps to 0x2000 | Runs 7, 9, 10 |
| `sysMode` (0x1E) | 0x0000 cold, 0x0081 after the mode block. An abort leaves it at 0x0081 | Runs 3, 5, 8 |
| 0x12, 0x16 | 0x2000 and 0x07D0 in every block. Meaning unknown | All runs |
| 0x20–0x3F | Fit the first 32 bytes of the ring's first slot (0x2000) in every dump: 0xFF on a cold unit and after an abort; `FF FF 01 00` + zeros after the mode block on a cold unit; else the head of the package that landed at 0x2000 last (run 7's packages landed elsewhere and left it unchanged). **Inferred from seven dumps, not tested on purpose** | Runs 3–10 |

- **Counting**: a cold unit reads both cursors 0x2000 (0 in the unit). A unit that ever
  received anything reads **1 when idle**, for good. So 1 means "one executing, or none":
  only time tells those apart, and the driver uses its reckoning for that.
- **The two blocks**: after the mode block on a cold unit, `play` read 0x3E00 with `circ`
  still 0x2000 (one in the unit). The abort block takes the slot at `circ`: while
  `pkgCount` reads 0xFFFF the cursors are as they were, then `play` is on that slot and
  `circ` one further. A warm unit getting a mode block wasn't seen.
- **A status read is live**: a read right after a send shows `circ` moved.
- **Times**: a 512-byte OUT takes 3–4 ms and a status read about 1 ms, on the hub.
- **Unverified, one observation**: in run 9 the play cursor left the first package after
  an abort (one 5,000-cycle delay) within 1.2 ms. The next package took its 5 ms. Either
  the first delay after an abort doesn't count or it was cut short; item 10 of DESIGN's
  list. The open sequence's reset starts with an 8-cycle gap, so it loses nothing by it.

## Trying it in the app

The unit is added and switched on in the Output tab (#309; run on the unit by debug
actions on 2026-10-11, run 20, not yet by hand). Checklist step 15; use a Release build (a Debug
build's slow rendering can itself cause underruns). Have the power switch within reach
and the speaker's gain low. Only one program can have the unit: no `hardsid_probe` or
`hardsid_play` beside it, and no second flipSID with a ticked entry.

1. Output tab, "Output devices", **Add device... > HardSID 4U (USB)...**. Give it a name
   and set each socket's chip as cabled (here the speaker is on the jack of sockets 1
   and 2: 6581, 6581, Not used, Not used). Each SID can have a name of its own. **Add**.
   The new row isn't ticked, so nothing has touched the unit yet.
2. The row's **Test**: opens the unit, reads its status and closes it. No sound. The row
   then reads "Test: the unit answers." and its facts line shows the USB location.
3. **Edit**, then a socket's **Test**: about a second of one note (A4, a sawtooth) from
   that socket, then silence. Off while a tune plays.
4. Tick the row. It reads Opening, then Ready. Play a mono PAL 6581 tune: Playing, the
   plan (`SID 1 (6581) on socket 1`) and the health line with the same figures as the
   log. Follow the log too (`scripts/watch-logs.sh`, or `logs/flipsid.log` in the
   settings directory).
5. Untick the row to let go of the unit (silence, close). Remove asks first.

A Debug build also has the debug actions `usbsid:on`, `usbsid:off`, `usbsid:check` (the
first entry's Test), `usbsid:test:<n>` (a tone on its socket n), `usbsid:new` and
`usbsid:edit`; for #311 `usbsid:pitch:raw`, `usbsid:pitch:corrected`, `usbsid:ppm:<n>`,
`usbsid:measure` (or `usbsid:measure:<seconds>`), `usbsid:cancel` and `usbsid:use`, all on
the first entry; for #333 `usbsid:playon:<n>` (its "Play on": 0 automatic, 1 to 4 a
socket) and `usbsid:menu` (the status bar's menu); for #334
`usbsid:default:<kind>:<sockets>` (a default: `usbsid:default:6581:3`,
`usbsid:default:2sid8580:4+1`, `usbsid:default:8580:auto`); and for the transport `play`, `pause`, `stop`, `next`, `previous`,
`seek:<ms>`, `subtune:<n>`, `engine` (the next engine), `ab` (Compare) and `clock`.

**By hand, as a fallback.** Quit flipSID and open `settings.json` in the settings
directory: `~/Library/Application Support/flipSID/` on macOS (`%APPDATA%\flipSID\` on
Windows, `~/.local/share/flipSID/` on Linux). Add this group at the top level, or replace
its empty `"usbSid": {"devices": []}`:

```json
"usbSid": {
  "devices": [
    {
      "id": "hardsid1",
      "kind": "hardsid4u",
      "name": "HardSID 4U",
      "active": true,
      "port": "",
      "sockets": ["6581", "6581", "none", "none"],
      "playOn": "auto",
      "defaults": {"6581": [], "2sid6581": [], "3sid6581": [],
                   "8580": [], "2sid8580": [], "3sid8580": []},
      "pitch": "corrected",
      "clockPpm": 0
    }
  ]
}
```

`id` is any text no other device has. `sockets` is what sockets 1–4 hold: `"6581"`,
`"8580"` or `"none"` (empty or not cabled: never written to). The Output tab writes a
socket whose SID has a name or an id as `{"id": "1a2b3c4d", "name": "R4AR 3789", "chip":
"6581"}`; both forms are read, but a build from before #309 reads such an object as
`"none"`. `port` empty takes the first 4U found. `pitch` is `"corrected"` or `"raw"`.
`defaults` (#334, below) can be left out: each kind of tune lists the SIDs it plays on
by their ids, `[]` for the automatic choice; by hand `"#4"` names the SID in socket 4.
`clockPpm` (−2000 to 2000) is the unit's clock against 1 MHz. `"active": false` leaves
the unit alone. To switch it off this way: quit, set `"active": false`, start again.

What happens, with the log's lines (all start with `sid out:`):

| When | The app | Log |
|---|---|---|
| Start with a ticked entry (after the audio device opened), or the row is ticked | Starts the service thread and the USB host, reads the device list, opens the unit (configuration, claim, mode block, abort, reset of the set sockets) | `starting the service`, `opening`, `opened HardSID 4U, USB ... : sockets 1 2 - - reset, clock ... Hz, pitch corrected`, `ready` |
| The row's Test | A status read; on an unticked entry an open with no socket, the read and a close | `test of ...: a status read`, `test passed (HardSID 4U, USB ...)` or `test failed: ...` |
| A socket's Test | Lets go of an open unit, opens it with that socket, the note, the silence, close; a ticked entry's unit is opened again | `test of ...: a tone on socket N`, `test passed (...)` |
| No unit plugged in | Waits for it; opens it when it arrives | `not connected` |
| A tune starts | The chips are reset while it loads; it plays 30 ms behind the emulation, with 100 ms queued | `tune N: 985248.611 Hz, SID 1 (6581) on socket 1`, `playing`, `scheduler ... -> playing` |
| While it plays | A line every 5 s | `playing: 999718.4 device cycles/s over 25 s; queue 98 ms, drift ..., trim ...; writes ..., late 0, underruns 0, ...; worst wake 1.1 ms late, clock 11.7 ms old` (the service thread's latest wake and the oldest the clock got: over 50 ms holds the unit) |
| Late writes, underruns, overflows, timeouts | A warning, once a second at most | `since the last such line: late writes +N (total), underruns +N (total), ...; since the last playing line, worst wake N ms late, clock N ms old` |
| Stop, a song end, the next tune | Silence (the gate bits, 40 ms, then the registers); a reset before the next start | `ready`, `scheduler playing -> held` (or `-> ended`) |
| Pause | Abort and silence within about 15 ms; `$18` is left as it is | `ready`, `scheduler playing -> held` |
| Resume | The registers are written back (control registers last) and the tune goes on. Sounding notes restart from their attack: the chip can't be put back into the middle of an envelope. A few late writes are normal here | `playing`, `scheduler held -> playing` |
| Seek | Silence at once; nothing is sent while the emulation runs forward to the target (about 20–30 times real time in an optimised build, so a minute of music takes 2–3 s); then the registers of the target and the tune from there. No reset | `scheduler playing -> idle`, `tune N: ...`, `scheduler held -> playing` |
| A song end | The tune up to its end, then the silence: a hard stop, no fade | `scheduler playing -> ending` |
| The engine or a profile changed mid-tune | Same chip model and clock: the unit plays on untouched. Another model or clock: about 40 ms of silence, the sockets are chosen again and the registers written to them | nothing; or `scheduler playing -> starting`, `-> playing` |
| A 2SID tune | Each SID on a socket of its own: the first installed SIDs of the tune's model, on any socket. Too few of that model: as many as there are on it, the rest on the other model with a warning on the row and in the status bar. A mixed tune (`MUSICIANS/L/Lft/Machine_Yearning_2SID.sid`, 6581 + 8580) gets each SID's own model: sockets 1+4 on a 6581, 6581, 6581, 8580 unit | `tune N: ..., SID 1 (6581) on socket 1, SID 2 (6581) on socket 2`; `... (other model)` and a `WARN` line |
| The row is ticked while a tune plays | The tune joins where it is heard, within about 60 ms | `tune N: ...`, `scheduler ... -> playing` |
| Unplugged | Not connected, with a notice in the status bar. The tune plays on if this computer (or an Ultimate) plays it too; otherwise it is paused. Plugged in again: the open sequence, the tune joins where it is, and a tune that was paused for it plays on | `the unit was unplugged`, `not connected`, `the unit is gone and nothing else is audible: pausing`, `opening`, ..., `the unit is back: playing on` |
| The unit stops answering | Failed, with the same notice and pause rule. Reopened after 250 ms, 1 s and 4 s, then only after a re-plug, at the next tune start, by the row's Test or by unticking and ticking | `lost the unit: ...`, `failed: not responding: switch the HardSID off and on` |
| Another program has it | In use, naming it on macOS, where it is also picked up within about 2 s of the other program letting go. Elsewhere: tried again at the next tune start, by Test, or by unticking and ticking | `in use: in use by flipSID (pid 71004)`, or `in use: another program has the unit`; `the unit was let go of` |
| The computer sleeps | The unit is silenced and closed before the sleep, and opened again after the wake; the tune joins where it is | `the computer is going to sleep: letting go of ...`, `before the sleep: the unit is silent and closed (45 ms)`, `the computer woke`, `opening`, ... |
| A tune plays on the unit | The app holds off App Nap and idle sleep | `holding off App Nap and idle sleep while the unit plays` |
| Quit | Abort, silence on all four sockets with `$18 = 0`, the wait for the queue (about 45 ms), close | `quitting (...)`, `closed ..., every socket silent with $18 = 0 (45 ms)` |

If the last line reads `closed ... WITHOUT a confirmed silence`, or a note still sounds
after a crash: `hardsid_probe silence`, or the power switch.

Pass for step 15: the tune plays; after 30 s the `device cycles/s` figure is within
0.1 % of the unit's clock; `underruns 0`; late writes only in a tune's first moment;
stop and quit are silent.

Limits of this first version: one unit; "Play through this
computer" on gives the emulation 30 ms ahead of the unit; volume and mute don't reach
the unit. With an Ultimate device ticked too, pause and seek are off, as the Ultimate
needs.

### What to listen for (#310, checklist steps 17 and 18)

Runs 21 and 22 had the speaker off, so all of this is still unheard. With "Play through
this computer" on, the emulation is the reference, 30 ms ahead of the unit.

| Do | Listen for |
|---|---|
| Pause, on a held note and on a loud passage | Silence at once, with no click or thump beyond a short release; no hiss or leaking tone while paused (a 6581 may hiss: `$18` keeps the tune's volume) |
| Resume | The tune goes on where the emulation does. Held notes start again from their attack: expected. Wrong would be a stuck note, a missing voice, a filter left open or shut, or a burst of noise (on a digi tune a burst of about 4 ms is known, see DESIGN §7.3 "The transport as built") |
| Seek forward and back, also by dragging | Silence while it seeks, then the right place in the tune, in step with the emulation; no leftover note from before the seek |
| Next and previous subtune, the next tune of a playlist, Stop | A clean cut and a clean start; nothing of the old tune sounds into the new one; silence after Stop |
| Let a tune run to its end | A hard stop together with the emulation's end (the unit runs 30 ms behind and loses that last bit), no fade, no stuck note |
| Change the engine in the Engine panel mid-tune (same chip) | Nothing at all from the unit: no gap, no restarted note |
| Compare with a profile of the other chip model | A gap of about 40 ms, then the tune from the other socket (or the same one, with the warning, when that model isn't installed) |
| A 2SID 6581 tune (`MUSICIANS/M/Mahoney/Stereophonik_6581_2SID.sid` is a hard one: digis on both chips) | Both chips, in step with each other and with the emulation; on the dry jack SID 1 on one side and SID 2 on the other |
| A 2SID 8580 tune (`MUSICIANS/J/Jammer/Two_Times_Better_2SID.sid`) with only 6581s set | It plays on the two 6581s, and the status bar and the row say so |
| Tick the row while a tune plays | The unit joins within a moment, in step |

### The status bar and the SID switch (#333)

Built on 2026-10-11 and **not run on the unit**: the tests use the simulated unit. With
the entry ticked the status bar has an item for it, after the emulation's profile:
`6581 on 4U socket 1` while a tune plays on the unit, and nothing otherwise (the
Output panel's row has the state). A click on it opens **Play on**: Automatic, and one row per
socket that has a chip. Since #334 the entry's row has the same as buttons (below),
and the editor's Play on combo is gone. Set all the
sockets that are cabled first (with the plug on the jack of sockets 1 and 2 that is
two 6581s; the 8580 needs the other jack, or the mixed output).

| Do | Expect | Check |
|---|---|---|
| Tick the entry, play a mono 6581 tune | The item reads `6581 on <name> socket 1`, with the SID's name in brackets if it has one; no chip, clock, engine or `48 kHz` after the profile's name | The tooltip lists the SID, and the profile's tooltip has what left the bar |
| Click the item, choose **Socket 2** while the tune plays | A gap of 40 to 60 ms (not measured yet), then the tune from socket 2, notes from their attack, in step with the emulation. The item reads `socket 2`. Log: `play on socket 2`, a new `tune` line with `(play on)`, `playing` again | **By ear**: does socket 1 click when it is left (its `$18` goes to 0, a volume step on a 6581), and is it silent afterwards? Is the gap short enough to compare two chips? The log's time from `new settings` to `playing` is the gap |
| Switch back and forth a few times, quickly | Each switch as the first; no stuck note on either socket, no late writes or underruns in the health line | `late` and `underruns` in the row's health line stay as they were |
| Choose the socket that plays already | Nothing: no gap, no restarted note, `aborts` in the health line unchanged | |
| Choose **Automatic** | Back to the socket of the tune's model | |
| With the 8580 heard: play a 6581 tune and choose the 8580's socket | It plays on the 8580, the item says `8580 on ...` in the normal colour (the choice is yours), and the tooltip says the tune's chip is the 6581 | No 30 s warning notice |
| A 2SID tune with Play on set | SID 1 on the chosen socket, SID 2 on the lowest other socket of its model: `6581 on <name> sockets 2+1` | |
| Pause, seek, next tune, quit and start again with Play on set | The socket stays; `settings.json` has `"playOn": 2` | |
| Untick the entry | The item goes away; with "Play through this computer" off too the bar reads `No output active` while a tune is loaded | |
| Unplug the unit while it is ticked | The item goes away, and the #312 notice shows | |

Also new, and worth a listen: a socket the tune leaves for any reason (Play on, a
Compare with a profile of the other model, the next tune being the other model) now
gets `$18 = 0` behind its silence. Before, it kept the tune's volume. If the click of
that step on a 6581 is worse than the idle chip's hiss, say so: it is one line to take
out (`Scheduler::muteUnplayedSockets()`).

### Play on in the row, and the defaults (#334)

Built on 2026-10-11 and **not run on the unit**: the tests use the simulated unit.

**Play on** is on the entry's row in the Output tab now, as its last line (under Edit,
Test and Remove):
`Auto`, then a button per socket that has a chip (`[1] 6581` ... `[4] 8580`). The one
that is set looks held down. A press applies at once, ticked or not, playing or not.
With the row selected (click it) the keys `0` to `4` do the same. The status bar's menu
still works.

**Defaults** are in the row's **Edit**, in the section at the bottom (click "Defaults"
to open it). They say which SIDs a tune plays on while Play on is `Auto`:

| Row | Pick |
|---|---|
| 6581 tunes, 8580 tunes | One SID |
| 2SID 6581 tunes, 2SID 8580 tunes | SID 1 and SID 2 |
| 3SID 6581 tunes, 3SID 8580 tunes | SID 1, SID 2 and SID 3 |

Leave a row on `Auto` for the automatic choice (each SID on the lowest free socket of
its own model). A row counts only when every one of its SIDs is picked. A SID of the
other model is allowed; the editor says so in yellow. **Save** applies them, mid-tune
too.

To set up the unit as fitted (6581, 6581, 6581, 8580), all four sockets cabled or the
mixed output used: set the four sockets, name the SIDs if you like, Save. Then, for
example, Edit again and set "6581 tunes" to the 6581 you like best and "2SID 8580
tunes" to socket 4 and a 6581.

| Do | Expect | Check |
|---|---|---|
| Look at the row | `Play on` with `Auto` held down and four buttons; each button's tooltip starts with the SID's name | In a narrow panel the buttons wrap to a second line |
| Tick the entry, play a mono 6581 tune, press `[2] 6581`, `[3] 6581`, `[4] 8580`, `Auto` in turn | As #333's menu: a short gap, the tune from that socket, the status bar's item follows; the pressed button is the one held down | **By ear**: the same gap and click as from the menu |
| Press the button that is held down | Nothing | |
| Untick the entry and press a button | The button is held down; nothing touches the unit | `settings.json` has the `playOn` |
| Select the row and press `2`, then `0` | Socket 2, then Auto | |
| Edit, Defaults: "6581 tunes" on socket 3, Save, while a 6581 tune plays with Play on `Auto` | The tune moves to socket 3 at once. The status bar reads `6581 on <name> socket 3` in the normal colour; its tooltip ends `(your default)` | Log: `defaults: 6581 on socket 3`, `new settings ... other defaults`, a `tune` line with `(default)` |
| "6581 tunes" on socket 4 (the 8580) | The editor says "6581 tunes: socket 4 holds an 8580." in yellow. The tune plays on the 8580, the item in the normal colour, the tooltip "your default; the tune's chip is the 6581" | No 30 s warning notice |
| Play an 8580 tune, then a 6581 tune again | Each kind on its own default, or on the automatic socket where it has none | |
| "2SID 8580 tunes" on socket 4 and socket 1; play a 2SID 8580 tune | `8580 + 6581 on <name> sockets 4+1`, normal colour (without the default it is the same sockets with a warning) | |
| The same tune, press `[2] 6581` | SID 1 on socket 2, SID 2 on socket 1 (the default's other SID): `sockets 2+1` | |
| A 2SID row with only SID 1 picked | The editor and the row say "SID 2 has no choice yet, so the automatic choice plays." | |
| Set a socket that a default uses to Not used, Save | The row says "...isn't fitted any more, so the automatic choice plays."; Edit shows `Not fitted` in that combo. Set the socket back: the default is back | |
| A tune with a 6581 and an 8580 | The automatic plan: no default applies | |
| Quit and start again | Play on and the defaults are as they were | `settings.json`: `"defaults": {"6581": ["..."], ...}` with the SIDs' ids |

### Pitch and the clock offset (#311)

In the entry's editor (**Edit** on its row):

- **Pitch**. *Corrected* (the default): the notes are rescaled for the unit's 1 MHz
  chips, so a tune sounds at the pitch it has on a C64. *Raw registers*: the tune's own
  values go out untouched; a PAL tune is then 1.5 % sharp (26 cents, a quarter of a
  semitone), an NTSC tune 2.2 % flat (39 cents). The tempo is right either way.
- **Clock offset**, in ppm against 1 MHz, −2000 to 2000. Type it, or press **Measure**.
- **Measure** takes 3 minutes and is silent: the unit only gets delays, and no SID
  register is written. It is off while a tune plays on the unit (stop or pause first)
  and for an entry that isn't saved yet. While it runs the unit plays nothing, the
  button reads Cancel, and the progress shows under the fields with the figure so far.
- **The result**: `Measured -46 ppm against 1 MHz, good to 18 ppm`. "Good to" is a worst
  case from how exactly each package boundary could be timed, not a typical error. With
  a bound of 50 ppm or better a **Use -46 ppm** button fills the field; **Save** stores
  it. A rougher result (a short run, or the computer fell behind) is shown and not
  offered: measure again.
- A changed pitch or offset applies as soon as it is saved. A playing tune goes silent
  for a moment and its notes start again from their attack.

Does the offset matter? Hardly: 100 ppm is 0.17 cents, and while a tune plays the
scheduler follows the unit's pace whatever the setting. It keeps those corrections
small. 0 is a fine value for this unit (−46 ppm, run 19).

| When | Log (`sid out:`) |
|---|---|
| Measure | `clock calibration of 4U 6581: delays only, no SID register is written` |
| Every 30 s | `calibrating: 60 of 180 s, -46.2 ppm, good to 53.1 ppm so far` |
| Done | `clock calibration: 999954.0 device cycles per host second, -46.0 ppm against 1 MHz, good to 18.2 ppm (179925000 cycles in 179.933 s; 12000 packages, the unit ran empty 0 times)`, then `test passed (...)`. The figures here are made up: no run on the unit yet |
| Cancelled | `clock calibration cancelled after 42 of 180 s`, `test failed: cancelled` |
| A tune plays | `test failed: a tune is playing: stop it first` |
| Pitch or offset saved | `4U 6581: pitch raw registers, clock offset -46 ppm`, then `new settings for 4U 6581: clock 999954.000 Hz, pitch raw` when that entry has the unit |

### What to check for #311 (checklist step 16)

Nothing of this ran on the unit. In order, the first two by the log alone:

| Do | Expect |
|---|---|
| Edit, **Measure**, with the entry unticked and nothing else using the unit | 3 minutes; a figure near −46 ppm (run 19) with "good to" around 20 ppm; the log's `ran empty 0 times`; a row Test passes afterwards, and a tune then plays as before. If the figure is nearer −75, the probe's `drift` reads one package fast (DESIGN §7.3, "Pitch and calibration as built") |
| Measure again | The two figures differ by less than the sum of their bounds. If not, the bound is wrong: note both lines of the log |
| Cancel a run after 10 s; quit during another | `cancelled`, the unit closed at once; a row Test passes afterwards |
| Measure with the entry ticked and a tune paused; with a tune playing | Paused: it runs, and Play then goes on. Playing: refused |
| **By ear**, "Play through this computer" on, a PAL tune with long steady notes: Pitch *Corrected* | The unit and the emulation sound as one pitch: no beat, or a slow one (under 1 Hz at A4). They are 30 ms apart, so a slight doubling is normal |
| The same, Pitch *Raw registers* (Save while it plays) | After a short silence the unit is plainly sharp of the emulation: a fast beat, about 6.6 Hz at A4 (440 against 446.6 Hz), rougher the higher the note |
| Back to *Corrected* | The beat is gone again. This also checks that the SIDs' clock is the 1 MHz the delays run at |
| An NTSC tune, raw | Flat of the emulation instead, by more (39 cents) |
| Clock offset 1000, then −1000, while a tune plays (corrected) | A slow beat against the emulation, about 0.4 Hz at A4: the pitch is now corrected for a clock the unit doesn't have (1.7 cents). The two should stay in step over a minute, with the 5 s line's `trim` growing by about 1,000 cycles a second as the drift trim takes up the difference (expected from the code, not seen). Set it back afterwards |

### What to try for #312 (checklist steps 20 and 21)

None of this ran on the unit, and no real sleep was tried. Keep the log open
(`sid out:` lines) and the power switch within reach: a note that drones means the
silence didn't get out. Use a Release build for the timing; the three debug actions
need a Debug build.

**Unplug and re-plug** (the USB cable, mid-tune):

- "Play through this computer" on: the status bar says "HardSID unplugged: plug it in
  again, or switch it off if a note still sounds." for 30 s; the row reads Not
  connected; the emulation plays on. Does the unit drone? (Step 14 asked the same.)
- Plug it in: "HardSID connected again."; the unit joins in step with the emulation,
  with one clean start (the log has one `tune N` line and one `-> playing`).
- "Play through this computer" off, and again with no audio device at all (the status
  bar's "No audio device"): the notice ends "Paused: nothing else plays the tune." and
  the player is paused. Plug in: "HardSID connected again: playing on." and it plays.
- Paused by the unplug, then press Play and Pause yourself, then plug in: it must stay
  paused.
- Unplug while paused or stopped: the notice, nothing else.

**The power switch** (off and on mid-tune, the cable left in):

- Either the same as an unplug (the unit leaves the bus), or Failed with "not
  responding: switch the HardSID off and on" and a reopen 250 ms, 1 s and 4 s later.
  Write down which, and whether it plays again by itself.
- After "giving up after 4 tries": the row's Test, unticking and ticking, or starting a
  tune must each bring it back with no restart of flipSID.

**Another program holding the unit**:

- Start a second flipSID with the same entry ticked: its row reads In use, "In use by
  flipSID (pid N)." with the first one's pid, and stays so.
- Untick the entry in the first (or quit it): the second opens the unit within about
  2 s, by itself, and a playing tune joins. The log has `the unit was let go of`.
- If it doesn't: `ioreg -p IOUSB -l -w0 | grep -A12 "HardSID 4U"` right after the
  untick. A `UsbExclusiveOwner` line that is still there is the finding (the pick-up
  rests on that property going away, which wasn't watched).
- A second program can't take the unit from a flipSID that plays (the open is
  exclusive), so the "HardSID lost: in use by ..." notice is not expected here.

**Sleep and wake** (step 21):

- First without a sleep, in a Debug build: `FLIPSID_DEBUG_ACTIONS=usbsid:sleep,usbsid:wake`
  and SIGUSR2 mid-tune. The unit goes silent at once, the row reads Asleep, the log
  says `before the sleep: the unit is silent and closed (N ms)`; the second signal
  opens it and the tune joins.
- Then the real thing, mid-tune, with the speaker on: the Apple menu's Sleep, and the
  lid if it is a laptop. Silent within a moment and for the whole sleep; after the wake
  the tune plays again by itself.
- In the log after the wake: the time in `before the sleep ... (N ms)`; whether the
  unit was found at once or after `not connected` (the system may bring the hub back
  late); an "unplugged" notice here means it took over 5 s.
- A line `this computer stood still for N s` means the sleep notice didn't come: say
  so, with the macOS version.

**The window hidden** (step 20, App Nap):

- A tune of several minutes on the unit, the window hidden (Cmd-H) or fully covered for
  5 minutes; then the same with no audio device (the null device), which is the case
  that matters. Compare `underruns` and `late` in the health line before and after:
  they should not move.
- `pmset -g assertions | grep flipSID` while it plays: a line `PreventUserIdleSystemSleep
  named: "Playing on SID hardware"`; gone a moment after a pause or stop.
- Whether the hold is needed at all wasn't measured, and no setting turns it off. If
  the figures move with it held, that is the finding to report.

**No audio device**: as "The null audio device as built" says (step 20 (d)); new here is
only that an unplug in that state pauses the player.

## Before a live event (#424)

For an evening of tunes from two 4Us in front of an audience (the user's, a weekend after
2026-10-27, on Windows or macOS). What is known to work, what isn't tried, and the run to do
a few days before with both units.

**Known to work** (one 4U): setup on all three systems (Zadig on Windows, the udev rule on
Linux, nothing on macOS); calibration; playback for 18 minutes without a pause, minimized
too, past the point where it used to stop for good (16:22, #423); pause and play; the
messages for a unit with no driver, with no USB bandwidth, or held by another program.

**Not tried yet**: two units at once (#315, part 2: tests only); a playlist of many tunes in
a row for an hour or more; unplugging or switching a unit off mid-tune on Windows. macOS
was tried again on 2026-11-11, under load and with a display's and a USB-C adapter's
plugs (#427, #463; DESIGN §2.1), on an Intel MacBook Pro only (Apple silicon: #465).

### The run before the event

| Step | Do | Expect |
|---|---|---|
| 1 | Plug both 4Us in, each on its **own USB controller** (on a desktop, one on the back ports and one on the front, or each behind its own USB 2.0 hub); headphones or a USB sound card on a third, or behind a hub | Both start. On Windows a unit or a sound card refused for bandwidth says so: on the HardSID's row, or under "No audio device" in the Output panel |
| 2 | **Add device**, once for each unit | Both are offered, each with its USB port ("HardSID 4U, USB 1-8"); each entry keeps its port |
| 3 | Name the SIDs of each unit (Edit), and calibrate each unit (**Measure**, 3 min each) | A figure for each; they differ by unit and by system (one 4U: −17 ppm on Windows, −46 on Linux, the same machine) |
| 4 | Tick both. Set some tunes to the second unit's SIDs (the SID menu on a tune or a playlist entry), or a kind of tune to them (SID Chips' defaults) | The second entry reads "Standing by" until a tune for it starts |
| 5 | Play a playlist that alternates between tunes for each unit, with song lengths, for an hour | Each tune on its unit; a switch takes about 0.1 s at a tune's start; no underruns or late writes in the log after each tune's first moment; no "took nothing" restart |
| 6 | The status bar's SID switch while a tune plays: a socket of the other unit | The tune moves to that unit and stays there |
| 7 | Mid-tune: switch the playing unit off, then on | Not connected, with the notice; the tune joins again when it's back |
| 8 | Quit flipSID while a tune plays | Both units silent |

The log (`%APPDATA%\flipSID\logs\flipsid.log` on Windows,
`~/Library/Application Support/flipSID/logs/flipsid.log` on macOS) has a `sid out: playing:`
line every 5 s: `late` and `underruns` should stay as they were after each tune's start, and
`busy` should grow slowly at most.

### On the night

- Turn off system sleep and the screen saver's lock (flipSID doesn't hold the system awake
  on Windows yet, #361).
- Keep the units on the same ports as in the run before: an entry is its unit by port.
- Play through this computer off, if only the HardSIDs are to be heard: no sound card can
  then hold the units up, and none is refused bandwidth.
- If a unit goes quiet: pause and play first (it aborts and starts the unit's queue again),
  then its power switch.

## Correct playback: what we found

The reference for "why does it play right, and how do we know". Measured on the user's
4U (three 6581s and an 8580, on a USB-C hub, macOS 26.6.2, arm64) on 2026-10-10. Runs
are in `docs/hardsid-bringup-log.md`.

### The chain that works

1. The emulated C64 runs the tune. A tee on the SID builder hands out every register
   write with its C64 cycle (`write_tee.cpp`). The emulation's sound isn't used.
2. `ClockAdapter` turns C64 cycles into the unit's cycles and spaces the writes.
3. `PackageEncoder` packs delays and writes into 512-byte packages, shape A.
4. `HardSidDevice` sends a package only when the unit has room, by its two cursors.
5. The player keeps the emulation about 100 ms ahead of the unit's position.

### Rules, and where each comes from

| Rule | Value | Why | Evidence |
|---|---|---|---|
| The unit's clock | 1,000,000 cycles a second, nominal | Its delays count its own cycles, not the C64's | Runs 9, 14–17 |
| Tempo | Every delay × 1,000,000 / the tune's clock (PAL 985,248.6: × 1.01497) | Else a PAL tune plays 1.5 % fast | Arithmetic; by ear |
| Pitch | Frequency registers × the tune's clock / 1,000,000 (PAL A4: 7493 → 7382) | Else a PAL tune is 26 cents sharp. `--raw` turns it off | Arithmetic; `pitch` by ear is still to do |
| **Write floor** | **A write's whole delay is 6 cycles or more** | The unit runs 4 and 5 as 6. Unaccounted, it falls behind | **Runs 14–16, below** |
| Bare delay floor | 4 cycles | The vendor's notes; exact on the unit | Run 16, variant c |
| Fill | Packages in the unit + 1 ≤ 8, counted as (`circ` − `play`) / 0x200 | `pkgCount` is a running count, not a fill level | Runs 6–9 |
| Package length | 15 ms of the timeline at most, or 254 words | Keeps the queue's granularity small | Runs 13, 17 |
| Lead | 100 ms (5–7 packages in the unit) | Rides out the host's scheduling | Runs 13, 17; see "Host stalls" |
| Pacing | By the unit's position, never by the host's clock alone | The two clocks differ by some hundred ppm | Run 17 |

### The write floor (runs 14–16)

Method: `hardsid_probe drift`, silent. Every package spans 15,000 cycles; the host
time per package is compared with packages of one delay (variant a, mean of five runs
14,991.6 µs, spread 14,985.6–14,997.2).

| Package content | Host time per package | Per write |
|---|---|---|
| 126 × (4-cycle delay + write) | 15,232–15,236 µs | +1.9 µs |
| 126 × (5-cycle delay + write) | 15,107 µs | +0.9 µs |
| 126 × (6, 8, 12, 20, 50 or 100 cycles + write) | 14,991–15,004 µs | 0 |
| (255, 256, 260, 300, 512 or 1,000 cycles + write) | 14,993–14,996 µs | 0 |
| Delay words only, 4–300 cycles (variant c) | 14,988–14,999 µs | 0 |

- **Reading**: delay + write takes max(delay, 6) cycles. It is the whole delay that
  counts: `01 EF 04 EE` + write (260 cycles) is exact.
- **What it did before the fix**: writes the C64 makes 4 or 5 cycles apart (two `STA`s
  in a row) each put the unit 1–2 cycles behind. Run 13 read the unit about 1,090 ppm
  slower than a delay-only run at 521 writes a second. The player followed the unit, so
  nothing broke; the tune just ran that much slow.
- **The fix**: `sidout::minWriteGap` = 6 (the adapter) and `hardsid::minWriteDelay` = 6
  (the encoder's backstop). The cycles added are repaid from the next longer delay.
- **What it doesn't change**: the unit already put such writes 6 cycles apart. A real
  C64 has them 4 apart; the 2 µs difference is not something we expect to hear, and
  it can't be avoided with this unit.
- **Not known**: whether a write sent 4 cycles after another could be *lost*. None was
  noticed. `hardsid_probe gap` is the test.

### What was played

| Tune | Writes a second | Packages a second | Result |
|---|---|---|---|
| Bionic Commando, subtune 6 (Follin) | 520 | 67 | Late 0, underruns 0 (runs 13, 17) |
| Robocop 3 remake (Agemixer) | 910 | 67 | Played by the user |
| Skate or Die intro (Hubbard), digi | 4,560 (peak 7,170) | 67 | Dry run only by us; played by the user |
| Kapla Caves (Mahoney), digi | 11,700 | 93 | 30 s: late 0, underruns 0, 7 in the unit, lead 90–93 ms (run 17) |

- **By ear** (user, small stereo speaker on the dry output of SIDs 1 and 2): several
  tunes sounded good on a first listen. Robocop 3 "might have had some timing/filter
  issues", or it was the speaker; that was before the write-floor fix, which should not
  be audible either way.
- **Not judged yet**: the filter against a known reference. 6581 filters differ from
  chip to chip, so a recording from a real C64 is the comparison, not the emulation.
- **Unit clock**: 999,954 cycles per host second, −46 ppm against 1 MHz, from a
  10-minute `drift` (run 19; good to about ± 66 ppm). The +560 ppm of the 15–30 s runs
  was noise. `clockPpm` stays 0 by default.

### Traps we fell into

| Trap | What happened | Rule |
|---|---|---|
| The USB journal | `FLIPSID_USB_JOURNAL` syncs every line to disk: a package took 15 ms to send and Kapla Caves ran 18 % slow, the unit starving | The journal is for bringing up new USB calls, never for playing |
| Host stalls | Three silent runs read 17–40 % slow, with status reads 60 ms apart; each was exact when repeated | A 60 ms stall is close to an underrun at 100 ms of lead. The lead can't simply grow: 8 packages is the cap, 120 ms of sparse music and 85 ms of a digi. The stalls were in the probe, a normal-priority process; the app's service thread gets a raised priority. If underruns show there, the next step is to test whether the unit takes more than 8 of its 16 slots (#316) |
| The underrun counter | `hardsid_play` counted underruns only after the lead had been reached once, so a host too slow to ever reach it showed 0 | Now also armed once twice the lead's worth of tune was handed over; checked on the unit with the journal on (8 counted in 6 s, clock marked not valid) |
| A short clock reading | 20 s of music gives the unit's clock to ±1,300–1,700 ppm only | Use minutes, or `drift` |
| The probe timing itself | Run 9's "999,284 cycles a second" was the probe's own reckoning | A clock figure must come from cursor steps against host time |
| libusb on macOS | Its interface claim panics the kernel (below) | IOKit only on macOS; no pipe property queries |

### To measure it again

The unit's clock alone: the editor's **Measure** (above), which times each package
boundary by its own two status reads. The probe's `drift` below is for what a write or
a delay word costs.

```sh
P=build/<dir>/tools/hardsid_probe/hardsid_probe
$P drift --variant a --packages 2000                      # the clock, delays only (30 s)
$P drift --variant b --socket 1 --gap 4 --packages 2000   # +1.9 us a write if the floor is real
$P drift --variant b --socket 1 --gap 6 --packages 2000   # as variant a
$P drift --variant c --gap 4 --packages 2000              # delay words alone: as variant a
```

All silent. Compare the "host time per 15000 device cycles" lines; the difference
divided by the writes in a package (printed) is the cost of one. A run that reads many
per cent slow with a "longest gap between two status reads" of tens of ms was a host
stall: repeat it.

## Driver behaviour, as implemented

`HardSidDevice` (in `device.h`) sits on a `UsbTransport`, which has two sides:
`transport_iokit.cpp` on macOS and `transport_libusb.cpp` elsewhere (the only file that
includes `libusb.h`). Where this differs from or adds to DESIGN §7.3 it is marked
**(added)**; DESIGN has the same text.

- **macOS transport**: IOKit's IOUSBLib directly. It never asks IOKit about a pipe (that
  query is what panicked): pipe numbers come from the order of the endpoint descriptors
  (pipe 1 = 0x81, pipe 2 = 0x02). Transfers are asynchronous with kernel timeouts, so a
  timed-out send still reports its byte count. `list` reads IOKit's cached descriptors
  and opens nothing. With `FLIPSID_USB_JOURNAL=<file>` every IOKit call is written and
  synced to that file before it is made (slow: for a crash trail only).

- **Open sequence**: open the unit; read the configuration and set it to 1 only if it
  isn't; claim interface 0; read the status; if the mode needs setting, abort when
  `pkgCount != 0` and then the mode block (the vendor's order: a mode block never goes
  into a queue that isn't empty); abort if `pkgCount != 0`; reset every socket that has a
  chip set (silence, then reset, with `$18 = 0`). The reset is tried again after Busy or
  a lone timeout, for 500 ms. `claim()` alone stops after the claim. Since `pkgCount`
  stays up on an idle unit, nearly every open of a warm unit sends the abort block;
  an idle unit takes it without harm (run 8).
- **Open, on macOS**: a second program's open is refused outright (`Access`). When the
  device's registry entry names an owner (`UsbExclusiveOwner`, read before the open; a
  registry read, nothing goes to the unit), that is "in use by flipSID (pid 71004)", not
  a failure (run 23). With no owner named it stays "the system refused to open the unit".
- **Claim**: `Access` or `Busy` means another program has the unit: "in use", not
  retried. Other errors are tried 3 times, 20 ms apart **(added)**. A kernel driver is
  never detached.
- **Fill rule** (changed 2026-10-10, after run 6 stopped at 8 packages for good):
  before each transfer the status is read; nothing is sent unless packages in the unit
  (by the cursors) + packages in the transfer ≤ 8, or while `pkgCount` reads 0xFFFF. An
  idle unit counts as holding one, and the first package takes that place.
- **Reckoning (added)**: each package sent gets an end time on the host clock as if the
  unit ran at 1 MHz. Two uses:
  - It tells an idle unit from one executing its last package (both read 1 in the
    cursors): `queueEmpty()` is "at most one in the unit, and every package sent has
    ended by the reckoning".
  - A second fill limit (`OpenParams::reckonGuard`, on by default): nothing is sent
    while 8 are pending by that count. The cursors' distance is taken modulo the ring,
    so 16 packages would read as none, and a status that read low for any reason would
    let the ring fill. Writing to a full ring was never tested.
  - **Corrected by the cursors (added 2026-10-10)**: the unit isn't at exactly 1 MHz, so
    over a queue that never empties the end times drift from it (10 minutes at 700 ppm
    are 28 packages of 15 ms). Every status read moves them: later without limit when
    the cursors show the unit behind, earlier by at most 1/128 of the time since the
    read before (2 ms at most) when they show it ahead. Without the first, a slow
    unit's last package read as over while it ran; without the second, the guard held a
    fast unit to the host's clock and it ran empty (both shown by tests, not on the
    unit). The limit keeps the guard: one wrong status moves it by 2 ms at most.
  - The count starts from nothing at every claim: what a unit did while it was closed
    (a power cycle) can't be known, and the open sequence's status and abort say what is
    in it.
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
- **Position**: `position()` is the start of the package the play cursor is on, so it
  steps when the cursor does and is good to one package. The last package of a queue
  counts as executed once the reckoning says it has ended. It never steps back (a status
  between a send and the cursor's move would otherwise take the last executed package
  for a queued one). What another process left in the unit isn't counted.
- **Not in the device**: the "play cursor still for 500 ms" wedge test. The device
  reports `cursorStillUs()`, which counts only while more than one package is in the
  unit (an idle unit's cursor rests for good); the scheduler applies the limit, because
  only it knows how long its packages are.
- `configuration()`, `setConfiguration()` and `claim()` take no timeout: neither libusb
  nor the IOKit calls have one for them.

## The probe

`tools/hardsid_probe` is built with the tests:

```
cmake --preset debug && cmake --build --preset debug --target hardsid_probe
build/debug/tools/hardsid_probe/hardsid_probe --help
```

Safety:

- **`--dry-run`** does no USB I/O at all: a simulated unit (a 16-slot ring at exactly
  1 MHz, on a virtual clock) answers, and the probe prints the bytes it would send. Use
  it to read a command before running it. The simulated unit keeps its status words as
  the real one was measured to (a running `pkgCount`, the play cursor at rest on the
  last slot, the slot the abort and mode blocks take, bytes 0x20–0x3F) and starts cold
  and unconfigured.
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
- **On macOS the probe opens nothing but the HardSID**, and `list` opens nothing at all
  (IOKit's cached descriptors). On Linux and Windows every command starts libusb.
  Don't run a claiming command while another program plays through the unit, unless
  that is the test.
- Sounding commands are short by default (1–10 s); `replug` holds its note until the
  cable is pulled, 60 s at most. `tail` and `drift` are silent and default to the
  checklist's lengths; Ctrl-C ends them with the figures so far.
- `fill` never sends more than 8 packages. No command writes to a full ring. `tail`
  takes no package shorter than 4,000 cycles (250 a second, twice the scheduler's
  fastest), and a busy unit is polled every 2 ms.
- The speaker is on the dry jack of sockets 1 and 2 (two 6581s; found in run 11). The
  8580 in socket 4 and the 6581 in socket 3 need the plug moved to the other jack. Keep
  the gain low the first time.

Global options: `--dry-run`, `--shape a|b|vendor`, `--chips 6581,6581,6581,8580` (for
the texts only; nothing detects a chip), `--port P` (as `list` prints it), `--verbose`.

Output: every transfer with a time stamp; a status as its four named words, and all 64
bytes in hex whenever an unnamed byte changes. A status line also says how many packages
are in the unit by the cursors. `tail` and `drift` time the unit between the first and
the last **move of the play cursor** seen. The end of the last package isn't used: only
the host's reckoning tells it (changed 2026-10-10, see "Run 9's clock figure" below).
Lines that start with **PASS** / **FAIL**
are judged from the status; **LISTEN** is for the ear; **NOTE DOWN** is a figure for the
table below. Exit codes: 0 pass, 1 fail, 2 usage, 3 not silenced, 130 stopped.

### Commands, in checklist order

Steps 0a and 0b (jumpers and capacitors with the unit unpowered; then power without
USB) come first and need no tool. Step 1 is `ioreg -p IOUSB -l`.

| Step | Command | What it does | Expected |
|---|---|---|---|
| 2 | `list` | Prints the descriptors and the port from what the system holds (macOS: IOKit's cache, no device opened). Claims nothing; no string, BOS or MS OS request | 6581:8580, class FF/00/FF, endpoints 0x02 and 0x81 bulk, 0x04 and 0x83 isochronous, bcdDevice 0x0001, full speed |
| 3 | `open --hold 20`, and `open` in a second terminal meanwhile | Configuration and claim only: no mode block, no abort, no SID write | First: PASS, and whether the configuration had to be set. Second: `IN USE` at once (exit 1) |
| 4 | `status` | Two status reads back to back; nothing is sent | `sysMode` 0x0000 (cold) or 0x0081 (warm), at most one package in the unit by the cursors, both reads identical. `pkgCount` may read anything: it is what the unit received since its last abort |
| 5 | `mode` | The mode block unless the mode is 1 already (after an abort block if `pkgCount` isn't 0); poll | 0x0081 within 500 ms; the time is printed |
| 6 | `tail` (5,000-cycle delays, 60 s), then `tail --delay 15000 --seconds 600` | Silent. Packages of one delay, sent by the fill rule | `sysMode` stays 0x0081; device cycles per host second within 0.1 % of 1 MHz; the unit never found idle while sending. If not: power-cycle, `--shape b`, then `--shape vendor` |
| 7 | `fill` | Silent. 8 packages of a 0.5 s delay, a status after each, then the drain | After each send: `circ` one slot on, `play` on the first slot, `pkgCount` one up, 1 to 8 in the unit. PASS when all are executed (one slot left between the cursors) with the mode intact |
| 8 | `note --socket 1`, `note --socket 2`; with the plug moved, 3 and 4 | Reset, a 1 s sawtooth A4, silence. No arming writes | A clean note (a 6581's from 1, 2 and 3, an 8580's from 4), then silence |
| 9 | `pitch --socket 1 --seconds 30`, then with `--fn 7493`, while `audio_probe --frequency 440 --seconds 40` plays | A triangle A4 to beat against the Mac's sine | Fn 7382: a beat slower than 1 Hz. Fn 7493: about 6.6 Hz |
| 10 | `abort --socket 1` | One package: note on, 5 s delay, gate off. Abort after 1 s, two status reads, then the silence | The note stops at about 1 s. `pkgCount` 0 (its time printed), one slot between the cursors (the abort's own), mode 0x0081 |
| 11 | `underrun --socket 1` | A note-on and nothing after it for 2 s, then the silence | The note holds, then stops; the unit reads idle during the hold and takes the silence package: no wedge |
| 12 | `drift`, then `drift --variant b --socket 1` (40,000 packages, 10 min each) | (a) one 15,000-cycle delay a package; (b) 126 × (4-cycle delay + write of 0 to `$02`) plus one delay, 254 words | (a): the clock in ppm, with its sign. ((b) − (a)) host time per package ÷ 126: the cost of a delay and write pair, expected 0 |
| 13 | `gap --socket 1 --seconds 10`; `digi --socket 1 --seconds 10` | Gate on then off 4 cycles later, 10 times a second; then off then on; `digi`: a 1 kHz tone from 8,000 `$18` writes a second | Silence, then a steady tone; a clean tone from `digi`. If not, `gap --gap 8`. On an 8580 the `digi` tone is faint |
| 14 | `replug --socket 1` | A held note; prompts to unplug, then to re-plug; opens the unit again | Gone within 250 ms; the re-plug is seen and reopens. Whether the note drones with the cable out: write it down |
| – | `silence` (or `silence --socket N`) | The open sequence (aborts what is queued), then silence and reset with `$18 = 0` on all four sockets | The chips are silent. Works after a crash and from a cold unit |

What each command settles of DESIGN §7.3's "To verify on the hardware":

| Item | Settled by | State on 2026-10-10 |
|---|---|---|
| 1, 2 (`FF FF`, shape A at rate) | `tail`, and every later command | Answered: an end marker; shape A at 200 packages a second for 5 s, no wedge (run 9). The 60 s and 10 min runs are open |
| 3 (cursor step, `pkgCount`) | `fill` | Answered by runs 6–8: 0x200 a package; a running count |
| 4 (is the status live) | `status`, `fill` | Answered: live (run 7) |
| 5 (underrun) | `underrun` | Open. Silent packages after idle were taken without a wedge (runs 7, 9) |
| 6 (abort) | `abort` | Partly: 6–12 ms to `pkgCount` 0, mode stays 0x0081, harmless on an idle unit (runs 8, 10). Cutting a note with it is open |
| 7 (`SET_CONFIGURATION`) | `open` | Answered for macOS: needed once on a cold unit, sticky after the close (runs 2, 3). Whether setting it again resets the unit is open |
| 8 (no arming writes) | `note` | Answered for 6581s: notes from sockets 1 and 2 with none (run 11). The 8580 is open |
| 9 (1 MHz, ppm) | `drift`, `pitch` | −46 ppm against this Mac's clock over 10 minutes (run 19: 15,000.690 µs per 15,000 cycles, good to about ± 66 ppm). The six 15–30 s runs read about +560 ppm, which was noise. Run 9's 999,284 cycles a second isn't a measurement (below); it only shows the unit isn't more than about 1,800 ppm slow |
| 10 (cost of a delay; first delay after idle) | `drift` a and b | A delay word costs nothing extra (variant c, run 16); a write costs nothing from a 6-cycle delay up. First delay after idle: open. One hint: the first delay after an abort seemed not to count (run 9, above) |
| 11 (4 cycles between writes) | `drift b --gap N` | **6.** Host time per 15,000-cycle package against delays only: gap 4 +1.87 µs a write, 5 +0.91, 6/8/12/20/50/100/255/256/260/300/512/1000 within ±0.1. Bare delay words (variant c) of 4–300 cycles: exact. Whether a write 4 cycles after another is lost: open (`gap`) |
| 12 (start latency) | `note` | Open; a package sent to an idle unit showed as executing in the next status, 1–3 ms later |
| 13 (the 40,000-cycle settle) | `note`, by ear | Open: "a beep" was heard, nothing was judged |
| 14 (drone after an unplug) | `replug` | Open |
| 15 (status bytes 0x12, 0x16, 0x20–0x3F) | Any trace: the hex block is printed when they change | 0x12 and 0x16 constant; 0x20–0x3F inferred, see "Status, as measured" |
| 16 (left and right) | Not on this speaker | Open |
| 17 (full ring) | Not tested, on purpose | Not tested |

## Bring-up results

From the bring-up session (#261); the run numbers are those of
`docs/hardsid-bringup-log.md`. "Unit" is the user's 4U: 6581 in sockets 1–3, 8580 in
socket 4, on a USB-C hub, with the speaker on the jack of sockets 1 and 2. Host: Mac
mini, macOS 26.6.2, arm64.

| Step | Date | Command and options | Result (PASS / FAIL / heard) | Figures written down |
|---|---|---|---|---|
| 0a | | (jumpers, capacitors) | | |
| 0b | | (power, LED) | | |
| 1 | 2026-10-10 | `ioreg -p IOUSB -l` | PASS | 6581:8580, bcdDevice 0x0001, class FF/00/FF, bcdUSB 0x0200, full speed, no serial string, on a USB-C hub (location 0x00120000). macOS leaves the unit unconfigured: no interface is listed |
| 2 | 2026-10-10 | `list` (IOKit; run 4) | PASS | 6581:8580 at port `0-1.2`, full speed, bcdUSB 2.00, one interface FF/00/FF, self-powered, 210 mA. Endpoints in descriptor order: 0x81 bulk IN 64, 0x02 bulk OUT 64, 0x83 isochronous IN 64, 0x04 isochronous OUT 512 (run 1) |
| 3 | 2026-10-10 | `open` with libusb (run 0) | **FAIL: macOS kernel panic** | See "The claim panics macOS" below |
| 3 | 2026-10-10 | `open` (IOKit; runs 2, 4) | PASS, first half | The configuration read 0 on the cold unit and was set to 1; it read 1 afterwards. Claim in 12 ms, although Brave and Spotify hold device user clients. The second process ("in use") wasn't tried |
| 4 | 2026-10-10 | `status` (runs 3, 4) | PASS | Cold: `pkgCount` 0, both cursors 0x2000, `sysMode` 0x0000, 0x12 = 0x2000, 0x16 = 0x07D0, 0x20–0x3F all 0xFF. Two reads identical; a read takes about 1 ms |
| 5 | 2026-10-10 | `mode` (run 5) | PASS | The 512-byte OUT took 3.8 ms; 0x0081 read 3.2 ms later. `play` 0x3E00, `circ` 0x2000; 0x20: `FF FF 01 00` + zeros |
| 6 | 2026-10-10 | `tail --seconds 5` (run 6) | FAIL, by our fill rule | 8 packages taken, then `pkgCount` stayed at 8 for good: it is a running count. No wedge. The fill rule was changed to the cursors (runs 7, 8) |
| 6 | 2026-10-10 | `tail --seconds 5` again (run 9) | PASS, short form | 1,000 shape A packages (5,000,000 cycles) in 5.002 s; 0 timeouts, 0 partial sends; mode stayed 0x0081; 1,000 cursor steps of 0x200. The printed 999,284 cycles per host second is not the unit's clock (see "Run 9's clock figure"). The 60 s and 10 min runs are still to do |
| 7 | | `fill` | | Not run. Runs 6–8 answered its questions: the cursor step, `pkgCount`, the abort on an idle unit |
| 8 | 2026-10-10 | `note --socket 3` (run 10) | Ran, nothing heard | Exit 0; the speaker wasn't on that jack. Abort: 0xFFFF 2.7 ms after the block, 0 at 8.7 ms |
| 8 | 2026-10-10 | `note --socket 1`, `note --socket 2` (run 11, by the user) | **PASS: "they make a beep"** | The first sound, from two 6581s: the open sequence, our reset and silence, the write encoding and the socket bits (wire index = socket − 1) work. No arming writes. Sockets 3 and 4 not heard yet |
| 9 | | `pitch --socket N` | | |
| 10 | | `abort --socket N` | | |
| 11 | | `underrun --socket N` | | |
| 12 | | `drift`; `drift --variant b --socket N` | | |
| 13 | | `gap --socket N`; `digi --socket N` | | |
| 14 | | `replug --socket N` | | |

### Run 9's clock figure isn't a measurement

Read from `run9.out` afterwards; **our reading, not checked on the unit again**.

- The probe timed 4,995,000 cycles from the first package boundary (2.3 ms) to the last
  (5,000.9 ms). The last one was the end of the last package, which the cursors can't
  show (the play cursor stays on that slot): it was the **host's reckoned end**, the
  first send (1.0 ms) plus 5,000,000 µs, to within 0.1 ms.
- The first package was credited its 5,000 cycles, but the play cursor had left it
  1.2 ms after it arrived (the first delay after the abort, above).
- So −716 ppm is those 1.4 ms over 5 s, not the crystal. What the run does show: the
  unit was on its last package by 5,001 ms, so it is not more than about 1,800 ppm slow.
  Nothing in it bounds a fast unit.
- Fixed in the probe: only moves of the play cursor are timed. In the driver: the
  reckoning is corrected by the cursors, so its guard can't hold a fast unit back
  (before, it would have, and the unit's clock would have read as exactly 1 MHz).
  Step 12 (`drift`, 10 minutes) is the measurement.

### The claim panics macOS (2026-10-10)

**Solved the same day**: macOS uses its own IOKit transport, which never makes the call
that panicked (decided after run 3, 2026-10-10; DESIGN §10). Never run a libusb
build of the probe against the unit on macOS.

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
- The descriptors themselves look sound (run 1); the 512-byte isochronous OUT endpoint
  is the odd one, for a full-speed device.
- What works (runs 2–4): `USBDeviceOpen`, `SetConfiguration(1)`, `USBInterfaceOpen`,
  `GetNumEndpoints`, and bulk transfers on pipes 1 and 2, as long as no pipe property
  query is made. An IOKit matching dictionary with `idVendor` alone finds nothing, so
  the transport matches every USB device and checks the vendor itself.

## Sizes

**Out of date for macOS**: measured with libusb linked, before the IOKit transport. The
macOS binary no longer links libusb (its library is still compiled there and unused), so
libusb's share goes and `transport_iokit.cpp` comes instead; not re-measured.

Release, arm64, AppleClang 17, macOS 11 target, measured 2026-10-10 from the probe's
link map (before the review fixes of the same day, which add a few hundred bytes):

| Part | As the probe links | With `-dead_strip` |
|---|---|---|
| `hardsid_probe` (file) | 238,960 B | 216,208 B (201,864 B stripped) |
| libusb's share | 55,020 B | 45,237 B |
| `flipsid::hardsid` | 17,748 B | 15,977 B |
| `flipsid::sidout` | 3,572 B | 3,572 B |

The app links `flipsid::hardsid` since #262. The Release arm64 app is 4,498,712 B with
it; what it added wasn't measured against a build without (the driver, the IOKit
transport, the scheduler and the service are about 78 KB of code in their objects before
dead-stripping). Written before that: An estimate from
the dead-stripped column: about 65 KB per architecture when it does on Linux and Windows
(libusb, the driver and the sequences; the scheduler and the service come on top), and
about 20 KB plus the IOKit transport on macOS (unverified).
