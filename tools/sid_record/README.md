# sid_record

Records SID playback through an audio interface for the playback comparisons
(DESIGN §7.3, "Playback comparisons"): flipSID on a HardSID, a real C64 through its
Ultimate, and ACID64 on the same HardSID. A developer tool, built with the tests
(`FLIPSID_BUILD_TESTS`), never shipped. Its capture code is the core library
`src/recording`, which the app will use too (#165, #433).

```
sid_record devices
sid_record capture --out FILE.wav [--seconds S] [capture options]
sid_record check-sine FILE.wav [--frequency HZ]
sid_record validate [--seconds S] [--out FILE.wav] [--play-device ID | --no-play] [capture options]
sid_record run SESSION.json [--dry-run] [--only TEXT] [--side NAME] [--redo]
```

Capture options: `--device ID` (from `devices`), `--loopback`, `--rate HZ`,
`--channels N`, `--format s16|s24|s32|f32`, `--exclusive`.

## What it promises

- **No silent conversion.** It refuses to record when the device's own rate, channel
  count or sample format isn't the one asked for, and turns off WASAPI's own resampling.
  Set the rate in the OS and in the interface's control panel (Focusrite Control) first.
- In shared mode Windows delivers its mix as floats: record `f32`, or use `--exclusive`
  for the device's own 24 bits (`s24`). Core Audio delivers `f32` too.
- **macOS**: Core Audio shows a multichannel interface as one device with all its
  inputs, so record them all (a Scarlett 8i6: `--channels 10 --format f32`; a HardSID
  on inputs 3/4 is channels 3 and 4). Up to 16 channels; beyond 4 the progress line
  shows only the loudest. The Scarlett's loopback inputs 9/10 record what the Mac plays
  on it, so flipSID's emulated sound needs no cable (tried 2026-11-11). BlackHole 2ch
  recorded digital silence here, even of `validate`'s own sine (unverified why).
- **Linux with PipeWire: switch the interface to its Pro Audio profile first.** With a
  Scarlett 8i6 (3rd gen), the default "Multichannel Input" profile records digital
  silence on every channel but the first two, and those two aren't the inputs the
  device routes there; "Pro Audio" records all 10 as the device sends them (found
  2026-11-09 with `parecord` and `pw-record`, not with `sid_record`; why is unverified):

  ```
  pactl set-card-profile alsa_card.usb-Focusrite_Scarlett_8i6_USB_<serial>-00 pro-audio
  ```

  `pactl list short cards` names the card. On PulseAudio, a capture of more than 2
  channels asks for aux positions (since 2026-12-10; before that, this source recorded
  silence through `sid_record`, though not through `pw-record`). The source is then `…pro-input-0`, where
  Analogue 1 is channel 0 (a HardSID on inputs 3/4 is channels 2/3). Switch back with
  the profile `pactl list cards` showed as active before.
- Each take reports the frames captured and written, frames lost in its ring (the disk
  didn't keep up), peak and clipping per channel, and the device's clock against the
  system's. Over 500 ppm off fails the take: the device dropped or repeated buffers.

## Validation (once per OS, and 5 minutes before each session)

The capture is trusted only after these pass (DESIGN §7.3, the table under "The
recording tool"):

1. **Dropouts**: wire the interface's output to its input (or use a generator) and run
   `sid_record validate --device ID --play-device OUT_ID --exclusive --seconds 1800`.
   It plays a 997 Hz sine at -12 dBFS and records it, then checks every 10 ms of the file:
   a lost or repeated sample moves the sine's phase, a gap drops its level. "no dropouts
   found" and `Result: OK` pass. With a generator: `--no-play --frequency HZ`.
2. **Format**: the `Device:` line shows the rate and format asked for; ask for another
   rate and see it refused.
3. **Level and channels**: record the same sine with Audacity or SoX, one after the
   other, and compare peak, RMS (`check-sine` prints both) and the channel order.

Without an interface, `--loopback` records what a playback device plays, which tests the
whole path on any Windows PC (2026-10-29: 60 s, no dropouts, -12.00 dBFS). Loopback
delivers nothing while nothing plays, so its takes are short; that's only a note.

## Sessions

`sid_record run SESSION.json` records a tune list on each side, unattended where the
sides allow it. `sessions/c64-vs-hardsid.json` is the #354 test set; copy it and set
the capture device, the Ultimate's address, the acid64c path and the HardSID entry.

For each tune, each take and each side (the sides alternate, so a slow change touches
them alike) it starts the capture, waits the lead-in, starts the player, lets it play,
stops it, records the tail, and writes:

```
<output>/session.json        the session file as it was run
<output>/session.log         what happened, take by take
<output>/03-Monty_on_the_Run/hardsid-1.wav
<output>/03-Monty_on_the_Run/hardsid-1.json        the manifest
<output>/03-Monty_on_the_Run/hardsid-1.player.log  flipSID's log of the take
```

The manifest has the tune (path, HVSC MD5, subtune, seconds), the capture (device,
rate, formats, frames, losses, clock, peaks) and a timeline: when the player was
started and stopped, in seconds from the start of the file. A take whose manifest says
`"complete": true` is skipped the next time, so a stopped session goes on where it was;
`--redo` records them again. Ctrl-C stops the take, stops its player and keeps the file.

Relative paths in a session file are relative to the file. Tune paths are tried next to
the file first, then under `"hvsc"`.

### Sides

| `player` | Plays with | Stops by | Settings |
|---|---|---|---|
| `flipsid` | flipSID's scripted run (`--play-seconds`, #436) | itself, after the time | `exe`, `output` (the HardSID entry's name or id, or `emulation`), `socket` (1-4), `pitch` (`raw`, `corrected`), `args` |
| `ultimate` | the Ultimate's REST API, `runners:sidplay` | `machine:reset` | `host` (`ip` or `ip:port`), `password` |
| `acid64c` | ACID64's console player (Windows), `-s` song, `-d` device | Escape typed into its console | `exe`, `device` (`1`, or `1,2` for one per SID), `args` (e.g. `["-c"]`) |
| `manual` | you, when the terminal asks | you, when asked | none |

- **flipsid**: the run ticks only that entry and unticks every Ultimate, turns fades and
  song ends off, plays the time and quits, silencing the SIDs; it saves no settings. Its
  log goes to the take's `.player.log`. Exit code 1 (the tune didn't play its time) or 2
  (a bad command line, an unknown output) fails the take.
- **ultimate**: on a cartridge the C64's own SID plays; on an Ultimate 64 its sockets do
  (the Ultimate's "SID Player Autoconfig" picks which). Tunes that end in `$FF00-$FFFF`
  are refused on firmware without the fix (docs/ultimate-rest-api.md). Not yet tried on
  the C64 (2026-10-29).
- **acid64c**: <https://github.com/WilfredC64/acid64c>, a 32-bit Windows build with its
  `acid64pro.dll`. It runs in a console of its own; Escape there quits it, and the session
  types it with a helper (`sid_record send-escape PID`). One that doesn't quit within
  5 s is terminated, and the take fails (its SID may still sound). Tried with a stand-in
  program, not acid64c itself (2026-10-29).
