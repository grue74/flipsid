# flipSID — Design (draft)

Status: **draft**. Items marked **[OPEN]** are undecided; items marked
**[PROPOSED]** are defaults awaiting confirmation. See [Open questions](#open-questions).

M1 was built in 2026-09, and M2 (the HVSC library, settings, ROMs and song ends) on
2026-09-28. Their decisions that await review are marked **[PROPOSED]**, and the ones most
worth a look are listed in [Open questions](#open-questions).

## 1. Goals

**flipSID** is a small, fast, cross-platform (Windows, macOS, Linux) native desktop SID player. It:

1. Uses the best available SID emulation (libsidplayfp: reSIDfp / reSID).
2. Makes browsing, searching and playlisting HVSC fast and pleasant.
3. Uses HVSC song lengths, and lets the user **add and edit song lengths** for tunes
   that are not in HVSC (or override HVSC ones), without touching HVSC files.
4. Supports **SID profiles** (engine + chip + filter + clock settings) and lets the user
   assign a profile per playlist entry and per tune/subtune (saved, applied automatically).
5. Detects the tune's intended chip (6581 "old" / 8580 "new") and plays it with the
   user's default 6581 or 8580 profile unless overridden.
6. Works **without HVSC**: plain `.sid` files from disk play fine. HVSC song lengths can
   be used on their own by pointing the app at just a `Songlengths.md5` file, without the
   full collection. STIL.txt can be added the same way.

### Non-goals (for v1)

- Web or mobile versions.
- SID editing/composing, disassembly, or a full C64 emulator (no `.prg`/`.d64` playback).
- Everything in §8 (future features).

## 2. Technology

| Area | Choice | Notes |
|---|---|---|
| Language | C++20 | |
| Build | **CMake** (modern, target-based) + `CMakePresets.json`, Ninja by default; dependencies are **pinned git clones** under `lib/` (fetched by a script), with our wrapper CMake in `lib/cmake/` | See §2.2 |
| Window, input | SDL3 | Also file dialogs, tray, clipboard |
| Audio output | **miniaudio** (not SDL audio, after bad past experience) | See §2.1 |
| Rendering | **OpenGL 3.3** core (ImGui `opengl3` backend) | Runs on nearly any GPU since ~2010. It's deprecated on macOS; the renderer stays behind a thin seam so Metal/SDL GPU can replace it later |
| UI | Dear ImGui (docking branch), custom theme, **FreeType** 2.15.0 fonts | Redraw only on events or while playing visuals. FreeType rasterizes the fonts with light hinting since 2026-11-15 (#139, §5.5); M1 used ImGui's built-in rasterizer |
| Fonts | **Inter** 4.1 (UI text; SemiBold for headings) + **JetBrains Mono** 2.304 (addresses, MD5s, registers), both SIL OFL 1.1 | Latin subsets, ~110 KB in total, embedded in the binary (§5.5) |
| Emulation | libsidplayfp **3.x** + **libresidfp** (reSIDfp, a separate library since libsidplayfp 3.0) + **classic reSID 1.0** via our own builder | See §2.4. GPL-2.0-or-later ⇒ the app is GPL |
| License | **GPL-2.0-or-later** | Same as libsidplayfp; "or later" lets anyone use it under GPL-3 as well |
| Graphs | **ImPlot** (MIT), pinned commit | The filter curve graphs (§5.7, #248). About 210 KB |
| Loudness analysis | **libebur128** (MIT), vendored | EBU R128 integrated loudness + true peak, for auto-normalize and recording level checks |
| Hardware SID | Later, but designed for from the start: **1541 Ultimate-II+ and Ultimate 64 / C64 Ultimate** (§7.1). Planned **[PROPOSED]**: a HardSID 4U over USB (§7.3), through IOKit directly on macOS and libusb 1.0.30 on Linux and Windows | See §7 |
| Settings / profiles / playlists | **JSON** via **yyjson**, wrapped in thin C++ helpers | Human-readable, diffable, versioned schemas |
| Player-routine detection | SIDId, with a **bundled** `sidid.cfg` | The user can point to a newer file |
| Minimum OS | **Windows 10, macOS 11 (universal: Intel + Apple Silicon), Linux distros from ~2020** (X11 and Wayland) | |
| Library index cache | **Own binary cache** of the scan; the index is rebuilt from it at each start and searched in memory | §3 "Library as built", §4.5 |

Target size: **under 5 MB** per platform, excluding HVSC. The universal macOS file (5.50 MB
at M1) is over it if the budget counts per shipped file, and since M2 so is the MinGW
Windows exe (5.45 MB) (§2.5, **[OPEN]**).

Licence files: `COPYING` holds the GPL-2.0 text, and every source starts with
`SPDX-License-Identifier: GPL-2.0-or-later` and `SPDX-FileCopyrightText: Copyright (C)
2026 Max A. Vilkki a.k.a. codise` (ported files keep their upstream copyright headers
beside it) **[PROPOSED]**. **The copyright holder** (user decision, 2026-10-15): "Copyright
(C) 2026 Max A. Vilkki a.k.a. codise", also in README.md, the packages' README.txt and
licence index, the About window and the macOS Info.plist (Finder's Get Info). A third-party notices file (SDL: zlib; ImGui, ImPlot, yyjson,
libebur128: MIT; miniaudio: MIT-0; the fonts: OFL; the measured filter curves' credits,
§5.7; libusb: LGPL-2.1-or-later, for the Linux and Windows builds once USB SID output
is built, §7.3: the macOS build doesn't link it; libarchive: BSD-2-Clause and liblzma:
0BSD, §8.1; FreeType: GPL-2.0-or-later, its alternative to the FTL whose advertising
clause is incompatible with GPL-2) comes with
packaging as the `licenses/` folder (M6, #243, done 2026-11-15). The About window has a
Licenses row, "COPYING.txt and licenses/ in the download", the two names links (the file
shown in its folder, the folder opened) while they're beside the app (next to the
executable, or next to the .app on macOS) and a Source row with
the repository, the corresponding source.

### 2.1 Audio output library

**Decision: miniaudio.** Alternatives considered:


The player needs a simple float or s16 stream at 44.1/48 kHz with low latency, plus
device selection and hot-plug. miniaudio also covers audio **capture**, which the real-C64
recording feature (§8) will need.

| Library | Size / form | Backends | Notes |
|---|---|---|---|
| **miniaudio** | Single header, C, public domain / MIT-0 | WASAPI, CoreAudio, ALSA, PulseAudio, JACK | Most popular small option; also has a resampler and device enumeration |
| **RtAudio** | 2 files, C++, MIT-like | WASAPI, ASIO, CoreAudio, ALSA, Pulse, JACK | Mature, simple callback API; ASIO support |
| **cubeb** | Library, C/C++, ISC | WASAPI, CoreAudio, Pulse, ALSA, AAudio… | Used by Firefox and Dolphin; heavier build |
| **PortAudio** | Library, C, MIT | Most | Old and stable, but dated API and larger |
| **Own thin layer** | ~300 lines per platform | WASAPI / CoreAudio AudioUnit / PipeWire or ALSA | Most control, most maintenance |

#### Output contract as built (M1, `core/output`)

- **Ring**: the player's render thread is the only writer of an `AudioRing` of float32
  frames, and the device callback the only reader. Its capacity is exactly
  rate × `bufferMs` (default **150 ms** **[PROPOSED]**; the app opens stereo at the device's
  own rate, below). Its
  free-running read and write positions double as the stream timeline.
- **Stage**: the callback runs an `OutputStage`: volume, mute, pause and holds, clipping
  to [−1, 1], underrun counting. No allocation, locks, I/O or exceptions; tests drive it
  without a device. Every gain change is a 5 ms linear ramp, including the first audio
  after opening. Pause fades out and then stops reading; mute keeps reading, so time moves
  on.
- **Holds** are a second pause owned by the player, so lifting one can't undo a pause the
  user just pressed. Tokens are ordered: a release lifts every older hold. A transition
  takes one at once (the old audio fades out) and releases it when the flush has been
  applied and at least 25 ms of new audio (or the device's buffering, if more) is in the
  ring.
- **Flushes** are requested by the writer and applied by the callback only while silent.
  While audible, the stage first fades out over the frames before the flush mark, so a
  flush never cuts the sound off, with or without a hold. At the end of the stream a
  fade-out takes no frames: a flush of an empty ring leaves no mark, so it used to take
  the next tune's first frames and count an underrun (a flaky player test, 2026-09).
- **Underruns**: running dry at an end-of-stream mark or a flush isn't one; consecutive
  short buffers count as one event.
- **Device ids** are `"<backend>:<native id>"` (e.g. `coreaudio:BuiltInSpeakerDevice`),
  matched by listing the devices again at `open()`. An empty id follows the system
  default; an unknown one falls back to it with a `DeviceNotFound` event. The real
  backends never fall back to miniaudio's null device by themselves (tests ask for it
  explicitly, and so does the app: the next bullet). A reopen with the same
  rate, channels and ring size keeps the ring, so switching devices keeps the buffered
  audio (reopen 55–75 ms, 0 underruns, measured on macOS).
- **Devices with more outputs than we send** (#429, user report 2026-10-28): a MOTU M4
  (4 outputs) on macOS played every tune on outputs 1–3. miniaudio opened the device's
  4-channel stream and mapped our stereo onto it with its default rectangular mix: its
  default 4-channel map is FL, FR, FC, BC, so (L+R) went to the front centre, output 3.
  Since 0.2.3 the device is opened with `ma_channel_mix_mode_simple`: stereo on the first
  two outputs, silence on the rest, mono still on both. The log and the Output panel's
  tooltip give the device's own count when it differs ("2 channels (the device has 4)").
  Multi-SID tunes are unaffected: the engines mix them to our 2 channels first (the
  Output panel's stereo mix). Windows and Linux had the same risk; not tried there.
  - *Future* (#430) **[PROPOSED]**: look further into miniaudio's channel mapping and
    maybe offer it in Settings: which outputs get the stereo pair (e.g. 3–4 of an
    interface), the mix mode, or a multi-SID tune's SIDs on outputs of their own.
- **The null device** (#297, built 2026-10-11) **[PROPOSED]**: `OpenParams::nullDevice`
  opens miniaudio's null device from an output on the real backends. It takes the
  ring's audio in real time and plays nothing, so the player keeps its clock. The app
  asks for it only when no audio device opens while a HardSID entry is ticked (§7.3,
  "The null audio device as built", which also has its measured timing).
  - A second miniaudio context, made at the first such open: a context is one backend.
    The null backend was compiled in all along (the tests use it, and the wrapper sets
    no `MA_ENABLE_ONLY_SPECIFIC_BACKENDS` or `MA_NO_NULL`), so this adds no miniaudio
    code.
  - `deviceId` is ignored and no `DeviceNotFound` is posted. A `sampleRate` of 0 means
    `fallbackRate`: the null device has no rate of its own. Nothing converts.
  - `ActiveDevice::null` says the null device is what's open (also on `Backend::Null`).
    Its `latencyFrames` is **one period** (10 ms), not period × 3: the null device has
    no buffer behind its callback. That holds for the tests' `Backend::Null` too, which
    reported 30 ms before.
- **Events** (`pollEvents()`): `DeviceNotFound`, `Rerouted`, `DeviceLost`. Some backends
  stop without telling anyone, which polling detects, so the UI polls while playing. The
  wake callback may run on miniaudio's threads, never inside the data callback. The app
  reopens a lost device once (the same one, then the system default); lost again within
  2 s, it's left to the user ("Try again"). **[PROPOSED]**
- **Idle stop**: the app stops the device after **5 s on battery, 60 s on mains**
  without playing (paused, stopped or empty, and no transition in flight; the grace is
  picked when the player falls silent, `SDL_GetPowerInfo` asked at most once a minute,
  unknown counts as mains), and starts it again before any command that plays or makes
  a transition. A running device keeps a Mac from idle sleep (coreaudiod's
  `PreventUserIdleSystemSleep`) and wakes every period (0.45 % of a core while paused,
  Debug, §5.1). **[PROPOSED]** The start is slow where it matters least (#357,
  2026-11-15): 82 restarts in the user's logs on a Mac mini's **built-in speakers** took
  0–696 ms, median 222 ms, p90 613 ms: Core Audio powering the amplifier up, nothing of
  ours. So since #357 the start runs on its own thread (`App::startDevice()`,
  `finishDeviceStart()` joins it before anything stops, closes or reopens the output)
  while the player's worker loads the tune; the audio ring paces the player once the
  device runs, so the tune starts the moment the device does, not after it, and the UI
  doesn't freeze meanwhile. Measured on the development Mac (a USB headset): "Playing"
  54 ms after the open while the device took 151 ms beside it. The 60 s on mains means
  the common pause between tunes doesn't pay it at all.
- miniaudio settings **[PROPOSED]**: f32, shared mode, 10 ms period × 3, low-latency
  profile, callbacks of any size, resampler low-pass at order 8 (against aliased SID
  treble), stream and client name "flipSID". miniaudio never changes a device's own
  (nominal) rate: that would change it for the whole system.
- **Sample rate: the device's own** **[PROPOSED]** (2026-09-27; it was a fixed 48 kHz).
  The engines then resample straight to it, and miniaudio has nothing to convert. Its
  linear resampler, going from 48 to 44.1 kHz (a Bluetooth headset, where Wizball's highs
  sounded like clipping), measured with sines and sawtooths through `ma_data_converter`
  and our settings (miniaudio 0.11.25, 2026-09-27):
  - It dulls the treble: −1.3 dB at 10 kHz, −1.8 at 12, −2.9 at 15, −4.2 at 18 and −5.3
    at 20 kHz.
  - Worse, it adds inharmonic images. Linear interpolation leaves each component's image
    at 48 − f kHz, damped only by its triangle kernel, and the 44.1 kHz output folds that
    to |f − 3.9| kHz: a 10 kHz tone gets an image at 6.1 kHz (−24 dB), a 15 kHz tone one
    at 11.1 kHz (−17 dB), a 20 kHz tone one at 16.1 kHz (−11 dB). Its low-pass runs on the
    input, before the interpolation, so it can't remove them. A band-limited sawtooth
    (harmonics up to 20 kHz) came out with inharmonic energy at −38 dB of the signal at
    220 Hz and −28 dB at 1760 Hz; rendered at 44.1 kHz directly, −152 dB. That fits highs
    that sound like clipping better than the treble loss does (not yet confirmed by
    listening).
  - The emulation's own output doesn't clip: Wizball subtune 2 at 44.1 kHz for 180 s,
    −3.2 dBTP true peak and 0 clipped samples (`flipsid-render`). Not compared with the
    stock `sidplayfp` player (none installed here).
  - `OpenParams::sampleRate = 0` opens at the device's rate if it's within
    `minNativeRate..maxNativeRate` (the app passes libsidplayfp's 8–192 kHz), otherwise at
    `fallbackRate` (48 kHz), which miniaudio converts. The rate is known only once the
    device is open, so such a device is opened twice. `AudioOutput::streamRateFor()` says
    what an open would pick.
  - Low rates count: a Bluetooth headset in hands-free mode runs at 16 kHz (8 kHz for
    narrowband), and rendering at that rate loses nothing the device could play anyway.
  - **A device with another rate** (the followed default rerouted, another device picked,
    a lost one reopened): a new rate makes the player recreate what plays, re-emulating
    the subtune from its start (§3), heard as a gap of about 1/20 of the position. So
    while a tune plays or is paused in it, the stream keeps its rate (the ring and the
    sessions stay, so a device switch is still seamless) and miniaudio converts; the
    stream moves to the device's rate just before the next **seek** (no fade, and a
    reopen after it would replay up to the seek point), and otherwise **once the next
    change is through**: a stop once it's stopped, a load or subtune change as soon as
    the new subtune is heard within its first second (the recreate replays next to
    nothing). With nothing loaded, or stopped (also by an emulation failure, which sends
    no transition), it moves at once. Not before those changes: they fade the tune out
    first, and a reopen before recreates the session, so the change found nothing heard
    to fade (and a stop landed on a session half made). Through: no `changeFade` and not
    `busy` (a stop reports Stopped at once while its fade plays). Until 2026-11-15 every
    transition reopened first: no fade-out on Next after a device switch, and a Stop
    that left the positions wrong (the user, speakers picked while on a headset at
    another rate). A load that fails after a seek's
    reopen brings the tune back where it was (§3). (`RatePolicy` in
    `apps/flipsid/device_policy.h`.)
  - A reroute moves the rate only where miniaudio updates the device's rate before it
    reports the reroute: Core Audio and WASAPI do. On PulseAudio (and PipeWire through
    it), miniaudio only passes the notification on (`ma_device_on_rerouted__pulse`), so
    the stream keeps the old sink's rate, the sound server converts, and the Output panel
    says nothing converts. From miniaudio's source; not tried on Linux.
  - WASAPI's own conversion is off for playback (`wasapi.noAutoConvertSRC`, #609,
    2026-12-13): with it on, Windows resampled a shared stream to whatever rate was
    asked and miniaudio reported that rate as the device's, so after a switch mid-tune
    the stream never moved (a 44.1 kHz S/PDIF reported as 48 kHz, and the reverse).
    Now miniaudio converts there too, as elsewhere. Seen on Windows 11: a mid-tune switch
    to the 44.1 kHz S/PDIF stayed at 48 kHz and moved at the stop; the reverse moved at
    the next subtune; no underruns.
  - The log says which rate was chosen and whether miniaudio converts, and why; the
    Output panel and the status bar's tooltip say it too. Measured on a Mac mini M2 with
    a Stealth 500X headset (44.1 kHz): the stream opened at 44.1 kHz; switching to a
    48 kHz monitor while playing kept 44.1 kHz with no gap, and the next subtune reopened
    at 48 kHz (112 ms for the reopen), 0 underruns. A reroute of the system default was
    not tried by hand.
- Measured (2026-09, Mac mini M2, macOS 26, Core Audio): the built-in output runs at
  48 kHz natively, miniaudio reports ~1440 frames (30 ms) of device buffering, audio flows
  ~60 ms after `start()`, and the 150 ms ring gives 0 underruns.
- **Latency compared with a native low-latency Core Audio app** (read from the code,
  2026-10-07, not measured): on par at the device. The 10 ms period becomes Core Audio's
  `BufferFrameSize` (480 frames at 48 kHz, `miniaudio.h:36060-36072`), with the
  low-latency profile, no fixed callback size and no resampling; native apps use
  256–512 frames. The 3 periods add no Core Audio buffering, so the reported 30 ms
  probably overstates it (about 10 ms plus the device's safety offset, unverified); the
  player maps the audible position with that figure, which matters for syncing with
  hardware output. Volume, mute and pause act in the callback (about 15–20 ms). What
  the emulation decides (settings, a future per-voice mute, #258) waits behind the 150 ms
  ring. Shrinking the ring (40–60 ms) or the period (5 ms) would trade power and
  underrun margin for that. To measure in #264, which also looks at making the output
  configurable in an advanced Audio section: the device buffer size ("Auto" by default),
  the ring length, and maybe WASAPI exclusive mode. **[OPEN]**

#### Underruns under full CPU load (user report 2026-10-27; #425–#428, #200) **[PROPOSED]**

A user on Windows started 48 VICE instances at once on a 48-thread machine, and the
output began to underrun. Reproduced since with comparable loads on Windows, Linux and
macOS (the test tables below). The problem is generic: any OS
starves a thread when more runnable threads than cores compete at its priority.

Two threads matter. The device callback (miniaudio's thread) copies from the ring; the
render thread (§3) emulates and fills it, 150 ms ahead. Which one runs dry isn't logged
yet, but the render thread is the likely one: it does the work, and its priority is only
raised a little.

| OS | Render thread today | Under full load | Proposed |
|---|---|---|---|
| Windows | `THREAD_PRIORITY_HIGHEST` (10; VICE runs at 8) | strict priority should already win; the report says it doesn't always (not explained yet) | MMCSS "Pro Audio" (`AvSetMmThreadCharacteristicsW`, no admin): the real-time range, with ~20 % kept for the rest of the system (#426) |
| macOS | time-constraint 10/5 ms since #427 (QoS user-interactive before, and if the kernel refuses it) | real time, ahead of every time-sharing thread; real-time hogs still win | `THREAD_TIME_CONSTRAINT_POLICY` (built, #427, below) or the device's audio workgroup (macOS 11+, untried, for Apple silicon, #465); the kernel demotes a thread over its budget, so the budget must cover the worst tune |
| Linux | default (nice 0) | an equal share with every VICE thread: the most exposed | `SCHED_FIFO` if `RLIMIT_RTPRIO` allows, else a negative nice if `RLIMIT_NICE` allows (built, #200); rtkit over D-Bus later, a new dependency to discuss (#458) |

- **Ring length as an advanced Audio setting** (#428): 150 ms stays the default; up to
  500 ms–1 s for loaded machines. Priority helps only while the scheduler honours it; a
  longer ring rides out any stall shorter than itself, on every OS. Its cost: settings
  changes heard later (seeks, loads and subtune changes flush, so they stay quick).
  The ring part of #264, done without waiting for its latency measurements.
- **First, measure** (#425): a repeatable all-cores-busy load on the three OSes, and the
  underrun log saying whether the ring or the device's buffer ran dry. Its numbers decide
  which of the others matter.
- **Priority is always on, with no setting** (user decision, 2026-10-27). Users can't
  judge a thread priority, it has no real downside, and DESIGN has no feature flags. The
  OS guards it (MMCSS keeps ~20 % for the rest of the system; real-time on Linux falls
  back to normal when not allowed), and the callback thread does little (copy, volume,
  clip: a fraction of a millisecond per 10 ms period), so its priority costs no CPU or
  power. macOS's time-constraint budget (#427) is ours to get right, not the user's. Only
  the ring length is a setting, because it trades latency for margin.
- **What miniaudio offers** (read from 0.11.25, not tested). Only for its own callback
  thread; nothing for the render thread, no rtkit, no audio workgroups, no
  time-constraint policy.

  | Setting | Windows (WASAPI) | Linux (PulseAudio, ALSA) | macOS |
  |---|---|---|---|
  | `wasapi.usage` (device) | default does nothing; `ma_wasapi_usage_pro_audio` calls `AvSetMmThreadCharacteristicsA("Pro Audio")` on its thread at start (`miniaudio.h:24538`) | – | – |
  | `threadPriority` (context), default "highest" | `THREAD_PRIORITY_HIGHEST` | in effect nothing (`SCHED_OTHER` has one priority) | unused: Core Audio's callback runs on its real-time IO thread; the null device's thread is miniaudio's, at the default QoS, which flipSID raises itself (#427, below) |
  | `threadPriority = ma_thread_priority_realtime` | `THREAD_PRIORITY_TIME_CRITICAL` | tries `SCHED_FIFO`, quietly normal on `EPERM` (`miniaudio.h:17691`) | unused |

  flipSID sets `pro_audio` and `realtime` on Windows since #426, and `realtime` on Linux
  since #200, with `MA_PTHREAD_REALTIME_THREAD_PRIORITY=11` (`lib/cmake/miniaudio`):
  miniaudio's default, 99, is over a realtime group's limit (98 here), and it then falls
  back to normal without a word.
- One platform helper for thread priority, `platform::TimeCriticalThread`, shared by the
  render thread and the HardSID service thread since #426.
- Each adds a few KB of platform code; none needs a new library (rtkit aside).
- **Built for Windows (#426, #448, 2026-11-06)** **[PROPOSED]**:
  - `platform::TimeCriticalThread` (`src/platform/thread_priority.h`) is the one helper.
    The render thread and the SID-out service thread hold one each: `THREAD_PRIORITY_HIGHEST`
    for their life, and MMCSS "Pro Audio" only while they play (the render thread while it
    has a session, dropped before its long waits and while parked; the service while it
    is `Playing`), because a registered MMCSS task acts on the whole system (Windows may
    throttle other network traffic, `NetworkThrottlingIndex`, and raise the timer
    resolution; from Microsoft's documentation, unmeasured). Each logs once at start
    what it can get (`player: render thread at THREAD_PRIORITY_HIGHEST, MMCSS Pro Audio
    while playing`); a refusal names the error and the thread keeps HIGHEST. miniaudio's
    WASAPI thread gets `ma_wasapi_usage_pro_audio`, and both contexts
    `ma_thread_priority_realtime`, on Windows only. macOS and Linux below.
  - **libusb's completion thread** (#448). libusb 1.0.30 completes every transfer on a
    thread of its own (`windows_common.c`, `windows_iocp_thread`), at normal priority, and
    our transfers wait for it. `createUsbHost()` notes the process's threads before
    `libusb_init_context()` and raises the new ones that wait on an I/O completion port
    (`NtQuerySystemInformation`: state Waiting, reason WrQueue, and not started in ntdll,
    where the system's thread-pool workers start) to `TIME_CRITICAL`; MMCSS registers only
    the calling thread. The log says `sid out: libusb's completion thread
    at TIME_CRITICAL`, and warns when it found none or several. Snapshotting every new
    thread instead caught 5 (app threads starting at the same moment).
  - Adds avrt (a system DLL) and about 4 KB.
- **What the tests showed** (2026-11-06; a Windows 11 desktop with 24 threads, a 4U,
  `tools/test_tunes/timing_click.sid` recorded through a Scarlett 8i6 and timed with
  `sid_record` and a beep-onset script; one take per row unless noted):

  | Load | Variant | HardSID | Emulated sound |
  |---|---|---|---|
  | None, Prime95 (its default low priority) plus YouTube, or 24 spinners at Normal class | any | clean | – |
  | Prime95 plus YouTube, flipSID and 4 Normal spinners pinned to 2 cores | any | clean | – |
  | 24 spinners at High class (base 13) | our threads at HIGHEST, TIME_CRITICAL or MMCSS, libusb's thread not raised | 13-18 % slow, beeps up to 3.5 s off, underruns, `busy` in thousands, worse with the terminal that started the load in front | – |
  | 24 spinners at High class | libusb's thread raised, MMCSS on (3 takes) or off | clean: 0 underruns, beeps on time | – |
  | 24 spinners at High class, started after playback | MMCSS on, or off (no MMCSS on the WASAPI thread either) | – | clean, 0 underruns |

  - So the HardSID's weak link was libusb's thread, and **MMCSS showed no measurable
    benefit on this machine**: it is kept because it costs nothing measurable, acts only
    while playing, and is the documented way for pro audio on Windows; a 4-core machine
    has far less spare room (unverified).
  - Under that load flipSID took 33 s to show its first frame (the UI thread is normal
    priority); playback that had started held.
  - The report this answers: a 4-core i5-6400 (2015) on Windows 11 glitched on a HardSID
    while its user browsed, with flipSID at 34 % in Task Manager and the browser in front.
    A foreground window's process gets longer time slices (about 3x on desktop Windows),
    and libusb's thread competed at normal priority with them. Not yet verified there; if
    it still glitches, the next suspects are driver latency (LatencyMon) and the USB
    hub, which no thread priority beats.
  - flipSID's own cost: the render thread runs the selected engine even when only the
    HardSID is heard. 120 s of *Robocop 3 remake* offline, in % of one core here: reSIDfp
    15.4 (resample) / 13.9 (interpolate), reSID 15.9 / 10.3 / 3.4 (fast), Lankila 8.5 /
    6.6. Playing without the emulated sound is #447 (§7.3). The rest of the 34 % on the
    i5-6400 is probably the UI's drawing (unverified).
- **Built for Linux (#200, 2026-11-09)** **[PROPOSED]**:
  - `platform::TimeCriticalThread` takes `SCHED_FIFO | SCHED_RESET_ON_FORK` at 10 when
    `RLIMIT_RTPRIO` allows 11, miniaudio's callback's (a lower limit would give real time
    to the threads that feed the callback and not to it); else a per-thread nice
    (`setpriority` on its tid) at the lowest `RLIMIT_NICE` allows, no lower than -11
    (PipeWire's own fallback); else the default. The log says which: `player: render
    thread at SCHED_FIFO 10 while playing`, `nice -11 (no RLIMIT_RTPRIO)`, `default
    priority, nice 0 (no RLIMIT_RTPRIO or RLIMIT_NICE)`. miniaudio's threads (the
    callback's, and the null device's, whose clock the HardSID follows) ask for
    `SCHED_FIFO` 11: above ours, which feed them, and below PipeWire's and JACK's (88, 83).
    Where that's refused, miniaudio falls back to the default; the callback then lowers
    its own nice as ours do, once, on its first call (`platform::raiseTimeSharingThread()`:
    a few system calls, no allocation, lock or I/O; user decision 2026-11-09). The log
    says `audio output: callback thread at SCHED_FIFO 11` or `nice -11`, from the UI
    thread (an `AudioOutput::Event`).
  - **Telling the user** (user request, 2026-11-09):
    - **Help > Playback Priority Help...**, Linux only (elsewhere nothing needs setting
      up): what the limits allow now (`platform::priorityLimits()`, read while it's open,
      so it agrees after a restart), first and short, so it reads as a verdict (user
      request, 2026-11-09): "Playback priority is fine: real time." or "...: raised (nice
      -11)." in green (the mixer meter's), "Playback priority is low (nice 0): playback may
      skip when the computer is busy." in the warning colour (a warning, not an error),
      then the details in the text colour, starting "flipSID just checked:". Then the
      one-time setup command by command with Copy buttons, as in the HardSID USB Help. Tabs:
      Arch and derivatives (`realtime-privileges`, then `usermod -aG realtime`), Debian and
      Ubuntu, Fedora, openSUSE (pam_limits turned on first if it's off) and Other distros,
      all with one generic recipe, each ending with the restart and a Go to Verify button;
      Verify (`groups`, `prlimit --rtprio --nice`, and `/etc/systemd/user.conf`'s
      `DefaultLimitRTPRIO` / `DefaultLimitNICE`, each copied by a click) and Undo changes.
      `/etc/os-release` (`ID`, `ID_LIKE`) picks the tab in front.
    - The generic recipe: a `realtime` group of its own (`groupadd -f -r`), a limits file
      `/etc/security/limits.d/99-realtime.conf` with PipeWire's values (`rtprio 95`, `nice
      -19`), and `usermod -aG`. Not the `audio` group: on systemd distributions it also
      gives every session the sound devices, past logind's seat (Arch wiki). nice -19, not
      our -11: pam_limits applies a group's lines in file order, and a later, weaker line
      would lower PipeWire's own -19 for a user in both groups.
    - **A restart, not a logout**: the desktop's programs inherit the limits of the
      systemd user manager, which a logout doesn't always stop (another session open, a
      leftover process, `UserStopDelaySec`). From systemd's documentation; not tried.
    - Never `sudo flipsid` or `setcap`: only setup that gives the user's account the
      limits.
    - **The startup log** warns once, when the limits allow less than nice -11, with the
      Arch commands and a pointer to the dialog.
    - **A kernel that refuses** `SCHED_FIFO` though `RLIMIT_RTPRIO` allows it (RT group
      scheduling, a cgroup without real-time runtime; found in review, not seen here):
      `priorityLimits()` tries it once on a thread of its own, and the log and the dialog
      say so instead of "nothing to set up", since the setup can't help there.
    - Checked against sources (a research pass, 2026-11-09): the Arch package's files and
      PAM stack on this machine, KDE's programs inheriting the limits (verified); GNOME
      the same way, the Manjaro, EndeavourOS and CachyOS packages, and openSUSE's PAM
      defaults **unverified**. Only the Arch tab was tried.
  - **libusb needs no counterpart of #448**: on Linux a synchronous transfer is reaped by
    the thread that waits for it (`sync.c`, `linux_usbfs.c` `reap_for_handle`), our
    SID-out thread. libusb's only thread of its own, `libusb_event`, watches netlink for
    hotplug and isn't in the transfer path.
  - Stock systems (`RLIMIT_RTPRIO` and `RLIMIT_NICE` 0) keep the default. A load there
    can't take a lower nice than ours either, so it competes as an equal (clean in the
    tests below); a load of root's or another realtime program's still can win. rtkit
    would reach them (#458) **[OPEN]**: a user can't set it up, since a program has to ask
    it over D-Bus for each thread at every start, and set `RLIMIT_RTTIME` first; so it's
    a D-Bus client in flipSID, a new dependency (kept as food for thought, user,
    2026-11-09).
  - Real-time safety: our threads block every pass (the render thread between chunks,
    the service on its 2 ms tick), and the kernel's RT throttling (95 % by default) leaves
    the rest a share. Some setups turn throttling off (this machine:
    `sched_rt_runtime_us` = period); a runaway would then hold one core. No
    `RLIMIT_RTTIME` guard, since its SIGXCPU would kill flipSID by default.
  - About 1 KB, and the Help window's text some 4 KB.
- **What the Linux tests showed** (2026-11-09; Arch, zen kernel 7.2, 24 threads, user in
  `realtime` (rtprio 98, nice -11), flipSID inheriting nice -4; the 4U through a Scarlett
  8i6 on Analogue 3, the emulated sound from the Razer sink's monitor; 40 s of
  `timing_click.sid` a take, one take a row; "gaps" are the bursts' spacing against PAL):

  | Load (busy loops) | flipSID's threads | HardSID | Emulated sound |
  |---|---|---|---|
  | none, 24 or 48 at nice 0 (same session or `setsid`) | default | clean: gaps within 1.3 ms, 0 underruns | clean (48: 0.2 ms) |
  | 48 at nice -11 | default | 24 gaps over 5 ms (up to 392 ms), 6 bursts lost, the scheduler `held (stale clock)` again and again: the null device's thread starved | 17 gaps over 5 ms (up to 491 ms), 353 underruns |
  | 48 at nice -11 | `SCHED_FIFO` 10 / 11 | clean: gaps within 2 ms | clean: 0.2 ms, 0 underruns |
  | 48 at nice -11, `ulimit -r 0` | nice -11 (miniaudio's at -4) | clean | 0 underruns, one gap of 5.6 ms |

  - The Scarlett's `multichannel-input` profile in PipeWire records zeros on all but its
    first two channels (and not the inputs those are routed to); its **Pro Audio** profile
    records all 10 (unverified why).
  - `sid_record` itself recorded digital silence from that Pro Audio source until
    2026-12-10 (`pw-record` didn't): miniaudio asks PulseAudio for a speaker layout and
    converts to one again, and the source is `aux0..aux9`, so nothing matched. On
    PulseAudio, a capture of more than 2 channels now asks for aux positions on both sides
    (`src/recording/capture.cpp`, #604).
  - Again on 2026-12-10 (the 4U, the perf build, 24 spinners at nice -11, 4 takes of
    40–60 s): flipSID's log clean in 3; one `held (stale clock)` (wake 107 ms late) in the
    other, recovered in 40 ms. libusb's `libusb_event` thread stays at nice 0, which is
    expected (not in the transfer path); the cause is unverified. `sid_record` lost about
    100 ms in 2 takes under the same load, even at nice -11.
- **Built for macOS (#427, #463, 2026-11-11)** **[PROPOSED]**:
  - **The SID-out thread's tick** (#463, the main fix). Its 2 ms wait was
    `CFRunLoopRunInMode(mode, 0.002)` (`IokitHost::pollHotplug()`). CoreFoundation delivers
    that timeout from a libdispatch timer, whose handler runs on a time-sharing worker
    thread and wakes ours from there (from CF's source, consistent with the probe below).
    Busy threads held that worker off for 170–270 ms, whatever our thread's own priority,
    and the 4U's ~100 ms queue ran dry. Now a `CFRunLoopTimer` in our own run loop mode
    ends the wait. A run loop timer is a kernel timer port in the mode's port set, so the
    kernel wakes the thread itself. It's armed for each poll and disarmed after, so it
    never fires in a transfer's wait, which runs the same mode. Transfer completions and
    `wake()` were already Mach messages, which wake the thread directly.
  - **`platform::TimeCriticalThread`** takes `THREAD_TIME_CONSTRAINT_POLICY` for the
    thread's life, with a budget per thread (`platform::Deadline`): render 10/5 ms (it
    wakes every 1–10 ms; 3-16 % of a core, so half the period covers 3SID tunes), SID-out
    2/0.5 ms (the tick, which mostly waits for USB). Constraint = period, preemptible. If
    the kernel refuses it, QoS user-interactive, as before; the log says which (`player:
    render thread at time-constraint 10/5 ms while playing`).
    - **For life, not only while playing** as MMCSS on Windows: a thread that had the
      policy can't take a QoS again (`pthread_set_qos_class_self_np()` says `EPERM`,
      tried), so set back to the standard policy it would drop below user-interactive,
      to the default, between tunes. The policy acts on this thread alone, unlike MMCSS, and our threads
      block while idle.
    - Fast-forwards run on the worker (normal priority), not the render thread. A render
      pass is at most the ring's 150 ms of audio, about 25 ms of CPU after a flush.
  - **miniaudio's null device thread**, the HardSID's clock while "Play through this
    computer" is off, stayed at the default QoS: miniaudio's `threadPriority` isn't set on
    macOS. It now takes a time-constraint policy, 10/2 ms (it sleeps 10 ms between
    periods), on its first callback, through `platform::raiseDeadlineThread()`; the log
    says `audio output: callback thread at time-constraint 10/2 ms`. Never Core Audio's IO
    thread, which is real time already and Core Audio's.
  - **The service's 5 s log line** (`sid out: playing: …; worst wake 1.1 ms late, clock
    11.7 ms old`) gives the worst service wake and the worst clock age (sampled each tick)
    since the last such line. The trouble line gives the same figures (`…; since the last
    playing line, worst wake … ms late, clock … ms old`), which it doesn't reset. Both
    reset when the scheduler goes to or from no device, idle or ended, so what came while
    nothing played isn't counted. The host-stall warning starts at 2 s, so a 200 ms stall
    had left no trace.
  - About 2 KB.
- **What the macOS tests showed** (2026-11-11; a MacBook Pro 16" with an i9-9880H, 8
  cores / 16 threads, macOS 26.3; the 4U through a Scarlett 8i6 on inputs 3/4, recorded
  with `sid_record` at 48 kHz; `timing_click.sid` unless noted, 20–40 s a take; an -O2
  build without `NDEBUG`, since the debug build was much slower and its first takes
  misleading). The HardSID takes had local output off, so the null device kept the
  clock, and the emulated sound column is its underrun count. The emulation's own takes
  played into BlackHole 2ch and were judged by flipSID's underrun count: BlackHole
  recorded digital silence here (unverified why). The Scarlett's loopback inputs 9/10
  record what flipSID plays on it (tried after, #466).

  Variants: *old* = QoS user-interactive and the run loop's own timeout; *timer* = the
  `CFRunLoopTimer` tick (#463); *time-constraint* = the policy on the render and SID-out
  threads; *new* = timer + time-constraint + the null device's policy. Plugs are counted
  from a log of the display and USB device counts.

  | Load | Variant | HardSID | Emulated sound |
  |---|---|---|---|
  | none | any | clean: all bursts, jitter 0.3 ms (sd; 1.5 ms peak to peak) | clean |
  | 32 busy loops at default QoS, started mid-tune | old | one underrun as they started, a 13 ms gap | 0 underruns |
  | 32 at user-interactive QoS (ours), started mid-tune | old (3 takes) | the service woke 46–272 ms late as they started; one 185 ms gap and one underrun | 0 underruns |
  | the same | old wait + time-constraint (3 takes) | the same: 166–248 ms late, one underrun a take | – |
  | the same | timer, QoS threads | clean: worst wake 1.4 ms | 0 underruns |
  | the same | timer + time-constraint (3 takes) | clean: worst wake 1.1–1.3 ms | 0 underruns |
  | 4 or 8 real-time (time-constraint 10/5 ms) loops | new (8 also without time-constraint) | clean (worst wake 34 ms once, not heard) | 0 underruns |
  | 12 real-time loops | timer + null device's policy, QoS threads | one stale clock a take (about 1 s old)\* | one underrun a take |
  | the same | new | the service woke 0.7–1.0 s late as they started\* | – |
  | 16 real-time loops (one per logical CPU) | before the null device's policy | 1–2 stale clocks (up to 263 ms old)\* | one underrun |
  | the same | new | the service woke 0.9–1.0 s late as they started\* | 0 underruns |
  | a USB-C monitor, 27 plugs in 3 min | new | clean: worst wake 12 ms | – |
  | the same, 8 plugs in 60 s | timer + null device's policy, QoS threads | 3 stale clocks (93 ms old) | – |
  | the same, 10 plugs in 60 s | old | clean | – |
  | the USB-C AV Multiport Adapter (HDMI, a mouse on it), plugged 3 times in 60 s, *Robocop 3 remake* | old | 8 stale clocks, 455 late writes, an underrun: heard as skips | 3 underruns |
  | the same, 3 plugs (8 display attaches) | new | clean: worst wake 10.6 ms, and by ear | 0 underruns |

  - \* From the log only: under 12 or more real-time loops the recording itself lost
    2.5–3.8 % of its frames (`sid_record`: -25,000 to -38,000 ppm, `FAILED`), since the
    Scarlett's input on Core Audio starved too. Gaps and lost bursts read from those takes
    meant nothing and are left out. Up to 8 the captures passed.
  - **The emulated sound recorded** (#466, 2026-11-11, no display plugs yet): flipSID on
    the Scarlett at volume 0.1, recorded from its loopback inputs 9/10, `timing_click.sid`,
    20 s a take, the load started 3 s in, with `tools/load_test`. 32 busy loops at default
    or user-interactive QoS, 64 at user-interactive, and 4 or 8 real-time loops: clean, 0
    underruns, every burst on time. 12 real-time loops: one underrun (70 ms of silence);
    16: 0 underruns. The recordings of those two failed as above. With the USB-C AV
    Multiport Adapter (HDMI, a mouse) plugged in and out during 60 s of *Robocop 3 remake*:
    clean by ear and log (0 underruns, the recording passed), with the Scarlett chosen by
    name (9 display attaches) and following the system default (11): the default stayed on
    the Scarlett, so nothing rerouted (whether this monitor offers HDMI audio at all is
    unverified). "System default" keeps following macOS, even if it picks a display's
    audio (user decision, 2026-11-11: macOS's choice works well enough). Who wants the
    interface picks it by name, which stays put.
  - The cause was the run loop's timeout, not the thread's priority: with the policy and
    the old wait the stalls were the same, and a probe in the wait found
    `CFRunLoopRunInMode(…, 0.002)` returning after 172 ms.
  - The time-constraint policy's case is weaker. A monitor's plugs gave 3 stale clocks
    with the timer and QoS threads, but none with the old code, so a monitor alone is a
    noisy test. The adapter (a USB hub, so devices re-enumerate) failed with the old code
    and was clean with the new; no take separates the timer from the policy there. Kept
    because the stale clocks without it were the render thread's, it costs nothing
    measured, and it is what Core Audio's own threads use (unverified which fix the
    adapter needed).
  - Real-time hogs beat any policy. Probably because XNU runs real-time threads only on
    the first logical CPU of each core on Intel (`sched_allow_rt_smt`, unverified here),
    12 real-time loops hold our real-time threads off longer than our QoS ones. Such
    loads are rare: audio programs' real-time threads block. A load of every core at real
    time starves the kernel's own threads too, which no priority beats.
  - Under the debug build plus an HVSC scan, the emulated sound underran 244 times under
    32 default-QoS loops; built with -O2 and without HVSC, 0. Test with an optimised
    build.
  - The tools are in `tools/load_test` since (`load_spin`, `take.sh`, its README) and
    `sid_analysis.py gaps`; the takes above used early copies of them.
- **What the Apple silicon tests showed** (#465, 2026-11-26; a Mac mini M2, 4 P-cores + 4
  E-cores, macOS 27.0.1, on mains; the same 4U, Scarlett, tools and -O2 build without
  `NDEBUG`; 30 s of `timing_click.sid` a HardSID take and 20 s an emulation take, the load
  started 3 s in). All three policies took (render 10/5 ms, SID-out 2/0.5 ms, the null
  device 10/2 ms): `machTicks()` with the 125/3 timebase gives the 24 MHz ticks.

  | Load | HardSID | Emulated sound (Scarlett loopback, inputs 9/10) |
  |---|---|---|
  | none | clean: worst wake 1.9 ms | – |
  | 32 busy loops at default QoS | clean: worst wake 1.0 ms | clean, 0 underruns |
  | 32 at user-interactive QoS (4 takes) | clean; one take had one wake 77 ms late, mid-load, not as it started (queue held at ~100 ms: no late write, no gap) | clean |
  | 64 at user-interactive QoS | clean: 1.0 ms | clean |
  | 4, 6 or 8 real-time loops (8 = one per core) | clean: worst wake 1.0–4.7 ms | clean (4, 8) |
  | 12 or 16 real-time loops | clean: worst wake 3.7–4.9 ms, and the recordings passed | clean (16) |
  | *Robocop 3 remake*, 60 s, 32 at user-interactive QoS | clean: 0 late writes, worst wake 1.0 ms | – |

  - Every burst was on its period except the first gap after the start (5–18 ms, as on
    Intel). The bad results the i9 had from 12 real-time loads on (late wakes of up to 1
    s, the capture starving) didn't happen here (unverified why: maybe XNU's fail-safe
    demotes real-time threads that never block, or because the M2 has no SMT).
  - Joining Core Audio's os_workgroup (the other option in #427) isn't needed: nothing
    late to fix. Whether the time-constraint threads ran on E-cores wasn't seen: that needs
    `powermetrics` (root). Unverified.
  - **Found on the way (#556): the main loop spun a core while a HardSID played with local output
    off** (since #421, 0.2.2; on every platform). The look for a real audio device is
    skipped while the null device is the user's choice, but the loop still waited for it,
    on a due time in the past: a zero wait, 80–99 % of a core. `NullDevicePolicy` now knows
    the null device is chosen, and nothing is due then. After the fix: about 21 % of a
    core while *Robocop 3 remake* plays on the 4U (this build has asserts on), nearly all
    of it the render thread's emulation, which the HardSID doesn't need (#447). Takes on
    the fixed build (32 at user-interactive QoS, 8 and 16 real-time loops) were clean too.
  - Not done yet: a display or USB-C adapter plugged in and out during a take (needs
    someone at the Mac). No battery on a Mac mini, so the battery's power cost is still
    untried, as is an old 4-core Mac.
- Where the raised priority isn't enough (real-time loads, or Linux without the limits
  set up), a workaround: start the emulators with lower priority (`nice -n 10` on macOS
  and Linux, `start /belownormal` on Windows), or flipSID with higher.
- Priority: p2, not urgent (user decision, 2026-10-27).

### 2.2 Build

- **CMake**, strictly modern: targets only (no global flags or `include_directories`),
  `CMakePresets.json` for debug/release per platform, Ninja as the default generator. IDE
  projects (Visual Studio, Xcode) are generated from the same presets.
- **Dependencies** (same scheme as the user's other projects): `lib/fetch_externals.sh`
  (and `.cmd` for Windows) clones each library into `lib/<name>/` at a **pinned tag or
  commit**. The clones are git-ignored; the scripts and our wrappers in `lib/cmake/` are
  tracked. Repos come from our own mirrors in
  `gitlab.com/dahliazone/pc/extlib`, so a library stays available if its authors delete or
  move it; a new library or version is mirrored there first. After one fetch, builds are
  fully offline.
- Pinned versions (2026-09): SDL 3.4.16, Dear ImGui 1.92.9b (docking), miniaudio 0.11.25,
  yyjson 0.13.0, libebur128 1.2.6, libsidplayfp 3.1.1, libresidfp 1.2.2, reSID (VICE,
  commit `3bf8eff`, the one libsidplayfp 2.16.1 uses), doctest 2.5.2, trompeloeil v49.
  Since: resid-fp from libsidplayfp's `0.1.1` tag (`lib/residfp-2011`, a second clone of
  the same mirror, #240, 2026-10-06) and ImPlot at master `09e2ba7` (2026-09-18;
  `extlib/epezent-implot`, #248, 2026-10-07). ImPlot is built for `float` and `double`
  only (`IMPLOT_CUSTOM_NUMERIC_TYPES`, 2026-10-30): its default ten types made
  `implot_items.cpp` the build's slowest file (74 s alone at -O3 on an Intel i9-9880H,
  133 s in a parallel build; 20 s now). ImPlot's demo window would need its int types
  back. The shipped binary shouldn't change (`-dead_strip` dropped the unused ones; not
  measured).
  Approved for USB SID output (§7.3; user decision, 2026-10-10): libusb 1.0.30 (tag
  `v1.0.30`, commit `87a5563`; `extlib/libusb`), in `lib/libusb/` and in both fetch
  scripts, with its wrapper `lib/cmake/libusb/` (#291). Since 2026-10-10 only the Linux
  and Windows builds of `flipsid::hardsid` link it: macOS uses IOKit directly (§7.3,
  §10). The library is still compiled on macOS, unused.
  Approved for unpacking HVSC (§8.1; user decision, 2026-10-11): libarchive 3.8.9 (tag
  `v3.8.9`, commit `27cbc78`) and xz 5.8.4 for liblzma (tag `v5.8.4`, commit `d3e650e`),
  in `lib/libarchive/` and `lib/xz/` and in both fetch scripts, from the mirrors
  `extlib/libarchive` and `extlib/tukaani-project-xz` (upstream's branches and tags,
  pushed 2026-10-11). About 160 KB per architecture for the 7z reader (§8.1).
- Each library has one tracked wrapper `lib/cmake/<lib>/CMakeLists.txt` that defines a
  static or interface target (`ext::<lib>`). The clones in `lib/<name>/` are never modified.
- **libsidplayfp and libresidfp use autotools**, so they get their own CMake build: their
  sources plus the files `configure` and the build would normally generate, kept in
  `lib/cmake/<lib>/generated/`. That includes three small 6502 driver blobs
  (`psiddrv.bin`, `sidplayer1.bin`, `sidplayer2.bin`) which upstream assembles with `xa65`.
  We take them from the official release tarball of the pinned version (a script refreshes
  them) instead of adding an assembler to the build.
- Configure checks each `lib/` clone against its pin in `fetch_externals.sh` and stops on a
  mismatch (`-DFLIPSID_ALLOW_UNPINNED_EXTERNALS=ON` turns that into a warning), so a stale
  clone can't silently build the wrong version. **[PROPOSED]**
- Presets: `debug`, `release`, `release-universal` (macOS arm64 + x86_64), `tsan` and
  `asan` (below), and `windows-debug` / `windows-release` (MSVC + Ninja from a developer
  prompt). CMake 3.25+.
- **The Linux release** is built in a container on Ubuntu 20.04 with GCC 13 and static
  libstdc++ (`scripts/release-linux.sh`, "Release packages" below): glibc 2.30+.
- **Toolchain minimums [PROPOSED]**: GCC 10, Clang with libstdc++ 10 or libc++, MSVC 19.29
  (VS 2019 16.10), AppleClang from Xcode 13. A configure-time check stops older ones. Ubuntu
  20.04 builds with its `g++-10` package (checked in Docker, 2026-09). That Linux release
  binary needs **glibc 2.29+** and **GLIBCXX_3.4.26** (libstdc++ from GCC 9), measured on
  x86_64 and aarch64 (2026-09), so Debian 10 and RHEL 8 (glibc 2.28) can't run it
  **[OPEN]**.
- SDL is built static with the subsystems we don't use switched off: audio (miniaudio
  does that), GPU, render, camera, joystick/gamepad, haptic, HIDAPI, sensor, OpenGL ES,
  Vulkan, Metal, offscreen and KMSDRM. Video, events, power, dialog and tray stay on. On
  Linux, configure stops unless SDL found OpenGL and both X11 and Wayland, so a missing
  dev package can't produce a binary without a video backend.
- Release builds dead-strip unused code and strip symbols (§2.5).
- Tests use **doctest**, with **trompeloeil** for mocks where they help. `ctest` runs two
  entries from one binary: `flipsid_tests` (never needs HVSC) and `flipsid_hvsc_tests`,
  which finds HVSC via `$FLIPSID_HVSC_DIR` or a `C64Music/` above the source dir. The
  binary exits with **77** when every HVSC test that ran skipped itself (no HVSC, or a
  partial copy that lacks a tune), which ctest reports as **Skipped**; a failure still
  fails.
  - Engine and player tests use tiny hand-made PSIDs built in memory. Device tests use
    miniaudio's null backend, which runs in real time. Player tests compare the stream
    sample by sample with reference renders (reSID repeats exactly; reSIDfp gets
    thresholds, §2.4). Bit-exact comparisons between two sessions use classic reSID,
    because reSIDfp's process-wide dither table makes its sessions differ.
  - Library tests write a small fake HVSC into a temp folder
    (`tests/fixtures/fake_collection.h`); panel tests drive ImGui headless
    (`tests/fixtures/headless_imgui.h`); player helpers are in `tests/fixtures/player_rig.h`.
  - Tests that need the C64 ROMs sit in the hvsc suite and find them in
    `$FLIPSID_ROM_DIR` or a `roms/` folder in or above the source tree.
  - `FLIPSID_TEST_REALTIME=0` turns the pure real-time checks (no underruns, render load
    below 100 %) into messages, for loaded or shared machines; sanitizer builds skip them
    anyway, and give the song-end and seek tests more time (TSan emulates at about half
    real time). CI doesn't set it yet (Open questions).
  - The HVSC library test's time targets (§3, "Library as built") only warn: under load
    they failed once (a Docker warm start of 0.36 s against 0.3 s).
  - **Engine-switch tests and the sink's speed** (#234, #464, 2026-11-16): a live engine
    switch recreates the session up to the heard position, so its new session has to
    emulate faster than the ring is consumed. The test sink (`RingSink`) drains at a
    chosen multiple of real time; the switch tests use `switchSinkSpeed`
    (fixtures/player_fixture.h): 1.0 in an optimised build (as a device), 0.5 in a debug
    build, whose engines run at about real time (the catch-up was marginal: 1 run in 3
    under load, and the chip-reset test every time on an i9 laptop's debug build, where it
    had a 4× sink), 0.15 under sanitizers. Reproduced with 16 busy loops on the 8-core M2
    (2 of 2 runs failed), 0 of 12 after. Under that load a plain 10 s load wait elsewhere
    can still time out: that's the load, not the player.
  - 365 test cases plus 10 HVSC ones (2026-09-28; M1 had 165 + 2). At M1, Release ctest
    took ~15–20 s and Debug ~45–70 s (Mac mini M2 and Linux Docker), mostly player tests
    that wait in real time; not re-measured since.
  - The Linux Docker check runs the hvsc suite too when the main checkout is mounted,
    since `C64Music/` and `roms/` are inside it (22 s). From a git worktree it skips, and
    because the worktree's `lib/` entries are symlinks to the main checkout, Docker also
    needs `-v <main>/lib:<main>/lib:ro`. Remove such a worktree only after unlinking them
    (done to be safe; not checked whether git would follow them).
- **Sanitizers**: the `tsan` and `asan` (ASan + UBSan + LSan) presets are Debug at `-O1`,
  because at `-O0` TSan emulates slower than real time. Run them on Linux (checked in the
  Ubuntu 20.04 Docker image, g++-10, `--security-opt seccomp=unconfined`): on the
  development Mac (macOS 26, AppleClang 17) TSan segfaults and ASan hangs even on hello
  world (cause not verified; ASan hangs in its own start-up, in
  `__asan::InitializeShadowMemory`, before `main()`, seen again in M2).
  `tests/sanitizers/tsan.supp` suppresses only libresidfp's noise race (§2.4). GCC 10's TSan reports false races on
  timed waits, so every timed wait goes through `flipsid::waitFor`
  (`core/common/timed_wait.h`), which waits on the system clock in TSan builds; that took
  the reports from 162 to 0 (2026-09-28). At M2's end TSan and ASan runs in Docker had no
  reports. Two player tests ("switches engines while paused, where it paused" and
  "switches engines seamlessly after a forward seek") failed 1 run in 8 under TSan while
  other Docker builds ran, and passed 8 of 8 on an idle machine: load sensitivity, not a
  regression, as far as checked.
- **Windows without Windows**: a MinGW-w64 GCC 12 cross build in Docker (Debian bookworm)
  builds everything; all 165 test cases passed under wine 8 at M1, and after M2's fixes
  (2026-09-28) the build has no warnings and its Windows test groups pass. These Docker
  images are local; no Dockerfile is in the repo.
- **Windows, MSVC** (#350, 2026-10-13): the first MSVC build and the first run on real
  Windows. Windows 11, VS 2022 17.14 (MSVC 19.44, its own CMake 3.31 and Ninja 1.12),
  x64, system code page 932 (Japanese). After the fixes below both presets build with no
  warnings in our code, and Release ctest passes (944 test cases, 272 s; Debug 411 s).
  The app starts (first frame 215–223 ms), plays through WASAPI with 0 underruns, opens a
  tune with Japanese and Finnish letters in its path, and plays on an Ultimate 64 Elite
  (firmware 3.15a). `ci/build.ps1`, `scripts/run.ps1` and the tools ran too. **Not
  tested**: a HardSID 4U (no unit; libusb starts and reports hotplug), the file dialogs
  and anything else that needs clicking, Windows 10, and a clean machine without
  Visual Studio.
  - What stopped the build: libarchive 3.8.9's configure ("libgcc not found" where the C
    library has no `regcomp`; `POSIX_REGEX_LIB` is now `NONE`) and its missing `bcrypt`
    link; libusb's UTF-8 `strerror.c` under code page 932 (third-party targets get
    `/utf-8` now); and three constructs MSVC rejects (a `std::array` iterator taken as a
    pointer, a pointer to a using-declared overloaded member, a friend function returning
    `auto` used to reach private members).
  - `/Zc:preprocessor` for our targets: with the traditional preprocessor trompeloeil
    v49's `IN_SEQUENCE()` doesn't compile once `__cplusplus` says C++20. Windows SDKs
    before 10.0.20348 warn in their own headers with it (not tried).
  - Warnings: `/W4` less C4127 and C4702, which the other compilers' sets have no match
    for, and `_CRT_SECURE_NO_WARNINGS`.
  - Two bugs the tests found. A cancelled or failed HardSID test or calibration was
    reported as passed: `endTest(ok && why.empty(), std::move(why))` relied on the order
    of its arguments, and MSVC moves first. And NTFS gives a folder's old time in its
    parent's listing for a while after a file is added, so the scan after a first scan
    listed such folders again and rewrote the cache; the scanner now asks the folder
    itself (the handle it opens for the file ID anyway).
  - Tests that assumed another platform: ImGui's log capture ends lines with CR LF on
    Windows; a refused connect on loopback takes about 2 s; a clock compared whole
    although the render thread stamps it once a loop. The test binary asks for the 1 ms
    timer resolution the app gets from SDL (`timeBeginPeriod(1)`): at the default 15.6 ms
    two player tests missed their windows in about 1 run in 4.
  - Speed, Release, Ryzen 9 5900X, a hand-made one-voice tune (not Commando, so only
    roughly comparable with §2.4's table): reSIDfp resample 15×, reSID resample 17×,
    reSID fast interpolate 73×, Lankila resample 20× real time.
  - `flipsid.exe` is 5,711,872 B, over the 5 MB target (§2.5); it needs no VC++ runtime
    DLL.
  - GCC 12 has `-Wrestrict` turned off (GCC 12 only): its warnings in 5 files are false
    positives in libstdc++'s string code (GCC bug 105329). **[PROPOSED]**
  - Under wine the tests need `LANG=C.UTF-8`, or the ones with non-ASCII folder names fail.
    Under wine a rewritten cache file kept its time, so the service test reads the cache
    instead; folder times in the fake HVSC are set with `SetFileTime` on Windows.
  - MSVC links its runtime statically (`/MT`, every target including SDL), so the Windows
    zip needs no VC++ Redistributable (checked with `dumpbin /dependents`, #350).
    **[PROPOSED]**
  - MinGW keeps the dynamic runtime: `libstdc++-6.dll`, `libgcc_s_seh-1.dll` and
    `libwinpthread-1.dll` would ship next to the exe, and `-static` adds 1.06 MB (measured
    on an earlier build). Whether MinGW is a shipping toolchain at all is **[OPEN]**.
  - MinGW builds without `-fdata-sections`: with it, GCC puts zero-initialised globals in
    `.data$<name>`, which put reSID's zero tables (§2.4) into the file (a 21.6 MB exe).
- **Developer tools** (none shipped):
  - `scripts/run.sh` / `.ps1` build a preset and (re)launch the app: SIGTERM, then SIGKILL
    after 3 s. They match by process name, so they also close instances from other
    worktrees. `scripts/watch-logs.sh` / `.ps1` follow the log (§4.5) from the latest
    launch marker, with an optional substring filter, across relaunches and rotation.
  - `tools/flipsid_render` (`flipsid-render`, built by default, never installed) renders a
    tune through the player's own session code, with every engine option, to 16-bit or
    float WAV. It prints EBU R128 loudness, scales to a target with `--lufs`, and warns
    about full-scale samples inside the engine. Chip presets come with `--preset6581
    default|r2|r3|r4` and `--preset8580 default|r5`; `--curve…`, `--waveforms…` and
    `--bias…` then override them wherever they are on the line (§2.4); the Lankila engine
    has `--lankila-preset6581/8580`, `--lankila6581/8580 name=value,…` and
    `--list-presets` (§2.4, "The Lankila engine"). Its command line
    is a small library (`render_options.cpp`) so the tests parse it. `render_ab.sh`
    renders the A/B set (§2.4) into `out/ab/` (git-ignored).
  - `tools/player_probe` (play, seek and A/B on a real device; `--bench` for speeds;
    `--seek` takes several positions) and `tools/audio_probe` (a sine through
    `AudioOutput`) are manual checks per platform, built only with the tests.
  - `flipsid --self-test` opens a hidden GL window, draws one ImGui frame and checks audio
    through `AudioOutput`. Debug builds add a Debug menu and, on POSIX, signal hooks for
    screenshots and scripted actions (`FLIPSID_SCREENSHOT`, `FLIPSID_DEBUG_ACTIONS`).
    - `FLIPSID_PREF_DIR=<dir>` (debug builds) keeps the settings, layout, log and index
      cache in that folder, so a test run leaves the user's own alone.
    - Actions added in M2: `settings`, `forever`, `browserfilter:<text>`, `reveal:<HVSC
      path>`, `play:<HVSC path>`, `search:<text>` (also brings Search to the front),
      `filter:<spec>` (Search's filters), `sort:<col>[:desc]`, `select:<n>`,
      `playselected`, `filters`.
    - Actions for profiles (#241, §4.2): `ab`, `draft`, `engine`, `save`, `saveas`,
      `revert`, `restore`, `asksaveas`, `askdelete`, `askrestore`, `advanced`, `picker`, `stereo`, `clock`;
      `filtercurves` opens the Filter curves panel (#248).
    - Actions for HVSC's download and update (#181, §8.1): `hvsc` (the window),
      `hvsc:check`, `hvsc:update`, `hvsc:cancel`, `hvsc:folder:<folder>`, `hvsc:status`
      (logs the updater's state), `firststart` (the dialog), `firststart:folder:<folder>`,
      `firststart:use:<folder>`, `firststart:download[:<folder>]`, `firststart:skip`;
      `hvscfolder` is Help > Open HVSC Folder. `asktrash:<file>` and `trash:<file>` are a
      custom tune's Move to Trash, asked first or Shift-clicked. `mixertest` is the first
      mixer's Test (#432), `mixerfade` its Fade out / Fade in (#441).
    - With `FLIPSID_SCREENSHOT` set, the app keeps drawing while another window covers it.
      A signal sent before a freshly linked binary has finished its slow first launch
      kills the app.
    - For staging: `front:<window>` (any window to the front), `header:<window>:<header>:on|off`
      (a collapsing header's state), `settings:<page>`; `FLIPSID_NO_DEBUG_MENU=1` hides the
      Debug menu and `FLIPSID_NO_HOVER=1` makes ImGui see no mouse (no hover, no tooltip,
      the real cursor untouched). **`scripts/promo-shots.sh`** (#349, 2026-11-16) uses
      these to retake the website's and README's screenshots in one go: four scenes (the
      hero in the flipSID theme, Engine and the filter curves in Alumni, the Browser by
      folder with two playlists and Output in DOTT with the built-in chip banner, a search
      with Tune Info in SID chip; the user's choice) at 1× (`FLIPSID_LOW_DENSITY`) and 2×,
      1282×829, each from a fresh settings folder made from a template (the first run's
      index cache seeds the rest: 4.5 s to 0.05 s), as lossless WebP for the website's
      `static/images/` and the 1× hero as PNG for the README. No 1.5× take on macOS; the
      website serves the 2× to those screens.
- **CI [PROPOSED]** (GitLab, `.gitlab-ci.yml` + `ci/`): one job per platform builds a
  release preset, runs `ctest` and keeps the app plus `COPYING` as a 2-week artifact.
  **Not running**: CI/CD is disabled on the GitLab project (user request), and the files
  are kept, inert. Builds are checked locally on each platform. Which CI system, and
  when, is #132, reset to its start on 2026-10-14 and not important yet (user decision)
  **[OPEN]**.

  | Job | Runner | Preset | Starts |
  |---|---|---|---|
  | `linux` | `ubuntu:20.04` + GCC 10 (hosted, x86_64) | `release` | automatically |
  | `windows` | `saas-windows-medium-amd64` (VS 2022 Build Tools) | `windows-release` | automatically on `main`, manually in merge requests |
  | `macos` | `saas-macos-medium-m1`, `macos-26-xcode-26` | `release-universal` | manually (needs Premium, see Open questions); CI/CD variable `FLIPSID_MACOS_CI=1` makes it automatic |

  - Jobs only run when a build input changed (sources, CMake, `lib/cmake/`, the fetch
    scripts, `ci/`), so docs-only pushes cost nothing. The group's Free tier has 400
    compute minutes a month; Linux and Windows count 1×, macOS 6×.
  - Externals are fetched with `lib/fetch_externals.*` over HTTPS (CI has no SSH key).
    Linux and macOS cache the clones (~750 MB) per job, keyed on the fetch scripts; Windows
    clones every run, because the hosted Windows cache is reported to take minutes (not
    measured here).
  - Linux and macOS install CMake **4.0.3** from pip, the version the local checks used,
    so a CMake release can't change the build unannounced.
- Packaging via CPack: DMG (macOS), zip/installer (Windows), AppImage/tarball (Linux).
- **Release packages, first version** (2026-10-15, user direction; built on Windows):
  `scripts/release.ps1` and `scripts/release.sh` (the same options and steps; the .sh
  runs on Windows from Git Bash too) check the clones, git and a tree without uncommitted
  changes to tracked files, set up MSVC on Windows as `run.*` do, then configure, build
  and test the platform's release preset (`windows-release`, `release-universal`,
  `release`), and call `cmake/package_release.cmake` (`cmake -P`, so the packaging itself
  is one script on every platform) **[PROPOSED]**:
  - Into `build/dist/`: `flipSID-<version>[-dirty]-<platform>.zip` and a `.sha256` file;
    platforms `windows-x64`, `macos-universal`, `linux-<uname -m>`. No commit in the name
    from any commit (user decision, 2026-10-26; until then a build of anything but the
    tag `v<version>` got `-g<commit>`): README.txt says which commit it is.
  - **Versions** (`project(VERSION)` in the top `CMakeLists.txt`): 0.1.0 went to the
    private testers on 2026-10-15; 0.2.0 from 2026-10-25 (user decision), for what came
    after it. `v0.1.0` tags 698ee8a, the last commit of 2026-10-15; `v0.2.0` tags cb39c66
    (2026-10-26), whose Linux package came from the container build. 0.2.1 from
    2026-10-27 (user request): #420 and #421's fixes, for the Linux release. 0.2.2 from
    2026-10-27 (user request): Windows HardSID support (#361's no-driver and timer parts,
    the bandwidth detection), #423's fix, #348 and #424, for the Windows release. 0.2.3
    from 2026-10-28 (user request): #429's fix, subtune authors, Move to Trash and Help >
    Open HVSC Folder, for a macOS release. 0.2.4 from 2026-10-28 (user request): the
    fade-outs (#431) and the X Air mixer fader (#432), for an event's tests on macOS and
    Windows.
  - The zip holds one folder: the app (with `themes/` beside it, or inside
    `flipSID.app`), `README.txt` from `assets/dist/README.txt.in` (version, commit and
    date, getting started, keys, what's where, where flipSID keeps its files, HardSID
    setup, command line), `CHANGELOG.txt` from `CHANGELOG.md` (0.1.0 on; user request,
    2026-10-26), `COPYING.txt` and `licenses/`. Texts get CRLF on
    Windows. The GPL goes in as `COPYING.txt` (user decision, 2026-10-15): Windows has no
    program for a file without an extension. The repository keeps `COPYING`.
  - **A private preview** (user decision, 2026-10-15): until the first public release
    README.txt opened with a boxed notice, "PRIVATE PREVIEW BUILD - PLEASE DON'T SHARE IT",
    saying the GPL would allow passing it on but it isn't ready for general use yet.
    **0.3.0 is the first public build** (2026-11-03): the notice is off by default, and
    `-DPREVIEW=ON` to `package_release.cmake` puts it back; the scripts don't pass it.
  - **The source as its own zip** (user decision, 2026-10-15; it was `source/` in the
    package, with only the GPL and LGPL libraries): `flipSID-<version>[-dirty]-source.zip`
    beside the packages, without a platform in its name since it is the same for all. It
    is the repo (`git archive` of the commit) with every `lib/` clone at its pin
    (`git archive` of each, test-only doctest and trompeloeil too) in `lib/`, so it
    configures and builds offline as a checkout does after `fetch_externals`: one
    download is the complete source of the release, whatever the licence of each part.
    44.3 MB (SDL3 17 MB, libarchive 7.7 MB, miniaudio 4.6 MB). Text is LF whatever the
    host's `core.autocrlf` (the `lib/cmake` patches and hashes expect it); symbolic links
    become copies of their file (libusb's `README.md`), as `cmake -E tar` leaves them
    out of a zip. Submodules (libsidplayfp's, miniaudio's) aren't built and aren't in
    it. A tree with uncommitted changes is refused; `--allow-dirty` packages them anyway
    (`git stash create`), named `-dirty`. An edited `lib/` clone is refused the same
    way. README.txt and the licence index name the zip. Built from, unpacked, with the
    `windows-release` preset: works (on Windows, unpacked under a short path: the build
    tree's paths pass 250 characters in a deep folder).
  - **Debug symbols beside the package** (user decision, 2026-10-15): Release is
    compiled with debug info (`-g`, MSVC `/Zi`), and `flipsid_configure_app` splits it
    off so the app ships as stripped as before: macOS `dsymutil` to
    `flipSID.app.dSYM`, then `strip -S` and an ad-hoc `codesign` (strip breaks the
    linker's signature); Windows `/DEBUG /PDBALTPATH:%_PDB%` with `/OPT:REF /OPT:ICF`
    writes `flipsid.pdb`; Linux/MinGW `objcopy --only-keep-debug` to `flipsid.debug`,
    `strip --strip-all` and a `.gnu_debuglink`. The packager makes `<name>-symbols.zip`
    (with a `.sha256`) beside the zip: the full package again with the symbols beside the
    app and a line for them in its README.txt, so one download runs and debugs the
    release (user decision, 2026-10-15; it was the symbols alone). Kept with the release,
    not handed out.
    Measured on macOS arm64: the app 5,085,008 bytes (+5 KB, the full signature), no
    build paths in it, the `.dSYM` 54 MB with the same UUID, and `atos` turns an address
    into `flipsid::App::requestQuit(bool) (app_ultimate.cpp:272)`. Windows and Linux are
    written, not run.
  - **Crashes** (2026-10-15): README.txt asks for the log (and `.log.1`), and on macOS
    the newest `flipSID-<date>.ips` in `~/Library/Logs/DiagnosticReports`; Help > About
    opens the log folder. A handler of our own (a minidump on Windows, a backtrace in the
    log elsewhere) is #360.
  - **First start on an unsigned build** (user decision, 2026-10-15): README.txt says
    what to do. macOS: Apple "could not verify" it takes Privacy & Security > Open
    Anyway; "is damaged" (a broken seal) takes `xattr -cr flipSID.app`. Windows:
    SmartScreen's "More info" > "Run anyway". The dialogs themselves weren't seen here
    (they need a downloaded copy); `spctl` rejects a quarantined copy, as expected.
  - **The macOS signature** (2026-10-15): the build's ad-hoc `codesign` of the
    executable seals the whole bundle, but only when the app links: a theme or ROM
    copied in by a later build breaks the seal (checked: "a sealed resource is missing
    or invalid"), and a downloaded app with a broken seal is "damaged". The packager
    signs the staged `flipSID.app` again, ad-hoc, and fails unless
    `codesign --verify --deep --strict` passes; the UUIDs still match the `.dSYM`.
    Ad-hoc or a self-signed certificate only changes which warning a tester sees, not
    whether there is one: only a Developer ID certificate (Apple Developer Program, as
    an individual) with notarisation opens without Open Anyway. A self-signed one
    would keep macOS's permissions (e.g. local network) across updates, which ad-hoc
    (identified by its hash) doesn't. Which to get is the user's. **[OPEN]**
  - **`licenses/`**: each shipped library's own license file (SDL3, Dear ImGui, ImPlot,
    miniaudio, yyjson, libebur128, libsidplayfp, libresidfp, resid-fp 0.1.1,
    libarchive, liblzma, FreeType, libusb except on macOS) and the two embedded fonts, with an
    index of names, versions (`git describe` of each clone) and SPDX ids, and the data
    credits (the filter curves, the presets, the ROMs). reSID has no file of its own; it's
    GPL like COPYING. Packaging fails when a `lib/` clone that isn't test-only has no
    entry (#243).
  - Windows, 2026-10-15 (`31234d5`): the zip is 5,769,356 bytes (exe 6,078,464, source
    zip 2,694,988); `release.ps1` with the tests took 287 s, `release.sh --skip-tests`
    from Git Bash 5 s on a built tree. The unpacked exe started (`--version`).
  - macOS, 2026-10-15 (`6f0a437`): `release.sh --skip-tests` from an empty
    `build/release-universal` took 255 s; the zip is 8,266,782 bytes. Unpacked: a
    universal binary (x86_64 and arm64) of 10,765,800 bytes, about 5.4 MB an
    architecture, twice the single-architecture size budget by design; no libusb symbols
    in it (IOKit, §7.3); five theme folders; `--version` ran.
  - macOS, 2026-10-15 (`dbc4a88`): `release.sh` with the tests took 413 s; the zip
    5,698,919 bytes, `-symbols` 39,185,040, `-source` 44,197,219. Unpacked with
    `ditto` (as Finder does): sealed, `codesign --verify --deep --strict` passes,
    `--version` runs, the `.dSYM` UUIDs match both slices. The source zip, unpacked,
    built the `release` preset and passed its tests.
  - **Linux, 2026-10-26** (`8ae28b1`): `release.sh` on the user's Garuda (GCC 16, glibc
    2.44) made a package that needed glibc 2.44 and GLIBCXX_3.4.35, so it ran on rolling
    distributions only. Hence **`scripts/release-linux.sh`** (user decision: 20.04 with a
    newer GCC as long as it runs there, else 22.04): Podman (or Docker) builds
    `scripts/linux-build/Containerfile` (Ubuntu 20.04, GCC 13 from the toolchain PPA,
    CMake 3.31.6 checked against Kitware's SHA-256 list) and runs
    `scripts/linux-build/build.sh` in it: a clone of HEAD with the `lib/` clones copied in,
    `release.sh` with `LDFLAGS="-static-libstdc++ -static-libgcc"`, the zips to
    `build/dist-linux/`. The result needs GLIBC_2.30 at most and links libc, libm, libdl
    and libpthread only; the binary is 9,956,160 bytes (the host build's 10,086,384), the
    zip 4,872,347. `--version` ran in bare Ubuntu 20.04, Debian 11 and Ubuntu 24.04
    containers, and `--self-test` passed in Ubuntu 20.04 under Xvfb (X11, Mesa 21.2
    llvmpipe, OpenGL 4.5). 20.04's wayland-scanner (1.18) prints "validity error" lines for
    SDL's newer protocol files; they don't stop the build.
  - **Linux aarch64, 2026-11-15** (`68631a2`, #337): `release-linux.sh` under Docker
    Desktop on the M2 (the image takes Kitware's aarch64 CMake as it is): the build with
    the tests took 754 s; the zip is 4,719,289 bytes, the binary 9,577,536, `-symbols`
    56,170,648, `-source` 48,179,777. All 1162 test cases passed in the container
    (libarchive, liblzma and the hvsc unpack/download/install tests among them; the HVSC
    suite skipped, no C64Music there). The package ran in a bare `ubuntu:24.04` container
    under Xvfb (Mesa 25.2 llvmpipe, OpenGL 4.5): `--version`, `--self-test`, and a full
    first run: the HVSC question, Continue (xdotool), the 85 MB download in 100 s,
    unpacking in 20 s, 61,157 tunes indexed; FreeType text at 1×. Links libc, libm, libdl
    and libpthread only. Two things the script now handles: the copied `lib/` brought the
    host's LF `fetch_externals.cmd`, which 20.04's git 2.25 counted as a change against
    its `eol=crlf` attribute and failed `release.sh`'s clean-tree check (`git checkout --
    lib/` after the copy); and the compiler was killed building `tests/ui_test.cpp` with
    eight jobs in Docker Desktop's 4 GB VM (`build.sh` now takes one job per 1.2 GB, or
    `CMAKE_BUILD_PARALLEL_LEVEL` from the caller). Linux x86_64 with these libraries:
    not rebuilt since they came (MSVC is #350's).
  - Not yet: Developer ID signing and notarising,
    an installer, a DMG or AppImage, and the CI using the script (its `dist/` lacks
    `roms/` and `themes/`).
  Already in M1:
  - macOS builds the bundle `flipSID.app` (executable `flipSID.app/Contents/MacOS/flipSID`),
    bundle id `com.dahliazone.flipsid` **[PROPOSED]**. Its Info.plist sets Retina support,
    automatic GPU switching (the integrated GPU on dual-GPU Macs), minimum macOS 11 and the
    music category. **SID files and flipSID** (#163, user decision 2026-11-16: flipSID
    offers itself as an opener and leaves the default to the user; the same day's first
    decision, the default taken without asking, was reversed): Info.plist declares the
    document types, importing `org.sidmusic.sidtune`, the UTI SIDPLAY uses for
    `.sid`/`.psid`/`.rsid` (MIME `audio/prs.sid`, OSType PSID), so Launch Services sees
    one type, and `com.dahliazone.flipsid.mus` for `.mus`/`.str` as an alternate (the
    extension is shared). A file Finder hands over at launch arrives before the first
    frame, when there's no player yet: `openFile()` keeps it as the pending open, like
    the command line's file (found 2026-11-16: it was dropped).
    `platform::registerSidFiles()` registers the bundle (`LSRegisterURL`, so a build tree
    counts), which lists flipSID in Finder's Open With without touching the default
    (checked on macOS 26; Launch Services keeps the default per bundle id, so two copies
    of flipSID resolve to the last registered). `platform::claimSidFiles()`, the Settings
    button, sets the default role handler for the SID type, which prompts no one (the
    browser and mail defaults do; checked: SIDPLAY lost `.sid` to the test bundle
    silently; handing it back from a script didn't take, and the `NSWorkspace` way wants
    a GUI process). Linux: `com.dahliazone.flipsid.desktop`, `flipsid.xml` (the MIME type
    with its globs and magic) and `flipsid.png` ship in the package with install lines in
    README.txt, which is the registration; `claimSidFiles()` runs `xdg-mime default
    com.dahliazone.flipsid.desktop audio/prs.sid` (fork/exec, no shell) and reports when
    xdg-mime or the .desktop file is missing. The entry is named for the app id
    (freedesktop's reverse-DNS convention): SDL sets the Wayland `app_id` and the X11
    `WM_CLASS` class from `SDL_SetAppMetadata`'s identifier, and the desktop matches the
    window to its entry by that name (#558: as `flipsid.desktop`, KDE Plasma on Wayland
    showed a generic icon and "- flipSID" in the task bar). `StartupWMClass` says the
    same for X11 desktops that look there. Windows: per-user registration under HKCU (a
    ProgID `flipSID.sid` with the open command and icon, `OpenWithProgids` on the three
    extensions, `Applications\flipsid.exe` for "Open with", `Capabilities` and
    `RegisteredApplications` for Default apps); the extension's default is set only when
    the user asks, and only where no program has it. Windows 10/11 keep the
    user's choice hashed, so an extension another program owns stays with it until the
    user picks flipSID, and Settings has a "Default Apps..." button
    (`ms-settings:defaultapps`); unverified from the Mac. **When**: the registration at
    start, when `playback.sidFilesRegisteredBy` isn't this executable's base path: the
    first start, and a start from a new place (an install after a build, a new version
    elsewhere); silent. Also on Windows whenever the registration isn't there for this exe
    (`sidFilesRegistered()`: the open command, the three Open with entries,
    RegisteredApplications), though the settings say it was done: settings copied to
    another computer, or the registration removed (user test, 2026-12-13); the log says
    which. macOS and Linux have nothing of flipSID's to check. The default only from Settings > System > "Make flipSID the
    Default" (until 2026-12-13 "Open SID Files with flipSID"; reworded at the user's
    request, as the question was; where flipSID is the default already, the section says so
    instead of offering the button, read when Settings opens, after the button and when
    flipSID has the focus back, e.g. from Default apps; Windows keeps "Default Apps..."
    there), with the status bar saying "flipSID now opens .sid files.", or from the
    question below. Not for a scripted run.
    **Asked once** (user rule 2026-12-09, found testing on Windows: the registration made
    flipSID the .sid default unasked, as no program had .sid): "Make flipSID the default
    for SID files?" (Yes / No, Escape is No; worded so since 2026-12-13, the user asking
    for plainer text: what a double-click does then, on Windows that Default apps may
    open, and that it's asked once), a modal at a start after the first start's HVSC
    question, release builds only, not when the settings file couldn't be read.
    `playback.sidFilesAsked` keeps that it was answered, whatever the answer; quitting
    without answering asks next time. Yes claims them (`claimSidFiles()`); on Windows,
    where another program has .sid, Default apps opens. Before asking, a default an
    earlier flipSID set unasked (HKCU `.sid`'s value being `flipSID.sid`) is taken back
    (`undoUnaskedSidDefault()`), so the answer decides. All three extensions stay in
    "Open with": `.sid` is the common one; `.psid` and `.rsid` are rare but are SID files
    and cost nothing there. `.mus`/`.str` aren't registered on Windows (other programs
    use those names). Taking it back can't tell an unasked default from one the user
    set with Settings' button in an earlier version (the same value): such a user loses
    it until they answer Yes, which the question makes plain. A later claim where flipSID
    has the default already says so instead of sending the user to Default apps.
    Seen on Windows 2026-12-09 (release build): the old default taken back, the
    question shown after start, unanswered at quit so asked again. Yes and No are for the
    user to try.
    **On Windows the claim asks the shell (#607, fixed 2026-12-13)**: with another
    program picked by the user (Open with > Always, a `UserChoiceLatest` key), Yes and
    Settings' button both said "flipSID now opens .sid files." while the shell still
    opened them with the other program, as `claimSidFiles()` went by HKCU's and HKCR's
    `.sid` value, which a user choice overrides. It now only registers flipSID (no default
    value written any more: Windows 11 ignored it, and the next unasked start took it back
    as an old flipSID's, logging that it had) and then goes by `sidFilesDefault()`: unless that says flipSID, Default apps opens,
    from the question's Yes and from Settings' button alike (which before only said to
    go there). A registry-only default for a new extension wasn't honoured at all on that
    Windows 11 build (the shell gave OpenWith.exe). Seen on Windows 11 with IrfanView the
    user's choice: Yes and the button open Default apps; with flipSID picked there, the
    button says flipSID opens them. Open with and Default apps named the app "flipsid.exe"
    until #608 (2026-12-13): the exe had no version resource, so the shell fell back to
    the file name. It has one now (`FileDescription` "flipSID", the version, the
    copyright; `apps/flipsid/windows/flipsid.rc.in`), and the registration adds
    `FriendlyAppName` "flipSID" under `Applications\flipsid.exe` and the ProgID's open
    verb. Windows' name cache (`MuiCache`) then held "flipSID" for the exe.
    **Default apps opens at flipSID's own page** (user test 2026-12-13: the bare page
    `ms-settings:defaultapps` left them at the top of a long list, with nothing saying
    what to do): `ms-settings:defaultapps?registeredAppUser=flipSID`, the name under
    `RegisteredApplications`, lists .sid, .psid and .rsid with the program each has, one
    click from choosing flipSID; the status bar says to choose flipSID for each one not
    set to it. Windows 10 ignores the parameter (the bare page). Seen on Windows 11.
    **Not where flipSID opens them already** (user rule 2026-12-10, found on Linux: a
    double-click in Dolphin started flipSID, which then asked): after the take-back,
    `sidFilesDefault()` says who opens them, and when it's flipSID for sure the question
    is answered for good (`sidFilesAsked` set, the log says why). Another program taking
    them later was the user's doing, so it isn't asked then; Settings' button stays. Who
    opens them, by platform:

    | Platform | Asked | flipSID's when |
    |---|---|---|
    | Windows | `AssocQueryStringW(ASSOCSTR_PROGID)` per extension, UserChoice included | all of `.sid`, `.psid`, `.rsid` give `flipSID.sid` |
    | macOS | `LSCopyDefaultRoleHandlerForContentType(org.sidmusic.sidtune)` | it's the bundle id |
    | Linux | our reading of freedesktop's mime-apps rules (`xdg_mime.h`): the `mimeapps.list` files by precedence (`$desktop-` first, config before data folders), then the installed entries, less removed and hidden ones | the default is ours, or with none set ours is the only entry that opens `audio/prs.sid` |

    macOS and Linux go by the file type, which all three extensions map to (Info.plist's
    `org.sidmusic.sidtune`, `flipsid.xml`'s globs); Windows by extension. Linux doesn't
    use `xdg-mime query default`: on KDE Plasma 6 it named flipSID while
    `mimeapps.list` and GIO named another program (2026-12-10). Checked on Linux
    (2026-12-10, release build): another program's default asks; two programs and no
    default asks; flipSID's default, or flipSID the only one, doesn't. Windows and macOS
    compiled only there: unverified.
  - Windows builds a GUI-subsystem exe with no console. It borrows the parent console only
    for `--help`, `--version`, `--self-test` and command-line errors. **[PROPOSED]**

### 2.3 Modularity

- **No dynamic plugins.** They save well under 1 MB on disk and essentially no RAM
  (unused code isn't loaded into memory until it runs). They'd cost a stable C interface,
  ImGui context sharing across DLLs, shared libsidplayfp/SDL, and signing and packaging per
  platform. GPL applies to plugins anyway.
- Every feature is a **static library with a narrow interface** (core/common, core/log,
  core/settings, core/engines, core/player, core/output, core/library, core/songlengths,
  core/profiles, core/playlist, core/sidstate, ultimate, recording, visuals, ui,
  platform; §3). This keeps boundaries clean without a plugin interface. Planned for
  USB SID output (§7.3) **[PROPOSED]**: core/sidout and hardsid.
- **No compile-time feature flags for now.** Every feature is always built. Advanced
  features stay out of the basic player's way in the UI: they appear only after they're
  enabled or configured (e.g. an Ultimate device added in settings). Flags can be added
  later if a minimal build is ever wanted.
- **Ultimate control is core**: it's small and it's an output target.
- Estimated extra size: Ultimate control ~50–100 KB, recording ~0.4–0.5 MB (mostly
  libFLAC), USB SID output ~120–140 KB per architecture (libusb
  80–100 KB plus about 40 KB of ours; an estimate, §7.3). On macOS libusb's part goes
  and an IOKit transport of ours comes instead (not measured).

### 2.4 Emulation engines

Findings from looking at DeepSID's source (2026-09):

- **DeepSID's JSIDPlay2 handler**, which many people find sounds best, runs JSIDPlay2's
  Java port of **Dag Lem's classic reSID 1.0** (not reSIDfp), with the stock
  `FilterAverage6581`/`FilterAverage8580` presets (6581 bias 0, 8580 linear filter at
  12500 Hz), **interpolating sampling without an anti-alias sinc**, 48 kHz output and
  triangular dither. There's no reverb or delay. 2SID/3SID tunes get 30/70 panning plus a
  ~10 ms Haas delay; mono tunes stay centred.
- DeepSID's default "WebSid" handler is Jürgen Wothke's own emulator; its "reSID (BETA)"
  handler is actually libsidplayfp's reSIDfp 2.8.
- **libsidplayfp 3.x dropped the reSID builder** (only residfp, sidlite, exsid, usbsid
  remain). Version 2.16 still has it.
- libsidplayfp 3.x also moved reSIDfp into a separate library, **libresidfp**, and its
  API renders each SID into its own buffer (`play(n)`) and mixes with `mix()`. `play(n)`
  runs *n* scheduler events, not CPU cycles, so the samples per call vary (e.g. 212–232
  for `play(5000)`), and `getBufSize()` isn't a hard upper bound (the VIC-II can stall the
  CPU and schedule its next event dozens of cycles ahead). `initMixer()` has to be called
  again after every `load()` or `config()`.
- More libsidplayfp 3.x facts: `SidConfig` has no `fastSampling`; the reSIDfp builder has
  no filter switch (`sidplayfp::filter()` does it); `initMixer()` with no tune loaded is
  undefined behaviour; a CPU jam throws inside `play()`. `play()` resets each chip's
  buffer and the mixer keeps no state, so a fast-forward can skip `mix()`.
- The first `config()` builds the 6581 filter tables (about 130 ms in Release), once per
  process. Render speeds are in the table below.
- **reSIDfp isn't bit-reproducible.** libresidfp dithers every voice on every clock, in
  the render path, with noise from one 1024-entry table per chip model whose index is a
  plain (non-atomic) member of a process-wide singleton. Every reSIDfp chip in the process,
  on any thread, steps that index, and so do the six (6581) or four (8580) threads that
  build the filter tables, which dither their entries from it too. So a render depends on
  what ran before in the process, and even two fresh processes differ. Measured over 60 s
  in fresh `flipsid-render` runs (2026-09-27): Commando by at most 6 LSB, but Wizball
  subtune 2 (resonance 15) by up to 1,700 LSB (5 % of full scale) at the peak, 40–70 LSB
  at the 99.9th percentile, the difference 51–58 dB below the signal. The player's render
  thread and its worker race on the index; that's benign (it's masked to 0..1023) but
  formally a data race on the real-time path. Tests use thresholds, and TSan suppresses
  it (upstream bug, 2026-09).
- On macOS, `SidTune` must be given `separatorIsSlash = true`, or it treats `:` as the path
  separator (a classic Mac OS leftover).
- JSIDPlay2's own reSIDfp is Antti Lankila's original model with presets such as
  `FilterAlankila6581R4AR_3789`. libsidplayfp's reSIDfp has since moved to a newer model
  (Leandro Nini), so those presets can't be copied over as numbers. flipSID plays them on
  that old model, the **Lankila engine** (#240, below); fitting them onto reSIDfp and
  reSID is #239.

Plan and status:

- Base on **libsidplayfp 3.x** for the newest reSIDfp (6581/8580 filters, combined
  waveforms, `dacLeakage`, `offset6581`, …). Built (M1).
- Add a **classic reSID 1.0 engine** through our own `sidbuilder` (vendored reSID 1.0 plus
  the builder from libsidplayfp 2.16). Built (M1), see below: first with Dag Lem's
  `filter.cc` (the JSIDPlay2/DeepSID sound), since 2026-09-27 with VICE's
  `filter8580new.cc` (user decision, §10).
- Sampling option **interpolate** (no sinc) vs. **resample**, and optional **triangular
  dither**. Built (M1); dither on reSID only.
- An 8580 "Light / Average / Dark" option for reSID (a linear filter at 13400 / 12500 /
  11700 Hz) belonged to `filter.cc`. With `filter8580new.cc` the 8580 bias does that job
  (−2000 mV comes close to `filter.cc`'s curve, below). Offering `filter.cc` as well is a
  later option (#204, §8).
- Multi-SID stereo defaults like JSIDPlay2's (§8).
- The default engine gets picked by A/B listening. `tools/flipsid_render/render_ab.sh`
  renders nine tunes (Commando, Monty on the Run, Wizball, Arkanoid, Cybernoid II, Last
  Ninja, Laxity's Close to You and Jammer's Advanced Chemistry on the 8580, LMan's Blade
  Runner on two 8580s), 60 s each with both engines (resample, default filter settings),
  matched to −21 LUFS, into `out/ab/`, with a blind X/Y copy and `KEY.txt`. In the app,
  the Engine panel's "Compare with" buttons switch engines (§4.2, §5; Tab until
  2026-10-06). `render_ab.sh` still renders only reSIDfp and reSID.
- **Default engine: reSIDfp** (user decision, 2026-10-05, §10). In the A/B set it was
  clearly better on a couple of tunes, and classic reSID's default filter settings are
  off. Classic reSID stays as the second engine, selectable per profile.
- A **third engine, Lankila** (Antti Lankila's original resid-fp with its community
  presets), since 2026-10-06 (below). **[PROPOSED]**
- A **fourth engine, reSIDfp-grue** (the VICE fork's libresidfp with Grue's chip work and
  chip profiles of real 6581s), since 2026-12-15 (below). **[PROPOSED]**

#### Classic reSID as built

- VICE's reSID (`3bf8eff`, the commit libsidplayfp 2.16.1 bundles) is built by
  `lib/cmake/resid` and driven by our own builder (`flipsid::ReSIDBuilder`, ported from
  libsidplayfp 2.16.1). Its `filter8580new.h/.cc` and `sid.cc` are identical to VICE
  trunk's in 2026-09 (their latest change is r45734, 2025-08).
- **Filter: `filter8580new.cc`** (`NEW_8580_FILTER=1`, configure's default), as VICE and
  libsidplayfp 2.16 build it: Leandro Nini's transistor-level 8580 model plus his 6581
  changes (input noise, filtered voices scaled by 0.93 in the mixer, resonance tables).
  sid-device builds an older, locally changed copy, which sounds different and takes
  different 8580 bias values (below). User decision 2026-09-27 (§10); M1 built Dag Lem's
  `filter.cc`, which JSIDPlay2 ports. Offering both is #204 (§8).
- **What changed**, measured as the band-pass peak on noise (SID Tester style sweep,
  resonance 0, so a small-signal test; `filter.cc` built from the same clone for the
  comparison, 2026-09-27):
  - The **6581**'s cutoff against FC and bias is the same as `filter.cc`'s within about
    15 % (FC 1024: 1.9 vs 2.3 kHz at 0 mV, 7.4 vs 7.5 kHz at +500 mV). Bias values carry
    over as far as the cutoff goes; the large-signal differences (mixer, noise, resonance)
    weren't measured.
  - The **8580** is 0.4–0.7 octave brighter than `filter.cc`'s linear filter at bias 0:
    2.1 / 10.0 / 16.3 kHz at FC 256 / 1024 / 1792, against 1.6 / 6.3 / 11.4 kHz. At
    −2000 mV it's within 0.1 octave of `filter.cc` (1.6 / 6.6 / 12.3 kHz). For comparison
    (not the same measurement): reSIDfp's default is 7.2 kHz at FC 1024, and JSIDPlay2's
    fits of real 8580R5s 5.8–6.7 kHz. Fitted to SOASC's 8580R5: −2200 mV (chip presets,
    below).
- **Filter bias**: reSID has one `adjust_filter_bias(volts)` for both models. The 6581
  adds it to its cutoff DAC's output; the 8580 turns it into the gate voltage of its
  integrators' transistors, Vg = 4.80 V × (1.6 + 0.06 × bias). flipSID has **two
  settings**, `residBias6581` and `residBias8580`, in **millivolts**, and each chip gets
  its own model's value. They're the numbers VICE uses: its `src/sid/resid.cc` passes
  mV / 1000 from the setting for the chip's model, with the ranges and defaults in
  `src/sid/sid.h` (VICE trunk r46192, GitHub mirror VICE-Team/svn-mirror, 2026-09):

  | Program | Setting | Unit, default | In flipSID's mV |
  |---|---|---|---|
  | VICE | `SidResidFilterBias`, `SidResid8580FilterBias` | mV, −5000..5000; +500 (6581), 0 (8580) | the same |
  | sid-device (WilfredC64) | "6581 Filter Bias" | 10 mV (UI / 100 = volts), −100..100; 24 | UI × 10 (6581 only; its filter copy differs, below); its 8580s always get 0 |
  | libsidplayfp 2.16 / sidplayfp | `Bias` | volts (the header says mV), one value for every chip; sidplayfp 0.5 | × 1000, on both models (read, not run) |
  | JSIDPlay2 (its reSID port) | filter curve position p, 0.1–0.9 | – ; 0.5 | (0.5 − p) × 2000, `filter.cc`'s 6581 only |

  - **6581 range ±2500 mV** (unchanged): below about −2000 mV the filter is closed at
    every FC value. From +1600 mV the cutoff arithmetic folds back at FC 2047 (the
    squared gate overdrive wraps), but the top FCs only drop below 18 kHz from about
    +3000 mV (12.6 kHz at FC 2040 at +3500 mV).
  - **8580 range ±5000 mV**, VICE's: the cutoff moves monotonically over all of it, at
    FC 1024 from 2.9 kHz (−5000) through 7.7 (−1000), 10.0 (0) and 11.1 (+1000) to
    15.4 kHz (+5000). Debug builds' asserts (reSID checks its table indexes) stay quiet
    at both ends.
  - Both default to 0 (VICE: +500 / 0). The chip presets set them (below); whether the
    defaults move is **[OPEN]**.
  - A sid-device user's "8580 −7" doesn't translate into these millivolts: sid-device's
    filter copy maps the bias differently, and their scale is unknown (below).
- **Input noise from `rand()`**: `filter8580new.h` (VICE r45514, 2025-03, "remove
  aliasing noise by dithering") fills each filter's 1024-entry noise table with
  `rand() % 2^19` in its constructor and adds it to every voice on every cycle. The C
  library's `rand()` is one sequence for the whole process: renders don't repeat (with
  it, the determinism tests fail), POSIX doesn't require it to be thread-safe (glibc
  takes a lock), and MSVC's `RAND_MAX` of 32767 would leave 1/16 of the noise. The
  generated `siddefs.h`, which every reSID file includes, includes our
  `lib/cmake/resid/resid_rand.h`: it declares `reSID::rand()`, which the unqualified call
  inside namespace reSID finds before `::rand()`, so `lib/` stays untouched. It's a
  per-thread xorshift32 with glibc's 31-bit range; `ReSIDEmu` seeds it per chip (from its
  position in the tune) right before building the chip. The table is built in the chip's
  constructor (the worker thread); the render path only reads it. Chosen over a forced
  include (`-include` / `/FI`) on `filter8580new.cc` alone: the noise class is inline in
  a header every reSID file includes, so one file with a different `rand` breaks the
  one-definition rule in principle, and a forced include needs a flag per compiler.
- **Initialisation**: `filter8580new.cc` sets the 6581 bias (`Vw_bias`) and the 8580 gate
  voltage (`nVgt`) only in the first `Filter` it builds; later ones keep whatever was in
  the memory until `adjust_filter_bias()` (confirmed on memory filled with `0xAB`:
  both read `0xABABABAB`). VICE always calls it after creating a chip; sid-device's copy
  (older, locally changed) calls it in the constructor. Our chip calls it on creation.
  Our chip class still zeroes its memory before construction: the constructor also reads
  `filt`, `mode` and `voice_mask` before `reset()` sets them. `filter.cc`'s unset `fc`,
  which crashed under ASan, doesn't apply: `filter8580new.cc`'s `reset()` sets `fc` first.
- **Output gain: VICE's `scaleFactor`** (×1.5 on the 6581, ×2.5 on the 8580, VICE
  r45158, "makes 6581/8580 nearly the same volume"), applied before our single rounding.
  With `filter8580new.cc` it matches reSIDfp's loudness: on 40 random 6581 and 40 random
  8580 HVSC tunes (60 s each, EBU R128), reSID − reSIDfp is +0.0 LU (6581, SD 0.8) and
  −0.4 LU (8580, SD 0.5) on average; at unity it was −3.5 and −8.4 LU. None of the 80
  clipped, nor did the A/B set; DRAX's *Expand Side 2* (8580) clips 80 samples between
  16 and 21 s of 3 minutes, by up to 2.4 dB, a tune reSIDfp plays at −0.07 dBFS.
  **[PROPOSED]** Rejected: unity (M1's choice for `filter.cc`, where VICE's gain made reSID
  3.5 / 8 dB louder than reSIDfp), and ×2.0 on the 8580, which costs 2.4 LU against
  reSIDfp, a level jump on every engine switch, and still clips that tune.
- **Our own output stage** rounds once to 16 bits instead of reSID's two truncations, and
  interpolates in 64 bits. That fixes reSID's `clock_resample` bug (upstream table below):
  on a 440 Hz sawtooth, 39 % of the samples were wrong, by up to 33 LSB (6581) or 50 LSB
  (8580), about 63 dB below the signal. Level aside, the port matched libsidplayfp 2.16's
  builder within 4 LSB, except in resample mode, where 2.16 was wrong (both measured with
  `filter.cc`). Our sampling loops replace `sid.cc`'s, so this holds with either filter.
  It repeats exactly from run to run.
- **Dither** (reSID only): high-pass triangular (TPDF), ±1 LSB, added before rounding, from
  an xorshift32 generator seeded per chip, so renders repeat. reSIDfp gets none: libresidfp
  rounds to 16 bits inside its resampler, so it would take patching `lib/` or resampling
  ourselves. **[PROPOSED]**
- **Fast sampling** (reSID only): Interpolate becomes `SAMPLE_FAST` (~75× real time,
  audible aliasing) and Resample becomes `SAMPLE_RESAMPLE_FASTMEM`, as in libsidplayfp 2.x,
  although FASTMEM measured no faster and costs 66 ms and 6.4 MB per chip on every load (at
  48 kHz; the table is fir_N × 4096 × 2 bytes, 11.4 MB at 44.1 kHz and 2 MB at 96 kHz,
  computed from `sid.cc`, not measured). Its table is finer (4096 phases against 16 at
  48 kHz) and isn't interpolated between, so it's no worse than plain Resample.
  **[PROPOSED]**
- **Filter off** goes through `sidplayfp::filter()` on both engines (it masks the routing
  bits in `$D417`), so a voice 3 muted with 3OFF stays muted. reSID's own filter bypass
  ignores 3OFF.
- **External filter** (reSID's model of the C64's output stage, `extfilt.h`): on by
  default, as reSID builds it; a per-profile switch since 2026-10-07 turns it off (below,
  "reSID's external filter").
- **RAM**: `filter8580new.cc` has **21.5 MB of zero-initialised tables** (`.bss`, not in
  the file; `filter.cc` had 17.0 MB), resident once the first reSID chip exists; that
  first chip also builds them, in **430 ms** (`filter.cc`: 100–140 ms), on the worker
  thread, once per process. Nothing is used unless reSID is. A chip is 4.9 KB (the noise
  table; 0.8 KB with `filter.cc`). The file grows by 17 KB (stripped `flipsid-render`,
  arm64).
- The reSID chip buffer is 50 ms (upstream 20 ms), because one `play()` call can run past
  20000 cycles while the VIC-II stalls the CPU.
- Digi boost: both engines' 8580s play volume-register digis at about 1/6 of the 6581's
  level without boost (reSID's `filter.cc` barely played them). Boost raises reSID's
  8580 about 8× (`filter.cc`: ~270×) and reSIDfp's ~2.8×.

#### Both engines

- **Multi-SID** tunes already play, with the same settings on every chip. flipSID mixes
  the chips itself, in float, with libsidplayfp's mixing matrix: libsidplayfp's own mixer
  truncates to int16 without saturating (its only guard is an assert, and our wrapper
  defines `NDEBUG` for libsidplayfp in every build type). It wrapped 1,484 times in 20 s of
  Jammer's Boileroom_2SID, measured with reSID still at VICE's ×1.5/×2.5 gain.
  **[PROPOSED]**
- **Frames per emulated second differed** until #440 (fixed 2026-11-17). At 48 kHz:
  reSIDfp resample 48010.5, reSIDfp interpolate 48001.5, reSID 48000.0. libresidfp
  truncated cycles per sample to 1/1024 in each resampler pass, so its pitch was off by
  −0.022 % (48 kHz) to −0.048 % (96 kHz), −0.377 and −0.827 cents. Lined up by frame
  count, an A/B switch jumped by 0.022 % of the position (~39 ms at 3 min), so the
  player lines switches up by emulated time (`cyclesPerSample()`, §3), which stays right
  anyway. `lib/cmake/libresidfp` now patches the ratio to a rounded 30-bit fraction
  (int64_t), the way `lib/cmake/residfp-2011` patches resid-fp: every engine makes the
  device's count of samples to within the resampler's start-up (test
  `engines_sample_rate_test.cpp`, all engines, PAL and NTSC, 44.1 to 192 kHz), and the
  pitch tune reads +0.001 cents on reSIDfp like on reSID and Lankila. To report upstream
  (the fix is still needed in libresidfp 1.3.0).
- **Speeds** (Commando, 6581, 48 kHz, times real time, 2026-09; session setup with the
  filter tables already built). reSID with `filter8580new.cc` (2026-09-27), `filter.cc`'s
  in brackets; the setup times are `filter.cc`'s:

  | Engine / sampling | macOS arm64 Release (M2) | Linux aarch64 Release, GCC 10 (Docker) | Session setup |
  |---|---|---|---|
  | reSIDfp resample | 20–21× | 16–19× | 9–12 ms |
  | reSIDfp interpolate | 21× | 17–19× | 11 ms |
  | reSID resample | 28–29× (31–33×) | 22–23× (23–27×) | 7 ms |
  | reSID resample, fast (FASTMEM) | 27–28× (31–33×) | 23× (25–28×) | +66 ms per chip |
  | reSID interpolate | 30–32× (34–38×) | 31–32× (34–39×) | 5.5 ms |
  | reSID interpolate, fast | 73–76× (100–104×) | 75–77× (94–100×) | 1.3 ms |

  Debug builds run at 4–8× (fast interpolate 22×). Skipping `mix()` doesn't speed up a
  fast-forward; clocking the chips dominates.
- **Upstream bugs** found in 2026-09, worth reporting:

  | Where | Bug |
  |---|---|
  | VICE reSID | `filter.cc`'s `Filter::Filter()` reads `fc` before `reset()` sets it |
  | VICE reSID | `filter8580new.cc` sets `Vw_bias` and `nVgt` only in the first `Filter` it builds |
  | VICE reSID | `filter8580new.h` takes its input noise from the C library's `rand()`: not reproducible, and 1/16 of the noise with MSVC (`RAND_MAX` 32767) |
  | VICE reSID | `clock_resample` interpolation wraps and overflows 32 bits (also in libsidplayfp 2.x) |
  | libresidfp 1.2.2 | `Randomnoise::getNoise()` shares a non-atomic index across all chips and threads, including the threads that build the filter tables, so even fresh processes differ |
  | libresidfp 1.2.2 | `--with-simd` runtime dispatch reads an uninitialised accumulator |
  | libresidfp 1.2.2 | `ExternalFilter::m_frequency` is uninitialised until `setClockFrequency()`, yet `setDCBRes()` computes the filter's coefficients from it, so `ReSIDfpBuilder::create()`, which applies a stored DC-blocker value before `sampling()`, computes from garbage (#247) |
  | libsidplayfp 3.1.1 | a MUS file whose path has no `.` throws `std::out_of_range` (`createNewFileName()` erases at `npos`) |
  | SDL 3.4.16 | on macOS 26, closing a file dialog leaves the app with no key window (checked for Cancel only) |
  | SDL 3.4.16 | macOS: when AppKit can't show the panel, `beginSheetModalForWindow:` attaches nothing and never completes, so the dialog's callback never comes; SDL could check `attachedSheet` and call back with an error. It also drops sheet results other than OK and Cancel, and leaves `has_modal_dialog` set (#207) |
  | libsidplayfp 3.1.1 | `mute(sid, voice, true)` mutes, while the header says `true` unmutes (`sidplayfp.h:163` vs `sidemu.cpp:62-66`) |
  | libsidplayfp 3.1.1 | **a PSID whose data offset lies past the end of the file makes it read past its heap buffer** in `SidTuneBase::resolveAddrs` (`SidTuneBase.cpp:497`, from `acceptSidTune`); confirmed under ASan on Linux with offsets 0x200 and 0x8000 (2026-09-28). The player loads files through it, so an opened or dropped file can crash the app (§3, "Failures") |
  | libsidplayfp 3.1.1 | a header with 0 songs is fixed to 1 only after the speed and clock tables are built, so song 1 plays VBI with an unknown clock whatever the header says (HVSC has no such tune) |
  | Dear ImGui docking `b48d1afbe` | a table sorted by a column loads that column at the far left after a restart (its saved order); the app repairs the saved entries before the table first loads them |

#### reSID's 8580 filter bias (sid-device, 2026-09)

- The question that led to the switch to `filter8580new.cc` (above): sid-device
  (WilfredC64) builds its own copy of `filter8580new.cc` and applies its bias to 6581
  chips only, so its 8580s always run at bias 0. A user added a separate 8580 bias
  locally and reports the 8580 filter "sounds right" with 6581 30 (0.30 V) and 8580 −7.
- Three options were put to the user on 2026-09-27: (1) keep `filter.cc` and maintain
  its fixed 8580 curve ourselves (JSIDPlay2's Light/Average/Dark, 13.4 / 12.5 / 11.7 kHz),
  (2) switch to `filter8580new.cc` with separate 6581 and 8580 biases, (3) offer both
  models. The user picked (2) and kept (3) for later (#204, §8, §10).
- **sid-device's copy isn't VICE's** (its `src-tauri/resid-sys/src/resid10` at `6ca1f03`,
  compared with VICE's history on the VICE-Team/svn-mirror, 2026-09-27):
  - It's VICE's of 2022–23 with local changes: VICE's 6581 constants of r41882 (2022-03),
    but integer resonance gains (double since r42883, 2023-01) and the 8580 gate voltage
    taken from the voice DC level (from `Vref` since r43937, 2023-06). It lacks the 6581
    mixer's 0.93 scaling (2024-09) and the input noise (r45514, 2025-03).
  - Its 8580 constants are voice range 0.5 V, voice DC 4.838 V, Vdd 13.0 V and Vth 1.0 V,
    where `lib/resid` has 0.24 / 4.7975 / 9.09 / 0.80. None of the eight VICE revisions
    checked (2019-03 to 2024-11) or today's trunk has them, so they're probably local
    (unverified).
  - Its constructor calls `adjust_filter_bias(0.0)`; none of the six VICE revisions
    checked (2019-03 to 2023-01) or today's trunk does. An earlier note here said every
    `filter8580new.cc` does.
- **Against SOASC's CSG8580R5** (`out/8580/`, not in git, made before #203 with scratch
  builds of both copies): five tunes written for the 8580, 60 s each, loudness matched,
  the chip presets' distance (below) with 21 bands and no filter-activity weighting.

  | Engine and setting | Best fit (per tune) | Mean distance at best | At the default |
  |---|---|---|---|
  | `lib/resid`'s `filter8580new.cc`, 8580 bias | −2200 mV (−2100…−2400) | 1.33 dB | 2.26 dB (0 mV) |
  | reSIDfp, 8580 curve | 0.55–0.56 (0.54–0.57) | 1.36 dB | 1.52 dB (0.5) |
  | sid-device's copy, 8580 bias | −1600 mV (−1500…−1800) | 1.43 dB | 2.08 dB (0 mV, what it plays) |
  | `filter.cc` (M1's build), 8580 top frequency | 12.5 kHz (12.5–13 kHz) | 1.50 dB | 1.50 dB (12.5 kHz) |

  - Differences under about 0.05 dB are the measure's noise, so `lib/resid` and reSIDfp
    tie. An 8580 bias doesn't carry over between the two copies (−2200 vs −1600 mV).
  - At bias 0 both copies are brighter than the chip: by +0.07…+0.19 octave in spectral
    centroid (`lib/resid`) and +0.05…+0.15 (sid-device's) on four of the five tunes.
  - At unity gain, `lib/resid`'s 8580 is 8.4–9.3 LU below reSIDfp on these tunes and
    sid-device's copy 0.3–1.0 LU below. Ours gets VICE's ×2.5 (above).
- **The user's "−7"** fits neither literal reading, in either copy. As −7 V (−7000 mV,
  beyond VICE's range) the filter all but closes: the −7 and −6.7 V files are the three
  worst of every tune, up to 5.7 LU quieter than bias 0 before matching. As −0.07 V
  (−70 mV) it's within 0.05 dB of bias 0, inside the noise. Their scale isn't in
  sid-device's public repo, so what they set is unknown. A guess, not a finding: a step
  of 0.2–0.25 V would put −7 at −1.4…−1.75 V, where sid-device's copy fits best.

#### WebSid and the 6581 filter (Wizball, 2026-09)

The user found reSIDfp and reSID harsh on Galway's *Wizball* (subtune 2) and DeepSID's
default "WebSid" clean. Findings (renders and real-chip recordings in `out/wizball/`):

- **WebSid** (Jürgen Wothke, bitbucket.org/wothke/websid) is a whole-C64 emulator with a
  simplified SID: linear DACs, and a 6581 filter per voice (from Hermit's jsSID) with
  resonance damped to a Q of about 2 and no saturation, so it can't distort. Its author
  says it sounds "too clean". DeepSID ships a 2024-07 build (Bitbucket 52822db) with its
  "R2" filter preset and no per-tune settings. HEAD's 8580 filter is broken (361dfec).
- **Licence: CC BY-NC-SA 4.0**, which isn't compatible with GPL-2.0-or-later, so flipSID
  can't include, link or bundle it (only a written relicence would change that).
- **The tune**: three pulse voices all through the filter at resonance 15, low-pass,
  volume 15, cutoff sweeping FC 180–1200. That is the extreme corner of the reSID/reSIDfp
  6581 model; libsidplayfp issues #2, #80, #101 and #173 name Wizball.
- **Real 6581s crackle too.** Crackle measure (share of short frames with inharmonic
  bursts) on SOASC's real-chip recordings: R2 2.0 %, R3 0.6 %, R4 17.5 %, 8580R5 0.2 %.
  reSIDfp's default (curve 0.5) gives 1.4 %, classic reSID's default (bias 0, `filter.cc`)
  3.9 %. With the filter off, reSIDfp scores like WebSid with its filter on. Not clipping
  or aliasing: 0 clipped samples, and the sampling method changes nothing.
- **Calibration against those recordings** (this one tune): reSIDfp curve 0.35 ≈ R2,
  0.65 ≈ R3, 0.0 nearest R4; reSID bias 0 ≈ R2, +500 mV ≈ R3 (sidplayfp's own default for
  reSID), −250 mV ≈ R4. reSIDfp 0.75 or reSID +1000 mV are cleaner than any real 6581 here.
  The reSID numbers are `filter.cc`'s; `filter8580new.cc` has the same 6581 cutoffs but
  other large-signal behaviour, so they're redone in #202.
- A GPL route to a deliberately clean 6581 exists: **reSID 0.16** (Dag Lem, 2004) has a
  linear 6581 filter over the summed voices with WebSid's Q formula. Not rendered yet.
- **[OPEN]**: whether flipSID should offer an idealised "clean 6581" as well as the chip
  presets (built, below), and whether reSID's default bias moves to +500 mV.

#### Chip presets (#202, 2026-09-27)

No R1/R2/R3/R4/R4AR presets exist for libsidplayfp's reSIDfp or for classic reSID
(JSIDPlay2's are for Antti Lankila's older reSIDfp model), so flipSID fits its own to
**SOASC's real-chip recordings**. SOASC recorded HVSC with one chip per revision: MOS6581R2,
MOS6581R3, MOS6581R4 and CSG8580R5 (no R1, R4AR or 6582). Chips of one revision differ
about as much as revisions do, so each preset is **named after the chip it was fitted
to**, and "6581R3 (SOASC)" means SOASC's R3, not every R3.

**resid-fp's community presets on reSIDfp and reSID (#239, researched 2026-10-06, not
built) [OPEN]**: Antti Lankila's resid-fp (sidplay2-fp, 2007–2009) had 22 6581 presets
and 2 8580 ones by Grue, Trurl, LordNightmare, ZrX, Nata, KruLLo, Enigma and Alankila,
each fitted to one real chip's measured cutoff sweep. Since 2026-10-06 they play as they
are on the **Lankila engine** (#240, below). Fitting them onto the other two engines too is
still an option:

- They can't be mapped onto today's reSIDfp: its 6581 filter is a transistor-level model
  with one usable knob per chip (the curve; the range is process-wide, see above).
- What's feasible (about 1–1.5 days): **fit** reSIDfp's curve and reSID's bias to each
  preset's measured curve, with the tooling the SOASC presets were fitted with, and offer
  the ones that fit well as more chip presets ("6581R4AR 3488 (Grue)"), in a group of
  their own. One knob can't follow a curve's shape: the extreme presets (ZrX 3684, Trurl
  R4AR 3789 and R3 4885, Enigma 4885) will likely fit badly and stay out, and the old
  model's distortion doesn't carry over. Each fit's error goes in the notes.
- It would show how close today's reSIDfp gets to those chips; the Lankila engine already
  gives their sidplay2-fp sound exactly. Whether to do it is **[OPEN]**.

| Preset | The chip | reSIDfp | reSID (`filter8580new.cc`) |
|---|---|---|---|
| Default | – | 6581 curve 0.5 / 8580 curve 0.5 | 0 mV / 0 mV |
| **6581R2 (SOASC)** | MOS 6581 4982 (week 49, 1982) | curve **0.37** | bias **+250 mV** |
| **6581R3 (SOASC)** | MOS 6581 2383 (1983; SOASC called it R2 until 2015) | curve **0.60** | **+700 mV** |
| **6581R4 (SOASC)** | MOS 6581R4 3387 | curve **0.06**, combined waveforms **strong** | **−375 mV** |
| **8580R5 (SOASC)** | CSG 8580R5 in SOASC's C64C | 8580 curve **0.55** | 8580 bias **−2200 mV** |

- **As built**: `core/engines/chip_presets.h` holds the table; each preset has values
  for reSIDfp (curve, combined waveforms) and for reSID (bias). Since #241 a profile has
  one engine (§4.2), so reSIDfp's and reSID's settings each have `preset6581` and
  `preset8580` (the presets above plus **Custom**) next to their own values: picking a
  preset sets its model's values for that engine, and changing one by hand makes that
  model Custom. Switching a profile between reSIDfp and reSID carries the preset over
  with the other engine's values. `sameSound()` counts the preset names too, since the
  UI shows the playing session's. Each preset is also a ready-made reSIDfp profile
  ("reSIDfp · SOASC 6581R3"). **[PROPOSED]**
- **Combined waveforms** are now a setting per model (`combinedWaveforms6581` and
  `…8580`, average / weak / strong, reSIDfp only). libsidplayfp's builder sets one
  strength on every chip of a tune, so a tune with a 6581 gets the 6581's on all its chips
  and only an all-8580 tune gets the 8580's. It's applied after `load()`, when the models
  are known. One HVSC #85 tune mixes the models (Lft's *Machine Yearning*, 2SID, by its
  header flags).
- **Not in any preset**: reSIDfp's 6581 filter range and old 6581 caps are shared by every
  reSIDfp chip in the process and read while rendering, so changing them while another
  session renders is a data race (`Filter6581.h:374-387`, `Integrator6581.cpp:49,68-69`).
  They stay at libresidfp's defaults, and the real floors (208–222 Hz) already match.
  DAC leakage and `offset6581` made no chip-specific difference (below); since #247 they
  and the DC-blocker resistance are profile values in an Experimental section of their
  own, which no preset sets (below).
- **reSIDfp's 8580 curve runs the other way** from the 6581's: 0 is bright (13.9 kHz at
  FC 1024), 0.5 7.2 kHz, 1 dark (0.64 kHz). libsidplayfp's header says "0.0 (dark) to 1.0
  (bright)" for both; flipSID's comment and tooltip said the same until this change.

**Method** (scripts, corpus and results in the session's scratchpad, not in the repo):

- **Corpus**: 24 filter-heavy 6581 tunes with SOASC recordings on all three 6581s, 16 to
  fit and 8 held out; 4 combined-waveform tunes; 6 tunes written for the 8580 (3 fit, 3
  held out), plus the 8580R5 recordings of the 6581 tunes (30 R5 recordings). From
  SOASC's FLAC sets for HVSC #51–#77 (44.1 kHz, the newest set with each tune), rendered
  from the SID file SOASC played.
- **Distance**: 1/3-octave spectra (22 bands, 99 Hz–10.1 kHz) per 50 ms block against the
  recording, after aligning the render; each file's own tilt removed (which also removes
  level), mean |dB| over bands, blocks weighted 1.0 where the register log shows the filter
  in use and 0.2 elsewhere.
- **Grids**: reSIDfp curves in 0.05 then 0.01 steps, reSID biases in 250 then 50 mV steps;
  the optimum from a parabola through the best three points, a 90 % interval from 2000
  bootstrap resamples of the tunes. 5,364 renders (48 kHz, resample) of the build at
  `5591bc3`.

**Results** (mean distance in dB, smaller is closer):

| | Fit R2 | Fit R3 | Fit R4 | Hold-out R2 | Hold-out R3 | Hold-out R4 |
|---|---|---|---|---|---|---|
| reSIDfp preset of that chip | **2.57** | **1.79** | **2.11** | **2.09** | **1.69** | **1.93** |
| reSIDfp default 0.5 | 3.08 | 2.34 | 5.62 | 2.38 | 1.95 | 3.81 |
| reSID preset of that chip | **2.57** | **1.74** | **2.14** | **2.10** | **1.67** | **1.91** |
| reSID default 0 mV | 3.27 | 4.88 | 3.87 | 2.46 | 3.36 | 2.67 |
| reSID +500 mV (VICE's default) | 3.03 | 2.33 | 5.65 | 2.39 | 1.95 | 3.80 |

- **Optima**: R2 0.369 (90 %: 0.35–0.39) / +256 mV (204–300), R3 0.604 (0.58–0.63) /
  +708 mV (680–746), R4 0.056 (0.04–0.07) / −369 mV (−400…−345), R5 0.552
  (0.547–0.555) / −2187 mV (−2216…−2143). The hold-out tunes alone land within 0.013 in
  curve and 32 mV of them.
- **The right chip**: the nearest preset is the recording's own chip in 47 of 48 fit and
  22 of 24 hold-out recordings, in both engines; on a wrong chip a preset scores
  2.6–6.0 dB. On the hold-out recordings the preset beats the default on 6–8 of 8 per chip
  and engine (reSID R2 is worse on 2).
- **The engines agree**: at their presets within 0.06 dB of each other everywhere, and the
  6581 fits line up as reSID bias ≈ 2000 × curve − 500 mV, the models' nominal relation.
  So reSIDfp's default 0.5 corresponds to reSID +500 mV.
- **8580**: reSIDfp 0.55 against 0.5 is 1.54 vs 1.66 dB on the native fit tunes and 1.26
  vs 1.42 on the native hold-out, closer on 24 of 30 recordings and worse on none. reSID
  −2200 mV against 0 mV: 1.55 vs 2.58 and 1.27 vs 2.42, closer on all 30.
- **Crackle** (the Wizball measure, median over the fit tunes, real vs reSIDfp / reSID at
  the preset): R2 10.3 vs 10.0 / 9.1 %, R3 8.0 vs 6.4 / 5.3 %, R4 31.2 vs 30.6 / 29.9 %.
  The defaults stay at about 7.5 % (reSIDfp) and 12 % (reSID) whatever the chip. On
  Wizball's R4 the renders crackle less than the chip (13 % vs 18.9 %).
- **Wizball alone** puts the optima at R2 0.33, R3 0.65 and R4 0.09, as the earlier
  Wizball study found (above). Fitting without the filter-activity weighting moves no
  optimum by more than 0.001 in curve or 1 mV.
- **Other knobs**, at each chip's curve: average combined waveforms is clearly right for
  R2 and R3 (weak 1.3 dB, strong 0.6 dB worse on the combined-waveform tunes). R4 is
  closer with strong on all four such tunes (−0.26 dB fit, −0.05 hold-out), by more than
  0.1 dB on only one: weak evidence, kept in the R4 preset. DAC leakage moves the fit by
  0.06 dB at most and 1 is never beaten on average. `offset6581` 0 is 0.02–0.09 dB closer
  on all three chips (most on the digi tune), so it's a question for the default, not a
  preset. On the 8580 combined waveforms and leakage make no difference.

**Caveats**:

- One chip per revision and one 8580: the presets describe SOASC's chips. There is no
  R1 or R4AR data.
- SOASC's own repeat recordings of Wizball differ by 1.2–3.3 dB, so per-tune distances of
  1–3 dB are near the noise. The distance measures the spectrum over time (mostly the
  cutoff); distortion is only covered by the crackle measure.
- R2 is a compromise: music puts it at 0.37 / +250 mV, the small-signal SID Tester sweep at
  0.48 / +475 mV, and two fit tunes (a notch, and resonance 0) prefer brighter.
- The reSID values are for `filter8580new.cc`; with `filter.cc` (#204) only the 6581
  cutoffs carry over (above).
- All six native 8580 tunes use resonance 15. PAL only, and the recording machines'
  output stages aren't modelled.
- Nobody has listened yet: `out/presets/` (not in git) has six tunes with each real chip,
  both engines' presets, the defaults and reSID at +500 mV, all at −21 LUFS, and a
  README with the listening order and per-file distances.
- Whether the defaults should move (reSID's 6581 bias to +500 mV, its 8580 bias to
  −2200 mV, reSIDfp's 8580 curve to 0.55) is in the Open questions (#205). **[OPEN]**

#### reSIDfp's experimental values and reSID's resampler (#247, 2026-10-07)

The user's decision (2026-10-07): expose reSIDfp's per-chip values that the presets don't
use, in their own section with a note that they may not be useful, and reSID's passband
and gain; not yet an external-filter switch (the user wanted to hear more first; added
later the same day, below). What isn't feasible per profile with libresidfp 1.2.2 (the 6581 filter range,
old 6581 caps) stays out and goes into a future task.

- **reSIDfp** (`ReSidFpExperimental`, libresidfp 1.2.2's `SID` setters through
  libsidplayfp's `ReSIDfpBuilder`), all 0..1, each **defaulting to libresidfp's own**
  value, read from its source:

  | Value (JSON key) | Setter | Default | What it is |
  |---|---|---|---|
  | DAC leakage (`dacLeakage`) | `setDacLeakage()` | 1 (`SID()` sets `dacLeakage(1.0)`) | scales each model's measured MOSFET leakage in the waveform and envelope DACs (`Dac::kinkedDac()`) |
  | 6581 offset (`offset6581`) | `setOffset6581()` | 1: `0x380 + (1 − x) × 0x200` = `OFFSET_6581` 0x380 exactly | the 6581's waveform DAC zero; 0 is 0x580. Upstream: "TODO determine a reasonable range" |
  | DC blocker (`dcbRes`) | `setDCBRes()` | 0: `1e3 + (1 − x) × 9e3` = `m_ext_res` 10 kΩ exactly | the C64's DC blocker resistor, 10 kΩ (0) to 1 kΩ (1): a high-pass with the board's 10 µF from 1.6 Hz to 16 Hz |

  - **Per chip, not process-wide** (checked in `lib/libresidfp/src`, unlike the 6581 filter
    range): `setDacLeakage()` and `setOffset6581()` set the chip's own members and rebuild
    its DAC tables through `setChipModel()`, whose only shared state is
    `WaveformCalculator`'s wave table (a magic static) and its mutex-locked pulldown
    cache, the path every chip's creation and the combined waveforms already take;
    `setDCBRes()` touches only the chip's `ExternalFilter`.
  - **Where they live** [PROPOSED]: DAC leakage and the DC blocker are one value per
    engine, not per model: the builder sets them on every chip, the leakage already
    scales each model's own constant, and the DC blocker is the C64 board's. The 6581
    offset only matters to 6581 chips, so an 8580 profile can't keep it
    (`keepOnlyModel()`) and its JSON doesn't have it.
  - **Not in any preset**: picking a preset leaves them alone and changing one doesn't make
    the preset Custom, since the presets were fitted at the defaults and found no
    chip-specific difference in them (above).
  - **Applied only when changed**, so a sound at the defaults runs exactly the code it ran
    before: the DAC values in `makeBuilder()` (before the chips exist), the DC blocker in
    `applyAfterLoad()`. **libresidfp bug**: `ExternalFilter::m_frequency` is
    uninitialised until the chip's clock is set, and `setDCBRes()` computes the filter's
    coefficients from it, so the builder's `create()`, which applies stored values before
    `sampling()`, would compute from garbage (put right by the clock a moment later, but
    undefined behaviour). After `load()` the chips have their clock; a later `load()` on
    the same builder would hit it again, which a session never does.
  - **Measured** on the test saw tone (48 kHz, relative RMS difference of the whole 0.5 s;
    reSIDfp's noise between two renders is below 0.001): leakage 0 vs 1 moves the 6581 by
    0.009 and the 8580 by 0.004; offset 0 moves the 6581 by 0.16 (the gate's DC step
    drops by a third) and the 8580 not at all; DC blocker 1 vs 0 by 0.32–0.42, the DC step
    decaying ten times faster. Setting libresidfp's setters to the defaults changes
    nothing beyond the noise (0.0002–0.0007).
- **reSID's resampler** (`ReSidSettings::passband` and `resamplerGain`, keys `residPassband`
  and `residGain`), `set_sampling_parameters()`' `pass_freq` and `filter_scale`. Only
  Resample (plain or FASTMEM) builds the FIR they shape; Interpolate and fast Interpolate
  ignore them (tested bit for bit), so the Engine panel greys them out there.
  - **Passband in Hz, 0..20000, default 20000** [PROPOSED], not VICE's `SidResidPassband`
    (0..90 % of half the sample rate, default 90): reSID's own default, which flipSID always
    had, is 20 kHz capped at 90 % of half the rate (19,845 Hz at 44.1 kHz), and in percent
    that's a different number at every output rate. flipSID applies the same cap to
    every value, so the default makes the very same FIR: 24 renders (Commando 6581 and
    Advanced Chemistry 8580 with dither; 44.1, 48 and 96 kHz; resample, fast resample,
    interpolate, fast interpolate) are **bit-identical** to `flipsid-render` from before
    the change. reSID refuses anything above the cap.
  - The FIR's order follows the transition band (passband to sample rate − passband), so
    the **highest** passband makes the longest FIR, not the lowest: at 48 kHz 20 kHz gives
    order 38 (781 taps at the cycle rate), the 90 % cap 62, and 0 Hz 6 (125 taps). Low
    values are cheap; they roll the treble off from lower down and, with the stop band only at the sample rate − passband, let more aliasing through (passband 4 kHz: the saw's
    level −0.004 dB, its slope 2.8 % smaller) and, with a shorter FIR, the output comes up
    to 0.33 ms earlier (calculated from `sid.cc`, not measured). Both ends play at 44.1, 48 and 96 kHz (tested).
  - **Gain in percent, 90..100, default 97**: VICE's `SidResidGain`, reSID's `filter_scale`
    × 100 (97 / 100 is the same double as reSID's 0.97). It scales the FIR, so the whole
    output: 90 % is 0.928 and 100 % 1.031 of the default level (tested). reSID refuses
    values outside 90..100. It applies before our output stage's VICE gain (×1.5 / ×2.5),
    so the level match with reSIDfp holds at the default.
- In `profiles.json` they're written at their defaults too (no special cases, §4.2), so
  every reSIDfp and reSID profile's hash changed once; nothing was keyed on the hashes
  yet. Files without them read as the defaults. `flipsid-render` takes `--passband`,
  `--resid-gain`, `--dac-leakage`, `--offset6581` and `--dcb-res` (another engine's are
  ignored with a note, as the others are); it prints the passband reSID gets, after the
  cap (19,845 Hz at 44.1 kHz for the default).

#### reSID's external filter and the Experimental sections (2026-10-07)

The user's decisions (2026-10-07): (1) reSID's **raw external-filter switch only**, per
profile, default on, with a tooltip that warns plainly; no switch for the other engines and
no extra DC blocker of flipSID's own. (2) Each engine's power-user values in **one section
per engine named "Experimental"**, after Advanced, collapsed, so most people never meet
them; Advanced keeps what the presets are made of. (3) A good tooltip on every Engine panel
control (§5).

- **What it is**: reSID's `ExternalFilter` (`extfilt.h`/`.cc`, Dag Lem's) models the C64's
  output stage after the chip: a 10 kΩ / 1000 pF low-pass (15.9 kHz nominal) and a 1 kΩ /
  10 µF high-pass (15.9 Hz nominal, "an audio equipment input impedance of 1 kOhm"). Its
  coefficients are fixed-point and assume a 1 MHz clock, so the real corners are only near
  those (not measured). `SID::enable_external_filter(false)` makes it pass the chip's raw
  output, `Vo = Vi`, DC offset included. libresidfp's own stage assumes 10 kΩ (1.6 Hz), the
  DC blocker that reSIDfp's Experimental section moves.
- **Setting**: `ReSidSettings::externalFilter` (default true), `ReSIDBuilder::externalFilter()`
  and `ReSIDEmu::externalFilter()`, applied when each chip is created, like dither.
  `EngineCaps::externalFilter` (reSID only); `experimental` is now true for reSIDfp and
  reSID. `sameSound()` follows (it compares the settings).
- **Default bit-identical** (verified): 36 renders with `flipsid-render` from before the
  change (HEAD `0f458a1`) and after it are bit for bit the same, and so are their result
  lines: Commando (6581), Jammer's *Advanced Chemistry* (8580, digi boost) and Galway's
  *Arkanoid* (6581 digis), each at 44.1, 48 and 96 kHz with resample, fast resample,
  interpolate and fast interpolate, dither on, 20 s (Debug build).
- **Measured off** on the test saw tone (48 kHz, 0.5 s, every reSID sampling path): the
  output starts at the chip's DC instead of 0, −2712…−2797 on the 6581 and −7585…−7825 on
  the 8580 (after VICE's gain), a step from silence and back when it stops; the 8580 stays
  at −8375…−8637 throughout, about a quarter of full scale, so loud 8580 tunes clip sooner.
  The 6581's level while this tone plays sits near 0 (its DC is the silent chip's level).
  The tone's AC level moves by under 1.5 %. On, the DC is gone (under 1 % of the AC).
- **Files**: `residExternalFilter` (boolean) after `residGain` in a reSID profile's engine
  object, schema still 2; missing reads as on, so older files keep their sound; another
  engine's profile notes and drops it. Written at the default too (§4.2), so every reSID
  profile's hash changed once more (pinned test updated); nothing is keyed on them yet.
- **flipsid-render**: `--resid-ext-filter on|off` (default on), ignored with a note for
  another engine, as the other per-engine options are; it prints a line when off. The log's
  engine line says "no external filter" when off.
- **Experimental sections** [PROPOSED]: reSIDfp's holds DAC leakage, the 6581 offset and the
  DC blocker (as #247 built it); reSID's the resampler's passband and gain (moved from
  Advanced) and the external filter. Each starts with a dim note that it's for
  experimenting and most people won't need it; reSIDfp's keeps the SOASC-fit note. Lankila
  has none yet (its candidates are #245). The debug action `advanced` opens it with
  Advanced.

#### The Lankila engine (#240, 2026-10-06)

flipSID's third engine is **Antti Lankila's original resid-fp** (sidplay2-fp's, 2007–2011)
with resid-fp's 24 community filter presets and direct editing of every filter value.
The user decided to build it on 2026-10-06, after Grue (who measured the 6581R4AR 3488
chip) approved the spike's render of Jeff's *Anal'ogue* with that preset. It's shown as
**"Lankila"** (`Engine::Lankila`, `"lankila"` in files). The details below are
**[PROPOSED]**.

- **Source**: **libsidplayfp 0.1.1** (git tag `0.1.1`, 2011-07-10) is the last version
  with the original resid-fp, in `builders/residfp-builder/residfp/` (class `SIDFP`,
  about 3,000 lines, GPL-2.0-or-later). Commit `997e64f6` ("Port jsiplay2's residfp", in
  0.2.0) replaced it. No Java conversion was needed.
- **Pin**: `lib/residfp-2011/` is a second clone of our libsidplayfp mirror at tag
  `0.1.1`, in both fetch scripts and `lib/info.txt`. The clone is never edited.
- **Wrapper** `lib/cmake/residfp-2011/CMakeLists.txt` (target `ext::residfp2011`):
  - It builds `Makefile.am`'s source list (checked at configure time) minus
    `convolve-sse.cc`. `generated/siddefs-fp.h` is what configure would write, refreshed by
    `update_generated.sh`; configuring stops if the template's hash changes. Inlining is
    on, `RESID_USE_SSE` 0 (which also compiles out `host_cpu_features()`'s lazy statics, a
    race between threads), `HAVE_LOGF`/`HAVE_EXPF` set, and no `config.h`. The old
    configure's `-ffast-math`, `-msse` and `-fno-exceptions` aren't used.
  - **Namespace**: each source is compiled inside `namespace residfp2011` through a small
    generated `.cc` that includes `<math.h>` first. `nm -g` on the library shows nothing
    outside the namespace, so `resid_version_string` (also a classic reSID symbol),
    `convolve` and the `SIDFP`/`FilterFP` classes can't collide.
  - **Patches**: at configure time the sources are copied into the build tree and the
    copies patched. Each patch must match an exact number of times, and a final check
    fails if any use of the old global tables is left, or configuring stops. Everything
    read from the clone is normalised to LF first (and the template hashed as LF text):
    the clone has no `.gitattributes`, and Git for Windows checks out CRLF by default. The
    fetch scripts also clone with `core.autocrlf=false`.

  | Patch | Why | Effect on the sound |
  |---|---|---|
  | **Per-chip tables**: each `SIDFP` owns a `TablesFP` (waveform and DAC tables) and its voices point to it (about 15 patches) | `sid.cc` kept `dac`, `env_dac` and `wftable` in globals that every chip read each cycle and that `set_chip_model()` / `set_voice_nonlinearity()` rebuilt. A mixed 6581+8580 2SID tune, an A/B switch or a second session on another thread changed the first chip's sound and raced. Chosen over a `thread_local` "current tables" pointer: no TLS in the per-cycle path, nothing to forget to set | None for one chip |
  | **`fastexp()` clamped** at −87 | Below about −88 the float was built from a negative int, became NaN, and the chip stayed silent for good. Reached only at a corner of the ranges below (every resistance lowest, steepness 1.05), by no preset | None where the original was right (e^−87 is 1.6e−38) |
  | **`convolve()` with 8 running sums** in a fixed order | The resampler's FIR was one serial sum: Lankila Resample ran 11.7× real time at 48 kHz, 7.9× at 44.1 kHz, slower than reSIDfp | 2.4× faster (28× on *Anal'ogue*). 1,664 of 2,880,000 samples (0.06 %, 60 s at 48 kHz) differ by 1 LSB |
  | **Output gain**: `SIDFP::output()` multiplies by a per-chip `output_gain` (1 unless set) | Matches reSIDfp's loudness (below). It has to be inside resid-fp: `clock_*()` truncate and clamp to 16 bits right after `output()`, so a gain after the emu couldn't undo the clipping | ×0.7455 on the 6581, ×0.7055 on the 8580 |
  | **Sample phase in `double`**: `sample_offset` and `clock_*()`'s `next_sample_offset` | In float, `phase + cycles_per_sample` was rounded where it reached the next power of two, and how often depended on how the chip was clocked (one chunk, or pieces split by register accesses). The chips of a 2SID/3SID tune drifted apart and returned different sample counts from the same cycles (NTSC 32, 64, 128 kHz: about 1 call in 7), while libsidplayfp's `Player::play()` takes the count from the last chip only and mixes that many from every chip: a sample dropped or a stale one read. In double every step is exact on the float step's grid | Timing within 2e−7 of a sample at those rates; elsewhere none. Not re-measured against the spike (unverified) |

- **Builder**: `LankilaBuilder` and `LankilaEmu` (`src/core/engines/lankila_*.cpp`, an
  object library of their own) follow the reSID builder. Beyond the patches:
  - `clock()` only clocks as many cycles as the buffer has room for: resid-fp's loop kept
    clocking past a full buffer and dropped samples. The buffer holds 50 ms, as reSID's.
    If it ever filled, register writes would reach the chip late (as with reSID); that
    can't happen at libsidplayfp's 20,000 events per `play()`.
  - The waveform tables are rebuilt only when the model or the voice nonlinearity
    changes. Each chip allocates them at setup: 181 KB, plus the FIR (72 KB at 44.1 kHz)
    and a 32 KB ring.
  - An 8580 with digi boost gets `input(-32768)` on EXT IN, as the reSID builder does.
  - `cyclesPerSample()` is `float(cpu) / float(rate)` in float, since resid-fp's step is
    a float; the sample phase is patched to double, so the step is added exactly. It
    matches the measured saw period at 32–192 kHz, PAL and NTSC.
  - Interpolate and Resample, no dither and no fast sampling (`EngineCaps`).
  - **Resample falls back to Interpolate below about 15 kHz** (15.5 kHz NTSC): there
    resid-fp's FIR doesn't fit its 4,096-sample ring and `set_sampling_parameters()`
    fails. In practice that's 8 and 11.025 kHz. The UI doesn't say so yet.
- **Bit-identical to the spike** (verified): *Anal'ogue*, 60 s, 48 kHz mono, Resample,
  Grue's 6581R4AR 3488. The spike never set a power-on delay, so libsidplayfp picked a
  random one and two spike runs differ; rebuilt with flipSID's fixed delay (5,950 cycles
  for that tune):

  | Spike variant | Samples differing from `flipsid-render` (of 2,880,000) |
  |---|---|
  | The original resid-fp | 1,722, each by 1 LSB |
  | + the 8-sum `convolve()` | 17, each by 1 LSB |
  | + libm's `logf`/`expf` (the original's fallback goes through `double`) | **0** |

  The per-chip tables, the clamp (not reached here), the buffer limit and the session's
  chunk size change nothing. The output gain and the double sample phase came after this
  comparison.

**Ranges** (`lankilaRanges6581`/`8580`, checked by `isValid()` and the settings reader;
every preset fits, and the tests render every corner finite and audible):

| Value (sidplay2.ini key) | Range | Default | Why |
|---|---|---|---|
| attenuation (`DistortionRate`) | 0.1–1 | 0.5 | |
| distortion nonlinearity (`DistortionPoint`) | 1e5–1e8 | 3.3e6 | |
| voice nonlinearity (`VoiceNonlinearity`) | 0.9–1 | 1.0 | The DACs' bit-weight ratio over 2: 1 is linear (the 8580's), 0.96 the measured 6581; below 0.9 no chip |
| base resistance (`Type3BaseResistance`), Ω | 1e5–1e7 | 1.37e6 | Presets from 840,577 |
| offset (`Type3Offset`), Ω | 1e5–1e11 | 1.70e8 | ZrX's 6581R3 3684 has 1.2e10 (1e10 was the first maximum) |
| steepness (`Type3Steepness`) | 1.001–1.05 | 1.006 | 1 would make FC do nothing; presets 1.005–1.0145 |
| minimum FET resistance (`Type3MinimumFETResistance`), Ω | 5e3–1e5 | 1.55e4 | Presets from 8,581.8 |
| 8580 k (`Type4K`), Hz per FC step | 0.5–20 | 5.5 | |
| 8580 b (`Type4B`), Hz | **0–1000** | 20 | Any negative step is unstable: b = −12.5 at FC 0 reached 1e30 within 1.2–3 s. k 20 and b 1000 reach 42 kHz at FC 2047; unstable above 92 kHz |

- The 6581's loop simulates as unstable above a step of 0.76 per cycle (any attenuation
  up to 1.5, any resonance); at the lower bounds the worst step is 2160 × (1/1e5 + 1/5e3)
  = 0.45 (PAL).
- The 6581 cutoff is √attenuation / (2π · 470 pF · (base ∥ (minimum FET + offset /
  steepness^dac(FC)))), with the DAC kinked by the voice nonlinearity, so with 0.96 FC 1023
  can cut higher than 1024 (Grue's: 632 vs 462 Hz). That's the small-signal cutoff; louder
  signals lower the FET's resistance and raise it. The 8580's is k · FC + b. The builder's
  defaults cut at 176 Hz, 793 Hz and 14.8 kHz at FC 0, 1024 and 2047.
- The √attenuation (corrected 2026-10-07; until then the read-out showed 1 / (2πRC), 249 Hz,
  1.12 kHz and 21.0 kHz): `FilterFP::clock()` scales the high-pass by the attenuation
  before it feeds the band-pass integrator, so the loop gain is w² × attenuation. The
  filter's natural frequency is √attenuation × w, and its Q is `1/_1_div_Q` / √attenuation:
  at resonance 0 and the presets' 0.5 that's 0.5 / 0.707 = 0.707, a Butterworth, whose
  natural frequency is the low-pass's −3 dB point. Found from the loop's linear difference
  equation, and **measured on renders** (2026-10-07, Grue's 6581R4AR 3488, res 0, EXT IN
  through the filter at 48 kHz: sine lock-in on the filter and white noise through the
  whole chip agree): the emulated low-pass −3 dB point is within +0.2…+6.5 % of
  formula × √0.5 at FC 256–1800 (171 / 188 / 265 / 571 / 1032 / 2734 / 6048 / 12598 Hz;
  the excess is the per-cycle Euler step). The 8580's loop has no such factor.
- **So the presets play darker than their chips at quiet levels.** The measured curves
  match the plain 1 / (2πRC) (Grue's: ×1.05 on average over FC 0–2000), so the presets
  were evidently fitted without the loop's √attenuation (inferred from the numbers; the
  fitting scripts weren't checked). At small signals the emulation cuts at about 0.71 ×
  the chip's measured cutoff. Louder signals raise it: voice 3 noise at sustain F gives
  0.76–0.82 × Grue's at FC 256–768, 0.95–1.19 × at FC 1000–1400 and 0.87–0.97 × at FC
  1600–1800; at FC 256–512 the 1.45 MΩ base resistance keeps it near 0.71–0.76 × even at
  full scale. This is the sound the user and Grue approved, so the engine stays as it is;
  the read-out shows what plays, and the #248 graphs tell the two apart, with the "?"
  help of #408 (§5.7) explaining it. Whether to offer a corrected fit is in #245. Grue (2026-10-25) heard the difference and expects a
  measured chip's preset to match its measurement: a variant that does, to A/B before
  deciding the default, is #410. The Engine panel's Advanced section says its values are
  experimental (user decision 2026-10-25). Scripts and data: the session scratchpad, not in the
  repo.
- **Not the filter, but found while measuring:** resid-fp's external filter keeps its
  high-pass state in float; the silent voices' DC (3 × 0x800 × 0xff) puts it near 1.6e6,
  where a float step is 0.125, which gave a level-dependent low-frequency error of up to
  20 % in the measurement. It's in normal playback too (#245).

**Measurements** (Release, AppleClang, arm64, 2026-10-06; the machine had a load average of
5–10 from parallel builds, so compare the engines with each other):

| Times real time, 48 kHz, best of 3 × 60 s | reSIDfp res. / int. | reSID res. / int. | Lankila res. / int. |
|---|---|---|---|
| Jeff, *Anal'ogue* (6581, Grue's preset) | 16.3 / 16.4× | 26.6 / 27.7× | 25.7 / 33.6× |
| Trident, *Transgression* (8580) | 23.4 / 24.8× | 26.8 / 31.6× | 31.7 / 43.9× |
| Jammer, *Boileroom 2SID* (2 × 8580) | 12.7 / 13.0× | 15.3 / 17.6× | 18.5 / 29.8× |

- The preset doesn't change the speed (Default 26.2 / 34.2× on *Anal'ogue*). Setup
  (config and load) 3.4–12.2 ms, against reSIDfp's 4.9–11.4 and reSID's 3.4–8.5 ms.
- **Loudness** before the gain, EBU R128 over 60 s, 29 tunes (14 random 6581 and 14
  random 8580 single-SID PSIDs from HVSC #85, seed 85, plus *Anal'ogue*), against
  reSIDfp's default: 6581 **+2.55 LU** (SD 1.01, +0.94…+5.11), 8580 **+3.03 LU** (SD 0.25).
  Presets move it by 0.1 LU at most, so the gain is one per model whatever the preset
  or edited values. The 6581's spread is the model itself; no fixed gain removes it.
- **Clipping** before the gain (180 s, samples at full scale inside the engine): DRAX's
  *Expand Side 2* (8580) 34 (Default) / 47 (Trurl 8580R5 1489), Jammer's *Drum Fool*
  (6581) 57 / 66 (Grue); reSIDfp 0 on both, reSID 80 and 23.
- **With the gain** (scratch-patched build, same values): 6581 +0.00 LU (Default) and
  −0.03 LU (Grue), 8580 −0.00 / −0.01 LU against reSIDfp; no full-scale samples on those
  tunes, the highest true peak −2.10 dBTP. The library as committed wasn't re-measured over
  HVSC (not verified); its test measures the saw tone at −1.40 dB (6581) and +0.28 dB
  (8580) against reSIDfp, against +1.2 / +3.3 dB without the gain.
- **Brightness** (energy-weighted spectral centroid, a rough guide): on the 6581 Lankila is
  darker than reSIDfp (median of 15 tunes 3,652 vs 3,768 Hz; *Anal'ogue* 2,733 vs 3,259),
  on the 8580 brighter, near reSID (3,798 vs 3,652 and 3,776). Grue's preset and Default
  are within 15 Hz at the median.
- **Size**: +50 KB on the arm64 app with the UI (§2.5).

**The presets** (`lankila_presets.cpp`): 23 for the 6581 (Default plus 22) and 3 for the
8580 (Default plus 2).

- **Data**: sidplay2.ini's `[Filter…]` sections, copied as they are; JSIDPlay2's
  `jsidplay2.ini` has the same numbers in all 24 (it adds only `ResonanceFactor=1.0`,
  and `VoiceNonlinearity=1.0` on the 8580s). The chips' markings in the tooltips come
  from the raw measurements: github.com/martinpiper/C64Public,
  `MusicStudio2/RESID-FP/trunk/fc-curves/` (FC → Hz every 8 steps, one folder per
  contributor, fetched 2026-10-06). That copy is a checkout of Lankila's own
  sidplay-residfp SVN, which `assets/fc-curves/` cites as the source since #248 (§5.7).
- **Names** "6581R4AR 3488 (Grue)" (revision, date code, who measured it), the ini's
  revision even where a curve file says otherwise (ZrX's 0384, 1984 and 3684, Alankila's
  3984 and Nata's are "R2" there). Trurl's "8580R5 3691" is marked R4 on the chip. **Keys**
  in files and on the command line: `grue-6581r4ar-3488`, `alankila-6581r3-3984-1`,
  `lordnightmare-6581r4-1986s`, `krullo-6581`.
- **Order**: the ini's, Default first: Alankila, LordNightmare, ZrX, Trurl, Nata, Grue,
  KruLLo, Enigma. It's the order sidplay2-fp and JSIDPlay2 users know, and files store
  keys, so it can change later.
- **Default** is the 0.1.1 builder's own values (above), not sidplay2.ini's shipped
  choice (Alankila 6581R4AR 3789 and Trurl 8580R5 1489, which their tooltips mention).
- **Key mapping**: `DistortionRate` → attenuation, `DistortionPoint` → distortion
  nonlinearity (confirmed by JSIDPlay2's names, `Attenuation` and `Nonlinearity`).
  libsidplayfp 0.1.1 itself reads `DistortionAttenuation` and `DistortionNonlinearity`
  (`utils/SidFilter.cpp`), so it **never read the ini's distortion keys** and kept its
  defaults 0.5 / 3.3e6, which are exactly the ini's values: the same sound either way.
  `DistortionCFThreshold` is read nowhere in 0.1.1 and is left out.
- **8580**: the builder resets everything to its defaults before a section and overrides
  only the groups it has, so an 8580 preset is Type4 k and b plus the defaults (voice
  nonlinearity 1.0).
- Not verified: how the sidplay2-fp console app chose the 6581 or 8580 section per chip
  (its source isn't in libsidplayfp's tree); that Alankila's 3984-1 and -2 are two chips
  (from a file named `6581R2_3984_1_or_2_cwmk4.txt`); the week/year reading of "1986 S"
  and "0486 S". Enigma's chips have no curve files.

**Settings and profiles**: Lankila's settings (`LankilaSettings`, the profile's engine
since #241) have a preset per model and the values; in files `lankilaPreset6581`/`8580`
and (`attenuation`, `distortionNonlinearity`, `voiceNonlinearity`,
`baseResistance`, `offset`, `steepness`, `minimumFetResistance`) and `lankila8580` (`k`,
`b`), as JSON objects of those names in the engine group (§4.2). They work like the SOASC
presets: a preset named alone brings its values, explicit values override them and make
it Custom (noted), an unknown key is noted and becomes Default, and a file without them
reads as the defaults with no note. A hand edit makes that model's preset Custom
(`editLankila6581/8580`).

- **Hash** (§4.2): until #241 the Lankila value objects counted only when they differed
  from the defaults, so profiles from before them kept their hashes. Since #241 (by
  decision) a profile has only its own engine's members and every one counts: every
  hash changed once (pinned by a test: the ready-made reSIDfp Default 6581
  `fnv1a64:08f539d303d354ec`, 8580 `fnv1a64:43e1243f06f811bc`, and one per engine).
  Nothing persisted keyed on them yet. An older flipSID turns a Lankila profile into
  reSIDfp on save (§4.2, "Profiles grow").
- **Ready-made profiles** (§4.2, #241): Lankila's Defaults and one profile per community
  preset, "Lankila · 6581R4AR 3488 (Grue)".
- **flipsid-render**: `--engine lankila` (needed since #241: another engine ignores
  Lankila's options, noted), `--lankila-preset6581/8580 KEY`, and
  `--lankila6581 name=value,…` / `--lankila8580 k=V,b=V` with the settings file's names,
  applied after the preset wherever they are on the line. `--list-presets` prints every
  preset's key, name and a value line that pastes back exactly. `player_probe --bench`
  and `--switch` cover Lankila.

**Not verified**: TSan (it crashes before `main()` on this Mac, even a hello-world, Apple
clang 17, macOS 26.6.2; the thread test should run under TSan on Linux CI), and GCC 10,
MinGW and MSVC builds (no compiler here; the portability rests on reading the code). The
Engine panel's Lankila rows are tested headless only.

#### The reSIDfp-grue engine (2026-12-15)

flipSID's fourth engine is **reSIDfp-grue**: the libresidfp in Grue's VICE fork
(vice-gsync, `vice/src/lib/libresidfp`), upstream libresidfp's git head (1.3.0a) plus
about 1,800 lines of chip work, with the fork's **chip profiles**: 6581s measured and
fitted one by one. It's shown as **"reSIDfp-grue"** (`Engine::Grue`, `"residfp-grue"` in
files). The user's decisions (2026-12-15): a fourth engine, with stock reSIDfp staying the
default; its own repository; the library and the chip profiles only, no per-value editing
yet. The details below are **[PROPOSED]**.

- **Source**: split out of the VICE fork with its history (26 commits touching the
  folder, each naming its fork commit) into its own repository, **residfp-grue**. Pinned
  in both fetch scripts as `lib/residfp-grue/` from the extlib mirror
  (`gitlab.com/dahliazone/pc/extlib/residfp-grue.git`), a mirror of
  `github.com/grue74/residfp-grue`. The pinned commit `98361db` (2026-12-16) is the
  fork's `vice/src/lib/libresidfp` at `b4e27dbbae` ("reSIDfp: 8580 settings (resonance,
  switch DC, sample level) and 8580 chip profiles") plus the repository's README and one
  fix; it adds the measured 8580 envelope DAC, pulse+triangle, output noise and filter
  paths, and three per-chip 8580 setters whose defaults give the earlier output.
  - **The fix** (`98361db`, made in residfp-grue; the same in the fork as `e946a6e6ce`):
    the fork's additions to the filter's sums could index outside the summer and mixer
    tables. An 8580 with every input routed into the filter (`$D417` low nibble `$F`) and
    no filter mode read before the mixer table and **crashed flipSID** (2026-12-16,
    with the earlier pin `884d694`). The indexes are clamped now; in-range ones, and so
    the sound, are unchanged. A test plays that case on both models.
  - `e801e49` between them only added the README's note on the SX-64's 2200 pF caps.
  - The fork's 8580 work is in progress (the user, 2026-12-15), so the 8580 is expected
    to change with later pins.
- **Wrapper** `lib/cmake/residfp-grue/CMakeLists.txt` (target `ext::residfp_grue`):
  - `Makefile.am`'s sources minus `version.cc` (an `extern "C"` symbol the stock library
    also defines) and `residfp/residfp.cpp` (the C++ wrapper API, unused). `siddefs-fp.h`
    and `sidversion.h` are configured from their templates, the version from
    `configure.ac`.
  - **Namespace**: a public compile definition `reSIDfp=reSIDfpGrue` renames the
    library's namespace. `dumpbin /symbols` on the MSVC library: 854 external symbols, all
    in `reSIDfpGrue` except standard-library templates, compiler constants and the global
    `matrix<short>` template of `array.h`, which is the same text in both libraries.
  - **Headers**: both libraries have `SID.h` with the same include guards, so only
    `grue_emu.cpp` sees the grue headers, through a generated `<residfp_grue/SID.h>`;
    `flipsid_engines` links the library with `$<LINK_ONLY:…>` so the define doesn't
    reach other files.
  - Its resamplers already keep a 32-bit fraction, so flipSID's resampler patches to
    libresidfp aren't needed.
- **Emu** (`GrueEmu`, a `sidemu` like libsidplayfp's own, `clock()` copied from it):
  - **A 6581 gets its own filter tables** (`SID(true)`): every 6581 value of the fork is
    per chip, so two players (say, the player and a render) can play different chip
    profiles at once. Setting one up builds its tables on 6 threads: 60–170 ms in an MSVC
    Release build (the first one is the slowest). The player makes its chips with each
    session, on the worker thread (`Session::create()`), so **every 6581 tune or subtune
    start with this engine takes about 60 ms longer** than with stock reSIDfp, which
    builds its tables once per process. The render thread never waits for it. Not
    measured on slower machines; caching the tables per profile would remove it.
  - **An 8580 shares the library's tables** (`SID(false)`) and is given its filter
    curve, combined waveforms, resonance, filter-switch DC and sample level, in
    `residfp_init()`'s order. The cutoff curve and the resonance live in the one 8580
    filter config, so they're the process's: the last 8580 chip made sets them for all
    8580s (with dual SID's two 8580s on different profiles, the second chip's win). The
    switch DC and sample level are the chip's own.
  - The values are applied in VICE's order (`residfp.cc`, `residfp_init()` and
    `residfp_apply_params()`), in VICE's units: the same profile strings, the same
    clamping.
- **Chip profiles** (`grue_presets.h`): Default (VICE's defaults, which the fork now
  calls "reSIDfp stock") and the fork's 25 6581 profiles (since the fork's `fd0c0cbbd6`
  in the library, `chip_profiles_6581.inc`; before that in `sidfilterpresets.c`): the
  16-chip average and chips measured by Grue, Trurl and Rixa (6581, 6581R3, 6581R4AR).
  One of them, "6581 4383 SX-64 (Trurl)" (`trurl-6581-4383-sx64`, added 2026-12-16 from
  the fork's `e5ad0806ad`), is a chip recorded in an SX-64 with its original 2200 pF
  filter caps (a C64 has 470 pF), fitted with those caps held; "6581 4383 (Trurl)"
  (`trurl-6581-4383`, 2026-12-17, fork `4a43710142`) is the same chip recorded in a C64,
  where it sounds very different. "6581R3 4885 (Trurl)" (fork `5e113c7bf8`, recorded in
  a C128D) has the key `trurl-6581r3-4885-c128d`: its filter curve doesn't match the
  Trurl 6581R3 4885 Antti Lankila measured in 2008 (Lankila preset `trurl-6581r3-4885`),
  so it isn't taken to be that chip. The same day the fork refitted Trurl's 0784 and
  Rixa's 0586 and 6581R3 4885 to SID TEST V13 (same keys, new values), and added "6581 3384
  (Trurl)" (`trurl-6581-3384`, fork `d305094ee1`) and "6581 3084 (Trurl)" (`trurl-6581-3084`,
  fork `7c79761530`), then "6581R3 4785 (Trurl)" (`trurl-6581r3-4785`) and
  "6581R3 0486S (Trurl)" (fork `84bf2e57c6`). The 0486 S is Trurl's first SID, likely the
  chip behind the Lankila preset `trurl-6581r3-0486s` (its curve is within 0.3 octave),
  but the fit is a new one from a SID TEST V13 recording, so it has its own key,
  `trurl-6581r3-0486s-v13`. The caps are a profile
  value, `oldCaps` (VICE's `SidResid6581OldCaps`, 0 or 1; 1 for this profile only), so
  they go wherever the profile goes; `GrueEmu` sets them with `set6581caps()` where the
  fork's `residfp_init()` does, before the other filter values. They're generated into
  `grue_chip_profiles.inc` by `tools/grue_presets/update_grue_presets.py` from a fork
  checkout, as VICE's own strings, parsed at first use like VICE parses them (unknown
  names skipped, values clamped). The script stops if the fork adds or drops a profile,
  so names, keys and texts are chosen by hand. The 8580's (built 2026-12-15, with the pin
  `884d694`): Default (the library's own: VICE's "8580 model, reSIDfp sample level") and
  the fork's five `chip_profiles_8580[]`, hand-copied: the average of five recorded
  8580R5s, Grue's 5092 pair and 3488, Rixa's 0689 and Trurl's 1489. Each sets the cutoff
  curve, resonance, filter-switch DC and sample level. All are ready-made profiles (66 in
  all). VICE's default is its average; flipSID's Default stays the library's own, as for
  the 6581 **[PROPOSED]**.
- **Settings**: `GrueSettings` holds a preset and every value per model, all integers in
  VICE's units (35 for the 6581, 5 for the 8580). In files they are `gruePreset6581` and a
  `grue6581` object with every value, the defaults too (§4.2); `gruePreset8580` and
  `grue8580` likewise. A file from before the 8580 profiles gets the three new values'
  defaults, which is the sound it had; one from before the SX-64 profile gets `oldCaps`
  0 (470 pF), likewise. Being written, `oldCaps` changes every reSIDfp-grue 6581
  profile's hash (§4.2), so their loudness is measured again; the engine wasn't on `main`
  yet (2026-12-16).
- **Compared with VICE** (2026-12-15): Jeff's *Anal'ogue* and Martin Galway's *Wizball*,
  30 s at 48 kHz, through `flipsid-render` and the fork's headless `vsid` (build
  `out/mainbuild/build-headless`, 2026-12-15, with the same library plus experimental
  8580 switches that are off unless set in the environment), for Default and four
  profiles. The third-octave band levels (63 Hz–16 kHz, averaged over 29 s) differ by
  0.03–0.19 dB on average, and the overall level by at most 0.14 dB. Each profile
  changes the same tune's spectrum by 0.8–2.2 dB on average, about ten times more. The
  players' timing differs, so the samples weren't compared one by one.
- **Not done**: the per-value editing UI (the profile's values are kept and saved, but
  only the preset is chosen in the Engine panel), flipsid-render options for single
  values, filter curve graphs and `player_probe`. `engineCaps()` for the engine is all
  false (no dither, passband or
  external filter switch).
- **Binary size**: see §2.5.

**Not verified**: GCC, Clang and the macOS universal build (only MSVC 2026 on Windows
was built; the wrapper uses the stock libresidfp wrapper's flags, and the VICE fork
builds the same sources with MinGW GCC), TSan, the Engine panel's grue rows beyond the
headless tests, and how the profiles sound to anyone but the fork's measurements.

#### Dual SID: two chips at $D400 (2026-12-15)

A 1-SID tune plays on two chips at once, both at $D400 and getting the same writes, like
a SIDFX in its mirrored mode (§7.1, "SIDFX"), for hearing two chips side by side: a 6581
and an 8580, or two 6581 profiles. The user's decisions (2026-12-15): the two chips hard
left and right, with a slider for the separation; the second chip any profile, so that
two different 6581s can be compared. The rest is **[PROPOSED]**.

- **Why not libsidplayfp's second SID**: `SidConfig::secondSidAddress = 0xD400` is
  accepted (`c64::addExtraSid()` allows $D400–$D7FF), but the extra SID's bank maps
  $D400–$D41F to the new chip, which hides the first one: it replaces it, it doesn't
  mirror it. Mirroring there would mean patching libsidplayfp.
- **A mirror chip** (`core/engines/mirror_chip.cpp`), built like the write tee (§7.3): a
  sidbuilder around two of the factory's, one per chip, whose chip stands in
  libsidplayfp's one SID slot and holds a chip of each: the first in the model
  libsidplayfp chose, the second in its profile's.
  - Writes go to both, with the voice mutes and the filter switch (the first profile's)
    already applied. Clock, sampling and reset go to both; the second chip samples with
    its own profile's method and digi boost.
  - Reads come from the first chip, the one the tune would play on alone, as the SIDFX
    answers them from SID 1. A tune that reads OSC3 or ENV3 follows that chip; the
    second may then hear writes it wouldn't make itself.
  - libsidplayfp sees one chip and mixes its buffer; the session mixes the second
    chip's buffer next to it. The first chip works at the position libsidplayfp keeps
    for the one chip (`sidemu::bufferpos()` isn't virtual, so the rewind after each
    chunk can't be seen); the second keeps its own.
  - **Two engines in step**: their resamplers can make a sample more or fewer per chunk,
    and reSID's rounded step drifts about 12 frames in 10 minutes from the others
    (`cyclesPerSample()`). libsidplayfp ends every chunk with the chip's `clock()`;
    there the mirror fills a short second chunk up with its last sample, and the next
    access carries at most two extra samples over and drops the rest. So the second
    chip stays in step with the first by the emulated cycle, within two samples. One
    engine on both makes the same counts, and nothing is filled or dropped.
  - The write tee goes outside the mirror, so a USB SID device gets the tune's writes
    once, for one chip.
- **The second chip's profile**: the one picked in the Output panel, of any model and
  engine; Automatic (the default, and for a picked profile that's gone) is the default
  profile of the other model than the first chip's (`applyDualSid()` in resolve.h, for
  the tune's profile and for a compared one). Its own builder means its own values: a
  profile holds values for its own model only (§4.2), and builder-wide settings such as
  reSIDfp's filter curves and combined waveforms strength are per builder. The profiles'
  gains aren't applied yet (§4.2, "Loudness").
- **1-SID tunes only**: tunes with two or three SIDs play as they would without it
  (the mix has three inputs, and a 2SID tune mirrored would need four chips).
- **The mix** (`ChipMix::dual()`): the first chip (the tune's profile) goes left, the
  second right. A separation s from 0 to 1 gives each chip (1 + s) / 2 of its level on
  its own side and (1 − s) / 2 on the other: 100% (the default) is each chip alone on its
  side, at one chip's level, so no louder than one chip; 0% is both in the middle at half
  level. The render thread reads the separation from an atomic at every chunk and
  remixes only when it changed, so the slider is heard at once without a new session. A
  mono output gets the average of the two.
- **The setting** is global, like the stereo mix (§4.2, "One profile, one sound"): the
  Output panel's "Dual SID" switch, its Left chip and Right chip rows (the profile heard
  on the left, and a picker with an Automatic button for the right) and its Separation
  slider; while it's on, the same two rows are also in the Engine panel's Defaults (the
  user, 2026-12-15: where the profiles are chosen, and which side is which); `output.dualSid`, `output.dualSidProfile` and
  `output.dualSidSeparation` in `settings.json`. `EngineSettings` carries `dualSid`,
  `dualSound` and `dualChip` to the session, so a change continues the tune seamlessly,
  as a profile change does. `flipsid-render --dual-sid [--separation PCT]` renders it
  with the other model on the same sound, in stereo by default.
- **Cost**: twice the SID emulation. Wizball, 60 s, reSIDfp, MSVC release on the
  user's Windows machine: 15× real time alone, 9× with dual SID. The binary grows by
  5,120 B over the reSIDfp-grue branch (flipsid.exe 7,432,192 → 7,437,312).
- **Checked** (`engines_dual_sid_test.cpp`, hand-made tunes): on each of the four
  engines, each side matches its chip alone, for a 6581 and an 8580 and for two 6581s
  with different values: reSID and Lankila bit for bit, reSIDfp and reSIDfp-grue within
  1% RMS (their noise is shared process-wide by the chips of a model). Four pairs of
  different engines stay within two samples of the second chip alone, also after a
  10-minute fast-forward. The first chip's reSIDfp combined waveforms strength stays its
  own. A tune that jams on an 8580's OSC3 doesn't jam with the 8580 mirrored behind a
  6581, so the reads come from the first chip. Two-SID tunes render the same with and
  without it. On Wizball (the first, one-builder version), the 6581's third-octave bands
  were within 0.07 dB of a 6581 alone.
- **Not built**: per-chip gain (the 8580 plays about 2.3 dB louder than the 6581 in
  Wizball, by RMS); the second chip's own filter switch; a second-chip option for
  `flipsid-render`; mirroring on USB SID hardware, which would send the same writes to
  two sockets through `planSockets()` (§7.3; a SIDFX mirrors by itself and needs
  nothing).
- **Not verified**: GCC, Clang and macOS builds; the Output panel by hand.

### 2.5 Binary size

**The budget** (user decision, 2026-10-07): **about 5 MB per platform** is the target,
not a hard limit. It keeps flipSID lean and steers the technology choices, but a feature
worth having can be added even though it grows the binary; say what it adds.

Release, stripped, in bytes:

| Build | M1 (2026-09) | Before M2 (`025589e`) | After M2 (`ac3ada5`, 2026-09-28) |
|---|---|---|---|
| macOS arm64 | 2,615,784 | 2,665,784 | **3,300,696** (+635 KB) |
| macOS universal | **5,499,368 (x86_64 2,874,512 + arm64 2,615,784), over 5 MB** | – | not measured |
| Linux aarch64, GCC 10 | 3,684,256 | 3,725,224 | 4,553,080 (+828 KB) |
| Windows x86_64, MinGW-w64 GCC 12 `-O3`, runtime DLLs not included | 4,248,576; +1.06 MB with `-static` (earlier build) | 4,306,432 | **5,454,336 (+1.15 MB), over 5 MB** |
| Windows x86_64, MSVC 19.44 `/MT` `/O2` | – | – | not measured; **5,711,872 on 2026-10-13 (`76f99a9` plus #350), over 5 MB; 6,065,664 (+353,792) on 2026-10-14 with the HVSC UI (#181), the first that links libarchive and liblzma** |

- **What M2 added** (macOS arm64):
  - The settings store and ROMs: +227 KB (2,665,784 → 2,898,360). yyjson is 137 KB of
    it, linked into the app for the first time; the rest is c64_roms 22 KB, app_settings
    18 KB, settings 15 KB, json 11 KB, file_io 8 KB and the Settings window 7 KB.
  - The library, Browser, Tune Info, Search and song ends: +384 KB (→ 3,282,584). Most is
    core/library, also linked for the first time (about 240 KB of object text before
    dead-stripping); the Browser and Tune Info panels are about 75 KB and Search's UI
    about 53 KB of object code.
  - The review fixes: +18 KB (→ 3,300,696).
  - Not taken: yyjson without its fast float conversion (writes 0.6 as
    `0.59999999999999998`) or without non-standard JSON (loses comments in hand-edited
    settings).
- **What the Lankila engine added** (#240, 2026-10-06; AppleClang Release, stripped,
  against `54017a1`):

  | Build | Before | Engine, presets, settings | + Engine panel UI (now) |
  |---|---|---|---|
  | macOS arm64 | 3,666,904 | 3,700,216 (+33,312) | **3,716,856 (+49,952)** |
  | macOS x86_64 slice | 4,052,664 | 4,085,696 (+33,032) | not measured (about +50 KB expected) |
  | macOS universal | 7,730,144 | 7,796,216 (+66,072) | not measured |

  - From the arm64 linker map, before the UI: resid-fp 13.7 KB (`sid.cc` 5.2, `wave.cc`
    4.8, `filter.cc` 2.2), our Lankila files 11.7 KB (the preset table 7.8, the emu 2.8,
    the builder 1.0), and about 8 KB more in the settings, profile and factory code. The
    UI (preset combo, value fields, text) is the other 16.6 KB. No static tables: each
    chip allocates about 285 KB at setup at 44.1 kHz (§2.4).
  - arm64 is now 3.72 MB, 74 % of the 5 MB budget; x86_64 about 4.1 MB (82 %). Linux and
    Windows weren't measured; the guess of 60–100 KB before the work was high.
- **What the reSIDfp-grue engine added** (2026-12-15; MSVC Release `/MT`, against
  `56227b1`): `flipsid.exe` 7,330,304 → **7,432,192 (+101,888)**, `flipsid-render`
  835,072 → 925,184 (+90,112). That's the library (a second libresidfp, with the fork's
  per-chip 6581 code), the emu and builder, the 18 profile strings and their table, and
  the profile and UI code. No static tables: a 6581 builds its own filter tables at setup
  (§2.4). macOS and Linux weren't measured.
- **What the filter curve graphs added** (#248, 2026-10-07; AppleClang Release, stripped,
  against `0f82121`): macOS arm64 3,849,464 → **4,114,344 (+264,880)**. The measured
  curves are 54 KB of embedded text; the rest, about 210 KB, is ImPlot and the panel.
  arm64 is now 4.11 MB, 82 % of the 5 MB budget. The x86_64 slice and the other platforms
  weren't measured (expect about +270 KB each). Not done: storing the curves as a binary
  table (about 25 KB instead of 54), which would trade the original text for 29 KB.
- **What USB SID output will add** (§7.3, #291; an **estimate**, nothing is built):

  | Part | Per architecture | Basis |
  |---|---|---|
  | libusb 1.0.30, static, logging off | 80–100 KB | Homebrew's arm64 build has 98,304 B of text with logging on; not measured in our build |
  | core/sidout, hardsid, the write tee, the UI | about 40 KB | A guess from modules of similar size |

  macOS arm64 would go from the last recorded 4,114,344 B to about 4.25 MB (85 % of the
  budget), and the universal file up by 240–280 KB. Windows and Linux aren't estimated.
  The measured before and after replace this with the libusb task. **Out of date for
  macOS since 2026-10-10**: the macOS build doesn't link libusb (§7.3), so the first row
  is replaced there by our IOKit transport, about 700 lines of source, not measured.
- **Optimisation level** (MinGW, same sources): `-O3` 5,454,336 B, `-O2` 4,367,360 B,
  `-Os` 3,436,032 B. Most of what `-O2` saves is in SDL (1.95 → 1.48 MB of code in its
  archive), Dear ImGui (1.24 → 1.07 MB) and miniaudio; the emulators barely change
  (reSIDfp 88 → 65 KB, reSID 43 → 34 KB). Suggested: Release at `-O2`, keeping `-O3` for
  libsidplayfp, libresidfp and reSID, which would bring MinGW under 5 MB. Not changed;
  the user's call. **[OPEN]**
- Where the M1 arm64 binary went (approximate, from linker maps and before/after builds):
  SDL ~1.24 MB, ImGui ~545 KB, classic reSID ~180 KB (128 KB of it waveform tables),
  libsidplayfp + libresidfp ~150 KB, fonts 106 KB, miniaudio 79 KB, the player 53 KB, and
  the rest (our other modules and glue) about 0.26 MB. The developer tools aren't shipped
  (`flipsid-render` is 577 KB). Since then, reSID's `filter8580new.cc` added 17 KB
  (stripped `flipsid-render`, 2026-09-27).
- reSID's zero-initialised filter tables cost no file size (§2.4; MinGW needs the §2.2
  flag change for that).
- SDL is the biggest part: its **dynamic API table** references every SDL function, so the
  linker can't drop any of them. Turning the table off needs a change to `SDL_dynapi.h` (or
  an internal define), which saved about 0.6 MB per architecture on the placeholder app, at
  the cost of users no longer being able to swap in a newer SDL at run time. **[OPEN]**
- The universal macOS file carries two architectures and is now over 5 MB. Whether the
  budget counts per architecture or per shipped file is **[OPEN]**. Ways out: count per
  architecture, turn off the SDL table, or ship separate macOS downloads per architecture.
- FreeType (#139, 2026-11-15): the macOS arm64 Release binary went from 6,087,936 to
  6,450,528 bytes, **+354 KB** with the trimmed module set of `lib/cmake/freetype/` and
  stb_truetype no longer compiled. Not measured per module; the TrueType bytecode
  interpreter and the auto-hinter are the big parts, and the UI needs both.
- Smaller savings not taken yet: `IMGUI_DISABLE_DEFAULT_FONT` (ImGui's built-in font,
  ~26 KB), and `MA_ENABLE_ONLY_SPECIFIC_BACKENDS` for unused miniaudio backends (not
  measured).

## 3. Architecture

```
┌──────────────────────────── UI (ImGui) ────────────────────────────┐
│ Browser │ Search │ Playlist │ Now Playing │ Profiles │ Song lengths │
└──────────────┬───────────────────────────────────────────┬────────┘
               │ commands / state snapshots                │
┌──────────────▼──────────┐   ┌────────────────────────────▼────────┐
│ Player (worker, render) │   │ Library                             │
│  libsidplayfp engines   │   │  HVSC index, STIL, Songlengths      │
│  profile → engine cfg   │   │  user song lengths (overlay)        │
│  miniaudio output       │   │  search index                       │
└──────────────┬──────────┘   └────────────────────────────┬────────┘
               │                                           │
┌──────────────▼───────────────────────────────────────────▼────────┐
│ Profiles & Assignments   │ Playlists   │ Settings   │ Platform    │
│ (resolve profile/tune)   │             │            │ (media keys)│
└───────────────────────────────────────────────────────────────────┘
```

### Modules

Built in M1 (2026-09): core/common, core/log, core/engines, core/output, core/player, ui
and the app. M2 (2026-09-28) added core/settings and core/library, and the app now links
both. Each module is a static library `flipsid_<name>` (alias `flipsid::<name>`) with its
public headers under `include/flipsid/<name>/`; `src/core` uses no SDL, ImGui or GL.

- **core/common**: lock-free building blocks: `SpscQueue`, `AudioRing` (float frames,
  free-running positions, writer-requested flush, end-of-stream mark) and `TripleBuffer`
  for snapshots. Atomics shared between threads sit 128 bytes apart (Apple Silicon's cache
  line; Intel prefetches pairs of 64-byte lines). Since M2 also:
  - `file_io.h`: `fileio::writeFileAtomically()` (§4.5), `readWholeFile()`, and
    `pathFromUtf8()` / `utf8FromPath()`, which every path from settings or the UI goes
    through (Windows). Moved here from core/settings, so core/library needn't link
    core/settings and with it yyjson, the engines and libsidplayfp. **[PROPOSED]**
  - `timed_wait.h`: `flipsid::waitFor()`, which every timed wait uses (§2.2, TSan).
- **core/log**: the app's log file (§4.5) plus stderr, printf-style (`std::format` is
  missing in g++-10, and libc++'s float formatting needs macOS 13.3).
  `log::RealtimeThreadScope` marks real-time threads; logging from one aborts debug builds.
- **core/settings** (M2): `settings.h` (`Settings`, `SettingsStore`, §4.5), `json.h`
  (yyjson's `Reader` and `Writer`, `mergeMissing`), and the engine settings as JSON
  (`readEngineSettings()` / `writeEngineSettings()`, in §4.2's spellings), for profiles
  and playlists. `json_file.h` (M4) loads any of flipSID's own JSON files the same way
  (missing, corrupt kept as `.bad`, unreadable turns saving off), for settings and
  profiles. Loaded and saved on the UI thread only.
- **core/engines**: `SidSound` (one engine's settings as a variant, sampling, filter,
  digi boost; #241) and `EngineSettings` (a sound plus chip, clock, stereo and sample
  rate), free of libsidplayfp's types so profiles and the UI don't need its headers;
  `sid_sound.cpp` (the engine switch, a profile's model, the presets' names, the range
  checks); the factory that turns settings into a builder and a `SidConfig`;
  `ReSIDBuilder` (§2.4); `TpdfDither`; `cyclesPerSample()`, each engine's exact rate; and
  `sameSound()`, whether two settings sound the same (everything but the sample rate; a
  profile's name isn't in them, so renaming one restarts nothing). Only the reSID and
  Lankila builders see libsidplayfp's private headers. Planned (§7.3) **[PROPOSED]**: a
  write tee, a builder that wraps any of the three and hands each SID write on, for USB
  SID output; it needs the private headers too.
- **core/sidstate**: the per-voice SID state (oscillator, envelope, registers) that feeds
  visuals. It's fed by the player's SID writes, whatever the output.
- **core/sidout** (planned, §7.3) **[PROPOSED]**: host-driven SID hardware output, with
  no USB or libsidplayfp type in it: the stream of SID writes from the render thread,
  the scheduler that releases them against the audible clock, tempo and pitch
  correction, the socket plan, the device interface, and one service thread (priority
  raised like the render thread's) that does all device I/O.
- **hardsid** (planned, §7.3) **[PROPOSED]**: the HardSID 4U driver behind core/sidout's
  device interface: the protocol codec, the status parser and the USB transport, which
  is IOKit directly on macOS (`transport_iokit.cpp`) and libusb on Linux and Windows
  (`transport_libusb.cpp`, the only code that includes `libusb.h`).
  `tools/hardsid_probe` is its bring-up tool.
- **core/player** (`Player`): plays tunes into core/output. Every call comes from the UI
  thread and returns at once, unless the command queue is full: then it waits up to 2 s,
  drops the command and logs it. The UI reads a `PlayerSnapshot` each frame. Two threads
  of its own:
  - the **worker** reads files, parses tunes, and creates, fast-forwards and destroys
    sessions. It alone allocates, logs and wakes the UI, and it skips queued commands
    that a later one makes pointless;
  - the **render thread** plays the current session into the ring. It never allocates,
    logs or does I/O (except once when a tune jams the CPU and libsidplayfp throws), and
    locks only to sleep: 1–10 ms while the ring drains, backing off to 250 ms, and until
    woken while paused. Its priority is raised (a time-constraint policy on macOS since
    #427, `THREAD_PRIORITY_HIGHEST` on Windows, and MMCSS "Pro Audio" while it has a session
    since #426) because a fully loaded machine starved it into
    underruns; on Linux `SCHED_FIFO` or a negative nice where the user's limits allow
    (#200). **[PROPOSED]**
    Stronger options per OS and a ring-length setting: §2.1, "Underruns under full CPU
    load".

  The threads talk through lock-free queues (sizes in `src/core/player/shared.h`), triple
  buffers for status and an atomic for the position.

  - **Sessions**: a session is one libsidplayfp engine and builder playing one subtune
    with one set of settings at one output format. It records what libsidplayfp set up,
    not what the settings should give: the chip models from `SidInfo::sidModel()`, and the
    C64 model from the end of `SidInfo::speedString()` ("50 Hz VBI (PAL)", "60 Hz VBI (PAL
    FIXED)"), which has no field of its own. Why (the header, forced, a default) comes
    from the settings and the header. Each counts its frames exactly, and
    the render thread keeps a small stream map (ring position → session frame, and
    whether that segment began with a flush). The audible position is the ring's read
    position minus the device's latency, never reaching back across a flush.
  - **Transitions**: load, subtune, next/previous, stop and seek take a hold at once
    (§2.1) and release it when the new audio is in the ring. Load, subtune and
    next/previous start playing; seek keeps play or pause; stop means paused at the
    subtune's start with the ring already filled, so play starts at once. A failed load
    keeps the current tune playing, and leaves a paused or stopped one (an ended one is
    stopped) as it was (#562, 2026-11-27): load() unpauses the output up front, so the
    worker pauses it again (`Command::pausedBefore`); before, the old tune came back as
    if it played. A playlist goes on past an entry that didn't load
    (`PlayerSnapshot::failedLoads`) after its notice, even while the tune before it plays
    on; the user's Play/Pause or Stop in those 5 s calls the skip off; next/previous at the first or last subtune do
    nothing but say so in the status bar (#399, below). **[PROPOSED]** A stopped tune keeps its state until the next one has loaded
    (it showed "Playing" for about 100 ms before, 2026-09-28). After an interrupted job,
    the tune comes back only once the command queue is empty.
  - **Seeks** skip `mix()` and emulate at about 20× real time with reSIDfp and 30× with
    reSID (§2.4). A newer seek retargets the running one. **[PROPOSED]**
    - **Forward seeks fast-forward the playing session** (M2, #196): the render thread
      lends it to the worker (render message `Lend`, retired reason `Lent`), which runs
      it to the target and hands it back with a new lineage (`Session::setIdentity()`).
      Only when the engine settings haven't changed and the target is past what's
      already rendered; the seek waits up to 100 ms to hear whether a pending engine
      switch was taken. Commando 1:00 → 2:00 (reSIDfp resample, Release, null device):
      6.0 s before, 2.9–3.0 s now. **[PROPOSED]**
    - **Backward seeks** (and everything else) re-emulate from the subtune's start: about
      1/20 of the target position with reSIDfp (60 s ≈ 3 s), 1/30 with reSID. A test's
      reSID seek 0:06 → 0:07 took 72 ms, back to 0:05 433 ms (Release, under load); a
      Debug 1:01 → 1:00 took 15.7 s.
    - **Fast, inexact rewind** (#397, user request 2026-10-25, not built; Grue's idea):
      an option, off by default (a menu and Settings), that emulates only the C64, not
      the SID, up to N seconds before the target (the CPU, CIAs and VIC timing run, the
      SID's writes are only remembered), then hands the SID emulation the registers and
      runs it fully for the last N (Settings, 0 s or more, default 5 s), so envelopes and
      filter settle before the sound. A tune that reads the SID back (OSC3, ENV3) falls
      back to the exact seek. **[OPEN]** how to detach the SID in libsidplayfp without
      editing its clone, and whether long forward seeks use it too.
    - **Background prerender for fast rewinding** (#445, user request 2026-11-06, not
      built): an option in Settings that emulates the playing subtune ahead on a
      background thread, with playback's engine and settings, and keeps the result, so a
      seek into the prerendered range is immediate and exact (unlike #397). A change to
      the engine, profile or sampling, a subtune change and a load throw it away.
      Emulation only, not for a HardSID or an Ultimate. **[OPEN]** what is kept (audio is
      about 11.5 MB a minute at 48 kHz stereo 16-bit, so long tunes need a cap; snapshots
      need save states libsidplayfp 3.x doesn't have), how the SID state and visuals
      follow such a seek, how far it renders (play forever, unknown lengths), the
      default, whether it pauses on battery, and whether it replaces #397.
    - A seek past the subtune's length ends it at once, as reaching the end does (§4.3).
    - A load that fails and cuts a lent seek short brings the tune back at the seek's
      target; a tune that jams while fast-forwarding stops, as a jam while playing does
      (before, the old session played on).
  - **Song ends** (M2, #154; rules in §4.3): the render thread ends the stream exactly at
    the length (render message `SetEnd`, retired reason `Ended`) and renders any fade-out
    into the ring itself, so the fade stays exact through buffering and seeks. The worker
    starts the next subtune once the device has played the end. `song_end.h` has
    `SongEndOptions`, `LengthSource`, `SubtuneLength`, `SongLengthLookup`,
    `SilenceDetector` and `fadeOutGain()`; `Player::setSongEnd()` and
    `setSongLengthLookup()` set them; the snapshot gains `lengthMs`, `lengthSource`,
    `lengths`, `songEnd`, `songsEnded` and `lastEnd`. Until `setSongEnd()` is called
    nothing ends, so the tools and older tests behave as before. The worker's 250 ms wait
    shortens as an end nears, down to 5 ms while the device plays it out.
  - **ROMs** (M2, #192; §4.6): `c64_roms.h` (`loadC64Roms()`), `Player::setRomDirectory()`,
    `SessionParams::roms`, `PlayerSnapshot::roms` and `romsInUse`, and `TuneInfo::basic`.
  - **Engine switches without a gap**: the worker fast-forwards a new session to the render
    position + 100 ms, lined up in emulated time (§2.4), until it's at least 30 ms ahead.
    The render thread plays the old session up to exactly that point and crossfades over
    10 ms, equal-power across engine or sampling changes, linear otherwise (measurements
    in `renderer.cpp`). A switch 102 s into a tune continues within 2 frames of the same
    musical moment. Because the new session starts from the subtune's start, a switch at
    0:30 was heard 1.4–2.0 s after asking on a real device (0.5 s into a tune: ~270 ms in
    the tests). While paused, a switch is a transition at the paused position instead (it
    shows as "Seeking"). **[PROPOSED]**
  - **Power-on delay** is fixed per tune (FNV-1a of the MD5, mod 8192 cycles) instead of
    libsidplayfp's random one, so seeks, switches and renders are exact and repeatable.
    **[PROPOSED]**
  - **Output changes** go through `Player::openOutput()`, which parks the render thread.
    If the ring keeps its format, playback continues seamlessly; otherwise the sessions
    are recreated at the audible position under a hold. With no device open, sessions are
    made for 48 kHz stereo, but a transition never finishes, because the hold lifts only
    once the device has applied the flush: the player stays busy and the UI shows
    "Playing 0:00" (seen during M1, not re-run after the review fixes). The app changes
    the rate only when that interrupts nothing (§2.1). A recreation that a load, stop or
    subtune change cuts short comes back if that command fails (a bad file), so a reopen
    at a new rate just before a load can't leave the device silent while it says
    "Playing".
  - **Failures**: a CPU jam stops playback with the error in the snapshot, and play
    restarts the subtune. The worker catches libsidplayfp's exceptions per job. Tune files
    are capped at 4 MB, and header strings are read as Latin-1 and converted to UTF-8
    (core/library reads them as Windows-1252, §4.1). **[PROPOSED]** Before libsidplayfp
    sees a PSID/RSID, `tune_files.cpp` checks that its data offset leaves at least the two
    bytes libsidplayfp reads there inside the file (#474, 2026-11-15), and one more when
    the header's load address is 0: the first two data bytes are then the load address,
    the read lands after them (#557, 2026-11-27); otherwise libsidplayfp 3.1.1 reads past
    its buffer (§2.4). Refused as "not a valid SID file: its data offset is
    past the end of the file", the same path as any unreadable tune, so a playlist moves
    on. A local 15-line check, not `library::parseTuneHeader()`: that would make
    core/player depend on core/library, and would also refuse headers libsidplayfp
    accepts (a data offset inside the header).
  - **SID hardware** (planned, §7.3) **[PROPOSED]**: once a USB SID device is
    configured, every session gets the write tee. The render thread pushes the current
    session's SID writes and its markers (begin, sync, end, stop) into core/sidout's
    stream and publishes the audible cycle with a running flag. The stream reaches the
    render thread through its attachment, under park, like the ring.
- **core/library** (M2): the HVSC library: tune identity, headers, Songlengths.md5,
  STIL.txt and BUGlist.txt, the scan and its cache, the index, search, and a service that
  runs them in the background. It uses no SDL, ImGui, yyjson or libsidplayfp, only
  core/common, core/log and Threads. Details in "Library as built" below.
- **core/songlengths**: the user overlay (M5, §4.3). The Songlengths.md5 parser is in
  core/library since M2, and `src/CMakeLists.txt` still lists this module; whether the
  overlay gets its own module or joins core/library is **[OPEN]**.
- **core/profiles** (M4, #144; #241): `profile.h` (`Profile`, the reSIDfp Defaults' fixed
  ids, `newProfileId()`, `profileHash()`, a profile as JSON, schema 1's conversion),
  `ready_made.h` (the 34 ready-made profiles), `profile_store.h` (`ProfileSet`: every
  profile, the drafts and the defaults; Restore; `ProfileStore`: `profiles.json`),
  `resolve.h` (#150) and the internal `sound_json.h` (a sound's JSON), §4.2. Links
  core/settings for the JSON helpers and the file handling.
- **core/playlist**: since #214 Liked Songs (`liked_songs.h`: the model, `liked.json`,
  §4.4); the playlist model, persistence, import and export come with #149.
- **ui/**: ImGui panels and theme, without SDL. The panels draw the player's snapshot and
  return `ui::Commands`, which the app carries out. `FrameScheduler` and `PlayerFrames`
  decide when frames are drawn (§5.1). M2 added the following, and ui now links
  core/settings and core/library:
  - `library_view.h`: `LibraryView` (index, status, configured, searchResults, filter,
    filterBusy, defaultSongLengthMs), what the app hands `MainWindow::draw()` each frame,
    and `PlayRequest`, used by `Commands::playFile`.
  - `selection.h`: one `SelectionModel` shared by the panels, holding a
    `LibrarySelection{md5?, path, subtune}` and which panel made it (`Source`: Browser,
    Search, Playlist). It finds the tune again after a rescan, by path, then by MD5.
  - `browser_tree.h`, `tune_details.h` (`SubtuneLengthRow`), `library_panels.h`
    (`BrowserPanel`, `TuneInfoPanel`), `search_panel.h` (`SearchPanel`, `SearchThrottle`),
    `search_format.h` and `settings_window.h`.
  - `Commands` gained `playFile`, `reveal`, `refreshLibrary`, `rereadLibrary`,
    `browserFilter`, `search`, `redrawIn` and `searchShown`, and lost `play`. `MainWindow`
    gained `selection()`, `searchPanel()`, `showInBrowser()` and `setBrowserFilter()`.
  - A new panel has to be added to both tables in `MainWindow::panelVisibility()` and
    `setPanelVisibility()` for its open state to be saved.
- **core/output**: `AudioOutput` (the miniaudio device, the ring, device events) and
  `OutputStage` (the callback's work, testable without a device); the contract is in
  §2.1. The hardware targets aren't here: the Ultimate is the `ultimate` module (§7.1),
  and USB SID devices are planned as core/sidout and hardsid (§7.3). For those,
  `AudioOutput` has a null-device open path (#297, §2.1), so the ring is still
  consumed in real time when SID hardware plays and no audio device is open.
- **apps/flipsid**: the SDL window, GL context and event loop; the command line
  (`flipsid::cli`); and the device policies (`DeviceIdlePolicy`, `ReopenPolicy`,
  `RatePolicy`), unit-tested without a device, with the time passed in. The mapping from UI
  commands to the player (`applyCommands`) isn't tested yet. M2 added
  `app_settings.cpp` (load, apply and save the settings), `app_library.cpp` (the
  `LibraryService`, its cache path, the library commands; `applyLibraryCommands` runs
  inside `applyCommands`), `app_song_end.cpp` (song-end options, and `takeSongLengths()`,
  which hands the library's Songlengths.md5 to the player) and `reveal.cpp` (show a file
  in the file manager, §5).
- **platform/**: media keys and "now playing" (SMTC / MPNowPlayingInfoCenter / MPRIS)
  and the macOS menu bar; file associations are there (#163, §2.2).

### Library as built (M2, 2026-09-28)

core/library's public headers, all in `namespace flipsid::library`:

| Header | What |
|---|---|
| `md5.h` | `Md5` (16 bytes, ordered, `hex()` / `fromHex()`), `Md5Hash`, `Md5Hasher`, `md5Of()`, `hvscMd5(file)` (§4.1) |
| `tune_info.h` | `TuneInfo`, `parseTuneHeader(span, TuneHeaderError*)`, `describe()`, `windows1252ToUtf8()`, `tuneParserVersion` |
| `song_lengths.h` | `SongLengths::parse(text, Stats*)`, `lengthMs(md5, subtune)`, `lengthsMs(md5)`, `pathHint()`, `contains()`, `entry(i)`, `memoryBytes()`; `loadSongLengths(path)`; `SongLengthsLoader(path, onDone)`, its own thread; `songLengthsPath(hvscRoot)` (§4.3) |
| `stil.h`, `buglist.h` | `StilDatabase` (`parse`, `load`, `find(hvscPath)`, `findDirectory()`, `stats()`), views `StilEntry` / `StilBlock` / `StilField`, `reflowStilText()`; `BugList` (`find`, `reports(path, subtune)`, `listed()`) |
| `catalog.h`, `scanner.h` | `Catalog` (folders with times; files with size, time, MD5, status and header fields), `saveCatalog()` / `loadCatalog()` (§4.5); `scanCollection(root, previous, ScanOptions, ScanProgress*, cancel)` → `ScanResult`, `readHvscVersion()`, `normalCollectionRoot()`, `isTuneFileName()` |
| `library_index.h` | `LibraryIndex::build(IndexSources{catalog, songLengths, stil, bugList}, cancel)`: `mode()`, `tunes()` (`LibraryTune`), `folders()`, `childFolders()`, `findFolder()`, `findPath()` (any case), `findMd5()`, and per tune `lengthsMs()`, `tuneInfo()`, `filePath()`, `stilEntry()`, `bugReports()`, `sources()` |
| `text_fold.h`, `search.h` | `foldForSearch()`, `searchTerms()`, `passesFilters()`, `search(index, SearchQuery)` → `SearchResults`, `IncrementalSearch`, `SortKey`, `SearchSort`, `sortHits()`, `startSongLengthMs()` (§5.4) |
| `tree_filter.h` | `filterTree()`, `TreeFilterResult`, `TreeFilterWorker` (the Browser's filter box, §5) |
| `library_service.h` | `LibraryService(onChange)`: `setSources(LibrarySources{hvscRoot, songLengths, stil, bugList, cacheFile})`, `refresh(rereadEverything)`, `index()`, `status()`, `search()`, `searchResults()`, `waitUntilIdle()`. Every call comes from the UI thread and returns at once |

- **Sources** come from the Settings paths (§4.5). A standalone Songlengths.md5 or
  STIL.txt, when set, overrides the HVSC folder's own `DOCUMENTS/` file; there is no
  separate mode switch. **[PROPOSED]**
- **Modes** (`LibraryIndex::mode()`): Collection; SongLengthsOnly, used only when there's
  no collection with tunes: it lists the Songlengths.md5 entries that have a path comment
  (the rest are found by MD5 only), and their tunes can be found and selected but not
  played; or Empty. A partial collection lists only the files it has. **[PROPOSED]**
- **The service** runs loading, scanning, indexing and searching on its own threads and
  calls `onChange` (which wakes the app's event loop) when something new is ready. With a
  cache it publishes the cached index first and checks the collection after; the first
  run without one publishes nothing until the full scan is done. It saves the cache only
  when the catalog changed; a new index re-runs the last search; the problems list starts
  over with each load. A collection folder that disappears keeps the cached index,
  browsable but not playable, with a problem reported. **[PROPOSED]**
- **Threads and lifetimes**: STIL and BUGlist have only a blocking `load()` (the service
  calls it on its thread; tests use `std::async`), while Songlengths.md5 also has
  `SongLengthsLoader`. `StilEntry` and the other views point into their database, so it
  is shared as `std::shared_ptr<const StilDatabase>` and never moved once views exist.
  `TreeFilterWorker::clear()` makes its thread let go of the index.

**Header parser** (`parseTuneHeader`, #136) **[PROPOSED]**:

- Lenient: it rejects only what it can't read structurally (NotSid, UnsupportedVersion,
  Truncated, BadDataOffset, NoData). A data offset inside the header is rejected too,
  though libsidplayfp would take it. Semantic checks (RSID reserved fields, relocation
  range, more than 64 KB of data, RSID init under ROM, MUS) are left to libsidplayfp at
  play time, so such tunes are still indexed.
- It stores the effective load and init addresses, and play $FFFF becomes 0. Songs are
  clamped to 1–256 and an out-of-range start song becomes 1, as libsidplayfp does. Flags,
  speed bits, relocation bytes and extra-SID bytes are kept raw and decoded by accessors
  (`sidCount()`, `sidAddress(i)`, `sidModel(i)`, `songSpeed(n)`, `videoStandard()`,
  `basic()`, `psidSpecific()`, `musData()`).
- Extra SIDs follow libsidplayfp: an invalid 2nd SID with a valid 3rd makes the 3rd SID
  number 2 (model bits 8–9). An extra SID of unknown model is returned as Unknown;
  "same as SID 1" is the caller's to apply.
- Speed past 32 songs follows libsidplayfp: version 1 and PlaySID-specific tunes wrap
  around, all others use bit 31. The spec says plain PSID v2 wraps too, but v2 and v2NG
  can't be told apart.
- Strings are Windows-1252 (§4.1), stop at the first zero byte and aren't trimmed. The 5
  bytes Windows-1252 leaves undefined become C1 controls.
- Checked on all 61,158 `.sid` files of the local HVSC #85: every field equals what
  libsidplayfp reads. Also 25k fuzzed headers and every truncation of each version under
  ASan and UBSan (Linux).

**STIL and BUGlist** (#138) **[PROPOSED]**:

- Bytes that aren't UTF-8 are read as Windows-1252, decided per line (a valid UTF-8 line
  is kept). The 5 undefined bytes become U+FFFD here, not C1 controls as in headers.
- Paths match with any ASCII case, `\` as `/`, and the leading `/` optional. A path listed
  twice keeps its first entry (the rest are counted).
- Field text keeps the file's line breaks as `\n`; continuation lines lose their 9-space
  indent, deeper indents stay, and a blank line in a comment is a paragraph break.
  `reflowStilText()` joins hand-wrapped lines: a break becomes a space unless the next
  word would have fitted on the line (measured against the field's longest line, at least
  60 characters); a next line starting in lower case always joins; indented and blank
  lines keep their breaks. 40 kept breaks sampled from HVSC all looked deliberate.
- `findDirectory()` looks only at the tune's own folder, not its parents.
- Parsing never fails on content: unknown labels become COMMENT, stray or misindented
  lines continue the current field, a bad `(#n)` (outside 1..256) drops the lines up to
  the next marker or entry, text outside an entry and empty entries are dropped, and old
  STIL's `BUG:` field is accepted.
- BUGlist: a text starting "Subtune #N " is about subtune N (one number only: "Subtune #3
  and #4" is about the whole file); a `(Name)` credit belongs to the bug above it.
- Files over 64 MB are refused (Songlengths.md5 too).

**Scan** (`scanCollection`, #141) **[PROPOSED]**:

- It reads `.sid`, `.psid` and `.rsid` in any case, skips names starting with ".", and
  follows symlinked folders up to 32 levels. Files over 4 MB aren't read and count as "not
  a tune"; non-tunes stay in the catalog so they aren't read again, while unreadable files
  are retried on every scan.
- Each folder is identified by device and inode (the file ID on Windows): a link back to
  a folder above it is left out and reported as a problem.
- A folder that can't be listed or stat'ed keeps its previous contents, gets a time that
  never matches (so the next scan lists it again) and is reported; a dangling link makes
  its parent be listed again next time.
- A collection that had tunes and is found empty keeps the last index and cache, with the
  problem "looks empty (not mounted?)"; only a user Refresh accepts an empty result.
- Change detection: folder times by default. A user Refresh, or a new HVSC version,
  compares every file's size and time; "Read Every Tune Again" (`rereadEverything`)
  reads every file. A file changed in place in a folder whose time didn't change is
  missed until a Refresh. A cache from another `tuneParserVersion` is still shown while
  every file is read again.
- The HVSC version comes from `DOCUMENTS/hv_sids.txt` ("Release 85"), else the newest
  `UpdateNN.hvs`'s "Resulting Version:"; the index falls back to STIL's.
- Threads: twice the cores, at most 16, at the "utility" QoS on macOS (about 10 %
  slower).

**Index** (`LibraryIndex`) **[PROPOSED]**:

- It lists everything under the root; the user's own folders are category Other. It isn't
  cached: it's rebuilt from the catalog at each start (127 ms), so a new Songlengths.md5
  or STIL.txt never needs a rescan.
- Its order compares folded names (case and accents ignored, ties by bytes), with a
  folder's own tunes before its subfolders. The Browser reorders the top and puts
  subfolders first (§5).
- `findMd5()` returns HVSC's own copy first. The release year is a leading year from 1900
  to 2099; "198?" and "19??" are unknown and left out whenever a year filter is set.

**Measured** (Release, Mac mini M2, 2026-09-28, other builds often running at the same
time; the targets were set for this work):

| What | Result | Target |
|---|---|---|
| Full scan, 61,168 files, 336 MB, files in the OS cache | 2.1–3.4 s (by threads: 1 → 10.4 s, 4 → 3.5 s, 8 → 2.7–3.0 s, 16 → 2.0–2.4 s); 3.96 s in the app under load. Cold not measured (needs root to drop the cache) | |
| Checking against the cache | 11.5–14 ms by folder times; 190–215 ms comparing every file | |
| Cache file | 9.7 MB; saved in 32–34 ms, loaded in 22–40 ms | |
| Index build | 127–142 ms | |
| Warm start (cache, documents, index) | first index 155–197 ms after starting the service | < 300 ms |
| Songlengths.md5 (5.2 MB) | 13–25 ms, 4.3 MB of memory (Debug app: 114–121 ms) | |
| STIL.txt (3.66 MB) | 11 ms cached, 37 ms cold, 3.7 MB of memory (Debug 80 ms) | |
| BUGlist.txt | 0.07–0.5 ms, 6 KB | |
| MD5 of all files / parsing all headers | 0.62–1.1 s / 0.02–0.05 s | |
| Memory | index 20.3 MB (7.4 MB of it search text) + sources 18.4 MB ≈ 39 MB; the process about 70 MB RSS, 76 MB physical footprint on a warm start (measured by the reviewer, not re-measured) | < 100 MB |
| Linux Docker, over the bind mount | scan 19 s, warm start 0.36 s (Docker's file I/O) | |

A single-threaded read of all 61,158 files took 9–14 s (plain Python 7.8 s), so the scan
is bound by opening files, and the cache is what makes starts fast.

**HVSC #85 as found** (the local copy, 2026-09-28):

- 61,157 HVSC tunes, plus the user's own `nice/` (44 tunes) and `tests/` (1, a copy of
  `/MUSICIANS/0-9/4-Mat/Filter.sid`) folders, which show after DEMOS. No HVSC tune
  appears twice, and every tune in HVSC's own folders is in Songlengths.md5.
- All are PSID v2–4 or RSID v2–3 with data offset $7C and the load address in the data:
  no v1, no MUS, no header bytes 0x80–0x9F. 589 BASIC RSIDs, 364 two-SID and 27
  three-SID tunes, 6,475 with relocation info, 9 with more than 32 songs and speed bits
  set; 1,233 header strings fill all 32 bytes with no terminator.
- STIL.txt: 3,750,199 bytes, 109,002 CRLF lines, header "STIL v85 - SID Tune Information
  List (June 28, 2026)", ending `### END OF STIL ###`. 18,898 entries (248 of them
  folders, composer notes such as "(RH)"), 24,358 blocks, 7,129 `(#n)` markers (highest
  56), 50,991 fields (TITLE and ARTIST 19,481 each, COMMENT 9,504, NAME 1,768, AUTHOR 757).
  Only COMMENTs wrap; the longest line is 90 bytes. Every path exists in the collection.
- STIL.txt has 3 bytes in 0x80–0x9F: two 0x9A (Windows-1252 "š") and one 0x82 in
  "Orph\x82e" (`/MUSICIANS/A/Ares/Worms_preview.sid`), a DOS code page "é" that shows as
  "‚": probably an HVSC data bug (not confirmed with the STIL maintainer).
- BUGlist.txt: 7,532 bytes, 30 entries, 57 fields; 27 bugs have a `(Name)` credit, 3
  don't; no `(#n)` lines; 2 texts start with "Subtune #N".

**Loose ends** (found at the merge, not fixed) **[OPEN]**:

- Two Windows-1252 decoders with different rules for the 5 undefined bytes (headers: C1
  controls; STIL: U+FFFD). HVSC #85 has none of them, but there should be one.
- Three whole-file readers (Songlengths, STIL, `fileio::readWholeFile`).
- Two `TuneInfo` types: `flipsid::TuneInfo` (the player's, MD5 as hex from libsidplayfp,
  Latin-1) and `library::TuneInfo` (a `library::Md5`, Windows-1252). Inside
  `flipsid::library` the name means the library's, which is easy to mix up.

## 4. Data model

### 4.1 Tune identity

A tune is identified by its **HVSC MD5**, the same hash `Songlengths.md5` uses
(libsidplayfp `SidTune::createMD5New`). A subtune is `(md5, subtune#)`. Paths are kept
as hints only, so assignments and playlists survive HVSC updates that move files.

As built (M2):

- `library::hvscMd5()` is the MD5 of the whole file, which is exactly what
  `createMD5New()` computes for PSID and RSID. It equals libsidplayfp's on all 61,158
  `.sid` files of the local HVSC #85. It's our own RFC 1321 code (about 540 MB/s on the
  Mac mini M2), not libsidplayfp's hashlib, a private header that would tie core/library to
  libsidplayfp. **[PROPOSED]**
- `createMD5New()` returns nothing for non-PSID formats; `hvscMd5()` still hashes the
  file. HVSC #67 and older used another MD5 (`createMD5`, in `Songlengths.txt`), which
  isn't supported.
- Header strings are **Windows-1252**, as `SID_file_format.txt` specifies; the M1 player
  (`worker.cpp`) reads them as Latin-1. The two differ only in bytes 0x80–0x9F, which
  no HVSC #85 header has. **[PROPOSED]**

### 4.2 SID profiles

A profile is a named set of emulation and output settings. The **output target**
(emulation, an Ultimate device or, planned, USB SID hardware) is **not** part of a
profile; it's chosen in the Output tab (§7.1, §7.3).

#### All possible profile settings

✅ = exposed in the v1 editor. The rest are in the schema from the start (so profiles and
playlists stay forward compatible) but stay at defaults or are hidden until later.

| Group | Setting | v1 | Notes |
|---|---|---|---|
| Engine | Emulation: reSIDfp / classic reSID 1.0 / Lankila (resid-fp 2011) / reSIDfp-grue (the VICE fork's libresidfp) | ✅ | §2.4; Lankila since 2026-10-06 (#240), reSIDfp-grue since 2026-12-15. Since #241 a profile has one engine and only its settings |
| Chip | Model 6581 / 8580: the profile always plays it | ✅ | Decided 2026-09-29: the header picks the profile, the profile decides the chip |
| Chip | Chip preset for the model: 6581R2, 6581R3, 6581R4 (SOASC); 8580R5 (SOASC); Default; Custom | ✅ | Built 2026-09 (#202): named after the real chip it was fitted to; has values for reSIDfp and reSID, and a profile uses its engine's (§2.4) |
| Filter | Filter on/off | ✅ | |
| Filter | Lankila's filter values per model (6581: 7, 8580: k and b) and its community preset per model (22 + 2, Default, Custom) | ✅ | Lankila only; built 2026-10-06, typed under Advanced (§2.4, §5) |
| Filter | reSIDfp 6581 filter curve | ✅ | "Filter character" slider |
| Filter | reSIDfp 6581 filter range | | Shared by every reSIDfp chip in the process (libresidfp 1.2.2), so not per profile as it stands (§2.4) |
| Filter | reSIDfp 8580 filter curve | ✅ | |
| Filter | reSID 6581 and 8580 filter bias (mV, VICE's units) | | Classic reSID only (§2.4) |
| Filter | reSID filter model (`filter8580new.cc` / `filter.cc`) | | Later (#204, §8) |
| Filter | reSIDfp DAC leakage, 6581 offset, DC-blocker resistance | ✅ | Per chip in libresidfp 1.2.2; built 2026-10-07 (#247) in the Engine panel's Experimental section, in no preset (§2.4) |
| Filter | reSIDfp old 6581 caps | | Process-wide, like the range: not per profile as it stands (§2.4) |
| Waveforms | Combined waveform strength (average / weak / strong), per model | | reSIDfp. Built (§2.4); the R4 preset sets strong |
| Digis | 8580 digi boost | ✅ | |
| Machine | Clock: PAL / NTSC / old NTSC / Drean / PAL-M + force | ✅ PAL/NTSC | Not a profile's since #241: the tune's header, or a global forced clock (per tune with #158) |
| Machine | CIA model (6526 / 8521 / 6526W4485) | | Affects some CIA-timed tunes |
| Machine | Power-on delay | | Affects some RSID tunes. M1 fixes it per tune from the MD5 (§3) |
| Sampling | Method: interpolate / resample-interpolate; fast sampling | ✅ | Affects brightness (§2.4) |
| Sampling | Triangular dither | | Classic reSID only (§2.4) |
| Sampling | reSID resampler passband (Hz) and gain (%) | ✅ | Resample only; built 2026-10-07 (#247), in reSID's Experimental section since the same day (§2.4) |
| Output | **Gain** (dB) | ✅ | 6581 and 8580 levels differ a lot |
| Output | C64 output stage / DC and low-pass colouration | ✅ reSID's switch | reSID's external filter on/off, per profile, in its Experimental section since 2026-10-07 (§2.4); reSIDfp's DC blocker is its Experimental value; anything more is later |
| Output | Fade-out length at song end | | |
| Multi-SID | Settings for each chip (model, filter, gain) for 2SID/3SID | | Until then, all chips use the same settings |
| Multi-SID | Stereo placement / separation for each SID | | Stereo on/off is the Output panel's since #241, not a profile's |
| Multi-SID | Forced extra-SID addresses | | For tunes with wrong headers |
| Stereo | Headphone crossfeed | | |
| Voices | Per-voice mute defaults | | Mostly useful for debugging and study |
| Ultimate | UltiSID filter profile, SID socket/chip selection | | Used only when the output target is an Ultimate (§7.1) |
| SID hardware | None in the first version; a per-profile socket later, with #189 | | Planned (§7.3) **[PROPOSED]**. On USB SID hardware only three settings reach the chip: the model (it picks the socket), filter on/off, and the clock (tempo and pitch factors). The engine and its values, chip preset, sampling, dither, passband, external filter, digi boost, gain and the stereo mix are ignored there; they still shape the emulation that runs alongside |

Ready-made profiles (since #241, below): the engines' Defaults for each chip, SOASC's
fitted chips for reSIDfp, resid-fp's community presets for Lankila and the VICE fork's
chip profiles for reSIDfp-grue, 54 in all, seeded
into `profiles.json` and editable like the user's own. The user picks which one is their
default for each chip model.

#### Profile model and store as built (M4, #144, 2026-09-29)

core/profiles has the model and the file. Since #150 (below) the app loads them, the
player plays every tune with its resolved profile, and the Engine panel edits them.
**[PROPOSED]**

- A `Profile` is an `id`, a `name`, a `model` (6581 or 8580), the `EngineSettings` (§2.4)
  and a `gainDb` (±24 dB).
  - **The profile defines the chip** (decided with the user, 2026-09-29): `model` is the
    chip every tune plays on with this profile, whatever the header says. Chip
    detection only decides *which profile* a tune gets (the resolution below). Until
    #241 the engine settings' `chip` was always the model; a schema-1 file with no
    `model` still takes its engine's chip.
  - Multi-SID tunes play every chip as the profile's model, including the one HVSC #85
    tune that mixes models, until per-chip multi-SID settings exist.
  - **Two profiles, not one per clock** (decided with the user, 2026-09-29). The chip
    carries sound settings (filter curves, bias, presets); the clock carries none, and
    is about playing the tune right. Built-ins per chip *and* clock would make every
    sound profile exist twice. So the clock is resolved beside the profile (below); since
    #241 it isn't a profile's at all (a global forced clock, per tune with #158).
  - The sample rate isn't part of a profile, because the output decides it.
  - **Profiles grow.** Only the settings that are built are in the schema; unbuilt ones
    (the CIA model, the output stage, multi-SID) come later as new members. A member
    this version doesn't know is kept in the profile itself (`Profile::extra`: a compact
    JSON object, keys sorted, nested ones under their known parent such as
    `{"engine":{"newKnob":0.25}}`). So it survives a round trip through an older version,
    goes into playlists with the profile, and counts in the hash. "Every setting in the
    schema from the start" is dropped.
  - A new *value* of a known member doesn't survive that: an older version notes it,
    keeps its default and saves that. So a Lankila profile (#240) comes back from a
    flipSID before #240 as reSIDfp, with its `lankila6581`/`lankila8580` values kept as
    extras; choosing Lankila again restores it. A reSIDfp-grue profile (2026-12-15) does
    the same with its `grue6581`/`grue8580` values, so the new engine needs no schema
    change.
  - The gain is stored, but the player doesn't apply it yet.
- **Ids**: random version 4 UUIDs. The built-ins had fixed ones (`6bf9a649-…` for 6581,
  `d8817ef9-…` for 8580), came from code, and couldn't be edited or removed. Since #241
  those ids are the ready-made reSIDfp Defaults', seeded into the file like every
  ready-made profile (below).
- **Hash**: `fnv1a64:` plus 16 hex digits, over the profile's model, gain, engine (since
  #241 only its own engine's and model's members) and extra members as **canonical JSON**: compact, with every object's keys in byte order at
  every level (arrays keep their order). The order a file or another program writes the
  members in doesn't change the hash. The id, the name, the preset names and the sample
  rate don't count, so a renamed profile keeps its hash.
  - Unknown members count, since they're probably settings. A newer version that adds a
    setting fills in its default when it reads an older profile, so it hashes both sides
    of a comparison the same way.
- **Member order** in the file is always the same: `id`, `name`, `schema`, `hash`,
  `model`, `gainDb`, `engine` (in the settings file's engine order), then the extra
  members in key order. Reading a file and writing it again gives the same text.
  - It's recomputed on read, and the file's `hash` is only informative. Playlists (#159)
    compare hashes computed by the running version.
  - Why FNV-1a: it tells whether two profiles differ and needs no security. It's a dozen
    lines, where SHA-1 would be new code and core/library's MD5 would pull the library
    into core/profiles.
- **Defaults**: a default profile id for 6581 tunes, one for 8580 tunes, and `unknown`
  (6581 or 8580), which says whose default a tune with an unknown or either chip gets.
  They're kept in `profiles.json`, not `settings.json`, so the ids they name live in the
  same file. A default whose profile is missing falls back to the first profile of that
  chip; one whose profile is deleted moves to the first other profile of its model (#241).
- **`profiles.json`** (§4.5):
  - Format (schema 2, #241): `{ "schema": 2, "defaults": { "6581": id, "8580": id,
    "unknown": "6581", "clock": "pal" }, "seeded": [ ids ], "profiles": [ ... ],
    "drafts": [ ... ] }`. It's a list, so the UI's order is kept. Schema 1 had no
    `seeded` or `drafts`, every engine's members in each profile, and didn't write the
    built-ins.
  - Read forgivingly, like `settings.json`. A bad member is noted and keeps its default.
    A profile without an id gets a new one. A duplicate id gets a new one too, with a
    note, so no profile is lost. (Before #241 a built-in's id in the file was skipped.)
  - A save writes the whole list, so the last of two flipSIDs to save wins. It keeps the
    members this version doesn't know, top-level ones and each profile's own (matched by
    id), as long as the profile is kept.

**Resolution order** (first match wins):

1. Playlist entry override
2. Subtune assignment `(md5, subtune)`
3. Tune assignment `(md5)`
4. Chip detection: the PSID header says 6581 or 8580 → the user's default profile for that
   chip
5. The header says both (either) or unknown → the user's **global default profile** (a
   setting that picks the 6581 or 8580 default). *Future:* a heuristic guess (release year, STIL hints) before
   falling back to the default.

**The clock** is resolved beside the profile: the forced clock if there is one (the
profile's until #241, a global setting since), else the header's PAL or NTSC, else
(both or unknown) the user's preferred clock (default PAL). Real machines have more models (old NTSC, Drean, PAL-M; libsidplayfp
emulates them) but headers only say PAL or NTSC, so they'd be advanced choices later.

#### Resolution as built (M4, #150, 2026-10-03)

- `resolve.h`: `resolveProfile(profiles, request)` takes the header's chip and clock
  (SID 1's; Auto for unknown, either or both) and the optional more specific choices
  (playlist entry, subtune, tune; the entry's and the tune's are passed since #158, §4.4
  "Overrides", and a choice may name a chip instead of a profile). A choice whose profile
  is gone is passed over. It returns the profile (overrides applied), where it came from,
  the clock and where that came from, and the `EngineSettings` to play with: the
  profile's chip, and the clock left Auto when it's the header's (so libsidplayfp follows
  the header and says "from the tune") or forced otherwise. **[PROPOSED]**
- The preferred clock for an unknown clock is in `profiles.json`'s defaults (`"clock":
  "pal"`), next to the unknown-chip default.
- **The player** takes a `SettingsLookup` (`Player::setSettingsLookup()`), like the song
  length lookup: the worker asks it with the tune's MD5, subtune, header chip and clock
  whenever a tune loads or another subtune starts, and makes the session with the
  answer. A new lookup (a profile edited, a default changed, A/B) is asked again for what
  plays, which switches over with the usual crossfade. While a lookup is set,
  `setEngineSettings()` is ignored. **[PROPOSED]**
- **The app** (`app_profiles.cpp`) loads `profiles.json` with the settings, saves it with
  them (1 s after the last change, and on quit), hands the player a lookup over an
  immutable `ProfileSet`, and resolves on the UI thread too, for the panel and the log
  (`profile: "My reSID 6581" (the default for the tune's chip), clock PAL (the tune's)`).
- **settings.json no longer has engine settings** (decided with the user, 2026-10-03):
  `Settings::engine` is gone, an old file's `engine` group is kept unused like any
  unknown member, and nothing is migrated: tunes play with the built-ins until the user
  makes profiles.
- **A/B (the Engine panel's "Compare with" buttons; Tab until 2026-10-06)** was a
  comparison of engines: what played used another engine with the profile's other
  settings. Since #241 a profile has only its own engine's settings, so "Compare with"
  picks **another profile** (below); the debug action `ab` toggles that.
- **The Engine panel is the profile editor** (decided with the user, 2026-10-03; §5).
  The full editor (#156) adds the A/B preview and the gain; live and playlist overrides
  (#211, #158) get their own view, which shows what's changed against the profile.

**Overrides are a profile plus a few changed settings** (decided with the user,
2026-09-29). A playlist entry, a tune or subtune assignment, and the live player can each
hold a profile id and a sparse set of settings on top of it, in the profile's own JSON
spellings: `{ "profile": "<id>", "overrides": { "model": "8580" } }` keeps "Default
6581, but on an 8580" without a new profile (the clock isn't a profile's since #241: an
override of it is noted and unused; per-tune clocks come with #158). A changed `model`
or `engine.engine` follows the Engine panel's rules (`changeModel()`, `switchEngine()`),
so an override and a hand edit sound the same. That's how a playlist stores a
tune played "wrong" on purpose (a PAL tune on NTSC, a 6581 tune on an 8580). The
overrides are applied by merging them into the profile's JSON and reading the result, so
they take any member a profile has, unknown ones included. **[PROPOSED]**

- **Live overrides**: while a tune plays, the chip, clock and engine settings can be
  switched. That changes the playing tune only and shows "modified" (status bar, #210),
  with actions to drop it, save it as a new profile, save it for this tune, or keep it
  in the playlist entry. **[PROPOSED]**
- **Overrides are stored in both places.** A playlist entry can hold its own, and a
  "save for this tune everywhere" action writes a tune assignment (the whole SID
  file's, never one subtune's: user decision 2026-10-11, §4.4 "Overrides").

#### One profile, one sound (#241, 2026-10-07)

Decided with the user 2026-10-06/07, for two uses: clicking through ready-made sounds and
maybe tweaking one, and comparing sounds on a tune (a Compare view is #244). "Let's not
store things in the profile that don't belong there." This supersedes the parts of the
sections above that say otherwise (built-ins, every engine's members, the profile's clock
and stereo, the hash's Lankila rule, Duplicate).

- **A profile is one complete sound**: `id`, `name`, `schema`, the chip `model`, **one
  engine with only that engine's settings**, the filter, the digi boost (8580), the
  sampling and `gainDb`. Nothing for other engines.
  - In code (`engine_settings.h`) a `SidSound` holds `std::variant<ReSidFpSettings,
    ReSidSettings, LankilaSettings>` plus sampling, filter and digi boost; a `Profile` is
    id, name, model, `SidSound`, gain and extras. `EngineSettings` is what a session is
    made from: a sound, the chip (the profile's model, or Auto), the clock, the stereo mix
    and the sample rate. **Why a variant** rather than one struct with every engine's
    members: other engines' values can't exist (a type invariant, not a `normalize()`
    everyone must remember), `==`, `sameSound()`, the hash and the JSON become plain (the
    per-engine masking in `sameSound()` and the hash's Lankila special case are gone),
    `isValid()` checks only the engine in use, and an engine switch is an explicit
    conversion. Every alternative is plain data, so `EngineSettings` stays trivially
    copyable for the render thread (static_asserts). Cost: `std::get_if`/`std::visit`
    in the UI and the factory. **[PROPOSED]**
  - Each engine struct still has a 6581 and an 8580 half: sessions without a profile
    (flipsid-render's `--chip auto`, a player without a lookup, the HVSC tune that mixes
    models) play both. In a profile only the model's half is used: `normalize()` resets
    the other half and a 6581's digi boost, and the JSON writes only the model's half.
    **[PROPOSED]**
- **The clock is the tune's, not the profile's.** Auto follows the header, with the
  preferred clock when it doesn't say (unchanged). Forcing PAL or NTSC is a **global
  setting** (`settings.json` `playback.clock`, the Engine panel's Defaults) until
  per-tune choices come with #158. **Stereo mixing** of multi-SID tunes is the Output
  panel's (`output.stereo`). The sample rate stays the output's.
- **The engine segment edits the profile** [PROPOSED]: the new engine starts from the
  **matching preset** when there is one (a SOASC preset has values for reSIDfp and
  reSID, so "reSIDfp, 6581R3" becomes "reSID, 6581R3" with reSID's bias), else from that
  engine's Default (Custom, and into or out of Lankila); reSID's fast sampling and dither
  start off; the model, sampling, filter, digi boost and gain stay
  (`switchEngine()`). Hand-edited values are dropped by a switch away and back; it's a
  draft, so Revert brings them back.
- **The chip segment** keeps the engine; the new model's values start from the engine's
  Default (`changeModel()`). **[PROPOSED]**
- **One hash** over every member but the id, the name and the preset names (they only
  name values, [PROPOSED] kept): the model, the gain, the engine object (only the
  profile's engine and model) and the extras, as canonical JSON. No special cases; the
  other half and a 6581's digi boost can't count. Every profile's hash changed once with
  #241 (accepted by the user; nothing persisted keyed on them yet). The loudness cache
  keys on it (below), so there's no separate sound key.
- **Editing without "Duplicate first"**: any change to any profile, its name included,
  makes an unsaved **draft** of it, marked **Modified** (the panel, every profile picker,
  the status bar, the log), which plays at once. **Save** overwrites the profile, **Save
  as new…** asks a name (like New Playlist's prompt; default "<name> copy") and adds a
  profile after the original, which goes back to how it was saved, **Revert** drops the
  draft. One draft per profile, kept when another profile is picked, and kept across a
  restart. Nothing is written to the profile itself until Save. The player plays a
  profile's draft while it exists (`ProfileSet::playable()`).
  - Drafts are stored in **`profiles.json`'s `drafts` array** [PROPOSED]: profile objects
    with the id of the profile they change. Why not a separate file: drafts are keyed by
    profile id and must go with their profile, and one atomic write keeps the two
    consistent (a separate `drafts.json` could disagree after a crash or with a second
    flipSID). Older versions keep the array as an unknown member. A draft equal to its
    profile is dropped, so getting back to the saved profile any way clears Modified
    (the user, 2026-10-07: only Revert cleared it): a hand edit makes the preset Custom,
    so a Custom draft whose values are the saved profile's gets the saved preset name back
    first; numbers count as equal to float precision, since the sliders work in float (a
    curve dragged back to 0.60 is 0.6000000238), and the saved values are kept exactly;
    and switching the engine or chip back to the saved profile's brings its saved values
    back rather than that engine's Default (`restoreSavedValues()`). A draft whose profile
    is gone is dropped, noted.
  - Save as new is offered without a draft too (a copy, which is how a ready-made
    profile is kept untouched). When the original is a default, "Use it for 6581 tunes"
    (ticked) moves the default to the new profile, so saving what plays doesn't change
    what's heard [PROPOSED].
  - Save is refused (the button disabled, with why) when the draft changes the model of
    the last profile of its old model; Save as new is fine. A saved model change of a
    profile that's a default keeps the default (defaults may name either model), logged.
    [PROPOSED]
- **Every profile can be edited and deleted**, except the **last profile of a chip
  model** (then no tune of that chip could play). Delete asks first (it names the
  unsaved changes and which tunes get which profile instead) [PROPOSED]. A default that
  named the deleted profile moves to the first other profile of its model, in list order
  [PROPOSED].
- **Ready-made profiles** (`ready_made.h`), at least one per engine per chip, the
  user's fitted ones on top for reSIDfp and Lankila, only the Defaults for reSID (the
  user finds it the least interesting):

  | Engine | 6581 | 8580 |
  |---|---|---|
  | reSIDfp | Default 6581; SOASC 6581R2, 6581R3, 6581R4 | Default 8580; SOASC 8580R5 |
  | reSID | Default 6581 | Default 8580 |
  | Lankila | Default 6581; one per community preset (22: Alankila, LordNightmare, ZrX, Trurl, Nata, Grue, KruLLo, Enigma) | Default 8580; Trurl's 8580R5 1489 and 3691 |
  | reSIDfp-grue | Default 6581; one per chip profile of the VICE fork (18: the 16-chip average, Grue, Trurl, Rixa) | Default 8580 |

  54 profiles (34 before reSIDfp-grue, 2026-12-15), named **"<engine> · <what>"**:
  "reSIDfp · SOASC 6581R3", "Lankila · 6581R4AR 3488 (Grue)", "reSID · Default 6581",
  "reSIDfp-grue · 6581R4AR 3488 (Grue)" [PROPOSED naming]. Sampling Resample,
  filter on, no gain. The reSIDfp Defaults keep the built-ins' ids (`6bf9a649-…`,
  `d8817ef9-…`), so defaults and playlists that named them still work; every other one
  has its own fixed UUID, Lankila's by preset key so reordering the preset table changes
  no id. About 3 KB of binary.
  - They're **seeded into `profiles.json`**: no code-only, read-only built-ins. A new or
    schema-1 file gets every one, before the user's own [PROPOSED]. `profiles.json` keeps
    a `seeded` list of every ready-made id it has had, kept as read (deleted ones and a
    later version's included): one missing from the file but listed was deleted and
    stays deleted; one not listed is new in this version and is
    added (noted); a deleted one that a default still names comes back (an older flipSID
    drops the two old built-in ids when it saves); a model left without any profile gets
    its reSIDfp Default back. [PROPOSED]
  - **Restore default profiles** (under Defaults) adds the missing ones. On a name clash
    with a profile the user has, it asks: **Replace** (that profile goes and the
    defaults that named it name the ready-made one), **Keep mine** (the clashing ones are
    skipped) or Cancel. A replacement that would leave a model without a profile keeps
    both. An edited ready-made profile (same id) isn't reset: delete it first.
    [PROPOSED]
- **"Compare with" picks another profile** (until #244): a profile picker (the playing
  profile's model first) plays it for every tune, without changing anything, until
  **Back**; "Other…" picks another, "Edit" shows it in the panel, which otherwise keeps
  showing the profile compared from [PROPOSED]. Comparing with the profile that plays
  anyway, or deleting the compared one, ends it. The debug action `ab` compares with the
  last compared profile (or the next one in the picker, of the same model), then Back.
- **The profile picker** (the Engine panel's profile, both Defaults rows, Compare with)
  lists every 6581 profile, then every 8580 one, under one header per chip model (the
  user, 2026-10-07: easier to pick one that matches the chip), within a model by engine
  in the panel's order, then in list order; each draft
  marked "(modified)" and the playing one ▶, with a filter field at the top (typing
  filters by name) and the list keys: Up/Down, PageUp/PageDown, Home/End skip the
  headers, Enter picks, Escape closes. Shift and Alt (ranges, moving rows) don't apply to
  a single choice. [PROPOSED]
  - **Engine buttons** (the user, 2026-12-15, with 59 ready-made profiles): reSIDfp,
    reSID, Lankila, grue and All, above the filter, in every picker (dual SID's Right
    chip too). It opens on the engine of the profile chosen there (else of the one that
    plays), so it shows only that engine's profiles; one click shows another engine's
    or all. The filter searches within the engine shown. Not remembered between opens.
    **[PROPOSED]**
- **profiles.json schema 2** (§4.5). Member names stay schema 1's (`preset6581`,
  `filter8580Curve`, `residBias6581`, `lankilaPreset6581`, `lankila6581`, …; #247
  adds reSID's `residPassband` and `residGain` after `dither`, and reSIDfp's
  `dacLeakage`, `offset6581` (6581 profiles) and `dcbRes` after the preset's values;
  reSID's `residExternalFilter` follows `residGain` since 2026-10-07)
  [PROPOSED]: only what's written changes (the profile's engine and model), so a
  flipSID before #241 still reads a schema-2 profile with the same sound. The engine
  object's order: `engine`, `sampling`, reSID's `fastSampling`, `dither`,
  `residPassband`, `residGain` and `residExternalFilter`, `filter`, `digiBoost` (8580),
  the preset, its values, reSIDfp's experimental values.
  - Reading a schema-2 profile, another engine's or model's members (and schema 1's
    `chip`, `clock`, `stereo`) are noted and dropped, not kept as extras. Unknown members
    under such an object go with it; unknown members directly under `engine` stay extras
    (which engine they belong to can't be told) [PROPOSED]. An engine or model change
    drops the old one's object from the extras too (`normalize()`), so the hash doesn't
    change at the next read.
  - A save merges back only what this version doesn't know from the old file's object,
    so a converted file or an engine change never brings back old members; `drafts` is
    always written, even empty, so a reverted draft can't come back from the old file.
- **Converting schema 1** (on read; each profile by its own `schema`, else the file's):
  each profile keeps its own engine's values for its model (the preset check uses only
  that engine's half of a SOASC preset, so a reSID R3 profile whose reSIDfp curve was
  edited stays R3) and drops the rest silently, with one note per profile naming the
  non-default values it lost; a schema-1 Custom whose own values equal a preset stays
  Custom [PROPOSED]. The forced clock and the stereo mix move to `settings.json`: the
  default 6581 profile's (Auto and stereo when it had none), each differing profile noted,
  and only when `settings.json` hasn't got `playback.clock`/`output.stereo` yet (an old
  flipSID may write schema-1 profiles into a schema-2 file later) [PROPOSED]. The file is
  copied to `profiles.json.schema1` once, before it's first saved [PROPOSED], and both
  files are written at once, `settings.json` first: if it can't be written, `profiles.json`
  isn't converted this session (the clock and stereo would be lost), and the next start
  tries again. The user's file (checked 2026-10-07) converts to: "6581
  codise" reSID **8580** Default with interpolate and fast sampling (its 6581 R2 and
  Lankila Grue choices were for the other model, and are dropped, noted); "Codise's 8580"
  reSIDfp 8580 Custom (curve 0.69, strong waveforms). "6581 codise" is the default for
  6581 tunes, so 6581 tunes play on an 8580, as they did.
- **flipsid-render** builds one sound the same way: `--engine` picks it, the preset and
  value options apply to that engine, and another engine's options are **ignored with a
  note** on stderr (render_ab.sh passes the same options to every engine) [PROPOSED].
  `--clock` and the channels stay render options.
- **Debug actions** (app-level checks, on a copied `FLIPSID_PREF_DIR`): `draft` (nudge
  the playing profile's curve, bias or first Lankila value), `engine` (the next engine
  segment), `save`, `saveas`, `revert`, `restore` (Keep mine), `asksaveas`, `askdelete`,
  `askrestore` (the questions, for screenshots), `advanced` and `picker` (bring the
  Engine panel to the front with Profiles, Advanced and Experimental open since #247,
  reSID's Experimental too since 2026-10-07; open
  and the profile list, for screenshots), `stereo`, `clock` (cycle the forced
  clock), and `ab`. Run 2026-10-07 on a copy of the user's files: the conversion, drafts,
  Save, Save as new, compare and Back, stereo and clock switches all worked.

#### Portable profiles

Playlists must play the same on another computer that doesn't have the user's custom
profiles. So a playlist **embeds the full parameters** of every profile it uses, not
just a name or ID:

- Every profile has a stable `id` (a UUID), a `name`, a `schema` version, the full
  parameter set, and a **content hash** of the normalised parameters.
- A playlist file has a top-level `profiles` table (id → full profile). Entries refer to
  it by `id`, so a profile used by 200 entries is stored once.
- Built-in profiles are also embedded with their parameters, because built-in defaults
  can change between app versions.
- When a playlist is loaded, for each embedded profile:
  - a local profile has the same id and hash → use the local one;
  - a local profile has the same id but a different hash → use the **embedded** version
    for this playlist, and mark it in the UI ("differs from your local profile") with
    actions to update either side;
  - there's no local profile with that id → use the embedded version, and offer to
    import it into the user's profiles.
- Tune assignments (outside playlists) refer to local profiles by `id`.

```json
{
  "schema": 1,
  "name": "Galway favourites",
  "profiles": {
    "9f1c…": { "id": "9f1c…", "name": "My 6581 R4", "schema": 2,
               "hash": "fnv1a64:…", "model": "6581", "gainDb": 0,
               "engine": { "engine": "residfp", "sampling": "resample", "filter": true,
                           "preset6581": "r4", "filter6581Curve": 0.06,
                           "combinedWaveforms6581": "strong" } }
  },
  "entries": [
    { "md5": "5f08a730b280e54fd1e75a7046b93fdc", "subtune": 1,
      "path": "/MUSICIANS/G/Galway_Martin/Delta.sid",
      "profile": "9f1c…", "lengthMs": 83500 }
  ]
}
```

#### Loudness

- **Profile gain**: each profile has a gain in dB.
- **Auto-normalize** (a global setting, can be turned on or off): each tune/subtune is
  brought to a configurable **target loudness** (default e.g. −18 LUFS). The tune is
  measured once by rendering it offline in the background (emulation runs far faster than
  real time). The result is cached in user data, keyed by `(md5, subtune, profile hash,
  clock as played, stereo for multi-SID tunes, dual SID for 1-SID tunes)` [PROPOSED]: the profile hash of what
  plays (the draft, overrides applied; no separate sound key, #241), with the playback
  conditions that left the profile with #241 beside it, since a forced NTSC or a mono
  mix measures differently. The gain is in the hash, so a gain change re-measures,
  though the measurement could be taken before the gain; and a draft gets a new hash on
  every edit, so measuring one should wait until it has been stable for a while (or
  saved). Both **[OPEN]** until auto-normalize is built.
  Until a measurement exists, the tune plays with the profile gain only.
- A peak limiter prevents clipping when normalization adds gain.

### 4.3 User song lengths

The user overlay lives in the user data directory and uses the same format as HVSC
(`md5=m:ss[.mmm] m:ss ...`), so it stays compatible with other players:

```
[Database]
; /path/or/filename.sid (comment, optional)
0123456789abcdef0123456789abcdef=3:12 1:05.500
```

Lookup order: user overlay → HVSC `Songlengths.md5` → **configurable default length**
(e.g. 3:00).

Tunes without a known length also end on **silence detection**: 3 s of silence (the
threshold is configurable) advances to the next tune. A **"play forever"** toggle, a
state button like shuffle/repeat, disables both the length and silence limits.

Editing: set the length from the current play position, type it in, or clear it.
Individual subtunes can be edited. *Future:* export entries in the format used for HVSC
submissions.

#### Short subtunes: sound effects and jingles (#330, 2026-10-11)

User request. Game tunes carry their effects and jingles as subtunes of a few seconds.
One setting keeps them out of the way.

- **Settings ▸ Playback ▸ Skip shorter than** (`playback.skipShorterSeconds`, 0–600,
  0: off). **Default 15 s [PROPOSED]**: the user's guess was "a few seconds" for effects
  and "up to maybe 30" for jingles; 15 passes over nearly all effects and the short
  jingles without taking real short tunes. Not measured on HVSC.
- **Which subtunes** (`skippedSubtunes()`, `player/song_end.h`, one rule for the player
  and the menus): those whose length is **known** (the entry's, the user's, or
  Songlengths') and under the limit. A subtune of unknown length never is. When every
  subtune of a tune would be, none is: a tune of nothing but effects is what was asked
  for.
- **Playing**: when a tune goes through its subtunes, advancing passes over them
  (`SongEndOptions::skipShorterThanMs`, `stepSubtune()`); when only short ones are left
  the tune ends there. **A whole tune whose start subtune is short starts at its first
  song** (user request 2026-10-25, `firstSong()`): the next after the start subtune that
  isn't short, else the first that isn't. Puzznic starts at a 0:14 jingle; a double-click
  plays #4 (0:27). **Next and Previous pass over them too** (user decision,
  2026-10-11: on Commando, 3:57 1:02 and 17 effects, Next stops at subtune 2), and are
  disabled when there's none that way. **Only a subtune picked by its number always
  plays**: Play Subtune, a file name's number, and a playlist's subtune entries (the
  start subtune did until 2026-10-25, see above). From such
  a one, Next and Previous go to the nearest that isn't short.
- **At the end, a notice** (#399, user request 2026-10-25): Next on the last subtune and
  Previous on the first say so in the status bar for 4 s ("This is the tune's last
  subtune.", "This tune has only one subtune."). When Just songs is why, it says that:
  "No more songs: the subtunes after this one are shorter than 0:15 (Just songs)."
  In the warning colour, to stand out (#401, `MainWindow::setNoticeWarning()`).
  (`stepLimit()` in song_end.h: the tune's end, or the rule passing over the rest;
  `Player::stepLimit()`.) The display says it briefly too, where the eye is: "last
  subtune", "first subtune", "last song", "first song" or "only one" in front of the
  subtune number, in
  the digits' colour, for the same 4 s and only while that subtune plays
  (`MainWindow::setSubtuneNote()`). Playing a playlist, its Next and Previous step through the
  playlist, so this is for the arrow keys and for tunes from the Browser and Search.
- **The mode button** (same decision): the transport's "All subtunes" button has three
  states and goes round like Repeat: **Just songs** (the default) → **All subtunes** →
  **Start subtune only**. `PlayModes::justSongs` (`playback.justSongs`, default on)
  beside `allSubtunes`; the limit stays in Settings, and with the limit at 0 the button
  has the two old states. Each state has its own icon (a list; the list with its middle
  row a lone dot; one row). The menus that add subtunes don't follow the button: they
  offer both sets either way.
- **Shown dim** (user request 2026-10-25): while the button is on Just songs, the
  subtunes it passes over are dim in the Browser's and Search's subtune rows (with a
  tooltip, "Just songs passes over it: shorter than 0:15"), the Play Subtune menu, the
  display's subtune list and Tune Info's song lengths (`passedOverSubtunes()`, the same
  rule). The playing one keeps the playing colour. Tune Info goes by Songlengths.md5's
  lengths, the ones it lists.
- **Adding**: the item nearest the click is the tune's subtunes without the short ones,
  when it has any ("Add 9 Subtunes to Active Playlist", with the hint "0:15 and
  longer"); "Add All 11 Subtunes…" follows. A tune with none short has the "All" item
  alone, as before. A plain drop on a playlist's tab or Browser row adds without the
  short ones too.
- **The menus' names and order** (same request): the playlist in front is the "Active
  Playlist", and the submenu for another playlist says what it adds.
  - Tune (Browser, Search): Add 9 Subtunes to Active Playlist · Add All 11 Subtunes to
    Active Playlist · Add Start Subtune (#1) to Active Playlist · Add Subtune to Active
    Playlist ▸ · Add 9 Subtunes to ▸ · Add All 11 Subtunes to ▸. One subtune: Add to
    Active Playlist · Add to ▸.
  - Folder: Add Subtunes of N Tunes to Active Playlist ("0:15 and longer") · Add All
    Subtunes of N Tunes to Active Playlist · Add Start Subtunes of N Tunes to Active
    Playlist · Add Subtunes to ▸ · Add All Subtunes to ▸. No counts of subtunes there:
    counting would walk the folder every frame the menu is open.
  - The drop popup: N Subtunes ("0:15 and longer") · All N Subtunes · Start Subtune (#k)
    · Subtune ▸; several tunes: Subtunes (n) · All Subtunes (n) · Start Subtunes Only
    (n).
  - Liked Songs and playlist entries (one song each): Add to Active Playlist · Add to ▸.
- **Not done**: no separate limits for effects and jingles (one number); no mark on a
  skipped subtune in the lists; the Like menu doesn't use it.
- Checked 2026-10-11 on Pac-Land (subtunes 0:03, 0:12, 0:23, …) with the debug action
  `play:`: subtune 1 played, subtune 2 was passed over, subtune 3 played. On Commando,
  `next` went 1 → 2 and then did nothing, `previous` went back to 1. The menus and the
  mode button weren't driven. Tests: `tests/player_song_end_test.cpp`.

#### Detected lengths and loops (#331, #332, 2026-10-11) **[PROPOSED]**

Not built. Tunes outside Songlengths (new releases, the user's own files) only have the
default length and silence detection.

- **HVSC's own detector isn't used.** Songlengths was first generated by `sidld` 1.0.1,
  the "Song-Lengths Detector" from the SIDPLAY home page, released under the GPL (the
  version isn't stated on the page). It builds on libsidplay 1 (≥ 1.36.55) and handles
  PSID only; its page calls it experimental and "not 100% accurate", and the database
  has been corrected by hand since. The tarball wasn't found (not in the Wayback
  Machine, 2026-10-11), so its licence file and code are unread. By a second-hand
  account (sidplay2's maintainer, 2007) it watches RAM accesses for reuse and plays past
  the end. A second, 20-year-old emulator beside libsidplayfp 3.x isn't worth it.
- **A detector of our own** (#331, a spike first): run the tune through libsidplayfp
  with no audio output and look for an end by silence (all gates off or volume zero for
  some seconds) and for a loop, the point where the stream of SID register writes starts
  repeating. It reports the **loop start** (the intro's length) and the **loop length**.
  The spike compares it with Songlengths over a few hundred tunes; its speed and hit
  rate are unmeasured. Random numbers, digis and tunes that never repeat exactly are
  expected to defeat it.
- **In the app**, if the spike holds up: on a background thread, results in a
  "detected" store that ranks below the user's lengths and Songlengths and above the
  default, shown as an estimate.
- **Lengths as loops** (#332, user idea): where a length override is set, a number of
  loops can be chosen beside a time: `intro + loops × loop length`. What is stored (the
  count or the time), how it reads in `songlengths.user.md5` and in playlists for other
  players, and a default loop count for tunes with no length are undecided. **[OPEN]**

#### The user's lengths as built (#143, 2026-10-10)

Asked for by the user with the overrides (§4.4 "Overrides"): a song's length everywhere
it plays, from the right-click menus.

- **`songlengths.user.md5`** in the settings folder (`library::UserSongLengths`,
  `core/library/user_song_lengths.h`), a valid Songlengths.md5:

  ```
  [Database]
  ; /MUSICIANS/G/Gray_Matt/Last_Ninja_2.sid
  ; user 69ecd5a4c3632079159df4205cb22055=4 11
  69ecd5a4c3632079159df4205cb22055=4:27 5:38 5:03 0:05 3:57 6:08 3:46 5:04 3:48 4:36 2:00
  ```

  The format has a length for every subtune up to the last one set, so the ones the
  user didn't set are **filled in when the file is written**, with HVSC's length or the
  default: another player can use the file as its database. The **`; user <md5>=4 11`**
  comment (ours) says which are the user's; the filler isn't read back, so it never
  becomes an override, and a corrected HVSC length shows through again. An entry without
  that comment (written by hand, or by another player) is the user's in every length.
  **[PROPOSED]** (the comment and the filling in).
- **Lookup**: the playing playlist entry's own (§4.4) → the user's → Songlengths.md5 →
  the default. Set on what plays, it counts at once. Saved with the settings; a file
  that's there but can't be read isn't replaced that session.
- **Menus**: in a playlist, Override Everywhere ▸ Length of Subtune N ▸ (N is the
  entry's subtune) has Set to Current Position (while that subtune plays or is paused)
  and Enter… (starts with the position, else the length in use). In the Browser and
  Search a tune with several subtunes has **Length ▸ one submenu per subtune**
  ("4  0:05*", "(current)" on the one that plays or is paused), each with those two
  items and Reset (user request 2026-10-11; before, only the playing or start subtune
  could be set there). Reset Override ▸ Length Everywhere takes an entry's subtune's
  back; from the Browser and Search it's all of the tune's ("Lengths Everywhere, 3
  subtunes").
- **Shown**: "2:00*" in the playlist's and the Browser's Length column with the tooltip
  "2:00 everywhere; 3:05 from Songlengths" (under an entry's own: "1:23 in this playlist;
  2:00 everywhere; 3:05 from Songlengths"), and a row a subtune in Tune Info's Overrides
  section.
- **Subtune menus** (user request 2026-10-11): the Browser's Play Subtune, the playlist's
  Change Subtune and Override Everywhere ▸ Length list each subtune with its STIL name
  ("#4 The Street (in-game)") and the length it plays for, the user's as "0:05*".
- **Not yet** (#157 and others): Tune Info's lengths grid still shows Songlengths' (the
  user's are in the Overrides section above it); the Like and Add to Playlist subtune menus, Search's
  length filter and sort, and an exported `.m3u`'s `#EXTINF` use Songlengths' too; the
  Browser marks only the start subtune's; no editor for all of a tune's subtunes at once.
- Checked 2026-10-10 with the debug action `tunelength:<row>:<ms>` on a copy of the
  user's files: a subtune set to 5 s while it played ended 5 s from its start, the rows
  showed "0:05*" and "2:00*", and the file came out as above. The menus and the field
  need the mouse: for the user to try. Tests: `tests/library_user_song_lengths_test.cpp`,
  the texts in `tests/ui_tune_details_test.cpp`.

#### As built in M2 (#137, #154; the overlay is M5)

- **Reading Songlengths.md5** (`library::SongLengths`) **[PROPOSED]**:
  - Fractions are decimal with 1–3 digits (".5" is 500 ms, as in libsidplayfp); more
    digits are cut off. Seconds have 1–2 digits and must be under 60; minutes up to 4
    digits. A length of 0:00 stays 0 ms (HVSC has none).
  - Old "(G)"-style markers are ignored, attached or on their own. An unreadable length
    keeps its subtune's slot as unknown; at most 256 lengths per entry are kept.
  - When an MD5 appears twice, the last entry wins. Entries count outside any section or
    in `[Database]` (any case). A comment is a path hint if it starts with "/" or ends
    with ".sid". A BOM, CRLF or LF, and spaces are accepted.
  - Memory: a sorted vector of 28-byte entries, one lengths array and one string pool,
    searched by binary search: 4.3 MB for HVSC #85, of which path hints are 2.3 MB (they
    could be dropped when a full collection is present).
  - HVSC #85's file: 5.2 MB, CRLF, 61,157 entries each after its "; /path" comment, 87,868
    lengths, no duplicates or markers, up to 256 subtunes per entry. Fraction digits:
    none 70,032, one 1,321, two 1,560, three 14,955. Longest 33:46.332, shortest 0:00.001.
- **Read once**: the player asks a `SongLengthLookup` by HVSC MD5, on its worker thread,
  and the app gives it the library index's database
  (`LibraryIndex::sources().songLengths`); the user overlay will go in front of it. A tune loaded before the
  database is ready gets its lengths when it arrives: on a first run without a cache,
  when the scan ends (about 4 s). **[PROPOSED]**
- **Settings** (§4.5): default length 3:00 (1 s–24 h), silence 3 s (0–600 s, 0 = off),
  fade-out 3 s (0–30 s; 0 = off until 2026-10-28), a change's fade 0.5 s (0–5 s), play
  forever off.
- **Fades** (#431, user request 2026-10-28): the Output panel's **Fade out** ("At the end
  and on a change", `output.fadeOut`, default on) switches both on flipSID's own audio
  and, since 2026-10-30, on the mixers' channels too (§7.4, where each row repeats it);
  Settings > Playback has their times (the panel's **Times...** opens that page). They dim
  the sound before the volume, which stays as set.
  - **At the end**: over the last `fadeOutMs` of a subtune that ends by its length, at most
    a quarter of it (SID tunes are often short: 3 s is less than the 5–10 s of other
    players, and a 16 s jingle fades over 4 s). A file from before the switch, where 0
    was off and the default, reads as on with 3 s.
  - **On a change** (Next, Previous, another tune or subtune, Stop) asked for while a
    subtune is heard playing: it fades out over `changeFadeMs` and the change comes once
    the fade has been heard, so nothing is cut off. Seek and Pause stay as they were (a 5
    ms ramp). Not a song end: `songsEnded` doesn't count it, so a playlist doesn't move
    on. A second change during the fade takes the first's place, a Next or Previous
    counting from the subtune the first was going to (user report 2026-11-12: two Nexts
    went one ahead, where the playlist's go two; `Worker::deferredSubtune()`; at the end
    that way the first stays). That holds in the moment the fade is over and the change
    not heard yet, when a change can't join the wait and runs at once: a step then goes
    from the waiting one's subtune too, not from the one heard (fast clicking always has a
    click in that window, which left the whole burst one subtune on); a seek or a change that can't fade (paused, loading) drops
    it. Play during a fading Stop starts the subtune
    again, where the stop would have left it.
  - **How**: the Player sends the change with `Command::fadeMs` instead of taking a hold;
    the worker keeps it (`deferred_`) and sends a `SetEnd` with `changeFadeMs`. The render
    thread places that fade where it is when the message arrives (the worker's position
    is ~90 ms behind by then, which made the gain jump in the first try), ending the
    stream there plus the fade, and starts it from the gain of a song-end fade under way
    (a longer square curve through it), so it never goes back up. At that end the worker
    runs the change instead of moving on. It's heard about 150 ms (the ring) after asking.
  - **For a mixer** (#432, §7.4): with Fade out off and an active mixer, the fades are
    timed but not heard (`SongEndOptions::fadeAudio`): the stream ends at full level where
    they end, and the mixer fades the channel. The snapshot's `fadeStartMs`, `fadeMs` and
    `changeFade` say when.
  - **Only when something fades** (#482, user report 2026-11-18): with local output off
    and no active, automatic mixer (`App::fadeHeard()`), nothing can ramp the level: SID
    hardware (HardSID, USBSID-Pico, an Ultimate) played the fade's time at full level and
    was then cut, so a change waited `changeFadeMs` for nothing. Then the fades are dropped
    (`fadesIfHeard()`): the end at the length and a change at once, as with Fade out off,
    and the Output panel says "Nothing to fade with" under the switch. A fade on the chips
    themselves ($D418, #302) would count as something that fades.
  - **Shown** (user request 2026-10-28): while a fade of 1 s or more is heard, the
    display says "fading out" under the time and the status bar "Fading out"; shorter
    ones pass unremarked. In-between states at a song change (a load, a playlist going on
    to its next entry, a quick seek) keep the last "of 3:00" and "Playing" for up to 0.4
    s (`MainWindow::steadyText()`), so they don't flicker; a longer one shows.
  - A user report of a fade "longer, and starting ~10 s early" after a seek near the end
    of Last_Ninja_Remix.sid #3 was the tune's own: it fades from 4:14 to −52 dB at 4:19
    and loops at 4:20, inside Songlengths' 4:22, and flipSID's 2 s fade took the loop's
    start. A test checks the end fade after a new time and a seek back, frame for frame.
- **Where a subtune ends**: the render thread ends the stream exactly at the length (§3).
  **[PROPOSED]**
  - A fade-out lies inside the length (the tune still ends at its length) and falls off as
    a square. Every end gets at least a 5 ms ramp, so a cut doesn't click.
  - **The start's click** (#404, a tester's suggestion 2026-10-25, not built): many tunes
    pop when init sets the SID's registers. A short fade-in from init (5–20 ms), or the
    DC blocker starting from the level init leaves, could hide it in the emulation (not
    on real chips). **[OPEN]** whether it's on by default, and digi tunes.
  - A seek past the length ends the subtune at once.
  - An end that moves later (play forever turned on, or a longer length arriving) after
    the render thread reached the end but before the device played it lets the tune go
    on; the 5 ms ramp is already in the ring there.
- **Silence ends only subtunes without a known length**, as above: a known length plays to
  the end, pauses included. Silence is every channel staying within 1/1024 (about
  −60 dBFS) peak to peak, so a DC offset and dither count as silence. It counts only after
  the tune has made 250 ms of sound, so a silent intro or a click at init doesn't end it,
  and a tune that never makes a sound plays to the default length. **[PROPOSED]**
- **After an end**: the next subtune starts once the device has played the old one to its
  end. After the last subtune the player stops at that subtune's start, like Stop;
  playlists (M3) replace this. The gap is the ring playing out plus a render pass (up to
  10 ms), a worker wake-up (5 ms), making the next session and the 25 ms hold release;
  one app log showed 82 ms from the worker noticing the end to the next subtune playing
  (not measured precisely). **[PROPOSED]**
- **Play forever**: the top bar's ∞ toggle and the F key, both working without a tune;
  saved as `playback.playForever`. The length still shows, and the seek bar fills up once
  the tune plays past it.

### 4.4 Playlists

A native JSON format (see the example in §4.2). Each entry stores md5 + subtune + path
hint + an optional profile override (referring to the embedded `profiles` table, plus
sparse setting overrides on top of it, §4.2) + an optional song-length override. Playlists can also be imported from and exported to `.m3u` files (#155, #317, built 2026-10-10, see "M3U import and export" below).

When a tune is loaded, the path hint is tried first. If the file is missing or its MD5
doesn't match, the tune is looked up by MD5 in the HVSC index.

#### The playlist as built (#149, 2026-10-03)

Decided with the user: **one playlist for now**, and **an entry is a tune or one
subtune**. **[PROPOSED]**

- A whole-tune entry plays its subtunes in turn, from its start subtune, as a tune opened
  from the Browser does (or only its start subtune: `PlayModes::allSubtunes`), then the
  playlist moves on. A subtune entry (from Liked Songs, a tune's Add Subtune menu) plays
  just that subtune.
- `playlist.json` in the settings folder, in the format more playlists will use
  (`playlists/<name>.json`): `schema`, `name`, `entries`, each with `md5`, `subtune`
  (absent for a whole tune), `path` (HVSC's), `file` (where it was added from), and
  `title` and `author`, so a tune the collection doesn't have still shows by name. The
  profile overrides (#158) and the embedded `profiles` table (#159) come later; members
  this version doesn't know are kept with their entry. A save writes the whole list.
- An entry is found as Liked Songs' are: by MD5 in the index (the tune at its HVSC path
  when there are two), else its file. That reverses the order planned above (the path
  hint first), since an MD5 lookup in the index is as cheap as a path lookup and survives
  moved files. **[PROPOSED]**
- **The Playlist panel** (#152, 2026-10-03), under the Browser in the default layout (as
  foobar2000 has them; the middle column was too short for three panels): title (a
  subtune entry's number after it, dim, as in Liked Songs), author, length (the
  entry's subtune, or a whole tune's start subtune) and chip, with the playing mark when
  it plays from here. Rows select like a file manager's (click, Cmd/Ctrl, Shift), are
  dragged to reorder, play with Enter or a double click, and go with Delete; the menu
  has Play, Remove, Move to Top/Bottom, Like, the copies and Clear Playlist. Tunes come
  in by "Add to Playlist" (a whole tune) and "Add Subtune to Playlist" in the Browser's
  and Search's menus, "Add N Tunes to Playlist" on a folder, Liked Songs' "Add to
  Playlist" and "Add All to Playlist", by dragging rows from those panels (in front of
  the row dropped on, or after it on its lower half), and by dropping files and folders
  from the file manager onto the panel (folders with everything in them, in name order;
  files in the collection by its index, others read for their MD5 and names, on the UI
  thread). Dropped anywhere else, a file plays, as before. **[PROPOSED]**
- **Every added entry is a subtune** (decided with the user, 2026-10-04): "Add All N
  Subtunes to Playlist" adds a tune's subtunes in order, one entry each (also folders and
  several dropped tunes); "Add Start Subtune (#n)" and "Add Subtune ▸" one. A single
  tune with several subtunes dropped on the playlist, from the app or the file manager,
  asks with a little menu where it was dropped: its start subtune (#n), one picked from a
  list, or all; several tunes or a folder (from the Browser or the file manager) ask
  "All subtunes" or "Start subtunes only" when any has more than one, and a folder's menu
  has both. **The playlist holds subtunes only** (decided with the user, 2026-10-05):
  whole-tune entries (no `subtune`) from older files become all their subtunes once the
  index can say how many (a file outside the collection: its header). An entry's menu has
  "Change Subtune ▸".
- **Subtune names**: after the number, dim, STIL's name for the subtune (its NAME, else
  the TITLE of the tune it covers; a one-subtune tune's file block): "#3 Rushin' In", in
  the playlist, Liked Songs and the subtune menus; the whole line in a tooltip when the
  column cuts it.
- **Subtune authors** (user request 2026-10-28): in a file by several composers STIL
  gives a subtune its own AUTHOR (757 in HVSC #85), e.g. Last_Ninja_Remix.sid's #1 is
  Anthony Lees's though the header says Reyn Ouwehand. The Author column of playlist and
  Liked Songs entries (in their tabs and in the Browser), the Browser's and Search's
  subtune rows (empty before), the playlist filter and the display's author line show
  that AUTHOR (`authorOf()`), else the header's. A tune's own row keeps the header's.
- **Covers and artists** (#376, user decisions 2026-10-25):
  - **The artist after the title, dim**: "#3 Overture by Gioacchino Antonio Rossini"
    (`subtuneLabelOf()`), in the Browser's and Search's subtune rows, the playlist and
    Liked Songs rows, the menus and the display's subtune list. The artist is what gets
    cut ("…") when the row is too narrow.
  - **Without the brackets where room is short**: those lists and menus drop STIL's
    "[from The Barber of Seville]" (`withoutBrackets()`); the display above the transport
    shows the whole line, brackets and artist: "Tom & Jerry - Overture [from The Barber of
    Seville] by Gioacchino Antonio Rossini". A row that was cut or shortened has the whole
    line in its tooltip.
  - **Long lines** end in "…" (`widgets::cutLine()`), with the tooltip.
  - **A cover icon**: a small filled star, dim (user decisions 2026-10-25: a "2 covers"
    text tag was too long, then a record in its sleeve didn't read at that size). After a
    subtune row that's a cover (STIL has a TITLE for it), and after the row of a tune whose
    only subtune is one (with "A cover: …" as its tooltip), in the Browser and Search,
    and on playlist and Liked Songs entries, in their tabs and in the Browser (user
    request 2026-10-25); and
    after "Subtune 3" in Tune Info's STIL, so the star's meaning shows. A cut row keeps
    room for it. A tune with several subtunes has none on its own row. **View ▸ Mark
    Covers** (`ui.markCovers`, default on) turns it off: at the end of the View menu,
    where the user looked for it, rather than in Settings (user decision 2026-10-25).
  - **Menus too**: the artist is dim in the subtune menus and the display's subtune list
    as well (`widgets::menuItemWithDim()`: the label keeps room for it in spaces, and it's
    drawn dim into them). On a line that's dim already (a subtune Just songs passes over)
    it's fainter still. The Like ▸ menus dim those subtunes too, as Play Subtune does.
  - **Not done**: Search doesn't say which subtune a search matched (user: the results
    show it well enough).
- **Selecting with keys**: Up and Down move the selection (Page Up/Down a page of the
  rows in view, Home and End to either end, with Shift and Alt as the arrows have them);
  Shift+Up/Down grow or shrink
  it from where it started, and it stays when Shift is let go, until a click or a plain
  Up/Down. Delete removes the selection, Enter plays the entry at the cursor. After a
  removal one row is selected: the one after the removed ones, else the one before, else
  none (decided with the user). Moving (dragging, Move to Top/Bottom, or Alt+Up/Down,
  one place) keeps the moved rows selected where they land, the cursor with its row. With
  several selected, the menu works on all of them (Remove, Move, Like or unlike all,
  Copy as lines); Change Subtune shows for one only. **Show in Browser** (user request
  2026-10-08, #281) selects the right-clicked entry's tune in the Browser, which comes to
  the front; it's off for an entry that isn't in the collection.
- **Reveal and Copy ▸** (user request 2026-10-25): the row menu has Reveal in Finder (Show
  in Explorer, Show in File Manager) for the right-clicked entry's file, and a **Copy ▸**
  submenu with HVSC Path, File Path and MD5 (one line per selected entry; HVSC Paths
  leaves out entries outside the collection). The Browser's menus keep them as plain
  items. **[PROPOSED]**: Copy ▸ in the Browser and Search too, for one menu everywhere.
- **Move to Trash** (user request 2026-10-28): the user's own tunes can be deleted from
  the disk, into the Trash (the Recycle Bin on Windows), so they can be put back.
  - **Which**: custom tunes only, files in the collection outside HVSC's MUSICIANS, GAMES
    and DEMOS (category Other, `trashableTune()`), and a playlist entry's file outside the
    collection. HVSC's own tunes have the item greyed out, saying why: an update would
    bring them back. The playlist's entries that play an HVSC copy (found by MD5) count
    as HVSC's.
  - **Where**: the last item of the Browser's and Search's tune menus, "Move to Trash…";
    in the playlist and Liked Songs, "Move SID File to Trash…" ("Move 3 SID Files to
    Trash…" for a selection, the files of all selected entries, each file once), worded
    apart from Remove, which only takes entries out of the list. Menus only: no key.
  - **Asked first**: a modal names the tune (or the count) and lists up to 12 files, saying
    they leave the disk, not only lists; Move to Trash or Cancel (Esc). **Shift-click**
    moves them at once.
  - **Then**: `LibraryService::forget()` drops just those files from the catalog
    (`withoutFiles()`), builds the index again and saves the cache, with their folders'
    new times so the next start doesn't list them again. No Refresh (user, 2026-10-28):
    that stats every file of the collection (~0.2 s for HVSC in the OS cache, far more
    cold) and checks the DOCUMENTS files; what's left is the index build (~130 ms for
    HVSC). The Browser and Search lose them. A tune that plays goes on (it's in memory). Playlist entries find another copy by MD5, else
    show as gone with their saved title and author. A failure is logged and noticed.
  - **How** (`apps/flipsid/trash.cpp`): macOS `-[NSFileManager trashItemAtURL:…]` (Put
    Back works); Windows `SHFileOperationW` with `FOF_ALLOWUNDO`; Linux the freedesktop
    Trash spec by hand: the home trash on the home's file system, else
    `$topdir/.Trash-$uid` (the admin-made `$topdir/.Trash` isn't looked for). The
    freedesktop part has a unit test on any POSIX system; Windows and Linux aren't
    tried yet (**unverified**).
- **The Show menu** (user request 2026-10-11, #324) took Show in Browser's place in the
  playlist's, the Browser's (tunes and Liked Songs) and Search's row menus:
  - **In Browser**: with one file of that MD5 in the collection, an item; with several
    (a copy elsewhere in the collection), a submenu of their paths, HVSC's own folders
    first (`LibraryIndex::findMd5()`'s order). Only the collection's files: never a row
    of the Browser's Liked Songs or Playlists folders.
  - **All by Author**: Search with the author filter (§5.4) and no text: the tunes whose
    header names that author, and nothing that only mentions them.
  - **All in Same Folder**: Search with the folder filter and no text. From a tune with
    several copies it's the row's own copy's folder, else HVSC's.
  - Off ("It isn't in the collection") for a tune the collection doesn't have.
  - The file manager's Reveal and the copies stay where they were. A separator comes
    before the Override menus.
  - Not driven by me (the menus need the mouse): for the user to try.
- **Drops go where they're dropped**, from the app or the file manager: in front of the
  row (or after it, on its lower half), with a line showing where while dragging (SDL's
  drop position events).
- **Dropped files** (user rule 2026-12-09, replacing the 2026-10-03 one): where the
  file manager's files land decides what they do (`App::dropFiles()`).

  | Dropped on | One tune | Several, or a folder |
  |---|---|---|
  | The Playlist panel (rows, empty space, its tabs) | added where dropped, nothing starts | the same, all of one drop as one addition |
  | Elsewhere on the window | plays as a double-click plays it, not added | added at the playlist's end, the first plays (a list is the only way to play several) |

  - Playlist files (.m3u, .json) are imported as playlists wherever they land.
  - A drop on a tab goes to the tab in front, as before, not to that tab.
  - The setting "Play dropped files at once" (`playback.playDropped`) is gone: the
    place chooses now. A `settings.json` that has it is read without it.
  - Found on Windows, 2026-12-09: a drop on the playlist started playing (the setting
    was on by default), and one beside it was added too. Not yet seen after the change.
- **What was added shows** (#409, Grue's feedback 2026-10-25): entries added to the
  playlist in the front tab (a drop, the Add menus, dropped files, a copy or move from
  another playlist) are selected and the list scrolls to the last of them, so building a
  list by dropping tunes after the others shows each result. The list scrolls just enough
  for the newest to be on screen (user rule 2026-10-25): in a playlist it comes in at the
  bottom row; in Liked Songs, where the newest go on top, at the top row (likes added by
  a drop or a menu, `App::applyLikes()`). Another tab's additions leave its view alone
  (`PlaylistPanel::showAdded()`). Scrolling while dragging is #390.
- **Stock playlists** (user request 2026-11-02): flipSID comes with nine of the user's
  playlists, in `assets/playlists/` and embedded in the app (`flipsid_embed_files`, about
  185 KB): Epic C64 SID Collection (209 songs), Sound Test SIDs (17), 10 Years HVSC (40)
  and ZOO 2026-2SID, -bangers, -chill, -covers, -games and -grue (3 to 207).
  - **On the first run** (no `settings.json` and no playlists yet) they're copied into
    `playlists/` beside the empty "Playlist", which stays the open tab; the others are in
    the Browser's playlists. A settings folder that lost only its `settings.json` keeps
    what it has.
  - **Restore Stock Playlists** (Settings ▸ System ▸ Playlists; on the Playback page until 2026-11-16) brings them back: one
    that's gone is made again; one by the same name keeps its order and the user's own
    songs, and gets the stock songs it lacks at its end (`newEntries()`), so none is
    there twice. The status bar says how many went in. Debug action: `restoreplaylists`.
  - **No updates on upgrade** (user decision 2026-12-11, for 0.4.0): a release's new or
    changed stock playlists reach a user only through Restore, and songs taken out of
    one stay in their copy. Recording which stock lists (and which version) a user was
    given, to add new ones on upgrade, is left for later. **[OPEN]**
  - **Made from the user's files** with HVSC #85: only tunes whose MD5 is in HVSC's
    Songlengths, each by its HVSC path (copies under the user's `/custom/` folder were
    the same files), without the local `file` paths. Left out: 5 tunes that aren't in
    HVSC (Bossa in Do in three lists, Rave Power, GTA San Andreas, Partybus to ZOO), a
    repeated Out Run #2, and a profile of the user's own (on BMX Kidz). Profiles kept are
    ready-made ones, whose ids are fixed. A test (`bundled_playlists_test.cpp`) checks
    these rules and that every file is embedded.
- **No duplicates** (#402, user request 2026-10-25): "No duplicates in a playlist"
  (`playback.noDuplicates`, on by default, Settings ▸ Playback ▸ Playlists). Adding a
  song (the same tune and subtune) a playlist has already does nothing for it, by any
  way of adding (menus, drag and drop, dropped files, copy or move from another
  playlist), and says so in the status bar in the warning colour for 4 s: "Already in
  "Chill": not added again.", "All 5 are already in …: none added.", or "Added 3 to
  …; 2 were already there." Play on such an addition plays the entry that's there. A
  Shift move leaves the ones not taken in their playlist. `newEntries()` in
  `playlist.h`; `App::addEntries()` returns which went in. A whole-tune entry (subtune
  0) isn't the same song as its subtunes. Reordering, Liked Songs (which never has a
  song twice) and imports aren't affected, nor duplicates a playlist has already
  (Remove Duplicates takes those out). Off: as before.
- **Playing it**: an entry plays through `openFile()` with the list remembered; when it
  ends (the player stops by itself: `PlayerSnapshot::endStops`), the next entry by the
  play order plays. A subtune entry, or a whole tune with all subtunes off, plays with
  `SongEndOptions::advanceSubtunes` off, so the player stops after that one subtune
  instead of going on to the tune's next. Edits keep the playing entry's place. A removed
  playing entry plays to its end, then the playlist goes on with the entry that came
  after it (the next of the round in shuffle), and Next and Previous work from there
  (user decision 2026-10-24, #373, built the same day; before, nothing followed). The
  play order keeps a gap where it stood (`PlayOrder::fromGap()`), which follows later
  edits; several removed with it: the first left after them; the last one: the end, or
  round again with Repeat All (Repeat One goes on as Off, what it repeated being gone).
  Deleting the whole playlist still stops after the song. Debug actions
  `removeentry:<row>`, `nextentry`, `previousentry`.
- **Play order** (`PlayOrder`): the playlist's, or shuffled, every entry once a round,
  starting from the one playing; with Repeat All a new round that doesn't start with the
  one that just played. An entry that ends gets the next one (itself with Repeat One);
  the transport's next and previous move on even with Repeat One, and stop at the ends
  unless Repeat All.

#### Several playlists (#235, #236, #237, 2026-10-06)

Asked for by the user; the details below are **[PROPOSED]**.

- **Files**: one per playlist, `playlists/<name>.json` in the settings folder, in the
  format above, named after the playlist since #363 (2026-10-24, see "Playlist file
  names"; before, 8 random hex digits). The file's name is the playlist's id. The one
  `playlist.json` of before moves into the folder on the first start (logged). Without any
  playlist, one called "Playlist" is made. Names are kept unique ("Party 2").
- **Liked Songs is a playlist too** (`liked`): made from `playlists/liked.json` (#363),
  in its order. Adding to it likes (a whole tune: its start
  subtune), removing unlikes; a new like goes to the top. Several liked at once (#372, user
  request 2026-10-24, built the same day) go to the top in their source order (#1, #2,
  #3), not reversed. Since #238 it can be reordered
  (the order is kept in `liked.json`); it can't be renamed, cleared or deleted.
- **Tabs**: the Playlist panel has one tab per open playlist, closable, between the side
  buttons. Each keeps its selection, cursor, filter text and scroll (the table has the
  playlist's id). The open tabs and the one in front are saved in `settings.json`
  (`ui.openPlaylists`, ids in tab order, a JSON array since #363, and `ui.activePlaylist`) and
  come back at the next start; before a version with tabs, the first playlist opens. Tabs
  can be dragged into another order, which is kept too. Tabs that don't fit get arrows at
  both ends of the strip: a click brings the next cut-off tab wholly in, holding one
  scrolls at 30 font sizes a second, and the mouse wheel (either axis) or a touchpad
  scrolls the strip under the pointer. Scrolling doesn't change the tab in front. With none open, the panel says to open one from the
  Browser and has a **New Playlist** button. **New Playlist** (wherever it is) asks for
  the name first, a free one offered and selected, the field focused; Enter makes it.
  The playlist that plays, or played last, shows ▶ on its tab while playing and ❚❚ while
  paused or stopped. A tab's menu: Rename, Close Tab, Delete
  Playlist (asked first), New Playlist. Files dropped on the playlist go to the tab in
  front, or a new playlist when none is open.
- **The Browser's Playlists folder** is its first row, open by default: Liked Songs (its
  songs still open inside it with the arrow), then the playlists by name, each with its
  count. A click (#238; a double click before) brings a playlist's tab to the front,
  opening it when it isn't open; Enter and "Open Playlist" too. A playlist's menu (its
  row's and its tab's) has Rename Playlist, Delete Playlist, "Add to" another playlist
  (all its entries), Remove Duplicates and New Playlist; the folder's, New Playlist.
- **Playlists open in the Browser too** (user request 2026-10-11, #326; before, only
  Liked Songs did): a playlist's arrow lists its entries under its row, closed until
  opened and remembered by id for the session (not saved). An entry's row is a liked
  song's: title, subtune, author, songs, length and chip, with the `*` marks of the
  entry's own and the tune's overrides, the playing mark when that entry plays, dim when
  the collection doesn't have it. Enter or a double click plays it **as that playlist's
  entry** (the playlist goes on from there); it drags like a tune. Its menu: Play, Open
  Playlist, Add to, Show ▸, **Override in This Playlist**, Override Everywhere and Reset
  Override as in the playlist's tab (user request 2026-10-11: they're playlist entries),
  the copies. Moving and removing stay in the playlist's tab. With a Browser filter playlists
  aren't listed, as before. Checked 2026-10-11 with the debug action
  `browserplaylist:<n>` and a screenshot; the arrow, the keys and the menu weren't
  driven. Test: `tests/ui_browser_tree_test.cpp`.
- **Duplicates** (#238): entries for a song (tune and subtune) that's in the playlist
  already. The status line counts them ("452 entries · 3 duplicates"), and Remove
  Duplicates takes them out, the first of each staying. **Cmd/Ctrl+A** selects every
  shown row. With a
  filter only Liked Songs' matching songs show there.
- **Total length** (#348, user request 2026-10-13; built 2026-10-27). The status line also
  says how long the playlist is: "452 entries · 1 d 2 h 13 min 5 s · 3 without a length ·
  3 duplicates". Short units (y, mo, d, h, min, s; user decision 2026-10-27), with the
  long form's rule in the tooltip. `playlistLength()` in `playlist_panel.cpp`,
  `formatDuration()` in `format.cpp`.
  - Each entry's length by the usual order: the entry's override, then the collection's
    override, then HVSC's Songlengths (§4.3).
  - An entry with no length set isn't counted, and the line warns: "3 without a
    length", in the warning colour.
  - Units from years down to seconds: the biggest one that applies, then every smaller
    one for accuracy ("13 min 5 s", "2 d 4 h 13 min 5 s").
  - Recalculated when the playlist's contents change, when a length override is made
    (the entry's or the collection's) and when the songlengths are reloaded. More often
    is fine, but never every frame. As built: kept against the playlist, the index and
    the user's lengths (each a new object when it changes), the filter text and the play
    modes, and counted again when any of them differs.
  - **[PROPOSED]**, as built: a month is 30 days and a year 365; duplicates count each
    time (it is what playing the list takes); with a filter on, the total is of the
    entries shown ("12 of 452 entries · ..."). A whole tune counts as it plays: all its
    subtunes less the short ones under Just Songs (playback's own `skippedSubtunes()`),
    or only its start subtune; one of its subtunes without a length puts it in "without
    a length", the known ones still counting. Liked Songs has no entry lengths of its own.
- **Files from outside the collection** (#351, user report 2026-10-13, decisions
  2026-10-14; parts 1–3 built 2026-10-14). A dropped file that isn't in the collection
  plays and shows grey, which stays.
  - **The collection's copy** (built): a dropped file whose MD5 the collection knows is
    added as the collection's tune, with its path, title and file (user decision,
    2026-10-14). With only a Songlengths.md5 there's no collection file, so the entry gets
    the HVSC path and keeps the dropped file to play. A subtune in the dropped file's name
    (`Tune.2.sid`, #208) still counts. M3U imports, which read files the same way, get the
    same. **Exact MD5 only** (user decision): a near match, another version of a
    collection tune, is a future task (#355).
    - Example: `~/Downloads/Last_Ninja.sid` has the size (35,617 B), title, author and
      released of #85's `MUSICIANS/D/Daglish_Ben/Last_Ninja.sid`, but its header's chip
      and clock flags are 0 and 2 data bytes differ (probably an older HVSC version).
      It is an unknown tune.
  - **Tune Info** (built): it showed nothing for such a file, since it only looked in the
    index. Now a selected tune the index doesn't have shows what plays when it is that
    tune, else its file's own header (`fileDetails()`): the header rows, MD5, file,
    "Collection: Not in the collection", and lengths, STIL and BUGlist when
    Songlengths.md5 knows the MD5. A file that is gone, changed or isn't a SID says so in
    a Header row. The file is read once per selection, on the UI thread (a tune is a few
    KB) **[PROPOSED]**. Selections carry the entry's file for this (`LibrarySelection::
    file`).
  - **Speed** (built): the work was never slow. Measured 2026-10-14 (debug action
    `drop:`, -O2): 1–5 ms for `Last_Ninja.sid`, 21 ms for 100 tunes with several
    subtunes; `sample` showed the main thread idle. The wait was the frame: a drop asked
    for one frame, and ImGui hides a popup on the frame it opens (to measure it), so the
    "all subtunes or one" menu showed only at the next event, a mouse move. A drop now
    counts as input (3 settle frames). The reading stays on the UI thread, not a worker,
    as the numbers allow **[PROPOSED]**; a very large folder drop (the whole collection)
    would still block for seconds (not measured).
  - **Import** (#356, not built): an optional "Import to collection…" copies such files into
    the collection and repoints the entries (the user, 2026-10-14: a good way). A drop
    alone copies nothing. **[PROPOSED]**: a folder of the user's own at the collection's
    top, which an HVSC update keeps (§8.1), e.g. `flipSID Imports` (the scanner skips
    names that start with a dot); a file the collection already has is never copied.
  - Debug action `playlistselect:<row>` selects a row of the open playlist, as a click.
    `playlistmenu:<row>` opens its right-click menu (2026-10-24).
- **Add to**: every tune, folder, liked song and search result menu has an "Add to"
  submenu with each playlist and New Playlist (a new one with them, opened). Liked Songs
  is its first item since 2026-10-25 (it was left out, Like being there): adding to it
  likes them, and a folder (an artist's tunes, with or without the short subtunes) can
  be liked only that way; the playlist rows' menu has it too (copies), named **Copy to
  Playlist** since 2026-10-24 and right after Move to Bottom: as "Add to" among the
  clipboard items the user didn't find it. The same change took out the doubled Remove
  items (Remove Entry at the bottom; in Liked Songs, Remove from Liked Songs twice and
  Like): one Remove at the top, "Remove from Liked Songs" in Liked Songs. The older "Add to
  Playlist" items add to the tab in front.
- **Drag and drop**: tunes dragged onto a playlist's Browser row, Liked Songs' row or a
  tab are added (a whole tune as all its subtunes; on Liked Songs, liked). Rows dragged
  from one playlist onto another (its tab or its Browser row) are **copied**, or **moved
  with Shift** (taken out of the first); within one playlist they're reordered, as before.
  Into Liked Songs (#381, bug fixed 2026-10-24): a drop on a row likes the songs at the
  place the line shows (songs liked already move there too), and a drop on the rest of
  the panel likes them at the top (the newest; songs liked already stay where they
  are). `LikedSongs::likeAll()`; debug action `addtoplaylist:<path>[#n][@row]`.
  - **Copy or move shown while dragging** (#391, user request 2026-10-25, not built):
    the drag's tooltip says whether a drop will copy or move ("Copy to …", "Move to …"),
    changing as Shift is pressed; today nothing shows it, so the Shift move isn't found.
    Liked Songs as source and target to be checked too.
  - **Drops inside a playlist opened in the Browser** (#396, user request 2026-10-25, not
    built): its entry rows take drops like its tab, with the line showing the place (add,
    move with Shift, reorder within it, like into Liked Songs there). Today only the
    playlist's own row takes drops, adding at the end.
  - **Scrolling while dragging** (#390, user request 2026-10-25, not built): a list
    (Browser, Search, playlists) scrolls when a drag is held near its top or bottom edge,
    faster nearer the edge, so a target out of view can be reached.
  - **Playlist follows playback** (#467, user decisions 2026-11-12): when the playlist
    goes on to another entry that the user didn't pick there (on its own, Next or
    Previous, the keys), the playing playlist centres its list on it, as the Browser
    does with Browser Follows Playback (not the least scroll that shows it, which some
    players do: the rows after it are what's coming). A scroll only: the front tab
    doesn't change, and a playlist behind its tab scrolls when it comes to the front. Not
    when the list was used in the last 3 s (`followDelay`: a scroll of the user's, a
    click, a key, a drag over it) and the tune ended on its own: they're busy with the
    list, and the next change scrolls. Next and Previous (the top bar's, Cmd/Ctrl+Left
    and Right) scroll however recently the list was used: the user asked for the entry
    (`LibraryView::entrySteps` counts them). Default on; a setting
    (`ui.playlistFollowsPlayback`, Settings ▸ Playback ▸ Playlists) turns it off. One the
    user double-clicked, pressed Enter on or picked Play for isn't followed: they see
    it. The cursor stays where the user put it (Delete, markers, drag and Tune
    Info act on it, and the playing row is marked already), except when it sits on the
    entry that played with nothing else selected, the state right after a double-click:
    then it moves along, so Tune Info keeps up with the music. A first guess at the UX,
    to be judged in use. An entry the filter hides isn't followed.
    `PlaylistPanel::followPlaying()`.
  - **Sortable columns everywhere** (#392, user request 2026-10-25, not built): the
    playlists and Liked Songs sort by a header click like Search and the Browser. Tester
    feedback (2026-11-16) asks for a real sort: three states (ascending, descending, back
    to the hand order), also in the right-click menu; the shown order is the play order
    and the sort is saved with the playlist and exported; the hand order is kept
    underneath so the third click restores it; entries added while sorted go to the end
    of the hand order. **[OPEN]** drag reordering while sorted (refuse, or drop the sort).
  - **Multi-select in the Browser and Search** (#477, tester feedback 2026-11-16, not
    built): the playlists' selection model (Shift range, Cmd/Ctrl add) in the Browser tree
    and the Search table, so a selection can be dragged, added or liked together.
  - **Dragging a playlist row** from the Browser's Playlists folder into another playlist
    (#478, tester feedback 2026-11-16, not built) adds all its entries (Shift moves);
    today only entries can be dragged.
- **Playing** follows the playlist an entry was started from, whatever tab is in front;
  its play order is that playlist's. Deleting it lets what plays go on, with nothing after.
  Removing the playing entry lets the playlist go on after it (#373).
  Only that playlist marks the entry (#318, 2026-10-10): another playlist's tab showed the
  mark on the row with the same number, seen with a playlist imported twice.
- Debug builds: `openplaylist:<id or name>`, `newplaylist:<name>` and `asknewplaylist`
  debug actions.

#### Playlist file names (user request 2026-10-24; #363, #365, #366, #367 built 2026-10-24)

Found when the user copied a friend's playlist into `playlists/`: it loaded (it's read at
start), but as "Playlist", and nothing in the app imports a `.json`. What was asked for
and what's planned:

- **Any file name loads** (#363). Every `*.json` in `playlists/` is a playlist, except
  names starting with a dot. Its file name without `.json` is its id, whatever the
  characters. Today a name that isn't 1–64 of `a–z 0–9 - _` is skipped without a word.
- **Files named after their playlists**. New Playlist, an import and Rename name the file
  after the playlist ("ZOO 2026 covers.json"). On a clash with another playlist's id
  or a file on disk, a number is added: "Party-002.json", "Party-003.json". The name and
  the file name don't have to match: a file renamed by hand keeps its name inside. On
  the first start, the existing `<8 hex digits>.json` files are renamed after their
  names, once (a file named exactly 8 lowercase hex digits is taken for one of them), and
  the open tabs follow them.
- **Rename renames the file**, and a failed rename (a file open elsewhere on Windows)
  keeps the old file name, logged. The app's own references (tabs, the playing playlist,
  the Browser's open rows) keep the id the file had when it was read (or made) for the
  session, so a rename doesn't need to chase them; the settings get the file's name.
- **Liked Songs is `playlists/liked.json`**, in the playlist format. Its entries keep
  `liked` (when). The `liked.json` in the settings folder moves there once and is
  rewritten in the new form; when both are there, the old one is left alone. An older
  flipSID doesn't look there, so going back starts its Liked Songs empty. It stays
  special: it can't be renamed, cleared or deleted, adding to it likes, a new like goes
  to the top, and the hearts come from it. The name `liked` is reserved, so a playlist
  called "Liked" gets "Liked-002.json" (the user, 2026-10-24).
- **Open tabs**: `ui.openPlaylists` is a JSON array, since an id can now hold a comma
  (the comma-separated string of before is still read), and ids without a file are
  dropped when it's read. Tabs lost to the renaming were acceptable (the user,
  2026-10-24), but they follow it.
- **Reload Playlists from Disk** (#366), in the File menu and the Playlists folder's
  menu: new files appear, removed ones go (their tabs close, and a playing one plays to
  its end with nothing after), and changed ones are read again, Liked Songs' too. A file
  is changed when what it holds isn't what flipSID last read or wrote; then the file
  wins over this session's edits not saved yet (#367 will ask instead). A note in the
  status bar says what changed. Debug action `reloadplaylists`; `renameplaylist:<name>`
  renames the tab in front.
- **Changes made outside flipSID** (#367, built 2026-10-24): the size and time of each
  file as last read or written are kept. Before a save, and when the window gets focus,
  a file whose size or time differs is read and compared with what flipSID last read or
  wrote (a touched file is no change). Then (proposed while the user was away, accepted
  by the user 2026-10-25):
  - No changes here (the usual case, since a change is saved after 1 s): the file is
    read again without a question, and a note says so. A removed file closes its
    playlist; a new file in the folder becomes a playlist (on focus).
  - Changes here too: the playlist's tab opens with a bar: **Save Anyway** (this
    session's over the file's), **Use the File**, or **Merge**. Removed: **Keep It** or
    **Remove It**. Nothing is written to the file until one is chosen.
  - Merge is three-way, from what both last had (`mergePlaylists()`): the file's entries
    in its order, without those removed here; an entry changed here (a length, a chip)
    is this session's; then the entries added here; an entry added on both sides once.
    The name is this session's if it was renamed here. Liked Songs' merge is the file's
    likes without those unliked here, with those liked here on top.
  - Quitting without choosing: this session's playlist is kept beside the file as
    "<name> (unsaved).json" (Liked Songs': "Liked Songs (unsaved).json", which loads as
    a playlist). Nothing is lost.
  - Debug actions: `checkplaylists` (as focus), `outside:save|file|merge`.
- **Import and export of flipSID's own `.json`** (#365, built 2026-10-24): Import
  Playlist… and drops take `.json` too, as a new playlist (a new file and unique name,
  opened in a tab) like an M3U import, with every entry's overrides as they were. A
  Liked Songs file imports as a playlist of its songs (the form of before 2026-10-24
  too); an empty file imports nothing. Export Playlist has "As flipSID Playlist
  (.json)…", the lossless one, below the M3U items (#317); Liked Songs exports in its
  file's form, with when each was liked. **The export leaves out the local file
  (`file`) of every entry with an HVSC path** (user question 2026-10-25,
  `dropCollectionFiles()`): the MD5 finds the tune in anyone's collection and the path
  is the hint when the MD5 doesn't, so the sender's file (`C:\Users\…`, their user
  name and folders) was of no use to anyone else. A tune from outside the collection
  keeps its file, the only way to find it. The playlists' own files keep `file`, as a
  fallback on this computer (a collection set up from Songlengths.md5 alone has paths
  but no files). **[PROPOSED]** Debug actions `exportjson:<path>` and
  `importfile:<path>`.
- **Help menu** (#364, built 2026-10-24): Open User Files Folder (the settings folder)
  and Open Playlists Folder come before Open Log Folder. **Open HVSC Folder** (user
  request 2026-10-28) sits between the playlists and the log: Settings' HVSC folder,
  greyed out when none is set or it's missing, with the reason in its tooltip.

**What any characters in a file name cost**, and how the name is made from a playlist's
name (decided by the user, 2026-10-24: characters that can't be used become `_`, and
spaces at the start and end are trimmed, from a playlist's name too):

| Problem | Where | What to do |
|---|---|---|
| `< > : " / \ \| ? *` and control characters aren't allowed | Windows (`/` and NUL everywhere; `:` shows as `/` in Finder) | replace each with `_` |
| `CON`, `PRN`, `AUX`, `NUL`, `COM1`–`9`, `LPT1`–`9` are devices, with any extension | Windows | add `_` |
| Trailing dots and spaces are dropped; a leading dot hides the file | Windows; macOS and Linux | trim them |
| "Party" and "party" are the same file | macOS and Windows (not Linux) | compare clashes case-insensitively, and ask the file system too |
| "ö" can be one code point or two (NFC or NFD), and the bytes differ | macOS keeps either form, and files from a zip or another OS can have the other | compare the id as the bytes found on disk, never rebuilt from typed text. Two files that differ only in form both load (no Unicode library for one case) |
| 255 bytes per name; 260 characters per path on Windows without long paths | all; Windows | cap at 100 bytes, cut at a UTF-8 character boundary |
| Ids were comma-separated in `settings.json`, used in ImGui ids (`##`, `###` matter) and in debug actions | ours | a JSON array; `PushID()` instead of putting the id in labels |
| A case-only rename ("party" to "Party") can be a no-op | macOS, Windows | rename in two steps through a temporary name |
| Sync tools add "(conflicted copy)" files | Dropbox, iCloud | they load as extra playlists, which is the right result |

Names stay UTF-8 (we already open files with `pathFromUtf8`, wide on Windows), so
"Mörkö" stays "Mörkö.json".

#### Colour markers (user request 2026-10-24; #368, #369 built 2026-10-24)

- Entries can be marked with a colour, e.g. the first 10 songs yellow and the last 15
  green. Six colours: red, orange, yellow, green, blue and purple (`markerColors`),
  theme tokens `marker.red` … `marker.purple`, a shade darker on light themes.
- Marker ▸ in the row menu (the colours and No Marker) sets or clears it for one entry or
  the selection. No Marker clears a selection whose entries have different colours too,
  so Select All → No Marker clears a whole playlist.
- The marker belongs to the entry: it moves with it, goes when the entry is removed, and
  is copied with it to another playlist.
- It's saved as an entry member (`"marker": "yellow"`), so it survives a restart and
  sharing. M3U export carries it in `#FLIPSID`, and an older flipSID keeps it as an
  unknown member.
- Shown as a coloured dot in the play mark's column, so it takes no room of its own
  (user decision, 2026-10-25; it had a narrow column of its own before). On the playing
  row, and the row where listening stopped (#371), that mark shows instead, in the
  marker's colour. Marker ▸ is after Copy to Playlist in the row menu; the colour all
  the rows picked share is ticked. The Browser's playlist and Liked Songs rows show
  them the same way. Debug action `marker:<row>:<colour>`.
- A like made from a marked playlist entry doesn't take its marker (a like is a tune
  and a subtune).
- **One marker per entry** (user decision, 2026-10-24). Liked Songs has them too, kept
  in its file like any playlist's (user decision, 2026-10-24).
- **In the library too** (#369, user request 2026-10-24). The main use is marking where
  listening stopped, going through an author's tunes or a playlist, so the place isn't
  lost after browsing elsewhere or a few days away.
  - The same colours and Marker ▸ menu on Browser and Search rows (the last item of a
    tune's menu), one per tune; a subtune row's (#374) is its own. It shows on every row of that tune, as a dot in the space the play
    mark uses (the arrow's in the Browser); while that tune plays, the play mark shows
    there in the marker's colour. Liked Songs and playlists show their entries' own markers (#368), not these.
  - Kept by MD5 (and subtune) with the path as a hint, in a file of its own in the
    settings folder (`markers.json`, with a `schema`).
  - When the index is ready, a marker whose MD5 the collection no longer has (an HVSC
    update, an edited file of the user's own) is cleared and logged. Nothing is cleared
    before a full index or without a collection, or every marker would go.
    When the path hint now holds a file with a new MD5 (an update that fixed the rip),
    the marker moves to it instead (user decision, 2026-10-24). Checked once per index,
    when it's of a scanned collection and the library is idle (`reconcileTuneMarkers()`);
    the cached index of the last scan counts (a tune can only be marked once an index
    has it, so the cache saved with that index has it too). Debug action
    `tunemarker:<path>:<colour>`.

#### Where listening stopped (user request 2026-10-24; #371)

Decided (user, 2026-10-24): **per playlist, kept in the settings**, not in the
playlist's file (a shared file doesn't carry its sender's place). The entry that last
started is remembered (by MD5 + subtune and its row as a hint). When the tab opens it's
selected and scrolled to, with a small mark. Play (or Space) with nothing loaded, or
with the player stopped, continues from the mark in the tab in front, so another
playlist's stopped tune doesn't start instead (user decision, 2026-10-25). Paused, Play
resumes the pause; when the tab in front is the stopped tune's own playlist, Play
starts that tune again.
Playlists only, not folders. Built 2026-10-24: `ui.playlistPlaces` in `settings.json`
(by the playlist's file name; "liked" for Liked Songs), set when an entry starts, moved
with a rename and dropped with the playlist. The entry is found again with
`findEntryNear()` (the same tune and subtune nearest the row, so edits don't lose it).
The mark is the play mark's outline, dim, while the playlist isn't playing. The first
time a tab shows in a session it's selected and scrolled to; Play and Space with nothing
loaded play it from the tab in front. Debug action `resume`. The questions it was
decided from:

A playlist remembers its playing entry during a session. Keeping it across restarts
would let listening through a playlist (or an author's folder) carry on after days
away, without setting a marker by hand (#368, #369). What was asked:

- What's kept: the last entry played per playlist, and maybe the position in it. Is it
  kept in the playlist's file or in the settings? A shared playlist probably shouldn't
  carry its sender's place.
- Playlists only, or folders and Search too ("the last tune played from this folder")?
- How it shows: a mark on the row, the row selected and scrolled to when the tab opens,
  a Continue item.
- When it moves: when an entry starts, or after it's been heard for some seconds.
- Shuffle's round, and whether Play with nothing loaded continues from there.

#### A moved collection folder (#416, 2026-10-26)

Found when the user copied the macOS settings folder to Linux and pointed flipSID at the
new HVSC folder. Tunes in the collection played (found by MD5), but 2135 entries' `file`
hints still pointed under `/Users/<user>/projects/flipsid/C64Music`, and 209 under
`E:\HardSID\C64Music` from imported M3Us. Entries for the user's own tunes under the old
folder (`custom/`) that had no HVSC path pointed nowhere.

- **Where the collection was** comes from two places: the folders the HVSC setting had
  this session (a copied `settings.json`'s, the first time), and the entries themselves.
  An entry whose file ends with its HVSC path gives the folder (`collectionRootOf()`).
- **When the HVSC folder probe finds the current folder there**, once per folder, every
  playlist's and Liked Songs' file under a former folder moves to the same place under
  the current one, in the current folder's separators (`rebaseCollectionFile()`). An
  entry without an HVSC path gets the one its place gives ("/custom/good/Mine.sid"), and
  so does a file already under the current folder. The changed lists are saved as any
  edit is. Files outside every collection folder (`~/Downloads`) are left alone.
- On the user's files: 2321 entries changed. 2110 files exist now, 211 point into
  `custom/` (there once that folder is copied over), and 23 `~/Downloads` files are
  still missing.
- **Rewrite, not drop** (decided 2026-10-26): the HVSC path already is the place
  relative to the collection, so `file` is redundant for those entries (an export
  drops it, #384). But the fallbacks when the MD5 isn't in the index (no index yet, an
  edited file) read `file`. Rewriting it keeps them working, and an older flipSID reads
  the result. Dropping `file` for entries with an HVSC path and finding them by folder
  plus path would be the cleaner model; it waits until those fallbacks are one function.
  **[PROPOSED]**
- **A banner image that can't be read** (#417, user request 2026-10-26; built the same
  day): before, only the log said so. Now the status bar shows "Banner missing" (or
  "Banner unreadable" when the file is there but isn't a PNG or BMP) in the warning
  colour, after the HVSC item, with the path in its tooltip. A click opens Settings on
  the Display page, scrolled to the banner field (`SettingsWindow::open(SettingsPath)`,
  `Commands::openSettingsAt`). It stays until the banner loads, is cleared, or is turned
  off. Only the user's own image gets the warning; a theme's banner is the theme's
  matter. The field's own status line says "Not there: no such file" in that case.
- Planned with it: **Find Missing Tunes…**, which searches a folder for entries from
  outside the collection, by MD5 and then by name (#418).

#### M3U import and export (#155, #317, 2026-10-10)

Asked for by the user, to bring in Phosphor's playlists (35 files, 718 entries, all found
in HVSC). `.m3u` and `.m3u8` files become new playlists; export (below) writes them.

- **How**: File > Import Playlist… (several files can be picked), or drop the files on
  the window. Each file is a new playlist named after its `#PLAYLIST:` line, else its
  file name (underscores as spaces: "HVSC Favorite Top 100"), made unique as any new
  playlist's name is. No name is asked for: 35 files would be 35 questions. The first
  opens in a tab, the rest are in the Browser's Playlists folder. The status bar says how
  many entries came in and how many tunes weren't found; the log names each of those.
- **The file** (`core/playlist/m3u.h`, unit-tested without HVSC): LF or CRLF, a UTF-8
  byte order mark, `#EXTM3U`, `#EXTINF` and unknown comments passed over (titles and
  lengths come from the tune and Songlengths). A path is relative or absolute, with `/`
  or `\`, or a `file://` URL with `%XX` escapes.
- **Finding the tune**, in this order: the path in the collection (how Phosphor writes
  them, `MUSICIANS/H/Hubbard_Rob/Delta.sid`, no file is read); the file itself, from the
  playlist's folder when the path is relative (read for its MD5 when it's outside the
  collection); the path from HVSC's own folder on (`…/MUSICIANS/…`, `/GAMES/`, `/DEMOS/`),
  so a playlist written on another computer finds its tunes. Tunes not found are left
  out: an entry needs its tune's MD5, so without a collection only paths that lead to
  files import.
- **The subtune** (playlists hold subtunes only): Phosphor's `#PHOSPHOR:song=N` on the
  line before the path; or after the tune's extension, `Tune.sid?N`, `?#N`, `#N`,
  `?subtune=N`, `?song=N`; or the file's name, `Tune.3.sid` (#208). All 1-based. Without
  one, or with one the tune doesn't have (logged), **the tune's start subtune** (user
  decision, 2026-10-10).
- Not verified: which players write which subtune suffix (Audacious and ZXTune are the
  ones known of; the forms above are read whoever wrote them), and what Phosphor itself
  plays for an entry without a tag. In its files a tune whose start subtune is 2 appears
  both tagged `song=2` and untagged, which suggests subtune 1; the start subtune was
  chosen anyway, and it differs for 3 of the 718 entries.
- **Export** (#317, asked for by the user the same day): **Export Playlist** in the File
  menu (the tab in front) and in a playlist's menu (its tab, its Browser row; Liked Songs
  too), then a save dialog that starts with the playlist's name. Two ways to name the
  tunes, since no one way suits every player:

  | Menu item | Paths | For |
  |---|---|---|
  | With Collection Paths… | `MUSICIANS/H/Hubbard_Rob/Delta.sid` (the whole path only for a tune outside the collection) | Phosphor; another computer with HVSC; any player when the file is saved in the collection's folder |
  | With Full Paths… | `/Users/me/C64Music/MUSICIANS/H/Hubbard_Rob/Delta.sid` | any player on this computer |

  The file is UTF-8 with LF line ends: `#EXTM3U`, `#PLAYLIST:<name>`, then per entry
  `#EXTINF:<seconds>,<author> - <title>` (the length from Songlengths, -1 when unknown),
  `#FLIPSID:{…}` (since #322: the entry's MD5 and what it has of its own, see "One
  playlist format or two"), `#PHOSPHOR:song=<N>` and the path. The tune is looked up as it is for playing (by MD5),
  so a moved file is written where it is now.
  - **The subtune is a comment, never a suffix on the path**: a player that doesn't know
    `#PHOSPHOR` still finds the file and plays its default subtune, where `Tune.sid?3`
    would be a missing file to it. No form is known that every player reads.
  - The tag is written for every tune with more than one subtune, **subtune 1 too**:
    players differ in what an untagged tune plays (the first subtune, or the start one,
    which is what this importer takes). Phosphor's own files leave it out for subtune 1,
    so a re-exported Top 100 differs from the original by 64 `song=1` lines and the
    `#EXTINF`/`#PLAYLIST` lines, nothing else.
  - Not verified: that Phosphor passes over `#EXTINF` and `#PLAYLIST` (as comments in an
    M3U file they should be), and the file in any other player.
  - **Round trip**: export then import gives the same entries (MD5, subtune, both paths,
    title, author, order), with either kind of path, with and without a collection, and
    into another computer's collection (`tests/ui_playlist_m3u_test.cpp`, on the fake
    collection). The conversions are `ui/playlist_m3u.h`, without ImGui.
- Debug actions: `export:<file>` and `exportfull:<file>` write the playlist in front.
  `drop:<file.m3u>` imports as a drop does, `import` opens the dialog.
  Run 2026-10-10 on a copy of the user's files: Top 100 (100 of 100) and the Epic
  collection (210 of 210) imported, as did a hand-made file of Windows, absolute, URL
  and relative paths with a missing tune. The user hand-tested the import dialog and drag and drop the same day: both work. Export
  was run the same way (Top 100 in, out with full paths, in again, out: as above); its
  save dialog wasn't hand-tested.

#### Overrides: in a playlist and for the collection (user spec 2026-10-10; not built)

The user confirmed this section and the next the same day ("sounds good"), and chose `*`
as the mark.

What can be overridden, and where it's kept. The mechanisms are §4.2's and §4.3's; this
is how the user reaches them and sees them.

| Override | In one playlist entry | For the tune everywhere ("collection") | Task |
|---|---|---|---|
| Chip (6581 or 8580) | `"chip": "8580"` in the entry | `"chip"` for the tune in `overrides.json` | #158 (built) |
| Profile | `"profile": "<id>"` in the entry | `"profile"` for the tune in `overrides.json` | #158 (built) |
| Length | `"lengthMs": 83500` in the entry | the subtune's in `songlengths.user.md5` (§4.3) | #320, #143 (built); #157 for the rest of the editor |

- **A chip override plays that chip's default profile** (the user's decision,
  2026-10-10): the tune is taken for an 8580 tune, as if its header said so, and a
  default profile changed later changes these tunes too. Not §4.2's sparse
  `{"overrides": {"model": "8580"}}`, which keeps the 6581 profile's engine with the chip
  switched; that form stays for single settings (#211).
- **What wins**: the playlist entry, then the collection's override, then the tune's own
  (the header's chip, HVSC's length), then the defaults. For lengths: entry → user
  overlay → Songlengths.md5 → the default length. §4.2 has the profile's order.
- **The right-click menu** of a tune (a playlist row, a Browser or Search row) gets an
  **Override** submenu: Chip ▸ (6581, 8580), Profile ▸ (the profiles), Length ▸. In a
  playlist the submenu is there twice, "In This Playlist" and "Everywhere"; in the
  Browser and Search only the collection's.
- **Length ▸** has "Set to Current Position (1:23)" when that tune and subtune is the one
  playing or paused, and "Enter…", a field that starts with the current position then,
  else with the length in use.
- **Reset Override ▸** in the same menu: one item per override the tune has ("Length
  (1:23 → 3:05)", "Chip", "Profile"), and "All". With several rows selected it resets
  them all.
- **In the playlist** an overridden value has a mark after it, `*` (the user's choice): the
  Length column's "1:23*". Its tooltip says both values and where the override is:
  "1:23 in this playlist; 3:05 from Songlengths". The chip and a profile show in the
  Chip column, as the chip they play as, with the same kind of tooltip. A collection
  override is marked too, in every list, since it changes what plays there, with the
  same `*`; the tooltip says which of the two it is.
- **Tune Info** (§5.3) gets an Overrides section: the collection's overrides whenever
  the tune has any; the playlist entry's when the tune is playing from that playlist (or
  is selected in it), each as the default and what it's overridden with. #321.
- Playlists hold subtunes only, so an entry's override is one subtune's. A collection
  override of chip or profile made from a subtune's row is the **whole tune's**;
  lengths are a subtune's by nature.
- **Live overrides** (#211) end in the same places: "keep in this playlist entry" and
  "save for this tune everywhere".

**The entry's own length as built (#320, 2026-10-10):**

- `PlaylistEntry::lengthMs`, written as `"lengthMs"` (1 ms to 24 h; whole milliseconds
  rather than Songlengths' "1:23.5", so nothing is parsed and nothing rounds). `null` or
  absent is none; a value that can't be a length is noted and left out. No new schema
  number: an older flipSID keeps the member as one it doesn't know.
- **Playing**: the app's length lookup for the player answers the playing entry's own
  length first, for that tune's subtune only (`App::setEntryLength()`), then
  Songlengths. It's set before the entry loads and again when the entry changes, so a
  length set on what plays counts at once: "Set to Current Position" ends the song there
  and the playlist moves on. Another subtune picked in the top bar isn't the entry's and
  gets its own length. The player still calls the source "Songlengths".
- **The menu** (a playlist row): Override in This Playlist ▸ Length ▸ Set to Current
  Position (with the position, "1:23.456"; only while that entry plays or is paused) and
  Enter…, a small field that starts with the position then, else with the length in use;
  it takes what "go to" takes ("1:30", "90", "1:30.250"). Reset Override ▸ Length says
  what it goes back to, or for several rows how many have one.
- (Its menu grew with #158, below.)
- **The Length column** shows "1:23*", whole seconds like every length there; the
  tooltip has both exactly: "1:23.5 in this playlist; 3:05 from Songlengths", or
  "…; Songlengths doesn't know it (the default is 3:00)".
- **Not for** Liked Songs (liked.json holds likes, not entries: the menus aren't there)
  nor a whole-tune entry (a length per subtune; none are made any more). An entry copied
  to another playlist takes its length along; liked from a playlist, it doesn't.
- `App::setEntryLength()` became `setEntryOverrides()` with #158: one record of what the
  playing entry has of its own, for both of the player's lookups.
- Exported `.m3u` files write it as the `#EXTINF` seconds for other players, and
  exactly in the `#FLIPSID` line, which is what an import reads (#322, below).
- Checked 2026-10-10 on a copy of the user's files with the debug actions
  `entrylength:<row>:<ms>` and `playentry:<row>`: an entry set to 5 s ended after 5.1 s
  and the playlist went on; the next, set to 4 s while it played, ended 4 s from its
  start; the column showed "0:05*". The menus and the Enter field weren't driven (they
  need the mouse): for the user to try. Tests: the JSON in `tests/playlist_test.cpp`,
  the tooltip's text in `tests/ui_tune_details_test.cpp`.

**Chip and profile as built (#158, with #321's marks and Tune Info, 2026-10-10):**

- **In a playlist entry**: `PlaylistEntry::chip` (6581, 8580, or 0 for the tune's) and
  `profile` (an id), written as `"chip": "8580"` and `"profile": "<id>"`. They ride in
  the `.m3u` file's `#FLIPSID` line like the length.
- **For the collection**: `overrides.json` in the settings folder (`TuneOverrides`,
  `core/playlist/tune_overrides.h`), by MD5:
  `{"schema": 1, "tunes": [{"md5": "…", "path": "/MUSICIANS/…", "chip": "8580",
  "profile": "<id>"}]}`. `path` is a hint for whoever reads it. Read forgivingly, unknown
  members kept, saved with the settings (1 s after a change, and on quit). A tune with
  nothing chosen isn't written. **Whole tunes only**, decided by the user 2026-10-11: chip,
  profile and (when built) clock everywhere are one choice per SID file, which is
  easier to manage and understand; only lengths are per subtune. (The resolver still
  takes §4.2's subtune assignments; nothing makes them.)
- **Resolving** (`resolveProfile()`): a `ProfileChoice` has a chip beside its profile.
  Entry, then tune: the first with a playable profile plays it; else the first with a
  chip plays that chip's default; a profile that's gone is passed over, so the chip
  beside it, or the next choice, plays. `App::resolveFor()` is the one place both the
  player's lookup and the panels resolve, with the playing entry's choice (its tune and
  subtune only) and the tune's.
- A change is heard at once on what plays (the usual crossfade), and the log and the
  status bar say whose it is: `profile: "reSIDfp · SOASC 8580R5" (the playlist
  entry's)`, `(the tune's)`.
- **The menus**: a playlist row has **Override in This Playlist ▸** Chip ▸ (As the Tune
  Says, 6581, 8580), Profile ▸ (None, then every profile with its chip), Length ▸; and
  **Override Everywhere ▸** Chip ▸, Profile ▸. Browser and Search rows have Override
  Everywhere. What's chosen is ticked. **A chip takes the profile away and a profile the
  chip**, since only one of them plays; the file may hold both (a hand edit), and then
  the profile plays. With several rows selected a pick is all of theirs.
- **An override that changes nothing isn't one** (user decision 2026-10-11, #328): a
  6581 tune can't be "played as a 6581", nor a length set to the one it has anyway.
  - Chip everywhere is measured against the header (`headerChip()`: 6581 or 8580 when
    every SID says that; a tune that says either, nothing, or whose SIDs differ has no
    chip to compare with, so both are choices). An entry's chip is measured against the
    tune's chip everywhere, else the header (`entryBaseChip()`); when the tune has a
    profile everywhere, any chip on the entry is a change.
  - Length everywhere is measured against Songlengths.md5's; an entry's against the
    user's everywhere, else Songlengths'. A length equal to the default (Settings) is
    kept: the default can change.
  - The menus show that chip's item off ("It plays as a 6581 already"), and the app
    stores nothing for such a choice whoever asks (`chipOverride()`, the handlers).
  - A profile is always a choice, the default one too: it pins the tune to it.
  - Not done: an override that becomes the same later (an entry's 6581 after the tune's
    8580 everywhere is taken back) stays, with its mark, until it's reset. Files written
    before this may hold such overrides too.
  - Checked 2026-10-11 with the debug actions on Last Ninja 2 (6581): `tunechip` and
    `entrychip` 6581 stored nothing; with 8580 everywhere, the entry's 8580 stored
    nothing and its 6581 was stored; an entry length equal to the user's 2:00 everywhere
    stored nothing. Test: `tests/tune_overrides_test.cpp`.
- **Reset Override ▸** lists what the rows have: Length, Chip in This Playlist, Profile
  in This Playlist, Chip Everywhere, Profile Everywhere (with a count for several rows),
  and All when there's more than one kind.
- **The mark**: the Chip column shows what it plays as, "8580*", in the playlist (the
  entry's choice, else the tune's) and in the Browser (the tune's); the tooltip says
  whose it is and what the tune says: "8580 in this playlist; the tune says 6581",
  "\"Warm\" (8580) everywhere; the tune says 6581". A profile shows there as its chip.
  Search has no Chip column, so no mark there.
- **Tune Info** has two override sections (split by user request 2026-10-11;
  one "Overrides" section before), each only when it has rows: **Global overrides** and
  **Playlist "<name>" overrides**: the tune's choices
  everywhere, then, when it plays from a playlist, that entry's ("8580 everywhere; the
  tune says 6581", "1:23.5 in \"Random\"; 3:05 from Songlengths"). A profile that's
  gone is said to be. The entry's rows show when the tune is **selected in a playlist**
  (its tab, or its row under the playlist in the Browser: `LibrarySelection::playlist`
  and `entry`), else when it plays from one (user request 2026-10-11; before, only while
  it played).
- **The tooltips are a line a level** (user request 2026-10-11, for reading):
  "This playlist: 6581 / Everywhere: 8580 / The tune: 6581" for a chip, "This playlist:
  1:23 / Everywhere: 2:00 / Songlengths: 3:05" for a length, only the levels that are
  set and what's under them. (The one-line texts quoted elsewhere in this section are
  the earlier wording.)
- **The Chip tooltip names every level** (same request): an entry's choice says the
  tune's everywhere behind it, "6581 in this playlist; 8580 everywhere; the tune says
  6581", as the Length tooltip does.
- **One level holds a chip or a profile, never both** from the menus: picking one takes
  the other away, so "8580 with a 6581 profile" can't be set on one entry or one tune.
  Across levels they can differ (an entry's 8580 over the tune's 6581 profile
  everywhere): the entry's wins, and the tooltip says both.
- **Liked Songs** has Override Everywhere only (its entries hold nothing of their own).
- Override Everywhere has the song's **length** too since #143 (§4.3, "The user's
  lengths as built"), and Reset Override its "Length Everywhere"; the entry's is "Length
  in This Playlist" there.
- Not built: single settings on top of a profile (`"overrides"`, #211), per-tune clocks
  (no task yet beyond #158's line; per tune, not per subtune, like the chip), the profiles embedded in a playlist (#159: until then a profile id means
  something only on this computer, and an imported entry whose profile isn't here plays
  as if it had none).
- Not verified: a chip override on a multi-SID tune (the profile's chip is every SID's).
- Checked 2026-10-10 on a copy of the user's files with the debug actions
  `entrychip:<row>:<chip>` and `tunechip:<row>:<chip>`: Last Ninja 2 (6581) went to the
  8580 default and back as the entry's choice, then to it as the tune's; the rows showed
  "8580*", and "6581*" for an entry set against it; `overrides.json` was written. The
  menus themselves need the mouse: for the user to try. Tests:
  `tests/profiles_resolve_test.cpp` (chip choices), `tests/tune_overrides_test.cpp`,
  `tests/playlist_test.cpp`, the texts in `tests/ui_tune_details_test.cpp`.

#### One playlist format or two (2026-10-10)

The user's question: both the playlists' own JSON and M3U should carry the overrides;
could the playlists themselves be `.m3u`, so only one format is kept up?

**M3U can carry all of it**, since anything may be a comment, but none of it is M3U's
own. What a playlist needs, and what M3U gives:

| Needed | In M3U |
|---|---|
| The tune's MD5 (what an entry *is*, §4.1) | a comment of ours; paths are M3U's identity |
| Subtune | `#PHOSPHOR:song=N` (built) |
| Title, author for a tune that's missing | `#EXTINF`, as one text (two with a comment of ours) |
| Length override | `#EXTINF`'s seconds are whole seconds and say "length", not "overridden": a comment of ours |
| Profile, sparse overrides | a comment of ours, holding JSON (overrides *are* profile JSON, §4.2) |
| Embedded profiles (#159) | comments of ours, holding each profile's JSON |
| `schema`, members a newer flipSID wrote | a comment of ours; other tools' comments would have to be kept in place too |

So an M3U that holds everything is JSON in comment lines. The parser for that JSON stays
(profiles, settings and Liked Songs use it anyway), and what would go is
`parsePlaylist()`/`serializePlaylist()`, about 150 of `playlist.cpp`'s 466 lines (most
of them the per-entry reading that comment lines would need just the same), against
a migration of the files in `playlists/` and a reader for the old ones kept for a while.

**Decided: keep `playlists/<id>.json`, and make M3U lossless** (#322):

- Export writes one `#FLIPSID:{…}` line before each path: **the entry's own JSON
  object**, as `playlists/<id>.json` has it (`md5`, `length`, `profile`, `overrides`,
  unknown members), without what the M3U lines already say. Embedded profiles are
  `#FLIPSID-PROFILE:{…}` lines at the top. Import reads them, and prefers the MD5 to the
  path, so a playlist survives its tunes being moved.
- **One entry codec for both files**: a new override is added once, in the entry's JSON,
  and both formats have it. That's the upkeep the question is after; what's left double
  is two small envelopes.
- Other players pass the lines over (as they should any comment; not verified per
  player) and still play the file. A player that *rewrites* an M3U drops them: that
  loses the overrides in an exchanged file, and would lose them in our own store if the
  store were M3U and the user pointed another player at it. That, and the store staying
  one plain document that's read forgivingly like every other file of ours, is why the
  store stays JSON.
- Against: two files to describe, and a user can't hand-edit `playlists/` in another
  player. Exported files can be.

**As built (#322, 2026-10-10)**, without the profiles, which come with #159:

- Per entry `#EXTINF`, `#FLIPSID:{"md5":"…","lengthMs":83500}`, `#PHOSPHOR:song=N`, the
  path: ours goes before Phosphor's tag, which stays right before the path. The object
  has the MD5, the entry's own length and the members this version only carries (a
  newer flipSID's `profile`, `overrides`); not the subtune, paths, title or author, which
  the file's lines say and another player may have edited. About 55 bytes an entry.
- One codec: `readEntry()`/`writeEntry()` in `playlist.cpp` read and write an entry for
  `playlists/<id>.json` and, through `m3uEntryJson()`/`parseM3uEntryJson()`, for the
  line. `core/playlist/m3u.h` only carries the line's text.
- **Import finds the tune** by the path in the collection, then **by the MD5 in the
  collection** (new: a moved or renamed tune, or a playlist from a collection laid out
  differently), then the file, then the path from HVSC's folders on. The path goes
  first so that a line another player changed means what it says; the length and the
  carried members are the entry's either way. A line that isn't a JSON object with an
  MD5 is passed over. A tune that's nowhere is still left out: the MD5 alone doesn't
  play.
- A file exported before this has no such lines and imports as it did. A re-exported
  Phosphor file now differs from the original by a `#FLIPSID` line per entry as well.
- Tests: the round trip (`tests/ui_playlist_m3u_test.cpp`) has entries with a length, in
  and outside the collection, and with carried members, and they come back equal with
  either kind of path; a moved tune by its MD5; a changed path; lines that aren't
  entries. The line's text in `tests/playlist_m3u_test.cpp`, the object in
  `tests/playlist_test.cpp`. Not verified: that Phosphor or any other player passes the
  line over.

#### Liked Songs (#214, 2026-10-03)

Like Spotify's Liked Songs: the songs the user has liked, newest first, in a virtual
folder at the top of the Browser. Decided with the user:

- **A like is one subtune**, since each subtune is its own song (Commando has 19). From
  the Browser and Search, the tune's menu has "Like" with one item per subtune (a plain
  toggle for a tune with one), after **Like N Subtunes** (without the short ones, "0:15 and longer", as the Add
  menus have it; only when some are short) and **Like All N Subtunes** (user requests
  2026-10-25), which like them in their order as an add to Liked Songs does (#372); the playing subtune is liked with the heart after Tune
  Info's title, or the L key.
- **Its own file, `liked.json`** in the settings folder (`playlists/liked.json` in a
  playlist's form since #363), so it's easy to copy to another
  installation. An entry is the tune's HVSC MD5 and the subtune (the identity), HVSC's
  path (`path`) and the local file (`file`) as hints, and when it was liked (`liked`,
  ISO 8601 UTC). That's a playlist entry (`md5`, `subtune`, `path`) plus two members,
  so Liked Songs can become a built-in playlist (#149) without a migration. Read
  forgivingly; members this version doesn't know are kept with their song; a duplicate
  is dropped. **[PROPOSED]**
- **The Browser's "Liked Songs"** folder is always first (closed until opened; with a
  count). A song is found by MD5 in the index (the tune at its HVSC path when there are
  two), so it plays from wherever the collection is now; one the collection doesn't
  have shows its file name, dimmed, and plays from the file it was liked from. With a
  filter, only songs whose tune matches show, and the folder only when there are any.
  Its rows show the title with the subtune after it, dim ("Commando #3", as folders show
  their counts), then the author, the tune's songs, that subtune's length and the chip;
  their menu has Play, Remove from Liked Songs, Show in Browser and the copies. Tunes
  with a liked subtune get a small heart after their name, and so does the folder's
  name. Hearts are in the text's colour (decided with the user); since 2026-10-06 (#222)
  drawn rounder at the bottom (a square on its corner with two half circles and a rounded
  tip) rather than the classic curve's sharp point. **[PROPOSED]**
- Without a configured collection the Browser shows its first-run hint, so Liked Songs
  aren't listed then, though liking (and the file) work. **[OPEN]**
- `core/playlist` holds `LikedSongs` and `LikedSongsStore` (`liked_songs.h`); the
  playlist model joins it with #149.
- **The playing mark** (decided with the user, 2026-10-03): the playing row has ▶ in the
  space a tree row keeps for a folder's arrow (Search: a gutter every row has), so its
  name doesn't move, and the whole row, every column, is in a lighter accent colour. Only
  the list it was played from marks it: a tune played from Liked Songs (or a playlist) is
  in the library too, but the user is playing the list, so the Browser's and Search's
  library rows stay unmarked then. A file opened with File > Open, dropped or given on the
  command line counts as the library (`ui::PlayList`, carried by `PlayRequest`).

### 4.5 Storage locations

A per-user directory from `SDL_GetPrefPath` with no organisation folder, named
**flipSID** **[PROPOSED]**:

| OS | Directory |
|---|---|
| macOS | `~/Library/Application Support/flipSID/` |
| Windows | `%APPDATA%\flipSID\` |
| Linux | `$XDG_DATA_HOME/flipSID/` (default `~/.local/share/flipSID/`) |

- It holds `settings.json` (M2, below), `settings.json.bad` (a corrupt file's copy),
  `imgui.ini` (the dock layout), `logs/flipsid.log` (and `.1`), and transient
  `*.<pid>.tmp` files from atomic writes, which the next write removes once they're a
  minute old.
- M4 (#144, #150) adds `profiles.json` (the SID profiles, the defaults per chip and the
  clock for unknown clocks, §4.2) and `profiles.json.bad`. #241 makes it schema 2 (one
  sound per profile, the ready-made profiles seeded into it, a `seeded` list and the
  unsaved `drafts`), and a schema-1 file is kept once as `profiles.json.schema1` when
  it's converted. #247 adds members to the engine object without a schema change (§4.2),
  and so does reSID's `residExternalFilter` (2026-10-07): missing ones read as the
  defaults, and an older flipSID keeps them as extras.
- #214 adds `liked.json` (Liked Songs, §4.4) and `liked.json.bad`. #363 moved it to `playlists/liked.json` (2026-10-24).
- #369 adds `markers.json`, the library's colour markers (§4.4 "Colour markers").
- #143 adds `songlengths.user.md5` (the user's own song lengths, §4.3).
- #158 adds `overrides.json` (the chip or profile chosen for a tune everywhere, §4.4
  "Overrides") and `overrides.json.bad`.
- Planned: `assignments`, `songlengths.user.md5` and `playlists/`.
- **The index cache** isn't kept there but in the per-user cache folder, which Windows'
  roaming profiles don't copy and backups may leave out (it's rebuilt when missing): a
  file `library.index` in `~/Library/Caches/flipSID/` (macOS), `%LOCALAPPDATA%\flipSID\`
  (Windows) or `$XDG_CACHE_HOME/flipSID/` (default `~/.cache/flipSID/`). Without such a
  folder, and in debug builds with `FLIPSID_PREF_DIR`, it's `cache/library.index` in the
  settings folder, where earlier M2 builds kept it; a cache found there is moved over
  once (checked on macOS). **[PROPOSED]**

#### The settings file (M2, #133)

`settings.json`, `"schema": 1`, read and written with yyjson (core/settings):

| Group | Members |
|---|---|
| `paths` | `hvsc`, `songlengths`, `stil`, `roms` (UTF-8; unset ones written as `null`) |
| `hvsc` | Built (#181, §8.1) **[PROPOSED]**, a new group with no schema change. `source` (where releases come from; `null`: `http://hvsc.brona.dk/HVSC`; the file only, no widget), `checkReleases` (default off; the first-start dialog's tick writes it), `lastCheck` (when the source last answered, Unix seconds; 0: never), `latestSeen` (the release it had then, 0–9999; 0: none), `asked` (the first-start dialog was answered or skipped) |
| `engine` | until #150: the engine settings in §4.2's spellings (`residfp`, `6581`, `pal`, preset keys). Now in profiles; an old file's group is kept unused, its clock and stereo too |
| `output` | `device` (the device id, §2.1), `volume` (linear 0–1), `muted`, `stereo` (multi-SID tunes mixed in stereo; #241, a profile's before), `localOutput` (off: flipSID's audio muted while the emulation runs, for Ultimate output; #151), `fadeOut` (the fades on flipSID's audio, default on; #431), `dualSid`, `dualSidProfile` and `dualSidSeparation` (1-SID tunes on two chips at once, the second chip's profile, null for automatic, and how far apart, 0–1; default off, null and 1; §2.4) |
| `playback` | `defaultSongLengthMs`, `silenceSeconds`, `fadeOutMs` (default 3000), `changeFadeMs` (default 500; #431), `playForever` (§4.3), `clock` (`auto`, `pal`, `ntsc`: forced on every tune; #241, a profile's before) |
| `ui` | `lastDirectory` (the open, import and export dialogs': the last folder any of them used, #319), `panels` (open or closed by name), `window` (size, position, maximized) |
| `ultimate` | `connectTimeoutMs` (500–30000, default 3000: how long a request tries to reach a device) and `requestTimeoutMs` (1000–60000, default 15000: how long one may then go without progress), every device's; `devices`: an array of `{id, name, host, password (string or null), active, startDelayMs (0–5000), onQuit and onDisconnect ("ask" (the default)/"reset"/"keepPlaying"), product, firmware}` (§7.1, #267). Always written; merged per `id` like `profiles.json`'s lists, so a device's unknown members survive; an entry without an id or with a duplicate one is noted and skipped. With a password in it, a save makes the file owner read/write only (POSIX) |
| `usbSid` | Built (#294, §7.3) **[PROPOSED]**, a new group with no schema change. `devices`: an array of `{id, kind ("hardsid4u"), name, active, port ("": the first unit found; else a USB port location), sockets (four; each "6581"/"8580"/"none", or since #309 `{id, name, chip}` for an installed SID with its own id and name, §7.3 "The Output tab as built"; all "none" in a new entry), playOn ("auto" (the default) or a socket 1–4), defaults (since #334, below), pitch ("corrected" (the default)/"raw"), clockPpm (−2000…2000, default 0)}`. Merged per `id` like `ultimate.devices`, which keeps its own group. Always written, even empty, like `ultimate`, so a removed entry stays removed (arrays aren't merged from the old file). Ids are unique across both arrays: the reader skips an entry whose id an Ultimate or an earlier entry has, and both generators check both lists (#309: `finishUsbSidDevices()` for USB SID entries and their SIDs, `newDeviceId()` in `app_ultimate.cpp` for Ultimates). An entry of a `kind` this version doesn't know is noted and skipped; a missing `kind` is `hardsid4u`. `sockets` shorter than four is filled with `"none"`. `playOn` is the entry's "Play on" since #333 (§7.3, "The status bar and the SID switch as built"): the socket a tune's first SID plays on, set from the row's buttons (#334) or the status bar's menu. `defaults` (#334, §7.3 "Play on in the row and the defaults as built") is an object with six members, `"6581"`, `"2sid6581"`, `"3sid6581"`, `"8580"`, `"2sid8580"` and `"3sid8580"`: each an array of installed SIDs' ids, in the tune's SID order, `[]` for the automatic choice (always written, all six). A file without `defaults` reads as all automatic; a member that isn't an array, too many ids and an id that isn't text are noted and skipped; unknown members of `defaults` are kept. An id no socket of the entry has counts as no choice; a spare's is kept, and one that is in no socket and no spare is dropped and noted when the file is read (#420). By hand `"#4"` names the SID in socket 4; the next change from the Output tab writes its id there. There is no switch for the whole group: libusb and its thread start only when an entry exists |

- **Reading** is forgiving **[PROPOSED]**:
  - A missing member, or one of the wrong type or out of range, keeps its default and is
    logged. One invalid UTF-8 byte doesn't reset the rest; strings keep their bytes.
  - A file that isn't JSON is copied to `settings.json.bad` and the defaults are used.
    Anything nested deeper than 64 levels counts as not settings.
  - Hand-edited files may have comments, trailing commas and a byte order mark; comments
    are lost at the next save.
  - A file that exists but can't be read turns saving off for the session, so it isn't
    overwritten with the defaults.
  - A named chip preset alone brings its values; values that differ from the preset make
    it Custom.
- **Writing** **[PROPOSED]**:
  - Members this version doesn't know are kept, nested ones too, and so are values it
    can't use (a newer version's engine name, a range it doesn't allow) until that
    setting is changed here. A newer file keeps its schema number.
  - A save re-reads the file and writes only the settings this process changed since its
    last load or save, so two flipSIDs at once, or a hand edit while one runs, don't undo
    each other; for a setting both changed, the last save wins. There's no
    single-instance forwarding **[OPEN]**.
  - The schema number goes up only when a member changes meaning; a new member name is
    preferred.
  - **`"app"`** (2026-11-13, user decision): the flipSID version that last wrote the
    file, "0.4.0" on, for an upgrade path when a format changes: a reader can migrate by
    the version as well as by the schema. **A file without it is 0.3.0's** (or older):
    0.3.0 was the last release that didn't write one, and 0.4.0 the first that does
    (`appBeforeVersions`). Always this process's version on a save, like the schema;
    `SettingsRead::app` has what was read.
  - Saves run on the UI thread 1 s after the last change, timed by the event loop's
    timeout so an idle app still sleeps, and again on quit. A save took 0.8–8.4 ms (5 ms
    with the macOS barrier below), a load about 1 ms.
- **What's saved**: output device, volume, mute, window size, position and
  maximized state, open panels, the open dialog's last folder, the paths and the playback
  settings. A saved output device that isn't connected stays in the file while the system
  default plays. The window's position is restored only if it's still on a connected
  display, and its size is clamped to the display's usable area. **[PROPOSED]**
- **Atomic writes** (`fileio::writeFileAtomically`): write `<name>.<pid>.tmp`, flush, then
  rename over the file; on Windows `ReplaceFileW` / `MoveFileExW` with retries. A symlink
  is followed (the file it points to is written and the link kept), and a folder in the
  file's place is refused. macOS flushes with `F_BARRIERFSYNC` (falling back to
  `fsync()`), which orders the data before the rename in about 5 ms; `F_FULLFSYNC` made a
  save take 12 ms on the UI thread. **[PROPOSED]**

#### The index cache (M2, #141)

One binary file for the configured collection root **[PROPOSED]**:

- Little-endian, `schema` 2, an MD5 of the payload, and `tuneParserVersion` (the header
  parser's version, §3; 2 since 2026-11-16, when the header strings lost their trailing
  padding: a few files pad the title to the field's end. A leading space stays, user
  decision: an author may have centred the title for a 40-column screen). It holds the scan's catalog (folders with their times; files with
  size, time, MD5, status and header fields), not the index. 9.7 MB for HVSC #85.
- On load every reference is checked, and the folders must form a proper tree (unique
  paths, each its parent's plus one name, files in folder order). A cache for another
  root, a damaged one or one from another schema means a full scan; one from another
  parser version is shown while every file is read again.
- **Log** (core/log) **[PROPOSED]**:
  - Lines are `hh:mm:ss.mmm LEVEL message`. Each launch starts with a marker such as
    `==== flipsid launched 2026-09-27T14:03:27+03:00 0.1.0 pid 4242`, which the watch
    scripts look for (§2.2).
  - At launch, a file over **1 MB** is moved to `flipsid.log.1`, replacing an older one;
    it never rotates mid-session.
  - It records loads, state and subtune changes (with frames played and underruns),
    engine switches (with how long they took to be heard), seeks, underruns and device
    events. On Windows the app has no console, so the log is its only output.

### 4.6 C64 ROMs

libsidplayfp plays most tunes without the C64 KERNAL, BASIC and CHARGEN ROMs, but BASIC
RSIDs and a few other tunes need them. They're copyrighted, so **flipSID doesn't ship
them**, and neither the repository nor its history has them (user decision 2026-10-25,
reversing the 2026-10-06 one, #233, that shipped them beside the app). The user sets a
ROM folder in Settings, e.g. VICE's. **Planned**: download them from VICE's release on
request (#388). Kept from #233: ROMs placed beside the app (a distribution's, or a
future download's) are still found and used when Settings has no folder:
`Contents/Resources/roms/C64/` on macOS, `roms\C64\` beside the exe on Windows,
`share/flipsid/roms/C64/` in a Linux installation; a folder of the user's wins.
- At startup the app looks in `SDL_GetBasePath()`'s `roms/`, then `../share/flipsid/roms`
  (`findBundledRoms()`, unit-tested), and logs what it found. Settings' ROM row says
  "Not set: flipSID's own … are used (path)" when there are some, else, in red, that
  BASIC tunes won't play. Debug builds: `FLIPSID_BUNDLED_ROMS=<dir>` looks there
  instead, and an empty value tests an installation without them.
- **A BASIC tune without the BASIC and KERNAL ROMs doesn't start** (the user's call: it
  ran into libsidplayfp's empty BASIC area, "Illegal instruction $12 at $A872", or played
  silence). The status bar shows the error until a new tune loads. **In the playlist**, an
  entry that doesn't play (this, a missing file, an emulation error) leaves its error up
  for 5 s, then the next entry plays (`playlistErrorPause`), unless Stop after this
  entry is on. An entry **with no file at all** (not in the collection, and the file it
  was added from is gone or unknown) is passed over at once when the playlist moves on,
  by itself or with Next/Previous: `playEntry()` walks the play order the same way to
  the next entry that has a file, a lap at most, and logs how many it passed (fixed
  2026-11-14: it stopped the playlist with only a log warning). Picked by hand, such an
  entry still says why it doesn't play.
- Hand test (2026-10-06): with no ROM folder the log says "C64 ROMs: none", so nothing was
  bundled. The tunes in `custom/tests/sids-require-system-roms/` are RSIDs without the
  BASIC flag, which run on libsidplayfp's stub KERNAL (a jump table, not a ROM image);
  `/DEMOS/Commodore/Commodore_Users_Guide_PAL_BASIC.sid` is silent without ROMs. The user can point the app at a ROM directory in the VICE layout (e.g.
`C64/kernal-901227-03.bin`, `C64/basic-901226-01.bin`, `C64/chargen-901225-01.bin`). A
local `roms/` directory in the repo is git-ignored for development.

As built (M2, #192) **[PROPOSED]**:

- The ROM folder is a setting (`paths.roms`, the Settings window). File names looked for,
  in any case, in `<dir>/C64/` and then `<dir>`: `kernal-901227-03.bin`, `-02`, `-01`,
  then `kernal`, `kernal.bin`, `kernal.rom`, `901227-0x.bin`; the same pattern for BASIC
  (`901226-01`) and CHARGEN (`901225-01`). Sizes must be exactly 8192, 8192 and 4096
  bytes. Checksums only name them: libsidplayfp knows images by MD5 (the local ones are
  "C64 KERNAL third revision", "C64 BASIC V2" and "C64 character generator"), and
  unknown ones are still used.
- The player's worker reads them once and gives them to **every** session through
  `setRoms()` before `load()`, as sidplayfp does. `setRoms()` copies the images into the
  C64's ROM banks, so the buffers need only live through `Session::create()`.
- New ROMs apply from the next session; setting a ROM folder restarts a BASIC tune that is
  playing. The log and the "Emulated as" tooltip say which ROMs are in use, and Now
  Playing shows a red "Needs" row when a BASIC tune has no BASIC ROM.
- **A real KERNAL changes ordinary PSIDs' samples** (BASIC and CHARGEN alone leave a PSID
  bit-identical, tested). Classic reSID over 10 s: Commando differs from frame 175, at
  −7.5 dB difference-to-signal, Wizball from frame 840 at −12 dB; probably a small timing
  shift, not checked by ear. The alternative is ROMs for BASIC and RSID tunes only, which
  keeps PSIDs the same whatever the setting. **[OPEN]**
- Test tune: `/DEMOS/Commodore/Commodore_Users_Guide_PAL_BASIC.sid` (6 s): RMS 23 without
  ROMs (silent), 1002 with them. HVSC #85 has 589 RSIDs with the BASIC flag.

### 4.7 Play history (#287; user request 2026-10-10) **[PROPOSED]**

A future feature. A `history.json` in user data (§4.5) with a `schema` version, keyed by
HVSC MD5 + subtune like everything else (§4.1): play count, first played, last played.

- **Heard**: a subtune counts after 30 s of playback, or at its end if it is shorter.
  Fast-forwarded time doesn't count. **[PROPOSED]**
- **Recently Played**: a folder in the Browser next to Playlists, the last 100 subtunes,
  newest first. Tunes the collection no longer has stay listed, greyed, as in Liked Songs.
- **Heard counter**: "heard N of M tunes" for the collection in the status bar, and per
  folder in Tune Info's folder summary. A tune counts when any of its subtunes was heard;
  the subtune count is shown beside it.
- **Search** (§5.4): a "heard / not heard" filter, and sortable Plays and Last played
  columns in the results, the Browser and the playlists.
- Saved off the UI thread, debounced. All of HVSC heard is about 60,000 tunes; the file's
  size at that point is to be measured (a binary file if JSON is too slow).
- #184 (rating, and play count as shown in Tune Info) uses the same file.
- Tunes played on an Ultimate device count the same.

**Play statistics** (#343, user request 2026-10-12): totals on top of the history, kept
on this computer only.

- As asked: a setting "Collect play statistics", **on by default**; a separate "Delete
  statistics…" button that warns first that the data is wiped and can't be recovered; a
  file in user data (§4.5), JSON with a `schema` version.
- What is counted: plays per tune (MD5 + subtune), listening time, plays per artist (a
  tune with several authors counts for each), plays per chip (6581 or 8580; a multi-SID
  tune counts for each of its chips).
- Per week, month and year too, for "this week you listened for 3 h 20 min" and "last
  year your favourite artist was Rob Hubbard".
- **[PROPOSED]** A play is the "heard" rule above (30 s of real playback, or the end of
  a shorter tune): one rule for both. A rewind inside a tune adds no second play.
- **[PROPOSED]** Listening time is the playback time measured, with parts heard again
  after a rewind, without pauses and fast-forward; not the tune's default length, which
  is wrong for skipped and looping tunes.
- **[PROPOSED]** Stored per day (local date); weeks, months and years are summed from
  the days.
- **[OPEN]** How the author field is split and what "<?>" counts as; the header's chip
  or the chip it was played as; one file with the history or its own; where it shows (a
  Statistics window); the file's size after a year, to be measured.

## 5. UI

Layout: a **dense, dockable workspace** (foobar2000/IDE-like). Panels:

- **Browser** (built in M2): HVSC tree (MUSICIANS / GAMES / DEMOS), with a filter box.
  - **Subtunes under their tune** (#374, user request 2026-10-24, built the same day): a
    tune with several subtunes gets the tree arrow. A click on its arrow or title opens
    its subtunes, and a double click plays the start subtune and leaves the list open
    (its second click doesn't close it again; user decision 2026-10-25). A subtune row shows "#3", STIL's name for it (and "(start)") and its
    length (* for the user's), has the playing mark when it plays from the library, and
    works like a playlist entry: Enter or a double click plays it, it drags to a
    playlist, and its menu has Play, Add to Active Playlist, Add to, Show, Override, the
    copies, Like and Marker (a subtune's own library marker, #369). Decided by the user
    (2026-10-24): a click on the title opens or closes the list as well as selecting the
    tune, and Search's rows open the same way. In the Browser, Right opens and Left
    closes, as with folders; the open tunes are kept by HVSC path for the session, so a
    rescan keeps them. With the arrow, a tune's marker dot sits in the indent in front
    of it. A tune with subtunes has no play mark of its own, in the Browser or Search:
    the playing colour shows it plays, and the playing subtune's row has the mark (user
    decision 2026-10-25: a ▶ beside the arrow looked like a second arrow). The playing
    colour and the mark are for what plays *from the Browser*; a song heard from a
    playlist or Liked Songs gets the ▶ in the text's colour (its marker's when it has
    one) on its subtune row, a single-subtune tune's row or its Liked Songs row, without
    the colour: with Browser Follows Playback the tune is shown, and opened, its subtunes
    said nothing about which one plays (user request 2026-11-12;
    `drawHeardElsewhereMark()`). In Search the arrow is after the play mark's gutter, and a
    click in the Title column toggles; Search's keys still step over its results only
    (Up, Down and the field's Left and Right are the text's) **[PROPOSED]**. Debug
    actions `browsersubtunes:<path>`, `searchsubtunes:<row>`.
  - **Year column** (#375, user request 2026-10-24, built the same day): the release year
    the year filter already parses, hidden by default (the header's menu shows it), in
    the Browser, Search and playlists. HVSC's guesses show as written ("198?", `yearText()`)
    and sort after the known years. It's the last column of each table: ImGui keeps a
    table's widths and visibility by the columns' places, so one in the middle would have
    shifted everyone's saved layout. Search sorts by it (`SortKey::Year`, also the
    `sort:year` debug action). A playlist entry outside the collection shows no year
    (its file's header isn't read for it).
  - **Size column** (#389, user request 2026-10-25, built the same day): the .sid file's
    size, hidden by default, after Year in the Browser, Search and playlists. A sample
    tune stands out by it (HVSC #85: 159 B to 62 KB, median 3.7 KB, 734 files over
    40 KB), which helps find one whose author you remember but not its title. It shows KB
    of 1024 bytes with one decimal (`sizeText()`), right-aligned like the numbers, and sorts biggest first on the first
    click (`SortKey::Size`, `sort:size`). The scan's catalog already has each file's
    size, so it's `LibraryTune::bytes` with no cache change; a tune without a file
    (Songlengths only, or a playlist entry outside the collection) shows none. The
    Browser's playlist and Liked Songs rows fill Year and Size too (bug fixed 2026-10-25).
  - **Unknown chip as "?"** (user request 2026-10-25): the Chip column of the Browser,
    Search and playlists shows an unknown model as a dim "?" ("2× 6581/?" among others),
    with "unknown" in its tooltip, so it doesn't widen the column (`chipColumnText()`,
    `widgets::chipCell()`). Tune Info and the override notes keep the word.
  - **Sortable Browser** (#375, user decision 2026-10-24): a click on Name, Author, Songs,
    Length, Chip, Year or Size orders each open folder's tunes by it (`BrowserTree::setSort()`,
    with Search's `sortHits()`); folders stay first by name, and Liked Songs and the
    Playlists folder keep their order. A third click goes back to the collection's
    order. ImGui keeps the sort in `imgui.ini` with the table, so it's there after a
    restart.
- **Search** (built in M2): incremental search over title, author, released, path, STIL
  and BUGlist, with filters; a results table with sortable columns (§5.4).
- **Tune Info** (built in M2): everything known about the selected tune (§5.3).
- **Playlist** (built 2026-10-03/05, §4.4): one playlist for now (tabs later), under the
  Browser; drag and drop from the Browser, Search, Liked Songs and the file manager.
  Columns: title (with the subtune and its STIL name), author, length, chip; the profile
  comes with #158.
- **Now playing**: header info, subtune selector, seek bar (built in M1 and M2, as Now
  Playing and Transport; since 2026-10-03 Now Playing is part of Tune Info, which shows
  the playing tune when nothing is selected). (Per-voice visuals come after v1, see §8.)
- **Profiles**: profile editor with A/B preview on the current tune (since #150 the
  Engine panel edits profiles, §4.2; the A/B preview is #156).
- **Song lengths**: edit the lengths for the current tune and its subtunes.

### Player window (M1 2026-09, extended in M2 2026-09-28)

- **Dragging the playing song** (#380, user request 2026-10-24, built the same day): the
  display's title, author and released lines are a drag source for the song that plays
  (its tune and the subtune heard, one entry; `playingEntry()`), dropped on a playlist
  as rows from the Browser are. The subtune number and the time keep their clicks. A
  file outside the collection is dragged as that file. Not driven by a debug action: a
  drag needs the mouse.

One window: **1280×800** at 100 % since M2 (M1: 1100×720; a saved size still wins), never
more than 90 % of the screen, at least 480×320. ImGui's dark style with neutral greys.
Panels dock inside the window only (no ImGui multi-viewports), and every dock node keeps
its proportions when the window is resized (tested, not checked visually). View > Reset
Layout restores the default below. The theme, the default layout, the window size and
the volume range are **[PROPOSED]**.

Default layout (decided with the user, 2026-10-06; M2's was Browser | Tune Info | Engine):

- **Left, 35 %**: Browser, with Search as a tab behind it (Cmd/Ctrl+F brings Search
  forward).
- **Middle, 35 %**: the Playlist, the whole height. Its node is the dockspace's central
  node to begin with; the flag moves when the node empties (below).
- **Right, 30 %**: the whole height, with Tune Info, Engine and Output as tabs in that
  order, Tune Info in front (2026-10-09; before, Tune Info took 2/3 over Engine and
  Output as tabs, which left Engine scrolling).
- **The Playlist panel is a panel like the others** (#471, decided with the user
  2026-11-13; a tester asked why the playlists couldn't be hidden, playing from the
  Browser alone). Until then it was the exception in the middle: no close, no dock tab,
  nothing docked over it, and two side buttons at the ends of its tab bar hid the
  Browser and Search, or Tune Info, Engine and Output (#219, #223). Now:
  - **Alone in a dock node**, it still shows no dock tab row: its own tab bar is at the
    top, with a ⋮⋮ grip at its left end that drags the window as a dock tab would (onto
    another panel as a tab, to a side, or out to float), and an X for the window at its
    right end, a button apart from the playlist tabs' own X. **Tabbed with other
    panels** (dropped on them, or they on it), the node's tab row is a normal one and
    the playlist tabs sit under it. **Floating alone**, ImGui's title bar has the grip's
    and the X's jobs. View > Playlists shows it again, and its state is saved with the
    other panels'.
  - **No hole**: ImGui keeps a dockspace's central node as an empty hole when its
    windows close, where every other node gives its room to its neighbours. Whenever
    the central node would show nothing this frame (its panel hidden, or dragged away),
    the `CentralNode` flag moves to a leaf node that does, the last focused one when it
    does (`MainWindow::fillCentralNode()`; ImGui itself moves the flag so when a node
    tree is dropped on the central node). The empty node stays, invisible, with the
    window's DockId still on it, so a hidden panel comes back where it was. Which
    neighbour grows is the split tree's: in the default layout the info column takes
    the Playlist's room. No node is preferred, so a rearranged layout has no "middle".
  - **View menu by tab group**: the dock nodes the panels (and a HardSID Debug window)
    are in, left to right and top to bottom, then floating ones; each a submenu named
    by its tabs ("Browser, Search"; "Tune Info, Engine, Output") with **All** and one
    item per tab, a group of one tab as a plain item. A group hidden whole stays listed,
    by the node its tabs remember (live, or from the ini file), so it can be shown
    again; All brings back the tabs that were shown when it was hidden (all of them when
    none was, after a restart, or when some show already). Not named Left/Centre/Right:
    those break on retuned layouts. Filter curves and SID Chips are tabs of their groups
    too once docked (closed, they're listed by the node they remember like the panels);
    without a place (never opened, or closed while floating) each is a plain item, after
    a line at the end, in that order. The side buttons are gone with the Library Side /
    Info Side items; keyboard shortcuts for groups only if the menu turns out not enough.
- A saved layout without the new panels is replaced by this one once, and so is one that
  still has the Transport panel (its node would stay as an empty hole). Other saved
  layouts stay; View > Reset Layout gives this one.
- At 1100×720 (the size an M1 user has saved) the Browser's names are cut to about 10
  characters. Engine had a third of the column until 2026-10-09 and scrolled even at
  1280×800; with the whole height it has about 3× the room (not checked at 1100×720).
- An existing saved layout keeps the old right column; View > Reset Layout gives this one.

| Panel (default place) | Contents |
|---|---|
| Browser (left) | See "Browser" below |
| Search (left, behind Browser) | §5.4 |
| Now Playing | Until 2026-10-03: merged into Tune Info (decided with the user) |
| Top bar (fixed, #190) | See "Top bar" below. Replaced the Transport panel on 2026-10-05 |
| Tune Info (right, top) | §5.3; the selection (Browser, Search, the Playlist), and nothing without one. A folder shows its summary (tune counts, its STIL entry); the Liked Songs folder too (decided with the user, 2026-10-06): songs, tunes, their total length, how many the collection doesn't have, and when the first and last were liked. A **Follow playback** toggle (saved as `ui.tuneInfoFollowsPlayback`) shows each tune that starts playing, until the next selection (decided with the user, 2026-10-06). No caption row or Play / Show Playing / Show in Browser buttons since #222; Show in Browser is in the lists' menus. The heart after the title likes what plays, or the selected subtune (#225); a whole tune with several subtunes has it filled when any is liked, and a click lists them. For the tune that plays, "PLAYING" after the title and heart, small, in the lists' playing colour, and a red line under the title when a BASIC tune has no BASIC ROM (§4.6). It had a "Playing" section from 2026-10-03 (when it took Now Playing's place over Transport) until 2026-10-30, with the subtune and time, which the top bar shows (user request: removed); Engine and Output have the right column |
| Engine (right, bottom) | Since #150 the profile editor (§4.2); since #241 every profile is editable. First, "Defaults", open (the user, 2026-10-07: which profile a tune gets is the first thing to set): the profile for 6581 tunes and for 8580 tunes, the chip for unknown chips, the **Clock** (Auto / PAL / NTSC, forced on every tune, a global setting since #241 [PROPOSED placement]), the clock for unknown clocks (while Clock is Auto), and **Restore default profiles** (asks about name clashes); then "Profiles", closed at first (the user: Defaults open, Profiles closed), a collapsible section holding the profile editor, with "Advanced" indented inside it (the user, 2026-10-07): the profile picker (6581s, then 8580s, a header each; a filter, the list keys; drafts marked "(modified)", the playing one ▶; the playing one is shown until another is picked) and Delete (asks first; disabled for the last profile of a model). Its name. While it has a draft: "Modified" with **Save**, **Save as new…** and **Revert**; without one, Save as new… alone. Then the reSIDfp / reSID / Lankila control (three segments, each with a tooltip): it edits the profile (a SOASC preset carries over between reSIDfp and reSID, §4.2). "Switching…" while a new engine catches up; "Compare with" and a profile picker play the tune with another profile without changing anything; while comparing, "Comparing: playing "X"." with Back, Edit and Other… (§4.2). Then only the profile's engine's rows: sampling (with fast sampling and dither for reSID), filter, chip (6581 / 8580: the profile's), that chip's preset (§2.4; Default, the SOASC chips, Custom once edited; with Lankila its community presets, below), digi boost (8580). A collapsed "Advanced" holds what the preset is made of: reSIDfp's filter curve and combined waveforms, reSID's bias, or Lankila's typed values (below); changing one makes the preset Custom. After it, for reSIDfp and reSID, a collapsed **"Experimental"**, indented like Advanced (the user, 2026-10-07: every engine's power-user values in one section of their own, so most won't bother with them), which no preset sets: a dim note that these are for experimenting and most people won't need them; reSIDfp's adds that fitting the presets found no chip-specific difference in them (DAC leakage 0.06 dB at most, the 6581 offset 0.02–0.09 dB; the DC blocker wasn't tried) and has DAC leakage, the 6581 offset (6581 profiles; the DAC code beside the value) and the DC blocker (its kΩ and cutoff beside it); reSID's has the resampler's **Passband** (Hz) and **Gain** (%), greyed out unless the sound resamples (#247, under Advanced until then), and **External filter** ("The C64's output stage", on by default, §2.4). Lankila has none yet (#245). Sliders like Advanced's (Cmd/Ctrl+click types) [PROPOSED]. **Tooltips** on every control (the user, 2026-10-07; below). Every change is a draft at once, sliders on release. "Duplicate", the read-only built-ins and "Reset to defaults" are gone with #241 (Save as new and Revert do their jobs) [PROPOSED] |
| Output (right, tab behind Engine) | Device list with "System default" (refreshed when opened), volume as a 0–100 % bar (−40..0 dB slider until #452), mute, and "Mix multi-SID tunes in stereo" (a profile's until #241; always shown [PROPOSED]; its tooltip says what the mix is: SID 1 leans left and the last SID right, each at half level on the other side, and with three SIDs SID 2 in the middle; until 2026-10-07 it wrongly said SID 2 and 3 went left and right). Switching devices keeps playing. Backend, rate and channels, and when the device runs at another rate, that miniaudio converts (and until when, §2.1). Since #151 also "Play through this computer" and the list of Ultimate devices (§7.1). Since #309 that list is "Output devices" and holds USB SID devices too (§7.3). Since #334 a HardSID row has a **Play on** line of toggle buttons (`Auto`, `6581 (Socket 1)`, ... one per fitted socket, the current one held down; the labels' form since #342), and its editor a folded **Defaults** section: the SIDs that 6581, 8580, 2SID and 3SID tunes play on while Play on is Auto (§7.3, "Play on in the row and the defaults as built") |
| Status bar | State; one item per active output, in this order (since #333, see below): the emulation's profile, each active Ultimate, each ticked HardSID entry; "No audio device" (#297); underruns, render load (only while playing or busy), last error (until clicked or a new tune loads); since M2 "Muted" (click to unmute), or the volume when it's below 100 % (in dB, below 0 dB, until #452). Until #333 the emulation's item read profile · chips · clock · engine and a sample rate item followed it |
| Settings window (M2) | File > Settings… (Cmd/Ctrl+,): the HVSC folder, a standalone Songlengths.md5 and STIL.txt, the ROM folder, default song length, silence and fade-out. Paths can be typed, pasted or picked with SDL's dialogs, and it says what it found at each, checked when the window opens (not at startup). While it has focus the player's keys leave it alone, and Esc closes it. Since 2026-10-25 (user request) it's resizable, on tabs that scroll by themselves: **Library** (HVSC, C64 ROMs), **Playback** (song ends, dropped files), **Display** (redrawing, banner), **Devices** (Ultimate) and, since 2026-11-16 (user design), **System** (how flipSID sits in the OS and the maintenance actions: multiple instances, SID file association, Restore Stock Playlists; the ROMs stay in Library as content the emulation loads, picked like HVSC); at least as wide as its fields, about 34 lines tall at first |
| About window (2026-10-15) | Help > About flipSID… (Help also has Open Log Folder): "by Alumni" under the title (a link to https://thealumni.fi/), the website (https://flipsid.thealumni.fi/, where the builds are; user request 2026-11-03), "Bugs, ideas" (a link to the GitLab issues, which Help > Report a Bug or Idea… opens too and the READMEs name; 2026-11-03), the version and build (release or debug), what it's built with (SDL, Dear ImGui), the platform, and the log file and settings folder as paths that open in the file manager; a **Support** part (2026-11-03, user wording, the same as README.md's and README.txt's: development supported by Finer Things Software, with a link to http://finerthings.software/); **Open Log Folder** (this run's flipsid.log and the one before's .1), **Copy Version** (the log's first line, for a report) and Close. Modal since 2026-11-09, as the HardSID USB and Playback Priority Help windows (user request): the rest of flipSID dims behind them and takes no input until they close (`widgets::beginModal()`; ImGui fades the dim in over about 170 ms, and `scheduleImGuiFrames()` asks for frames until it's done, since the settle frames after a click stopped it at a third). Sized to its content, Esc closes it. For testers' reports until the crash handler (#360) [PROPOSED] |

**Engine panel tooltips** (the user, 2026-10-07: "for every parameter please write good
descriptions on hover what they are") **[PROPOSED]**:

- Every control in the Engine panel has one: the section headers, Defaults' rows and
  Restore, the profile picker, Delete, the name, Save, Save as new, Revert, each engine
  segment, Compare with (Back, Edit, Other…), each sampling segment, fast sampling,
  dither, the filter, the chip, each engine's preset (and each entry in its list), digi
  boost, every Advanced and Experimental value, and Lankila's cutoff read-out; the Save as
  new, Delete and Restore questions' fields and buttons; also the Output panel's stereo
  switch. The row labels have none (they're text; the control beside each has it).
- A headless test (`tests/ui_test.cpp`, "every control in the Engine panel has a
  tooltip") sweeps the mouse over the panel for every engine and chip, a draft and a
  comparison, rests on every item it finds and checks that a wrapped tooltip shows with
  no ImGui errors, then the Output panel's stereo switch. It found that the profile
  pickers' tooltips showed only over the name, not the whole combo (the custom preview's
  text became the last item); `profilePicker()` now restores the combo as the last item.
- The tooltips were fact-checked against the sources (2026-10-07) and corrected: reSIDfp's
  8580 filter is transistor-level too; Resample keeps aliasing above about 20 kHz, not
  none; reSID's fast Resample is a finer table of the same quality, several MB per chip
  (6.4 MB at 48 kHz, 11.4 MB at 44.1 kHz), and with fast sampling Interpolate's segment
  says it's point sampling (VICE `SidResidSampling` 0); the filter switch leaves the
  combined waveforms, Lankila's voice nonlinearity and distortion point and the
  experimental values working, and a filter-routed voice 3 with 3OFF goes silent;
  libsidplayfp's own words for the 6581 offset (1 loud digis, 0 average); Lankila's
  cutoff with the attenuation (§2.4); the stereo mix's middle SID; Restore's name clash;
  the unknown clock (flipSID forces NTSC; PAL is libsidplayfp's own).
- **Two parts**: first what it does to the sound in plain words, its range, default and
  unit, and when it does nothing (filter values without the filter, the passband and gain
  without Resample, the 6581 offset on an 8580); then, after a gap in the theme's dim
  colour, the names people know from elsewhere: VICE's setting (`SidResidFilterBias`,
  `SidResidPassband`, `SidResidGain` and their `SidResid8580…` twins on an 8580 profile,
  `SidResidSampling`, `SidFilters`, `SidModel`),
  sidplay2.ini's key, or the library's setter. Wrapped at 30 font sizes, as
  `widgets::segmented`'s tooltips were; `widgets::itemTooltip()` / `tooltipText()` draw
  them, and `segmented` takes a dim part per segment.
- The numbers come from the sources and the measurements in §2.4 (e.g. reSIDfp's 8580
  curve: 13.9 / 7.2 / 0.64 kHz at FC 1024 for 0 / 0.5 / 1; reSID's 8580 bias: 2.9 / 10 /
  15.4 kHz at −5000 / 0 / +5000 mV; the leakage's 0.75 % / 0.35 % of a bit). VICE's
  `SidResidSampling` values (0 fast, 1 interpolating, 2 resampling, 3 fast resampling),
  `SidFilters`, `SidModel` and the `SidResid8580Passband` / `SidResid8580Gain` names are
  from memory of VICE's documentation, not checked against its source this time (not
  verified).

**Lankila in the Engine panel** (#240, 2026-10-06; the user asked for the community
presets and direct value editing) **[PROPOSED]**:

- **Preset row**: with Lankila, a combo of the community presets for the profile's model
  instead of the SOASC ones: Default, then the presets in sidplay2.ini's order, which keeps
  each contributor's together, with no headings (the user, 2026-10-07: a shorter list).
  Each entry's tooltip has the chip and who measured it, its values, its
  cutoffs at FC 0, 1024 and 2047, and its sidplay2.ini section. Custom shows but can't be
  picked. The list opens at full height on the current preset.
- **Advanced** with Lankila: one typed field per value, 7 for the 6581 and k and b for the
  8580, units ("ohm", Hz; the bundled fonts have no Greek, so not Ω) after the field, with room for the widest so none is cut off, and a tooltip with what the value does to
  the sound, its range and default, whether it needs the filter, how typing works, and
  its sidplay2.ini key in the dim part.
  - **Commit**: a typed number applies on Enter, Tab or leaving the field, so a
    half-typed number never restarts the engine; Escape reverts it. That is ImGui
    1.92.9's `InputDouble` without `ImGuiItemFlags_LiveEditOnInputScalar`. "3.3e6" works.
    ImGui applies it in the frame the field is left or the next, so when a click on the
    Advanced arrow collapses the section on that mouse-down, the table is still drawn for
    those frames (a brief flash) and the number isn't lost. The fields' ids include the
    profile's (so does the name field's): when the panel follows another profile while a
    value is typed, the edit is dropped rather than applied to that profile.
  - **Clamped** to the ranges (§2.4); NaN and infinity are refused, an unchanged value
    isn't an edit, and an edit makes that model's preset Custom.
  - **Formats** within 1e−4 of every preset's value: `%.2f`
    attenuation, `%.0f` distortion point, base resistance and offset, `%.6f` voice
    nonlinearity and steepness, `%.1f` minimum FET, `%.2f` / `%.1f` 8580 k and b. ImGui
    re-parses the shown text whenever a field is left, edited or not (Escape and Tab too),
    so a typed value equal to the current one as the format shows it isn't an edit
    (`commitLankilaValue()`): the hidden digits of e.g. 1147036.4394268463 aren't lost,
    and the preset stays.
  - Without the filter every value is greyed except the 6581's voice nonlinearity, which
    also shapes the waveform and envelope DACs, and its distortion point (since
    2026-10-07; it was greyed before), whose waveshaper `FilterFP::clock()` applies to the
    whole output, filtered or not.
  - **Cutoff read-out**: a "Cutoff" row shows where the filter cuts at FC 0, 1024 and 2047
    (`lankilaCutoffHz()`, resid-fp's small-signal formula with the attenuation's square
    root, §2.4), so an edit has a number to go by; it follows the attenuation too. With a kinked DAC it honestly shows FC 1023 above 1024.
- With Lankila the label column also measures the Lankila labels, in both tables, so the
  two line up; for reSIDfp and reSID it stays as narrow as before, so their controls keep
  their room in narrow layouts. "Reset to defaults" covers every
  engine's values. Each chip shown with its preset names the Lankila one ("6581R4AR
  3488 (Grue)"), and the log's engine line spells out a Custom model's values.
- Tested headless only (the panel draws every engine without stray commands, and the
  commit logic has unit tests); typing hasn't been tried in the running app.

**Top bar** (#190, 2026-10-05; refined in #219, 2026-10-06) **[PROPOSED]**: fixed under
the menu bar, not a dockable panel, since a layout without it couldn't play. Inspired by
a mock-up the user shared (`out/mr_ammo-native-macos-sidplayer-gemini.png`), without its
search field. Left to right:

- **Transport**: previous, play/pause, stop, next; then the **modes**: shuffle, repeat
  (off → all → one), stop after this entry, all subtunes, play forever. Before, the modes
  were a row in Transport.
- Under those buttons, the **seek bar**, as wide as they are (1.1× a frame high, a thick
  track).
- **The display**, like a hi-fi's LCD, 34 em wide (less in a narrow window): on the left
  the title, with the subtune's STIL name and its number in grey when the tune has
  several ("Last Ninja 2 - The Street (in-game) #4"), the author (the subtune's STIL
  AUTHOR when it has one, once it's heard) and the release (cut
  with an ellipsis; the full text in a tooltip); then the subtune as **"#4 / 9"**, which
  opens the subtune list (each with its length, the start one and the file name's
  marked) on a left or right click, outlined on hover; and the time, big, in JetBrains
  Mono and a phosphor green, with "of 3:00" under it (", default" or ", forever"), or
  the seek or load in progress. A click on the time opens "go to" (m:ss) and
  −10 s / +10 s. Which subtune is the start one isn't said here (the list and Tune Info
  say it).
  - **Layout since #401** (user request 2026-10-25): the title has the whole top row, up
    to a margin before the time, so a long one shows more before it scrolls; "#4 / 9"
    sits under its end, right-aligned with it and centred on the author and release
    rows, which end before it. Its note (the file name's, or #399's "last") is on the
    same line in front of it, on the "/ 9"'s baseline.
- **Volume**, right after the display: a mute button and a 0–100 % bar (also in Output;
  #452, user design 2026-11-15, from a Windows tester's feedback). The bar is drawn like
  the seek bar, filled, with no knob and no text: a click sets it there, a drag follows the
  mouse, the wheel steps 5 %, and the tooltip says the percent under the mouse. No decibels
  anywhere (the user dropped them from the tooltip too, 2026-11-15: one thing too many for
  users). The law is square (gain = (p/100)², 50 % ≈
  −12 dB, about half as loud); the setting stays a linear gain (`output.volume`). No boost
  over 100 %. **Mute** empties the bar and keeps the level; setting the bar while muted
  unmutes at that level, and Unmute brings the kept level back. 0 % set by hand is 0 %,
  not a mute. Until #452 it was a −40..0 dB slider with the value on it. Not tied to the
  mixer faders (§7.4): those are the desk's, and carry another signal.
- **A banner** (#230, the user's idea, 2026-10-06) **[PROPOSED]**: flipSID's own
  (`assets/banner/flipsid-128.png`, 168×128, about 11 KB compiled into the binary) unless
  the user picks an image in Settings > Display (`ui.banner`) or turns it off
  (`ui.showBanner`). Drawn after the volume, as high as the display with
  its aspect ratio kept, sampled nearest-neighbour so pixel art stays sharp-edged. When
  it fits it's aligned to the bar's right end; otherwise it starts right after the
  volume and is cut at the window's edge. **Edge to edge** (`ui.bannerEdgeToEdge`, off by
  default, for the user's own image; a theme sets its own with `bannerEdgeToEdge` in
  `theme.json`, Alumni's on since 2026-11-03, user request) draws it over the bar's margins: the bar's
  whole height, up to its right edge, but below the menu bar's line (a theme with
  framed controls, e.g. Alumni, has one, half of it over the bar; it hid the image's top
  row, user report 2026-11-02). PNG and BMP, which SDL3 reads itself
  (`SDL_LoadPNG`, `SDL_LoadBMP`): no image library, so nothing added to the binary. It's
  an OpenGL texture of the app's own (ImGui's textures filter linearly). Examples in
  `gfx/`.
  - **flipSID's banners in the settings folder** (user request 2026-11-02): each start
    writes the built-in banners that are missing to `<settings>/banners/` (`flipSID.png`
    from the binary, `Alumni.png` from the Alumni theme's folder when it ships), so they can be mixed with any
    theme without looking inside the app. The banner picker opens there while no image
    of the user's is set. A deleted one comes back next start, so a new release's
    banners reach existing settings too.
  - **The built-in flipSID theme shows the flipSID logo** unless the user picked an
    image (which wins over every theme) or a theme's banner was accepted.
- A title too long for the display **scrolls** while the tune plays (#224): to its end
  and back at 2 em a second, resting 1.5 s at each end; paused or stopped it has an
  ellipsis. A medley's title follows its STIL times (§5.3). The time opens "go to" on a
  right click too.
- In a narrow window the modes go first, then the volume; the display shrinks to 14 em.
- The filter and search fields (Browser, Playlist, Search) have an X at their right end
  while they have text, which clears them (#228).
- It's a plain window placed above the dockspace, which has its own host window, rather
  than a viewport side bar: ImGui keeps every window, tooltips and popups too, inside
  the viewport's work area, which a side bar takes its room out of, so the bar's
  tooltips and popups came up below it.
- Nothing else of Transport's moved: the keys are the same.

Keys **[PROPOSED]**:

| Key | Action |
|---|---|
| Space | Play / pause |
| Left / Right | Previous / next subtune (in the Browser: close / open a folder) |
| Shift+Left / Shift+Right | Seek −10 s / +10 s; they repeat when held and add up |
| Cmd+Left / Cmd+Right (Ctrl elsewhere) | What the top bar's Previous and Next do: the playlist's previous / next entry while it plays, else the subtunes (user request 2026-11-12, with #467) |
| F | Play forever on / off (M2) |
| Esc | Stop |
| Cmd+O / Ctrl+O | Open |
| Cmd+F / Ctrl+F | Search: brings it forward and focuses its field (M2) |
| Cmd+, / Ctrl+, | Settings (M2) |
| Cmd+W / Ctrl+W | Close the playlist tab in front (also File > Close Playlist Tab; user request, 2026-10-15) |
| Cmd+Q / Ctrl+Q | Quit |

- **Cmd/Ctrl+W** works from any panel, but not while the Settings or HVSC window or a
  popup has focus, where it would close something behind it. On macOS, SDL's own menu
  bar has Window > Close on Cmd+W, which closed the window and so quit flipSID, and
  AppKit reads it before the key reaches the window: the app takes the key off that item
  at startup (`app_menu.h`; the item stays, and the log says so). The real Cmd+W from the
  keyboard was not tested here (synthetic key events to a test instance didn't arrive);
  the shortcut is tested headless, and the menu change by the log.

- **Tab** (user request, 2026-10-06) goes round the Browser's filter box, the Browser's
  list, the Playlist's filter box and the Playlist's list, Shift+Tab backwards, from a
  filter box being typed in too; hidden panels (a side, an empty playlist's filter) are
  passed over. Entering a list selects the row it last had itself (the Browser's even
  after another panel moved its cursor), or its first row. The Settings window and popups
  keep Tab for their fields. The app owns
  the Tab key for it, since ImGui's navigation reads Shift+Tab from the key alone.
- The single keys take over from ImGui's keyboard navigation (Up/Down still navigate)
  and are ignored while text is typed. The lists (Browser, Search, the playlist) claim
  Up/Down, Page Up/Down, Home and End with Cmd/Ctrl, the other Ctrl and Shift with those
  too (and Alt where they don't use it), and Left and Right with the modifiers the
  player's shortcuts don't take, with nothing to do (`widgets::claimListKeys()`): ImGui's
  navigation reads the arrows whatever the modifiers and moved its own cursor rectangle
  among the rows on Ctrl+arrows (user report 2026-11-12; on macOS the Ctrl key is
  ImGuiMod_Super, Cmd being ImGuiMod_Ctrl). Any combination still unclaimed only moves
  that cursor unseen: it's hidden (`SetNavCursorVisible(false)`) while a list has the keys. Without a tune only F and L work; Esc does nothing while a popup or drag is active, or when already stopped.
- **Browser keys**: arrows, Page Up/Down and Home/End move; Left and Right close and open
  folders instead of changing subtunes (elsewhere they still change subtunes;
  Shift+arrows and Space are unchanged); Enter plays; Down or Enter in the filter box
  goes to the first match. **Search keys**: Up/Down move the selection, from the field
  too; Page Up/Down and Home/End work in the table; Enter plays; Esc clears the field.
  **[PROPOSED]**

**Browser** (M2, #146) **[PROPOSED]**:

- A virtual list: only the rows in view are drawn (63,188 rows with every folder open are
  laid out in 0.19 ms). Columns: name (the title, or the file name), author, subtunes, the
  start subtune's length, chip; Name to Author width 3.4 : 1.2, so Author is cut a little
  ("Rob Hubbar") and the row's tooltip shows it whole. Folders show their tune counts,
  the playing tune is in the accent colour, and a tooltip shows what a column cuts.
- Order: MUSICIANS, GAMES, DEMOS, then the collection's other folders; inside a folder,
  subfolders before tunes, compared by folded names. Tunes are ordered by file name while
  titles are shown, so "The Chicken Song" sits among the C's; ordering by the shown title,
  or showing file names, is **[OPEN]**. The indent is 0.75× the font size per level
  (HVSC's tunes are three folders deep).
- **Filter box**: matches title, author, released and path, not STIL or BUGlist (that's
  Search's job). Every word must match, with Search's folding and quoting. It runs on a
  worker thread: 1.0–2.5 ms a keystroke over all of HVSC #85's names, 0.004–2 ms when
  narrowing the last result. It opens every folder with matches; a folder closed while
  filtering stays closed until the text changes; the unfiltered tree keeps its own open
  folders; a new filter scrolls to the selected row if it's still shown, else to the top.
- Double-click or Enter plays. The right-click menu has Play, Play Subtune (with lengths),
  Reveal, Copy HVSC Path, Copy File Path and Copy MD5. A gear button after the filter box
  (#407, user decision 2026-10-25, a filled six-tooth gear, `Icon::Gear`) has Refresh
  (checks every file), Read Every Tune Again, **Browser Follows Search** and **Browser
  Follows Playback**; Search has the same gear menu in front of Filters
  (`listOptionsButton()`).
- **Following** (#407, Grue's wish, user decisions 2026-10-25): with Browser Follows Search
  (`ui.browserFollowsSearch`, default on) the tune selected in Search is shown in the
  Browser behind its tab: its folder opens and the list centres on it, without selecting
  it there (the selection stays Search's) or bringing the Browser to the front, so its
  tab opens on the composer's folder. A folder opened only for that closes again at the
  next one, unless the Browser was used in between; a tune the Browser's filter hides
  isn't followed. Browser Follows Playback (`ui.browserFollowsPlayback`, default off)
  does the same for each tune that starts playing (HVSC's copy). **Cmd/Ctrl+B** shows the
  selected tune in the Browser and brings it to the front (Show ▸ In Browser has it too);
  pressed in the Browser, it goes back to the playlist or Search, whichever had the keys
  last (#411, user decision 2026-10-26; Search when neither has yet): the playlist at the
  row it had (the cursor, as Tab gives it the keys), Search selecting the same tune when
  its results have it (user decision 2026-10-25; `MainWindow::toggleBrowserSearch()`,
  debug actions `togglebrowser` and `playlistfocus`).
  A "more by this composer" item wasn't added: the Show menu has it; the menus are to be
  rethought later. `BrowserPanel::follow()`; debug action `browserfront`.
- It shows scan progress, problems, "from Songlengths.md5 only", and a first-run hint with
  an Open Settings button.
- **Reveal** (show in the file manager): `open -R` on macOS, `explorer.exe /select,` on
  Windows (not compiled yet), and on Linux the folder through `SDL_OpenURL`, without
  selecting the file.

**Selection** (M2) **[PROPOSED]**: one `SelectionModel` for all panels. Selecting a folder
replaces a tune selection (Tune Info then shows the folder). Picking the same tune in
another panel counts as a new selection, and Search drops its highlight when another
panel selects. Show in Browser and reveal bring the Browser to the front.
- **What plays is the status bar's** (decided with the user 2026-09-29, built in #210
  2026-10-03): the tune panels (Now Playing, Tune Info) show only the tune's own
  information, and the status bar shows what plays. Until #333 that was `My 6581 ·
  6581R4 (SOASC) · PAL · reSID resample`; since #333 (user request 2026-10-11) it is
  the profile's name alone, `My 6581`, and only while the emulation is an output
  ("The status bar's outputs" below). Its tooltip gives the reasons, one per line:
  - the profile and where it came from ("the default for 6581 tunes", "the default for
    an unknown chip", later "the playlist entry's");
  - each chip with its preset ("the profile's");
  - the clock ("from the tune", "forced (Defaults)", "default; the tune says unknown");
  - the engine with its options, the C64 ROMs, and a comparison with another profile
    when one is on (the item then names the compared profile, in the accent colour).

  A profile with a draft shows "(modified)" after its name (#241).

  A click shows the profile in the Engine panel. Before a tune is heard, it says
  `Emulation` (2026-10-12; until then the engine that would play). The "Emulated as" line below is what the log says, with the
  profile's reasons. **[PROPOSED]**
- **The status bar's outputs** (#333, user request 2026-10-11; built 2026-10-11). The
  bar says where the tune plays: one item per active output, in a fixed order, and
  nothing for an output that is off.

  | Output | When it has an item | The item | Tooltip | Click |
  |---|---|---|---|---|
  | Emulation | "Play through this computer" is on and a real audio device is open (not the null device) | The profile's name: `My 6581`, `My 6581 (modified)` for a draft, the compared profile's name in the warning colour during a Compare. Before a tune is heard: `Emulation` | Profile, chips, clock, engine and ROMs with their reasons, as before; plus `Sample rate: 48 kHz (the device runs at 44.1 kHz, and miniaudio converts)` | The profile in the Engine panel |
  | Ultimate | The device is ticked | Its name: `U64 Elite`. When it isn't playing: `U64 Elite: sending`, `: checking`, `: skipped`, `: failed` (the last two in the error colour) | The error or skip reason, or "Plays the tune's 2 SIDs itself."; then "Which of its SIDs play is the device's own setting." | Its row on the Output panel |
  | HardSID | The entry is ticked | `6581 on 4U socket 1`: the chip that is in the socket, the entry's name, the socket (§7.3, "The status bar and the SID switch as built", has every form). Not playing: `4U: ready`, `: opening`, `: not connected`, `: in use`, `: failed`, `: asleep`, `: waiting` | Each SID's chip, socket and name, and why when it isn't the tune's model | The "Play on" menu (§7.3) |

  - The **sample rate item is gone** (the user: "omit the 48 kHz thingie"). The rate
    is in the emulation item's tooltip and on the Output panel.
  - **With nothing playing** (user request, 2026-10-12): at the start the bar said
    `Nothing loaded · reSIDfp resample · Underruns 0`, an engine no tune had chosen and
    a figure with nothing to count, and no device. Now:

    | State | Emulation item | Ultimate, HardSID items | Underruns, Load |
    |---|---|---|---|
    | Nothing loaded | `Emulation` | Every ticked one: `U64 Elite`, `4U: ready`, `4U: not connected` | Hidden |
    | Stopped | `Emulation` (user request, 2026-10-12: Stop returns it from the profile's name) | Every ticked one, with its state | Hidden |
    | Paused | The profile's name | Only those the tune plays on | Hidden |
    | Playing, loading, seeking | The profile's name | Only those the tune plays on | Shown |

    The emulation item is there only while "Play through this computer" is on, as
    before. Its tooltip with nothing heard: "This computer plays the next tune. The
    tune's profile decides the chip and the engine." **[PROPOSED]**: Stopped lists
    every ticked device like Nothing loaded, and Paused counts as playing; the underrun
    count is still in the log and comes back on the bar with the next Play.
  - Muted and the volume, "No audio device" (#297), "No audio output",
    errors and timed notices are as they were. With nothing to play the tune at all
    (this computer's sound off, no device ticked): `No output active` in the warning colour,
    a click for the Output panel. **[PROPOSED]**
  - **[PROPOSED]**, my reading of "just the profile name": chips, clock and engine left
    the bar and stayed in the tooltip. The alternative, keeping `· 6581R4 (SOASC) · PAL
    · reSID resample` after the name, made the bar too long beside a device item.
  - **[PROPOSED]** An Ultimate's item names no SID: flipSID sends the file and reads
    nothing of the device's SID configuration (sockets, UltiSID, addresses), so the
    item has the name and the tooltip says the rest is the device's. Reading
    `/v1/configs` for it would be a new task.
  - A ticked device has an item whatever its state only while nothing plays. While a
    tune plays, a device the tune isn't on has none (user decision, 2026-10-11: the bar
    says where the tune plays, not what is ticked); the Output tab's row says why.
  - The texts are pure functions with tests: `playingStatus()` and
    `ultimateStatusItem()` in `ui/format`, `describeUsbSidStatus()` and
    `usbSidPlayOnChoices()` in the app's `sid_out_view`.
- **"Emulated as"** (until #210 a Now Playing row) says what plays now and why, in one line: the engine and sampling,
  each chip, the clock and the sample rate, e.g. "reSIDfp, resample · 6581 (from the tune)
  · PAL (from the tune) · 44.1 kHz". A chip with a preset other than Default shows the
  preset instead of the bare model: "6581R3 (SOASC) (from the tune)", "8580 custom
  (forced)". The reasons: "from the tune", "forced", "default; the tune says unknown" (or
  "either", "PAL/NTSC"), and for SID 2 and 3 "as SID 1; …", since libsidplayfp copies SID
  1's model where their header doesn't say. Chips with the same reason share it ("8580 +
  8580 (forced)"); a filter switched off and a digi boost that applies are added to the
  engine. The Chip and Clock rows stay the header's, so the two can be compared; the line
  is also logged whenever it changes. From a load until the new tune is heard it shows
  nothing, rather than the last tune's chips under the new header
  (`PlayerSnapshot::tuneHeard`). **[PROPOSED]**
- Tunes open from the command line (one file, `--subtune N`), by drag and drop, with
  File > Open (SID tunes: sid, psid, rsid, mus, str), or from the Browser and Search.
  **One flipSID per settings directory** (#475, user decision 2026-11-15): a second
  launch hands its file (made absolute first) and subtune to the running one, which
  plays it as a command-line open would (not added to the playlist: that's the drop
  gesture's, and the playlist panel has it) and comes to the front; a launch without a
  file only brings it to the front. The second process logs that and exits 0.
  **Wayland** (#559, 2026-12-11): a compositor raises a window only for a client that
  shows the user asked for it, and SDL_RaiseWindow's own token request is refused while
  another app has the focus, so the running window didn't come to the front. The launch
  sends the `XDG_ACTIVATION_TOKEN` its launcher (the file manager) gave it as a last field
  (`open\t<path>\t<subtune>\t<token>`, or `hello\t<token>` without a file; an older
  running flipSID reads "open" by its first fields and raises for anything), and the
  running one hands it to `xdg_activation_v1.activate` for its surface
  (`platform::activateWaylandSurface()`: libwayland-client looked up in the process with
  `dlopen(RTLD_NOLOAD)`, since SDL loads it itself; its ABI declared there, so no Wayland
  headers or link). No token (a terminal gives none): SDL_RaiseWindow as before, which
  only asks for attention (README.txt's "Known issues").
  Verified 2026-12-11: a launch with a token is handed over and the token handed to the
  compositor (logged); the user saw a Dolphin double-click bring the window to the front
  (KDE Plasma 6, the same day).
  `platform::SingleInstance`: a Unix socket `$TMPDIR/flipsid-<FNV-1a of the directory>.sock`
  on macOS and Linux (a socket path has 104 bytes at most, a settings path can be
  longer), a named pipe `\\.\pipe\flipsid-<hash>` on Windows (`FILE_FLAG_FIRST_PIPE_INSTANCE`
  decides who's first); one line over, one byte back as the acknowledgement, so a stale
  socket file (a crash) is told from a listener and taken over. A scripted run
  (`--play-seconds`) is a test and neither claims nor forwards; a debug build with
  `FLIPSID_PREF_DIR` is its own instance by its directory. **Opting out** (user request
  2026-11-15): `--new-instance` makes this launch a player of its own, release builds
  too (testing, development); Settings > System > "Allow multiple flipSID instances"
  (`playback.multipleInstances`, off) does it for every launch, from the next one; while
  it's on, the page warns in the warning colour that the instances share the settings
  folder (settings, playlists, layout: the last save wins) and points at
  **`--settings-dir DIR`** (2026-11-16, release builds too; also a portable setup): the
  settings, playlists, layout and log in that folder, made if needed, which also makes
  the launch an instance of its own by its directory. A relative folder is made whole from where the app starts (2026-12-11: `--settings-dir foo`
  suggested `foo/C64Music` as the HVSC download's folder, which the field refuses as not
  whole, so Continue stayed greyed). (The setting wasn't applied at all
  at first: the app copies the edited settings field by field, and the field was missing;
  the user, 2026-11-16.) **macOS**: Launch Services never starts a second process for a
  bundle id that runs already; Finder's double-click and `open file.sid` hand the file to
  a running flipSID and pick which (the user saw the last one opened get it, 2026-11-16),
  so the setting there is for launches from a terminal, or `open -n -a flipSID`; the page
  says so. On macOS, Finder and `open`
  reach the running app through the Apple event anyway (SDL's drop events): a drop that
  never hovered (no `SDL_EVENT_DROP_POSITION`) and brings one file is such an open, and
  plays it the same way; a mouse drop goes by where it lands (§4.4, dropped files). Checked on macOS (a
  second launch with a relative file, one without, `open -a` with a file). On Windows
  (2026-12-08, release build, Windows 11) the pipe didn't work at first (#603):
  `CallNamedPipe` puts the client in message read mode, which a byte pipe refuses, so
  every launch ran alone. The client now opens the pipe, writes its line and reads the
  ack itself, waiting up to 2 s for a free instance, and the listener makes the next
  instance before closing the one it served, so no launch finds the name gone. Then a
  second launch with a file handed it over and quit in 0.02 s, one without a file too;
  `--new-instance` and another `--settings-dir` ran players of their own. Eight launches
  at once all got through (0 failures in 1965 runs with 12 of 24 threads busy at High
  class); with every thread busy at High the normal-priority listener runs only when
  Windows boosts a starved thread, about every 4 s, and a launch can run alone (logged).
  **The front** on Windows: the process the user just started may take the foreground,
  the running one may not (its raise only flashes the taskbar button), so the launch
  passes the right on with `AllowSetForegroundWindow` to the pipe's server process
  (`GetNamedPipeServerProcessId`). Not seen yet: a script can't launch as a user's
  double-click does.
  The open dialog starts in the last folder it used, saved across restarts since M2;
  playing from the library doesn't change it. Import Playlist and Export Playlist share
  that folder and set it too (#319, the user's decision 2026-10-10: until then they
  started there but never changed it, so a playlist saved elsewhere wasn't found again
  by the next dialog). The Settings pickers don't: they start at their current choice. Folders can't be opened yet. SDL takes a
  start location without a trailing separator as a file, so until 2026-09-28 the dialog
  opened in that folder's parent; folders now get the separator (`dialogFolder()`), also
  for the Songlengths.md5 and STIL.txt pickers. The folder pickers still start in the
  current folder's parent, where it can be picked again.
- **Subtune from the file name** (#208, user decision 2026-09-28): a file named
  `<name>.<N>.sid` (`Commando.3.sid`, `Commando.03.SID`) starts subtune N, as the UI counts
  them, instead of the header's start subtune, so copies of a tune make a playlist of its
  subtunes (the MD5, and so the tune, stays the same). It applies to every open, including
  the Browser and Search's Play; an explicit subtune (`--subtune N`, Play Subtune) wins.
  N is 1–3 ASCII digits, so a year in `Tune.2024.sid` isn't one; `3.sid` and `.psid` names
  don't count (`subtuneFromFileName()`). An N the tune hasn't got (0, 30 of 19) plays the
  start subtune and logs why. Now Playing says "(from the file name)" or "(not the file
  name's 30)" beside the subtune, with the details in a tooltip; the subtune list marks
  it "(file name)".
- **One file dialog at a time** (#207): File > Open and the Settings pickers share a gate
  (`FileDialogGate`), since on macOS both are sheets on the one window and a second sheet
  waits unseen. A request while one shows is logged and dropped. On macOS the gate never
  stays shut: the app checks that the sheet attached (`NSWindow.attachedSheet`) right after
  asking SDL for it, and again when a request finds the gate shut; a dialog that didn't
  appear is logged as an error, the status bar says so, and the next request tries again.
  Cancels are logged too ("open dialog: closed without a file"). **[PROPOSED]**
  - A retry while the cause lasts freezes the UI for 4–10 s before it fails the same way
    (measured 4.1 s and 10.1 s on 2026-09-28; only the first failure is quick, about
    50 ms). The wait is inside AppKit's `beginSheetModalForWindow:`, which returns only
    after it logs "Unable to display". If the executable comes back during the wait, the
    panel opens after all.
  - Elsewhere there's no such check. SDL's xdg-desktop-portal dialog has no timeout, so a
    portal that never sends its `Response` would keep the gate shut, as before the fix
    (not seen, not tested).
  - The bug: in a 2026-09-28 debug session File > Open did nothing, with nothing in the
    log. macOS's out-of-process open panel service couldn't check the app's code
    (`SecCodeCopyGuestWithAttributes` failed with 100002, POSIX ENOENT: the running
    executable wasn't on disk) and exited, AppKit logged "Unable to display open panel",
    attached no sheet and never called back, so SDL never did either. The old
    `dialogOpen` flag stayed set, and every later File > Open and Cmd+O returned
    silently. Reproduced by deleting a copy's executable after launch (the first panel of
    a process fails; one already started keeps working). Why the executable was missing
    then isn't verified: most likely a rebuild of `build/debug` while the app ran (a
    relink replaces the file; it was missing for one 5 ms poll in a test relink).
- Times show as m:ss, with minutes not rolling into hours ("75:03", as in
  `Songlengths.md5`); "go to" also takes plain seconds and h:mm:ss, with up to three
  decimals.
- The audio device, a command-line tune and the library start after the first frame, so
  the window doesn't wait for them. Started before the window, the library delayed the
  first frame by 50–80 ms (Debug); now a cached index arrives about 0.2 s after the first
  frame. **[PROPOSED]**
  - With the displays off (DPMS) under XWayland the first frame waits until they wake
    (62 s in a test, 2026-12-10), and the audio and a command-line tune wait with it.
    Native Wayland played. #605 **[OPEN]**. Not the swap (2026-12-11: the first frame
    without vsync waited the same 12 s as before): gdb shows SDL's `X11_ShowWindow`
    blocking in `XIfEvent` for the window's MapNotify, with no timeout, which XWayland
    doesn't send while the displays are off. flipSID never asks for X11 itself; SDL picks
    native Wayland there, so it takes `SDL_VIDEO_DRIVER=x11`. A real X11 session isn't
    tested. Low priority (p3, the user, 2026-12-11): stated under "Known issues" in the
    package's README.txt, not patched in SDL.
- Since M2 the settings persist (§4.5): engine, output, window and panels.
- **Seek bar** (M2): it seeks when released (a click too); while dragging, a tooltip shows
  the time under the mouse. It shows a seek's target until the new position is heard, and
  moves only with the once-a-second frames, so playing costs no extra frames.
  **[PROPOSED]**
- Lengths under a second show as "0:00" (Commando's subtune 5); tenths below 10 s would
  fix it (not built).

### App icon (#213, 2026-10-03)

A SID chip lying on its back with its legs in the air: a "flipped" SID. Designed with the
user from three variants (on its back in 3/4 view, side view, label upside down); the
pick was the 3/4 view, with a readable "MOS 6581" label on its face. A real chip's
underside has no label, so that's licence. **[PROPOSED]**
`assets/icon/flipsid-chip-full-cropped.svg` is the chip without the empty space around it
(viewBox 60 144 904 688 of the 1024 square), for places that size it themselves.

- **macOS**: on Apple's grid (an 824 px rounded square in a 1024 canvas, with a soft
  shadow, which macOS 26 expects or it puts the icon in a grey tile), filled with the
  C64's cyan (Pepto's `#70a4b2`) as a top-to-bottom gradient.
- **Windows and Linux**: the chip alone on transparency, as icons there usually are.
- **Three levels of detail**, since 28 legs and a label are noise at 16 px: full (14 legs
  a side, the mould marks, the label) from 128 px, medium (10 legs) at 48–64 px, small
  (6 thick legs) at 16–32 px.
- **Files** (`assets/icon/`): the SVG masters, drawn by `tools/icon/make_icon.py` (the
  label as Inter SemiBold outlines, via fontTools, so no installed fonts are needed), and
  what `tools/icon/render_icons.sh` makes of them (rsvg-convert, ImageMagick): committed,
  so builds need none of the tools.
  - `flipsid.icns`, 368 KB: 16 to 1024 px, PNGs packed by the script (iconutil's own
    recompression made 503 KB). In the bundle's Resources, named by `CFBundleIconFile`.
  - `flipsid.ico`, 26 KB: 16, 20, 24, 32, 40, 48, 64 and 256 px, all PNG (Windows Vista
    and later; ImageMagick's bitmaps made 313 KB). Linked into the exe through
    `windows/flipsid.rc`; SDL3 gives its windows the exe's first icon.
  - `flipsid-linux-32.png` and `-64.png`, 4 KB together: compiled into the Linux binary
    and set with `SDL_SetWindowIcon()` (decoded by SDL 3.4's own `SDL_LoadPNG_IO()`), for
    X11; Wayland takes the icon from the `.desktop` file, which packaging (#164) adds
    with the SVG.
- Checked on macOS (NSWorkspace returns the bundle's icon); the Windows resource and the
  Linux window icon are checked by CI's builds and a hand test. **[OPEN]**

### 5.1 Rendering and power use

- **The player UI renders only when something changes** (input, a playback state change,
  a file-system event), and while a tune plays at `ui.playingFps` frames a second
  (Settings > Display; default 15, 1–60; was once a second until 2026-10-06, #224) for
  the seek bar and a scrolling title, plus a frame just after each second turns. When idle, the
  app sleeps in `SDL_WaitEvent`; no busy loop.
- **Animated elements** (a seek bar moving smoothly, visual bars) get a **configurable
  animation rate**. Default: 30 fps when on battery power (`SDL_GetPowerInfo`), and up to
  the display rate on AC power. When nothing animated is visible, or the window is hidden
  or minimized, rendering stops.
- **Display rate**: frames are paced by vsync, so a display set to **50 Hz** gets 50 fps
  with no extra work. The current display's refresh rate comes from SDL; a 50 Hz output gives exactly
  one frame per C64 PAL frame.

In M1 (measured 2026-09, Mac mini M2, macOS 26, Release unless noted):

| State | CPU | Notes |
|---|---|---|
| Nothing loaded | 0 % | 3–10 context switches a second (Debug; measured before the review fixes, not re-measured) |
| Paused | 0.45 % until the device stops, then 0.1 % (both Debug); 0.0 % in Release after the stop | The audio device stops after 5 s on battery, 60 s on mains (§2.1); 0.5–1.5 context switches a second |
| Playing (reSIDfp resample, 48 kHz) | 15–16 % of one core in two runs, 5–6 % in another | Almost all on the render thread; the UI thread 0.3 %, at 1 frame a second |
| Playing, minimised | render thread only | 0 frames drawn |

- Rendering at 20× real time predicts ~5 % while playing, which the 5–6 % run matches.
  Why the other runs showed about 3× that is unknown; reduced clock speed at light load
  is a guess, not verified.
- **Frames**: 3 after each input; every 50 ms for up to 1 s while hovering (for ImGui's
  tooltips); about 30 a second while a mouse button is held; once a second while playing,
  just after the second turns; every 100 ms while the player is busy. Without vsync,
  frames are capped at the display's rate. No animations exist yet, so the animation-rate
  setting isn't built (the seek bar moves once a second, §5).
- **M2 added**: a frame every 250 ms while the library is busy (scan progress, polled only
  then; since 2026-10-14 at the "Display refresh" rate, asked for after each frame, as an
  HVSC update's: see §8.1's UI); a frame when the library, a filter or a search has new results (their threads
  wake the loop); and the settings save 1 s after the last change, timed by the event
  loop's wait, so an idle app still sleeps. A search's throttle asks for at most 10
  searches a second while typing (§5.4). Measured idle: 13 frames in 26 s including
  startup and a rescan (Debug); 6 frames in 13 s, and 27 in 66 s including the first
  scan (Release).
- **macOS display link**: SDL's OpenGL context keeps a CVDisplayLink thread running at the
  display rate, about 70 wake-ups a second while idle. The app pauses it whenever the next
  frame is more than 100 ms away. That reads an internal field of SDL 3.4.16's context
  object and does nothing if a later SDL drops it. **[PROPOSED]**
- **The display may sleep** while flipSID is open (`SDL_HINT_VIDEO_ALLOW_SCREENSAVER=1`);
  by default SDL holds `PreventUserIdleDisplaySleep` for the window's whole life. The only
  power assertion left is coreaudiod's while the device runs. **[PROPOSED]**
- A signal thread turns SIGINT/SIGTERM into an immediate quit (macOS otherwise ignored
  SIGTERM until the next input); a second signal exits at once.
- Startup: the first frame comes 170–190 ms after launch; the audio device follows in
  80–90 ms (up to 285 ms cold), and a command-line tune is audible ~400 ms after launch
  (M1). With M2, under a load average of 15–17 from other builds (2026-09-28, Release):
  the first frame at 218–289 ms with the library started before the window and 233–288 ms
  without it (a Release build with debug hooks), 527 ms on a second launch in another run
  and 1,292 ms on a freshly linked binary's first. The
  cached index is ready about 195 ms after the first frame, and song lengths reach the
  player at about 0.7 s, after the audio device opens. Opening the device holds the loop
  for about 690 ms after the first frame there (not new in M2, not investigated).
- Windows: SDL raises the timer resolution to 1 ms for the whole process by default,
  which keeps the render thread's short sleeps short but may cost idle power (not
  measured).

### 5.2 Playback controls (v1)

- Play / pause / stop / next / previous (tune and subtune).
- Modes: **play single** (stop after the current tune), **normal** (advance through the
  playlist), **repeat** (one / all), **shuffle**, and the **play forever** toggle (§4.3).
- Volume and mute.
- Position and length display, and a seek bar (seeking = fast-forward emulation).

Built by M2: everything except the modes, which come with playlists (M3). Play forever,
the length display and the seek bar are M2's (§4.3, §5); subtunes advance by themselves
and the player stops after the last one.

The modes as built (#153, 2026-10-03) **[PROPOSED]**:

- Buttons in the top bar (a Transport row until 2026-10-05): Shuffle (a toggle), Repeat
  (off → all → one), Stop after this entry, and "All subtunes" (a whole tune plays all its subtunes, or only its
  start one; for a tune played from the library too). Saved in `settings.json`'s
  `playback` group (`shuffle`, `repeat`, `stopAfterCurrent`, `allSubtunes`).
- While the playlist plays, the top bar's previous and next step through it by the play
  order (stopping at its ends unless Repeat All); otherwise, and with Left and Right
  always, they step through the tune's subtunes.
- Turning shuffle on or off starts a new order from the entry that plays.
- **Shuffle without repeat** plays every entry once, in a random order made when playing
  starts (from the entry picked, which leads), then stops; no entry twice. Editing the
  playlist meanwhile keeps the round: entries keep their place in the order, removed ones
  drop out, and added ones go to random places in the part not played yet, so they play
  this round (`PlayOrder::update()`). With Repeat All, a new order after each round.
- **The playing mark** shows while a tune plays or is paused, and goes once it stops, by
  Stop or at the end of the playlist (decided with the user). It also goes while another
  subtune of a one-subtune entry plays (picked in the top bar, #221); the playlist still
  goes on from that entry when the song ends.
- **The filter** (#220, 2026-10-06) **[PROPOSED]**: a box over the playlist, like the
  Browser's, shows only the entries with every word (folded as search folds them, §5.4)
  in their title, subtune name, author, HVSC path or file; "12 of 312 entries" under
  them. It changes only what's shown: the play order, shuffle and repeat ignore it. The
  keys and Shift ranges work on the shown rows, a hidden row leaves the selection (so
  Delete can't remove what isn't seen), and Alt+arrows don't move rows while it filters.
- The Title column has more room than the Browser's names (4 : 1.2 against Author), for
  the STIL subtune names. The table's id changed with it, so widths saved before reset
  once.
- *Future* (#288, user request 2026-10-10) **[PROPOSED]**: **Surprise me**, one action
  (a top bar button, a Playback menu item and a shortcut) that plays a random tune from
  the Browser's selected folder (the whole collection when nothing is selected), the
  search results or the playlist, whichever panel has the focus. With the play history
  (§4.7) an "unheard only" option.
  - Asked for again on 2026-10-12 as a "discover" button. Which subtune the pick plays
    is **[OPEN]**: a random one among those that aren't sound effects or jingles (#330,
    §4.3), or the tune's start song.
  - **Random playlist** (#338, user request 2026-10-12): the same pick made many times
    into a normal playlist, narrowed by the search's filters (§5.4), e.g. "50 random
    1986 Hubbard tunes". A one-shot snapshot, unlike a smart playlist (#263, §8), which
    would re-roll. Where it lives (an action in the search or a dialog of its own), the
    count or playing time, and the subtune question above are **[OPEN]**.

### 5.3 Tune info viewer (v1)

A panel that shows everything known about the **selected** tune, whether it's playing or
not (it follows the selection in the browser, search or playlist):

- Header: format (PSID/RSID + version, with the PlaySID-specific and Compute!'s Sidplayer
  flags), title, author, released, load/init/play addresses, data size, subtunes and
  start subtune, speed (VBI/CIA) per subtune, clock, chip model(s), extra SID addresses,
  BASIC flag, and since #229 the free memory a relocating player may use (version 2
  headers on: a page range, "anywhere outside the tune's own range", or none).
- HVSC: path, song lengths per subtune (and whether each comes from HVSC or the user
  overlay), STIL entry (comments, covers, subtune names), BUGlist entry. A copy of a
  tune kept outside HVSC's path (the same MD5) shows the HVSC copy's STIL entry, saying
  whose (#226); the display and the playlist's subtune names find it the same way.
- **Medleys** (#226): a subtune with several TITLEs ending in times ("(0:41)",
  "(0:15-1:01)"; 3,735 timed TITLEs in HVSC #85) names the one playing on the display,
  by position, and no single name in the lists; Tune Info lists them all.
- Player routine (§5.4).
- The resolved SID profile and why it was chosen (override / assignment / auto).
- An Overrides section (#321, user spec 2026-10-10; §4.4 "Overrides"): the tune's
  collection overrides, and the playlist entry's when the tune plays from that playlist,
  each with the default it replaces.

**Built in M2** (#148), except the player routine (hidden until SIDId, #142) and the
resolved profile (M4) **[PROPOSED]**:

- It follows the selection, or shows the playing tune when nothing is selected. Buttons:
  Play, Show Playing, Show in Browser. A selected folder shows its counts and STIL entry.
- Sections: Library (HVSC path, MD5, file), Song lengths (a grid with the start subtune
  and default lengths marked), the STIL entry, the composer folder's STIL entry, BUGlist,
  and the Header last (user request 2026-10-30; it was first). A folder's summary stays
  first.
- The HVSC path and MD5 copy themselves on a click. **The file** (2026-10-14, the user)
  gives a menu on a click, either button: "Show in Explorer" ("Reveal in Finder", "Show
  in File Manager"), its folder with it selected, then "Copy Path". It is written with
  the system's separators: on Windows the library's '/' joins gave
  `C:\…\C64Music/MUSICIANS/…`, and so did the copy. The same menu is on the HVSC
  window's collection folder, which it opens (§8.1).
- Formatting: load as a range (`$1000–$1FFF`); RSID speed reads "set by the tune (RSID)";
  the per-subtune speed column appears only when speeds differ; lengths show milliseconds
  only when they aren't whole seconds; default lengths are dimmed. Details for one tune
  take 2.5 µs.
- A playing file that isn't in the index, or an index with only Songlengths.md5, gets its
  header from the player (so no per-subtune speeds) and its lengths, STIL and BUGlist
  from the index, by MD5 and path.
- **Values to click** (#378, user request 2026-10-24, built the same day): the author,
  released and STIL's TITLE, ARTIST, NAME and AUTHOR lines open a menu with Search items
  and Copy. Any other value (header and library rows, STIL comments, and each song
  length Songlengths.md5 gives, as "3:55.594") is copied with a click, with a hand cursor, and its tooltip says "Copied" for 1.5 s. Paths keep their
  click (open the folder). Decided by the user (2026-10-24): an author field with
  several names gets one Search item per name ("Search for Tunes by Rob Hubbard",
  `authorNames()` splits at "&" and ",", not inside brackets), and released searches by
  its year with the year filter ("Search for Tunes from 1989"). A STIL line searches for
  its text as words. They open Search through the Show requests, which also carry words
  and a year now. Debug action `tuneinfomenu:author|released|stil`.
- **For coders, later** (a tester's suggestions 2026-10-25, not built): the speed as
  "Nx" from the CIA timer the tune sets (its latch against the frame's 19656 PAL /
  17095 NTSC cycles), and the play routine's cost per call, min/avg/max, in cycles and
  raster lines (#405); the memory init and play touch, zero page listed (#406). Both
  need a hook into the emulated 6510 (play call start and return, memory accesses);
  whether libsidplayfp allows one without editing its clone is to be found out.
  **[OPEN]**

### 5.4 Search (v1)

Incremental search plus filters, over:

- **Text**: title, author, released, HVSC path and filename, STIL text (TITLE, ARTIST,
  NAME, AUTHOR, COMMENT, subtune names), BUGlist text.
- **Filters**: chip model, clock (PAL/NTSC), number of SIDs, PSID/RSID, subtune count,
  song length range, release year range (parsed from `released`), speed (VBI/CIA), HVSC
  category (MUSICIANS/GAMES/DEMOS), whether it has a STIL entry, and whether it has a
  user song length or profile assignment.
- **Player routine** (e.g. "GoatTracker_V2.x", "Hubbard", "JCH_NewPlayer") identified with
  a SIDId signature database (`sidid.cfg`, the same approach DeepSID uses). It's bundled,
  and the user can point to a newer file.
- *Future:* play count, rating and "last played", stored in user data (#184), and the
  heard filter and columns from the play history (#287, §4.7).
- *Future* (#289, user request 2026-10-10) **[PROPOSED]**: typo tolerance, so "commndo"
  finds "Commando". A bounded edit distance (1 for words of 4–7 letters, 2 for 8 or
  more; a swap of two neighbours counts as 1) against the index's distinct words, not
  against every tune. Fuzzy hits rank below every exact hit and are marked as such. No
  new dependency. The cost on the full index is to be measured against the 100 ms
  throttle.
- *Future* (#254): the filters as typed terms in the search text (`author:`, `title:`,
  `year:1985-1987`, `chip:6581`, `sids:2+`, `length:>3:00`, …), kept in sync with the
  filter tags, so a whole query is one line that can be saved or shared. A saved query is
  what a smart playlist would store (#263, §8).

- **Duplicates hidden** (#370, user request 2026-10-24; built the same day): one row
  per MD5 by default, with a "Show duplicates" checkbox on the status line (off, saved as
  `ui.searchDuplicates`). Of the copies that match, the one shown is the first in
  `findMd5()`'s order (HVSC's own), so a search that only a copy in `custom/` matches
  still shows it. The status line says how many are hidden ("67 copies hidden" for
  "hubbard"). Hidden copies stay in what typing more narrows, so none is lost. Exact MD5 only;
  other versions of a tune are #355. On the user's collection (measured 2026-10-24),
  HVSC's 61,157 files have no duplicates; the 1,762 files in `custom/` make all 1,569
  duplicated MD5s (3,273 files).
- Saved searches are smart playlists (#263, §8).

**Built in M2** (#141, #147): the text search, every filter above except the player
routine, "has a user song length" and "has a profile assignment" (#209, blocked by #142,
#143 and #158), and the sortable results table.

- **Matching** (`library::search`) **[PROPOSED]**:
  - A tune matches when every word is somewhere in its text; quotes keep a phrase
    together. Case and Latin accents don't matter, composed or decomposed (ß → ss,
    Æ → ae; combining marks are dropped).
  - Ranking: field weights title 10, author 8, file name 6, released 4, folders 3, STIL 2,
    BUGlist 1, times ×4 for a whole field, ×2 at the start of a word, ×1 inside one. STIL
    and BUGlist count only when no other field has the word. STIL's search text is all
    fields of the tune's own entry (not its folder's); BUGlist's includes the reporters.
  - **The author's own tunes first** (user request 2026-10-11, #325): a tune with every
    word in its author field is ranked before all others (score + 2^20), so "matt gray"
    lists Matt Gray's tunes, then titles with the words, then the covers whose STIL entry
    names him. Before, "galway" ranked tunes titled "Galway" above Martin Galway's own (a
    whole title scores 40, an author's word start 16). Checked 2026-10-11 on
    HVSC #85 with the debug actions: "matt gray" finds 143 tunes, his 62 first; the
    filter `author=Matt Gray` alone finds those 62 (11 ms each, debug build). Test:
    `tests/library_search_test.cpp`.
  - An empty query without filters finds nothing; filters alone list every tune that
    passes, in browser order.
  - Narrowing while typing (`IncrementalSearch`) is used only when the last results are
    under an eighth of the index; otherwise a fresh search is faster.
- **Filters** **[PROPOSED]**: bit sets. A chip filter matches any of a tune's SIDs (an extra
  SID of unknown model counts as SID 1's); a speed filter matches any song; a length range
  matches any known subtune length. Header filters leave out tunes without a header; the
  subtune count then comes from Songlengths.md5. A folder filter takes a path. An **author filter** (#325)
  takes text and passes the tunes whose header author contains it, folded like the
  search's words: "Matt Gray" finds "Matt Gray & …" too, and none of the 74 HVSC #85
  tunes by others whose STIL entry names him. It has a tag ("By Matt Gray") to clear it
  `author=` in the filter spec, and an **Author** field in the Filters popup (user
  request 2026-10-11); the Show menu sets it too. A **released filter** (user
  request 2026-10-11, #327) does the same for the header's released field, the copyright:
  "System 3" finds what that publisher released; tag "Released System 3", `released=`,
  and a Released field in the popup. Range
  fields take `2-10`, `5+`, `-3` and `7`; a length's upper end in whole seconds includes
  that second (`3:00` is 3:00.000–3:00.999).
- **Sorting** is part of `SearchQuery` and runs on the search thread: text sorts folded,
  ties keep the ranking's order, tunes without a value sort last in either direction, and
  Length is the start song's length. Sorting all 61k hits takes 4–8 ms. **[PROPOSED]**
- **The panel** **[PROPOSED]**:
  - Search as you type, throttled rather than debounced: a change after a quiet spell is
    sent at once; changes within 100 ms of the last query are held and sent together when
    the 100 ms are up.
  - It shows only results for the query it sent last, keeping the previous ones until
    they arrive; Enter plays the first row of the results for what was typed.
  - Filters sit in a popup (chip, clock, SIDs, format, speed, subtunes, length, year,
    category, STIL, BUGlist), and active ones show as removable tags under the field.
  - Results: virtualised, with the count and the query time. Released, Path, SIDs and
    Format start hidden (the header's right-click menu shows them); the subtunes column
    is "Songs". Chip counts the SIDs of a multi-SID tune, as the Browser does: "2× 8580",
    "2× 6581 + 8580" (2026-10-11; "8580" alone made the SIDs filter look broken). The playing tune gets a ▶; right-click has Play, Copy Path and Copy MD5.
  - New words or filters clear the selection and scroll to the top; a new sort or a new
    index keeps the selected tune and scrolls to it.
  - Without a library it shows how to set one up; with only Songlengths.md5, tunes are
    found and selected but not played, titled by file name with spaces for underscores.
  - Release builds log a search only when change-to-screen took over 100 ms; debug builds
    log every one.
- **Latency** (Mac mini M2, load average 15–17, so pessimistic):

  | What | Time | Target |
  |---|---|---|
  | Search, per keystroke | 0.2–20 ms; 8 ms at worst for a single letter matching 60k tunes (best of 3), 2–5 ms for normal words, filters alone 0.3 ms | < 16 ms |
  | Change to the frame showing results ("rob hubbard", one key per 150 ms, optimised build with debug hooks) | 13–49 ms; 13–23 ms after 2 letters | |
  | Signal to results on screen | 27–59 ms | |

### 5.5 Fonts

- **Inter** (Regular, and SemiBold for headings and titles) is the UI font: it's made for
  screens and reads well at small sizes. **JetBrains Mono** is for tabular data:
  load/init/play addresses, MD5s and, later, register views.
- `tools/fonts/update_fonts.sh` builds them from the pinned releases into `assets/fonts/`:
  Latin subsets (ASCII, Latin-1, Latin Extended-A plus UI symbols), no hinting, about
  110 KB for all three. Inter's **tabular digits are frozen in** as the default digits,
  because ImGui doesn't apply OpenType features and proportional digits make times and
  lengths jitter.
- The fonts are embedded in the binary, so there's nothing to install or find at runtime.
  Glyphs outside the subset (e.g. Cyrillic or Japanese in STIL comments) need a fallback
  font later. **[OPEN]**
- Sizes in M1 at 100 %, scaled by the display's content scale **[PROPOSED]**:

  | Use | Font | Size |
  |---|---|---|
  | Body text | Inter | 15 px |
  | Headings | Inter SemiBold | 17 px |
  | Titles | Inter SemiBold | 21 px |
  | Tabular data | JetBrains Mono | 14 px |

- **FreeType** rasterizes them (#139, 2026-11-15), through ImGui's `misc/freetype` loader
  and 1.92's dynamic font sizes. M1 used ImGui's own stb_truetype rasterizer, which has no
  hinting: crisp at 2× pixel density, but a Windows tester found 15 px text on a 1080p
  screen at 100 % "terrible" (2026-11-09), and so it was. The same code runs on all three
  platforms; only FreeType's build differs, and it's ours (`lib/cmake/freetype/`: the
  TrueType and CFF drivers, sfnt, psnames, psaux, pshinter, the auto-hinter and the smooth
  and monochrome renderers; no streams, zlib, variable fonts, colour or bitmap glyphs, and
  the auto-hinter's CJK and Indic scripts off, see `flipsid_ftoption.h`). ImGui's atlas is
  grayscale alpha, so this is grayscale anti-aliasing with hinting, not subpixel
  (ClearType) rendering, and not gamma-corrected blending.
  - **Settings > Display > Text**: *Sharp* (default; FreeType's light hinting, which snaps
    glyphs to the pixel grid vertically only, so spacing stays as designed) or *Smooth*
    (no hinting, the shapes as drawn). The one preference people differ on; at 2× the two
    look much the same. Settings `ui.textRendering`: `sharp`, `smooth`. A change loads the
    fonts again (the hinting is baked into each `ImFont`).
  - A theme's **pixel font** (`"pixel": true` on a font role, §5.8; the editor's Pixel
    checkbox, files only): monochrome, unhinted and with whole-pixel advances
    (`PixelSnapH`), so its pixels stay square. Anti-aliased, a fractional advance smeared a
    stem over two columns. Alumni's Silkscreen and ZOO 2026's Sixtyfour are marked.
  - Checked on macOS at 1× (debug builds: `FLIPSID_LOW_DENSITY=1` drops
    `SDL_WINDOW_HIGH_PIXEL_DENSITY`, so a Retina Mac renders a true 1× framebuffer and
    `FLIPSID_SCREENSHOT` captures it) and at 2×. Debug builds also keep stb_truetype:
    `FLIPSID_STB_FONTS=1` renders with it, for a before/after. Windows at 100 %, 125 % and
    150 % is the tester's to confirm.
  - ImGui top-aligns text, so different sizes on one row don't share a baseline.
- **C64 Pro Mono** (Style) stays out of the repo. It's the right font for **PETSCII
  content** (e.g. a future PETSCII view of tune data or STIL art), loaded from the user's
  VICE/ROM directory when present. Its licence (in the font and at style64.org) allows
  bundling it only unmodified, under its original filename, in software that's free to end
  users, and isn't open source; so it can't be subsetted or embedded like the UI fonts.

### 5.6 Adding tunes (v1)

- From the HVSC browser or search results → add to playlist, or play now.
- From disk: file dialog → add to playlist, or drag and drop from the OS file manager.
  Folders are added recursively.

M2 built "play now" from the Browser and Search; adding to a playlist is M3.

### 5.7 Filter curves (#248, 2026-10-07)

The SID filter's cutoff against the FC register, and its frequency response, drawn with
ImPlot. The user's choices (2026-10-07): a small graph inline and its own panel, Lankila
first, switchable overlays, only comparable curves together.

- **Inline**: under the Engine panel's Advanced, for a Lankila profile, a graph 11 lines
  high with three curves: **Plays** (what the engine plays for quiet signals,
  `lankilaCutoffHz()`), **Fitted** (6581: the plain 1 / (2πRC) the presets were fitted
  with, √2 higher at attenuation 0.5, §2.4) and **Measured chip** (the chip the preset
  was fitted to, when it was measured: 20 of the 22 community 6581 presets, all but
  Enigma's two, and both 8580 ones). Grue found "Fitted / Plays" hard to read and asked
  whether attenuation 1 would match the measured curve (2026-10-25), so (#408, built
  2026-11-17) the legend says **Plays (quiet signals)**, **Fitted to the chip** and
  **Measured chip** in both graphs, each with a one-line tooltip on its legend entry; a
  **?** beside the Filter curves… button and on the panel's profile line opens a popup
  that names the three curves and says why Plays runs below Fitted (the loop's
  √attenuation, 0.71× at 0.5, louder signals raising it; the sound the presets were
  approved with) and that attenuation 1 meets the fitted curve but halves the Q (0.71 at
  0.5, 0.5 at 1), so it isn't "as measured": a 1:1 match needs its own fit (#245).
  Attenuation's own tooltip says the same in short. The
  axes are locked, so the wheel scrolls the panel; hovering shows each curve's cutoff at
  the FC under the mouse. Under it, for every engine, a **Filter curves…** button opens
  the panel.
- **Panel** (View > Filter curves, hidden at first, floating until docked; not part of
  the default layout, so adding it reset nobody's layout) **[PROPOSED]**:
  - The chip (6581 or 8580): the edited profile's, until another is picked, and again
    whenever the profile's chip changes. Only that chip's curves are drawn.
  - **Cutoff against FC**: FC 0–2047 against 100 Hz–24 kHz on a log scale, like
    `render-all.gnuplot`. Switches: Measured chips (20 for the 6581, 2 for the 8580),
    reSID 0.16 (its own curves, as references, dotted grey), Fitted, Styles (the gnuplot's
    Follin-style … Extreme filter labels at 2 kHz, 6581 only) and Presets (every Lankila
    preset as played, thin grey, one legend entry; off at first). The legend lists every
    chip and hides or shows it on a click; the profile's Plays and Fitted head it and draw
    on top; the preset's chip is orange and marked "(preset's chip)". Hovering shows the
    FC, the profile's curves there and the nearest shown chip curve. The plot zooms and
    pans (double-click fits it again).
  - **Frequency response**: gain in dB over 20 Hz–20 kHz for the FC, resonance and
    LP/BP/HP set above it; a vertical line in the cutoff graph is the same FC and can be
    dragged. From resid-fp's per-cycle equations solved exactly in the z domain
    (`lankilaFilterGainDb()`), which match a simulation of the loop to 0.002 dB in the
    tests. The output volume, the 6581's output distortion and louder signals' higher
    cutoff are left out. The loop's −3 dB point is up to 3.5 % above the formula's cutoff
    at 7.5 kHz (the per-cycle loop isn't the continuous-time filter).
  - For a reSIDfp or reSID profile, or a profile of the other chip, the panel shows the
    chips only and says why.
- **Data**: `assets/fc-curves/` holds the 24 curve files unchanged (20 6581 and 2 8580
  chips by Alankila, Grue, KruLLo, Lord Nightmare, Nata, Trurl and ZrX, and reSID 0.16's
  two curves), `render-all.gnuplot` and a README with the source (Lankila's
  sidplay-residfp SVN, `trunk/fc-curves/` at r246), the credits and the licence basis:
  no file carries a licence, and they were published in that GPLv2 project's tree. Left
  out: Alankila's two `_cwmk4` re-measurements, Lord Nightmare's first R3 4485 (the
  redone one is in), Nata's noisy run and the to-do lists. They're compiled in as text
  (`flipsid_embed_files()`) and parsed on first use; failed points (0 Hz) are skipped.
- **Not yet** (#248's remaining scope, split off into #249 and #250): reSIDfp's and
  reSID's curves (no closed form: from the model, in the background, cached), a live
  marker at the playing tune's FC and a response that follows its registers (needs the chips' register state
  from the player, which `PlayerSnapshot` doesn't carry yet), a band for loud signals'
  cutoff, and other saved profiles as overlays (the presets cover Lankila's so far).

### 5.8 Themes (#217, #272–#274; user spec 2026-10-08) **[PROPOSED]**

A theme sets everything that makes up the look: every colour, the fonts, the banner and a
few style metrics. flipSID is meant to be the jukebox at parties (ZOO 2026), so a theme
should be able to dress it as the party's own.

**Theme files**
- A theme is a folder: `themes/<name>/theme.json` plus the files it references by a
  relative path, usually in the same folder (fonts, the banner image). Exporting or
  sharing a theme is copying that folder. flipSID looks in its own `themes/` (built-in
  themes, shipped as files beside the app like the ROMs, so they don't grow the binary)
  and the user's `themes/` in the settings folder, one level down. A theme folder is
  self-contained: nothing outside it is referenced. **[PROPOSED]**
- `theme.json` has a `schema` version, a name, an author, and the sections below. A
  missing value falls back to what the theme's base colours derive, then to the
  built-in default, so a theme can be as short as a few base colours.
- **Colours**: every colour flipSID draws, by a stable token name: all of ImGui's style
  colours (`window.bg`, `text`, `button.hovered`, …), ImPlot's, and flipSID's own from
  the custom renderers: the top bar's display (background, border, text, dim text,
  digits), the playing and liked marks, errors and warnings, the filter curves' lines,
  and later the visuals. The seek bar and selection use ImGui's own tokens (frame,
  slider grab, header).
- **Fonts**, by role: UI text, headings, monospace (addresses, MD5s), the display, and an
  "effect" font for big titles. Each is a file in the theme folder (TTF/OTF) or one of
  the built-in fonts (Inter, JetBrains Mono), with a size. A missing file falls back to
  the built-in font, with a note.
- **Banner**: the theme may name a banner image, and say whether it's drawn edge to edge
  (`bannerEdgeToEdge`, a checkbox on the editor's Banner page). The user's own banner choice wins; when
  the user switches to a theme that has a banner, flipSID asks whether to use it
  (with "always" / "never" remembered). **[PROPOSED]**
- **Style metrics**: rounding, border sizes, padding (a pixel-art theme wants square
  corners and hard edges).

**Theme editor** (#273)
- A floating window that can be moved anywhere over the main window (not beside it:
  flipSID has no ImGui multi-viewports, so windows stay inside the main one). It's
  WYSIWYG: dragging a colour changes the UI at once.
- **Easy mode**: a handful of base colours (background, surface, text, accent,
  highlight, warning, error, …). Everything else is derived from them.
- **Advanced**: every token listed by area, each showing whether it's derived or set.
  Any one can be overridden; "Use default" goes back to the derived value.
- New, duplicate, rename, save, revert, and open the theme's folder.

**Decided with the user (2026-10-09)**
- FreeType (#139) was deferred then, with themes' TTF/OTF files on ImGui's built-in
  rasterizer and pixel fonts at integer sizes; it came in 2026-11-15 for the 1× displays
  (§5.5), and pixel fonts are drawn monochrome.
- The theme picker is a **View > Theme** submenu, with "Edit Theme…" at its bottom to
  open the editor. Settings has no theme section.
- **Styling only**: themes set ImGui's colours, fonts and style metrics. No custom
  effects on top of ImGui's rendering (glow, scanlines, hard shadows, circuit-board
  margins).
- The new default is picked from **2–3 light and 2–3 dark candidates**, by screenshots.
  Today's look is **replaced**, not kept as a theme (it's #272's reference for "no
  visible change", then it goes).
- ZOO 2026 has plain **Sixtyfour** (OFL) as its effect font and **no banner** until the
  organisers agree to their artwork; since 2026-11-03 it isn't shipped at all (below).

**Built-in themes** (#274): a new default look, plus two party themes made from the
PartyMan instances' CSS (read 2026-10-08). The themes don't name or link the sites,
which go down after the events (user decision 2026-10-25):

| Theme | From | Palette | Fonts |
|---|---|---|---|
| Alumni (green phosphor) | the Alumni party's site, colours after the Alumni demo group, without the site's top-left image; its banner is the Alumni logo on a running-track shape (`alumni-logo.png`, 964×242, 130 KB lossless: a 256-colour copy is 28 KB but bands in the shadows; user request 2026-11-03) | dark: background `#000100`, panel `#051107`, raised `#0a1c0c`, accent `#20e000` (hover `#5cff3d`, ink `#001a00`), text `#90ff90`, strong `#d0ffd0`, muted `#5fa862`, borders accent at 35 %/16 %, danger `#ff5a4f`, warning `#ffd23f`, info `#3fd8ff`; a light "printed on paper" variant exists | Silkscreen (pixel, headings), JetBrains Mono (everything else); both OFL |
| ZOO 2026 (Hard Day's Ware) | the ZOO 2026 party's site | orange `#fc990a`, cyan `#00ceff` (keys, selected, black text on it), deep blue `#25729c` (active, links), yellow `#f5d063` (hover, warnings), brown `#865417` (titles), black/white surfaces; dark mode black with text `#e4e7ea`, muted `#a3acb5`, cyan links, orange titles; square corners, hard shadows | IBM Plex Sans (text), IBM Plex Mono (labels), "ZOO Pixel" (Sixtyfour redrawn, effect only); all OFL |

- The default is one of the light or dark candidates, picked by the user from
  screenshots. **[OPEN]** until they pick.
- The fonts are OFL and can ship in the theme folders (sizes to check against the 5 MB
  budget: they're files beside the app, not in the binary). The ZOO banner strip, the
  googly-eyes logo and "ZOO Pixel" are the party's artwork: they ship only once the
  organisers agree. **[OPEN]**
- The CSS's glow, scanlines, hard shadows and circuit-board margins don't carry over
  (styling only, above). ZOO keeps its square corners.

**As built (2026-10-09)** (#272, #217, #273, #274; tested headless and by screenshots,
not yet by the user)
- `ui/theme.h`: one `Theme` struct with 7 base colours, 145 colour tokens (64 ImGui, 16
  ImPlot, 65 flipSID's: 20 of them since 2026-10-09, 42 widget tokens and 3 floating
  window tokens since 2026-11-10, below), 5 font roles and 26 style metrics (22 of
  ImGui's, `padding.window`, `rounding.frame`, `border.tab`, …, and 4 of flipSID's own,
  `OwnMetric`, read with `themeMetric()`). `deriveColors()` makes every token from the base
  colours. Tinted backgrounds under text (buttons, headers, tabs) keep a WCAG contrast of
  4.5 with the text: all of them scale down together toward the surface, so a bright
  accent under light text (Alumni's `#20e000`) stays a tint and hovered/active stay
  apart. ImPlot's tokens derive to "auto" (ImPlot's own from ImGui's colours).
- The default, compiled in, is **"flipSID"**: what was the Graphite theme file (the
  user's pick of the four candidates, 2026-10-15). It is the first in View > Theme, what a
  missing theme becomes, and what New… starts from. A saved `"graphite"` setting reads as
  it. A test checks that the old Graphite file and the built-in theme resolve to the
  same colours, fonts and metrics.
- The M1 look ("flipSID M1": ImGui's dark style, its base colours plus overrides for
  what ImGui's dark style doesn't derive) is no longer a theme. It stays as the template
  that theme files are read on top of and saved against (`themeTemplate()`), so the
  other themes and the user's own keep their fonts and metrics (M1's roundings 4/3/3/4,
  not Graphite's 6/4/4/6).
- `ui/theme_file.h`: `theme.json` as in the header's example: `base`, `colors` (token
  overrides, `#rrggbb` or `#rrggbbaa`), `fonts` (`file` and/or `builtin`, `size` 6–96,
  `pixel` for a monochrome pixel font, saved only when set),
  `banner` (and `bannerEdgeToEdge`, saved only with a banner), `metrics` (0–64; pairs as `[x, y]`). Paths must stay inside the folder (no
  absolute paths, drive letters, backslashes or `..`). Bad values are notes in the log;
  a newer `schema` or a file that isn't JSON leaves the theme out.
- Theme folders: `Resources/themes/` in the macOS bundle, `themes/` beside the
  executable elsewhere (`../share/flipsid/themes/` on a Linux install), then
  `<settings>/themes/`; a user folder with the same name replaces flipSID's. The list is
  read again each time View > Theme opens.
- Fonts: a font file of the theme's is checked for a TTF/OTF header (ImGui asserts on
  anything else), and the role's built-in font is merged behind it for the glyphs it
  lacks (none of the theme fonts has the UI's ▶). A font several roles use is one
  `ImFont`; a size change needs no reload. Switching themes rebuilds the atlas between
  frames.
- Settings (`ui`): `theme` (the folder name; null for the built-in one),
  `themeBanner` (`ask`, `always`, `never`) and `themeBannerAccepted` (the theme whose
  banner the user said yes to without "remember"). The question comes on switching, not
  at startup.
- Editor (View > Theme > Edit Theme…): Name and Author fields; Save (Save as New… for
  flipSID's own themes, which go to `<settings>/themes/<id>/` with their files copied),
  Revert, Duplicate…, New… (from the built-in theme), Open Folder; tabs Easy (base
  colours), Advanced (tokens by area with a filter, derived or set, "Use default"),
  Fonts (built-in fonts and the folder's TTF/OTF files, size), Banner (the folder's
  PNG/BMP files) and Metrics. Closing with unsaved changes asks Save / Discard / Cancel;
  View > Theme can't switch while there are some.
- Built-in themes in `assets/themes/`: two of the four default candidates, on the
  built-in fonts: dark **Violet** (C64 blue-violet, the display as the C64's screen; called
  Basic Blue until 2026-11-02, when the user found the name inaccurate: its accent leans to
  red) and **SID Chip** (charcoal, gold, a red LED display). Light **Paper** went
  (user decision 2026-11-02); settings that named it get the built-in theme, and
  `basic-blue` becomes `violet`. The fourth,
  dark Graphite, became the compiled-in default (2026-10-15). Plus **Alumni**
  (Silkscreen headings, JetBrains Mono text, square corners, framed controls) and
  **ZOO 2026** (dark: black, deep-blue controls, orange marks, cyan display; IBM Plex
  Sans/Mono, Sixtyfour as the effect font, square corners). Of the six candidates first
  made, the user kept these four and dropped light Breadbin (C64 beige) and Mint
  (2026-10-09). ZOO 2026 stays in the repository, with its fonts, but its look is still
  thin: to improve later (#284). **It's left out of the builds** (user decision
  2026-11-03): `themesLeftOut` in `apps/flipsid/CMakeLists.txt`, so releases ship
  Violet, SID Chip and Alumni beside the compiled-in flipSID theme, and drop the 596 KB
  of its fonts. Settings that name it get the built-in theme, as for any theme that's
  gone. **DOTT** (`dott`, 2026-11-10, user's pick and hand tuning
  of candidates made from a classic adventure game's night-sky title screen): deep
  blue-black (`#0c0818`, `#181030`), the display in the sky's `#242074`, magenta
  `#c000c8` controls and hearts, phosphor green `#48fc70` for the digits, the playing
  row, the transport icons and the seek bar's played part on a magenta track, a magenta
  tint behind the playing row; built-in fonts, no banner (the user's own banner is a setting, not the
  theme's, and stays out of the repository).
- **Widget tokens** (user request 2026-11-10): the custom-drawn controls have tokens of
  their own, so a theme can colour them apart from ImGui's generic ones. Each *follows*
  another token until the theme sets it (`aliasTable` in `theme.cpp`, applied by
  `resolveColors()` after the overrides), so a theme that recolours `display.text` or
  `button` recolours these too, as before they existed, and a theme file that lacks
  them reads as it did. The seek bar: `seek.bg` (← `frame.bg`), `seek.fill`
  (← `slider.grab.active`), `seek.knob` (← `text`), `seek.knob.active`; and two
  metrics, `seek.knob.size` (the radius as a share of the bar's height, 0.3; 0 draws no
  knob) and `seek.knob.rounding` (1 a circle, 0 a square: Alumni and ZOO 2026 use 0).
  The heart: `liked.off` (← `text.disabled`), `liked.off.hovered` (← `text`). The
  volume bars (the track, and the fill, at rest and dragged), the top bar's, Output's and
  a mixer's fader alike: `volume.bg`, `volume.bg.hovered`, `volume.bg.active` (← the
  frame's), `volume.grab`, `volume.grab.active` (← the slider's); the Mute button (top bar and Output):
  `mute.bg`, `.bg.hovered`, `.bg.active` (← the button's), `mute.fg` (← `text`). The
  button groups, each with `.bg`, `.bg.hovered`, `.bg.active` and `.fg`, not by button:
  `transport.*` (Previous, Play, Stop, Next), `modes.*` (Shuffle, Repeat, Stop after,
  subtunes, Forever), `gear.*` (the Browser's options); the Playlist tab bar's grip and X
  (the side toggles until #471) `sidebar.bg` (← `tab`), `sidebar.bg.shown`
  (← `tab.selected`; unused since #471, kept for themes that set it), `sidebar.bg.hovered`
  (← `tab.hovered`), `sidebar.fg`. The lists: `playing.row.bg` (transparent until set;
  drawn as the row's `RowBg1`, under the selection). The display, text by text:
  `display.title`, `display.author`, `display.subtune` (the picker's "#4") ← `display.text`;
  `display.title.subtune` (the " #4" after the title), `display.released`, `display.length`
  ("of 3:45", "seeking to…"), `display.subtune.of` (" / 9"), `display.subtune.note`,
  `display.hint` ("Nothing playing", "Open a tune…") ← `display.text.dim`; `display.time`
  ← `display.digits`. The groups are pushed as ImGui's button and text colours for
  their scope (`widgets::ScopedButtonColors`, `ScopedVolumeColors`), so disabled
  dimming still applies. Not per button, and no shapes beyond the knob's: that's the
  bitmap skins question (#457).
- **Floating windows stand out** (user request 2026-11-10): Settings, the theme editor,
  the HVSC window, a panel dragged out of the dock and the modals had ImGui's one
  `border` (which frames every input field too) and no shadow, so they blended into the
  panels under them. `ui/floating_windows.cpp`, once a frame before `ImGui::Render()`,
  walks ImGui's window list for the floating root windows (a title bar, or a floating
  dock node's host; not menus, tooltips, the dockspace or the bars) and draws each a
  border in `window.floating.border` (← accent mixed 30 % to the surface), the front one
  in `window.floating.border.front` (← accent) with a shadow in `window.floating.shadow`
  (← black at 65 %, 30 % on a light theme), as one-pixel rings fading out in the
  window's own draw list with its clip rect widened by the shadow, outside the window's
  edge: that list renders at the window's place in the order, over the windows under it
  and under the tooltips and popups above it (on the foreground list until 2026-11-16,
  where it lay over Settings' tooltips wherever they reached past the window's edge; the
  user). Metrics `border.window.floating` (2 px)
  and `shadow.window.floating` (16 px), 0 turns either off; scaled by the content scale
  like ImGui's. Rejected: dimming the rest (option 3: the editor and Settings are
  non-modal, you work behind them) and a stronger `border` token (it frames the input
  fields too). The title bar colours already apply to floating windows alone in
  ImGui's own windows, but a dock node's tab bar uses them too, so they weren't changed.
  DOTT and ZOO 2026 set magenta and orange borders; the others derive theirs.
- `tools/fonts/update_theme_fonts.sh` fetches the theme fonts from pinned sources:
  Silkscreen (13 KB) and Sixtyfour (20 KB, its variable font's default instance) are
  Latin subsets like the UI fonts. **IBM Plex has the Reserved Font Name "Plex"**, so a
  subset couldn't keep the name: IBM's static files ship unmodified, 576 KB for Sans
  Regular, Sans SemiBold and Mono Regular, which OFL allows. A renamed subset would be
  about 100 KB. Kept as is (the user, 2026-10-09: the fonts are worth having).
- Size (macOS release, one architecture): the binary grows 116 KB (4,264,200 →
  4,380,680 bytes) for the theme code and the editor; the six theme folders are about
  650 KB beside it, 596 KB of that ZOO 2026's fonts.
- Not built: the effect role isn't used by any panel yet (big titles come with the
  visuals); ImPlot tokens are "auto" in every built-in theme.

### 5.9 Visuals (#169, #285, #286; user request 2026-10-10) **[PROPOSED]**

Future features, not in v1. All of them read **core/sidstate** (#167) or the rendered
audio, never the engine directly, so they work the same for the emulation and for an
Ultimate device playing (the emulation always runs, §7.1). They animate only while their panel is visible, at the capped rate (§5.1).

- **Register panel** (#285): one block per SID chip.
  - The 25 write registers `$D400`–`$D418` in hex, with a value that just changed
    highlighted.
  - Decoded per voice: frequency in Hz and as a note (by the tune's clock), pulse width,
    waveform, the gate, sync, ring and test bits, and ADSR.
  - Decoded for the chip: filter cutoff, resonance, routing and mode, and the volume.
  - The read-back registers (OSC3, ENV3) come from the emulation.
- **Per-voice visuals** (#169): a scope and a level meter for each voice.
  - A chip has **three voices**. The "fourth channel" is samples played through the
    volume register `$D418` (and other digi tricks); it gets its own scope when a tune
    uses it, detected from the write rate to `$D418`.
  - 2SID and 3SID tunes show three voices per chip, so up to nine.
  - The per-voice signal is the oscillator times the envelope, before the filter, from
    sidstate. The engines' filtered per-voice output isn't available without patching
    reSIDfp. **[OPEN]** whether that is close enough, by eye.
- **Combined output** (#286): an oscilloscope and a spectrum analyser of the final mix.
  - The audio is read after the output stage through a lock-free tap ring; nothing is
    allocated or locked on the audio thread.
  - Spectrum: an FFT of 2048 samples with a log frequency axis. Our own small radix-2
    FFT, no new dependency (about 100 lines; size to be measured).
  - Per-voice spectra reuse it once #169 has per-voice signals.
- **Note history**, an idea only (no task): a scrolling SIDdump-style table, one row per
  frame and one column per voice (note, waveform, ADSR), as Phosphor's "tracker view"
  has. It is decoded from the register writes, not from a real tracker's pattern data,
  so it shows what the chip was told, not the composer's patterns.

## 6. Milestones (proposed)

1. **Skeleton** (**built**, 2026-09): CMake, SDL3 + ImGui window, libsidplayfp plays a
   file from the command line/drag and drop, audio via miniaudio. Both engines (reSIDfp
   and classic reSID) with an A/B switch to pick the default. The default is reSIDfp,
   picked by listening to the A/B set (2026-10-05, §2.4).
2. **HVSC library** (**built**, 2026-09-28): scan, index, browser, song lengths, STIL,
   search. Also the settings store (#133), C64 ROMs (#192), song ends with silence
   detection and play forever (#154, planned for M3), and forward seeks by fast-forward
   (#196, planned for M3). 53 commits on `main` (`c4055f7`…`ac3ada5`), the last 20 from a
   review pass of 42 findings; of those, only the binary size is left to the user (§2.5).
   - Awaiting a hand test (TimeOnTrack `verifying`): #133 settings, #192 ROMs, #146
     Browser, #147 Search, #148 Tune Info, and #154 song ends and #196 seeks (by ear).
     Done: #141. #136, #137 and #138 are merged but still marked `doing`.
   - Not built: SIDId player routines (#142) and the filters that need M4/M5 data (#209).
   - After M2 (`7757726`…`96f5a3e`): the File > Open regression (#207) is fixed, and a
     subtune from the file name (`Tune.N.sid`, #208) is built (§5). Both passed a scripted
     review on 2026-09-28 and await a hand test (`verifying`).
   - Found during M2, no tasks yet: add to playlist from the Browser (M3); type-ahead in
     the Browser; selecting the file in Linux's file manager (FileManager1 over D-Bus);
     Show in Browser for folders and from search results; refreshing the library by
     watching the file system (FSEvents, inotify, ReadDirectoryChangesW); a one-time bump
     of a saved 1100×720 window to 1280×800; more height for the Engine panel, or fewer
     rows; Now Playing's empty hint mentioning the Browser and Search; tenths for lengths
     under 10 s; faster fast-forward (reSIDfp resample runs at about 20×, so a 3-minute
     seek takes about 9 s; switching sampling during a fast-forward would lose exact
     frames, an idea only).
3. **Playlists**: model, UI, persistence, auto-advance.
   - Built (2026-10-03 to 10-05, §4.4, §5.2): Liked Songs (#214); the playlist model,
     `playlist.json` and play order (#149); the Playlist panel with drag and drop,
     multi-select keys and STIL subtune names (#152, #216); the play modes (#153); Tune
     Info absorbing Now Playing, and dropped files going to the playlist (#215).
   - The top bar (#190, 2026-10-05, §5): the transport, the modes, an LCD-like display of
     what plays and a seek bar replace the Transport panel. Refined after the hand test
     (#219, 2026-10-06), with the three-column layout and the side buttons; the playlist
     filter (#220), its playing mark (#221), and Tune Info following the selection (#222).
   - Several playlists (#235-#237, 2026-10-06, §4.4): files in playlists/, tabs, the
     Browser's Playlists folder, Liked Songs as a playlist, Add to menus, copying and
     moving between playlists.
   - M3U import and export (#155, #317, 2026-10-10, §4.4): File > Import Playlist…, dropped
     `.m3u` files, and Export Playlist in the File menu and the playlists' menus.
   - M3U files carry an entry's MD5 and its own length in `#FLIPSID:` lines (#322,
     2026-10-10, §4.4 "One playlist format or two"); the embedded profiles with #159.
   - Not built: "Add Files…" in a file dialog; folders
     dropped from outside the collection are read on the UI thread.
4. **Profiles**: profile editor, chip auto-detection, per-tune and per-entry assignments.
   - Built: the profile model and `profiles.json` (#144, 2026-09-29), and the resolution
     with the Engine panel as the profile editor (#150, 2026-10-03), §4.2; what plays in
     the status bar (#210).
   - Built 2026-10-10 (§4.4 "Overrides"): a chip or a profile per playlist entry and
     per tune everywhere, from the right-click menus (#158), with the `*` marks, the
     tooltips, Tune Info's Overrides section and Reset Override (#321).
   - Next: live overrides (#211), the editor's A/B preview and gain (#156), portable profiles
     in playlists (#159). §4.4 "Overrides".
5. **User song lengths**: overlay, editor. Built 2026-10-10: a length per playlist entry
   (#320, §4.4 "Overrides") and the overlay with its right-click menus (#143, §4.3).
   Next: the rest of the editor (#157).
6. **Polish**: theme, platform integration, packaging (DMG, zip/installer, AppImage).
   - Transport (#257): hold to fast-forward (1–5× playback while held, back to 1× on
     release), a seek-time display, and ±5 s jumps from the keyboard.
   - Media keys and the system's now-playing (#162) are a "maybe" (2026-10-07).
   - Planned (2026-10-06, from the user): themes with user-selectable colours and fonts
     (#217, after #139's own theme; specified 2026-10-08 in §5.8 with the editor #273
     and the built-in themes #274), and zooming the whole UI with Cmd/Ctrl+=, −, 0 and
     View menu items, as editors and browsers do (#218; it scales what the display's
     content scale scales). For weak or ageing eyesight (user request 2026-10-25): the
     zoom is a setting too (Settings ▸ Display), and the content scale is to be checked
     by hand on Windows and Linux (#218); a high-contrast theme is #403.
   - App icon (#213, 2026-10-03, §5); a build touches the bundle so Finder and the Dock
     refresh it.
   - Fixed (#212, 2026-10-03): on macOS flipSID started behind other apps and last in
     Cmd+Tab when launched as the bundle's executable (a terminal, `scripts/run.sh`).
     Since macOS 14 SDL3 leaves activation to the launcher (SDL issue 10340), which
     Finder and `open` do and a shell doesn't. `SDL_RaiseWindow()` right after
     `SDL_ShowWindow()` activates the app (SDL's `activateIgnoringOtherApps`), so no
     Objective-C is needed. Checked with System Events' frontmost process: iTerm2
     before, flipSID after, both launched directly and with `open`.
7. **Ultimate output**: play the current tune on a 1541 Ultimate-II+ / Ultimate 64 (§7.1).

## 7. Hardware integration (post-v1, designed for now)

### 7.1 Ultimate devices as an output target

Two use cases, both driven by the normal playlist:

1. **Play**: the playlist plays on the real C64 automatically, with song lengths and play
   modes handled by the host, as if it were the emulated output.
2. **Record**: the same automation plus recording the real SID audio (§8, "Record from a
   real C64").

The 1541 Ultimate-II+ and Ultimate 64 / C64 Ultimate play SIDs on real hardware when
commanded over the network: the HTTP REST API (`/v1/runners:sidplay`) or, on older
firmware, the TCP command socket on port 64. As an output target, the player:

- uploads or starts the tune and selects the subtune;
- keeps the playlist, song length and mode logic on the host (it times the tune on the
  host clock and sends the next tune when it ends);
- is selected in the **Output tab**, not through profiles (see "Ultimate output" below).
  Profiles can later hold optional Ultimate settings (UltiSID filter profile, SID
  socket/chip selection) that are used only when the output is an Ultimate (#189).

**Ultimate output** (user spec, 2026-10-08; #266, #267, #151, #265, #268):

- **Devices**: any number, each with a name, a host (IP or DNS name), an optional
  password, a start delay, (U64 class) a maximum level and fade options, what to do
  on quit (stop and reset, or keep playing), and two optional checks (#268, #270). The password is stored in the
  settings file with user-only permissions, masked in the UI and never logged (user
  decision 2026-10-08; it travels in clear HTTP anyway). On every connect `GET /v1/info`
  refreshes the cached firmware, product and class (cartridge or machine), since the box
  behind an address can change. Commodore's C64 Ultimate counts as a machine; its API
  is unverified until one is tested. The connect check also reads the SID chips: on a
  U64 the detected socket chips (6581, 8580, FPGASID, ARMSID, …) and their settings; a
  cartridge can't report the C64's own SID.
- **Timing** (user decision 2026-10-08): while a U64-class device is active, flipSID
  forces `System Mode` PAL and `Turbo Control` Off (in memory, restored on deactivate).
  A cartridge's C64 can't be changed; flipSID reads `$02A6` once and warns if it's NTSC.
  Per-tune PAL/NTSC is #269.
- **Someone used the C64** (#270, optional, off by default for now): before a song change
  flipSID checks for an open menu, a newly mounted disk or changed player memory, and
  drops the device to inactive if so.
- **Output tab**: one or several devices marked active, and a "Local audio output"
  switch. Off mutes flipSID's audio to the OS only: the emulation always runs, for the
  clock, the visuals and the fades. USB SID devices are planned as entries in the same
  list (§7.3; user decision, 2026-10-10).
- **Starting a tune** (play, next, previous, subtune, automatic next): `runners:sidplay`
  with `songnr` to all active devices in parallel. It resets the machine itself (its
  player cartridge) and answers after loading, so there's no separate reset. flipSID
  waits for each 200 (or a timeout), then each device's start delay (defaults measured
  in #145), then starts the emulation. **Known issue** (user report 2026-10-25, #387):
  the offset between the emulation and a device differs from run to run, enough to hear
  them out of sync; where the spread comes from (the 200's timing, the player's start
  on the C64) is still to be measured. Only the newest request counts when the user
  clicks quickly. A failing device shows an error and the rest keep playing. Tunes a
  device can't play (the last-page bug on firmware without PR #960, or too big) are
  skipped everywhere, the emulation too (user decision 2026-10-08, #279): only while
  such a device is active, so every output plays the same. In a playlist it goes on like
  the Next button (by the shuffle order, past Repeat One, wrapping with Repeat All) and
  past the same tune's other subtune entries; a full round of skips, the end of the
  playlist, "stop after the entry" or a tune from the library stops instead. The status
  bar says which tune and why for 30 s, e.g. `Skipped "Pandora" by Rob Hubbard: U64
  Elite's firmware 3.15a crashes on tunes that reach $FF00 (an Ultimate bug)`.
- **Turned on mid-tune** (2026-10-08): the devices can only start a subtune from its
  beginning, so a device turned on while a tune plays (or a resume after a pause) starts
  the subtune again in the emulation too, and both start together **[PROPOSED]**. A tune
  that fails to load leaves what plays alone, on the devices too.
- **Waiting and failures** (user request 2026-10-09, #283): a wait over 200 ms shows in
  the status bar, counting up by tenths: `Connecting to U64 Elite... 0.4s` (all the
  devices still waited for, "A and B"). A device that fails shows for 30 s, e.g. `Not
  playing on U64 Elite: no answer from 192.168.1.64:80 within 3000 ms`, and so does one
  that's still silent at the hold limit. Two settings for all devices (Settings →
  Ultimate devices): **Connect timeout** (reaching a device, 0.5–30 s, default 3 s) and
  **Request timeout** (no progress once connected, 1–60 s, default 15 s). The hold
  limit is both together, at least 15 s.
- **Background windows** (2026-10-08): the waits for the devices wake the event loop
  even when flipSID's window is covered or minimized. Before, a send could wait 1–14 s
  for the next event.
- **Stop**: `machine:reset`. **Pause**: disabled while any device is active
  **[PROPOSED]** (2026-10-08). On a cartridge the real SID keeps droning and `$D418`
  can't be restored (user decision); on a U64 a clean pause needs Vol Master OFF, a
  mixer change that is postponed with the fades. **Seek** (bar, ±5 s,
  go-to): disabled while any device is active (user decision 2026-10-08).
- **Fades** (machine class, #265, **postponed** with #271, user decision 2026-10-08):
  fade-in sets Vol Master to OFF, starts the tune and raises it to the device's maximum
  level (0 dB can clip, so it's set per device); fade-out lowers it to −42 dB and then OFF, and the
  emulation keeps playing until it ends. Any mixer change also replaces the SID player's
  per-tune mix with the stored one (from the source), which may move a mono tune's
  panning. **[OPEN]**
- **The U64's sound** (2026-10-08): on the user's U64 Elite tunes sounded garbled or
  distorted on the FPGASID (one FPGASID with a custom adapter to socket 2, which the
  firmware reports as "FPGASID Dukestah"), less so at −6 dB. Causes not yet separated:
  level and clipping, the U64's digitise-mix-convert path (the socket SIDs are
  digitised, mixed and converted back), the analog output stage, the adapter or loose
  sockets. The user is unsure the U64 suits the party setup; the real C64 with a
  1541 Ultimate-II+ stays the deploy target. Tests in #271. **[OPEN]**
- **Threads**: every device call runs on a background worker, never on the UI, audio or
  render thread, and can be cancelled, so a slow or dead device never blocks the UI or
  playback (user requirement 2026-10-08). Results come back to the UI as messages.
- **HTTP**: our own small HTTP/1.1 client over sockets (#266), plain HTTP only.
  **[PROPOSED]**

**Built** (2026-10-08, #266, #267, #151; awaiting the user's hand test):
- `src/ultimate` (`flipsid::ultimate`): `http` (the client: timeouts, cancelling from
  another thread, chunked bodies, multipart, a 16 MB cap; Windows uses `select()` because
  `WSAPoll` misses failed connects on older Windows 10), `device_info` (`/v1/info`,
  product class, firmware compare, config values), `sid_image` (the PSID/RSID header and
  the last-page rule), `device_api` (the REST calls) and `ultimate_service` (a worker
  thread per device, latest request wins). Tests use a loopback fake server and a fake
  device; none touch the network.
- Settings: `output.localOutput`, `ultimate.connectTimeoutMs`, `ultimate.requestTimeoutMs` and `ultimate.devices[]` (§4.5); the file becomes
  owner-only (0600) on POSIX when a device has a password.
- The app (`apps/flipsid/app_ultimate.cpp`): a new tune or subtune in the player's
  snapshot (any cause, the player's own move to the next subtune included) goes to the
  active devices; the emulation waits paused until every device has answered and its
  start delay has passed (at most both timeouts together, at least 15 s); a stop resets them; quitting resets the devices
  set to Reset (at most 2 s in all). Pause and seek are off while a device is active.
  The Output panel lists the devices (switch, state, errors, warnings, Edit, Test,
  Remove, Add) and has "Play through this computer". Debug action `output` shows it.
- Tested live on the U64 Elite (2026-10-08): the info check, play, next subtune (×2),
  stop, play after stop, the player's own subtune advances, and quit with reset (the IRQ
  vector back at `$EA31`). The U64 took each tune in 450–550 ms over Wi-Fi, so the start
  delay defaults to 0 ms.
- Choices made while building: `X-Password` is sent on every request, empty without a
  password, because 3.12–3.14e crash on a missing header when a password is set
  (ultimate-rest-api.md). A device set to "Keep playing" on quit keeps flipSID's PAL and
  speed settings until the user resets it, since changing the clock under a playing tune
  is audible **[PROPOSED]**. Every play sends `songnr`, the subtune the player moved to.
- **On quit and on disconnect** (user decision 2026-10-08, #278, #280): each device has
  both, each **Ask** (the default), **Stop** (reset the machine) or **Keep playing**. A
  disconnect is flipSID letting go of the device: its checkbox turned off, a new address
  saved, or the device removed. Only a device that may be playing what flipSID sent (a
  tune went out and no reset since) is stopped or asked about; an idle one is left
  alone. Ask shows one question for all the devices concerned, with Stop it, Keep
  playing and Cancel (Don't quit) and a "Remember this choice" checkbox (saves the answer
  as those devices' On quit or On disconnect), and brings a minimized window back to
  ask. A quit by
  SIGINT/SIGTERM can't ask, so Ask stops there **[PROPOSED]**. Keep playing leaves the
  machine's PAL and speed as flipSID set them, so the clock doesn't change under the
  tune; a power cycle restores them **[PROPOSED]**. After an address change the new box
  gets the current tune only on the next tune or subtune.
- **Two dialogs** (user request 2026-10-08, #277): a modal **connection** dialog (name,
  address, password) and a floating, dockable **device control** window for everything
  at runtime: start delay, on quit / disconnect, the optional checks, reset and
  disconnect actions, what the device is (product, firmware, SID chips), SID chip
  settings (#276) and later the mixer (#265).
- **FPGASID settings** (#276, read on the U64 Elite 2026-10-08): the API reads and sets
  every FPGASID menu item (per SID: type, filter mode, 6581 filter bias −8…+7, DigiFix
  −128…+127, DAC, mixed waveforms, register delay, enabled voices; chip-wide: Mono or
  Stereo, output mode, LEDs) but no filter curves. The SID player's autoconfig
  overwrites the chip's mode register on each start, so flipSID would have to re-apply
  them after `runners:sidplay` (not verified by ear) **[OPEN]**.
- **The whole SID setup, shown and perhaps set** (#340, user request 2026-10-12)
  **[OPEN]**: one view in the device control window of every SID source (socket 1 and
  2, UltiSID 1 and 2): what it is, enabled or not, its address, model and mixer level.
  - Beyond #275 (detected socket chips) and #276 (FPGASID): the UltiSIDs' own settings,
    the socket settings a real 6581 or 8580 uses, and SID addressing as one table.
    Their item names and ranges aren't inventoried yet.
  - On the 1541 Ultimate-II+ too, which starts with an inventory: nothing was run on a
    cartridge yet.
  - Read-only first, editing second. Changes stay in memory, as everywhere here.

The REST API is inventoried in [ultimate-rest-api.md](ultimate-rest-api.md) (2026-10-07):
every call in firmware 3.15a, the version it appeared in, and which are Ultimate 64 only.
It was checked against the source and an Ultimate 64 Elite; nothing was run on a
cartridge yet.

- **Firmware** (user decision, 2026-10-07): develop against **3.15a**, the latest
  release. Older firmware still works, with a warning. `GET /v1/info` gives
  `firmware_version` (3.12+); 3.11 answers a bare 404.
- **Deploy target**: a real C64 with a 1541 Ultimate-II+. The cartridge has no
  `machine:input` (no remote keys, so none of the player's own keys), no `streams` and no
  `poweroff`. Playing, subtunes (`songnr`), reset, pause by DMA, the menu button and
  memory reads all work on both (from the source).
- **Device type**: `GET /v1/info` → `product` names it (`Ultimate II`, `Ultimate II+`,
  `Ultimate II+L`, `Ultimate 64`, `Ultimate 64 Elite`, `Ultimate 64-II`; a Commodore
  build reportedly says `C64 Ultimate (MK1)` / `C64 Ultimate`). Only the U64 class sends
  `core_version`, which tells a machine from a cartridge when the name is unknown.
- **Volume and fades** (#265, tested on the U64 Elite 2026-10-08): `Vol Master` in the
  "Audio Mixer" config (3.15+) sets the analog output volume over REST, in memory only;
  1 dB steps every ~180 ms made a smooth fade. flipSID's volume, mute, pause fade and
  song-end fade can drive it, restoring the user's value afterwards. A cartridge's mixer
  covers only its own audio jack (emulated SIDs), not the C64's real SID, so no fades
  there.
- **No UltiSIDs** (user preference, 2026-10-08: they don't sound good): the U64's SID
  player picks chips per tune, and uses the UltiSIDs only when "Allow Autoconfig uses
  UltiSid" is Yes (the default). flipSID reads that setting when it connects. If it's Yes,
  flipSID warns the user and offers to set it to No; the change is in memory only unless
  the user saves it in the Ultimate's menu (#151). Details: [ultimate-rest-api.md](ultimate-rest-api.md),
  "Volume and fades".
- **Check that it plays** (an option, off by default): `runners:sidplay` answers 200
  even when its player cartridge never starts (seen with a C64GS Kernal). The check reads
  the load address, the IRQ vector and optionally the player's screen over
  `machine:readmem`. These are heuristics: tunes that unpack themselves, set up their own
  interrupts or draw over the player's screen play fine and still fail, so a failed
  check is a warning only.
- **Firmware bug, tunes reaching the last page**: 3.15a puts its player inside tunes
  whose last byte is in `$FF00–$FFFE` (152 in HVSC; *This is Spedecore* crashes) and
  refuses those ending at `$FFFF` (7). Fixed upstream by PR #960 (merged 2026-10-05
  as `19cf8e1`), not released. The header shows which tunes are affected, so flipSID can warn before
  sending one to unfixed firmware **[PROPOSED]**. Details in
  [ultimate-rest-api.md](ultimate-rest-api.md).
- **Matching the real machine with emulation [PROPOSED]**: the screen read confirms the
  tune and subtune with a 1 s clock. For sample-accurate alignment, and to catch
  real-machine problems, cross-correlate the recorded C64 audio with flipSID's render.
  No task yet.

#### SIDFX (researched 2026-10-05, not tried on hardware)

SIDFX (Lotus Electronics, Denmark) holds two SIDs in one C64. Software can choose what
plays, per tune, through its documented API (the "SIDFX API" pack: *SIDFX Control
Registers* 2016-04-23, *SCI Commands* 2015-05-30 and the example `sidfx-api-code-0.05.txt`,
mirrored in github.com/MichaelTroelsen/SIDDetector-II under `docs/SIDFX API docs/`).

- **Talking to it**: a serial interface over $D41E (bit 7: sync) and $D41F (write bit 7:
  data out, MSB first; read bit 7: ready, bit 0: data in). Detect: 16 sync "nops", send
  `$80 $50 $4E $50` ("PNP"), expect `$45 $4C $12 $58` (the 2015 PDF says `$13`; all code
  checks `$12`). Wait more than 1.2 ms after a reset first: it detects its SIDs then.
- **Registers**, after "unhide" (`$C0 $45` and a sync; "hide" with `$C1 $44` before
  playing, since writes to $D41D–$D41F otherwise misbehave): $D41D reads SW2 (bits 7–6),
  SW1 (bits 5–4: centre = software control, left = SID1 forced, right = SID2 forced),
  stereo capable (bit 3: the address grabbers are fitted) and the mode (bits 2–0);
  writing bits 2–0 (upper bits 1s) sets the mode: mono auto, SID1, SID2, both, or stereo
  with SID2 at $D420, $D500 or $DE00. $D41E reads the SIDs' models (6581, 8580, none,
  unknown); a SwinSID may show as none or unknown.
- **Per tune**: yes, while SW1 is centred (otherwise the switch wins, and software can
  tell the user). The Ultimate's own SID player (`1541ultimate/software/6502/sidcrt/
  sidfx.asm`) does it: it picks the SID whose model the tune wants, or a stereo mode for
  2SID tunes. So playing through the Ultimate's player may already do it (not tried).
- **Persistence**: profiles saved by the configuration tool go to flash, picked by SW2 at
  power-on. Nothing documents an API command that saves, so a mode set by software is
  presumably live only until reset, with no flash wear (inferred, not verified).

#### USB SID devices

Host-driven SID hardware, the HardSID 4U first, is designed in **§7.3** (#261, #262),
which also has the comparison of device families that stood here. Unlike an Ultimate,
which plays the uploaded tune itself, such a device gets cycle-stamped register writes
from the host. Its entries share the Output tab's device list with the Ultimates.

#### Audio streamed back from a U64 (#290)

A future feature (user request 2026-10-10) **[PROPOSED]**:

- A U64-class device can send its audio to the host: `PUT /v1/streams/audio:start` with
  `ip[:port]` (UDP, default port 11001) and `:stop` (firmware 3.11+,
  [ultimate-rest-api.md](ultimate-rest-api.md)). Cartridges don't have the streams.
- flipSID receives it, absorbs network jitter in a short buffer, resamples to the output
  device's rate and plays it through core/output, so the real machine is heard on the
  computer's speakers. Per device: a "Listen on this computer" switch.
- While it plays, the emulation's own audio is muted (it still runs, for the clock and
  the visuals), or the two are A/B switched.
- Second use: lining the device up with the emulation by cross-correlation, which gives
  the start delay without a cable (the idea in ultimate-rest-api.md).
- **Not for recording**: that stays on an audio interface (§8), since the user doesn't
  trust the stream's quality. A wired network is expected; Wi-Fi drops packets.
- **A wired network is required, not just expected** (tested 2026-10-12, U64 Elite,
  3.15a, on Wi-Fi): `streams/audio:start` answers 500 "No Operational Network
  Interface" and sends nothing. The "Listen on this computer" switch has to say "plug
  in a network cable" for that answer. With a cable it is still untested
  ([ultimate-rest-api.md](ultimate-rest-api.md), "Streams on Wi-Fi don't start").
- To verify on the device: the packet format (unverified, from the Ultimate's
  documentation: a 2-byte sequence number and 192 stereo 16-bit samples per packet) and
  the sample rates (about 48 kHz, tied to the PAL or NTSC clock).

**Future: finding devices on the network** (#339, user idea 2026-10-12) **[OPEN]**

- A "Find devices" action that scans the computer's own subnet for Ultimates, so the
  address needn't be typed.
- **To investigate before anything is built**: how legal and how welcome such a scan is
  on a home network, a workplace network and public Wi-Fi (computer-misuse laws,
  acceptable-use policies, intrusion detection that blocks a scanning host); what
  comparable apps do; and whether the firmware announces itself (mDNS, SSDP or a
  broadcast answer; unverified), which would need no scan at all.
- If built: only on a click, never in the background; only the own private subnet,
  capped at a /24; a short-timeout call to the REST API's version on port 80; found
  devices are offered, not added. **[PROPOSED]**

### 7.3 USB SID devices: HardSID USB (#261, #262, #291–#316, #329, #333, #334, #304)

#### Scope and status

**What "HardSID" means here** (user decision, 2026-10-12): the **HardSID USB** family,
USB vendor id 0x6581, not the older ISA and PCI HardSID cards. Its three models:

| Model | USB product id | SIDs | In flipSID |
|---|---|---|---|
| HardSID 4U | 0x8580 | 4 | Plays (this section) |
| HardSID UPlay | 0x8581 | 2, one sounding at a time | Built blind, never run on a unit (#304, "The UPlay and the Uno as built") |
| HardSID Uno | 0x8582 | 1 | Built blind, never run on a unit (#304, as above) |

Where this document says "HardSID" or "the unit" without a model, it means the 4U, the
only one tested.

A **[PROPOSED]** design, planned on 2026-10-10 from source reading, one USB capture and
two reviews. What is marked "user decision, 2026-10-10" is decided.

**On the hardware since 2026-10-10** (the user's 4U; `docs/hardsid-bringup-log.md`, runs
0–11): checklist steps 1–6 and 8 passed, up to the first notes from sockets 1 and 2.
What the status words mean was measured and differs from the first assumption (the
protocol table below has it), and macOS needed a transport of its own ("USB transport
and per-platform setup"). Everything else is still a starting value: steps 7 and 9–24
weren't run.

Built so far (2026-10-10; unit-tested with a mocked USB layer): the libusb wrapper
(#291), the codec (#292), the transports and `HardSidDevice` (#298), the silence and
reset sequences (#293) and `tools/hardsid_probe` with `docs/hardsid-usb.md` (#261); the
stream (#295), the write tee (#296) and the player's side of both (#299, "The player's
side as built" below); the scheduler, `SidDevice` and the first socket plan (#308, "The
scheduler as built" below), tested against a simulated unit only; the settings group
(#294), the service, the HardSID provider and the app's lifecycle (#262, "The service as
built" below), tested with a fake provider and **not run on the hardware yet**; the
Output tab's rows, editor, Test buttons and health line (#309, "The Output tab as built"
below), tested without a window and run on the unit by debug actions (bring-up log, run
20); the transport (#310, "The transport as built" below): pause, resume, seek, subtune,
song end, engine switch and 2SID tunes, tested against the simulated unit and run on the
unit by debug actions with the speaker off (runs 21 and 22), so **nothing of it was
heard yet**; the pitch choice, the clock offset and its measurement in the editor (#311,
"Pitch and calibration as built" below), tested against the simulated unit and **not
run on the hardware yet**; the null audio device (#297, "The null audio device as
built" below), tested by doctest and by debug actions, with **no unit and no audio
device that really failed**; the failures (#312, "Failures as built" below): the notice
and the pause rule for a lost unit, the pick-up of a unit another program let go of,
sleep and wake, and the hold against App Nap, tested by doctest against the simulated
unit and a mocked transport, and **not run on the hardware, and never through a real
sleep**; the status bar's item and the "Play on" socket (#333), then "Play on" as
buttons on the row and the entry's defaults per kind of tune (#334, "Play on in the row
and the defaults as built" below), tested against the simulated unit and **not run on
the hardware**.
Not built: what the later tasks add.

Besides the Ultimate, which plays the uploaded tune itself (§7.1), SID hardware can be
driven by the host with cycle-stamped register writes:

| Device | Link | Here |
|---|---|---|
| HardSID 4U | USB, 4 sockets | **This section.** No vendor driver on macOS or Linux; libsidplayfp 3.0 dropped its builder. Probably second-hand only |
| HardSID UPlay, Uno | USB, 2 and 1 SIDs | The same family with other write and power commands. Built from the reference code (#304), untested |
| USBSID-Pico | USB, 1–2 SIDs | Active; libsidplayfp 3.x has a builder, but its driver is GPL-3.0-or-later. A driver of our own is p3 |
| exSID, SIDBlaster | USB (FTDI) | Smaller user bases; research only, p3 |
| Network SID Device (SID-Device, JSIDDevice) | TCP 6581 | Emulated SID servers (NetSID protocol); little value as an output, since flipSID emulates already |

- **In scope**: HardSID 4U output, macOS first; two SIDs at a time on one cabled pair of
  sockets to begin with, then 1–3 SIDs on all four; play, stop, pause, seek, subtune,
  song end; tempo and pitch correction; the Output tab; tests without hardware; a probe
  tool. UPlay and Uno since #304, built blind. **Not now (p3)**: native 1 MHz, other devices, several units at
  once, a per-profile socket, a `$D418` fade. Recording the 4U's audio has no task yet
  (Open questions).
- **Evidence**: the wire protocol has a **single origin**. Every implementation found
  descends from the vendor's client library (Sandor Téli's code: JSIDPlay2's `hardsid.js`
  port and its Java and Android ports), and one third-party USB capture of ACID64 driving
  a real 4U agrees with it. libsidplayfp 2.x and ACID64 call the closed vendor DLL. There
  is no independent second source, so the hardware list below has the last word.
- **Licence**: an independent implementation from protocol facts, not a translation (and
  not "clean-room": both sources were read). `hardsid.js` has no licence header and the
  vendor code's licence is unverified; ACID64 is GPL-3.0-or-later.
- **Decided earlier** (user direction, 2026-10-08): on Windows, WinUSB bound with Zadig,
  through libusb; no vendor `hardsid_usb.dll` (closed, and its licence doesn't fit the
  GPL). No helper server that users would have to install and run.
- **The user's unit** (user, 2026-10-10): sockets 1, 2 and 3 hold 6581s, socket 4 an
  8580. **Corrected by the user after the first notes (2026-10-10): the speaker is on
  the dry output jack of SIDs 1 and 2**, two 6581s, which were heard to beep; nothing is
  on the jack of SIDs 3 and 4, and the user moves the 3.5 mm plug to hear those (the
  8580 in socket 4 among them). Text below that says "sockets 3 and 4 are heard" was
  written before this and means the cabled pair.
  (The user's first message was read the other way round; this is their own
  clarification.) The speaker is stereo, but too small to tell left from right. The
  user's direction: start with two SIDs at a time and make it general a bit later.
- A new `docs/hardsid-usb.md` (#261) gets the protocol inventory with its evidence, the
  bring-up results and the setup notes for users.

#### Device model and the Output tab

A HardSID is **one kind of output device, in the same list as the Ultimates** (user
decision, 2026-10-10). The user adds any number and ticks the ones in use, so the
emulation, an Ultimate and a HardSID can be compared by toggling. There is no separate
settings switch and no separate "SID hardware" section.

- **The list**: the Output tab's "Ultimate devices" section becomes "Output devices".
  A row keeps today's shape (`drawUltimateDevices()` in `src/ui/player_panels.cpp`):
  checkbox, name, state, facts line, message, warnings, Edit, Test, Remove. A HardSID's
  facts read e.g. `HardSID 4U, USB 1-2, sockets 6581 6581 6581 8580`; while it plays a
  health line follows (queue ms, late writes, overflows, underruns). "Add device..."
  asks for the kind. Ultimates come first, then USB devices, each in the order added.
  The row's Test opens the unit and reads its status, with no sound, like the
  Ultimate's ("Doesn't touch what it plays").
- **The editor** (a modal, like the Ultimate's): name; the chip in each socket (6581,
  8580, not used) with a Test button that plays a 1 s tone there; "Correct pitch for the
  1 MHz clock"; the clock offset in ppm; and, with the general socket plan (below),
  "Play on": Auto, by chip model, or one fixed socket.
  - The editor works on a copy, as the Ultimate's does, and a new entry has no id (and
    perhaps no service yet) until it is added. So the socket Test buttons work only on
    a saved entry: they are off in the Add dialog, and while the unit plays.
  - No port field in the first version: `port` is written `""`, and the facts line
    shows where the unit was found.
- **Settings**: `usbSid.devices[]` beside `ultimate.devices[]` (§4.5), merged by `id`
  with the same code (`mergeUnknownDeviceMembers()` in `settings.cpp`, today hard-coded
  to the Ultimates, gets a group parameter). The group is always written, even empty,
  so a removed entry stays removed. `ultimate.devices` keeps its name, so built
  versions' files load.
- **Starting up**: the USB host (IOKit on macOS, libusb elsewhere) is initialised, the
  service thread started and the 256 KB
  stream allocated only once a HardSID entry exists (from the settings at startup, or
  when the first is added); all three go with the last entry. From then on the write tee
  is in every session, so ticking an entry mid-tune is `Begin` + snapshot at the audible
  position, with no restart. Adding the *first* entry while a tune plays recreates the
  session once (about 1/20 of the elapsed time under a hold, §3). (As built: the tee
  comes with the first entry, the service, host and stream with the first tick or Test:
  "The transport as built".)
- An entry that isn't ticked only watches for its unit. The interface is claimed while
  the entry is ticked, and for the length of a Test (the row's or a socket's), so
  another program can use the unit meanwhile.
- **States**, shown like `ultimate::DeviceState`'s: Inactive, Not connected, Opening,
  Ready, Playing, In use (another program has it), Failed (the message says why).
- **With an Ultimate active too**, the Ultimate's rules win: pause and seek are off; a
  tune start waits for the Ultimates with the emulation paused, so the HardSID is silent
  and starts with the emulation; tunes an Ultimate can't play are skipped on every
  output (§7.1). The two then run on their own clocks and drift apart.
- **"Play through this computer"** keeps its meaning. On, the emulation is heard too,
  with the hardware 30 ms (P, below) behind it.
- **Playing without the emulated sound** (#447, found 2026-11-06) **[PROPOSED]**: off,
  the render thread still runs the selected SID engine and the null device throws its
  sound away, though the unit needs only the emulated C64's writes. A silent sidbuilder
  behind the write tee while the computer's sound is off would cut the render thread's
  cost to the C64's (the engines cost 3-16 % of a core here, §2.1) and make the HardSID's
  timing independent of the engine chosen. **[OPEN]** what a switch of "Play through
  this computer" mid-tune does: recreate the session at the heard position, as an engine
  switch does, or keep a silent session and fast-forward a real one.
- **HardSID on Windows without libusb** (#449, p3) **[PROPOSED]**: WinUSB directly
  (overlapped `WinUsb_WritePipe` / `WinUsb_ReadPipe` waited on by the service thread),
  like the IOKit path on macOS since #463 (its tick had leaned on a libdispatch worker's
  timer until then): no helper thread whose priority we don't own, and a smaller binary. The alternative to #448's raise; discuss before starting.
- **Pause and seek** work on a HardSID (since #310; checklist step 17 verifies them by
  ear). The gate that turns them off is the Ultimates' alone again:
  `App::ultimateActive()` (`apps/flipsid/app_ultimate.cpp`), which gates the commands in
  `app.cpp` and feeds `externalPlayback_` (`src/ui/main_window.cpp`).
- **Texts that name both kinds**: the "Play through this computer" tooltip and the
  empty list's text, both in `player_panels.cpp`. The pause and seek tooltips in
  `src/ui/top_bar.cpp` name the Ultimate only, since #310.
- **Volume and Mute** don't reach the hardware; the tooltips say so. Voice mutes (#258)
  and "filter off" do: libsidplayfp masks those writes before the tee sees them.
- **One unit at a time in the first version**: the service drives the first ticked
  entry whose unit is present, and the other ticked entries say so. Several at once is
  #315. **How several units share the tunes** (user decision, 2026-10-26): each tune
  plays on a named SID chosen for it, on whichever unit that SID is fitted in; see
  "Named SIDs, per-tune choices and several units (#315): design" below. All of them
  playing at once is #413, later.
- **Telling two units apart**: the 4U has no USB serial string, so an entry can only
  name a USB port location (a bus and port path such as `0-1.2`, as `probe list` prints
  it). An empty `port` takes the first
  unit found; a unit moved to another port looks like a new one. **[OPEN]**
- **Hubs and direct connection both work** (user decision, 2026-10-10): the unit may sit
  on a hub or on a port of the computer. The user's own unit is on a USB-C hub (seen
  2026-10-10: full speed, location 0x00120000 under a "USB2.1 Hub"). Nothing in the
  design depends on the topology, but a full-speed device behind a high-speed hub goes
  through the hub's transaction translator, so transfer timing may differ: the bring-up
  measures both (step 24).
- **Known-good reference** (reported by the unit's owner, 2026-10-10; not seen by us):
  this unit, which is on loan, plays as it should with ACID64 on Windows 11 through the
  WinUSB driver and a USB 2 hub. So a hub is not expected to be a problem, WinUSB is a
  working route on Windows 11, and the chips, jumpers and capacitors are in a working
  state. It is also the sound to compare ours against.
- **One unit as several entries** (say "4U 6581" with only socket 3 set and "4U 8580"
  with only socket 4): allowed in the first version **[PROPOSED]**. It needs nothing
  new: two entries with an empty `port` find the same unit, each has its own socket
  table, and ticking one at a time switches between them mid-tune (`Begin` + snapshot),
  which compares the chips on any tune. With both ticked, the first drives the unit and
  the other says so. Driving one unit from two ticked entries at once (a tune mirrored
  onto two sockets) is p3. **[OPEN]**
- **Other ways to compare chips**: "Compare with" a profile of the other model moves
  the tune to the other socket; "Play on" picks among chips of one model (the user's
  three 6581s).
- Debug actions (debug builds only): `usbsid:on`, `usbsid:off`, `usbsid:test:<n>`; since
  #309 also `usbsid:check`, `usbsid:new` and `usbsid:edit`; since #310 `seek:<ms>` and
  `subtune:<n>`, for any output; since #311 `usbsid:pitch:raw`, `usbsid:pitch:corrected`,
  `usbsid:ppm:<n>`, `usbsid:measure[:<seconds>]`, `usbsid:cancel` and `usbsid:use`; since
  #312 `usbsid:sleep`, `usbsid:wake` and `usbsid:awake`.

#### Modules and data flow

Dependencies: `core/engines` (the tee) ← `core/player` → `core/sidout` ← `hardsid` →
IOKit (macOS) or `ext::libusb` (Linux, Windows). No libsidplayfp or USB type enters
`core/sidout`.

| Module | Contents | Links |
|---|---|---|
| `src/core/engines` (touched) | Object library `flipsid_engines_tee`: `WriteTeeBuilder`, `WriteTeeEmu`, `sid_write_sink.h` | `ext::sidplayfp`, privately `ext::sidplayfp_internal`, like `flipsid_engines_resid` |
| `src/core/sidout` (new, `flipsid::sidout`) | `SidRecord`, `SidStream`, `SidStreamWriter`, `SidClock`, `Scheduler`, `SidOutService`, `SidDevice`, `DeviceProvider`, `ClockAdapter`, the silence and reset sequences, `planSockets()` | common (since the stream, #295), log, Threads |
| `src/hardsid` (new, `flipsid::hardsid`) | `protocol` (codec, status parser), `UsbTransport` with `transport_iokit.cpp` (macOS) and `transport_libusb.cpp` (elsewhere; the only file that includes `libusb.h`), `HardSidDevice`, the provider | sidout; privately IOKit and CoreFoundation on macOS, `ext::libusb` elsewhere |
| `src/core/player` (touched) | Stream attach and detach, markers, the published SID clock | + `flipsid::sidout` |
| `src/core/output` (touched) | A null-device open path in `AudioOutput` | |
| `apps/flipsid/app_sid_out.cpp` (new) | Lifecycle and view glue, shaped like `app_ultimate.cpp` | |
| `src/platform` (new with #312, `flipsid::platform`) | `SystemPower` (sleep and wake notices) and `ActivityHold` (against App Nap and idle sleep): macOS, stubs elsewhere; `SingleInstance` (#475, §5): a Unix socket or a named pipe | privately IOKit, CoreFoundation and Foundation on macOS |
| `tools/hardsid_probe/` (new) | The bring-up CLI over `flipsid::hardsid`, built with the tests | hardsid |

The USB transport stays inside `hardsid`: it has no second user.

| Thread | New work | Rule |
|---|---|---|
| Render | The tee pushes records; markers; publishes the SID clock | Wait-free: no allocation, lock, I/O or log |
| Worker | Sets `SessionParams::sidTee` (the session owns its sink); asks for the reset when a subtune will start | No device calls |
| SID-out service (new, one) | `Scheduler::tick()`, all USB I/O, open and close, hotplug | Priority raised like the render thread's (§3). A 2 ms tick while a stream runs; otherwise blocked in the USB host's hotplug wait |
| UI | Status copies, configuration, notices | Never touches the device |

Flow: tune write → `sidemu::writeReg` (mutes, filter off) → `WriteTeeEmu::write` →
`SidStream` ring → `Scheduler` (running gate, release rule, `ClockAdapter`, socket map,
write spacing) → `HardSidDevice::submit` (512-byte packages) → bulk OUT 0x02; the status
comes back on bulk IN 0x81. The same records can later feed core/sidstate (#167).

`SidDevice` is the boundary between `core/sidout` and a driver: `open`, `close`,
`submit(ops)`, `flush`, `abort` and `position` (executed device cycles, good to one
package), each bounded by a timeout and called on the service thread only. A `DeviceOp`
is `{delay, socket, reg, value}` in device cycles. `Scheduler` is pure logic with the
time passed in; `SidOutService` is the thread around it, shaped like `UltimateService`.
`HardSidDevice` has these calls already (#298), as a concrete class over `UsbTransport`.
The interface is built (#308, `sid_device.h`): besides the six calls it has `poll` (a
status read), `sentCycles`, `statusSerial`, `queueEmpty`, `stalledUs`, `abortTookUs`,
`ready` and `socketCount`. `HardSidDevice` stays concrete for the probe;
`hardsid::HardSidOutput` (`hardsid/sid_device.h`) is the thin adapter the scheduler gets.
`DeviceResult` and `SubmitResult` moved to `core/sidout`, and `hardsid` aliases them.

#### The write tee

A `WriteTeeBuilder` wraps whichever builder the factory made, so reSIDfp (upstream
code), reSID and Lankila all work, and the emulation keeps running for the clock, the
visuals, register reads and local audio. From the headers; not built.

```cpp
// flipsid/engines/sid_write_sink.h: no libsidplayfp types
class SidWriteSink {              // called on the thread that owns the session; wait-free
public:
    virtual void onWrite(unsigned chip, std::int64_t cycle, std::uint8_t reg,
                         std::uint8_t value) noexcept = 0;
protected:
    ~SidWriteSink() = default;
};
std::unique_ptr<sidbuilder> wrapWithWriteTee(std::unique_ptr<sidbuilder> inner, SidWriteSink&);
sidbuilder& innerBuilder(sidbuilder& maybeTee) noexcept;
bool teeHealthy(const sidbuilder& tee) noexcept;
bool teeShadow(const sidbuilder& tee, unsigned chip, std::span<std::uint8_t, 25> out) noexcept;
```

| Part | Rule |
|---|---|
| Chip index | `usedDevices()` at `create()`, as `ReSIDBuilder` does |
| Inner chip | Taken in `model()` with the real model, through the inner builder's public `lock()`, so reSIDfp builds its tables once. `model()` can't report a failure, so `Session::create()` checks `teeHealthy()` after the load. (Taking it in `lock()` with a placeholder model is simpler but builds the tables twice; the test times both) |
| `write()` | Stamps the write with `getTime(EVENT_CLOCK_PHI1)`, updates a 25-byte shadow, calls the sink for registers up to `$18` while the session is live, then pokes the inner chip. `sidemu::writeReg` has already masked the data |
| `read()` | Peeks the inner chip, so OSC3 and ENV3 come from the emulation |
| Every inner access (write, read, clock) | Carries `bufferpos` in and out: the inner chip's own `write()` and `read()` clock it, and libsidplayfp resets only the outer one |
| `sampling()` | Forwards, then takes the inner chip's buffer |
| `reset(volume)` | Resets the inner chip, clears the shadow and sets its `$18` to the volume, which libsidplayfp sets inside the chip, past `write()` |
| `unlock()`, destructor | Hand the inner chip back through the inner builder: `sidbuilder::remove()` deletes chips without unlocking them |
| `applyAfterLoad()` | Gets the `innerBuilder()` from `Session::create()`; its `dynamic_cast<ReSIDfpBuilder*>` would miss the tee |
| Live | The render thread's current session only. Nothing is forwarded from the power-on run, a fast-forward (the same session, on the worker thread) or the incoming session of a crossfade |

Without a USB SID entry there is no tee and the render path is as today. With it the
output must stay bit-identical; a test gates the player work.

#### Stream and markers

```cpp
enum class RecordKind : std::uint8_t { Write, Clock, Begin, Snapshot, Sync, End, Stop };
struct SidRecord { std::uint64_t cycle; RecordKind kind; std::uint8_t chip, reg, value; std::uint32_t arg; }; // 16 B
struct StreamFormat { std::uint32_t clockMilliHz; std::uint8_t chips; std::array<SidModel, 3> models; };
struct SidClock { std::uint32_t epoch; bool running; std::uint64_t cycle; std::int64_t hostNs; };
```

Built (#295, `sid_stream.h`). `SidModel` (unknown, 6581, 8580) is the module's own type:
`ChipModel` lives in core/engines, which `core/sidout` doesn't see. The player maps one
to the other, and adapts the tee's `SidWriteSink` to `SidStreamWriter::write()` (#299):
the sink's cycle is the engine's, and only the player knows the cycle at frame 0.

**The models are the header's, per SID** (2026-10-11, found with Lft's
`Machine_Yearning_2SID`, a 6581 + 8580 tune that played on two 6581s). The emulation
plays every SID of a tune on its profile's one model, so the engine's models can't be
used. `Session` takes each SID's model from the header; a SID whose header has none
gets the engine's. When the chip is overridden for the tune (SID 1 is not what the
header says), every SID is the override's model, as in the emulation.

| Kind | `cycle` | `chip` | `reg` | `value` | `arg` |
|---|---|---|---|---|---|
| `Write` | of the write | 0–2 | `$00`–`$18` | data | epoch |
| `Clock` | rendered up to | | | | epoch |
| `Begin`, `Sync` | of the snapshot | chips (1–3) | models, 2 bits a chip, chip 0 lowest | | epoch |
| `Snapshot` | as its marker's | 0–2 | `$00`–`$18` | data | the format's `clockMilliHz` |
| `End` | the end | | | | epoch |
| `Stop` | | | | | epoch |

- **The packing** **[PROPOSED]**: the epoch is in every record the scheduler acts on by
  itself. A format needs 40 bits and a marker's own record has 24 beside the epoch, so
  the clock rides in the `arg` of the `Snapshot` records, which mean nothing away from
  their marker. Hence a marker has at least one chip. `readMarker()` unpacks one into
  `{kind, epoch, cycle, format, registers}`.
- **A marker goes in whole or not at all** (1 + 25 a chip: 26, 51 or 76 records), so
  the scheduler can wait for a marker's tail without a timeout.
- **Epoch 0** is "no `Begin` yet". `begin()` raises the epoch even when its marker finds
  no room, and stays owed; the retry is another epoch. So the scheduler can meet
  records, or a `Sync`, of an epoch whose `Begin` it never got: it drops such records
  and takes such a `Sync` as a `Begin`.

- **Absolute 64-bit cycles**, so a dropped record can't shift the timeline. Stream cycle
  = scheduler cycle − the cycle at frame 0, taken at the end of `Session::create()`: an
  exact integer, the same for every engine.
- **Ring**: `SpscQueue<SidRecord, 16384>` (262,144 B), render thread to service thread:
  a 150 ms burst at 64,000 writes/s (the worst write rate is unverified). The scheduler
  drains it into its own bounded backlog (65,536 records); `SpscQueue` has no peek.
- **A full ring** blocks nothing. Writes are refused while fewer than 128 slots are free,
  so a marker (up to 76 records with its snapshot) always fits; the writer counts the
  loss and the renderer sends a `Sync` at its next loop. The epoch also travels in
  `SidClock`, so even a lost marker can't leave the scheduler on the old tune.
  - The reserve holds one long marker, not two: a second one before the service has
    drained (a `Sync` owed twice, a `Begin` right behind a `Sync`) is refused, counted
    and stays owed (`syncOwed()`, `beginOwed()`). `End` and `Stop` use the reserve too
    and fail only on a ring with no slot left; the renderer sends those again itself.
  - `Clock` records keep out of the reserve like writes; a dropped one isn't a loss.
  - One counter, `lostRecords()`: refused writes plus the records of refused markers.
- **Counters on the stream**, plain atomics that only go up; each reader keeps the value
  it last acted on. `requestBegin()` (service) raises the generation, which the writer
  compares at `beginOwed()`: any `Begin` queued after the request answers it, since each
  carries the whole state. `requestReset()` (worker) raises the count the scheduler
  compares.
- **`SidClock`** is published by the render thread beside `publishPosition()`, through a
  `TripleBuffer`, so the reader gets one consistent record. `running` is false while
  the output is paused or held, and until the read position has passed the segment's
  start by the device latency. There is no "paused" flag of ours to keep in step.

| Marker | Sent by the render thread | The scheduler |
|---|---|---|
| `Begin{format}` + 25 `Snapshot` per chip | After `performFlush()` for the new current session; when the unit (re)connects or an entry is ticked (the service bumps a generation on the stream) | New epoch: drops older records, plans the sockets, waits for `running` |
| `Sync{format}` + snapshot | `endCrossfade()` (engine switch, Compare); after an overflow; when a `SetEnd` revokes a reached end (in `processMessages()`, not at every `clearEnd()`: `park()`, `applyReplace()`, `lend()` and `failCurrent()` call that too, where `Stop` or `Begin` apply) | Same models and clock: writes only what differs from what the chip holds. Otherwise it plans the sockets again, silences those it leaves and writes the whole snapshot to the new ones, without a reset |
| `End(cycle)` | `reachEnd()` | Drops records after `cycle`; silence when the device gets there. A later `Sync` revokes it, restoring the registers if the silence already ran |
| `Stop` | `lend()`, `failCurrent()`, the stale branch of `park()` (a `Replace` follows), the stream being detached | The epoch is over: drops its records, aborts, silence |
| `Clock(cycle)` | `Session::refill()`, after it has counted the chunk's frames | Raises the "rendered up to" bound for filler delays |

- Nothing is sent at an ordinary `park()` (every audio device open or close): the
  session lives on, and the running gate covers the gap.
- **Lifetime**: the stream pointer reaches the render thread through the `Attachment`
  under park, as the ring does; a worker command only switches the tee on for new
  sessions and recreates the current one. On exit: the service's `shutdown()` (silence),
  then the player, then the stream. The service's destructor also aborts and silences,
  bounded, for the `~App` path.

#### The player's side as built (#299)

`Player::attachSidStream(SidStream*)` and `detachSidStream()`, on the UI thread. Both
park the render thread, like `openOutput()`, and return when it has taken the change.

- **Three holders of the pointer.** The render thread gets it in its `Attachment`. The
  worker reads `Shared::sidStream` under a mutex, which the UI holds while it changes
  it: a set pointer means "new sessions get the tee" and is where `requestReset()`
  goes. So after `detachSidStream()` returns no thread touches the stream.
- **The sink is the session's**, not the worker's: `SessionParams::sidTee` wraps the
  builder, and `Session::setSidStream()` (render thread) points the sink at the stream
  and sets the tee live. The sink subtracts the cycle at frame 0.
- **Attach with a tune playing**: a session that has the tee joins at once, with a
  `Begin`. One without is handed back as `Stale` (worker command and render message
  `AddSidTee`, under a hold the worker takes) and recreated where it was heard, by the
  code a device change at another rate uses. **Detach** recreates nothing: the session
  keeps its tee, not live, until the tune's next session.
  - `Player::prepareSidStream(bool)` (#310): new sessions get the tee although no
    stream is attached, so a later attach finds one that joins at once. The app sets it
    while the device list has a HardSID entry ("The transport as built").
- **Markers, beyond the table**:
  - `Player::stop()` sends no `Stop`: its new session's `Begin` (cycle 0, not running)
    ends the epoch, as for a load or a subtune change.
  - `Stop` also goes out at `AddSidTee`, and to the old stream at a detach, with a last
    clock that isn't running. That one `Stop` is tried once.
  - `End`'s cycle is that of the frame where the audio ends; the engine has written up
    to a chunk (5 ms) past it. An `End` is sent again after any `Begin` or `Sync` that
    follows it while the end stands (a `Sync` for an overflow would otherwise revoke it).
  - After a crossfade the new session joins once its engine is past the last cycle the
    old one sent, at most a chunk later, so cycles never step back within an epoch. The
    `Sync`'s snapshot stands for the writes in that gap.
  - A marker's cycle is where the engine is, up to a chunk ahead of the first frame
    still to be played.
- **`SidClock`**: `hostNs` is `std::chrono::steady_clock`, in ns since its epoch, read
  when the clock is published. The cycle is `sidCycleOfFrame()` at the read position
  less the device latency (`StreamMap::locate()`), within the current lineage. Until
  the device gets there it is the cycle of the lineage's first frame, with `running`
  false. It never steps back between two flushes.
  - `running` also needs the ring's flush applied. `park()` publishes it false before
    it waits, and a paused render thread doesn't sleep until it has published false.
  - It stays true through an engine switch's hand-over, where no session feeds the
    stream for up to a chunk (#310; it went false there, which silenced the unit).
  - **[PROPOSED]** Not smoothed: the read position moves a device period at a time
    (10 ms on the null device), so the published cycle does too, against a timestamp
    that is up to a period newer. The scheduler's device position is dead-reckoned, so
    this should only move the release bound; not tried on hardware. The null device's
    periods come unevenly (measured in "The null audio device as built").
- **Reset requests**: at the start of `Worker::load()` (also one that then fails), for
  `Stop`, `Restart`, `SelectSubtune` and `StepSubtune`, and in `finishSubtune()` (the
  advance, the stop after the last subtune, a seek past the end). Not for a seek, a
  restore after a device change, `AddSidTee` or an engine switch.
- **Linearity**, measured over 10 minutes at 48 kHz: the engine's cycle count is within
  0.54 frames of frames × `cyclesPerFrame` on reSID and reSIDfp, 0.63 on Lankila, the
  same as over the first minute. So `Clock` records need no frame marks.

#### Scheduler, pacing and the running gate

The audio ring stays the only pacer (§2.1): the emulation runs up to 150 ms ahead, in
bursts, and the scheduler releases its writes against the audible clock. The device
paces nothing.

| Constant | Value | Meaning |
|---|---|---|
| P | 30 ms | Presentation delay: the device executes cycle C when the audible clock reads C + P |
| D | 100 ms | Device queue target. The first draft's 60 ms was too thin: a busy machine can keep a thread off the CPU longer |
| Package span | 15 ms or 254 words | About 67 packages/s for sparse music, 125/s for a 16 kHz digi |
| Pending cap | 8 packages | Send only while the unit then holds at most 8 by its two cursors, the executing one included: the vendor reports busy above 8 of 16. It binds before D at digi rates |
| Tick | 2 ms | While a stream runs |
| Stale clock | 50 ms | No fresh `SidClock` while running: silence |
| Silence | 40,000 cycles (40 ms) + 18 writes a socket | One wait for all sockets; the writes add about 0.6 ms on four sockets |
| Reset | The silence, unless the chips are silent already; then 15 writes a socket | About 41 ms from the hold when a tune was sounding, under 1 ms after a stop or a pause (arithmetic, not measured) |
| Reset rate | 1 per 250 ms | Requests while the chips are reset and untouched do nothing |
| Shutdown budget | 1 s | Abort, silence, close: two transfer timeouts and a poll |

1. **Audible clock**: `(sessionFrame − timelineOffset) × cyclesPerFrame` of the audible
   segment (`StreamMap::locateAudible()`), for any segment of the current lineage, so
   it runs on across an engine switch. The render thread publishes it once a loop (every
   1–10 ms) with a host timestamp; the scheduler extrapolates from that, by 20 ms at most.
   That frames map to cycles linearly is an assumption; a test checks it over 10 minutes
   for each engine (below).
2. **Running gate**: `running` going false (a pause, any hold, a stop, a transition)
   means abort and silence at once; going true means restore and prime. This one rule
   replaces separate cases for pause, holds, stop and a lost audio device.
3. **Release rule**: while running, send the records with
   `cycle <= min(audible − P + D, rendered)`, then a filler delay up to that bound, so
   the device's timeline never idles through a silence in the music.
4. **Backlog and two images**: the scheduler keeps every record until the device has
   executed it, and two 25-byte images per socket: `tune` (the tune's registers at the
   device's position) and `chip` (what the chip last got, silence and reset included).
   After an abort it writes `tune` over `chip`, control registers last, and sends again
   what the abort dropped. The same restore serves a resume, a seek, a revoked `End` and
   the return from a stale-clock silence.
5. **Priming**: an epoch's first package starts with a throwaway `04 EE` (the first
   delay after idle may not count), then the restore, then the delay that puts its first
   cycle at audible + P.
6. **Two-phase start**. *Reset*, while the worker loads: when the worker starts a job
   that plays a subtune from its start (load, stop, subtune change, restart, the advance
   at a song end) it bumps a counter on the stream, and the scheduler resets every
   socket that has a chip set, once: the new tune's `Begin{format}` hasn't arrived, so
   there is no socket plan to go by yet. The hold has already turned `running` off and
   started the silence; the reset waits for that silence to finish and doesn't run a
   second one. *Start*, when `running` goes true: the snapshot (100–300 cycles) and the
   priming. A seek, a pause and an engine switch never reset: silence, then restore.
   - **The budget**: from the hold to the first due write there is the load time plus
     32–42 ms plus the output latency (from the code, not measured), against about
     41 ms for a reset after a sounding tune. So a reset can still be in flight when
     `running` goes true. It finishes first; records late by then go out with the
     minimum gap and are counted. So late writes can occur in an epoch's first package
     at a tune start; none are expected after it.
7. **Device position**: dead-reckoned from the priming time and the calibrated clock,
   and corrected from the status block, which is read only when a package is due
   (67–125 times a second), not every tick. The cursors move in whole packages, so a
   reading is good to one package (up to 15 ms); the drift trim allows for that.
8. **Latency**: the hardware trails the UI's position by P plus the start latency (not
   measured), constant within an epoch; the status reports it, for sidstate (#167). If
   #264 shrinks the audio ring below about 120 ms, D − P has to be looked at again.

| Action | On the hardware |
|---|---|
| Pause | Abort (if anything is queued) and silence, within one render loop plus a tick (up to about 12 ms: `running` is published once a loop, and `Player::pause()` doesn't wake the render thread). The volume register is left alone |
| Resume | Restore, send again, prime. Sounding notes restart from their attack (a hardware limit) |
| Seek | Silence at the hold; the fast-forward isn't live; `Begin` + snapshot at the target. No reset |
| Stop, subtune, load | Silence at the hold, one reset while loading, the start when `running` returns. A stopped tune leaves the chips reset and silent |
| Song end | `End(cycle)`, then silence: a release of a few ms, no fade |
| Engine switch, Compare | `Sync` at `endCrossfade()`; another model or clock plans the sockets again |
| No audio device, or it is lost | Built (#297, "The null audio device as built"): `App::openOutput()` and the device-lost handler open `AudioOutput`'s null device (`OpenParams::nullDevice`, with a second miniaudio context), so the ring is consumed in real time and the hardware plays on. Only while a HardSID entry is ticked. A `Backend` swap can't do it: the backend is fixed at construction and the player is bound to one output |
| Quit | `shutdown()`: abort, silence all four sockets with `$18 = 0`, wait for the queue to empty, close |
| After a crash | The chips keep their last registers and may drone until the next start, which aborts and resets. `hardsid_probe silence` is the remedy by hand. No USB I/O is tried from a signal handler |

#### The scheduler as built (#308)

`Scheduler` (`scheduler.h`), `planSockets` (`socket_plan.h`) and `SidDevice` are built
and tested against a simulated unit (`tests/sidout_sim_device.h`); nothing of it ran on
the hardware yet. `SidOutService`, the thread, is the next section.

- **How the thread drives it**: `configure(config)` (sockets, the unit's clock, pitch);
  after `SidDevice::open()` gave Ok, `deviceOpened(nowNs)`; then `tick(nowNs)` in a
  loop, sleeping until `nextWakeNs()` or a hotplug event. State `NoDevice` in `status()`
  means a device call failed: reopen and call `deviceOpened()` again. `quiesce(nowNs)`
  on quit (abort, silence on all four sockets with `$18 = 0`); the thread then waits for
  the queue and closes. `status()` is the scheduler thread's own struct: the service
  publishes copies.
- **One tick**: take the stream's records; read the clock and the reset counter; the
  gate (abort and silence, or restore and prime); release; look at the device.
- **The timeline**: the scheduler counts the device cycles it hands over ("X"). A prime
  starts a mapping from stream cycles to X behind whatever is still queued (a silence, a
  reset): the throwaway `04 EE`, the restore 16 C64 cycles later (so its first write has a
  whole write gap), then the records through `ClockAdapter`. If something is in flight,
  the start is put where the device will be when it gets there, and records due before
  that go out with the write gap alone and count as late.
- **Reckoned position**: X executed, carried on at the calibrated rate and never past
  what was sent. A status read corrects it: the device is at the start of the executing
  package or further, and when that reading has just moved, it wasn't there yet at the
  read before. So the estimate is good to the time between two status reads (a package).
- **Drift trim**: the error is reckoned position minus where audible − P maps to.
  Outside ±500 cycles the tail of the timeline is moved by at most 2,000 ppm of the time
  gone by, by adding to or cutting delays (never under the write gap). Stated tolerance:
  one package (15 ms) and a tick. Tested at +560 ppm for 10 virtual minutes (worst error
  9 ms) and at −700 ppm. **[PROPOSED]**: the two numbers; #316 tunes them on the unit.
- **Underrun**: the reckoning reaches the end of what was sent while playing; one status
  read confirms (`queueEmpty`). Counted, and the timeline is primed again without an abort.
- **Images**: `tune` is kept per chip of the tune (the plan maps chips to sockets),
  `chip` per socket, plus a third per chip, `head`: the registers after the last record
  taken from the stream, which a same-format `Sync` is compared with. After an abort the
  sockets that had writes in flight count as unknown and get the whole `tune` image at
  the next restore. Frequency registers are always restored, because the adapter starts
  a timeline with its frequency shadow at 0.
- **Packages**: the scheduler closes one (a `flush`) when it would span more than 15 ms,
  splitting a long delay there; when the unit holds less than 15 ms; and after every
  sequence. The driver closes one at 254 words.
- **A late write** is one scheduled 1,000 device cycles or more after its own time
  (1 ms). The write gap alone delays a burst by less. **[PROPOSED]**
- **Landing accuracy**: a write lands at audible + P to within the write gap: a filler
  delay can end 1–5 cycles before a write, which then waits a whole gap. Tested to 7
  cycles (PAL and NTSC, a digi's 12,000 writes a second).

Where it differs from the text above, or decides what that left open:

| Item | Built | Why |
|---|---|---|
| `Sync` with another format **[PROPOSED]** | Like a `Begin` in the same epoch, when it is read: abort, silence the sockets that sounded, plan again, restore from the snapshot. No reset. Up to D of queued sound is cut and the restore waits for the 40 ms silence | "Silences those it leaves" in mid-timeline needs a second silence path with its own 40 ms wait inside the tune's timeline. An engine switch that changes the model is rare |
| `End` inside what is already queued **[PROPOSED]** | Nothing is recalled: the tune plays to the end of what was queued (up to D − P past the end), then the silence. Records after the end stay in the backlog unreleased, so a revoking `Sync` finds them in order | The player sends `End` when the *renderer* reaches the end, 150 ms before it is audible, so the end is normally ahead of the queue. A recall would cost an abort and a restore, which restarts the notes |
| Reset inside 250 ms of the last one **[PROPOSED]** | The request waits for the interval; if the tune starts first, the start takes the request with it (counted as skipped) | A reset that held the start back would make late writes; the chips were reset a moment ago |
| Reset with no hold before it | Waits until the gate shuts; it never interrupts a playing tune | The worker's hold comes first by design |
| Backlog full (65,536) | The record is dropped and counted, and the render thread is asked for a `Begin` once | The registers are no longer the tune's; a snapshot puts that right |
| A tune with no socket to play on | Its records are drained and dropped, state Idle | Nothing would take them out of the backlog |
| Device open or reopen | The scheduler asks for a `Begin` itself (`requestBegin()`), and drops every record until one arrives | It holds nothing of the tune |
| Configuration change while playing | Abort, silence, and a `Begin` is asked for | The plan and the adapter belong to the old settings |
| Tick **[PROPOSED]** | `nextWakeNs()`: 2 ms while primed or anything is in flight; 10 ms while an epoch is held (paused) or ended; 50 ms with nothing to play | The stream has no wake-up, so a pause is polled. 10 ms keeps a resume inside P; 2 ms for hours of pause would cost power |
| Abort timing | `abortTookUs()` moves the reckoning's start: the abort block and its poll take 6–12 ms inside one tick | Otherwise the silence behind it is taken to start that much too early |
| Wedged unit | `stalledUs()` of 500 ms or more: state `NoDevice` with `wedged` set | The table in "Failures" |
| Shutdown | `quiesce()` skips the abort block when nothing is in flight by the reckoning | No USB traffic for an idle unit |

Not covered yet: a start latency (bulk OUT to execution) is taken as 0 and left to the
trim; a re-prime after an underrun rewrites the
frequency registers, which is inaudible but shows in a register trace.

#### The service as built (#262)

`SidOutService` and `DeviceProvider` (`sidout/sid_out_service.h`), the HardSID provider
(`hardsid/provider.h`), `chooseSidOut()` (`apps/flipsid/sid_out_config.h`) and
`apps/flipsid/app_sid_out.cpp` are built, and tested with a fake provider, the simulated
unit and a real `Player` on the null audio backend (`sidout_service_test.cpp`).
**Nothing of it ran on the hardware yet**: checklist step 15 is its first contact.

| Call | Thread | Does |
|---|---|---|
| `SidOutService(provider, onChange, clock)` | UI | Allocates the stream. No thread, no USB |
| `start()` | UI | Starts the thread, which blocks until a configuration is active |
| `stream()` | any | The `SidStream` the player gets; it lives as long as the service |
| `setConfig({active, id, name, port, scheduler})` | UI | The ticked entry, or none |
| `status()` | any | A copy: state, message, the unit's description, `SchedulerStatus`, lost stream records, opens, the measured clock |
| `shutdown(budget = 1 s)` | UI | Abort, silence on all four sockets with `$18 = 0`, the wait for the queue, close; joins the thread. The destructor calls it |
| `DeviceProvider`: `start`, `stop`, `find(port)`, `failureText`, `wait(ns)` | service | The USB host, the unit as a `SidDevice`, and the hotplug wait |
| `DeviceProvider::wake()` | any | Ends a `wait()` |

- **The provider** makes the USB host in `start()`, on the service thread: the IOKit
  host and its transports are bound to the run loop of the thread that uses them.
  `find()` reads the host's device list (cached descriptors, nothing opened) before
  every open, so an absent unit costs no open, and a UPlay or Uno is reported "isn't
  supported yet". One transport, `HardSidDevice` and `HardSidOutput` are kept and
  reopened; another `port` makes new ones, and the service a new `Scheduler` (bound to
  its device).
- **The loop**: take a configuration change; open if it is time; `tick()`; publish the
  status; `wait()` until `nextWakeNs()`. Not open, it waits a second at a time (the
  host's own waits are 250 ms at most, because IOKit's `wake()` only stops a run loop
  that is running and can be lost). The clock is `steady_clock`, the one the player
  stamps `SidClock::hostNs` with.
- **States**: Inactive, Not connected, Opening, Ready, Playing (the scheduler is
  Starting, Playing or Ending), In use, Failed, as in "Device model". Each change is
  logged and calls `onChange`.

| Event | The service |
|---|---|
| No unit in the list | Not connected. Tried again on a hotplug arrival, and every 2 s (a list read, no open): an arrival between the list and the first wait would be missed otherwise |
| `open()` says in use | In use, "another program has the unit"; on macOS "in use by flipSID (pid 71004)", from the device's registry property `UsbExclusiveOwner`, read before the open (`UsbTransport::exclusiveOwner()`, `DeviceProvider::inUseText()`; #310, run 23). There a second open is refused outright, which read "the system refused to open the unit" and Failed before: with an owner named it is In use. Tried again when the configuration changes, on an arrival and when a tune starts (the stream's reset counter, seen within a second). Not opened by time; since #312 the owner is read again every 2 s where the system names one, and the unit opened when it reads free ("Failures as built") |
| `open()` fails, or the scheduler reports `NoDevice` (a failed call, or wedged) | Failed with the driver's reason (wedged: "not responding: switch the HardSID off and on"). Reopened after 250 ms, 1 s and 4 s, then no more until an arrival, a tune start or a configuration change. A unit that stayed open for 10 s starts that count again **[PROPOSED]** |
| Unplugged while playing | The next device call says `Gone`: Not connected. While nothing plays the scheduler calls nothing, so a hotplug "left" makes the service read the status once |
| Other sockets with a chip, or another port | Silence, close, the whole open sequence again: the open resets only the sockets it is given |
| Another clock or pitch mode | `Scheduler::configure()`; the unit stays open |
| No socket has a chip | Failed, "no socket has a chip set", with no USB at all **[PROPOSED]** (a state of its own may suit the row better) |
| Unticked, or quit | `quiesce()` until it reports Ok, then status reads every 3 ms until the queue is empty, then close: about 45 ms on the simulated unit. Past the budget it closes anyway and logs that the silence wasn't confirmed. One transfer timing out (250 ms) can run over the budget |

- **The log** (the service thread writes it; it is not a real-time thread): every state
  change; the open with the unit, its sockets and clock; each tune's socket plan; each
  scheduler state change; while a tune plays a line every 5 s with the measured clock,
  the queue in ms, drift, trim and the counters; and a warning when late writes,
  underruns, backlog overflows, timeouts or lost stream records moved, once a second at
  most.
- **The measured clock**: device cycles between two steps of `position()` over the host
  time between them, within one primed timeline (an abort, a prime or an underrun
  starts over). A position is good to one package, so the figure is good to 0.1 % after
  about 30 s: what checklist step 15 reads.
- **The app** (`app_sid_out.cpp`): nothing exists while no entry is ticked: no USB
  host, no thread, no stream, no tee. `applySidOutDevices()`, after the audio starts and
  before the first tune loads, makes the service for the first ticked entry, attaches
  its stream to the player and sets the configuration; the service then stays until
  quit. On quit: `shutdown()` right after the Ultimates', then the player, then the
  service with its stream. `~App` does the same.
- **Switching it on**: the Output tab since #309 (below). By hand in `settings.json`
  still works (`docs/hardsid-usb.md`, "Trying it in the app"), read at startup. Debug
  builds have the actions `usbsid:on` and `usbsid:off`, which tick every entry. No
  command-line switch: the command line has none for any setting.
- **Pause and seek** were off while an entry was ticked, through `App::sidOutActive()`
  beside `ultimateActive()`, until #310 lifted that.

Where it differs from the text above:

| Item | Built | Why |
|---|---|---|
| When the service starts **[PROPOSED]** | With the first *ticked* entry, not the first entry | An entry that isn't ticked only watches for its unit, and nothing shows that before the row exists (#309) |
| Which entry plays **[PROPOSED]** | The first ticked one, whether or not its unit is there; the others are named in the log | "The first whose unit is present" needs a find per entry; with one unit it is the same |
| `onChange` | The app passes none | Nothing in the UI reads the status yet (#309) |
| Priority | On macOS a time-constraint policy, 2/0.5 ms, for the thread's life (#427, §2.1), and its 2 ms tick ends on a run loop timer, not the run loop's own timeout, which a busy machine held off 170–270 ms (#463); on Windows `THREAD_PRIORITY_HIGHEST`, and MMCSS "Pro Audio" while `Playing`, through `platform::TimeCriticalThread`, which the render thread shares (#426, §2.1). libusb's own completion thread, which every transfer waits for, is raised to `TIME_CRITICAL` (#448). On Linux `SCHED_FIFO` 10 or a negative nice where the limits allow (#200); libusb has no completion thread there | Until #426 a copy of the render thread's few lines. Raising the service thread alone didn't help: under load libusb's normal-priority thread starved the unit (§2.1, "What the tests showed") |

Left to their tasks: the rows, editor, Test buttons, health line, the id generator for
both lists and the texts that name both kinds (#309); lifting the pause and seek gate
(#310, done); `clockPpm` and the pitch option in the UI (#311, done: "Pitch and
calibration as built"); the null audio device (#297, done: "The null audio device as
built"), so a tune no longer needs an audio device to play on the unit; the unplug
notice and pausing the player, sleep and App Nap (#312, done: "Failures as built");
`playOn` (#333, done: "The status bar and the SID switch as built").

#### The Output tab as built (#309)

Built on 2026-10-11 as view glue over the service, plus two test requests in it. Tested
with doctest (the rows' texts, the list model, whole frames of the panel drawn without a
window, the requests against the simulated unit). Seen on a screen once, in a debug
build's screenshot with a scratch settings directory and no entry ticked: the list with
both kinds and the editor. **Not seen**: a ticked row's states, the plan, the health
line, a test result, the selection highlight. **Never run on the hardware**: checklist
step 15 "again" is its first contact.

- **One list**, "Output devices": Ultimates first, then USB SID entries
  (`MainWindow::drawOutputDevices()`). "Add device..." opens a two-item menu for the
  kind. The empty list's text, the "Play through this computer" tooltip and the pause
  and seek tooltips name both kinds.
- **A HardSID row**: checkbox, name ("HardSID 4U" when empty), state; the facts line
  (`HardSID 4U, USB 0-1.2, sockets 6581 6581 - -`; the USB part once the unit was found,
  by the service or by a Test); since #334 the **Play on** buttons ("Play on in the row
  and the defaults as built"); the service's reason in the error colour; the tune's
  plan (`SID 1 (6581) on socket 1: R4AR 3789`); warnings
  (a chip on a socket of the other model, a chip with no socket, no socket set, another
  entry has the unit); Edit, Test, Debug, Remove. Since #342 the last test's result
  follows the state for 30 s instead of having a line, and the health line is the Debug
  window's ("The row since #342").
- **The health line** (#309 to #342) had the figures of the service's 5 s log line on the
  row while a tune played: `Clock 999718.2 Hz over 42 s, queue 98 ms, drift -120 cycles,
  trim 4; writes 123456, ...`. Since #342 the Debug window has them, one a line ("The
  row since #342").
- **States**: the service's seven, for the entry it drives; "Waiting" for another ticked
  entry, with "One unit plays at a time: X has it". Ticking stays free (the first ticked
  entry drives, as the service decided); the UI doesn't untick the others.
- **The editor** ("HardSID device", a modal on a copy): the name; per socket the chip
  (Not used, 6581, 8580), the SID's own name and a Test button; Add or Save, Cancel. No
  port field; Save keeps that member. Since #311 also the pitch choice and the clock
  offset with its Measure button ("Pitch and calibration as built"), and since #334 the
  folded **Defaults** section. #333's "Play on" combo was here until #334 moved it to
  the row.
- **The row's Test** (`SidOutService::requestTest`, kind Status): with the unit open for
  the ticked entry, one status read beside the scheduler's; otherwise the unit is opened
  with no socket (so nothing is reset or written), read and closed. No sound in either
  case. A test that passes also makes a ticked entry that was In use, Failed or Not
  connected try its open again.
- **A socket's Test** (kind Tone): off in the Add dialog, while the unit plays, while
  another test runs and for a socket set to Not used; the button's tooltip says which.
  The service refuses it too while a tune plays. It opens the unit with that socket alone
  (which resets it), sends voice 1 as a sawtooth at A4 (Fn 7382) and volume 15, holds it
  for 1,000,000 device cycles in 15 ms packages with at most 60 ms queued, then the
  silence with `$18 = 0`, waits for the queue and closes. A unit open for the ticked
  entry is let go of first (silence, close) and opened again afterwards. Every write
  goes through `SidDevice::submit()`, 8 cycles apart. A quit cuts the note with an abort
  and still sends the silence.
- **The list's keys**: the rows are in a child window of the panel with a flattened
  navigation scope, so Tab walks through it as before. While the focus is in it (a click
  on a row, or Tab onto one of its controls): Up, Down, Page Up, Page Down, Home and End
  move one selected row; Enter edits it and Delete or Backspace asks to remove it,
  unless Tab has put the keyboard cursor on a button. A click anywhere on a row selects
  it. After a removal the next row is selected, else the previous; a row just added is
  selected. The Ultimates' rows get the same.
- **Ids**: `finishUsbSidDevices()` gives a new entry its id, unique across both lists
  and every installed SID; the Ultimates' generator checks both lists too.

Named SIDs (user decision, 2026-10-11): **each installed SID has its own name and a
stable id**, beside its socket's chip model.

- **Purpose**: a named SID is a fixed, non-editable profile-like choice. A tune, a
  subtune or a playlist entry override will be able to point at it ("always play this
  with that SID"). That binding is task #329 ("Planned for #329" below) and isn't
  built. Since #334 the entry's defaults refer to SIDs by these ids.
- **Settings**: `UsbSidDeviceSettings::sids[4]` of `{id, name}`, beside `sockets[4]`.
  In the file a socket is `{"id", "name", "chip"}`; a socket with neither id nor name
  stays the plain `"6581"`, and both forms are read (§4.5). Unknown members of a
  socket's object follow its id, also to another socket.
- **The id** **[PROPOSED]**: 8 hex digits from `std::random_device`, like a device's,
  in the same id space as both device lists. It is given when a socket with a chip is
  first saved from the Output tab and never changed afterwards: not by a rename, not by
  setting the socket to Not used and back. A duplicate id read from the file is dropped
  with a note and given again. "Never reused" rests on 32 random bits checked against
  the ids that exist; a removed SID's id isn't remembered.
- **[PROPOSED]** Entries made by hand in the old form get their SID ids at the first
  change of the device list from the Output tab, not at startup: until then the file
  stays readable by a build from before the names (which reads an object as "none").
- **[OPEN]** The editor has no way to move a SID to another socket with its id (the
  settings carry it; swapping two `sockets` and `sids` elements is the move). One unit
  as two entries gives one physical chip two ids.
- Shown: in the editor (the hint reads "Socket 2 (6581)" without a name) and in the
  row's plan line. Names needn't be unique.

Planned for #329 (user decision, 2026-10-11; **not built**). It refers to installed
SIDs by the ids above, never by socket number or name, so a rename or a move to another
socket keeps it. The other half of the first plan, the socket preferences for multi-SID
tunes, was built in #334 as the entry's **defaults**, for mono tunes too ("Play on in
the row and the defaults as built" below); #329 keeps only this:

- **A named SID as an override target**: a tune, subtune or playlist entry override
  says "always play this with that SID".
  - The named SID isn't available (removed, its socket set to Not used, its entry not
    the one driving the unit) but a HardSID entry is ticked: the tune still plays on the
    HardSID by the normal socket plan, with a note.
  - No HardSID entry is ticked at all: the override is ignored, and the tune plays on
    the emulation with its normal defaults.
  - **[PROPOSED]** On a multi-SID tune such an override pins the first SID only; the
    others follow the plan (the entry's default for that kind of tune, then the
    automatic plan, as with "Play on").
- **The settings shape is ready for it**: every installed SID has an id that is unique
  across all entries and both device lists, so an override is a single SID id. An id
  that no longer resolves is the "not available" case above.
- **The plan is ready for it**: `planSockets()` takes the fixed socket as a number, so
  #329 resolves an override's SID id to its socket and passes it as "Play on" is passed.
- This replaces part of #303 (a per-profile socket); how those two fit together is
  **[OPEN]**.
- **The rank** (**[PROPOSED]**; 2 to 4 are built):
  1. A tune's, subtune's or playlist entry's override that names a SID, while that SID
     is available. It is the more specific choice, and the one the user made for that
     tune. (#329)
  2. Else the row's "Play on" socket, for every tune (#333, #334).
  3. Else the entry's default for the tune's kind (#334).
  4. Else the automatic plan (#310).

Decided here, all **[PROPOSED]**:

| Item | Built | Why |
|---|---|---|
| When the service starts | With the first ticked entry or the first Test. The stream is attached to the player only when an entry is first ticked. (The tee no longer waits for that: since #310 sessions get it while the list has an entry, "The transport as built") | A Test of an unticked entry must not recreate the playing session |
| After a Test of an unticked entry | The USB host stays until quit; the unit is closed | Stopping it needs a provider restart path nothing else uses |
| A Test of an entry on another port while a unit is open | Refused: "another HardSID entry has its unit open" | The provider keeps one transport; a second unit is #315 |
| Row selection | One selected row, by id, for both kinds; no Shift range and no Alt move | The rows stay in the order added, which decides who drives the unit |
| Enter and Delete | The list's only while no button has the keyboard cursor | A button focused by Tab keeps its own Enter |
| The test result | Stayed on the row until the next test; since #342 after the state, for 30 s ("The row since #342") | The Ultimate's Test leaves its product and firmware the same way |
| "No socket has a chip set" | A dim warning on an unticked row; the service's Failed with that reason on a ticked one | The row said nothing before it was ticked |

Not built: the row's facts don't list the SIDs' names; the Ultimate
editor's buttons have no tooltips (as before). (The health line's values were as old as
the last frame while no tune played; the Debug window refreshes itself, "The Debug
window".)

#### The transport as built (#310)

Built on 2026-10-11. Most of it existed: the markers (#299) and the scheduler's gate,
restore, `End`, `Stop` and `Sync` handling (#308) were written for these operations and
tested against the simulated unit. This task switched them on in the app, tested each
operation from a real `Player` through the service into the simulated unit, ran them on
the unit, and fixed what that showed. **Verified by doctest and by the unit's log
(bring-up runs 21 and 22, a Debug build, the speaker off). Nothing was heard.**

What was missing, and is built:

| Item | Built |
|---|---|
| The gate | `App::sidOutActive()` no longer turns pause and seek off: the command path in `app.cpp`, `OutputView::ultimateActive` and the two tooltips are the Ultimates' alone. With an Ultimate active too, its gate still holds for both |
| Debug actions | `seek:<ms>` and `subtune:<n>`, beside `play`, `pause`, `stop`, `next`, `previous`, `engine`, `ab` and `clock` |
| The socket plan's default | `planSockets()` uses all four sockets (below) |
| The wrong-model warning | A `WARN` line from the service, the row's warnings (they existed) and a 30 s status bar notice, `sidOutPlanWarning()`: "HardSID: SID 1 (8580) plays on the 6581 in socket 1." |
| The write tee ahead of the tick | `Player::prepareSidStream()` (below) |
| A log line for a recreated session | "Recreated the session at 15.0 s in 498 ms (30x real time)", from the worker, for a restore that isn't a seek |

Faults the unit showed, each with a test that fails without its fix:

| Fault | Cause | Fix |
|---|---|---|
| An engine switch on the same chip went `playing -> held -> starting -> playing`: an abort, 37 ms of silence and a restore, so every note restarted (run 21) | Between the two sessions of a switch neither feeds the stream for up to a chunk (`sidTakeOver()`), and the render thread published `SidClock::running` false there | `Renderer::publishSidClock()`: the clock runs on while a hand-over's `Sync` is due |
| A tick mid-tune started the tune twice, 8 ms apart, with an abort between (run 22) | The stream held the `Begin` of the attach when the unit opened; the open asked for another | `Scheduler::deviceOpened()` drops what the stream holds before it asks. Records written between that and the request can still do it: a window of microseconds **[PROPOSED]** |
| After a restart in the tick of its abort the unit ran 33 ms behind, and the trim took 15 s to bring it back (run 22: drift -23,680 cycles, queue 124 ms, busy 2,392 in 5 s) | `prime()` placed the timeline by the tick's clock; the abort before it had taken the difference | `prime()` starts from the reckoning's clock, which `abortTookUs()` has moved. Measured after it: within 10 ms (trim 3,294 and -9,144 cycles in the first 5 s) |

Each operation, as it runs (times from the log of a Debug build, action to log line):

| Operation | On the unit | Measured |
|---|---|---|
| Pause | `running` false: abort, the silence. `$18` is left alone | held 7–17 ms after the command (the line is written once the abort has run) |
| Resume | Restore (control registers last), the records the abort took back, prime | playing after 13–34 ms. 0, 4, 13 and 728 late writes (below) |
| Seek | The hold shuts the gate and `Stop` ends the epoch (idle); nothing of the fast-forward is sent; `Begin` + snapshot at the target; no reset | idle after 10–12 ms; then the emulation's own time (below) plus 60–130 ms |
| Subtune, next, previous, a new tune | Silence at the hold, one reset while the worker loads, `Begin` at cycle 0, the start | playing 154–162 ms after the command |
| Stop | The same, and the new session waits for play(): the chips stay reset and silent | held after 14–18 ms |
| Song end | `End(cycle)`: the tune up to it, then the silence. The hold of what follows (the next subtune, or the stop) comes when the *audio* has ended, P before the unit gets there, so it cuts the unit's last 30 ms and aborts the end's silence for one of its own | `playing -> ending`, the player's "ended" 41–46 ms later, the next subtune playing 168–209 ms after that |
| Engine switch, Compare: the same chips and clock | `Sync`: only the registers that differ. No abort, no silence, no prime | aborts unchanged across four switches and a Compare |
| Engine switch, Compare, forced clock: another model or clock | A `Sync` with another format: abort, silence, the sockets planned again, the whole snapshot. No reset | `playing -> starting -> playing` in 34–40 ms |
| 2SID | Each chip on its own socket; pause, resume and seek act on both | `SID 1 (6581) on socket 1, SID 2 (6581) on socket 2`; 23,000 writes a second (a digi tune on both chips): late 0, underruns 0, the queue at 22–25 ms because the 8-package cap binds |
| Tick mid-tune | `Begin` + snapshot where the tune is heard | the `tune` line 17–20 ms after the tick, playing after 56–60 ms (4.9 s before, run 20) |
| Quit while playing | `shutdown()` | closed and silent in 45–63 ms |

- **Late writes at a resume**: the unit runs P behind the audio, so a pause cuts it
  about 30 ms of the tune short of where the audio stops. At the resume those records
  are older than the new timeline's start, go out behind the restore with the write gap
  alone and count as late: 4 and 13 on Commando, 728 on a 23,000-writes-a-second digi
  (a burst of about 4 ms). Merging them into the restore's image instead would send no
  burst; that changes the scheduler's "late" accounting and its tests, so it is left to
  the tuning task (#316). **[OPEN]**
- **The song end's last 30 ms** (the table): accepted, since the end is a hard stop
  anyway. Holding the next start back by P would play them. **[PROPOSED]**: leave it.

**The tick-while-playing delay** (run 20: 4.9 s at 0:15 in a Debug build).

- **Cause**: until an entry was first ticked no session had the write tee, so the tick
  handed the playing session back as stale and the worker recreated it: a new session
  from 0:00, emulated forward to the position, under a hold (silent on every output).
  The time is the position over the emulation's speed. A seek costs the same per
  second of music, from the playing position (forward) or from 0:00 (backward).
- **Speed, measured** (Commando, 48 kHz, this Mac mini). Debug: 3–4x real time with
  reSIDfp, 2x with two chips. Optimised (`-O3`; asserts on, because the debug actions
  that drive the measurement need a build without `NDEBUG`): reSID 30x, Lankila 31x,
  reSIDfp 21x. So a tick or a backward seek at 0:15 costs 0.5 s (reSID) to 0.7 s
  (reSIDfp) there, at 3:00 6 to 9 s; in Debug 4 to 5 s at 0:15, as seen. The player's
  header says "about 1/20 of the elapsed time with reSIDfp", which this confirms. Not
  measured in a build with `NDEBUG`, and not on the unit in an optimised build.
- **Fix for the tick** **[PROPOSED]**: `Player::prepareSidStream(true)` while
  `usbSid.devices` has an entry (ticked or not), from `applySidOutDevices()`: new
  sessions get the tee with no stream attached, so the first tick finds a session that
  joins at once. Cost while no entry is ticked: one forwarded call and a 25-byte shadow
  write per SID register write, no thread, no stream, no USB. This is the first
  design's "from then on the write tee is in every session"; #309's rule that a Test
  recreates nothing still holds. What stays slow: an entry *added* while a tune plays
  and ticked in that same tune (its session predates the list's first entry), once.
- **A seek isn't faster**: its cost is the emulation's and the same without a HardSID.
  The unit is silent for that time, as the local output is.

**The socket plan's default** (user decision 2026-10-11; the entry's defaults came
with #334 and go before it; the named-SID override is #329 and isn't built).
`planSockets(chips, sockets)` now looks at all four sockets, not at one pair:

Each SID of the tune, in order, takes the lowest unused socket of its own model, then
any unused socket, marked mismatched. So as many SIDs as can be are on the right chip
(user decision, 2026-10-11, after hearing the first plan: two 8580s wanted and one
installed gives SID 1 the 8580 and SID 2 a 6581, with the warning). The first plan put
the whole tune on the other model when its own ran short; that is gone.
4. SIDs beyond the set sockets are dropped, and said so.

- **[PROPOSED]** This drops #308's "plays on one pair" step: a socket of the other jack
  that is set is used. With sockets 3 and 4 "not used", as the user's entry has them
  while that jack has no plug, nothing changes. With all four set, an 8580 tune now goes
  to socket 4 and a 3SID 6581 tune plays on sockets 1 to 3. #313 keeps the left and
  right of a pair; "Play on" came with #333.
- **The warning**: the service logs it at `WARN`; the row shows a line per SID; the
  status bar shows `sidOutPlanWarning()` for 30 s when it begins to apply, and not again
  for the next epochs with the same warning (a seek, the next 8580 tune) **[PROPOSED]**.

Not built, or not verified:

- **Not heard**: the speaker was off in every run. Whether a pause clicks, how a resume
  sounds (notes restart from their attack), the gap of a model switch, the level of two
  chips: checklist steps 17 and 18, by ear.
- Not run on the unit: a Release build; a Compare that moves the tune to a socket of
  the other model (tested against the simulated unit only: the entry on the unit has
  sockets 3 and 4 as "not used"); a tune change from a playlist; a 3SID tune.
- `App::sidOutActive()` had no caller after this task; the null audio device (#297)
  asks it now.

#### Pitch and calibration as built (#311)

Built on 2026-10-11. The option and the offset already worked from `settings.json`:
`pitch` and `clockPpm` reach the scheduler through `sidOutConfigOf()`, the clock adapter
scales the frequency registers, and `Scheduler::configure()` restarts a live tune when
either changes. This task added the editor's fields, the measurement and their tests.
**Verified by doctest, and the editor seen once in a debug build's screenshot. Not run
on the unit**: the user's own flipSID held it for the whole task, so no calibration has
measured the real 4U yet, and nothing was heard.

| Item | Built |
|---|---|
| Editor, "Pitch" | A choice of **Corrected** (default) and **Raw registers**. The tooltip: the chips run at 1 MHz, a C64's a little slower (PAL) or faster (NTSC); corrected rescales the notes so a tune sounds as on a C64; raw sends the tune's own values, a PAL tune 1.5 % sharp (a quarter of a semitone), an NTSC tune 2.2 % flat; the tempo is right either way |
| Editor, "Clock offset" | A whole number of ppm, typed by hand and kept to ±2,000; **Measure** beside it (**Cancel** while it runs) |
| The measurement's result | Under the fields: progress with a bar while it runs ("45 of 180 s. So far -46 ppm, good to 72 ppm"), then "Measured -46 ppm against 1 MHz, good to 18 ppm (180 s timed, against this computer's clock)" and a **Use -46 ppm** button, which fills the field. Only Save stores it. The entry's row in the list says the same text |
| The request | `SidOutService::requestTest()` with kind `Calibrate` (beside Status and Tone), and `cancelTest()`. `status().test.calibration` has the figure so far, once a second |
| The measuring | `core/sidout/clock_calibration.{h,cpp}`: `ClockMeter` (the arithmetic) and `ClockCalibration` (one run on a `SidDevice`), pure logic with the time passed in |
| Debug actions | `usbsid:pitch:raw`, `usbsid:pitch:corrected`, `usbsid:ppm:<n>`, `usbsid:measure`, `usbsid:measure:<seconds>`, `usbsid:cancel`, `usbsid:use` (stores what the last measurement offers), all for the first entry |
| Log | `clock calibration of X: delays only...`, `calibrating: 60 of 180 s, -46.2 ppm, good to 53.1 ppm so far` every 30 s, and the result with the cycles and seconds timed; `X: pitch raw registers, clock offset -46 ppm` when the editor changes them |

**A change applies at once, mid-tune**: the service passes it to the scheduler without
reopening the unit; a playing tune is stopped there (abort, silence) and starts again
where it is heard, as a new epoch with a `Begin` and a snapshot. Notes restart from
their attack, after a gap that should be the 34–40 ms of #310's "another model or
clock" (**not measured for this path**). Tested from a real `Player` into the simulated
unit: raw to corrected and back, and another offset alone.

**How the clock is measured.** As `hardsid_probe drift a`, through `SidDevice`:

- The unit is opened with no socket, so nothing is reset; packages of one 15,000-cycle
  delay are sent while it holds fewer than 8 (the fill rule's cap, 120 ms); a status read
  every 2 ms. No SID register is written at any point.
- A step of `position()` is a package boundary. It is only used while the unit holds two
  packages or more before and after, so that it is the play cursor's step and not the
  driver's reckoning of an ended queue; the first two steps of a run aren't used
  (item 10 of "To verify on the hardware").
- **A boundary's time is an interval**: after the start of the last read that still gave
  the old position, and not after the end of the read that gave the new one. Sends read
  the status too and are timed the same way.
- **The figure**: the cycles between an early and a late boundary over the time between
  their intervals' midpoints. **The bound**: half of both widths over that time, taken
  on the side where it is larger. It is a worst case, not a standard deviation.
- Of the first 32 and the last 32 boundaries the pair with the smallest bound is used,
  so one late read at either end (a host stall of 60 ms) doesn't decide it.
- **The unit ran empty** (a status read finds it idle with packages still to come: the
  host was away for over 120 ms): its timeline has a hole of unknown length, so the
  timing starts over from there. The result says so and is rougher for it.
- At the end the queue plays out (15 ms) and the unit is closed. A cancel, a quit or a
  unit that stops getting on (no step for 2 s) aborts what is queued first. Either way
  the unit is left with an empty queue and chips nobody wrote to.
- **What the bound doesn't cover**: it takes this computer's clock as exact (the figure
  is the unit against this Mac, which is what the scheduler needs), the unit's clock as
  steady over the run, and a status read as live (measured, run 7).

**Expected on the unit** (arithmetic, **not measured**): an interval is one poll plus two
reads wide, about 4 ms if a status read takes 1 ms, so the bound is about 4 ms over the
run: ±130 ppm for 30 s, ±50 for 80 s, ±22 for 3 minutes, ±7 for 10. The simulated unit
on a virtual clock gives a bound of ±14.6 ppm for 3 minutes with 2.6 ms intervals (the
figure itself was 0.2 to 3.2 ppm off there), ±88 for 30 s.

Decided here, all **[PROPOSED]**:

| Item | Built | Why |
|---|---|---|
| Length | 3 minutes (12,000 packages); the request can ask for 0.25 s to 1 h, which only the debug action and the tests use | A bound near ±20 ppm. 100 ppm is 0.17 cents and can't be heard; the offset only has to keep the drift trim small |
| What is offered | A finished run whose bound is 50 ppm or better, and whose figure with its bound stays inside ±2,000 ppm. Otherwise the figure is shown with "too rough to store" or "outside what a clock offset can be", and no button | A 30 s reading (±130 ppm) says nothing about a unit that is 46 ppm off; a figure in the thousands is a fault, not a crystal |
| A cancelled run | Offers nothing, also when its bound was already good | One rule: only a whole run counts |
| Storing | "Use" fills the editor's field; Save stores it, like every other field. Nothing is written by the measurement itself | The editor works on a copy; a measurement must not save a half-edited entry |
| Closing the editor | Save and Cancel end a running measurement | It belongs to the dialog; it would otherwise hold the unit for minutes with nothing on the screen but the row's line |
| While a tune plays on the unit | Refused: "a tune is playing: stop it first". A paused tune is no obstacle: the unit is let go of (silence, close), measured and opened again, as for a socket's Test | The delays would have to share the unit's one timeline with the tune |
| The service during a run | Does nothing else: a tune started meanwhile doesn't reach the unit until the run ends or is cancelled, and a changed entry waits. The row says "Measuring the clock" | The service has one thread and one unit; the editor is modal, so this takes a keyboard shortcut to happen |
| Mid-tune change | At once, with the restart above, not held back to the next tune | The scheduler did this already for a changed clock; a choice that only applies later reads as broken |
| New entries | `clockPpm` stays 0 and nothing measures by itself | Run 19: this unit is 46 ppm off, which the trim absorbs |

- **[OPEN]** Whether a tune start should cancel a running measurement instead of waiting
  for it.
- **[OPEN]** The probe's clock figures. `drift` times both ends by the read that saw the
  boundary. If its first boundary is seen later than its last (the fill loop reads less
  often than the 2 ms drain does), every run reads fast by that difference: 16.8 ms over
  30 s is the +560 ppm the six short runs agreed on, and would be +28 ppm in run 19's
  −46. **A guess from the code, not checked**; the first Measure on the unit will tell.
- **Not built**: a measurement of several units; a reminder that the offset was never
  measured; the measured figure of the health line (`Clock ... Hz over N s`, from a
  playing tune, good to 0.1 % after 30 s) isn't compared with the stored offset.
- **Binary size**: `clock_calibration.o` is 3.3 KB of code (Release, arm64); the editor
  rows, the texts and the service's part weren't measured apart. The Release arm64 app is
  4,697,624 B with them.

#### The status bar and the SID switch as built (#333)

Built on 2026-10-11 (user request of that day). **Nothing here was run on the unit**:
the tests use the simulated unit, and the one app run had no ticked entry.

**The HardSID's status bar item** (§5, "The status bar's outputs"): the user's format,
`<chip> on <entry name> socket <n>`. The chip is the one the user set for the socket,
not the tune's.

**Changed on 2026-10-11 (user decision)**: the bar says where the tune plays, not what
is ticked. A HardSID or Ultimate item is shown only while the tune plays on that device;
the state texts below (`4U: ready`, `4U: not connected`, ...) are no longer on the bar
and live on the Output panel's row. With a tune loaded and nothing playing it, the bar
reads `No output active`.


| Case | Item | Colour |
|---|---|---|
| A mono tune | `6581 on 4U socket 1` | normal |
| Its SID has a name | `6581 on 4U socket 1 (R4AR 3789)` | normal |
| 2SID, one model | `6581 on 4U sockets 1+2` | normal |
| 2SID, two models | `6581 + 8580 on 4U sockets 1+4` | normal |
| 3SID | `6581 + 6581 + 8580 on 4U sockets 1+2+4`; `6581 on 4U sockets 1+2+3` when all are one model | normal |
| A SID on the other model because none of its own is free | the same text, with the chip that is there | warning; the tooltip names the SID: "SID 2: 6581 in socket 2 (the tune's chip is the 8580, and none is free)" |
| A SID with no socket left | `6581 on 4U sockets 1+2, SID 3 not played` | warning |
| The other model by "Play on" | `8580 on 4U socket 4` | normal: it is the user's choice. Tooltip: "8580 in socket 4 (your choice; the tune's chip is the 6581)" |
| Paused | as while playing | |
| Open, no tune | `4U: ready` | normal |
| Not open | `4U: opening`, `4U: not connected` (warning), `4U: in use`, `4U: failed` (both error), `4U: asleep` | the reason in the tooltip |
| Ticked, another entry has the unit | `4U: waiting` | normal; "One unit plays at a time: X has it." |
| An entry with no name | `HardSID 4U` stands for the name | |

- **[PROPOSED]** A SID's name (`sids[n].name`) is on the bar only for a mono tune, in
  brackets; for 2SID and 3SID tunes the names are in the tooltip, one line per SID.
  Two names on the bar ran past 100 characters.
- **[PROPOSED]** A ticked entry that waits for the unit has an item too; the task said
  "the entry that has the unit", but a second ticked entry that says nothing reads as
  if it played.
- The tooltip ends "Click to choose the SID that plays." The row on the Output tab
  keeps its plan line and warnings. (Its facts said `, play on socket 2` until #334
  put the choice on the row as buttons.)

**The quick SID switch.** A click on the item opens a menu, "Play on":

```
Play on
  Automatic                      (ticked: the current one)
  Socket 1: 6581, R4AR 3789
  Socket 2: 6581
  Socket 4: 8580
```

- One row per socket that has a chip. A choice sets the entry's `playOn` (0 automatic,
  1–4 a socket), saves the settings like any change of the entry, and goes to the
  service at once. Since #334 the same choice is a line of buttons on the entry's
  row; the editor's **Play on** combo of #333 is gone.
- **The plan**: `planSockets(chips, sockets, playOn)`. The tune's first SID goes to that
  socket whatever its model, with no mismatch (`SocketPlan::playOn` says the socket was
  the user's); the further SIDs get the default plan on the sockets that are left, as a
  tune of their own. A socket with no chip is no choice: the automatic plan stands,
  `SocketPlan::playOnIgnored` is set, and the row and the item's tooltip say "Play on
  is set to socket 3, which has no chip: the automatic choice plays." A value outside
  1–4 is automatic.
- **Mid-tune**, the path a new pitch mode takes (#311): `SchedulerConfig::playOn`
  differs, so `Scheduler::configure()` aborts, silences the socket that played, drops
  the epoch and asks the render thread for a `Begin`; the new epoch plans the sockets,
  and the prime restores every register of the tune on the new socket, control
  registers last. No reset, no reopen. When the new value leaves every SID on its
  socket (the socket it has anyway, or one with no chip), nothing is stopped: the plan's
  flags change and the notes play on.
- **The socket that is left gets `$18 = 0`** behind its silence, since #333 for every
  move (a "Play on", a Compare or a tune of the other model): `muteUnplayedSockets()`
  at each epoch start writes it to any set socket the plan doesn't use and whose volume
  isn't known to be 0. Until now such a socket kept its volume, and with it the chip's
  own noise in the mono sum beside the socket that plays. **[PROPOSED]**, and a change
  to #310's "`$18` is left alone": a volume step clicks on a 6581, once per move.
  Whether that click is heard, and whether it is better than the idle chip's noise, is
  for the hardware. The socket that plays is never written this way.
- **The expected gap: 40 to 60 ms**, by reckoning, **not measured on the unit**: the
  abort (6–12 ms measured for other operations), the 40.6 ms silence that runs before
  anything else on the unit's one timeline, and the restore. Notes restart from their
  attack. Against the simulated unit the new socket was playing 41–44 ms after the
  choice. The `Begin` round trip through the render thread is inside that time on the
  simulation; a moved `Sync` (34–40 ms on the unit, #310) would save none of the
  silence.
- **Keyboard**: the status bar has no keyboard access of its own (nothing on it had
  any), so the menu is opened by the mouse; once open, the arrows and Enter work, and
  Esc closes it. The keyboard's way is the row since #334: keys 0 to 4 while it is
  selected. A global shortcut that cycles the SIDs is **[OPEN]**.
- **Debug actions**: `usbsid:playon:<n>` (n = 0 to 4, the first entry's, as the menu
  sets it) and `usbsid:menu` (opens the menu of the first entry's item).
- **Log**: `sid out: 4U: play on socket 2`, the service's `new settings for 4U: clock
  ..., pitch ..., play on socket 2`, and the tune line's `SID 1 (6581) on socket 2
  (play on)`.
- **#313**: its "fixed Play on socket" part is done here. Left and right of a pair is
  what #313 still has.
- **Not built**: a shortcut; a "Play on" per tune or per profile (#329, #303); the row's
  plan line doesn't mark the chosen socket; the menu doesn't say which sockets a
  multi-SID tune's other SIDs would take.
- **Binary size**: no new dependency. The Release arm64 app is 4,731,304 B with it;
  the figure just before wasn't taken, so the task's own share isn't known.

#### Play on in the row and the defaults as built (#334)

Built on 2026-10-11 (user request of that day: "Play on" on the list itself with easy
buttons, and defaults per kind of tune in the editor). **Nothing here was run on the
unit**: the tests use the simulated unit, and the app runs for the screenshots had an
unticked entry in a scratch settings directory.

**The row's buttons.** The last line of a HardSID row, under Edit, Test and Remove
(user decision, 2026-10-11; it was under the facts line, and the buttons read `1: 6581`,
then `[1] 6581` until the user's request of 2026-10-12, #342):

```
Edit  Test  Debug  Remove
Play on  Auto | 6581 (Socket 1) | 6581 (Socket 2) | 6581 (Socket 3) | 8580 (Socket 4)
```

- `Auto`, then one button per socket that has a chip, `<chip> (Socket <n>)`. The current choice
  is drawn held down, in the colours of the top bar's shuffle and repeat. In a narrow
  panel the buttons wrap under the first one.
- A press is #333's command (`Commands::usbSidPlayOn`): it sets `playOn`, saves, and
  the service moves a playing tune at once. The status bar's menu stays, with the same
  choices; the editor's combo is gone.
- The buttons work whether or not the entry is ticked or plays: it is a setting. A
  socket with no chip has no button, except the one `playOn` still names (`no chip
  (Socket 3)`, held down; the automatic choice plays, as since #333). An entry with no socket
  set has no "Play on" line.
- **Tooltips**: the SID's name first when it has one, then what the choice does, then
  that it applies at once and its key.
- **Keyboard** **[PROPOSED]**: with the row selected and the list focused, `0` is Auto
  and `1` to `4` that socket (the keypad too); a socket with no button does nothing.
  Space and the arrows are the player's keys and Tab goes round the lists, so ImGui's
  navigation never reaches a row's buttons: the list has the keys, as it has Enter for
  Edit and Delete for Remove. (The row's Test has no key.)
- A click on any of a row's buttons now selects the row, as #309 meant it to (the test
  for it gave way to the button that took the click).
- The row's facts no longer say `, play on socket 2`.

**The defaults.** The editor has a section **Defaults**, shut while nothing is set and
headed `Defaults (3 set)` otherwise: a table of six kinds of tune with a combo for each
of the tune's SIDs.

| Kind | Combos | Setting |
|---|---|---|
| 6581 tunes | SID 1 | `defaults."6581"` |
| 2SID 6581 tunes | SID 1, SID 2 | `"2sid6581"` |
| 3SID 6581 tunes | SID 1, SID 2, SID 3 | `"3sid6581"` |
| 8580 tunes | SID 1 | `"8580"` |
| 2SID 8580 tunes | SID 1, SID 2 | `"2sid8580"` |
| 3SID 8580 tunes | SID 1, SID 2, SID 3 | `"3sid8580"` |

- A combo shows `Auto` or `8580 (Socket 4)` (the buttons' form, #342), and lists "Automatic" and the entry's fitted SIDs
  as `Socket 4: 8580, R5 3691`. It works on the editor's own copy, so a socket fitted
  a moment ago can be chosen before Save.
- **Stored by the SID's id** (`sids[n].id`), so a rename changes nothing and a SID
  moved to another socket is followed. A SID with no id yet is stored as `#<socket>`
  for the moment; `finishUsbSidDevices()` puts its id there when the entry is saved.
- **A SID that is gone** (its socket set to Not used, or an id nothing has): the combo
  read `Not fitted`, the editor and the row said "...the chosen SID isn't fitted any
  more, so the automatic choice plays", and the plan is the automatic one. Since #420
  (below) the combo reads `Auto` and says why in its tooltip, and neither the table nor
  the row warns; a spare's id is kept, one that exists nowhere is dropped.
- **The other chip model is allowed** (user decision): an 8580 for 6581 tunes. The
  editor says so under the table in the warning colour ("8580 tunes: socket 1 holds a
  6581."). The row says nothing: it is a choice.
- **One SID twice in a kind is refused** **[PROPOSED]**: a combo doesn't offer a SID
  that another combo of its row has. A file edited by hand can still say it; then the
  default isn't used, and the editor and the row say so.
- **Every SID of the kind must be chosen** **[PROPOSED]**: with SID 2 of a 2SID kind
  left on Auto the default isn't used, and the editor and the row say "SID 2 has no
  choice yet". (A half-set default would need a rule for the rest; none was asked
  for.)
- `checkUsbSidDefault()` in core/settings decides all of this and makes the note, so
  the editor, the row and the plan can't disagree.

**The plan**, `planSockets(chips, sockets, playOn, defaults)`:

| "Play on" | The tune | Its SIDs play on |
|---|---|---|
| Auto | Every SID one known model, and a usable default for that model and number of SIDs | The default's SIDs, in order |
| Auto | Anything else: no default, a mixed-model tune, an unknown model, a default that isn't usable | The automatic plan (#310): each SID on the lowest free socket of its own model, then any free one, marked mismatched |
| A socket | One SID | That socket (#333) |
| A socket | 2 or 3 SIDs, with a usable default for the kind | SID 1 on that socket. The others on the default's other SIDs, in its order: the default without the "Play on" socket when it is in it, else without its first SID **[PROPOSED]** |
| A socket | 2 or 3 SIDs, no usable default | SID 1 on that socket, the others by the automatic plan on what is left (#333) |
| A socket with no chip | any | As Auto, with #333's note |

- A default is usable when every SID of the kind has a different fitted socket (on a
  unit with fewer sockets than four, one of those it has).
- **No mismatch for a default**: `SocketPlan::byDefault[chip]` is set and `mismatch`
  isn't, so the status bar item keeps the normal colour, the row has no warning and no
  30 s notice shows. The item's tooltip says `(your default)`, or `(your default; the
  tune's chip is the 8580)`. The service's tune line says `(default)`.
- Examples on the user's unit (6581, 6581, 6581, 8580), with "2SID 8580 tunes" set to
  sockets 4 and 1: a 2SID 8580 tune plays on 4+1 with no warning (the automatic plan
  gives the same sockets, with one); with Play on `6581 (Socket 2)` it plays on 2+1; with
  Play on `6581 (Socket 1)` on 1+4.
- **Mid-tune**, like "Play on": `SchedulerConfig::defaults` differs, and
  `Scheduler::configure()` plans again. Other sockets for the playing tune: abort,
  silence, a `Begin`, the registers on the new sockets, no reset and no reopen (41 to 45
  ms against the simulated unit). The same sockets (another kind's default, or one that
  names what the tune has): nothing is stopped; only the plan's flags change.
- **The rank** is in "Planned for #329" above: an override naming a SID (not built),
  the row's "Play on", these defaults, the automatic plan.

Also:

- **Debug actions**: `usbsid:default:<kind>:<sockets>` for the first entry, with the
  setting's names: `usbsid:default:6581:3`, `usbsid:default:2sid8580:4+1`,
  `usbsid:default:8580:auto`. (`+`, since a comma parts the actions.)
- **Log**: `sid out: 4U: defaults: 6581 on socket 3; 2SID 8580 on sockets 4+1`, and
  `, other defaults` at the end of the service's `new settings` line.
- **A fix on the way**: the editor's notes (a test's result, the measurement) wrapped at
  the edge of a window that sizes itself to its content, so the dialog could open far
  too tall for a frame. They wrap at a fixed width now.
- **Not built**: a default for mixed-model tunes; a default per tune or profile (#329,
  #303); moving a SID to another socket in the editor (still **[OPEN]**); a key for the
  row's Test.
- **Binary size**: no new dependency. The Release arm64 app is 4,764,376 B with it
  (4,731,304 B was the figure of #333).

#### The row since #342: socket labels, the Debug window, the test result

Built on 2026-10-12 (user request of that day, three changes to a HardSID row). The
tests use hand-made statuses and a headless window. The app run for the screenshots
found a HardSID 4U on the machine: the row's Test passed on it, and the entry was ticked
for a moment (opened, Ready, closed). **No tune was played on the unit.**

**Socket labels.** `<chip> (Socket <n>)`: `8580 (Socket 4)`, `no chip (Socket 3)`
(`usbSidSocketShort()`), on the row's "Play on" buttons and as the preview of the
editor's Defaults combos (9.5 em wide, from 6.5). `Auto` stays. The longer wordings
stay: the status bar's `6581 on 4U socket 1`, the menus' `Socket 4: 8580, R5 3691`. Three
fitted sockets no longer fit beside `Auto` in the default layout: the last wraps under
the first, as before in a narrow panel.

**The Debug window.** A **Debug** button on each HardSID row, between Test and Remove,
opens "<name> (debug)" (`Hardsid (debug)`; the name the row shows: the user's, or the
kind's default; "HardSID debug: <name>" until the user's request of 2026-10-12): a
two-column table, one value a line.

| Lines | When there is a value |
|---|---|
| State, Message, Unit, Sockets, Play on, Pitch, Clock offset set, Clock set, Test | Always (the entry's settings and the row's texts) |
| Clock measured, Measured over, Measured offset (ppm against 1 MHz), Gate, Epoch, Tune clock, SID 1 to SID 3 (`6581 on socket 1: R4AR 3789`), Queue (ms), Backlog (records), Unsent (ops), Drift and Trim (cycles), Latency (ms) | While the unit is open (Ready, Playing); the tune's lines only with a tune |
| Scheduler, Writes, Late, Underruns, Busy, Timeouts, Aborts, Dropped, Backlog overflows, Lost, Silences, Resets, Resets skipped, Primes, Device result, Wedged, Stale clock, Opens, Losses, Asleep | While the service drives this entry, also after a loss: the counters say what led to it |

- A line with no value shows `–`; the lines are the same in every state, so the table
  doesn't jump **[PROPOSED]**. "Dropped" and "Backlog overflows" are apart here (the
  health line added them).
- **As data**: `describeUsbSidDebug()` (`apps/flipsid/sid_out_view.*`) makes the
  name and value pairs from the entry and `SidOutStatus`; `src/ui` only draws
  `OutputView::UsbSidDevice::debug`. The app fills it for the entry
  `MainWindow::usbSidDebugDevice()` names and for no other, so a closed window costs
  nothing.
- **Refresh**: the status is copied every loop and drawn with the player's own frames
  while a tune plays, and a change of state asks for a frame, as for the health line.
  The other values (queue, counters, measured clock) change with no change of state, so
  a paused or stopped tune left them as old as the last frame (review of #342). Now,
  while the window is open and the app's window is visible, each loop compares the
  values the unit has with the ones last drawn; when they differ, one frame is asked
  for 250 ms later (`usbSidDebugRefreshTime`, `UsbSidDebugRefresh`), and the look at
  that frame decides whether another follows. So: at most 4 extra frames a second while
  values move, none once they stand still, none with the window closed **[PROPOSED]**.
  - Not covered: a value that changes while the loop sleeps and nothing wakes it (no
    tune, no state change, no input). The service only wakes the app on a change of
    state, message or test; not verified that no counter moves in that case.
- **One window** **[PROPOSED]**, which follows the row whose Debug was clicked last: one
  unit plays at a time. Its ImGui id is `###usbSidDebugTab` whatever the entry, so it
  stays where it was put or docked, and a renamed entry only changes the title. Removing
  the entry closes it.
  - The id was `###usbSidDebug` in the first build of #342 (the morning of 2026-10-12,
    never released). An ini file from that build has a floating place under it, and a
    saved place keeps the window from its default tab (review: seen in the user's own
    ini file). The new id leaves that entry unused, so the first open is a tab after
    Output there too **[PROPOSED]**. The old `[Window][usbSidDebug]` lines stay in such
    a file, unused (ImGui writes back the entries it loaded).
- **Place** (user request, 2026-10-12; it floated until docked before): the first time
  it is ever opened it is a tab of the right column, after Output (`Tune Info | Engine |
  Output | Hardsid (debug)`), and in front. After that the ini file decides: moved,
  floated or docked elsewhere, it comes back there, and nothing forces it back.
  - How: `SetNextWindowDockID(<the Output panel's dock node>, ImGuiCond_FirstUseEver)`
    before `Begin`, which ImGui ignores once the window has saved settings. It is not in
    `panelNames[]`: `layoutKnowsAllPanels()` would then rebuild every saved layout once.
  - The node is the one the Output panel is a tab of. With Output closed (alone, or
    with its group hidden), floating, or its node gone, the window floats, 24 x 46
    em: a tab would bring a hidden column back (review, 2026-10-12; it docked into
    Output's remembered node before).
  - View > Reset Layout puts a window that has a place (open, or closed with one in the
    ini file) back after Output **[PROPOSED]**; one never opened gets it at its first
    open anyway.
- **In the View menu** (review, 2026-10-12; by tab group since #471, 2026-11-13): the
  window is a tab of whatever group its node is, listed by its title ("Hardsidi
  (debug)"), and goes and comes with that group's All like the panels: hidden, it asks
  the app for no values; shown again, its tab is where it was, in front or not. The
  info-side special case (it was part of the side while a tab of the info column) is
  gone with the sides.
  - Opened by `usbsid:debug` while its group is hidden, with a saved place in the column:
    the column comes back with that tab alone. All hides it again, and then brings back
    the panels remembered from before together with it; all of them when none was open.
  - Floating, or docked anywhere else, it is not the side's and stays.
  - Hidden with the side, it isn't kept across a restart (as the window itself isn't),
    and it stays away when its entry was removed meanwhile.
- **The Debug button** (and `usbsid:debug`) opens the window when it is closed and
  brings it in front: its tab is selected when it is docked behind another, and a
  floating one comes to the front. It doesn't toggle: a click with the window in front
  changes nothing; the window's own close button (or the tab's) closes it. The focus is
  asked for on the click's frame only, so the user can go back to Output and stay there.
  The window takes the keyboard focus like any panel brought forward; the player's keys
  work in it as in a panel (tested with F; Space is `handleShortcuts`' like it). The
  device list's keys need the focus back in the list, by a click on a row or Tab: not
  verified (read from the code, the list's keys ask for its own focus).
- It is closed at startup: whether it is open isn't kept across restarts, only where it
  goes **[PROPOSED]**. Not one of the layout's panels and not in the View menu.
- The row's health line is gone: the window has its figures.
- Debug action: `usbsid:debug` (the first entry's window).

**The test result.** The row's Test, and a socket's Test of the editor, no longer leave
a line under the row. The result follows the state on the row's first line, after a
middle dot: `Ready · Test: the unit answers`, `Not connected · Test failed: <why>`,
and while it runs `Test: reading the status…`.

- It goes **30 s** after the result came (`usbSidTestNoteTime`); a running test shows
  for as long as it runs. A new test replaces it and starts the 30 s again (a result is
  new by `SidOutTestResult::serial`).
- A failed result is in the error colour, the others dim.
- `describeUsbSidRow()` decides it, with the result's age passed in
  (`UsbSidRowText::testNote`). The app notes when a result came (`App::updateSidOut()`)
  and asks the frame scheduler for a frame at the 30 s (`requestFrameAt`), as a timed
  notice does: no polling.
- An unticked entry has no state: the result stands alone after the name. Where the
  panel is too narrow for it, it goes on the next line, wrapped **[PROPOSED]**.
- Unchanged: the editor shows its sentence until the next test (`UsbSidRowText::test`),
  and a clock measurement keeps its own line under the row, with its progress and its
  offer in the editor.

#### The null audio device as built (#297)

Built 2026-10-11. Verified by doctest and, in the Debug app, by debug actions with a
working audio device and no HardSID entry. **Not verified**: an audio device that really
fails to open or is unplugged; the path with a ticked entry in the app (the unit was in
use by another flipSID for the whole task); anything on the unit (checklist step 20).
All of it is **[PROPOSED]** unless marked otherwise.

- **What it is**: `AudioOutput::OpenParams::nullDevice` (§2.1) opens miniaudio's null
  device. Its thread takes the ring's audio in real time and drops it, so the read
  position, the audible clock and `SidClock` move as with a real device and the
  scheduler keeps releasing writes.
- **When it opens** (`App::openOutput()`, `App::openNullOutput()`): a real device
  didn't open (the chosen one, and for a lost device also the system default), or was
  lost twice within 2 s (`ReopenPolicy`'s "leave it to the user"), **and** a HardSID
  entry is ticked (`App::sidOutActive()`, whether or not its unit is connected). Also
  when an entry gets ticked while no device is open. It opens at the stream's rate, so
  the ring and the session stay; with no stream yet, at 48 kHz.
- **When it closes**:
  - The user picks a device or presses Try again: every open tries the real device
    first.
  - The system's device list has something new. While the null device runs, the app
    lists the real devices every **2 s** (0.3 ms a time on Core Audio, measured) and
    tries the real device again when the list has a device, or a default, that it
    hadn't at the last look (`NullDevicePolicy`, unit-tested with the time passed in).
    Not on a timer: an open that fails again parks the render thread, which the
    hardware hears as a silence and a restart of its notes. Not while paused: the null
    device is idle-stopped after the grace (§2.1) like any device, and a stopped one isn't looked
    for, so a paused app doesn't wake every 2 s.
  - The last HardSID entry is unticked: the real device is tried, and if it still
    fails the output is closed with its error, as before this task. A tune that "plays"
    with no sound anywhere is the state §2.1 avoids.
- **What the UI shows**: nothing in the error colour, since the tune plays.
  - Status bar: **No audio device** in the warning colour where the sample rate is,
    with a tooltip ("This computer is silent: no audio device could be opened, and the
    tune plays on the SID hardware only…"); a click opens the Output panel.
  - Output panel: the Device box reads "System default (not available)" or
    "Unavailable device"; under it "No audio device: this computer is silent, and the
    tune plays on the SID hardware only." in the warning colour, the open's error in
    dim text, and **Try again**. The null device's name, backend, rate and latency are
    not shown.
  - The log has a warning with the reason, and a line when a real device is tried again.
- **Latency**: reported as one period, 10 ms (480 frames at 48 kHz). By miniaudio's
  code the callback for period k runs when the device's clock reads about (k − 1) × 10
  ms, so the read position leads that clock by 10–20 ms. Nothing is heard on the
  computer, so there is nothing to line this up with; what counts is that the unit
  still sounds P = 30 ms (plus its start latency) after the position the UI shows, the
  same as with a real device. A real device reports 30 ms here (§2.1), so the audible
  clock is 20 ms earlier against the read position on the null device; a switch
  between the two parks the render thread anyway, which shuts the running gate.
- **Timing, measured** (Mac mini M2, macOS 26, 2026-10-11; `AudioOutput` with a
  producer keeping the ring full, the read position sampled every 50 µs for 60 s; the
  built-in speakers at volume 0 for comparison, 15 s):

  | | Null device | Core Audio |
  |---|---|---|
  | Frames a callback | 480 (10 ms) | 480 |
  | Time between callbacks | 10.0–15.1 ms, median 13.3; then two back to back (0.1 ms apart) to catch up, at least 30 times in 4,591 | 8.6–11.4 ms, median 10.0, sd 0.06 |
  | Longest gap | 15.1 ms | 11.4 ms |
  | Read position against a straight line | −9.5 to +5.3 ms, rms 2.9 ms | −1.4 to +0.1 ms, rms 0.05 ms |
  | Rate | 48,000 Hz within 9 ppm (the fit's noise) | within 1 ppm |
  | Underruns | 0 | 0 |

  - **Why it is coarse**: miniaudio's null device waits for each period in
    `ma_sleep(10)` steps, which overshoot by 0–5 ms here, and makes up for it from its
    timer with a period that comes at once. So the rate is right and the times aren't.
  - Its timer is the host's monotonic clock, the one the scheduler reckons the unit's
    position with. A real audio device has a crystal of its own (tens of ppm off is
    common, not measured here), so on the null device the drift trim sees only the
    unit's own clock offset.
  - **What it does to the audible clock**: on top of the 10 ms steps any device gives
    it, the clock wobbles by about −10 to +5 ms, changing direction every 10–30 ms.
    The release bound (audible − P + D) moves by as much, out of a D − P of 70 ms. The
    longest gap, 15 ms, is well inside the stale-clock limit of 50 ms. The drift trim's
    band is ±0.5 ms, so the trim acts most of the time, but by at most 2,000 ppm of
    the time gone by (20 µs in 10 ms), so it can't follow the wobble and the unit's
    timeline stays near the mean. This is **reasoned from the scheduler's numbers, not
    measured**; the scheduler and service tests with a real `Player` have always run on
    this same null device (`Backend::Null`) against the simulated unit.
  - **[OPEN]**: a device thread of our own that sleeps to absolute deadlines (about 40
    lines in `AudioOutput`, no miniaudio device) would bring the wobble down to the
    OS's timer accuracy, if #316 finds on the unit that it matters.
- **In the app** (Debug, Commando muted, the debug actions below): 30,310 ms of
  position in 30,313 ms of the steady clock (31 samples a second apart; position minus
  clock within 23 ms, the position moving in 10 ms steps). The switch to the null
  device mid-tune took 43–55 ms and the one back 30–46 ms, with the ring kept and 0
  underruns. Pause, the idle stop (then 5 s), the start for Play (0 ms) and a seek to
  1:00 all ran on it. With `nulldevice:once` the real device was back 2.0 s later.
- **Debug actions** (`FLIPSID_DEBUG_ACTIONS`, Debug builds): `nulldevice:on` (every
  open of a real device "fails", and the null device opens whether or not a HardSID
  entry is ticked), `nulldevice:off`, `nulldevice:once` (only the next open fails, as
  if the machine listed no device, so the 2 s look finds them and goes back by itself)
  and `status` (logs the state, the position, the steady clock, the device and its
  latency, the frames played and the underruns).
- **Tests**: `audio_output_test.cpp` (the null device from an output on the real
  backends: the device asked for is ignored, the rate rule, the latency, the ring kept
  across a reopen, real-time consumption, stop and start; none of it opens the
  machine's audio), `device_policy_test.cpp` (`NullDevicePolicy`), `player_test.cpp` (a
  player with no device doesn't move; on the null device its position follows the
  clock within 40 ms over 1.5 s), `ui_test.cpp` (what the status bar and the Output
  panel say, read back through ImGui's log capture).
- **Binary size**: the Release arm64 app went from 4,697,624 B to 4,697,640 B (+16 B;
  the new code fits in the segments' padding). No miniaudio code was added.
- **Left to #312, built there** ("Failures as built"): the activity hold against App
  Nap and idle sleep (with the null device no audio stream keeps the app awake); pausing
  the player when the unit is lost while the null device is the only "output".

#### The UPlay and the Uno as built (#304)

Built blind on 2026-10-26 (user decision: nobody at hand has either unit; testers are
asked for reports). Everything here comes from one source, JSIDPlay2's `hardsid.js`
(the vendor lineage again), read on 2026-10-26, and **nothing of it ran on a unit**.

| | 4U | UPlay | Uno |
|---|---|---|---|
| Sockets | 4, all sounding | 2, a relay connects one | 1 |
| SID write command | `(socket << 5) \| reg` | `0x80 \| reg`, whatever the socket | `0x80 \| reg` |
| Power | Its own 12 V supply | Switched by power words | 5 V off until switched on |
| 2SID and 3SID tunes | Play | Skipped | Skipped |

- **The rest of the protocol is the 4U's**: packages, delays, the mode and abort blocks,
  the status. The encoder takes the model (`PackageEncoder(shape, model)`), drops a write
  to a socket the model hasn't, and takes **control words** (`DeviceOp::control`,
  `sidout::controlOp()`) only on a UPlay or a Uno.
- **Power word**: command `0xF0`, data bits 5 V off (1), reset released (2), muted (4).
  On: `F0←4` (5 V on, reset held, muted), 60 ms, `F0←2` (reset let go, unmuted), 10
  cycles. Off: `F0←6` (muted), 60 ms, `F0←7` (5 V off). `hardsid::powerOnOps()`,
  `powerOffOps()`.
- **The UPlay's relay** (`relayOps()`): muted, 60 ms, 5 V off, 30 ms, the relay word
  (`0xA0` for SID 1, `0xC0` for SID 2), 30 ms, `0x80←0` (the coil let go; the same word
  as a write of 0 to `$00`, sent with the chip unpowered), 30 ms, power on as above, then
  the rest of 250 ms, the reference's limit of one switch per 250 ms. The chip is reset
  by it.
- **Where they go**:
  - A Uno is switched on by `HardSidDevice::open()` before the sockets' reset, and off by
    `HardSidOutput::close()` (`HardSidDevice::powerOff()`: sent, not waited for). A UPlay
    is switched off there too; the reference meant to, but a typo keeps its close
    sequence from ever running on a UPlay.
  - `SidDevice` got `liveSockets()` (1 on both) and `connectOps(socket)` (the UPlay's
    relay). The scheduler connects the socket the plan uses when an epoch starts
    (`Scheduler::connectPlannedSocket()`), takes that chip's registers as 0, and counts
    `switches`. While a socket is connected the others count as not set, so no silence,
    reset or volume write meant for them reaches the connected chip. The first tune after
    an open always switches: the relay's position isn't known.
  - A switch is queued behind the halt's silence and before the tune; `prime()` already
    starts a tune behind what is queued, so the first ~250 ms of a tune that moves the
    relay are skipped over (the restore puts its registers in place). Moving between the
    sockets is between tunes in practice: "Play on", the defaults, or another chip model.
  - The socket Test plays its tone after the relay switch.
- **2SID and 3SID tunes are skipped** (user decision, 2026-10-26: skip with an error in
  the status bar rather than play SID 1 alone): the plan says `tooMany` and plays
  nothing; the app skips to the next tune as for an Ultimate's (`App::skipForSidOut()`,
  sharing `skipTarget()` with `skipForUltimate()`), with "Skipped "Title" by Author:
  <entry> plays one SID at a time, and it has 2" in the warning colour.
- **Settings**: kinds `hardsiduplay` and `hardsiduno` beside `hardsid4u`. The arrays keep
  four sockets; those past the kind's count are read as "none" (noted when a file sets
  them), and a "Play on" past them as automatic.
- **Finding the unit**: `SidOutConfig::model` (the kind's key) goes to
  `DeviceProvider::find(port, model)`, which takes only a unit of that model; another
  model of the family at the port reads `OtherModel`: "HardSID Uno, USB 0-1 is another
  model: add it as a device of its own". The transport is opened at the found unit's
  location, so an entry without a port can't open the first unit of another model.
- **The Output tab**: Add device has "HardSID UPlay (USB)..." and "HardSID Uno (USB)..."
  (their tooltips say untested); the editor shows the kind's sockets, a note for each
  ("One SID sounds at a time...", "2SID and 3SID tunes are skipped"), and only the 1SID
  rows of Defaults.
- **The probe**: `--model 4u|uplay|uno` (the found unit's model without it), `relay
  --socket N` and `power [--seconds S]`; `note` on a UPlay switches the relay first.
  Debug actions `usbsid:new:uplay` and `usbsid:new:uno`.
- **Tests** (doctest, no unit): the encoder's bytes per model, the power and relay
  sequences word for word, a Uno's open and close on the mocked transport, the scheduler
  switching only when the plan moves and playing nothing of a 2SID tune, the settings
  kinds, the service finding by model.
- **Unverified, for the first tester**: whether the power and relay words do what the
  reference says; whether the switch pops; whether a Uno needs anything before its first
  open; the timing of the relay; Windows needs WinUSB bound for each model with Zadig.

#### Named SIDs, per-tune choices and several units (#315): design

User decisions of 2026-10-26, from a discussion of how several units share the tunes.
**[PROPOSED]** where marked; the rest is decided. Not built yet.

- **The SID collection**: every named SID fitted in a socket of a HardSID entry (later
  a USBSID-Pico's, #305; an Ultimate's is #414, postponed: it plays the tune itself, and
  which SID a 2SID tune takes there can't be controlled). A SID keeps its id (#329)
  through renames and moves to another socket or unit, so a choice follows the chip, not
  the unit: Grue's three 6581s that sound different are told apart by name.
- **Output devices are physical** (user decision): one entry per unit. A second entry for
  a unit that has one is refused, and "one unit as several entries" (an older
  **[PROPOSED]**, for switching between its chips) goes: per-tune choices replace it.
  Entries are told apart by port. **[PROPOSED]** Add device lists the units that are
  plugged in and have no entry ("HardSID UPlay at USB 0-1.2"), besides adding one by
  model for a unit that isn't.
- **Which SID plays a tune**, highest first:

| # | Choice | Where it is kept | Saved |
|---|---|---|---|
| 1 | The on-the-fly switch (the status bar's menu) | This session | No: until changed or flipSID quits |
| 2 | The playlist entry's SID | The playlist | Yes |
| 3 | The library's, for this subtune | `overrides.json` | Yes |
| 4 | The library's, for the whole tune | `overrides.json` | Yes |
| 5 | The defaults per kind of tune (1SID 6581, 2SID 8580...) | Settings, for the whole collection | Yes |
| 6 | The automatic choice | | |

- **The on-the-fly switch** replaces today's saved "Play on" (#333): a switch moves the
  playing tune at once, holds for the following tunes until changed or flipSID quits,
  and the status bar says it is in force. Next to it, **Save** keeps the choice for the
  playing tune: in the library (global), or in the playlist it was played from.
- **Multi-SID tunes**: the first choice picks the unit; the tune's other SIDs can only be
  SIDs on that same unit, since two units run on clocks of their own. The same holds in
  the defaults.
- **A chosen SID that can't play** (its unit unplugged or unticked, its socket "Not
  used", or not known on this computer): the choices below it decide, with a status bar
  notice the first time. A 2SID tune on a UPlay or a Uno is still skipped (#304).
- **The other chip model** is allowed with no warning: playing on the "wrong" SID is
  normal use.
- **Ids are kept** in playlists and the library even where nothing has them, so settings
  and playlists copied to another computer work once the unit is moved there, and shared
  playlists carry their choices. Whether an import should ask about them: #415.
- **Several units**: every ticked unit that is plugged in is open; each tune plays on
  the unit of its SID, and the others are silent. One tune on several SIDs at once
  (mirroring, for recording or comparing) is #413, later.
- Mirroring and Ultimates aside, the aim is the best listening experience first.

#### Named SIDs and per-tune choices as built (#315, first part)

Built on 2026-10-26: everything of the design above on one unit at a time. Several
units at once, entries per port and Add device listing the plugged-in units are the
second part, not built.

- **The collection**: a fitted SID stays in its socket's element (`UsbSidInstalled`:
  id, name and now **notes**); one that isn't fitted is a **spare**
  (`Settings::usbSidSpares`, `usbSid.spares` in the file). `keepUsbSidCollection()`
  (`apps/flipsid/sid_out_view.cpp`) keeps every SID once after any change: a SID put in a
  socket leaves where it was, a fitted one leaves the spares, and one taken out (socket
  "not used", entry removed) becomes a spare with its name and notes.
- **Choices**: `TuneOverride::sids` (whole tune) and `subtuneSids` (per subtune, which
  wins) in `overrides.json`; `PlaylistEntry::sids` in playlists. By id, kept whether this
  computer knows them or not.
- **How a choice reaches the unit from the first note**: the stream's Begin carries the
  tune's tag (FNV-1a of its MD5's hex digits, `sidout::tuneTag()`) and its subtune, in
  two of chip 0's snapshot records, whose `arg` otherwise repeats the clock. The app
  resolves every choice to this unit's sockets (`sidOutTuneChoices()`: the playing
  entry, the playing playlist's entries, the library per subtune, per tune) into
  `SchedulerConfig::choices`; the scheduler looks the Begin's tune up there (its subtune,
  else 0 for the whole tune). The list is made again when the library's choices, the
  playing playlist or its entry change, and right before a load, so a tune doesn't start
  on the old SID and move. A choice's first SID must be fitted on the unit, else the
  whole choice falls back; a later SID that isn't is left to the plan.
- **The plan**: a choice puts SID 1 as "Play on" would and the others on their chosen
  sockets, trading sockets with the plan where needed, whatever the models
  (`SocketPlan::chosen`: no mismatch warning). The on-the-fly "Play on" goes before it.
- **The on-the-fly switch**: the row's "Play on" and the status bar menu are no longer
  saved (`playOn` dropped from the file; an old file's is let go of). The status item
  ends in "— switched" while it is in force. The menu's **Save for** ▸ This Tune
  Everywhere / This Subtune Everywhere / This Playlist Entry stores the SIDs the tune is
  on now and lets the switch go, so nothing moves.
- **The menus**: "SID ▸" in Override Everywhere (a whole tune in the Browser and
  Search; a subtune row or a playlist entry for that subtune) and in Override in This
  Playlist: Automatic, then every named SID with its model and place (notes in the
  tooltip). A multi-SID tune gets "SID 1 ▸", "SID 2 ▸"...; the later ones list only the
  first one's unit, and a unit change clears them.
- **The SID Chips window** (View > SID Chips, and "SID Chips..." in the Output tab; user
  decision: a window of its own): every SID with model, where it is fitted, notes and the
  number of songs and entries set to it. A click on the number lists them; a song shows
  in the Browser, an entry in its playlist. Edit (name, model, notes), Remove (asks; a
  fitted SID leaves its socket empty), New SID... (a spare). It says when two or more
  SIDs of a model have no name.
- **The unit's editor**: each socket picks Empty, New 6581, New 8580, a spare or a SID
  from another socket or unit (which moves here with its name and notes); the same
  naming hint. Model, notes and the defaults are edited in SID Chips.
- **Reset Override** has "SID Everywhere" (the whole tune's and every subtune's choice)
  and, for playlist entries, "SID in This Playlist"; "All" takes them too.
- **The defaults per kind of tune are the collection's** (`Settings::usbSidDefaults`,
  `usbSid.defaults` in the file): by SID id, whichever unit the SID is in. A file from
  before, whose entries had their own, gives the collection the first entry's that has
  any. Every entry keeps a copy in memory (`syncUsbSidDefaults()`), so the plan and the
  checks work as before; entries don't save one. They are set in SID Chips' Defaults
  table (open by default): every fitted SID for SID 1, SID 2 and 3 only on SID 1's unit,
  each SID once; a default whose SID isn't fitted is said and falls back. The unit's
  editor points there.
- Debug action `sidchips`. Tests: the markers' tag, the files' choices, the scheduler
  with choices (from the first note, subtune before whole tune, a move for the playing
  tune, 2SID choices across models), the precedence, the collection kept whole, settings
  with notes and spares.

#### Defaults whose SID isn't fitted (#420, user report 2026-10-26)

After removing a HardSID entry, deleting its SIDs in SID Chips and adding the unit again,
the SID Chips defaults read `Not fitted` for the kinds the user had set: they still named
the deleted SIDs (deleting a SID left the defaults alone), while the new entry's sockets had
new SIDs with new ids. The plan already played those kinds as automatic.

- **Deleting a SID clears the defaults that chose it** (`pruneUsbSidDefaults()`, from the
  SID Chips window's Remove), and so does **reading settings** that name a SID in no
  socket and no spare: such a file (the user's) heals itself, with a note in the log.
- **A spare's choice stays**: when the chip is fitted again it plays there again (#315).
  Until then the combo reads `Auto`, its tooltip says "<name> isn't fitted, so the
  automatic choice plays. It plays here again once it's fitted.", and neither the note
  under the table nor the Output row warns of it: it isn't a problem.
- The HardSID editor's "Defaults per kind of tune: in SID Chips." line, left from before the
  defaults moved, is gone.
- The automatic plan already prefers a socket of the tune's model, so #420's first idea
  ("fall back to the same model, else any") needed nothing more.
- Not explained: a spare the user deleted (`5855fbe8`, 22:46:07) was in the settings file
  afterwards. Maybe a first-use bug; not reproduced.

#### Several units as built (#315, second part)

Built on 2026-10-26, without a second unit to try it on. **One unit plays at a time**:
a tune is never split between units (their clocks differ), so instead of every ticked
unit open at once, the service drives the unit the playing tune needs and changes unit
between tunes. The others stand by. (The design's "every ticked unit open" is
**[PROPOSED]** changed to this: one claim at a time, a unit switch costs its open, about
0.1 s, at the start of a tune on another unit.)

- **Where a tune plays**: the scheduler's plan is `SocketPlan::elsewhere` (an entry id,
  nothing plays here) when the tune's choice is on another ticked unit
  (`TuneChoice::unit`), else when its kind's default's first SID is on one
  (`SchedulerConfig::defaultUnits`), else, for a tune with nothing chosen, when the
  driven unit isn't the first ticked (`automaticUnit`). The on-the-fly "Play on" keeps
  every tune where it is. The app sees `elsewhere`, drives that entry
  (`App::sidOutWanted_`, `chooseSidOut(devices, preferred)`) and the tune starts there
  with a Begin. A choice on a unit that isn't ticked falls back.
- **One entry per unit**: an entry is its unit by USB port. One without a port takes the
  first unit of its model that no other entry names (`SidOutConfig::taken`,
  `DeviceProvider::find(port, model, taken)`) and gets the port it was found at
  (`SidOutStatus::location`), without a reopen. The editor shows the port, with **Any**
  to let go of it, and won't save a second entry for a port another entry has.
- **Add device** asks the service for the units plugged in (`requestUnitList()`,
  `DeviceProvider::list()`, opening nothing) and offers the ones no entry has ("HardSID
  UPlay, USB 0-1.2..."), besides adding one by model.
- **A unit that isn't plugged in gets no tunes**: the service keeps the list of units
  plugged in (at its start and at every unit that comes or goes), and the app counts a
  ticked entry whose unit isn't in it as unticked when it decides where tunes go, so a
  tune set to a missing unit's SID falls back instead of waiting for it. A driven unit
  that isn't there (not connected, in use, failed) for 3 s: the app tries the next
  ticked one.
- **The status bar's switch** lists the other ticked units' sockets too: picking one moves
  the tune to that unit, and it holds there like any switch.
- Rows: a ticked entry that isn't driven is "Standing by", "Plays the tunes set to its
  SIDs; <the driven one> plays now".
- Tests: the scheduler's elsewhere (choice, default, automatic, Play on), the driven
  unit and the others' share, a choice on another unit, the location and the port
  filled in without a reopen, the unit list.
- **Not tried**: two units on one computer. Untested by the user too: a unit switch's
  click or gap, two units of one model.
- **Before the user's event** (#424, 2026-10-27; two 4U Studio Editions, Windows or
  macOS): a test of the real provider over a fake host with two 4Us
  (`makeHardSidProvider(UsbHostFactory)`): each entry's port gets its unit, the next
  entry between tunes another transport onto the other unit, an entry with no port skips
  the one another names, and a unit the system refused (Code 10) is NoBandwidth without
  taking the other's place. A soak of the whole chain past 65,536 packages (half an hour
  of a tune), which fails with #423's fill rule. An evening on two simulated 4Us (the
  real scheduler and driver, a fake clock): twenty tunes of 20-49 s alternating between
  the units, each a new epoch ended by its song length, a unit change silencing and
  closing the other first, a pause in one; every tune plays on its own unit with no
  underrun, late write or restart, in about 0.5 s of test time. The simulated unit now
  takes the abort and mode blocks as the 4U does. **[UNVERIFIED]**: two 4Us on one
  controller may not both get their bandwidth (about 576 bytes a ms each, near a
  full-speed share), so the help, the READMEs and the bandwidth message name a second
  HardSID, and the event checklist in docs/hardsid-usb.md puts each on its own
  controller or hub.

#### Protocol as we will implement it

"Both" is the vendor-derived code and the capture; "Ours" is this design's own choice;
"Measured" is the user's unit on 2026-10-10 (`docs/hardsid-bringup-log.md`).

| Item | Value | From |
|---|---|---|
| Identity | VID 0x6581; PID 0x8580 (4U), 0x8581 (UPlay), 0x8582 (Uno) | Vendor code, the driver's `.inf` |
| Descriptors | bcdUSB 2.00 at full speed, class 0xFF/0x00/0xFF, 1 configuration, interface 0, bcdDevice 0x0001, no serial string, self-powered, 210 mA | Capture |
| Endpoints | Bulk OUT 0x02 and bulk IN 0x81, 64-byte packets. Isochronous 0x04 and 0x83 unused | Both |
| Word | 2 bytes: data, then command | Both |
| SID write | `command = (socket << 5) \| reg`, socket 0–3, reg 0x00–0x18 | Both |
| Delay | 0: nothing. Below 256: `n EE`. Low byte 0: `hi EF`. Otherwise `hi EF` then `lo EE`. At most 65,535 a pair; longer delays are split | Vendor code |
| Delay floor | Every `EE` word we send is at least 4 cycles, split remainders and the low word of a hi/lo pair included: 1–3 cycles are sent as 4 (0x0102 becomes `01 EF 04 EE`, not `01 EF 02 EE`) and the padding is repaid from later delays | Ours, from the vendor notes: "never use delays shorter than 4 cycles" |
| Write floor | The whole delay before a write is at least 6 cycles: 1–5 are sent as 6 and repaid like any padding. `ClockAdapter` keeps writes 6 device cycles apart, so the encoder's rule is a backstop | Measured (runs 14–16): 4 cycles and a write run as 6, 5 as 6, 6 and more exactly; a delay word with no write after it is exact from 4; `01 EF 04 EE` and a write is exact |
| Write gap | At least 4 device cycles between writes, whatever the sockets: all four share one timeline | Vendor notes |
| Package | 512 B, one slot of the device's ring. A hi/lo delay pair never straddles two | Both |
| Shape A | Up to 254 words, one `FF FF`, zeros | Ours. The vendor flushes a part-filled buffer this way, but rarely |
| Shape B | Exactly 256 words and no `FF FF`: delays are split into words of 4 cycles or more to fill it (so 1,024 cycles at least) | Ours |
| First word | Never `FF FF`, except in the two blocks below: at the start it is a command (`FF FF 00 00` means "set mode 0"), elsewhere an end marker | Vendor code |
| Mode block | `FF FF 01 00` + zeros; poll the status word at 0x1E for 0x0081. Skipped when `(sysMode & 0x0F) == 1`. When it is sent and `pkgCount != 0`, the abort goes first: the vendor's `setmode` aborts before the block, so a mode block never enters a queue that isn't empty | Both. Measured: 0x0081 read 3.2 ms after the block |
| Abort | `FF FF FF FF` + zeros, **only when `pkgCount != 0`** or the cursors or the reckoning say something is queued (`pkgCount` wraps to 0 after 65,536 packages: #423); then poll `pkgCount` to 0, with a timeout. `pkgCount != 0` means "something was received since the last abort or mode block", so an idle warm unit gets the block too | Both. Measured: 0xFFFF at once, 0 after 6–12 ms, the mode stays 0x0081, harmless on an idle unit |
| Status (64 B, little-endian) | 0x18 `pkgCount`, 0x1A `playCursor`, 0x1C `circBuffCursor` (both 0x2000–0x3E00, in steps of 0x200), 0x1E `sysMode` | Both |
| Status, what the words mean | `pkgCount`: a **running count** of packages received since the last abort or mode block; it never goes down by itself. `playCursor`: the slot of the package that is **executing, or was executed last** (it stays there when the unit runs empty). `circBuffCursor`: where the next package lands; it moves at once. A cold unit reads both cursors 0x2000; a unit that ever received anything reads one slot apart when idle, for good. The abort block takes a slot itself, and after the mode block on a cold unit `play` read 0x3E00 with `circ` 0x2000 | Measured (runs 5–10). The first draft took `pkgCount` for the packages pending, and run 6 stopped at 8 for good |
| Packages in the unit | `((circ − play) & 0x1FFF) / 0x200`, the executing one included. 1 means "one executing, or none": only time tells those apart | Measured |
| Device ring | 8,192 B = 16 packages. Free: `play < circ → play + 0x2000 − circ`; `play > circ → play − circ`; equal → 0x2000, so full reads as empty | Vendor code |
| Fill rule | Send `n` packages only while packages in the unit + `n` ≤ 8 (the vendor's busy threshold), and while the queue is under D. Not by `pkgCount` at all: it went "never while 0xFFFF", which the 65,535th package since the last abort also reads (16 min 22 s of play), and the unit then stopped for good (#423, 2026-10-27). The driver's own abort is polled to its end before anything else goes. A 2,048-byte transfer is four packages: only with 4 or fewer in the unit. An idle unit counts as holding one, and the first package takes that place | Ours, on the measured cursors (changed 2026-10-10; it went by `pkgCount` ≤ 7) |
| Reckoning | Each package sent gets an end time on the host clock as if the unit ran at 1 MHz. It tells an idle unit from one executing its last package ("queue empty" is at most one in the unit and nothing pending by the reckoning), and it is a second fill limit: nothing is sent while 8 are pending by that count. The cursors' distance is taken modulo the ring, so a status that read low couldn't otherwise be told from room (item 17). On by default; `OpenParams::reckonGuard` (added with #298). Every status read corrects the end times by the cursors, since the unit isn't at exactly 1 MHz: later without limit when it is behind, earlier by at most 1/128 of the time since the read before (2 ms at most) when it is ahead, so one wrong status can't talk the limit away (added 2026-10-10; shown by tests, not on the unit). The count starts from nothing at every claim: a unit that was power-cycled while closed shows only as a fresh device, and an old count of 8 against a unit that reads empty would hold the open sequence's reset back | Ours |
| Partial send | A transfer that stops after 1–511 bytes: send exactly the rest of that package. If that fails: Failed, close, and reopen with the whole open sequence. A transfer that reports its whole length is complete whatever its result (a timeout can fire as the last packet is acknowledged), so the rest is never empty: no zero-length packet is ever sent, since no source shows what the unit does with one. Whether macOS needs a clear-halt after a timeout is unverified | Ours |
| Timeouts | 250 ms a transfer, 500 ms a poll loop, 2 ms between two polls. Reading and setting the configuration and the claim have none: neither libusb's calls nor IOKit's take a timeout (#298) | Ours |
| Vendor-shape flush | Full packages go four to a 2,048-byte transfer; a flush sends what is closed as a shorter transfer (512–1,536 bytes) with no padding. What the vendor pads a flush with is unknown (#298). A flush at 255 words is filled to 256 as in shape B, so `FF FF` is never a package's last word (item 1 below: it may swallow the word after it) | Ours |

- **Which shape**: the probe decides (checklist step 6). Shape A first. If it misbehaves
  at our rates, shape B; if that does too, the vendor's way: 2,048-byte transfers with
  `FF FF` only on a flush, and a larger P and D. The codec has all three from the start.
- **Opening**: read the configuration and set it to 1 only if it isn't; claim interface
  0 (never detach a kernel driver; `ACCESS` means another program has it and isn't
  retried, and neither is `BUSY`, which Linux reports for the same thing; any other
  claim error is tried 3 times, 20 ms apart: #298); read the status; if the mode isn't
  1, abort when `pkgCount != 0` and then send the mode block (the vendor's order; changed
  2026-10-10 after a review, the first draft sent the mode block first); abort if
  `pkgCount != 0` (still, or with the mode set already); reset every socket that has a
  chip set. The reset is tried again after Busy or a lone timeout, for the 500 ms of a
  poll loop.
- **Silence and reset are our own** (user decision, 2026-10-10), derived from how the
  SID works, so the binary stays GPL-2.0-or-later. Not tried by ear yet:
  - *Silence*, per voice: attack/decay and sustain/release to 0 (the fastest rates: a
    release of about 6 ms), then the control register with only its gate bit cleared,
    so the envelope ramps down instead of clicking. 40,000 cycles later: frequency 0
    and control 0, which stops a 6581 leaking the waveform at envelope 0. The volume
    register `$18` is left alone, because a volume step clicks on a 6581; it is zeroed
    only on quit and when a unit is opened.
  - *Why 40,000 cycles*: the envelope's rate counter has 15 bits, so after a rate
    change it can run up to 32,768 cycles before it matches again (the ADSR delay bug);
    plus about 6,000 for the release, rounded up.
  - *Reset*, once per new subtune: the silence, unless the `chip` image says the
    socket is silent already (after a stop or a pause, or because the hold has just run
    it); then per voice the test bit (`$08` in the control register), which zeroes the
    oscillator so that every start has the same phase, as the emulation's has; pulse
    width and the filter registers `$15`–`$17` to 0; control 0. That is 15 writes a
    socket.
  - *Why no second wait*: the test bit zeroes the oscillator at once, and it stays set
    for the 9 pulse-width and filter writes anyway (72 cycles or more). The one thing a longer
    hold could do is restore a noise register that a tune locked, and by reSID's model
    that takes about 58,000 cycles on a 6581 and 9.8 s on an 8580: too long for a tune
    start. So a locked noise register isn't restored. (The draft waited another 40,000
    cycles here, which bought nothing and made the reset 80 ms or more.)
  - Registers `$19`–`$1F` are never written, by flipSID or by the probe; writes are 8
    cycles apart; neither sequence is pitch-corrected.
  - Using ACID64's sequences instead is a possible later option (#307). ACID64 is
    GPL-3.0-or-later, so that has a licence question to settle first.

**To verify on the hardware** (Open questions points here; 17 items). **Answered** marks
what the runs of 2026-10-10 settled; the rest is open:

1. `FF FF`: an end marker, or an escape that swallows the next word, even across packages.
   **Answered**: an end marker in shape A (`FF FF`, then zeros), 1,000 packages (run 9).
   `FF FF` as a package's last word was never sent.
2. Shape A at 67–125 packages a second: a third-party note reports a wedge that only the
   power switch cleared, with repeated `FF FF` padding. **Answered for 5 s**: 200
   packages a second, no wedge (run 9). The 60 s and 10 min runs are open.
3. The cursor step (0x200 in the capture, 0x100 in third-party notes); what `pkgCount` counts.
   **Answered**: 0x200 a package; `pkgCount` is a running count of packages received
   (runs 6–8).
4. Whether a status read is live, or a packet armed earlier. **Answered**: live; a read
   right after a send shows `circBuffCursor` moved (run 7).
5. Underrun: notes hang, timing resumes, nothing wedges.
6. Abort: its time, and the mode afterwards. Never sent to an idle device.
   **Answered in part**: 6–12 ms until `pkgCount` reads 0; the mode stays 0x0081; an
   idle unit takes it without harm, and gets it at nearly every open (runs 8, 10).
   Cutting a sounding note with it is open (step 10).
7. Whether the first claim needs `SET_CONFIGURATION` (libusb's Darwin claim sets it
   itself), and whether setting it resets the unit. **Answered for macOS**: a cold unit
   is unconfigured and needs it once; the setting outlives the close (runs 2, 3).
   Whether setting it again resets the unit is open: we never do.
8. No "arming" writes for MOS chips: the capture's are ACID64's ARMSID and FPGASID setup.
   **Answered for 6581s**: sockets 1 and 2 sounded with none (run 11). The 8580 in
   socket 4 wasn't heard yet.
9. That the SIDs run at 1 MHz, and this unit's offset in ppm. Open: run 9's figure isn't
   a measurement (`docs/hardsid-usb.md`, "Run 9's clock figure").
10. Whether a delay command costs a cycle itself; whether the first delay after idle counts.
    One hint, unverified: the play cursor left the first package after an abort (one
    5,000-cycle delay) within 1.2 ms (run 9). The priming's throwaway `04 EE` covers it.
11. ~~Whether 4 cycles between writes is enough, or 8.~~ **Measured (runs 14–16): 6.**
    A delay and its write take 6 cycles at least; closer writes put the unit behind by
    the difference (2 ppm of tempo per write a second at 4 cycles). Whether a second
    write 4 cycles after the first is *lost* is a different question, still for `gap`.
12. The start latency, from the end of a bulk OUT to execution.
13. The 40,000-cycle settle, and whether a reset between tunes is needed at all.
14. Whether notes drone on after an unplug, or while the Mac sleeps (the unit has its own
    supply).
15. Status bytes 0x12 (0x2000) and 0x16 (0x07D0), and the echo at 0x20–0x3F. 0x12 and
    0x16 never changed. 0x20–0x3F fit the first 32 bytes of the ring's first slot in
    every dump (0xFF when cold and after an abort): inferred, not tested on purpose.
16. Which channel each socket is on (manual: SIDs 1 and 3 right, 2 and 4 left). Not
    checkable on the user's speaker; it needs headphones.
17. **Not tested**: a bulk OUT to a full ring. The fill rule never gets there, and it
    could execute garbage as writes, or wedge.

#### Clock, tempo, pitch and drift

- **Device clock**: 1 MHz, fixed, with no command to select another. Measured on the
  user's unit since: −46 ppm, good to about ±66 (run 19, `drift` for 10 minutes); the
  editor's Measure does the same in the app (#311, "Pitch and calibration as built").
  The capture
  measured 999,718 delay cycles a second (−282 ppm) on someone else's unit: a rough
  figure, from 42 packages over 7.8 s with single packages between 984,000 and
  1,002,000. So the
  device's `clockHz` is a **calibrated value**, 1,000,000 × (1 + ppm/10⁶), with the ppm
  stored per entry, 0 until the user measures or types it (#311; the first plan had the
  probe seed it). That the SIDs' clock pin runs at the same rate as the delays is
  unverified: step 16's beat against the emulation is the check.
- **Tempo is always corrected**: `deviceCycles = c64Cycles × clockHz / c64Hz`, with an
  exact 64-bit fractional accumulator. Uncorrected, the device would get through PAL
  time 1.5 % faster than the emulation makes it.
- **Pitch correction**, an option, on by default: `Fn' = min(0xFFFF, round(Fn × c64Hz /
  clockHz))`, from the exact rationals (PAL 17,734,475/18, NTSC 14,318,180/14).

| Clock | Hz | Delay factor | Frequency factor | Pitch uncorrected |
|---|---|---|---|---|
| PAL | 985,248.611 | × 1.0149723 | × 0.9852486 | +25.73 cents |
| NTSC | 1,022,727.143 | × 0.9777779 | × 1.0227271 | −38.91 cents |

- **How**: a 16-bit frequency shadow per voice. When the scaled high byte changes: high
  byte, 6 cycles (the write floor), low byte; the 6 cycles are repaid like any padding.
- **Check values** (arithmetic): PAL A4, Fn 7493, becomes 7382, which is 440.00 Hz at
  1 MHz; uncorrected it is 446.6 Hz. NTSC Fn 64079 maps to 0xFFFF; higher values clamp.
- **"Raw registers"** (correction off): the tune's own values, sharp or flat as above.
- **Not corrected**: envelope rates (PAL 1.5 % fast, NTSC 2.2 % slow); the ADSR bug and
  hard-restart timing relative to the writes; test-bit and oscillator-phase digis; the
  brief wrong pitch between the two frequency bytes; up to 1 LSB of rounding.
- **Right with correction on**: the filter cutoff relative to the notes, pulse width,
  noise pitch, the `$D418` digi sample rate.
- **Drift** (in the first version): the audio device's clock and the 4U's crystal
  differ. The scheduler compares where the device should be (audible − P) with where
  its status says it is, and trims the next delays by a bounded amount, in **both**
  directions, ignoring errors inside one package. The calibrated ppm keeps that trim
  small; a later task (#316) only tunes it. Every `Begin` and every underrun primes
  again.
- **Native 1 MHz** (cycle-exact, PAL tempo +1.5 %) doesn't fit ring pacing. **[OPEN]**

#### Sockets, chips and profiles

- **Nothing detects the chips**, in any source: the user sets each socket to 6581, 8580
  or not used (empty, or not cabled). A new entry has all four unset and can't play
  until they are set. The user's unit: 6581, 6581, 6581, 8580 (user decision,
  2026-10-10).
- **Outputs**, from the manual (read through a summariser, not checked word for word):
  the mixed output is a mono sum of all SIDs; dry jack 1 carries SID 1 on the right and
  SID 2 on the left; dry jack 2 carries SID 3 on the right and SID 4 on the left.
- **`planSockets(chips, sockets, playOn)`**, a pure function giving each chip's socket,
  and warnings. Built as `planSockets(chips, sockets)`: first on one pair (#308), since
  #310 on all four sockets by the default of "The transport as built", which is what
  runs; `playOn` since #333 ("The status bar and the SID switch as built"); the
  entry's `defaults` since #334 ("Play on in the row and the defaults as built"). It has
  no pair preference yet (#313). A chip of an unknown
  model takes the lowest unused socket and is no mismatch. The first plan's full rules,
  of which 2 isn't built and 1 and 3 differ as that section says:
  1. One chip: the fixed "Play on" socket; otherwise the lowest socket of its model;
     with none of its model, the lowest set socket, with a "model mismatch" warning.
  2. Two chips: both sockets of one jack (1+2 or 3+4) when the models allow, with chip 1
     on the left one (socket 2 or 4), as in the emulation's stereo mix. On the mono
     output the order makes no difference.
  3. Otherwise each chip, in creation order, takes the lowest unused socket of its
     model, then any other unused socket with a "model mismatch" warning.
  4. More chips than sockets: those that fit play, the rest are dropped, and a 30 s
     notice says so. The tune isn't skipped.
- **In two steps** (the user, 2026-10-10: two SIDs at a time first). First the plan for
  one cabled pair: rules 1, 3 and 4 on two sockets, which covers mono and 2SID tunes.
  Then the general plan (#313): all four sockets, the pair preference, 3SID tunes and
  "Play on".
- **On the user's unit now** (corrected 2026-10-10): sockets 1 and 2 (both 6581) are
  heard, and 3 and 4 are set to "not used" while their jack has no plug. A 6581 tune
  plays on socket 1; an 8580 tune has no match and plays on a 6581 with the mismatch
  warning, until the plug is moved (then 3 = 6581 and 4 = 8580 are heard, both models).
  What follows describes that other jack: A 6581 tune plays on socket 3 and an
  8580 tune on socket 4, its only match, so both models are heard without replugging. A
  2SID tune takes both: its first chip gets the socket of its model and the second is
  mismatched, with the warning. A 3SID tune plays two chips and drops the third. With
  the plug moved to the other jack (1 and 2 set, 3 and 4 not used): 6581s only, a 2SID
  6581 tune on both, and 8580 tunes mismatched.
- **Left and right** can't be judged on the user's speaker, so the probe plays one
  socket at a time and names it.
- **Profiles**: the profile's model picks the socket, through the forced chip model. No
  new profile field in the first version; a per-profile socket can follow #189.

| Profile or output setting | On SID hardware |
|---|---|
| Model | Used: picks the socket |
| Filter on/off | Used: the masked `$17` reaches the chip |
| Clock (global, or the header's) | Used: the tempo and pitch factors |
| Engine and its values, chip preset, sampling, dither, passband, external filter | Ignored; they still shape the emulation |
| Digi boost, gain, the stereo mix | Ignored |
| Volume and Mute | Ignored |

#### USB transport and per-platform setup

- **macOS uses IOKit directly, not libusb** (decided 2026-10-10 after run 3; §10).
  libusb 1.0.30's interface claim panicked the macOS 26.6.2 kernel with the 4U: a data
  abort in IOUSBHostFamily at `GetEndpointPropertiesV3`, which libusb calls for every
  endpoint when it claims an interface (run 0). `src/hardsid/transport_iokit.cpp`
  implements the same seam (`UsbTransport`, `UsbHost`) on IOUSBLib:
  - No pipe property query of any kind; pipe numbers come from the order of the
    endpoint descriptors (pipe 1 = 0x81, pipe 2 = 0x02). This must stay so.
  - Asynchronous transfers with kernel timeouts, so a timed-out send still reports its
    byte count (the partial-send rule).
  - The device list comes from IOKit's cached descriptors and opens nothing; only the
    HardSID is ever opened. Matching is on every USB device with the vendor checked by
    us (a dictionary with `idVendor` alone finds nothing).
  - `FLIPSID_USB_JOURNAL=<file>` journals every IOKit call with a full sync, as a crash
    trail for bring-up; never on a playing path.
  - So the macOS binary doesn't link libusb. Which endpoint the query fails on, and
    whether other macOS versions panic too, isn't known.
- **libusb 1.0.30** on Linux and Windows, LGPL-2.1-or-later, linked statically
  (approved: user decision, 2026-10-10). Tag `v1.0.30`, commit `87a5563`,
  cloned into `lib/libusb/` and pinned in both fetch scripts from the user's mirror
  `extlib/libusb` (rows added 2026-10-10).
- **Done** (#291, 2026-10-10): the wrapper `lib/cmake/libusb/CMakeLists.txt` (target
  `ext::libusb`) with one hand-written `generated/config.h` that picks the platform per
  compilation (the universal build compiles both slices in one configure); logging off;
  the root `CMakeLists.txt` entries; a note in `lib/info.txt`; the size measurement
  (below). Built on macOS only, arm64 and x86_64.
- **Still to do**: the externals named in `tests/smoke_test.cpp` and the inert
  `.gitlab-ci.yml`. The licence notice comes with #243. Not libusb-cmake (a community
  build that vendors libusb and checks at configure time), and no system package.

| Platform | Sources beside `core.c descriptor.c hotplug.c io.c strerror.c sync.c` | Link | User setup |
|---|---|---|---|
| macOS (no libusb: `transport_iokit.cpp`) | The wrapper still compiles `os/darwin_usb.c os/events_posix.c os/threads_posix.c`, unused | IOKit, CoreFoundation | None: a vendor-class device and an unsandboxed app (verified on macOS 26.6.2). Apple silicon laptops ask to allow a new accessory (not this Mac mini). Hardened runtime: unverified |
| Linux | The posix files, `os/linux_usbfs.c os/linux_netlink.c` (no libudev) | pthread | A udev rule for 6581:858x with `uaccess` (#419: in the app's setup help and the package; unverified on a distro) |
| Windows (compiles with MSVC and starts, #350; the 4U opens and plays with WinUSB, Windows 11, from 2026-10-27) | `os/events_windows.c os/threads_windows.c os/windows_common.c os/windows_winusb.c`, `windows_hotplug.c` with `LIBUSB_WINDOWS_HOTPLUG=1`, and `windows_usbdk.c`, which stays in because `windows_common.c` refers to its backend unconditionally | `user32` (for `windows_hotplug.c`'s window); no C standard is set for MSVC, as upstream's project files set none | Remove the vendor driver, reboot, Zadig → WinUSB. The 4U has no MS OS descriptors (Windows' cached `osvc` is `00 00`, 2026-12-13), so Zadig stays needed |

Read in libusb 1.0.30's source, not run. The Darwin rows no longer describe flipSID on
macOS; they stay as the record of what libusb would do there:

| Fact | So |
|---|---|
| The Darwin backend starts a thread of its own at init (`org.libusb.device-hotplug`), blocked in a run loop | One more reason to initialise libusb only when an entry exists |
| Hotplug callbacks can fire inside a synchronous bulk transfer, on the service thread | A callback only sets a flag; the thread acts on it afterwards |
| `libusb_open` succeeds while another process holds the device; the refusal comes at the claim, as `LIBUSB_ERROR_ACCESS` | "Opened" doesn't mean "available"; `ACCESS` isn't retried |
| On Darwin a bulk transfer that times out reports the bytes it did send, and cancelling aborts the whole pipe | The partial-send rule |
| `libusb_interrupt_event_handler` wakes the event wait; it probably doesn't cancel a synchronous transfer (unverified) | The 1 s shutdown budget |
| The only entitlement libusb looks at is for capture and detaching a kernel driver | We use neither |
| A BOS descriptor is for bcdUSB 0x0201 and up; the 4U says 2.00 and is full speed, where the request would stall | We never send it |
| On Darwin, when libusb finds a device (at init, and on every hotplug arrival) `darwin_cache_device_descriptor()` opens it (`USBDeviceOpenSeize`), asks for its device descriptor by a control request with one retry, unsuspends it if that fails, sets configuration 1 if the descriptor looks invalid, and closes it. Every device on the bus, a HardSID included. Whether IOKit puts the request on the wire or answers from its cache is unverified | Starting libusb is not "no contact" with the unit: `probe list`, the second process of step 3 and a list made while another program streams all do this. One more reason to initialise libusb only when an entry exists; the probe's texts say so |
| On Darwin `libusb_get_configuration` returns the value cached when the device was found | In a long-lived process (#262) "set it only if it isn't 1" can go by a stale value, and send `SET_CONFIGURATION` to a unit another program has configured meanwhile, or skip it for one that lost its configuration. To settle with the service |
| On Linux a transfer that libusb cancels on a timeout can still complete in full (`linux_usbfs.c`, the surplus-data path), and Darwin adds a timed-out transfer's bytes | A timeout may report the whole length: that is a complete send, not a partial one |

**Size** (measured 2026-10-10, Release, arm64, from the probe's link map with
`-dead_strip`): libusb 45,237 B, `flipsid::hardsid` 15,977 B, `flipsid::sidout` 3,572 B,
so about 65 KB per architecture for what exists; the scheduler, the service, the tee and
the UI come on top. The earlier estimate was 120–140 KB (§2.5). Details in
`docs/hardsid-usb.md`. Measured before the IOKit transport: on macOS libusb's 45 KB goes
and that transport comes instead (not re-measured).

#### The setup help as built (#419, user request 2026-10-26)

The first try on Linux (Garuda, an Arch Linux) found the 4U on the bus, and Test said
"the system refused to open the unit (USB: access denied)", with nothing saying what to
do.

- **A structured flag, not the message's words**: `DeviceProvider::openRefused()` (the
  HardSID provider's: the device failed with `DeviceFailure::OpenRefused`, so the unit is
  there and the open wasn't allowed). The service publishes it as
  `SidOutStatus::openRefused` (with Failed) and `SidOutTestResult::openRefused`. The row
  text carries `setupHelp`.
- **The row**: with `setupHelp`, the state after the name (**Failed**, in the error
  colour, for an unticked entry's test too: it was **Access refused** there, wrong for a
  Windows unit with no driver, user report 2026-10-27) is followed by a plain
  **Fix...** button (user requests, 2026-10-26: where the eye goes first; the state says
  what's wrong, the button what to do). The reason follows the button on the same line,
  in the error colour (user requests, 2026-10-27: it was only in the button's tooltip,
  which hid it, on Linux too), unless a failed test's note already says it. The button
  opens
  **HardSID USB Help** window at its Access page. So does **Help > HardSID USB Help...**
  (on every system since #421 added a page that matters everywhere).
- **The window** (`ui::HardSidSetupWindow`): only this system's steps (user decision,
  2026-10-26); README.md has every system's. On macOS it says a refused open means
  another program has the unit. Each step is one line saying what it does, then its
  command in a read-only field with a Copy button ("Copied" for 2 s). On Linux, one
  sentence says why (a USB device opens only for a user it was given to), then tabs by
  the distribution's init (user request, 2026-10-26, against a wall of text):
  - **Distros with systemd** (open; Arch, Manjaro, Garuda, Debian, Ubuntu, Mint, Fedora,
    openSUSE): write the `uaccess` rule with `echo '<rule>' | sudo tee
    /etc/udev/rules.d/70-hardsid.rules`, `sudo udevadm control --reload-rules`, `sudo
    udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581`, then Test (replug
    if it's still refused).
  - **Without systemd** (Alpine, Void, Gentoo with OpenRC; not tested): the same with the
    `MODE="0666"` rule.
  - **Undo**: remove the file, reload.
- **The rule**: `SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]",
  TAG+="uaccess"`. One line covers the 4U, UPlay and Uno. `uaccess` gives the device to
  the seat's user through systemd-logind, with no group to join. The file is numbered
  70, under systemd's 73, where the tag is acted on. **Verified** on Garuda (an Arch
  Linux, PipeWire 1.6.8) by the user, 2026-10-26: refused before, Test passed and the 4U
  played after the three commands. The other distributions: not tried.
- **Shipped**: `assets/dist/linux/70-hardsid.rules` goes into the Linux package (a line
  in README.txt's contents), and README.txt and README.md have the steps.
  `ui_hardsid_setup_test.cpp` checks that both READMEs and the file carry the window's
  rule and command.
- **What the READMEs claim** (user decision, 2026-10-26): the 4U "supported, tested" on
  Windows, macOS and Linux, and the UPlay and the Uno "supported, untested". Windows
  (#314, #361) wasn't tested then and has been since: the 4U with WinUSB bound by Zadig,
  on Windows 11 (2026-10-27 below; confirmed by the user, 2026-11-10). The Linux udev
  steps are (Garuda, above). Only the UPlay and the Uno are untested: the user knows no
  one with a unit to try.
- Windows: the Zadig steps of #314, in the window and the READMEs. Zadig's URL is a link
  (ImGui's `TextLinkOpenURL`, opened by SDL_OpenURL).
- **Windows without WinUSB** (found by the user, 2026-10-27, Windows 11, a 4U with no
  driver: Device Manager had it with `CM_PROB_FAILED_INSTALL`): libusb doesn't list the
  unit at all, so the row said **Not connected**, not `OpenRefused` as guessed above.
  Now `UsbHost::driverless()` (Windows only, CfgMgr32: the present `USB\VID_6581&PID_858x`
  devices whose driver service isn't WinUSB) is asked when libusb finds no unit. The
  provider reports `UnitPresence::NoDriver` from `find()`, and lists the unit with no
  location from `list()`, so the app doesn't untick an entry as unplugged. The service
  goes Failed with `openRefused` and looks again every 2 s like an absent unit, so it
  opens once Zadig is done. The row says **Failed**, **Fix...**, "The unit has no
  WinUSB driver." `driverless()` is empty on Linux and macOS. Verified: the
  lookup found the user's 4U (8580) while libusb listed none. After Zadig the 4U opens
  and plays (confirmed by the user, 2026-11-10); whether the row opened by itself,
  without a restart of flipSID, wasn't noted.

#### The dropout warning as built (#421, user request 2026-10-26)

On the user's Garuda machine the HardSID slowed down: the 4U declares two isochronous
endpoints it doesn't use (0x04 OUT 512 bytes/ms, 0x83 IN 64 bytes/ms) in its only setting,
so the controller reserves that bandwidth from plug-in. The Razer USB sound card on the same
root hub then lost its streaming setting about once a second ("Not enough bandwidth for
altsetting 2" in the kernel log), PipeWire moved the stream to another sink and back each
time, and the stalls starved the 4U's feed, which follows the audio clock. The sound card
behind a USB 2.0 hub fixed it (115 s, no underrun).

- **`DropoutWatch`** (`apps/flipsid/device_policy.h`, pure, fake-time tests): audio
  reroutes, 4 within 10 s, and SID-out underruns, 3 within 30 s, each turn a warning on;
  it goes 30 s after the last event. Audio dropouts win over the HardSID's, as their cause.
- **The status bar**: "Audio keeps dropping out" (the tooltip counts the last minute's
  reroutes and, with a HardSID ticked, names the USB bandwidth) or "HardSID keeps running
  dry", in the warning colour. A click opens the **HardSID USB Help** window at its
  **Dropouts** page (`HardSidHelpTopic`): the cause in one paragraph, then the two fixes
  (another USB controller, or a USB 2.0 hub for the sound card), and on Linux `lsusb -t`
  and `journalctl -k -b | grep -i 'not enough bandwidth'` to copy.
- **Local output off with a HardSID ticked uses no sound card** (#421, 2026-10-26): the
  null device keeps the player's time instead, so a sound card that drops out can't starve
  the hardware. `updateNullOutput()` switches when either changes (`nullByChoice_`), the
  null device's probe for a real device is off then, and the Output panel says "Local
  output is off, so no sound card is used while the SID hardware plays." in the dim colour,
  with the device as "System default (not used)" and no "No audio device" warning or Try
  again. The Dropouts page offers it as a third fix.
- **The reroute log**: while the dropout warning is on, a reroute is logged once a minute,
  with how many weren't; other reroutes are logged each time.
- The thresholds are guesses from one machine. Whether other controllers share one budget
  across their root ports, as this one (AMD 500 Series chipset xHCI) does, is unverified.
- **Windows refuses instead** (user report, 2026-10-27; the same machine and ports, the
  4U with WinUSB): no dropouts, but whichever of the two comes second fails. The 4U on
  first: the Razer's open failed "Resource unavailable" and flipSID fell back to the null
  device. The Razer streaming first: the 4U didn't start (Code 10,
  `CM_PROB_FAILED_START`, problem status `0xC000009A` STATUS_INSUFFICIENT_RESOURCES), and
  libusb didn't list it, so the row said "not connected". Unticking the 4U frees nothing;
  its power switch does. **[UNVERIFIED]** that it's the start order (the 4U's start
  against the sound card's stream start) rather than the plug order: read from how USB
  bandwidth is reserved, not tried.
  - `hardsid::unusableUnits()` (`windows_usb.cpp`, CfgMgr32) reports such a 4U as
    `UnusableReason::NoBandwidth`; the provider makes it `UnitPresence::NoBandwidth`, and
    the service fails with `noBandwidthMessage` and `SidOutStatus::noBandwidth` (with
    `openRefused`), so the row's **Fix...** opens the Dropouts page.
  - `hardsid::usbAudioBesideHardSid()` names the USB audio devices (service `usbaudio*`)
    under the host controller of a started HardSID. The app asks once when no real
    audio device opens (not when silent by choice), and the Output panel says "The
    HardSID on the same USB controller as <name> has the bandwidth it needs. Switching
    the HardSID off frees it." with a **Fix...** to the Dropouts page.
  - The Dropouts page on Windows says Windows refuses the second device, and to power the
    HardSID off and on after moving a cable. Linux and macOS: unchanged.
  - Verified: the lookup found the user's 4U as no bandwidth, and after the Razer was
    unplugged the 4U stayed at Code 10 until its power switch (Windows doesn't start it
    again by itself); then it opened. The message says to switch it off and on. The
    sound-card side isn't tried yet.
  - **Not only sound cards** (user request, 2026-10-27): the texts about what takes the
    HardSID's bandwidth (the message, the Dropouts page, the Fix tooltips, the HardSID
    running dry warning, the READMEs) say "another USB device that streams (a sound card,
    headset, microphone or webcam)". The ones about flipSID's own audio device keep
    "sound card". The Output panel's hint still names only USB audio devices: other
    streaming devices aren't looked for.

#### Failures

| Event | Seen by | Result |
|---|---|---|
| Unplugged mid-tune | `Gone` from a transfer, or the hotplug flag | Not connected, with a 30 s notice: "re-plug it, or switch it off if a note still sounds". The player pauses only when nothing else is audible (local output off and no Ultimate active); otherwise the rest plays on. A re-plug joins with `Begin` + snapshot |
| Stuck device (#423) | Primed and playing, nothing sent for 1 s (`schedulerStuckNs`) while every try is Busy | Abort and prime again in the same tick, as a pause and play would; logged with the driver's view of the unit (`SidDevice::stateText()`: `pkgCount`, the cursors, the reckoning). Seen on Windows at 16:22 of Miami Vice: the 0xFFFF fill rule above, 49 s of silence until a pause. A unit that goes on refusing is restarted once a second |
| Wedged device | 3 timeouts in a row, with status reads and sends counted separately (a unit that answers its status while refusing every package is wedged too: #298); or more than one package in the unit with a still play cursor for 500 ms (an idle unit's cursor rests for good, so one package doesn't count), which the device only measures (`cursorStillUs()`) and the scheduler judges, since only it knows how long its packages are | Failed: "not responding: switch the HardSID off and on" (third-party notes: only the power switch recovers it) |
| In use | `ACCESS` at the claim, or on macOS at the open with an owner in the registry: another program, or a second flipSID | In use, naming the owner where the system does. Tried again when the entry is ticked, on a re-plug and at a tune start. Never hangs |
| Stream overflow | A refused write | Counted, `Sync`, shown in the row's Debug window (the health line until #342) |
| Late write | A record older than the device's position | Sent with the minimum gap; counted |
| Stale clock | No fresh `SidClock` for 50 ms while running | Silence; restore when it returns |
| System sleep | The OS's will-sleep notice (macOS: `IORegisterForSystemPower`; unverified) | Silence and close before the sleep; the wake counts as a re-plug |
| App Nap, idle sleep | With the null device no audio stream keeps the app awake | An activity assertion while a hardware stream runs. That macOS would otherwise throttle the 2 ms tick is unverified; step 20 checks |

#### Failures as built (#312)

Built 2026-10-11. The table above stays the design; this is what the code does.
**Verified by doctest** against the simulated unit, a fake provider and a mocked
transport, and the activity hold once in the Debug app (below). **Not verified: anything
on the unit, a real sleep, App Nap itself, another program letting go of the unit.** The
unit was held by the user's own flipSID for the whole task. Checklist steps 20 and 21.

| Event | Before #312 | Built now | Left open |
|---|---|---|---|
| Unplugged mid-tune | Seen by `Gone` or the hotplug flag; Not connected; a re-plug opens the unit and the tune joins with `Begin` + snapshot (#262); one start only (#310) | The 30 s notice; the pause rule; the resume; `SidOutStatus::losses` | A tune *started* with no unit and nothing audible isn't paused **[OPEN]** |
| Wedged device | 3 timeouts in a row in the driver (#298), the still cursor in the scheduler (#308), Failed with "not responding: switch the HardSID off and on", reopened after 250 ms, 1 s and 4 s (#262) | The notice and the pause rule, as for an unplug; a test of each case from the scheduler through the real driver | |
| In use | In use with the owner's name; tried again when ticked, on a re-plug, at a tune start and by the row's Test (#262, #309, #310) | Picked up by itself when the owner lets go, on macOS; the notice when an open unit is taken | No pick-up by time on Linux and Windows: libusb only learns it by a claim |
| Stream overflow, late write, stale clock | Built (#299, #308): counted, `Sync`, the health line (the Debug window since #342); silence and restore | Nothing | |
| System sleep | Nothing: a held note would sound through the sleep (the unit has its own supply) | `SidOutService::suspend()` and `resume()`; `platform::SystemPower` on macOS; a guard for a host that stood still | Windows and Linux get no notice: stubs, **not verified** |
| App Nap, idle sleep | The service thread's QoS (`USER_INTERACTIVE`) only | `platform::ActivityHold` while the unit plays, macOS | Whether macOS throttles the tick without it: **not measured** |
| No audio device | The null device keeps the clock running (#297) | A lost unit pauses the player when the null device is the only output | |

**A lost unit** (`SidOutStatus::losses` goes up: an unplug, a failed call, a wedge,
another program taking it; never for a close that was asked for). `SidOutLossPolicy`
(`apps/flipsid/sid_out_view.h`, pure logic) decides, once a loop:

- **The notice**, 30 s in the status bar (`showTimedNotice()`), by the service's state:
  - "HardSID unplugged: plug it in again, or switch it off if a note still sounds."
  - "HardSID failed: not responding: switch the HardSID off and on."
  - "HardSID lost: in use by flipSID (pid 71004)."
  - "HardSID: the unit dropped out and is being opened again." (the service was quicker)
  - With a pause: "... Paused: nothing else plays the tune."
- **The pause rule**: the player is paused only when the tune plays and nothing else is
  audible: "Play through this computer" is off, or no real audio device is open (the
  null device, or none), and no Ultimate is active. Otherwise the tune plays on.
- **The resume** **[PROPOSED]**: when the unit is open again, "HardSID connected again."
  If the pause was this rule's and still holds, the player plays on ("... playing on.").
  Any play, stop or load by the user in between makes the pause theirs, and nothing
  resumes. Unticking the entry ends the wait; the tune stays paused.
- **The re-plug itself** was built: the open sequence resets the sockets, the scheduler
  drops what the stream held and asks for a `Begin`, and the tune starts once where it
  is heard. Tested again here through the real driver: one prime, no abort, no late
  write.

**In use, picked up by itself** **[PROPOSED]**:

- `DeviceProvider::holder(port)` says who has the unit without opening it: Free, Held
  (with the owner), Absent, or Unknown.
- macOS: `UsbTransport::holder()` reads registry properties only (`idVendor`,
  `idProduct`, `locationID`, `UsbExclusiveOwner`): no plug-in, no device call, nothing on
  the wire. Seen with `ioreg` while the user's flipSID had the unit:
  `"UsbExclusiveOwner" = "pid 71004, flipSID"`. **That the property goes when the
  holder closes the device wasn't watched.**
- The service asks every **2 s** while the state is In use, and only if the system
  named an owner when it got there. Free: the open sequence. Held by someone else now:
  the row names the new one. Absent: Not connected.
- No owner named (a claim refused on Linux or Windows, or a holder macOS doesn't name):
  nothing is asked by time, as before; an open every 2 s against a unit another program
  streams to isn't worth it.
- The service thread woke once a second already while it waits (#262); this adds one
  registry read every 2 s, and nothing while no entry is ticked or the computer sleeps.
- The ways to try by hand still work: the row's Test, untick and tick, starting a tune.

**Sleep and wake** **[PROPOSED]**:

- `platform::SystemPower` (`src/platform`, macOS: `IORegisterForSystemPower` on the main
  run loop's common modes) is made with the service, so not before an entry is ticked or
  tested. Nothing in the app watched for sleep before.
- **Will sleep**: `SidOutService::suspend()`, on the UI thread, inside the notice. The
  service aborts what is queued, silences all four sockets with `$18 = 0`, waits for the
  queue and closes the unit, as when the entry is unticked (45 ms on the simulated
  unit; budget 1 s, and the call waits 0.5 s more at most). A socket test or a clock
  measurement that runs is cut short first. Then the app allows the sleep. A sleep is
  never refused.
- **Asleep**: the service opens nothing, whatever arrives. Its state is Inactive with
  `suspended` set; the row reads "Asleep" (seen only by the debug action).
- **Woke**: `resume()`. As a re-plug: the unit is looked for and opened with the whole
  open sequence, and a playing tune joins with `Begin` + snapshot. Nothing from before
  the sleep is sent: the close emptied the backlog and the open drops the stream.
- **The unit isn't back** within **5 s** of the wake: a loss, with the notice and the
  pause rule. Not at once, because the system brings USB devices back one by one
  (whether the 4U on its hub is re-enumerated at all is **not verified**).
- **The player isn't paused for a sleep**: the audio device stops and starts with the
  system, and the tune goes on from where it was, on the unit too (**not verified**).
- **A host that stood still** without a notice (Windows and Linux, a stopped process):
  when a wait of the service thread comes back 2 s or more late with the unit open, the
  unit is silenced, closed and opened again the same way. That needs a clock that counts
  the sleep: libc++'s `steady_clock` on macOS does (`CLOCK_MONOTONIC_RAW`, from its
  source, not tested); Linux's `CLOCK_MONOTONIC` doesn't, so there the wake only shows
  as an underrun. Without a notice the unit isn't silent *during* the sleep.

**App Nap and idle sleep** **[PROPOSED]**:

- `platform::ActivityHold` is held while the service's state is Playing:
  `-[NSProcessInfo beginActivityWithOptions:reason:]` with `NSActivityUserInitiated |
  NSActivityLatencyCritical`, through the Objective-C runtime's C API like the code in
  `apps/flipsid/macos/`. It keeps the app out of App Nap and the computer from idle
  sleep while a tune plays on the unit, which a running audio stream does by itself and
  the null device doesn't. The display may still sleep. It ends with a pause, a stop,
  the tune's end and the will-sleep notice.
- **Measured** (Debug app, scratch settings, no entry, the debug action
  `usbsid:awake`): `pmset -g assertions` lists `PreventUserIdleSystemSleep named:
  "Playing on SID hardware"` for the app while held, and nothing after.
- **Not measured**: that macOS throttles the 2 ms tick of a hidden app without the
  hold; underruns with the window hidden for 5 minutes, with and without it (step 20).
  The thread's priority stays as it was (a time-constraint policy for its life since
  #427).

**Debug actions** (Debug builds): `usbsid:sleep` and `usbsid:wake` do what the
system's notices do, without a sleep; `usbsid:awake` toggles the hold.

Decided here, all **[PROPOSED]**:

| Item | Built | Why |
|---|---|---|
| What counts as "nothing else audible" | Local output off, or the null device, or no device; and no Ultimate active | The emulation muted to the OS and a null device are both silence to the user |
| The resume | By itself, if the pause was the rule's and the user did nothing since | The user plugged the unit back in to hear the tune; a pause they chose stays |
| A failure or a taken unit | The same notice and pause rule as an unplug | For the listener the tune is gone either way |
| In-use polling | 2 s, only with a named owner, a registry read | "No polling storm"; an open against another program's stream isn't harmless enough to repeat |
| Sleep | Silence and close before; the wake as a re-plug; 5 s before a missing unit is a loss | A reset and a snapshot are the known-clean start (#310); a notice at every wake would be noise |
| A stalled host | 2 s late: silence, close, open | What the scheduler holds is from before, and the unit ran empty long ago |
| The hold | While the unit plays, not while an entry is merely ticked | A ticked entry with nothing playing shouldn't keep the Mac awake |
| The sleep watch | Made with the service | Nothing exists while no entry is ticked (#262) |
| Where the platform code is | `src/platform`, a library of its own, stubs for Windows and Linux | The module CLAUDE.md names; the app's `macos/` folder holds window code |

- **[OPEN]** Power notices on Windows (`WM_POWERBROADCAST`) and Linux (logind's
  `PrepareForSleep`), and a hold there (`SetThreadExecutionState`, an inhibitor lock).
- **[OPEN]** Pausing when a tune starts with no unit and nothing audible (the table).
- **[OPEN]** Whether the Ultimates want the sleep notice too (§7.1): nothing there uses
  it yet.
- **Binary size**: the Release arm64 app went from 4,697,640 B to 4,714,760 B
  (+17,120 B), with no new dependency: IOKit and Foundation were linked already.

#### Tests without hardware

All doctest; none touches USB.

| File | Covers |
|---|---|
| `hardsid_protocol_test.cpp` | Delays of 0, 4, 255, 256, 0x0102 (a low byte of 1–3), 0x1234, 0x4C1E, 65,535 and more; the 4-cycle floor and its repayment, no `EE` word under 4; no straddling; shapes A and B and the 2,048-byte transfer, byte for byte; the first word never `FF FF`; the mode and abort blocks; the status parser on the capture's values and on the real unit's blocks of runs 3, 5, 8 and 10; packages in the unit for every cursor pair; the fill rule by the cursors; free space with play == circ |
| `hardsid_device_test.cpp` | A trompeloeil `UsbTransport`: the open sequence, the mode block skipped at 0x0081, the abort before the mode block, `ACCESS` not retried, abort only with `pkgCount != 0` (also on an idle unit, with run 8's words) and its poll timeout, the reset tried again after Busy or a lone timeout and failing after the poll time, three timeouts, Gone, the pending cap (a send with 7 in the unit, none with 8, also across the ring's wrap), the reckoning and its restart at a reopen, the partial-send rule, a timeout that reports the whole length (no zero-length transfer), the vendor-shape flush of 2–3 packages. The mock's statuses follow the measured words (a small unit model). Also: the position by the play cursor and never stepping back, an open refused with an owner named (in use) and without (failed), the owner's text from the registry's forms (#310), "queue empty" with one slot left, the still cursor with one and with more packages, a unit another process left busy, and a simulated unit 0.5 % fast and slow over 2,000 packages (the reckoning's corrections) |
| `sidout_stream_test.cpp` | The ring, the 128-slot headroom, overflow counting, markers and their packing, epochs, the clock record, the two request counters; two threads, for TSan (**not run under TSan yet**: on the development Mac, macOS 26, every TSan binary segfaults at start, a one-line program included) |
| `sidout_clock_test.cpp` | The delay sum exact over 1e9 cycles, PAL and NTSC; Fn 7493 → 7382; NTSC 64079 and 64080; a ppm offset; high byte before low; floor and repayment |
| `sidout_plan_test.cpp` | `planSockets` (#308, #310): mono, 2SID on one pair, a mismatch, an unknown model, unused sockets, a chip too many, the user's unit with sockets 1 and 2, with 3 and 4, and with all four set (an 8580 tune on socket 4, 3SID on 1 to 3); too few of the tune's model (all on the other); models that differ. With #313: left and right of a pair, a fixed socket |
| `sidout_scheduler_test.cpp` | Built (#308). `Scheduler::tick()` with the simulated device and injected time: the running gate, the release rule and filler, priming, abort and re-send, the images, the reset request and its rate limit, a reset in flight at the start, a seek without a reset, `End` and its revoking, `Stop`, `Sync` with and without a new format, a lost `Begin`, a marker split across drains, the trim both ways over 10 and 2 virtual minutes, a stale clock, a busy device, an underrun, a digi's 12,000 writes a second, every write at audible + P, the failure states; a restart in the tick of its abort, and the open dropping what the stream held (#310) |
| `sidout_sim_device.h` (tested in the file above) | The simulated unit (was `sidout_fake_device_test.cpp`): packages of 254 words, 8 pending at most, execution on a virtual clock at a settable rate, abort, every executed write with its device cycle and host time |
| `hardsid_device_test.cpp` (one case) | The scheduler through `HardSidOutput` and the real `HardSidDevice` into the running-unit model: 5 s of 5,000 writes a second and the tune's end, no underrun and no late write. That model has no abort, so pause isn't covered on this path |
| `sidout_service_test.cpp` | Built (#262). The service with a fake provider and the simulated unit on the real clock: nothing ticked (no provider start, one wait a second); no unit, an arrival, an unplug while idle; in use and failing opens with the backoff; no socket set, a USB layer that doesn't start, an unsupported model; a reopen for new sockets and none for a new clock; unticking in silence. With a real `Player` on the null backend: a tune's writes on the planned socket at the unit's tempo, pause and resume, an unplug and a re-plug mid-tune (a new epoch), a quit inside the budget with `$18 = 0` on all four sockets, a wedged unit. Also `chooseSidOut()`. The transport (#310), each from the player's command to the unit's executed writes, with a tune whose `$D400` counts its frames: a seek forward and backward (silence, the target's registers, no reset, nothing of the fast-forward), a subtune change and next (one reset), stop and play, a song end (nothing past the end, `$18` kept), an engine switch on the same chip (no abort, silence or prime; the count runs on) and to the other model (the other socket, no reset), a 2SID tune on two sockets with pause and resume, and two 8580s on two 6581s |
| `engines_tee_test.cpp` | A bit-identical render with and without the tee, on all three engines; the records of a hand-made PSID; the filter-off mask; nothing when not live; the shadow after a reset; the session-create time |
| `player_sid_stream_test.cpp` (built, #299) | Null backend: the same audio with and without a stream, on each engine; the records against a session's own; `Begin` on play, after a seek, when the reader asks and when a stream is attached mid-tune; nothing during a fast-forward; `End` and a revoked end; `Sync` on an engine switch and after an overflow; `Stop` on a failure, a stale session and a detach; `running` across pause, stop, a hold, a park and the device latency; an audible clock that never steps back across a switch, and keeps running through it (#310); a prepared player joining a stream attached later without a recreated session (#310); the reset request; the audible cycle against the session's own cycle count, under 1 frame of error for each engine (over 10 minutes in a release build, 66 s; the first 20 s in a debug build). **Not run under TSan** (as for `sidout_stream_test.cpp`) |
| `audio_output_test.cpp`, `settings_test.cpp`, `ui_test.cpp` | The null-device path (built, #297, with `device_policy_test.cpp` and a case in `player_test.cpp`); the `usbSid` group and its unknown members, both socket forms, SID ids that are taken, a SID's unknown members after a move; the mixed device list drawn headless: every control's tooltip, the keys and the selection after a removal and an add, the editor's socket Test buttons on and off, Save keeping the port, the ppm and the ids (#309). Tab order isn't tested |
| `ui_device_list_test.cpp`, `sid_out_view_test.cpp` (#309) | The list model (each key, the ends, no selection, after a removal); the rows' texts: facts, every state, the plan with SID names, mismatch and dropped-chip warnings, the Debug window's values and its refresh rule (the health line until #342), test results and the 30 s note, a waiting entry, the id generator; the status bar's plan warning (#310) |
| `sidout_calibration_test.cpp` (#311) | `ClockMeter`: the figure and the bound from reads of a known width; steps the play cursor didn't show; a 60 ms read at each end not deciding the bound. `ClockCalibration` against the simulated unit on a virtual clock: 3 minutes at −46, 0, +282 and −1,500 ppm, each inside its bound and under ±20 ppm, delays only, 12,000 packages, never more than 8 in the unit, the unit never idle; 30 s too rough to store; a 60 ms stall at the end of the run; a 300 ms stall (the unit runs empty, the timing starts over, the result is rougher and not storable); Busy and a timeout waited out, Gone ending the run; the length kept to its range |
| `sidout_service_test.cpp` (#311) | A pitch mode and a clock offset changed mid-tune, from a real `Player`: a new epoch, the frequencies scaled or not, no reopen. The calibration request on the real clock: no unit; a unit 400 ppm fast measured inside its bound in 1.5 s, with no write, 100 packages, no socket reset and the unit closed and empty; a cancel inside a second and a quit inside the budget, each with one abort; a cancel with nothing running not cancelling the next run; a unit that takes no package given up after 2 s; the ticked entry's idle unit borrowed and given back; refused while a tune plays, allowed while it is paused, and the tune going on afterwards. `sidOutConfigOf()`: the offset in Hz, clamped, and the pitch mode |
| #333: `sidout_plan_test.cpp`, `sidout_scheduler_test.cpp`, `sidout_service_test.cpp`, `sid_out_view_test.cpp`, `ui_format_test.cpp`, `ui_test.cpp` | The plan with "Play on": a table of 25 rows (tune x sockets x `playOn`: each socket for a 6581 and an 8580 tune, a socket with no chip and a value out of range, 2SID and 3SID tunes, a SID too many). The scheduler: a `playOn` that changes nothing sends nothing; one that moves the tune aborts, asks for a `Begin`, leaves the old socket with control 0 and `$18 = 0` as its last write and restores the snapshot on the new one, with no reset and no late write; and back. The service with a real `Player`: three moves mid-tune (6581 to 6581, to the 8580, back to automatic), each one prime, one silence, no reset, no reopen, no late or lost write, the sweep going on within 12 frames; no restart for the socket it has; a socket with no chip ignored; the next tune on the chosen socket; a silent quit. The item's texts for every row of the table above, the menu's rows, the row's note; an Ultimate's item; the emulation's line. Headless frames: the bar's line for each set of outputs, the three items' tooltips and what they say, the menu by a click, by `openUsbSidPlayOnMenu()` and by the keyboard, its command, and no command for the current row; the editor's new combo in the index-based tests |
| #342: `sid_out_view_test.cpp`, `ui_test.cpp` | The socket labels (`8580 (Socket 4)`, `no chip (Socket 3)`); the Debug window's lines for a playing, a lost, a waiting and an unticked entry, and before the service exists; the test note: running, passed, failed, a socket's, gone at 30 s, none for a measurement; headless: the note on the row's first line with and without a state and when too long, the measurement's own line, the Debug button opening a dockable window with one value a line (floating where the ini file has it), its title `<name> (debug)`, a rename, another row, a removed entry, its close button, closed and opened again by the button, the button clicked again with the window floating in front (no toggle); the first open as the last tab of Output's node and in front, also with the first build's floating `[Window][usbSidDebug]` entry in the ini file, F (play forever) with the focus in the tab, the button selecting its tab from behind Output, the same place after closing, a place the user chose kept, Reset Layout, floating at first with Output undocked, closed, or the info side hidden; the info side hiding and showing a tab of its column (in front again, the panels as they were, no values asked for meanwhile), the tab opened alone into the hidden column counted as the side, a removed entry not coming back, a window docked elsewhere or floating left alone |
| #334: `sidout_plan_test.cpp`, `settings_test.cpp`, `sidout_service_test.cpp`, `sid_out_view_test.cpp`, `ui_test.cpp` | The plan with defaults: a table of 34 rows (the kind of tune x the sockets x one default x `playOn`: the other model on purpose, another model's or count's default, mixed and unknown models, a default with a socket not fitted, incomplete, twice or out of range, "Play on" inside and outside a 2SID and a 3SID default, "Play on" a socket with no chip), no default being the plan of #333 for every tune and `playOn`, and the user's unit with all six set. The settings: all six members written, a round trip with gaps and a stale id, a file without the member, hand-written `#4`, four kinds of bad value noted, a newer version's member kept. `checkUsbSidDefault()`: each state and its note, a rename and a moved SID. `sidOutConfigOf()`: ids to sockets, only usable defaults. `finishUsbSidDevices()`: `#2` becomes the new SID's id. The service with a real `Player`: a default set mid-tune moves the tune five times (to another 6581, to the 8580, under and after a "Play on", back to automatic), each one prime, one silence, no reset, no reopen, nothing late or lost; another kind's default, one that names the socket in use and one with no chip stop nothing. The texts: the buttons' labels and tooltips, the item's "your default" forms for mono and 2SID tunes, the row's note. Headless frames: the row's six buttons in two rows, their tooltips, which is drawn held down, the command of a press and of keys 0 to 4, nothing for the current one, the row selected by the click; the editor's section shut and opened, 12 combos with tooltips, their choices, a SID with no id, the other-model and incomplete notes, the taken SID not offered, Save's settings, a stale and a repeated choice shown, and the dialog's height on its first frame |
| `sid_out_view_test.cpp`, `ui_test.cpp` (#311) | The measurement's texts: running with and without a figure, done, too rough, out of range, the host fell behind, cancelled, refused, another entry's. The editor's frames: the three new controls and their tooltips, Measure and its Cancel, off for a new entry, while a tune plays and while a test runs, the Use button filling the field and going away, the pitch combo, a typed offset and its clamp, Save and Cancel ending a running measurement |
| `sidout_service_test.cpp` (#312) | A unit in use asked about every 2 s and opened when its owner lets go, a new owner named, nothing asked while unticked, unplugged while in use, and no asking without a named owner; a suspend mid-tune (silent and closed inside 500 ms, the silence the last thing sent, nothing opened or sent while asleep, not by an arrival or a tune start) and the resume (a new epoch, the tune's own values on from there, no loss), a unit gone after the wake (a loss after the grace, not at once); a suspend with no unit, and one that cuts a measurement short; a host that stood still for 2.3 s (silence, a second open, a new start, no loss); `losses` after an unplug and a wedge |
| `hardsid_device_test.cpp` (#312) | The scheduler through the real driver into the running-unit model, mid-tune: unplugged (one transfer, no more), deaf (three timeouts, "not responding"), a status that answers while no package is taken (three send timeouts), a unit that takes packages and plays none (wedged after 480–800 ms, never over 8 in the unit); no call after any of them; then a fresh unit opened: one prime, no abort, no underrun, no late write |
| `sid_out_view_test.cpp` (#312) | The notices' texts; the pause rule; `SidOutLossPolicy`: pause and resume, the user taking over, a stop while the pause was on its way, something else audible, a second failure while paused, unticked meanwhile, lost and back before the app looked; the row's "Asleep" |
| `platform_power_test.cpp` (#312) | The hold taken once and given back, the sleep watch registered and let go (macOS; the stubs elsewhere). Not that either has an effect |
| `sidout_service_test.cpp`, `sidout_sequences_test.cpp` (#309) | The status test with no unit, a unit, in use (also with its owner named, #310), failing, unsupported, and on the open unit (no second open); the tone test's writes, its 1,000,024-cycle length, the write floor and the final `$18 = 0`; borrowing and giving back the ticked entry's unit; a quit mid-tone; refused while a tune plays |

#### Bring-up checklist

The Mac can't capture the 4U's audio (user decision, 2026-10-10: no USB sound card, and
a microphone picks up too much else), so every step passes or fails **by ear on the
user's speaker, or by a status poll**. No step needs a recording or an FFT. The first
session runs with the user present, the power switch within reach and the speaker's gain
low. The speaker is on the jack of SIDs 1 and 2 (corrected 2026-10-10), so sockets 3 and
4 are heard only with the plug moved: read "3 and 4" in the steps below as "1 and 2"
until then. **Done on 2026-10-10: steps 1–6 (step 6 for 5 s only) and 8 on sockets 1 and
2**; the results are in `docs/hardsid-usb.md`. `probe` is `tools/hardsid_probe`. Steps 15–23 are done by hand in a
Release build: debug actions exist only in debug builds, whose slow rendering can itself
cause underruns.

Each step belongs to the task that ends in `verifying` with it:

| Steps | Task | Notes |
|---|---|---|
| 0a–14 | #261, the bring-up | The probe; it also exercises the USB transport task's code (#298) |
| 15 | #262, the first tune | No Output tab yet: the entry is made by hand in `settings.json` (`usbSid.devices`, with `active` and the sockets set), and the figures come from the log, where the app writes the service's status every few seconds while a stream runs |
| 15 again, briefly | #309, the Output devices list | The same tune from a ticked row; the row's Debug window (the health line until #342) shows the same figures |
| 16 | #311, pitch correction | The option, the offset and Measure are built and tested without the unit; the step itself, and a first Measure, are still to do (`docs/hardsid-usb.md`, "What to check for #311") |
| 17, 18 | #310, transport | Lifts the pause and seek gate. Run by debug actions with the speaker off (bring-up runs 21 and 22): the log's part passes; the part by ear is still to do |
| 20, 21 | #312, failures | Built and tested without the unit ("Failures as built"); the steps are still to do, by `docs/hardsid-usb.md`, "What to try for #312" |
| 23 | #313, all four sockets | |
| 19, 22 | #316, tuning (p2) | |

| # | Step | Pass |
|---|---|---|
| 0a | **Before power**, the unit unplugged, with the user: for each socket the chip, its orientation, the voltage jumper (manual: left for an 8580, right for a 6581) and the two filter capacitors (470 pF for a 6581, 22 nF for an 8580). **These jumper sides and capacitor values are from the manual (pp. 8–9) as read through a summariser, not checked word for word**: check them against the printed manual or the board's markings before moving anything, and never change a jumper on this table's word alone | Every jumper and capacitor pair matches its chip (sockets 1–3 as 6581, 4 as 8580). **Gates every later step.** That a wrong jumper harms an 8580 is our inference from the two supply voltages, not the manual's words |
| 0b | Power on, with USB still unplugged. The supply, from the manual (p. 6, read the same way, so check the unit's own label): 12 V DC, 1 A or more, centre positive | The DC LED is green (manual: red means reversed polarity) |
| 1 | `ioreg -p IOUSB -l` | 6581:8580, bcdDevice 0x0001 |
| 2 | `probe list`: the descriptors and the port location. No claim, no BOS or MS OS request; on macOS from IOKit's cache, with no device opened | Class 0xFF and four endpoints, as in the protocol table |
| 3 | `probe open --hold 20`, then `probe open` from a second process meanwhile. `open` stops after the claim: no mode block, no abort, no reset writes | Claimed (noting whether the configuration had to be set); the second gets "in use" at once |
| 4 | `probe status`, twice back to back | `sysMode` 0x0000 cold or 0x0081 warm, at most one package in the unit by the cursors, and both reads the same (`pkgCount` may read anything on a warm unit) |
| 5 | `probe mode` | 0x0081 within 500 ms |
| 6 | `probe tail`, silent (delays only): shape A packages of one 5,000-cycle delay for 60 s, then of 15,000 cycles for 10 min, by the fill rule (at most 8 in the unit by the cursors) | `sysMode` stays 0x0081, the unit is never found idle while sending, and the play cursor's moves give 1 MHz ± 0.1 %. If not: power-cycle, then shape B, then 2,048-byte transfers. **Gates the scheduler's constants** |
| 7 | `probe fill`, silent: up to the fill rule's 8 packages in the unit and no further | After each send `circ` is one slot on and `pkgCount` one up; all eight are executed. No overfill. (The cursor step and `pkgCount`'s meaning are known since runs 6–8) |
| 8 | `probe note --socket N`, one socket at a time and naming it: reset, a 1 s note, silence; no arming writes. Sockets 3 and 4 first; 1 and 2 with the plug moved | A clean note from each socket, a 6581's from 3 and an 8580's from 4, then silence. The time from the send to a moving play cursor is written down |
| 9 | `probe pitch`: A4 on a socket while the Mac plays a 440 Hz sine | With Fn 7382 the beat is slower than 1 Hz; with Fn 7493 about 6.6 Hz. Beats counted over 30 s give the size of the clock offset to about 100 ppm, not its sign: that comes from step 12 (a) |
| 10 | `probe abort`: a note whose note-off is queued 5 s later; abort after 1 s; status twice | The note stops at 1 s; `pkgCount` is 0 (its time written down), one slot between the cursors (the abort's own); the mode is still 0x0081 |
| 11 | `probe underrun`: a note-on and nothing after it, then a silence package | The note holds, then stops. No wedge |
| 12 | `probe drift` and `probe drift --variant b --socket N`, two 10-minute runs with the same package count (40,000) and the same nominal span: (a) packages of one 15,000-cycle delay; (b) packages of 126 × (a 4-cycle delay + a write of 0 to `$02`, which is 0 after the reset) plus one delay that brings each to 15,000 cycles (254 words, a full shape A) | (a): device cycles per host second give the ppm setting, with its sign. ((b) − (a)) ÷ (packages × 126): what a delay and write pair costs, expected 0 |
| 13 | `probe gap`: gate on, then off 4 cycles later, 10 times a second for 10 s; then off-on. Then `probe digi`: a synthetic 8 kHz `$D418` tone | Silence, then a steady tone: a lost second write is heard as the opposite. The digi tone is clean. If not, again with 8 cycles |
| 14 | `probe replug`: unplug and re-plug during a held note | Gone within 250 ms; the re-plug is seen and reopens; whether the note drones is written down |
| 15 | flipSID: a mono PAL 6581 tune | It plays; the service's status (in the log for #262, in the row's Debug window since #342) shows device cycles per second within 0.1 % of the calibrated clock and no underruns; stop and quit are silent |
| 16 | The pitch option on and off, with "Play through this computer" on | Corrected: a slow beat against the emulation. Raw: plainly sharp, about 6.6 Hz at A4 |
| 17 | Pause, resume, seek, subtune, song end, next tune; Compare a 6581 profile with an 8580 one | Each goes silent or carries on as it should; late writes stay 0 after the first package of an epoch, and the count at each tune start is written down; the row shows the socket change |
| 18 | A 2SID tune, on sockets 3 and 4 | Both chips are heard; the row shows the plan and the mismatch warning |
| 19 | A `$D418` digi tune, then a pulse-width or test-bit digi tune | Judged by ear; no overflow; late writes written down |
| 20 | (a) Unplug mid-tune and plug in again, once with "Play through this computer" on and once off. (b) Switch the unit off and on mid-tune. (c) A second flipSID with the same entry ticked; then untick it in the first. (d) The Mac's audio device taken away. (e) The window hidden for 5 min, then the same on the null device | (a) The notice; on: the tune plays on and the unit joins; off: paused, and playing on by itself after the re-plug; one clean start each time. (b) As (a), or Failed with the power switch's message and a reopen. (c) In use with the first one's pid; picked up within about 2 s of the untick. (d) The tune carries on with the null device. (e) `underruns` unchanged; `pmset -g assertions` lists "Playing on SID hardware" |
| 21 | Sleep and wake mid-tune (the lid or the Apple menu), with the speaker on; once more with `usbsid:sleep` and `usbsid:wake` in a Debug build | Silent within a moment of the sleep, and for all of it; the log's "before the sleep: the unit is silent and closed"; after the wake the tune plays again by itself, with no "unplugged" notice unless the unit really takes over 5 s to come back |
| 22 | A 30-minute soak | The position error stays within one package (± 15 ms) and its 1-minute mean doesn't grow; no underruns or overflows |
| 23 | With the general socket plan: the plug on the jack of SIDs 1 and 2 (those sockets set), a 6581 tune and a 2SID 6581 tune; "Play on" each 6581 in turn; a 3SID tune once both jacks are cabled | Heard as planned; the row shows the sockets |
| 24 | The unit on a port of the Mac instead of the hub: steps 3, 6, 12 and 15 again | The same results as on the hub; the differences in transfer time and position error are written down |

#### Effort and task list

`F:` tasks, at p1 for the HardSID path on this Mac **[PROPOSED]**, all `scope_origin`
change. #261 and #262 are re-scoped into this graph (user decision, 2026-10-10), and
#262's "(or the vendor DLL)" goes. HW: the task ends in `verifying`, for the user to
test on the hardware with the checklist steps named above.

| Task | Title | Prio | h | Blocked by | HW |
|---|---|---|---|---|---|
| #291 | F: libusb 1.0.30 as a pinned external (wrapper, config.h, size; mirror and fetch rows done) | p1 | 4 | – | no |
| #292 | F: HardSID protocol codec and status parser | p1 | 6 | – | no |
| #298 | F: HardSID USB transport over libusb: open, claim, hotplug, partial sends (macOS: over IOKit instead since 2026-10-10, scope added during #261; no task of its own yet) | p1 | 6 | #291, #292 | no (verified through #261) |
| #293 | F: core/sidout: own silence and reset sequences (register lists) | p1 | 2 | – | no (heard through #261) |
| #261 | F: HardSID 4U bring-up on this Mac: hardsid_probe, checklist steps 0a–14, docs/hardsid-usb.md (was 8 h) | p1 | 8 | #298, #293 | yes |
| #294 | F: Settings: USB SID device entries (usbSid.devices) | p1 | 2 | – | no |
| #295 | F: core/sidout: SID record stream, writer and clock record | p1 | 4 | – | no |
| #296 | F: Write tee: SID writes from any engine | p1 | 6 | – | no |
| #299 | F: Player: SID stream attach, markers, running gate and audible clock | p1 | 12 | #295, #296 | no |
| #300 | F: core/sidout: clock adapter and socket plan for one pair | p1 | 3 | #295 | no |
| #308 | F: core/sidout scheduler: running gate, release rule, restore, drift trim, simulated device | p1 | 14 | #295, #300, #293, #261 | no |
| #262 | F: HardSID 4U device, service and app lifecycle: first tune (play, stop, silent quit) (was 32 h) | p1 | 12 | #292, #298, #261, #294, #299, #308 | yes |
| #309 | F: Output devices list: HardSID entries beside the Ultimates (Output tab, editor, health line) | p1 | 8 | #262 | yes |
| #310 | F: SID hardware transport: pause, seek, subtune, song end, engine switch, 2SID | p1 | 5 | #309 | yes |
| #311 | F: HardSID pitch correction option, raw registers and clock calibration | p1 | 3 | #309 | yes |
| #297 | F: core/output: null-device open path in AudioOutput (built 2026-10-11, with the app's side of it) | p1 | 3 | – | no |
| #312 | F: SID hardware failures: unplug, stall, in use, sleep, App Nap, no audio device | p1 | 6 | #309, #297 | yes |
| #313 | F: SID hardware: all four sockets, 3SID tunes and a fixed "Play on" socket (the sockets and 3SID came with #310, "Play on" with #333; left and right of a pair remains) | p1 | 3 | #309 | yes |
| #333 | F: Status bar by active output, and the HardSID's quick SID switch ("The status bar and the SID switch as built"; added 2026-10-11, not in the totals below; priority and hours as in TimeOnTrack) | – | – | #310 | yes |
| #316 | F: SID hardware tuning: drift trim, queue depth, digis | p2 | 3 | #310 | yes |
| #334 | F: "Play on" as buttons on the HardSID row, and defaults per kind of tune in the editor ("Play on in the row and the defaults as built"; added 2026-10-11, not in the totals below; priority and hours as in TimeOnTrack) | – | – | #333 | yes |
| #342 | F: HardSID row: socket labels `<chip> (Socket <n>)`, a Debug window, the test result after the state ("The row since #342"; added 2026-10-12, not in the totals below; priority and hours as in TimeOnTrack) | – | – | #334 | yes |
| #329 | F: Named SIDs as override targets ("The Output tab as built", "Planned for #329"; the socket preferences for multi-SID tunes went to #334; added 2026-10-11, not in the totals below; priority, hours and blockers as in TimeOnTrack) | – | – | #309 | yes |
| #314 | F: HardSID setup on Linux (udev) and Windows (Zadig); libusb notice (#243) | p2 | 5 | #291, #262 | yes |
| #361 | F: HardSID 4U on Windows: timer resolution, no-driver hint, sleep and wake (found by reading the code, 2026-10-16: Windows rounds the 2 ms scheduler and poll waits up to about 15.6 ms without `timeBeginPeriod(1)`. 2026-10-27: SDL already asks for 1 ms; `hardsid::beginFineTimer()` holds it while a unit is open and opts out of Windows 11 dropping it for a minimized app (measured: a 2 ms sleep 15.5 ms without, 2.8 ms with). The late writes first seen on Windows were the clock setting from Linux, −46 ppm against the −17 Windows calibrates; a unit without WinUSB fails as "the system refused to open the unit" instead of naming Zadig; `src/platform` power is a stub off macOS. Unverified on hardware; added 2026-10-16, not in the totals below) | p1 | 8 | – | yes |

- **First note from the probe**: libusb 4 + codec 6 + transport 6 + sequences 2 +
  #261 8 = **26 h**.
- **First tune**: + settings 2, stream 4, tee 6, player 12, clock adapter 3, scheduler
  14, #262 12 = **79 h**.
- **All p1**: + list 8, transport 5, pitch 3, null device 3, failures 6, all four
  sockets 3 = **107 h** (18 tasks).
- **Total**: + p2 8 = **115 h** (20 tasks), against 40 h before (#261 8 h + #262 32 h)
  and 82 h in the first draft. Of the 33 h more, 31 are the review fixes (the running
  gate with abort and re-send, two package shapes, the drift trim in the first version,
  the null-device path, the mixed device list, sleep and App Nap, a longer probe) and 2
  the socket plan built in two steps.
- **Why #262 has the app lifecycle**: without `app_sid_out.cpp` nothing constructs the
  service or attaches the stream, so no tune could play at #262. It gets the lifecycle
  and the silence on quit (2 h, taken from the list task); the list task keeps the view
  glue, the rows, the editor and the health line.
- **Why the sequences are a task of their own**: the probe plays "reset, a note,
  silence" in steps 8, 10 and 11, long before the scheduler exists. They are plain
  register lists in core/sidout with no stream dependency (2 h, taken from the clock
  adapter task).
- The codec, sequences, settings, stream, tee, player, clock adapter and null-device
  tasks need no hardware. The USB transport has no hardware test of its own: the probe
  in #261 is what runs it. The scheduler waits for #261, so that step 6 picks the
  package shape first.
- CLAUDE.md's stack and module lists get libusb, core/sidout and hardsid when the first
  of them lands.

Future, p3 (37 h, not in the totals). The first draft's "crisp pause by abort and
replay" isn't among them any more: the running gate does it in the first version.

| Task | Title | h |
|---|---|---|
| #301 | F: HardSID native 1 MHz mode | 6 |
| #302 | F: `$D418` fade at a song end on SID hardware | 3 |
| #303 | F: Per-profile socket on SID hardware (with #189) | 3 |
| #304 | F: HardSID UPlay and Uno (built blind 2026-10-26, untested) | 7 |
| #305 | F: USBSID-Pico driver of our own | 10 |
| #306 | F: Research: exSID and SIDBlaster output | 4 |
| #315 | F: Several HardSID units at once; one unit driven by two ticked entries (mirroring) | 5 |
| #307 | F: Optionally use ACID64's silence and reset sequences (ACID64 is GPL-3.0-or-later: settle the licence question first) | 2 |

Playback comparisons (user decisions, 2026-10-14, 2026-10-28 and 2026-10-29; p2, 37 h, not
urgent: the rest of the software comes first). The real C64 is the ground truth, and ACID64 tells a difference
that is the HardSID's own from one that is flipSID's.

- **Recorded**, through the user's Focusrite Scarlett (now available; the bring-up's "the
  Mac can't capture the 4U's audio" no longer holds). The 4U and the C64 go through the
  same input at the same settings.
- **The same chips**: the 4U's socket 3 gets a SID of the user's own in place of its
  6581 (the HardSID entry's socket models follow), and the same chip plays in the real
  C64; or two chips from the user's SIDFX C64, which allows 2SID tunes on both.
- **Tunes of several kinds**: plain, heavy filter use, `$D418` digis, pulse-width or
  test-bit digis, multi-speed, 2SID; the list is kept with the results.
- **Judged twice**: the assistant aligns each pair and compares pitch and tempo drift,
  level, the spectrum over time, the filter, digi timing, and the start and end; the user
  listens and looks at the same pairs.
- **The outcome**: no difference found by either means HardSID support works well. A
  difference sends the same tunes through ACID64 on the same 4U (#353): if ACID64 has it
  too it is the HardSID's own, otherwise a bug task.

**Test set (2026-10-28).** User decision: hand-made test tunes *and* real music. The size
and the tune list are **[PROPOSED]**.

- **Size**: about 12 real tunes and 2 test tunes, 2–3 min each; two of them 5–10 min,
  since drift needs minutes (20 s gives a clock to only ±1,300–1,700 ppm, see "Traps"
  in `docs/hardsid-usb.md`). Every tune twice on each side: start latency varies run to
  run (#387), and two takes show that noise.
- **Test tunes** (small hand-written `.sid` fixtures, no HVSC content):
  - *Pitch*: a chromatic scale over the whole range, pure triangle, no filter, 2 s a
    note. Gives the error in cents per note. Pitch Raw against Corrected must read about
    26 cents apart, which checks the setup.
  - *Timing*: a short click every 50 frames for 10 min. Gives the drift in ppm and the
    start offset, for each clock.
  - An analysis script aligns each pair and reports pitch (cents), drift (ppm), level
    and a spectrogram difference.
  - **Built (#437, #438, 2026-10-29)**: `tools/test_tunes/make_test_tunes.py` writes
    `pitch_scale.sid` (a 440 Hz marker, then C0 to A#7, 95 notes; B7 is past the
    SID's top at PAL) and `timing_click.sid` (a 20 ms 2 kHz burst every 50 frames,
    the oscillator reset with the test bit each time so every burst starts at the same
    phase). Attack, decay and release are 0, so the ADSR delay bug can't move a note.
    `tools/sid_analysis/sid_analysis.py` (Python, numpy and scipy, user decision
    2026-10-29; its own PNG writer, no matplotlib) does `scale`, `click`, `pair` and
    `session` (a `report.md` for a session folder). Through reSID and Lankila it reads
    +0.002 cents and within 1 ppm of PAL, with 0.7 µs jitter between bursts.
  - **Found with them (#440)**: reSIDfp plays flat and slow: −0.35 cents at 44.1 kHz,
    −0.38 at 48 kHz, −0.83 at 96 kHz (−0.05 with Interpolate), the same ratio in tempo
    (+218 ppm on the click tune and on Monty on the Run against reSID). Its resampler
    truncated `clock / rate × 1024` to an integer (`SincResampler.cpp:191`); the
    arithmetic reproduces each figure (two truncated passes for Resample, one for
    Interpolate). Inaudible, but it showed in the comparisons. Fixed 2026-11-17 by a
    patch in `lib/cmake/libresidfp` (§2.4); whether the HardSID's tempo followed it was
    never measured, and no longer matters.
- **What the 4U's 1 MHz chips may still change** despite the pitch correction
  (reasoning, not measured):
  - Low bass notes: the rescaled 16-bit frequency is coarsest there, so the pitch error
    should be largest in the bass.
  - Envelopes run about 1.5 % fast, so the ADSR delay bug and hard restarts behave
    differently.
  - Pulse-width and test-bit digis depend on exact cycle timing: the likeliest to differ.
  - Both clocks are off (the unit −46 ppm, run 19; a C64 crystal some tens of ppm):
    the C64's clock is measured from the long recordings, not assumed.
- **Real tunes** (paths under `C64Music/`, all present in HVSC; clock, model and speed
  flags read from the headers):

| Purpose | Tune | Notes |
|---|---|---|
| Pitch, plain | `MUSICIANS/H/Hubbard_Rob/Monty_on_the_Run.sid` | PAL 6581 |
| Pitch, long notes | `MUSICIANS/G/Galway_Martin/Comic_Bakery.sid` | PAL |
| Timing, long and steady | `MUSICIANS/D/Daglish_Ben/Last_Ninja.sid` | subtune 3 (the default) |
| Heavy filter | `MUSICIANS/H/Hubbard_Rob/Sanxion.sid` | PAL 6581 |
| Filter sweeps | `MUSICIANS/G/Galway_Martin/Parallax.sid` | PAL 6581 |
| Filter and `$D418` drums | `MUSICIANS/G/Galway_Martin/Arkanoid.sid` | PAL 6581 |
| `$D418` digi | `MUSICIANS/H/Hubbard_Rob/Skate_or_Die_intro.sid` | played in the bring-up |
| Dense digi | `MUSICIANS/M/Mahoney/Kapla_Caves.sid` | 11,700 writes a second (run 17) |
| Advanced digi | `MUSICIANS/M/Mahoney/Musik_Run_Stop.sid` | |
| CIA-timed | `MUSICIANS/H/Huelsbeck_Chris/Shades.sid` | CIA speed flag |
| CIA-timed, subtunes | `MUSICIANS/G/Galway_Martin/Wizball.sid` | subtune 4, CIA flags |
| NTSC | `MUSICIANS/G/Galway_Martin/Times_of_Lore.sid` | NTSC 6581, if the C64 or SIDFX runs NTSC |
| Already suspect | `MUSICIANS/F/Follin_Tim/Bionic_Commando.sid` (subtune 6), the Robocop 3 remake | Robocop 3 "might have had timing/filter issues" by ear |
| 2SID (SIDFX) | `MUSICIANS/M/Mahoney/Stereophonik_6581_2SID.sid` | v3 header, 2SID, 6581 |

- **Still to find**: a multi-speed tune (the header doesn't give the real play rate:
  confirm one by the writes-a-second log line) and a test-bit digi (none confirmed).

**The recording tool (2026-10-28).** User decision: our own tool, trusted only after it
is validated. The details are **[PROPOSED]** unless marked as built.

- **Built (#435, 2026-10-29)**: the capture code is the core library `src/recording`
  from the start (user decision, 2026-10-29), so #165, #171 and #433 build on it, and
  `tools/sid_record` is a thin CLI over it. No new dependency. The CLI runs as a process
  of its own, so a stall in flipSID can't disturb the capture.
  - miniaudio capture into an `AudioRing` (4 s), a writer thread to WAV
    (`WAVE_FORMAT_EXTENSIBLE`, s16/s24/s32/f32; the header's sizes patched every second,
    so a cut-short file still reads). The callback only converts and copies.
  - **Refuses** when the device's own rate, channel count or format isn't the one asked
    for; a file format that holds the device's samples exactly is accepted (s24 from a
    24-in-32 device). WASAPI's own resampling (`AUTOCONVERTPCM`) is turned off, since it
    would otherwise hide a rate mismatch. Shared mode delivers the system mix's floats,
    so it records f32 by default; `--exclusive` records s24.
  - Up to 16 channels: Core Audio shows an interface as one device of all its inputs (a
    Scarlett 8i6: 10, recorded with `--channels 10 --format f32` on macOS, 2026-11-11),
    where WASAPI splits it into pairs. The progress line shows only the loudest channel
    beyond 4; the report at the end has them all.
  - Reports the device, its rate, format and period, frames captured and written,
    frames lost in the ring, peak and clipping per channel, and the device's clock
    against the system's (from 2 s on: WASAPI delivers one extra period in a burst at
    the start). More than 500 ppm off fails the take.
  - `sid_record validate` plays a 997 Hz sine on an output and records it; `check-sine`
    checks any recorded sine. The check compares each 10 ms block with the sine: a lost
    or repeated sample moves the phase (0.13 rad at 48 kHz, threshold 0.01 rad), a gap
    drops the level; a generator's clock offset is tracked and reported in ppm.
  - `--loopback` records what a playback device plays (WASAPI), to test the whole path
    without an interface. On this PC (2026-10-29, Windows 11, an NVIDIA HDMI output):
    60 s, no dropouts, the level exact (-12.00 dBFS), the device +30 ppm against the
    system clock. Loopback is taken before the endpoint's volume and mute. **Not yet
    run with an interface.**
- It records for a set time or until stopped, with 1–2 s of lead-in and tail around each
  tune (start clicks, hanging notes).
- **Built (#436, 2026-10-29)**: flipSID's scripted run, for the driver.
  `flipsid --play-seconds S [--output NAME] [--socket N] [--pitch raw|corrected] file.sid`
  plays S seconds of the tune's own time and quits, in a release build too (no debug
  actions). For the run only: `--output` ticks that one HardSID entry (by name or id)
  and unticks the others and every Ultimate (the session drives the C64's Ultimate
  itself), or `emulation`; `--socket` is "Play on"; fades and song ends are off. It saves
  nothing: not the settings, profiles, playlists, nor the window layout. Exit codes: 0
  played its time, 1 the tune didn't start within 30 s or stopped early, 2 a bad command
  line or an unknown output. Tried on the 4U (2026-10-29): 10.000 s on socket 3, every
  socket silent at the quit, `settings.json` unchanged.
- **Built (#439, 2026-10-29)**: `sid_record run SESSION.json` walks a tune list
  (`tools/sid_record/README.md`; the #354 test set is `sessions/c64-vs-hardsid.json`).
  For each tune, take and side it starts the capture, waits the lead-in (2 s), starts
  the player, stops it after the time, records the tail (2 s), and writes the WAV, a JSON
  manifest (tune MD5 and subtune, the capture's figures, when the player started and
  stopped in the file's time, the player's command and exit code) and the player's log.
  The sides alternate within a take, so a slow drift touches them alike. A take with a
  complete manifest is skipped on the next run (resume). Sides (user decisions,
  2026-10-29):
  - `flipsid`: the scripted run above, on a HardSID entry; it times itself.
  - `ultimate`: the C64 through the Ultimate's REST API in-process (`runners:sidplay`,
    then `machine:reset`), so the C64 side runs unattended too; not flipSID's Ultimate
    output, which the session leaves unticked. Not yet tried on the C64.
  - `acid64c`: ACID64's console player (Windows only; `-s` song, `-d` device), in a
    console of its own. It has no time limit and quits on Escape, so the session types
    Escape into that console through a helper process (`AttachConsole`,
    `WriteConsoleInput`); one that doesn't quit in 5 s is terminated. Tried with a
    stand-in, not with acid64c itself.
  - `manual`: the terminal asks the user to start and stop the tune.
  - Tried on this PC (2026-10-29) with loopback capture: the emulation side recorded
    the tune, the HardSID side played its 8 s on the 4U (silence in the loopback, as it
    should be), the stand-in quit on Escape, and a second run skipped the done takes.
  - Process spawning is written for macOS and Linux too (`posix_spawn`); only built and
    run on Windows so far.
- Settings: the same Scarlett for both sides (its clock is the common reference, and
  its own error cancels in each pair); a fixed rate, 48 or 96 kHz, in Focusrite Control
  and the OS; WASAPI exclusive on Windows (miniaudio has no ASIO); one gain for every
  take on both sides.
- **For end users too** (user decision, 2026-10-28; #433): the tool also ships, so users
  can send bug reports with sample recordings. The shape is **[PROPOSED]**:
  - The capture code is a core library (`src/recording`, shared with #165 and #171), used
    by the `tools/` CLI for scripted runs and by the app itself. In the app it is a
    hidden-until-used "Record a sample" in the Help menu, not a separate download: one
    binary to ship and sign, and miniaudio and libFLAC are in it anyway (adds little to
    the binary; not measured).
  - A report is a folder of plain files (user decision, 2026-10-28: no zip, so no
    archive writer): the recording (FLAC), the log, the tune's MD5 and subtune, the
    profile's parameters, the output devices and the HardSID or Ultimate entries, and
    the capture's own figures (device, rate, sample count). Paths in it are shortened to
    the HVSC-relative ones. Users send the files whichever way suits them.
  - Recording an input needs the user's consent on every OS: on macOS a microphone
    permission (`NSMicrophoneUsageDescription` in Info.plist, asked at the first
    recording), on Windows the microphone privacy setting.
  - Later (user, 2026-10-28; #434, p3): recording flipSID's own emulated output too,
    tapped from the rendered audio rather than an input, so no hardware and no
    microphone permission.
  - **[OPEN]**: the way users send a report (TBD: a GitLab issue, email, or something
    else).

| Check | How | Passes when |
|---|---|---|
| Dropouts (once per OS, 30 min; 5 min before each session) | A steady sine into the Scarlett input, from its own output or a generator | No phase jumps; the sample count matches the elapsed time |
| Format (once per OS) | Ask for the session's rate and format | The reported device rate and format are those; a mismatch is refused |
| Level and channels (once per OS) | The same sine recorded with Audacity or SoX, one after the other | Peak, RMS and channel order match |

| Task | Title | h |
|---|---|---|
| #435 | F: Capture library (src/recording) and the sid_record CLI: devices, capture to WAV, sine validation (p1: #165 builds on it) | 8 |
| #436 | F: Scripted playback: flipsid command-line flags to play a tune on a chosen output for a set time, then quit | 3 |
| #437 | F: Test tunes for the playback comparison: pitch scale and timing click (hand-made .sid) | 3 |
| #438 | F: Recording analysis script: align pairs, pitch (cents), drift (ppm), level, spectrogram difference (Python, numpy, scipy) | 6 |
| #439 | F: Recording session runner: a tune list through flipSID's HardSID, the Ultimate's C64 and ACID64, unattended | 8 |
| #354 | F: Compare flipSID's HardSID playback with a real C64 playing the same SID chip (the session on the hardware and its results) | 5 |
| #353 | F: Compare flipSID's HardSID playback with ACID64's on the same 4U (after #354, if it finds a difference) | 4 |

### 7.4 Mixers: a channel fader that fades with the tunes (#432) **[PROPOSED]**

User request 2026-10-28, for an event on 2026-10-29: flipSID's fades (§4.3, #431) dim only
its own audio, so the real SID chips (a HardSID, an Ultimate) need the mixer to fade their
channel. Built as a best guess; **tried on the user's X Air on 2026-10-30**: the fades, the
row's fader, Mute and Test work (port 10024, answered to the sender, `/ch/NN/mix/on`).

- **An entry in the Output devices list**, after the Ultimates and USB SID devices ("Add
  device... > Mixer (network)..."): name, kind, address, port (0: the kind's default),
  input channel (1-based, as on the mixer), and **Back to**: the fader's own level (read
  from the mixer before each fade, so the user's setting stays) or a fixed dB. Active,
  Edit, Test (reads the channel's level: "Channel 3 is at -5.0 dB") and Remove, as the
  other rows. Settings: `mixers.devices[]` = `{id ("mx" + 6 hex), name, kind, active, host,
  port, channel, levelDb (null: the mixer's own)}`, merged by id like the other device
  lists.
- **One kind**: the Behringer X Air (XR12/16/18, MR18), OSC over UDP 10024,
  `/ch/NN/mix/fader` with a float 0–1 by the X32 fader law (0.75 = 0 dB); a query is the
  address alone, answered to the sender. The address and the law are confirmed by X32/X Air
  users, and the port and the reply to the sender were confirmed on the user's XR18
  (2026-10-30). A Yamaha QL1 (Yamaha's text RCP over TCP 49280, or the "yosc" OSC it
  documents only for the DM3, DM7 and RIVAGE PM) was built as a guess and **dropped** before it was tried (user decision 2026-10-28:
  the event uses an X Air). `MixerKind` stays, for another kind later.
- **The row** (user design 2026-10-28): under the entry's facts, its Edit, Test and Remove,
  a separator line, then **Manual control**, and the channel's **fader** with its **Mute**
  and **Fade out / Fade in** after it, as tall as the fader and its scale (user request
  2026-10-30). When the panel leaves the fader under 10 em, the two buttons go after
  Manual control instead, at the normal height.
  - The fader shows where the mixer has it, read every 0.5 s (`/ch/NN/mix/fader` and
    `/ch/NN/mix/on`, 100 ms each; skipped during a fade, whose steps it shows instead,
    with ", fading"). "not answering" when the mixer doesn't.
  - **A dB scale** under the fader (#442, user request 2026-10-30): marks at -inf, -30,
    -20, -10, -5, 0, +5 and +10 dB by the X Air law, 0 dB as a full-height line, the part
    above 0 dB tinted red, and the value in red while the fader is above 0 dB.
  - **The channel's level** (#443, user request 2026-10-30): a bar along the fader's top on
    the same scale, so its marks read as dBFS: the input dimmed, the level after the fader
    and Mute bright; green, the warning colour from -6 dBFS, red from -1. From X Air's
    `/meters` `,si` `"/meters/0"` with the channel 0-based: every 50 ms for 10 s, asked again
    every 5 s; of its 8 values [0] is the input and [4] after the fader (both seen on the
    user's XR18, 2026-10-30: [4] was [0] minus the fader's dB, and fell to nothing on Mute).
    Only while an active mixer's row is drawn in a window that's seen, since it redraws
    the UI 20 times a second; in 0.5 dB steps, and below -90 dB is nothing (the noise floor
    reads about -100), so a quiet channel doesn't redraw. Stale after 1 s without.
  - **Automatic** (the default): flipSID fades it with the tunes; the fader is shown,
    greyed. **Manual** (`mixers.devices[].manual`): the user sets it, on the row or the
    mixer, and flipSID doesn't fade or restore it, while the entry stays active. The
    player then doesn't time fades for it (`App::mixerFades()` counts automatic ones).
    Switching either way forgets a fade's stored level, so with "back to its own level"
    the level the user left is the next fade's start and its way back.
  - **Mute** is the user's alone: flipSID never mutes or unmutes by itself. While an
    active mixer's channel is muted, the status bar says "<name> muted" in red; a click
    shows the Output panel.
  - **Fade out / Fade in** (#441, user request 2026-10-30), in automatic and manual
    control alike: "Fade out" while the channel is up; a click fades it to -inf by the
    square law over the fade-out time (`fadeOutMs`, 3 s when that's 0) and the button
    turns to "Fade in" at once, which fades it back to the level it had before. A click
    mid-fade turns around from where the fader is, taking as long back as it went
    (a position along the law, not a new ramp), and the level to come back to stays the
    first one however often it's clicked, so it never goes above it. A Fade out during a
    tune's fade takes it over and comes back to that fade's level. While faded out, the
    tunes' fades and the next song's restore leave the fader alone, and the status bar
    says "<name> faded out", dimmed. Moving the fader ends it: the row's (manual
    control), or on the mixer while it rests at -inf. Manual control alone doesn't. A
    tune's fade during a Fade in takes over from where the fader is, and the next song
    brings back the user's level. The end's level is sent again until it goes through,
    so a lost last step doesn't read as a fader the user moved.
    Tried on the X Air (2026-10-30, -6.6 dB out and back, turned around mid-way, on/off/
    on/off, and a tune's fade and song start while faded out).
  - **Moving the fader ends a tune's fade too** (found in review, 2026-10-30): the row's
    fader, or a level other than -inf read from the mixer after the fade, and the next
    song no longer puts back the level from before it. **Another channel, host, port or
    kind** on the same entry forgets every fade's level: it belonged to another fader.
  - Manual control stopping the tunes' fades confused the user at first (2026-10-30);
    left as designed (manual and automatic fades would fight), and its tooltip now says
    so. A click on the fader while it's automatic opens a note saying so, with a "Turn on
    Manual control" button; with manual control on, "Automatic song fade-out disabled"
    follows the checkbox in the warning colour (user requests 2026-10-30).
- **When**: the app follows the snapshot (`fadeStartMs`, `fadeMs`, `changeFade`, §4.3) by
  the heard position (`app_mixer.cpp`): when it reaches the fade, the mixers ramp over
  what's left of it with the player's square law (`fadeLevelDb()`), an update every 25 ms,
  to -inf. A wake is scheduled for the fade, so it happens with the window hidden too.
  When the next song is heard (another tune or subtune, a restart, Play after Stop), the
  faders it lowered go back up; a fader nothing lowered isn't touched.
- **A mixer that doesn't answer** the level query isn't moved (an error in the log): a
  guessed level could raise a fader the user had down. Connections are retried at most
  every 2 s.
- **With "Fade out" off**, no mixer fades either (user decision 2026-10-30; until then the
  player still timed the fades for an active mixer, at full level, and the mixer did the
  fade). Each mixer row has the same setting as a checkbox, "Fade out songs", above Manual
  control; off, an automatic mixer's row says "Song fade-out
  disabled" in the warning colour, and a click on that turns it on.
- `MixerController` owns one thread; its calls return at once. Tests: the protocol's bytes
  and lines, the fader law, and a fake X Air on 127.0.0.1 (a fade, a fixed level, no
  answer, a test). In the app, a fake X Air in Python saw the change fade (0.5 s), the
  restore at the next subtune and a song-end fade (1.5 s on a 6 s subtune). Three early
  runs saw no mixer traffic at all, unexplained (a stale binary is the likely cause;
  **watch for it**).
- Size: about 50 KB of code per architecture. No new dependency.

## 8. Future features (not in v1)

- **Visuals** (§5.9): a live register panel (#285), per-voice scopes and meters (#169),
  and a spectrum analyser and oscilloscope of the mix (#286). Built on core/sidstate.
- **Play statistics** (#343, §4.7): listening time, top artists and chips, per week,
  month and year; a setting (on by default) and a delete button.
- **Play history** (#287, §4.7): recently played, a heard counter, and filtering and
  sorting by heard. **Surprise me** (#288, §5.2) and a **random playlist** with filters
  (#338, §5.2). **Typo-tolerant search** (#289, §5.4).
- **U64 audio streamed back** to the host (#290, §7.1).
- **An Ultimate's SID setup, shown and configured** (#340, §7.1): UltiSIDs, FPGASID
  and real SIDs, on the U64 and the 1541 Ultimate-II+. **[OPEN]**
- **Mini player** (#346, user request 2026-10-12): a View menu item that swaps the
  window between a small size (the top bar only) and the full one, with the dock
  layout coming back untouched. What the small size shows, and staying on top, are
  **[OPEN]**.
- **Translations** (#347, user decision 2026-10-12): the UI in other languages, from
  language files a user can add. The strings are literals today, and sentences built
  from parts need templates; fonts and fixed widths to check. **[OPEN]**
- **Looked at and left out** (user decisions 2026-10-12): Wake via WiFi (didn't work on the user's U64 Elite),
  device config backup (no use case), "similar songs" (search, All by Author and the
  filters cover it), a built-in user guide (the tooltips do that for now; the user test
  will tell).
- **Remote control** (#344, user idea 2026-10-12) **[OPEN]**: driving the desktop
  flipSID from a phone or another computer. Two shapes: a local HTTP server with a small
  web page, or a hosted service the player
  connects out to.
  - To decide first: which shape; security (off by default, local addresses only, a
    pairing token, play controls but no settings); the protocol (our own JSON +
    WebSocket, or an MPD-compatible one that existing phone clients speak).
  - The hosted shape needs TLS, which flipSID doesn't have (§10): size to be measured.
- **An Ultimate's own files in the Browser** (#345, user request 2026-10-12)
  **[OPEN]**: browse the SIDs on the device's storage, play them in place or import
  them. The REST API has no directory listing that we found (`:info` only; unverified
  for folders), so listing and fetching probably need the device's FTP server.
  Read-only on the device.
- **Finding Ultimates on the network** (#339, §7.1): a subnet scan on a click, after a
  look at where scanning is allowed and whether the devices announce themselves.
  **[OPEN]**
- **USB SID output**: a HardSID 4U as an output device, beside the Ultimates (#261,
  #262, §7.3).
- **Network SID Device output** (#362, user request 2026-10-20) **[OPEN]**: play to a
  NetSID server (the JSidplay2 / ACID64 protocol, TCP 6581: JSidDevice, SID-Device,
  idunSID, SidPi) as another output device beside the Ultimates and USB SID devices.
  Whether to add it, and whether flipSID should also be a server, are undecided.
  Protocol notes and gotchas: [network-sid-device.md](network-sid-device.md).
- **Assembly64 search and download**, an idea only (no task) **[OPEN]**: its API
  (`hackerswithstyle.se/leet`) wants a `client-id` header that the server checks against
  a list of known clients (seen in Phosphor's source, 2026-10-10, which sends another
  app's id; not tested by us). flipSID would need its own id from Assembly64's
  maintainers before anything is built, and HTTPS, which flipSID doesn't have (§8.1
  decided on plain HTTP for HVSC).
- **Multi-SID / stereo**: per-chip settings and stereo placement for 2SID/3SID (#179;
  dual SID's mirror chip, §2.4, already holds two chips with their own profiles behind one;
  they already play with shared settings, §2.4), and forced extra-SID addresses for
  tunes with wrong headers (#255). Multi-SID on the Ultimate output is #256 (§7.1).
- **Smart playlists** (#263, user decision 2026-10-08): from a search, either save its
  results as a normal playlist (a snapshot), or save the search itself as a smart
  playlist that stores the query (text, filters, sort, an optional limit) and refills
  from the library. It's read-only, and "Convert to normal playlist" freezes it. Shared
  smart playlists resolve against the recipient's HVSC. The UI (how it looks different,
  how its query is edited) needs design. **[OPEN]**
- **Detected song lengths and loops** (#331, #332, §4.3): a detector of our own for tunes
  outside Songlengths, and length overrides as a number of loops. **[PROPOSED]**
- **Export to WAV/FLAC** (#180): render tunes or whole playlists to files.
  - **Export Tune as WAV** (built 2026-12-15, the user's request; **[PROPOSED]** as a
    whole): File > Export Tune as WAV… renders the heard subtune, as it's heard, to a
    file. `recording::exportTune()` (`tune_export.h`) makes a session as the player does,
    from the player's own `TuneFiles` (shared through the snapshot), the heard
    `EngineSettings` (profile, dual SID) and the dual SID separation, and writes it
    faster than real time on a thread of its own (`TuneExporter`).
  - The file: 16-bit PCM at 48 kHz; stereo for dual SID and for multi-SID tunes mixed in
    stereo, otherwise mono. It's the song length (3 min when nothing knows it), with the
    Fade out setting's fade (the player's curve, `fadeOutGain()`; at most a quarter of
    the length; else a 5 ms ramp). The volume and mute aren't applied.
  - It's written to `<name>.part` and renamed at the end, so a cancel (File > Cancel
    Tune Export) or a failure leaves whatever file was there. The progress and the
    result show in the status bar.
  - The suggested name: "Author - Title #subtune.wav" (the subtune only for tunes with
    several).
  - Checked (`recording_tune_export_test.cpp`): the file is the session's output sample
    for sample (Lankila), at the length, faded; both dual SID chips are in it; cancel and
    failure leave the old file; the thread reports once. Not verified: the menu and the
    save dialog by hand; GCC, Clang and macOS builds.
  - Not built: FLAC (libFLAC, about 0.4 MB with the recording, §2.5); other rates and
    formats; all subtunes or a whole playlist; one file per dual SID chip; tags.
- **Export to compressed formats** (#252): MP3, AAC, ALAC, AIFF or others, the formats
  TBD. Each encoder is weighed for licence and size (AAC has no free encoder on Linux).
  The cheap route to weigh first (#481, 2026-11-17): MP3 and Ogg through an **external
  ffmpeg** found on PATH or set in Settings, piping our PCM to it or converting the
  finished FLAC; the formats show only when ffmpeg is found, and nothing is added to the
  binary. Seen in another player; the user wants it considered.
- **HVSC download and update** (#181, §8.1): decided 2026-10-11 and built by 2026-10-12
  on macOS: download, unpack, check, install, the first-start dialog, the HVSC window
  and the weekly release check. The UI's details are **[PROPOSED]**; Linux and Windows
  are untested.
- **Per-voice mute/solo** (#258) with libsidplayfp's own `mute(sid, voice, on)`, so no
  library patch. Our reSID and Lankila builders still have to be checked for it.
- **Research: the filter off while seeking** (#259): forward seeks fast-forward at about
  20× on reSIDfp; skipping the filter may be faster. To measure, and to check for
  glitches when it comes back on.
- **Research: stereo width with mono bass** (#260) for multi-SID tunes: a mid/side width
  control with the low end kept mono. Worth it or not, decided by listening.
- **Chip heuristic** for tunes whose header says unknown/either (§4.2).
- **Community chip presets on reSIDfp and reSID** (#239): resid-fp's measured chips by
  Grue, Trurl and others, fitted to reSIDfp's curve and reSID's bias (§2.4, "Chip
  presets"). They already play as they are on the Lankila engine (#240, built
  2026-10-06).
- **Selectable reSID filter model** (#204): `filter.cc` (the JSIDPlay2/DeepSID sound, with
  the Light/Average/Dark 8580 option) next to `filter8580new.cc` as a per-profile
  setting. Needs reSID built twice in separate namespaces (~+180 KB per architecture) or
  one SID core with two filters. Both calibrated on SOASC recordings.
- **HVSC song-length submission export** (§4.3).
- **Record from a real C64** (needed soon after v1): the player commands a 1541
  Ultimate-II+ over the network (§7.1) to play each tune in a playlist and records the real
  SID audio.
  - **Audio input comes from an audio interface** (miniaudio capture). Not from the
    Ultimate 64's network audio stream, which the user doesn't trust for quality.
  - **Dual-chip recording in one pass**: the user's C64C has a **SIDFX** with a 6581 and
    an 8580. By default, SIDFX sends the same writes to both chips (mirrored), so no
    software configuration is needed. SIDFX has a **physical output switch**: set it to
    "SID1 left, SID2 right", and one playback produces a 6581 recording and an 8580
    recording at the same time. Each channel is saved as its own file (`… [6581].flac`,
    `… [8580].flac`); a stereo file is optional.
    - The app can't read the switch position. The pre-run level check confirms that both
      channels carry signal and that they differ (the same audio on both sides suggests
      the switch is in a mono position), and the app shows a checklist before a batch run.
    - Which chip is in which socket is a recording setting (e.g. SID1 = 6581), used to
      name the files.
    - 2SID/3SID tunes can't be mirrored. They're recorded as real stereo (SID1 left, SID2
      right) and tagged that way.
    - Per-channel level calibration, because the two chips' output levels differ.
  - One file per tune/subtune (per chip), named from HVSC metadata (author, title,
    subtune), as WAV or FLAC.
  - Timing comes from the song length database. The recording starts on the command
    and is trimmed on the first audio onset (a threshold), so network and startup delay
    doesn't cut the start. It ends after the song length plus a short tail, or on silence
    detection.
  - The input level is checked before a batch run, with a warning on clipping or on
    silence (cable or device problem).
  - Unattended batch runs: progress, retry on failure, a resume point, and a log of what
    was recorded.
  - **The input is the playlist JSON itself** (user decision 2026-11-17; #170): an entry
    carries the MD5, subtune, path, title, author, `lengthMs`, chip override, profile and
    SID addresses, so one file gives the order, the length to stop on and each tune's
    emulation settings. `sid_record`'s session JSON stays for the comparison takes
    (§7.3). The same runner records **from the emulation** too, offline and faster than
    real time (`tools/flipsid_render` has the render); that path comes first, since it
    needs no hardware. What exists today: the capture library and `sid_record` (#435,
    #439) with an Ultimate side written but not yet tried on a C64; no FLAC writer, no
    playlist reader in the tool, no UI. First asked for by a tester (2026-11-17) for a
    DJ set recorded from a real C64.

### 8.1 HVSC download and update (#181)

Planned and decided with the user on 2026-10-11. **The engine was built that day**: the
download, the unpacking, and the installing over a collection (`src/hvsc`), tested
against hvsc.brona.dk and HVSC #85. **The UI was built on 2026-10-12** (decisions 5, 8
and 9): the first-start dialog, the HVSC window, the release check at startup with its
setting, the status bar item and the Settings line. See "The UI as built" below; what it
decides beyond the user's decisions is **[PROPOSED]**. Tested on macOS. The two new
libraries build with MSVC and the hvsc tests pass there (#350), and on Linux aarch64
(GCC 13 in the release container, #337, 2026-11-15), where the whole first run, download
and unpacking included, was done in an Ubuntu 24.04 container under Xvfb (§2.2, "Release
packages"). Linux x86_64 and MinGW are unverified, and the UI hasn't been tried on Windows.
Findings are from hvsc.brona.dk and HVSC #85 on those days.

**What HVSC publishes**

| | #85 |
|---|---|
| Full release | `HVSC_85-all-of-them.7z`, 84.8 MB; `.rar`, 101.8 MB. **No zip since #74** |
| Update from #84 | `HVSC_Update_85.7z`, 3.5 MB: 587 new and 43 fixed files, `DOCUMENTS/`, the script `Update85.hvs` and a Windows `update.exe` |
| Unpacked | 376 MB, 61,324 files, under one `C64Music/` folder |
| 7z methods | solid, 2 blocks: LZMA with a **340 MB dictionary** + BCJ2 (the SIDs), PPMd order 11 with 256 MB (the documents) |
| Version check | `DOCUMENTS/hv_sids.txt`, 37 bytes, "Release 85" (served unpacked by hvsc.de and brona.dk) |
| Server | `Accept-Ranges: bytes` (resuming works), HTTPS and plain HTTP |

The 7z command-line tool tested the full archive in 5 s with 537 MB peak memory (an M-series
Mac). No checksum or signature is published that we found; 7z's own CRC32 per file catches
a broken download, not a forged one.

**Decisions** (the user's, 2026-10-11, unless marked)

1. **Always the full release, never the update packages.** An update means running HVSC's
   script language (`Update85.hvs` has MOVE, REPLACE and DELETE blocks and edits of SID
   headers: TITLE, RELEASED, SONGS, SPEED, SIDMODEL, INITPLAY) on a tree that must be
   exactly the previous version. The full archive is 85 MB twice a year, needs no
   interpreter, and repairs a damaged collection as a side effect.
2. **Unpacking 7z: libarchive**, tested 2026-10-11 on the real #85 archive.
   - **The LZMA SDK's ready-made C reader doesn't open it.** Built from SDK 25.01 with
     PPMd on (`Z7_PPMD_SUPPORT`, off by default), it unpacks the documents block and
     then stops with "decoder doesn't support this archive": HVSC's SID block is LZMA
     followed by BCJ2 with BCJ2's three side streams stored raw (2 coders, 4 pack
     streams), and the reader knows BCJ2 only in 7-Zip's standard 4-coder layout. The
     sample reader is 91 KB.
   - **libarchive opens it.** macOS's `bsdtar` (libarchive 3.7.4 with liblzma 5.4.3)
     unpacked all 61,324 files in 14 s with 451 MB peak memory; Commando's MD5 matched
     the local copy. It is BSD-2-Clause, reads the format at a high level (open, next
     entry, read data), and would also read a zip or a tar if HVSC changed its packing
     again, as it did at #75.
   - The price: two dependencies, libarchive (BSD-2-Clause) and **liblzma** from xz
     (0BSD), which its 7z reader needs for LZMA.
   - **Size, measured 2026-10-11** (user decision the same day: go with libarchive):
     libarchive 3.8.9 and liblzma 5.8.4 as static libraries with every option off, and a
     test program that enables only the 7z reader, `-O2`, dead-stripped and stripped,
     against an empty program: **+169 KB on arm64, +155 KB on x86_64** (code 97 KB,
     tables 31 KB on arm64), so about 0.32 MB on the universal macOS binary (4.65 MB in
     Release today). Only what the 7z reader reaches is linked: the libraries
     themselves are 1.2 MB and 0.2 MB. Windows and Linux aren't measured. The test
     program read #85 in full (61,326 entries, 375,754,138 bytes, as 7z lists it) in
     6.5 s with 434 MB peak memory.
   - **In `lib/` since 2026-10-11** (`lib/cmake/xz`, `lib/cmake/libarchive`): both are
     built by their own CMake with everything optional off, as SDL3 is; liblzma with
     decoders only. CMake's `FindLibLZMA` wants a built library with encoders (without
     it libarchive turns LZMA off, and the reader says "LZMA codec is unsupported"), so
     the wrapper gives it the answers and our `liblzma` target. libarchive's configure
     checks add about a minute to the first configure of a build directory. Built on
     macOS and, since #350, with MSVC; **Linux and MinGW are unverified**.
   - **The unpacker as built** (`src/hvsc`, `hvsc/unpack.h`): `unpackArchive(archive,
     into, progress)` enables only the 7z reader, writes plain files and folders with
     our own code (no links, nothing of libarchive's disk writer), refuses a name that
     leads out of the folder (`safeEntryPath()`: absolute, `..`, a drive or stream
     colon, control characters), and stops when the progress function says so. Progress
     is files and bytes written and how far the reader is into the archive, which on
     #85 only moves forward and ends at 83.9 of 84.8 MB (the headers are at the end).
     On #85 in a Debug build: 61,324 files, 375,754,138 bytes, 22.6 s with the writing
     and the deleting afterwards, 470 MB peak memory. Tests: `hvsc_unpack_test.cpp` on
     an 870-byte hand-made archive packed the same way (PPMd, and LZMA with BCJ2's side
     streams raw), a damaged and a cut one, cancelling; a real release when
     `FLIPSID_HVSC_ARCHIVE` names one.
   - The other route, kept as the fallback: the SDK's primitives (`LzmaDec`, `Bcj2Dec`,
     `Ppmd7Dec`, its header parser) with a folder decoder of our own for this layout,
     about 300 lines and 90 KB. Smaller, but it is the low-level code we'd rather not
     own, and it breaks when HVSC's packer settings change.
   - Out: miniz (no zip), RAR (unrar's licence isn't GPL compatible), system tools (the
     project rules them out; Windows' and Linux's vary).
3. **Transport: plain HTTP** (user decision, 2026-10-11: "no need to complicate with
   https"). hvsc.brona.dk, which the official site's downloads point to (the user's
   finding), serves the archives over plain HTTP (checked: 200 with `Content-Length`
   and ranges). Our own HTTP client (`ultimate/http.h`, #266) does it on all three
   platforms once it can write a body to a file, ask for a range and follow a redirect.
   Known and accepted: nothing checks who sent the file (7z's CRCs catch damage, not
   forgery), and the host may drop plain HTTP one day; HTTPS through the OS is the
   answer then, not before.
   - **As built, 2026-10-11.** The client got a body sink (`http::performTo()`,
     `BodySink`): the body goes to a function piece by piece, with no 16 MB limit and
     nothing kept in memory; `perform()` is unchanged. `hvsc/download.h` builds on it:
     - `downloadFile(url, to, progress, cancel)` writes `<to>.part` and renames it into
       place only when it is whole, so a file at `to` is always a whole one.
     - **Resuming**: after a failure or a cancel the part stays. The next call asks for
       the rest (`Range: bytes=N-`) with `If-Range` and the ETag or Last-Modified of the
       first answer, kept in `<to>.part.info`. A file that changed on the server then
       comes whole (200) instead of being glued to the old part; a part without its note,
       a 416, or a 206 for another range than asked starts over.
     - Up to 5 redirects, to http addresses or paths on the same host. A redirect to
       `https://` is its own error ("the server now sends this download to HTTPS"), so
       the UI can say what happened the day the host drops plain HTTP.
     - `fetchText()` and `parseHvscRelease()` for the release check (`hv_sids.txt`).
     - The HTTP client still lives in `src/ultimate` (it was written for the Ultimate),
       so `flipsid::hvsc` links that module. Moving it to a module of its own is tidying
       for later.
     - Tests (`hvsc_download_test.cpp`) against a loopback server: whole file, broken and
       resumed, changed file, 416, wrong range, redirects, HTTPS redirect, 404, cancel,
       nothing listening. Against **hvsc.brona.dk** (optional, `FLIPSID_HVSC_URL`): the
       release check read "85", and #85's update package was stopped after 1 MB and
       resumed with a 206 to its full 3,461,265 bytes.
4. **The source**: hvsc.brona.dk, the address in the settings file so it can change
   without a new build.
5. **A first-start dialog**: "Where are your SID files?" with two ways on; since
   2026-11-14 three, in two levels (user decisions 2026-11-13 and -14, below):
   - **Download HVSC (recommended)**: flipSID's own folder in the user data directory is
     suggested, and the user can pick another.
   - **I have SID files already**, which opens two ways: **An HVSC folder** (a folder
     without HVSC's metadata, `DOCUMENTS/Songlengths.md5` and `STIL.txt`, gets a
     warning that says what will be missing, song lengths, STIL texts, HVSC paths, and
     can be used anyway), or **Other SID files: fetch only HVSC's song lengths and tune info**
     (the documents alone, below, with an optional folder of SIDs).
   - It also asks whether to **check for new HVSC releases** (ticked by default), and can
     be skipped: the app works without a collection.
6. **Replacing safely, and what is kept.** Before an update the window says, in these
   words or close: everything the release has at its top (HVSC's folders `DEMOS`,
   `GAMES`, `MUSICIANS`, `DOCUMENTS`, `update`, and its files there) replaces what the
   collection has under the same name; every other folder and file at the collection's
   top is kept as it is. A file the user put **inside** one of HVSC's folders is
   replaced with the rest, which the text says too. It also says how much free space is
   needed and doesn't go on without it: the archive plus the release unpacked beside
   the old collection, asked for as 6 times the archive plus 32 MiB, **542.5 MB for
   #85**, which the window shows as "543 MB" (the old collection's 376 MB comes back at
   the end). (This line said 541 MB until 2026-10-12: the 32 MiB had been added as 32.)
   - **As built, 2026-10-11** (`hvsc/install.h`, `hvsc/update.h`).
     `updateCollection()` is the whole way: download to `C64Music.download/` (the part
     stays after a failure or a cancel, and a whole archive is used again), unpack into
     `C64Music.new/`, check that it says the release asked for and has at least 50,000
     files, then `installRelease()`. That one only renames: each of the collection's
     entries that the release also has goes aside (`C64Music.old/`), the release's goes
     in, and the old ones are deleted when all are in. A failure on the way moves them
     back, so the collection is the old one or the new one. `planInstall()` gives the
     three lists (added, replaced, kept), but it needs the unpacked release, so the
     window shows them **after** the update. Before the click it shows the rule in
     words and the collection's own top entries (`ownTopEntries()`), see "The UI as
     built".
   - **#85's archive has 16 entries at its top** (seen in a fresh install, 2026-10-12):
     the five folders, `readme.1st`, and ten disk images (`10_Years_HVSC*.d64/.d71/.d81/
     .dfi`, `20_Years_HVSC.d64`, `HVSC_Intro_41`–`44.d64`). `ownTopEntries()` leaves
     them off the "yours, kept" list by name pattern (`<n>_Years_HVSC*`, `HVSC_Intro_*`).
   - "HVSC's own" is what the **new** release has at its top. A folder an older release
     had and the new one dropped would count as the user's and stay; HVSC's top folders
     haven't changed in the releases looked at.
   - Free space is checked when the server has said the archive's size, at the start of
     the download, and since 2026-10-12 also when a whole archive is already waiting. A
     damaged or wrong archive is deleted so the next try fetches it
     again; a cancel while unpacking keeps it.
   - **Names are the file system's** (2026-10-12). `installRelease()` asks the disk
     whether an entry is there, and on a volume that ignores case (what macOS and Windows
     make by default) `DEMOS` finds a folder spelled `Demos`, which is then replaced.
     `planInstall()` and `ownTopEntries()` decide the same way now, so neither list says
     "kept" of a folder that goes; before, they compared the bytes. On a volume that
     tells the spellings apart, `Demos` is the user's own and stays. The guessed disk
     image names count as HVSC's in any spelling.
   - **Where it refuses to start** (`updateObstacle()`, `UpdateError::Folder`; nothing
     is fetched or removed first). **[PROPOSED]**
     - **A folder that isn't an HVSC** (no `hv_sids.txt` that names a release, no
       `Songlengths.md5`) **with entries under HVSC's top names**: a download into
       `~/Stuff` would have replaced the user's own `Demos` or `Documents` folder with
       everything in it. HVSC's folders still go in beside anything else there.
     - **`<collection>.download` or `<collection>.new` that isn't the update's own.**
       The update empties and removes both, so each gets a marker file
       (`.flipsid-update`) when it is made; a folder of that name with things in it and
       no marker is somebody else's (a release unpacked by hand, say) and is left
       alone. An empty one is taken. A part left by a build from before the marker
       counts as foreign: remove the folder by hand once.
     - **A collection that is a disk of its own** (a drive's root or a mount point): the
       work folders beside it would be on another volume, where the last step's renames
       can't reach. The message says to use a folder on it. Mount points aren't told
       on Windows (unverified there): the install fails at its first rename, with the
       collection as it was.
   - **A symbolic link is followed first** (`resolvedCollection()`): the work folders
     are beside the folder the link leads to, on its volume, where the free space is
     measured too. Beside the link, the archive and 376 MB unpacked went to a disk
     nobody had checked, and the install could never succeed.
   - Tests (`hvsc_install_test.cpp`): the lists, the swap with the user's folders kept,
     a failed swap undone, and the whole update from a loopback server (broken and
     resumed download, wrong release, not an archive, HTTPS redirect, cancel while
     unpacking and going on without the server). **Against hvsc.brona.dk** (optional,
     `FLIPSID_HVSC_FULL_UPDATE`): the check said #85, 84,827,547 bytes came down, 61,324
     files were installed over a small collection with its own folder and file kept, in
     42 s with 550 MB peak memory (Debug build).
7. **The user's data is outside the collection** already (lengths, overrides, playlists,
   likes: found by MD5), so a new release can't lose it.
8. **Checking for a new release**: asked at the first start (decision 5), changeable in
   Settings. When on: at startup, at most once a week, only `hv_sids.txt` (37 bytes) is
   fetched, and "HVSC #86 is available" shows in the status bar. A button checks on
   demand. Nothing is downloaded without a click.
9. **UI**: its own **HVSC updater window** (an ImGui window, File ▸ HVSC…): installed
   version, the check, what will be replaced and kept, the space needed, progress (MB,
   then files unpacked) and Cancel. Playing goes on meanwhile. Settings ▸ HVSC shows
   the version and opens it; the empty Browser offers the first-start dialog again.
   Afterwards the usual rescan.

**The UI as built** (2026-10-12; macOS). Everything in this block that the decisions
above don't say is the assistant's choice and **[PROPOSED]**; the list for review is in
"Open questions".

*Where the code is*

| Part | Where | Notes |
|---|---|---|
| The worker | `hvsc/updater.h`, `hvsc::Updater` | One job at a time on its own thread (a check or an update); a mutex-guarded `Snapshot`; `onChange` on state and phase changes and at the end only. `releaseCheckDue()` is there too |
| The window and the dialog | `ui/hvsc_window.h`, `ui::HvscWindow` | Pure ImGui: an `HvscView` of texts and numbers in, `HvscCommands` out. `flipsid::ui` doesn't link `flipsid::hvsc` |
| The policy | `apps/flipsid/hvsc_view.h` (in `flipsid_cli`) | No SDL: when the dialog is due, what is at a folder, the folder checks, the view from the settings and a snapshot. Unit-tested (`hvsc_view_test.cpp`) |
| The glue | `apps/flipsid/app_hvsc.cpp` | Owns the updater, redraws its progress while it is busy (below), applies a finished job |

*Settings* (`settings.json`, a new `hvsc` group, `schema` still 1; §4.5): `source`
(`null`: `http://hvsc.brona.dk/HVSC`; no widget, decision 4), `checkReleases`,
`lastCheck` (Unix seconds), `latestSeen`, `asked`.

*The first-start dialog* ("Where are your SID files?", a modal)

- **When**: at startup while `hvsc.asked` is false, no HVSC folder, Songlengths.md5 or
  STIL.txt is set, and the settings file was read or doesn't exist yet. Never after a
  damaged or unreadable settings file, without a settings directory, or in the
  self-test. Continue and Skip both set `asked`; quitting without an answer doesn't.
  **[PROPOSED]**
- **The recommendation first** (user decision 2026-11-13): the dialog and the HVSC window
  open with one sentence, "flipSID works best with the latest High Voltage SID
  Collection (HVSC): the free archive of C64 music, 60,000+ tunes with their song lengths
  and tune info. Let flipSID download it: it unpacks the collection, keeps it up to date
  and lists every tune in the Browser and Search." **"Download HVSC (recommended)" is the selected
  choice**, into the app's folder, so Continue works at once; the download's button in
  the window carries the size ("Download HVSC #85 (84.8 MB)", "about 85 MB" before the
  server said). Before 2026-11-14 "Use a folder I have" was selected so one click never
  started an 85 MB download; the recommendation won.
- **Two levels, only the chosen branch open** (user decision 2026-11-14: "diverge the
  choices earlier on and then show more", not a long list of every option): the first
  choice is Download HVSC or "I have SID files already"; under the second, "An HVSC
  folder" or "Other SID files: fetch only HVSC's song lengths and tune info". A branch that
  isn't chosen is one line; the chosen one shows its field and lines. The window's
  no-collection state shows the same block (`HvscWindow::drawChoices()`), with its own
  button instead of Continue; the branch last chosen under "I have SID files" is
  remembered within the session (`haveChoice_`). **[PROPOSED]**
- All three ways have a typed path field beside Browse…, because the macOS folder sheet
  can fail to appear (#207). **[PROPOSED]**
- A folder without `DOCUMENTS/Songlengths.md5` gets the warning of decision 5 in the
  warning colour and can be used. Settings' HVSC folder says the same, where it was an
  error before. **[PROPOSED]**
- **The download's default folder** is `C64Music` in the user data directory; on Windows
  `%LOCALAPPDATA%\flipSID\C64Music`, beside the index cache, so 376 MB doesn't roam with
  the profile (Windows unverified). **[PROPOSED]**
- **Download** opens the HVSC window and starts the update. The HVSC folder is set only
  **after** the install succeeds, so the Browser never shows a folder that isn't there
  yet. **[PROPOSED]**
- The tick "Check for new HVSC releases" is on in the dialog. **The setting itself
  defaults to off**: users from before the dialog were never asked, so they get no
  startup traffic until they tick it in Settings or the HVSC window. **[PROPOSED]**
- The empty Browser has "Choose or download…", which shows the dialog again. Asked
  again, **the tick starts as the setting is**, not on, so Continue doesn't turn the
  weekly check back on for a user who turned it off. **[PROPOSED]**
- **While HVSC is being downloaded** that button opens the HVSC window instead (the
  progress and Cancel): the dialog's answers would be dropped, since one job runs at a
  time, or overtaken at the download's end. **[PROPOSED]**
- **A typed folder has to be a whole path.** "C64Music" would be wherever the app was
  started from (`/` from the Finder), so the field says "Give the whole path, from the
  disk's root" and the button stays off. A `~` at the start is the home folder (not on
  Windows), and the line under the field says where that is. Settings' own HVSC field
  is as before: the library takes it as typed. **[PROPOSED]**
- **The Download field's line** also says what the engine would refuse (decision 6,
  "Where it refuses to start"), as a problem that keeps the button off: things of the
  user's under HVSC's names, a `.download` or `.new` folder in the way, a disk of its
  own.

*The HVSC window* (titled "High Voltage SID Collection (HVSC)" and File ▸ High Voltage
SID Collection (HVSC)…, after Refresh Library, no shortcut; floating, sized to its
content, Escape closes it; the window id stays `HVSC`, so its saved place holds)

- **For a new user** (user request 2026-11-13): the recommendation sentence above, dim,
  at the top in every state. Without an HVSC the order is status ("Not installed yet";
  "HVSC #85's song lengths and tune info, no collection" or "A folder of SIDs, with HVSC
  #85's song lengths and tune info" with the documents alone), the two-level choices with
  the chosen way's button, then a line and the release check last; with one, the check
  comes before the update, since new releases are the point then. Texts short: people
  don't read long ones; the update's explanation is one sentence.
- **Old releases** (user decision 2026-11-13; built 2026-11-14 **[PROPOSED]** in its
  details): flipSID is tested with **#85** only (`hvsc::testedRelease`); the formats of
  the releases between have not been tried. **Before #68 is refused**
  (`hvsc::minSupportedRelease`): #68 brought `Songlengths.md5`, keyed by the whole
  file's MD5, which is the identity tunes have here (§4.1); #67 and before had only
  `Songlengths.txt` with another hash, so their song lengths can't be read. (That #68 is
  the first release with the file is from memory of HVSC's release notes, not verified
  against them.) Refused means: the folder is a *problem* in the first-start dialog's
  HVSC field (Continue stays off), in Settings' HVSC line ("HVSC #60, too old") and in
  the window, in red: "HVSC #60 is too old for flipSID, which needs #68 or later: its
  song lengths (Songlengths.md5) came with #68. Update it; the update keeps your own
  files." An already configured old collection still opens (its tunes play, without
  lengths), and at startup the HVSC window opens on it as it does for a missing folder,
  with the update as the way out (decision 6 replaces HVSC's folders and keeps the rest).
  **#68–#84 get a warning** under the status line, in the warning colour: "HVSC #80 is
  older than #85, which flipSID is tested with. Update it for the latest tunes, song
  lengths and tune info." `ui::hvscAgeText()`; the numbers travel in `HvscView::minRelease`
  and `testedRelease`, so the ui module doesn't link hvsc.
- **HVSC's documents alone** (user decision 2026-11-13; `hvsc/documents.h`): for a user
  with SID files who doesn't want 85 MB, "fetch only HVSC's song lengths and tune info"
  fetches `hv_sids.txt`, `Songlengths.md5`, `STIL.txt` and `BUGlist.txt` (about 9 MB:
  5.2 + 3.75 MB + 7.5 KB + 37 bytes for #85) from the source's **unpacked**
  `C64Music/DOCUMENTS/` (hvsc.brona.dk serves the whole collection unpacked beside the
  archives; checked 2026-11-13 with HEADs: 200 with the sizes above) into the settings
  directory's **`hvsc-documents/`** (user decision: under the settings folder; 9 MB may
  roam on Windows), through the updater (`Updater::documents()`, `Job::Documents`,
  cancel and the status bar item as an update's: "HVSC documents: 42 %"). The sizes are
  asked with HEADs first for the bar; each file is downloaded as `<name>.new` (resumable
  as any download) and all take their names only when all are there, so the folder never
  mixes releases; a `Songlengths.md5` without the `[Database]` header (an error page) is
  refused; a missing BUGlist.txt is tolerated. Then Settings' Song lengths and STIL are
  set to those files (§4.5: they go before any collection's own), the optional **folder
  of SIDs** becomes the HVSC folder (a plain folder: its tunes are listed, lengths and
  STIL come from the documents; an HVSC there is told its own documents are read over),
  and `BUGlist.txt` beside a standalone `Songlengths.md5` is read without a setting of
  its own (`applyLibrarySources()`). The documents' release (`hvsc::documentsRelease()`,
  `hv_sids.txt` beside a `Songlengths.md5`) is what the weekly check and the status bar
  compare against when no collection is installed, and the button becomes "Update the
  song lengths and tune info to #86". No new settings member: the folder is derived from the
  settings directory and the release read from the file. Shipping the documents in the
  package was rejected: they would double the 5 MB budget and go stale twice a year.
- **A finished download closes the window** (user decision 2026-11-14), the documents'
  and the collection's alike: its job is done, the status bar's 30 s notice says what
  was installed, and the Browser has the tunes. A failed one leaves the window open with
  the error (the notice only when the window isn't open).
- **What is there**: "HVSC #85 installed" with the folder, "HVSC, release unknown"
  (documents but no `hv_sids.txt`), "Not an HVSC collection" or "Not installed yet".
  The release is `hvsc::installedRelease()`, read on a thread of its own at startup,
  when the folder changes, when the window opens or the app comes to the front with it
  open, at "Check now" and after an update. So the HVSC window's facts and the status
  bar item don't stall the UI over a folder on a dead network drive, and a quit doesn't
  wait for that read. **Settings' HVSC line and the folder fields' checks still read on
  the UI thread** (`checkSettingsPaths()`, `checkHvscFolder()`), as Settings' path
  check always did: with the collection on an unreachable mount, opening Settings
  waits for it. Moving those is a task of its own.
- **The folder** (the user, 2026-10-14): a click on its path (either button) gives a menu,
  "Open in Explorer" ("Open in Finder", "Open in File Manager") and "Copy Path". It opens
  the folder itself (`openInFileManager()`: Explorer's "explore", `open`, SDL_OpenURL()),
  not its parent with it selected as the Browser's "Show in Explorer" does for a tune.
  **"Change Folder…"** under it is Settings' HVSC folder picker, so the collection can be
  changed here after an install; it is off while a job runs, which writes to the folder
  it started with. Nothing is moved or deleted. Tried on Windows 11.
- **A folder that isn't there** (moved or deleted; the user, 2026-10-14): the probe says
  so (`HvscFacts::missing`), and the window says "The collection's folder isn't there"
  in the error colour, with the path (no Open: nothing to open), "Moved or deleted?
  Change Folder… to where it is now, or download HVSC into it again below", and the
  download field set to that path. **At startup** the first probe that finds it missing
  opens the window, once; later it doesn't pop up. **The Browser's "N problems"** opens
  the HVSC window on a click when an HVSC folder is set, else Settings (where
  Songlengths.md5 and STIL.txt of their own are). Tried on Windows 11.
- **Until that read has answered** the window says "Looking at the folder…" and offers
  neither an update nor a download: "Not an HVSC collection" with a live Download
  button into the default folder would be wrong for an HVSC on a slow drive, and its
  download would take the collection's place in the settings. **[PROPOSED]**
- **Check now**, the result ("HVSC #86 is available", "Up to date (#85)", the failure in
  the error colour), the time of the last answer, and the weekly tick.
- **Before the click**: decision 6's rule in words, the collection's own top entries as
  "Yours, kept", the download size and the free space needed and available. The exact
  added, replaced and kept lists come after the update. There is no stop between
  unpacking and installing to confirm them. **[PROPOSED]**
- **Sizes**: "Check now" also asks the archive's size with a HEAD request
  (`remoteFileSize()`), so the window can say "84.8 MB" and "543 MB needed"; until then
  it says "about 85 MB" and "about 540 MB". Sizes are decimal, as HVSC's site gives
  them: decision 6's 542.5 MB reads "543 MB". The update button is off when the free
  space is short (by #85's size while the real one isn't known), or when something is
  in the update's way ("Where it refuses to start"), which the window names; the
  engine's own checks stay behind it. "Check now" reads the free space again, so the
  button comes back after room was made. **[PROPOSED]**
- **Buttons**: "Update to #86" (highlighted), "Install #85 again" when up to date (a
  repair, decision 1), "Install the latest release" before any check. Without an HVSC
  in the folder: a folder field with the default, Browse… and "Download HVSC".
  **[PROPOSED]** The field holds the collection's folder when one is set (an empty
  folder, or a folder of SIDs, whose own entries at the top are kept), else the default,
  and is set again whenever the collection changes: after "Change Folder…" it pointed
  at the old folder (the user, 2026-10-14). A folder typed into it stays while the
  collection does.
- **While it runs**: "Downloading HVSC #85" with "31.2 of 84.8 MB", "Unpacking" with
  "12,340 files unpacked", "Installing…", and Cancel. Cancel is off while installing,
  which only renames and must finish. An update that wasn't told the release (the first
  start's, or the button before any check) first shows "Looking for the latest
  release…", with Cancel, and "HVSC: starting" in the status bar; the last try's result
  is off the screen while a new one runs. **Closing the window doesn't stop the job**;
  the status bar shows it. **[PROPOSED]**
- **Progress frames** (2026-10-14, Windows): the updater announces phases and the end,
  not the megabytes and files, so while it runs (or the library scans) each frame asks
  for the next at the "Display refresh" rate, 15 a second by default (the user: the bars
  move at the rate a playing tune redraws). They're asked for after the frame, as the
  player's are. The 250 ms poll asked before it: a frame that started just after the
  deadline took it, the loop slept until the next input, and the bars stood still for
  seconds (seen on Windows 11 with an alternative of this UI, kept on the branch
  `hvsc-wizard-alt`; the library's progress line had the same flaw).
- **Afterwards**: "HVSC #85 is installed: 61,324 files." and the three lists (folded
  when long), or what failed. A cancel is said in the normal colour, with the note that
  the download goes on from there. With Settings' own Songlengths.md5 or STIL.txt set,
  a note says they still come from there (they go before the collection's, §3).
  **[PROPOSED]**
- **After a good update**: a download into a new folder sets the HVSC folder, which
  starts the usual scan; an update in place calls `LibraryService::refresh(false)` (the
  changed `hv_sids.txt` makes it read every file). With the window closed, the result
  shows in the status bar for 30 s.
- **A folder chosen while it downloaded stays**: the download's folder becomes the HVSC
  folder only when the setting is still what it was when the download started. If the
  user set another one meanwhile (Settings), the result says where the download is and
  that it isn't the HVSC folder. **[PROPOSED]**

*The release check* (decision 8)

- At startup, after the first frame, when the tick is on, a settings file can be
  written, an HVSC release is installed, and the last answer is 7 days old or older (or
  in the future: the clock was set back). **[PROPOSED]**
- **Only an answer is stamped** (`lastCheck`, `latestSeen`). A failed startup check is
  logged and tried again at the next start; only "Check now" shows the failure. When
  the two meet (the user presses "Check now" while the weekly check runs, or before it
  could start), the check that runs is the user's and its failure shows.
  **[PROPOSED]**
- The check fetches `hv_sids.txt` (37 bytes) and, when that names a release, sends the
  HEAD request for the archive's size: two requests, no download. Decision 8 says "only
  `hv_sids.txt`"; the HEAD could be left to "Check now". **[PROPOSED]**
- **The status bar item** "HVSC #86 is available" sits between the outputs and
  "Underruns" while `latestSeen` is above the installed release, so it survives
  restarts. A click opens the window; there is no dismiss. While a job runs the same
  place shows "HVSC #85: 42 %", "HVSC #85: unpacking". (The item has an ID of its own:
  by its text, a click that saw the percentage change between press and release was
  lost.) **[PROPOSED]**
- Turning the tick on doesn't check at once; the next start does.

*Running, quitting, power*

- **Quit during an update**: no question. The window is hidden, the job is cancelled
  and waited for (`Updater::stop()`) before the settings are saved; the part stays and
  the next try resumes it. While unpacking that wait includes deleting what was
  unpacked (seconds); while installing the quit waits for the install. **[PROPOSED]**
- **What a job that ended in that wait found goes into the settings**, which are saved
  next: a check's answer is stamped, and a first download that was being put in place
  becomes the HVSC folder. Before, the result was dropped: a complete HVSC on the disk,
  no folder set, and no question at the next start. Only the settings are touched (the
  library and the windows are on their way out); the next start scans.
- **The wait can't be cut short while the system looks up the server's name**
  (`getaddrinfo()` isn't interrupted, `http.h`): with a resolver that doesn't answer,
  the process stays for as long as that takes (tens of seconds; not measured), with no
  window. Doing the lookup on a thread that can be left behind would end it; that
  touches the HTTP client the Ultimate shares, so it is a task of its own. **[OPEN]**
- The read of the collection's folder isn't waited for at a quit: its thread is left to
  end by itself and touches neither the app nor the log from then on.
- An `ActivityHold` ("Updating HVSC") is held while an update runs, so macOS doesn't nap
  the unpacking behind a hidden window. **[PROPOSED]**
- The UI draws 4 frames a second for the progress while a job runs and the window is
  visible, none when hidden; the end wakes the loop either way.
- **Two flipSIDs updating the same collection at once**: nothing stops it. The engine
  has no lock, and the second run deletes the first's `C64Music.new/`. **[OPEN]**
- The folders an update leaves beside the repo's own `C64Music/` (`.download`, `.new`,
  `.old*`) are git-ignored.

*Debug actions* (§2.2): `hvsc`, `hvsc:check`, `hvsc:update`, `hvsc:cancel`,
`hvsc:folder:<folder>`, `hvsc:status`, `firststart`, `firststart:folder:<folder>`,
`firststart:use:<folder>`, `firststart:download[:<folder>]`, `firststart:skip`.
`hvsc:folder:` and `firststart:folder:` have the folder looked at at once, so
`hvsc:update` takes it with the window closed too; `hvsc:update` does nothing before the
collection's folder was looked at; the `firststart` answers carry the tick as the dialog
would start with it.

*Size*: the Release app (arm64, `build/release`) went from 4,780,968 to 5,046,616
bytes, **+266 KB**, when the app first linked `flipsid::hvsc`: libarchive's 7z reader
and liblzma (169 KB measured alone, decision 2), the download code, the updater and the
window. That is the first arm64 build over the 5 MB target (§2.5). The universal
binary, Windows and Linux aren't measured.

*Tested live, 2026-10-12* (a Debug build with its own `FLIPSID_PREF_DIR`, driven by
debug actions, screenshots read back):

- The dialog at a first start; a plain folder's warning; Skip; "use a folder".
- **One download from hvsc.brona.dk**: cancelled at 7.3 of 84.8 MB, started again and
  resumed from the part; 25 s for the rest, 18 s unpacking, 0.2 s installing; 61,324
  files; the folder became the collection and the library indexed 61,157 tunes.
- "Up to date (#85)" with the real sizes, "Install #85 again" (not run).
- A newer release, by a settings file that said #86: the status bar item, "Update to
  #86", the own entries listed. The update itself wasn't run (there is no #86).
- The weekly check at a start with an old `lastCheck`: asked, answered #85, stamped.
- A check against a dead address: the failure in the window.
- A quit 2 s into a download: the job stopped in 14 ms, the part stayed, the settings
  were saved.
- **Not tested**: an update in place over an older release in the app (the engine's
  tests cover it), the folder pickers, the mouse, a quit while unpacking or installing
  in the app (its parts have unit tests: `Updater::stop()`, `stampHvscCheck()`,
  `hvscFolderToAdopt()`), the status bar's result with the window closed, a failed
  download's messages other than "can't connect", Linux and Windows.
- **The review's fixes of 2026-10-12** (everything above that names "Where it refuses
  to start", "Looking at the folder…", the whole path, the quit's wait and the tick
  asked again) have unit tests and headless UI tests but **weren't run live in the
  app**; nothing was tested across two volumes or on a mount point (the tests have one
  volume), and the case-ignoring path was run on APFS only.

**Work, as tasks** (about 34 h; #181 is the umbrella)

| Part | Hours |
|---|---|
| libarchive and liblzma in `lib/`, 7z reader only, binary size: **done on macOS**; Linux and Windows builds to check | 4 |
| HTTP client: body to a file, ranges and resume, redirects, progress: **done** | 5 |
| The unpacker with progress and cancel, tests on a small hand-made archive: **done** | 6 |
| Install and replace: temporary tree, checks, swap, disk space, kept folders: **done** | 6 |
| First-start dialog, folder check and warning, the release check and its setting: **done on macOS** | 5 |
| Updater window, Settings line, status bar notice: **done on macOS** | 6 |
| Hand test on the three platforms: macOS by debug actions (above); the user's own hand test, Linux and Windows to do | 2 |

## 9. Far-future features (sparsely defined)

- **Other formats than SID, especially `.prg`**: playing a `.prg` needs a full C64
  (VIC, CIAs, KERNAL/BASIC ROMs, sometimes a drive), not just a SID player.
  - Easiest path: on the **Ultimate output** a `.prg` just runs on the real machine
    (the Ultimate can load and run programs directly).
  - Emulated path: embed a full C64 emulator core (candidates to evaluate later, with
    licence and size in mind), capture its SID output, and ideally show its screen.
  - Other music formats (e.g. MUS, or tracker/module formats) would be decided case by case.
  - Asked for by a tester (2026-11-16, #185).
- **Release metadata from CSDb / Assembly64** (#479, tester feedback 2026-11-16): the
  release a tune was in, its party and placing, group and sceners, as Browser views
  (by year, party, group, author) and Search filters. Sources to evaluate, with the
  people behind them asked first: the CSDb web service, the Assembly64 API or its
  database. A cache keyed by HVSC MD5 beside the index, fetched on request; startup and
  binary size untouched; licence and attribution to check. Not designed yet.
- **Export a playlist to a directory**: copy the tunes (SID/PRG files) into a folder
  with a sensible layout and names, plus the playlist itself (JSON + `.m3u`) and a
  `Songlengths.md5` subset, so the folder is self-contained.
- **Convert on export for real hardware**:
  - SID → **`.prg`** with **psid64** (#253): it relocates the tune and adds a small
    driver and info screen. It's GPL, so it can be embedded (linked from a pinned clone)
    if we want; its size, and whether to link it or run it as a tool, are still to check.
  - Pack several tunes into **disk images** (`.d64` / `.d71` / `.d81`) with a menu
    program. A tool to evaluate: **SidPirat** (https://csdb.dk/release/?id=251850):
    licence, command-line use, and whether to call it or reuse its approach (not checked
    yet).
  - Pack a playlist into an **EasyFlash 3 cartridge** (`.crt`) with a launcher menu.
  - Details to be defined; RSID tunes, and tunes that collide with the driver's memory,
    need special handling.
- **A DJ interface** (user idea 2026-11-06) **[OPEN]**: BPM, beatmatching, fast rewind
  and the like, for mixing SID tunes live. Whether it belongs in flipSID or in a separate
  sister app built on the same core libraries is undecided. Nothing is designed yet.

## 10. Decisions and alternatives considered

- **UI framework**: Dear ImGui over Qt (too big, with too many libraries to bundle), per-platform
  native UIs (three times the UI work), RmlUi (better for a stylised look, but fewer
  ready-made widgets), Slint (Rust toolchain) and JUCE (AGPL/commercial, heavier).
  **cycfi/Elements** was built and measured (2026-09): a ~490 KB example binary plus about
  3.5 MB of Cairo/pixman/FreeType/fontconfig/webp dylibs, CPU-rendered via Cairo (its
  Skia GPU backend is unfinished), GTK3 required on Linux, not production-ready by
  its own README, and no real-world apps found. Rejected.
- **Renderer**: OpenGL 3.3 over the SDL3 GPU API. SDL GPU requires D3D12/Vulkan/Metal, which rules out
  pre-Skylake Intel on Windows, many VMs and older Macs; a SID player gains nothing
  from it today. SDL_Renderer was the other option (widest reach).
- **HTTP client** **[PROPOSED]** (2026-10-08): our own small HTTP/1.1 client over
  sockets for the Ultimate (#266): plain HTTP on the LAN, multipart upload, timeouts and
  cancelling, a few tens of KB. cpp-httplib (single header, MIT) needs OpenSSL for
  HTTPS (unverified for its latest version), which alone would blow the size budget;
  libcurl is large and a big build to pin. HVSC downloads use the same client over
  plain HTTP (§8.1; user decision, 2026-10-11), so there is no TLS in flipSID: HTTPS
  through the OS (WinHTTP, NSURLSession, libcurl at run time on Linux) was proposed and
  set aside until a host needs it.
- **Plogue chipsynth C64 as an output** (#395, researched 2026-10-25, cut): not possible,
  from its product page and manual v1.005. Its SID player runs only from its own window:
  there's no command line, scripting, remote control or plugin parameter that loads a
  tune. As a plugin it takes MIDI notes and CCs, not register writes. Its ASID (register
  writes over MIDI) is output only, to TeensyROM or USBSID-Pico; ASID is also single-SID
  with no cycle timing, so 2SID/3SID and digis would suffer anyway. It's closed source
  and commercial, so each user would need a licence. Its accuracy (32 modelled chips,
  6581/8580 R1–R5) is Plogue's claim, not independently measured (unverified); it could
  still give reference recordings, as SOASC did. An ASID output of our own waits for a
  user request.
- **Unpacking HVSC** (§8.1, 2026-10-11): libarchive's 7z reader with liblzma, about
  160 KB per architecture. The LZMA SDK's small reader (91 KB) doesn't open HVSC's
  archives; miniz can't (no zip since #74); unrar's licence isn't GPL compatible.
  Update packages aren't used: the full release every time.
- **HVSC's UI** (§8.1, "The UI as built", 2026-10-12) **[PROPOSED]**: a window of its
  own with one worker thread, not a Settings page (an update runs for a minute and has
  progress and Cancel) and not the status bar's notice (a load clears it, and it can't
  be clicked). The exact added/replaced/kept lists are shown after the update, since
  they need the unpacked release; a confirmation stop between unpacking and installing
  was set aside (one more click for a rule the window has already said). The release
  check is off for users who were never asked. The folder pickers have their own
  dialog purposes, not `SettingsPath` values, because a pick fills a field and sets
  nothing.
- **Graphs**: ImPlot (MIT, epezent/implot, mirrored as `extlib/epezent-implot`) for the
  filter curves (#248, the user's pick, 2026-10-07): built on ImGui, so no second UI
  stack, about 210 KB. Pinned to a master commit (`09e2ba7`, 2026-09-18), because its
  v1.0 tag predates its fix for ImGui 1.92.7's `AddRect()` change. Drawing the curves
  with ImGui's draw list alone was the alternative: smaller, but axes, log scales,
  legends, zoom and hover would all be ours to write.
- **Audio**: miniaudio instead of SDL audio (the user's bad experience with SDL2/SDL3
  audio).
- **Themes** (2026-10-09, §5.8): styling ImGui only (colours, fonts, metrics), no custom
  effects; ImGui's own font rasterizer, FreeType deferred; one theme struct with derived
  colours and per-token overrides rather than a full colour list per theme, so a theme
  can be a few lines and still cover new tokens. Theme fonts as files beside the app,
  not compiled in.
- **No plugins**: see §2.3.
- **Default engine**: reSIDfp over classic reSID 1.0 (2026-10-05), by A/B listening to
  nine tunes at matched loudness (§2.4). The difference was clear on a couple of them,
  and classic reSID's default filter settings are off; both remain compromises next to
  a real chip.
- **Prior art**: JSIDPlay2 (closest in features, Java), ACID64 (Windows only, the best
  for hardware), sidplaywx (libsidplayfp + wxWidgets, cross-platform), DeepSID (web,
  the best HVSC browsing), VSID, foobar2000/DeaDBeeF/Audacious SID plugins. None combines
  per-tune profiles, song-length editing and real-hardware automation.
- **Name**: flipSID. SIDwinder, SIDStep (the SIDStep2 VSTi) and many "sidplay"
  variants are already taken; SIDelight is buried by existing "Sidelight" companies.
  "flipSID" search results get corrected to "flipside", so pair it with "C64" or
  "SID player" in project texts.

- **Vendoring**: pinned git clones fetched by `lib/fetch_externals.sh` from our GitLab
  mirrors (the user's standard scheme), over copying sources into the repo (large
  history, harder updates) or git submodules (need `--recursive` and upstream access).
- **UI fonts**: Inter over IBM Plex Sans, Source Sans 3, Roboto, Noto Sans (much larger)
  and Atkinson Hyperlegible (fewer weights). Latin subsets tracked in `assets/fonts/`
  (~110 KB) over fetching the upstream font repos (hundreds of MB).
- **Generated libsidplayfp files**: taken from the release tarball and tracked, over
  building the 6502 drivers with `xa65` (one more build tool for three files that change
  rarely).
- **CI**: GitLab's hosted runners over self-hosted ones (nothing to maintain; the cost is
  the Free tier's 400 minutes a month and no macOS without Premium). Build and tests share
  one job per platform over separate test jobs: each job is another VM, billed, while the
  tests take ~15–20 s. Windows uses no cache (reportedly slower than cloning there).
- **Classic reSID's filter** (user decision, 2026-09-27): VICE's `filter8580new.cc`, as
  VICE and libsidplayfp 2.16 build it (sid-device's is an older, locally changed copy),
  with separate 6581 and 8580 filter biases in VICE's millivolts (§2.4). Rejected:
  keeping Dag Lem's `filter.cc` (M1's choice, JSIDPlay2's sound), whose linear 8580
  filter has no bias, with a flipSID-kept Light/Average/Dark curve for it. Offering both
  models is kept for later (#204, §8).
- **Chip presets** (#202, 2026-09-27, **[PROPOSED]**): fitted to SOASC's recordings and
  named after the one chip SOASC recorded per revision (§2.4). Rejected: plain revision
  names ("R3"), since chips of one revision differ about as much as revisions; JSIDPlay2's
  per-chip presets, made for the older reSIDfp model; putting reSIDfp's 6581 range or
  old caps into presets, which are process-wide and would race with a rendering session;
  and presets as names only, with the values looked up when a session starts, which
  would change saved settings silently on a recalibration. The settings store (M2)
  saves the values with the preset's name; a file with only the name gets the preset's
  values (§4.5).
- **Subtune from the file name** (#208, user decision 2026-09-28): `<name>.<N>.sid` (§5,
  Player window). The details are **[PROPOSED]**. Rejected: any number of digits (a year
  or an ID in a name would be logged as a missing subtune); `.psid`, `.rsid` and other
  extensions (the user asked for `.sid`); clamping an N that's too big to the last
  subtune (it's more likely a mistake than a request for the last one). The cost: a
  version number reads as a subtune, so `Tune v1.2.sid` plays subtune 2 "from the file
  name" (verified 2026-09-28). Refusing a number after a digit ("1.2") would fix that, but
  would also refuse `Commando 2.3.sid`. No file in HVSC #85 itself matches the rule.

Made during M1 (2026-09) and **[PROPOSED]**, with the reasons in §2–§5. The rejected
alternatives:

- **reSID level**: unity gain (M1's choice with `filter.cc`; 3.5 / 8.4 LU below reSIDfp
  with `filter8580new.cc`), a lower 8580 gain (×2.0: 2.4 LU below reSIDfp, and the one
  loud tune found still clips), and a per-engine trim after the engine, which can't undo
  clipping inside reSID. Taken: VICE's ×1.5 / ×2.5 (§2.4).
- **reSID's `rand()`**: a forced include (`-include` / `/FI`) on `filter8580new.cc` only,
  which leaves the other reSID files with a different inline noise class, and the C
  library's `rand()` itself (§2.4).
- **reSIDfp dither**: patching libresidfp, or rendering at its internal rate and
  resampling ourselves.
- **Multi-SID mixing**: libsidplayfp's int16 mixer, which wraps instead of saturating.
- **Seeking**: fast-forwarding the playing session for forward seeks (costs only the
  distance; built in M2, below), and reSID's fast sampling (reSID only, and it leaves
  slightly different filter state).
- **Engine switches**: a flush with fade-out/fade-in (an audible gap), and lining up by
  frame count (drifts by 0.022 % of the position between engines).
- **Power-on delay**: libsidplayfp's random one, with which seeks and switches wouldn't
  line up. The cost of a fixed one: a tune that depends on the delay always gets the same.
- **Audio device**: keeping it running while idle (blocks idle sleep on macOS).
- **Sample rate**: a fixed 48 kHz that miniaudio converts (its linear resampler dulls the
  treble and adds inharmonic images, §2.1); setting the device's own rate to ours (miniaudio's
  `allowNominalSampleRateChange`, which changes it for every app); moving to a new
  device's rate at once while a tune plays (a gap of 1/20 of the position).
- **MSVC runtime**: the VC++ Redistributable, or its DLLs next to the exe. `/MT` costs an
  estimated 100–200 KB, not measured.
- **Skipping HVSC tests**: matching "HVSC not found" in the output, which reported a
  failing HVSC test as skipped whenever another one lacked a tune.

Made during M2 (2026-09-28) and **[PROPOSED]**, with the reasons in §3–§5. The rejected
alternatives:

- **MD5**: libsidplayfp's hashlib (a private header; it would tie core/library to
  libsidplayfp). A plain loop hashed 180 MB/s against 540 MB/s now.
- **Header strings**: Latin-1, as the M1 player reads them; the file format says
  Windows-1252.
- **Header parser**: a strict one that refuses what libsidplayfp would refuse at play time;
  lenient keeps such tunes in the index.
- **Where `file_io` lives**: core/settings, which would make core/library link yyjson, the
  engines and libsidplayfp.
- **Songlengths.md5 in the app**: the app's own loader next to the library's (a second
  parse: about 120 ms and 4.2 MB); the player now gets the index's.
- **Background loading**: `std::async` for Songlengths.md5, which can't signal the UI when
  the result is ready (`SongLengthsLoader` has its own thread and `onDone`).
- **Index cache**: caching the built index too (it's rebuilt in 0.13 s, so new documents
  never need a rescan); keeping the cache with the settings (Windows' roaming profile and
  backups copy it).
- **Change detection**: comparing every file's size and time on each start (190–215 ms
  against 12–14 ms by folder times); a user Refresh does that.
- **An empty collection**: replacing the index with it (an unmounted disk would wipe the
  library until the next scan).
- **Settings saves**: writing the whole file from memory (two instances, or an older and
  a newer version, undid each other's settings); `F_FULLFSYNC` on macOS (12 ms on the UI
  thread against about 5 ms for `F_BARRIERFSYNC`).
- **ROMs**: only for BASIC and RSID tunes, which keeps PSID playback the same whatever the
  ROM setting (still an option, Open questions).
- **Song ends**: ending with the output stage's 5 ms ramps (a fade couldn't stay exact
  through buffering and seeks); silence ending tunes with a known length too (§4.3 and
  the Settings window say it doesn't).
- **Search typing**: a plain debounce (a single keystroke would wait for it).
- **Layout**: Search in the middle column (too narrow for its table); the library started
  before the window (50–80 ms later first frame, Debug).
- **Binary size**: yyjson without fast float conversion or non-standard JSON (§2.5).

**The Lankila engine** (#240): building it with resid-fp's community presets and direct
value editing is the user's decision (2026-10-06, after Grue approved the spike's
render). The details are **[PROPOSED]** (§2.4, "The Lankila engine"; §5):

- **The name "Lankila"** (`"lankila"` in files), after the model's author: "resid-fp"
  would be hard to tell from reSIDfp, which grew out of it.
- **How it comes in**: a second clone of the libsidplayfp mirror at tag `0.1.1`, patched
  copies made at configure time with pattern-checked patches, in its own namespace.
  Rejected: a `thread_local` "current tables" pointer instead of per-chip tables (TLS in
  the per-cycle path, and easy to forget to set); converting JSIDPlay2's Java port (not
  needed, the C++ original is in libsidplayfp's history).
- **Default = the 0.1.1 builder's own values**, not sidplay2.ini's shipped Alankila
  6581R4AR 3789 / Trurl 8580R5 1489: the builder's values are what resid-fp did with no
  ini, and the two shipped presets are one pick away.
- **Output gain** ×0.7455 (6581) / ×0.7055 (8580), inside resid-fp before its 16-bit
  clamp, one per model whatever the preset. Rejected: unity (+2.55 / +3.03 LU against
  reSIDfp, and the only engine besides reSID that clips: 34–66 samples on two loud
  tunes); a gain after the emu (can't undo the clamp); the rounded ×0.75 / ×0.71 (within
  the noise, but only the measured values were checked to remove all clipping).
- **`convolve()` with 8 running sums**: 2.4× faster Resample at the cost of 1 LSB on
  0.06 % of samples against the original. Rejected: the original serial sum (11.7× real
  time at 48 kHz, slower than reSIDfp). The SSE path stays off: its lazy CPU detection
  races between threads.
- **Ranges**, notably the 8580's **b ≥ 0** (a negative b blows the filter up within
  seconds at low FC; sidplay2-fp accepted anything), voice nonlinearity ≥ 0.9 and offset
  up to 1e11 (for ZrX's 6581R3 3684).
- **Preset order** as in sidplay2.ini, Default first, no headings: the order
  sidplay2-fp and JSIDPlay2 users know. Files store keys, so it can change.
- **Profile hash** unchanged for profiles that don't use Lankila values: the Lankila
  preset names never counted and the value objects only when they differed from the
  defaults. Rejected then: hashing every member, which would have changed every existing
  profile's hash. Superseded by #241 (below), which changed every hash once, by decision.
- **flipsid-render options**: separate `--lankila-preset6581/8580` and one
  `--lankila6581/8580 name=value,…` option with the settings file's names. Rejected:
  Lankila keys in `--preset6581` (the SOASC and Lankila presets are independent fields),
  nine separate flags.

**The reSIDfp-grue engine** (2026-12-15, §2.4 "The reSIDfp-grue engine"). The user's
decisions:

- **A fourth engine**, with stock reSIDfp staying the default. Rejected: replacing
  reSIDfp's library with the fork's (the fork's sound would become everyone's default).
- **Its own repository**, split out of the VICE fork with its history and pinned like
  every other library. Rejected: cloning the whole VICE fork into `lib/` (a large clone
  for one folder); copying the files into flipSID (no history, no pin).
- **The library and the chip profiles only**: the fork's measured 6581s as ready-made
  choices, no editor for the 34 values yet. Rejected for now: per-value editing (a later
  task).

And the details, **[PROPOSED]**:

- **The name "reSIDfp-grue"** (`"residfp-grue"` in files), after the repository.
- **Namespace by a compile definition** (`reSIDfp=reSIDfpGrue`) rather than Lankila's
  wrapper sources: the library is a normal C++ namespace, so one define renames it.
- **Values in VICE's integer units** and the profile strings parsed as VICE parses them:
  a profile copied from VICE gives the same values, and VICE stays the reference.
- **A 6581 gets its own filter tables**, an 8580 shares the library's: the 6581 profiles
  change values that would otherwise be process-wide, and the 8580 has nothing per chip.

**SID profiles as one sound (#241, decided with the user 2026-10-06/07, §4.2)**

- **Model B: a profile is one complete sound** (one engine with only its settings, the
  model, filter, digi boost, sampling, gain). Rejected: profiles carrying every engine's
  settings (model A), where switching engines kept the others' values and the hash had
  to special-case them.
- **The clock and the stereo mix are global**, not a profile's: the clock is the tune's
  (per-tune choices with #158), stereo the output's.
- **Drafts instead of "Duplicate first"**: every change is an unsaved draft that plays
  at once, with Save, Save as new… and Revert, kept across restarts.
- **Everything editable and deletable**, except the last profile of a chip model; the
  ready-made profiles are seeded into `profiles.json`, with Restore default profiles.
  Rejected: code-only read-only built-ins.
- **Ready-made set**: at least one per engine per chip; reSIDfp's SOASC presets and every
  Lankila community preset on top; reSID only its Defaults.
- **One profile hash**, also the loudness cache's key. Rejected: a separate sound key.
- **"Compare with" another profile** until the Compare view (#244). Rejected: comparing
  engines with one profile's other settings, which a one-engine profile hasn't got.
- [PROPOSED] details: the variant in code; each engine keeping both models' halves; JSON
  member names kept from schema 1; drafts in `profiles.json`; the engine-switch rule
  (matching SOASC preset, else Default); the model switch from Default; names
  "<engine> · <what>"; the `seeded` list; Restore's Replace / Keep mine; the picker;
  where the forced clock and stereo live in the UI; flipsid-render ignoring another
  engine's options. Listed under Open questions.
- **reSIDfp's experimental values and reSID's resampler as profile values** (#247, the
  user, 2026-10-07; §2.4): DAC leakage, the 6581 offset and the DC blocker in a section of
  their own with a note about their likely uselessness, reSID's passband and gain under
  Advanced. Rejected for now: the 6581 filter range and old caps (process-wide in
  libresidfp 1.2.2, a future task), an external-filter switch (decided the same day,
  below).
  [PROPOSED] details: the passband in Hz with reSID's own cap, rejecting VICE's percent,
  which can't express reSID's 20 kHz default at every rate; the leakage and DC blocker
  per engine rather than per model; values written at their defaults, so hashes changed.
- **reSID's external filter switch and one Experimental section per engine** (the user,
  2026-10-07; §2.4, §5): reSID's raw `enable_external_filter()` per profile, default on,
  with a plain warning; reSID's passband and gain moved into its Experimental section with
  it. Rejected: a switch for every engine, and a DC blocker of flipSID's own after a raw
  output (the user: the raw switch only). [PROPOSED] details: the key
  `residExternalFilter`, written at its default (reSID hashes changed once more); the
  Experimental note's wording; the two-part tooltips.

**USB SID output: HardSID 4U** (§7.3, planned 2026-10-10; the driver and the probe are
built, and the first notes were heard that day). Decided by the user on 2026-10-10:
libusb 1.0.30 as the USB dependency; a HardSID is one kind of output device, in the
Ultimates' list; silence and reset sequences of our own; #261 and #262 re-scoped into a
finer task graph. Decided on 2026-10-10 during the bring-up: **macOS uses IOKit
directly** (`transport_iokit.cpp`) and libusb stays for Linux and Windows only; the fill
rule, the position and "queue empty" go by the two cursors, since `pkgCount` turned out
to be a running count. The rest is **[PROPOSED]**. Rejected:

- **libusb on macOS** (rejected 2026-10-10): its interface claim panicked the macOS
  26.6.2 kernel with the 4U attached (IOUSBHostFamily, at the `GetEndpointPropertiesV3`
  call libusb makes for every endpoint of an interface it claims). A user-space library
  that can restart the machine by opening a device isn't shippable, and libusb has no
  option to skip the query. Our own transport makes no pipe query at all and passed
  every run since. Cost: one more backend to keep working, about 700 lines.
- **A fill rule by `pkgCount`** (the first draft: send while it is ≤ 7): it counts
  packages received, not pending, so sending stopped for good after 8 (run 6).
- **With no audio device** (#297, 2026-10-11, **[PROPOSED]**): miniaudio's null device
  opened through `OpenParams::nullDevice`, so the ring stays the pacer. Rejected: a
  `Backend` swap (the backend is fixed at construction, and the player is bound to one
  output); a pacer of the scheduler's own (the position, song ends and seeks all count
  frames taken from the ring); the null device as a general fallback (a machine with no
  audio and no SID hardware would "play" in silence); trying the real device again on a
  timer (each failed open costs the hardware a silence). Still open: a device thread of
  our own, for steadier timing than the null device's 10–15 ms callbacks.

- **The device as the pacing master** (the earlier "which the device paces"): the
  position, song ends and seeks all count frames taken from the audio ring, which would
  need a substitute consumer, and local audio couldn't play alongside.
- **A pure hardware sidemu**, as libsidplayfp's exSID and USBSID builders are: it makes
  no samples, which `Session::refill()` takes for a stopped engine, and it leaves no
  emulation for the clock, the visuals and register reads.
- **A second engine instance** as the muted emulation: twice the CPU, and two timelines
  to keep together.
- **Catching the writes only in our own emus** (reSID, Lankila): leaves out reSIDfp, the
  default engine, whose emu is upstream code.
- **Our own WinUSB and usbfs code too**, instead of libusb on every platform: saves
  80–100 KB per architecture and costs three backends to keep working (libusb 1.0.29 and
  1.0.30 both fixed macOS breakage). IOKit alone was forced on us, above; the other two
  stay with libusb unless they fail the same way.
- **libusb-cmake**: a community build that vendors libusb and checks at configure time.
  Our wrapper is about 40 lines over the pinned upstream clone.
- **Copying or translating ACID64's code** (GPL-3.0-or-later): binaries would become
  GPL-3. Its silence and reset sequences as an option is a future task, with that
  licence question first. Calling ours "clean-room" is rejected too: both sources were
  read.
- **Delta-cycle stream records**: one dropped record would shift the whole timeline.
  Absolute 64-bit cycles cost 8 bytes a record more.
- **A separate `src/usb` module**: it would have no second user.
- **The vendor DLL, and a helper server**: ruled out before (2026-10-08).
- **A Settings checkbox "USB SID devices" and a "SID hardware" section of its own** (the
  first draft): superseded by the shared device list.
- **One `output.devices[]` array with a kind** for both families: it would rename the
  built `ultimate.devices`. Two arrays shown as one list do the same.
- **A `paused` flag copied from `Player::pause()`**: three other places pause or
  unpause the output. One `running` state published by the render thread can't go stale.
- **Swapping to `Backend::Null` when no audio device opens**: the backend is fixed when
  `AudioOutput` is constructed, and the player is bound to that output for life.
- **One fixed package shape**: nothing read sends part-filled 512-byte packages at our
  rate, so the codec has two shapes and the vendor's 2,048-byte transfer, and the probe
  picks.
- **A fixed 1,000,000 Hz device clock with a one-way depth trim**: a capture measured
  −282 ppm (17 ms a minute; a rough figure, from 7.8 s on someone else's unit), and
  the fill rule keeps that trim from ever firing.
- **A full reset at every `Begin`**: it doesn't fit the 32–42 ms before the first write
  is due, and dragging the seek bar would repeat it.
- **A second 40,000-cycle wait in the reset, with the test bit held**: the oscillator
  is zeroed at once, and no wait that short restores a locked noise register. It made
  the reset 80 ms or more.
- **A write to register 0x1E as the probe's dummy** (ACID64's choice): 0x1D–0x1F are
  configuration registers on ARMSID and FPGASID replacements. The probe writes 0 to
  `$02` instead.
- **Stream markers at every `park()`**: the session survives an audio device change, so
  the hardware would go silent with nothing to start it again.
- **Finding the chips by ear, and checks that need a recording or an FFT**: each
  socket's jumper and capacitors must match its chip before power-on, and this Mac
  can't capture the 4U's audio.
- **Overfilling the device's ring, or asking for BOS descriptors, to see what happens**:
  either could wedge firmware that only the power switch recovers.
- **A `$D418` fade at a song end** in the first version: a volume step clicks on a
  6581. A p3
  listening test.
- **The write tee only from the first tick** (#309's rule, changed in #310): the first
  tick of a run mid-tune then recreates the session and emulates it forward in silence,
  4.9 s at 0:15 in a Debug build and 0.5–0.7 s in an optimised one. The tee comes with
  the list's first entry instead. **[PROPOSED]**
- **Recreating the session behind the playing one at a tick** (as an engine switch
  does, so the emulation plays on): the unit would join just as late, and it needs a
  crossfade between two identical sessions in the worker. Not needed once the tee is
  there ahead of the tick.
- **One SID on its own model and one on the other**, when a tune's two or three SIDs
  are one model and too few of it are installed (#310): all of them go to the other
  model. **[PROPOSED]**
- **The clock's bound as twice the longest gap between status reads** (the probe's,
  #311): a worst case over the whole run, ±66 ppm for 10 minutes with one 20 ms gap. The
  app times each package boundary by its own two reads and takes the best pair of the
  first and last 32, which gives about ±22 ppm in 3 minutes (expected, not measured on
  the unit) and is still a worst case. **[PROPOSED]**
- **Every pair of boundaries, not 32 at each end** (#311): the tightest bound the reads
  allow, but 12,000 boundaries to keep and compare. Pairs from the middle of a run span
  less time and rarely win; 64 boundaries in fixed arrays are enough.
- **Storing a measured offset at once**, or measuring by itself at the first tick
  (#311): the editor works on a copy and Save is its one way to store; a 3-minute run
  nobody asked for holds the unit. "Use" fills the field instead. **[PROPOSED]**
- **A pitch or offset change held back to the next tune** (#311): the scheduler already
  restarted a live tune for a changed clock, and a choice that does nothing until the
  next tune reads as broken. It applies at once. **[PROPOSED]**
- **The SID switch as a second entry per chip** (#333): one unit could already have
  several entries with different sockets set, ticked in turn. That reopens the unit for
  every switch (other sockets are a new open sequence) and takes two clicks on the
  Output tab. `playOn` on the one entry moves the tune in 40–60 ms from the status bar.
- **Moving the tune inside the epoch**, without a `Begin` from the render thread (#333):
  the scheduler has the registers only as of the last marker plus the records it holds,
  and an abort takes some of those back. A `Begin` brings a snapshot that is right by
  construction, and the silence before it takes longer than the round trip.
  **[PROPOSED]**
- **"Play on" a socket of the other model as a mismatch** (#333): the warning colour
  is for what the user didn't ask for. The item still says the chip that plays.
- **"Play on" kept in the editor, or only in the status bar's menu** (#334): a combo
  behind Edit is three clicks, and the bar's item is there only while a tune plays on
  the unit. Buttons on the row are one click at any time (user request, 2026-10-11).
- **A default with some SIDs left automatic** (#334): it needs a rule for which free
  socket the others take around the chosen ones. All or nothing is one sentence.
  **[PROPOSED]**
- **Defaults stored by socket number** (#334): shorter, but a SID that moves would
  leave its default behind. By the SID's id, as #329's overrides will be.
- **A default of the other model shown as a mismatch** (#334): as for "Play on", the
  warning colour is for what the user didn't ask for; the editor says it where it is
  set.
- **Chips, clock and engine kept on the status bar after the profile's name** (#333):
  the user asked for the name alone; they are in the tooltip. **[PROPOSED]**

- **A lost unit and the player** (#312) **[PROPOSED]**: the player pauses only when
  nothing else is audible, and plays on by itself when the unit is back unless the user
  touched the transport. Rejected: always pausing (with the emulation audible the tune is
  still heard, and the unit joins it); never resuming (the user plugged it back in to
  hear the rest); stopping (the position is lost).
- **A unit in use, by time** (#312) **[PROPOSED]**: a registry read of the owner every
  2 s on macOS, and the open only when it reads free. Rejected: an open every few
  seconds (each is a device call beside another program's stream, and on libusb a
  claim); an IOKit interest notification on the device (more code in the transport that
  can't be tried while the unit is lent out; a read every 2 s costs nothing that shows).
- **Sleep** (#312) **[PROPOSED]**: silence and close on the will-sleep notice, and the
  wake as a re-plug. Rejected: leaving the unit open across the sleep (stale packages,
  and a unit that may have been re-enumerated); refusing an idle sleep in the notice
  (the activity hold does that while a tune plays, and says why in `pmset`).
- **App Nap** (#312) **[PROPOSED]**: an `NSProcessInfo` activity while the unit plays.
  Rejected: `NSAppSleepDisabled` in the Info.plist (off for the whole app, always); an
  IOKit power assertion alone (it stops idle sleep, not App Nap).
- **macOS thread priority and the SID-out tick** (#427, #463, 2026-11-11) **[PROPOSED]**:
  a time-constraint policy for each audio thread's life (render 10/5 ms, SID-out
  2/0.5 ms, the null device 10/2 ms), and the 2 ms tick ending on a `CFRunLoopTimer`.
  Rejected: switching the policy with playback as MMCSS does, since a thread that had it
  can't take a QoS again (`EPERM`); `CFRunLoopRunInMode`'s own timeout, which fires from
  a time-sharing libdispatch worker that busy threads held off 170–270 ms. Deferred: the
  audio device's workgroup (`os_workgroup`), for Apple silicon's P-cores (#465). §2.1 has
  the tests.

- **Dual SID** (2026-12-15) **[PROPOSED]**: a mirror chip around the engine's builder
  (§2.4). Rejected: libsidplayfp's second SID at $D400, which replaces the first chip
  instead of mirroring it; two whole engines playing the tune side by side, twice the CPU
  emulation and two C64s whose reads, and so whose writes, can differ; one builder for
  both chips, which can't give two chips of a model different values.

## Open questions

The review list after M1 and M2: every **[OPEN]** item, and the **[PROPOSED]** decisions
most worth a look. Each names the section with the details.

**Engines and sound**

- Dual SID (§2.4): global rather than per profile; the second chip any profile, kept in
  step across engines by the chunk; 1-SID tunes only; reads from the first chip; a
  per-chip gain and mirroring on USB SID hardware later. **[PROPOSED]**

- The click at a tune's start (§4.3, #404): fade in from init, or start the DC blocker
  at init's level; on by default or not, and digi tunes. **[OPEN]**
- reSIDfp-grue (§2.4): the name, its chip profiles' names and keys, the 6581 tables built
  per tune start (about 60 ms; cache them per profile?), and an editor for the 34 values.
  **[PROPOSED]**
- Wizball/WebSid (§2.4): offer a deliberately clean 6581 (e.g. a reSID 0.16 engine) as
  well as the chip presets calibrated on real chips (built)? **[OPEN]**
- Defaults after the chip calibration (§2.4, "Chip presets"; listen to `out/presets/`
  first). The calibration recommends: keep reSIDfp's 6581 curve 0.5 (the three chips'
  average is flat from 0.40 to 0.55); reSID's 6581 bias 0 → **+500 mV**, which matches
  reSIDfp's 0.5 and is VICE's and sidplayfp's default (3.67 vs 4.00 dB fit, 2.71 vs
  2.83 hold-out, averaged over the chips); reSID's 8580 bias 0 → **−2200 mV** (about
  1 dB closer on all 30 R5 recordings; bias 0 is +0.08 octave brighter than the chip by
  median spectral centroid); reSIDfp's 8580 curve 0.5 → 0.55 optional (0.09–0.19 dB
  closer, never worse, one chip). Defaults unchanged until decided (#205). **[OPEN]**
- Chip presets named after SOASC's chips and stored as values in the settings, with the
  preset's name alongside; reSIDfp's combined waveforms one per tune (the 6581's when it
  has one) (§2.4, §10). **[PROPOSED]**
- reSID at VICE's gain, ×1.5 / ×2.5, with `filter8580new.cc`: reSIDfp's loudness, but a
  very loud 8580 tune can clip (§2.4). **[PROPOSED]**
- Later, not now: offer `filter.cc` too, as a per-profile reSID filter model (#204, §8).
- Dither only on reSID; reSIDfp would need a `lib/` patch or our own resampling (§2.4).
  **[PROPOSED]**
- reSID "fast" + Resample = FASTMEM as in 2.x (no faster, 6.4 MB per chip), or let "fast"
  affect Interpolate only (§2.4). **[PROPOSED]**
- Multi-SID chips mixed in float by flipSID, not by libsidplayfp's mixer (§2.4).
  **[PROPOSED]**
- The Lankila engine (#240, built 2026-10-06 by the user's decision; §2.4, §5, §10). For
  review **[PROPOSED]**:
  - the name "Lankila";
  - its Default preset = the 0.1.1 builder's values, not sidplay2.ini's shipped Alankila
    6581R4AR 3789 and Trurl 8580R5 1489;
  - its output gain ×0.7455 / ×0.7055 (−2.55 / −3.03 dB), reSIDfp's level within 0.03 LU
    over 29 tunes, no clipping (measured on a scratch build; the committed one only on a
    saw tone);
  - the faster `convolve()`, which changes 0.06 % of samples by 1 LSB against the
    original resid-fp;
  - the ranges, notably the 8580's b ≥ 0, which refuses values sidplay2-fp accepted;
  - the presets in sidplay2.ini's order;
  - Resample silently becoming Interpolate below about 15 kHz: say so in the UI?
- reSIDfp's experimental values and reSID's resampler (#247, §2.4, §5). For review
  **[PROPOSED]**: DAC leakage and the DC blocker one value per engine, the 6581 offset the
  6581's; none in a preset; the passband in Hz (0..20000, reSID's 20 kHz default) rather
  than VICE's percent; every reSIDfp and reSID profile's hash changing once; the
  Experimental section's place and wording.
- reSID's external filter switch (2026-10-07, §2.4, §5), decided: reSID only, per profile,
  default on. For review **[PROPOSED]**: the reSID Experimental section holding it with the
  passband and gain; the key `residExternalFilter` and the reSID hashes changing once
  more; the tooltips' two-part layout and wording (§5), and VICE's setting names in them,
  which weren't checked against VICE's source.
- Fit the community presets onto reSIDfp and reSID too (#239), now that the Lankila engine
  plays them as they are (§2.4)? **[OPEN]**
- Add Lankila to the A/B listening set (`render_ab.sh`)? **[OPEN]**
- Filter curve graphs (#248, 2026-10-07): the Lankila part is built (§5.7). For the
  user to try: the panel's layout and defaults (Presets off, the rest on), the colours
  (the profile in the text colour, the preset's chip orange, the chips on ImPlot's
  default colour map, which repeats after 10), the inline graph's height, and the panel
  floating rather than docked **[PROPOSED]**. Still to do: reSIDfp's and reSID's curves,
  the live FC marker and following the tune, a loud-signal band, other profiles as
  overlays (§5.7; #249, #250). **[OPEN]**
- More editable Lankila values and JSIDPlay2's later resid-fp changes (#245, future):
  every value sidplay2.ini's presets set is editable; not yet the 8580's voice
  nonlinearity (fixed at 1.0, as sidplay2-fp had it), DistortionCFThreshold (in every 6581
  section, unread by 0.1.1), the model's built-in constants (470 pF caps, resonance curve,
  combined-waveform tables, output RC filter), or JSIDPlay2's ResonanceFactor and any
  fixes since 2011. Fixes would come as more checked configure-time patches, new values
  with today's sound as their default. **[OPEN]**
- Power-on delay fixed per tune from its MD5 (§3, §10). **[PROPOSED]**
- Engine switch costs: 10 ms crossfade, 100 ms lead, and a fast-forward from the subtune's
  start, so a switch late in a tune is heard seconds later (§3). **[PROPOSED]**
- Forward seeks fast-forward the playing session (M2); backward seeks re-emulate from the
  subtune's start (60 s ≈ 3 s with reSIDfp) (§3). **[PROPOSED]**
- Render thread priority raised on macOS (a time-constraint policy since #427) and
  Windows (MMCSS since #426), and on Linux where `RLIMIT_RTPRIO` or `RLIMIT_NICE` allows
  (#200) (§3). **[PROPOSED]**
- Underruns under full CPU load (a user's report, 2026-10-27; §2.1): measure first (#425),
  then MMCSS on Windows (#426, built: only while playing, no measured benefit on a
  24-thread machine), a time-constraint policy or audio workgroup on macOS (#427, built:
  the policy, for the threads' life; the audio workgroup is untried, for Apple silicon),
  real-time or nice on Linux (#200, built: fixed a load of 48 busy loops at nice -11 that
  starved both outputs), and the ring length as an advanced setting (#428).
  Priority always on with no setting (decided); miniaudio's `wasapi.usage` and
  `threadPriority` for its callback thread. rtkit on Linux would need a D-Bus client
  (#458). **[PROPOSED]**
- HardSID under load on Windows (a second report, 2026-11-06; §2.1): libusb's
  normal-priority completion thread starved the unit; raised to `TIME_CRITICAL` by
  finding it after `libusb_init_context()` (#448). The sturdier alternative is WinUSB
  directly (#449). Playing without the emulated sound to save CPU is #447. **[PROPOSED]**
- HardSID under load and on a display or USB hub's plug on macOS (the user, 2026-11-10;
  §2.1): the SID-out tick waited on the run loop's own timeout, a libdispatch timer that
  busy threads held off 170–270 ms; now a run loop timer (#463). The null device's thread
  takes a time-constraint policy too. **[PROPOSED]**
- Tune files capped at 4 MB; header strings read as Latin-1 by the player but
  Windows-1252 by the library (§3, §4.1). **[PROPOSED]**
- ROMs go to every session, so a real KERNAL shifts ordinary PSIDs' samples; or give them
  only to BASIC and RSID tunes? (§4.6). **[OPEN]**
- The stream at the device's own rate (8–192 kHz, else 48 kHz converted), and a rate
  change put off to the next transition while a tune plays (§2.1). **[PROPOSED]**
  On Windows the put-off change never came until #609 (fixed 2026-12-13: WASAPI's own
  conversion is off, §2.1).

**Build, size and platforms**

- Size budget per architecture or per shipped file: the universal macOS binary was 5.50 MB
  in M1 and 7.80 MB on 2026-10-06 before the Lankila UI (arm64 now 3.72 MB, x86_64 about
  4.1 MB) (§2.5). **[OPEN]**
- Since M2 the MinGW exe is 5.45 MB: build Release at `-O2`, keeping `-O3` for
  libsidplayfp, libresidfp and reSID (all-`-O2`: 4.37 MB)? (§2.5). **[OPEN]**
- `-Wrestrict` off for MinGW GCC 12 only, for libstdc++'s false positives (§2.2).
  **[PROPOSED]**
- SDL's dynamic API table: keep it (users can swap in a newer SDL) or turn it off
  (~0.6 MB per architecture) (§2.5). **[OPEN]**
- Linux floor: glibc 2.29+ and GLIBCXX_3.4.26 rule out Debian 10 and RHEL 8. Accept that as
  "distros from ~2020", or build on an older base (§2.2)? **[OPEN]**
- Which CI system, if any, and when (#132, §2.2): CI/CD is off on the GitLab project and
  builds are checked locally; not important yet (user decision 2026-10-14). GitLab's
  macOS runners need Premium (the group is on Free). **[OPEN]**
- MinGW as a shipping Windows toolchain: runtime DLLs next to the exe, or `-static`
  (+1.06 MB, over budget) (§2.2). **[OPEN]**
- Windows: built with MSVC and run on Windows 11 (#350, §2.2), with a HardSID 4U too
  (#314). Still to try by hand: the dialogs and panels, Windows 10, a machine without
  Visual Studio.
- The MSVC exe is 6.07 MB (5.71 MB before the HVSC UI linked libarchive), over the 5 MB
  target (§2.5). **[OPEN]**
- MSVC runtime linked statically (`/MT`) (§2.2, §10). **[PROPOSED]**
- Toolchain minimums: GCC 10, Clang with libstdc++ 10 or libc++, MSVC 19.29, AppleClang
  from Xcode 13 (§2.2). **[PROPOSED]**
- Pin check: configure stops when a `lib/` clone isn't at its pin; should it only warn by
  default (§2.2)? **[PROPOSED]**
- CI layout: hosted runners, one job per platform, CMake 4.0.3, clone caches (§2.2).
  **[PROPOSED]**
- Set `FLIPSID_TEST_REALTIME=0` in the CI jobs? Hosted runners are shared, and the one
  unexplained test failure under load was probably a real-time check (§2.2). **[OPEN]**
- macOS bundle id `com.dahliazone.flipsid` (§2.2). **[PROPOSED]**
- Signing: packages are ad-hoc signed (macOS) and unsigned (Windows), so testers click
  through a warning once. A Developer ID with notarisation (macOS) or a code-signing
  certificate (Windows) would remove it; which, if any, and when (§2.2, "The macOS
  signature"). **[OPEN]**

**UI**

- Sorting a playlist by a column (§4.4, #392): a view only, or reorder the playlist; drag
  reordering while sorted. **[OPEN]**
- Visuals (§5.9, #169, #285, #286): per-voice scopes from sidstate's unfiltered
  oscillator × envelope, or patch the engines for the filtered voices? **[OPEN]** The
  register panel's layout, the `$D418` sample channel as a fourth scope, and our own FFT.
  **[PROPOSED]**
- Play statistics (§4.7, #343): what a play is (the "heard" rule), listening time as
  measured playback, days as the stored period **[PROPOSED]**; the author split, which
  chip counts, the file and the window **[OPEN]**.
- Play history (§4.7, #287): heard after 30 s, Recently Played holding 100, one
  `history.json`. Surprise me's sources (§5.2, #288); which subtune a random pick plays,
  and the random playlist's place and size (#338), are **[OPEN]**. Fuzzy search's distances and its
  ranking below exact hits (§5.4, #289). **[PROPOSED]**
- U64 audio streamed back (§7.1, #290): for listening and sync only, not recording.
- Finding Ultimates by a subnet scan (§7.1, #339): whether to build it at all, pending
  the look at legality on home, workplace and public networks. **[OPEN]**
  **[PROPOSED]**
- Assembly64 (§8): ask its maintainers for a client id, or leave it out? **[OPEN]**
- Themes (§5.8): whether the ZOO organisers allow shipping their banner artwork and ZOO
  Pixel. **[OPEN]** (The default is decided: Graphite, as the built-in "flipSID",
  2026-10-15.)
- Settings directory named `flipSID`, and the log's format and launch-time rotation
  (§4.5). **[PROPOSED]**
- The M1 window: ImGui's dark style with neutral greys, the default panel layout, and
  volume −40..0 dB with no boost (§5; a 0–100 % bar since #452, 2026-11-15). **[PROPOSED]**
- Stop means paused at the subtune's start with the ring filled; next/previous at the
  first or last subtune do nothing but say why (§3, #399). **[PROPOSED]**
- With no audio device the player stays busy and shows "Playing 0:00"; show "no output"
  instead (§3). **[OPEN]**
- The M1 keys (Space, arrows, Shift+arrows, Esc; Tab for A/B until 2026-10-06) over
  ImGui's keyboard navigation (§5). **[PROPOSED]**
- The audio device stops 5 s after playback stops (§2.1). **[PROPOSED]**
- The display may sleep while flipSID is open (§5.1). **[PROPOSED]**
- The macOS display-link pause reads a private SDL field: keep it, drop it, or get a fix
  into SDL (§5.1). **[PROPOSED]**
- Font sizes (§5.5). **[PROPOSED]** FreeType came 2026-11-15: Sharp/Smooth and the pixel
  flag are the user's to confirm.
- Fallback font for non-Latin text, e.g. Cyrillic or Japanese in STIL (§5.5). **[OPEN]**
- M2 layout: Browser|Search left 36 %, Now Playing over Transport middle 28 %, Tune Info
  over Engine|Output right 36 %, window 1280×800 (a saved 1100×720 isn't bumped) (§5).
  **[PROPOSED]**
- Browser: tunes ordered by file name while titles show; order by title, or show file
  names? (§5). **[OPEN]**
- Browser keys: Left/Right open and close folders there instead of changing subtunes; the
  filter box matches names only, not STIL or BUGlist (§5). **[PROPOSED]**
- Tune Info follows the selection, else the playing tune; Search clears its highlight when
  another panel selects (§5, §5.3). **[PROPOSED]**
- Search: ranking weights and every-word matching ("galway" ranks titles named Galway above
  Martin Galway's tunes), the 100 ms throttle, hidden columns (§5.4). **[PROPOSED]**
- Status bar shows "Muted", or the volume below 100 % (§5; below 0 dB until #452). **[PROPOSED]**
- Subtune from the file name (#208): 1–3 digits after the last dot, `.sid` only, and an N
  the tune hasn't got plays the start subtune. A version reads as a subtune
  (`Tune v1.2.sid` plays 2): keep that, or refuse a number after a digit, which also
  refuses `Commando 2.3.sid`? (§5, §10) **[PROPOSED]**
- One file dialog at a time (#207): a retry while macOS still can't show the panel freezes
  the UI for 4–10 s inside AppKit (§5). **[PROPOSED]**
- First outside feedback (a Windows tester, 1080p at 100 %, 2026-11-09), as tasks:
  - Bugs, fixed 2026-11-14: long tooltips in one line (#451: every tooltip goes
    through `widgets::setTooltip()` / `setItemTooltip()` / `beginTooltip()`, which wrap
    at `tooltipWrapEm` = 35 font sizes; `ImGui::SetTooltip()` and its kin aren't called
    outside widgets.cpp); a row's tooltip drawn over an open context menu and under its
    submenu (#456: the Browser's playlist and Liked Songs rows showed their
    "<title> #N <STIL name>" tooltip on `ImGui::IsMouseHoveringRect()` alone, which knows
    nothing of a menu over the row; `IsWindowHovered()` is tested too now, as the cover
    mark's and the display's tooltips always did).
  - Fonts look bad at 100 % scaling: ImGui's rasterizer without hinting. Done 2026-11-15
    (#139, §5.5): FreeType with light hinting, Sharp/Smooth in Settings, pixel fonts
    monochrome. Binary cost: see §2.2's size notes. The tester's screen is the check.
  - Volume as 0–100 % (#452): decided 2026-11-15, a bar with no knob, text or decibels,
    no boost, Mute empties the bar (§5). Not tied to the mixer faders (§7.4);
    an opt-in per mixer entry is a separate task if ever wanted.
  - Settings and the HVSC window as modal dialogs, or floating as now (#455): closed
    2026-11-14, the user's decision; modal where a question needs an answer, floating
    where the window is used beside the player, and #461's window frames make the
    floating ones visible without a dimmed background.
  - The first-start dialog should say what HVSC is (#454, done) and the documents
    without the whole HVSC (#472, done); a few bundled tunes (#453). **[OPEN]**
  - Minimize to the tray / menu bar extra / status icon (#450). Bitmap skins in themes
    (#457), against §5.8's "styling only". **[OPEN]**

**Profiles (M4)**

- The profile defines the chip, and chip detection only picks the profile (decided with
  the user, 2026-09-29, §4.2). The gain is stored but not applied yet. **[PROPOSED]**
- Profiles grow by new members, and unknown ones travel with the profile (decided with
  the user, 2026-09-29, §4.2).
- Hash: FNV-1a 64 over canonical JSON (sorted keys) of the sound's members and the
  unknown ones, without the name or the preset names, instead of SHA-1 (§4.2).
  **[PROPOSED]**
- The per-chip defaults and the unknown-chip default live in `profiles.json`; a save
  writes the whole list, and the last save wins (§4.2, §4.5). **[PROPOSED]**
- Built-ins can't be edited, only duplicated (§4.2). Superseded by #241: every profile
  is editable, through drafts.
- Resolution in the player's worker through a settings lookup; the preferred clock in
  `profiles.json`; "Compare with" (another profile since #241; engines before) as a
  session-only comparison for every tune (§4.2, #150). **[PROPOSED]**
- Two profiles (per chip), with the clock resolved beside them (a forced clock, the
  header, then a preferred clock), decided with the user 2026-09-29 (§4.2); the forced
  clock is global since #241.
- Overrides as a profile plus sparse settings in the profile's JSON spellings, for
  playlist entries, tune assignments and live switching (§4.2). **[PROPOSED]**
- A chip override plays that chip's default profile (§4.4 "Overrides"), the user's
  choice 2026-10-10, over the same profile with its chip switched.
- "Skip shorter than" defaults to 15 s (§4.3 "Short subtunes"). **[PROPOSED]**
- `songlengths.user.md5` filling in the subtunes the user didn't set and marking the
  user's with a `; user` comment (§4.3). **[PROPOSED]**
- Chip, profile and clock everywhere are per tune (SID file), never per subtune; only
  lengths are per subtune (§4.4 "Overrides"), the user's decision 2026-10-11. A clock
  override itself isn't built.
- Overrides in use (§4.4 "Overrides"), confirmed by the user 2026-10-10: the Override
  and Reset Override submenus, `*` after an overridden value (one mark for playlist and
  collection overrides), entry → overlay → Songlengths → default for lengths, and
  `playlists/<id>.json` staying the store with M3U carrying the same entry JSON in
  `#FLIPSID:` lines (#322). The wording of the menus and tooltips is for review once
  built.
**Profiles as one sound (#241, §4.2, "One profile, one sound")**: the details the user
didn't decide, all **[PROPOSED]**:

- In code a variant of per-engine structs; each engine keeps a 6581 and an 8580 half for
  sessions without a profile, and a profile uses only its model's (normalize()).
- JSON member names stay schema 1's, so a flipSID before #241 reads a schema-2 profile
  with the same sound (and drops the two reSIDfp Defaults' ids when it saves, which the
  `seeded` rule brings back while a default names them).
- Drafts live in `profiles.json` (`drafts`); a draft equal to its profile is dropped; the
  name is part of the draft (no immediate rename).
- Save as new: the original goes back to how it was saved; "Use it for 6581 tunes"
  (ticked when the original is that default) moves the default along; offered without a
  draft too (replaces Duplicate).
- A model change in a draft is fine; Save is refused when it would leave the old model
  without a profile (Save as new is fine). A saved model change of a default keeps the
  default, logged.
- Delete asks first; a deleted default moves to the first other profile of its model.
- Restore default profiles: only missing ids are added; a name clash asks Replace / Keep
  mine / Cancel; Replace removes the clashing profile and points its defaults at the
  ready-made one; a replacement that would empty a model keeps both. An edited
  ready-made profile isn't reset by Restore.
- Seeding: a schema-1 or new file gets every ready-made profile, before the user's own;
  `seeded` lists every ready-made id a file has had, kept as read (new ones added,
  deleted ones stay deleted, ones a default names come back); a model left with no profile gets its
  reSIDfp Default.
- Ready-made names "<engine> · <what>" ("reSIDfp · SOASC 6581R3", "Lankila · 6581R4AR
  3488 (Grue)"), in the order of the table.
- The engine segment carries a matching SOASC preset between reSIDfp and reSID, else
  starts from the engine's Default; fast sampling and dither start off. The chip segment
  starts the new model from the engine's Default. "Reset to defaults" is gone (Revert and
  the Default preset do its job).
- The forced clock and the unknown clock both under the Engine panel's Defaults (stored
  in `settings.json` and `profiles.json`); the stereo checkbox in the Output panel,
  always shown.
- The picker: 6581s then 8580s under one header each (the user's), a filter field, no Shift/Alt keys; only the
  keyboard cursor's row is lit, the current profile says "(current)"; while
  comparing, the panel keeps showing the profile compared from, with Edit for the other.
- Conversion: other engines'/models' values dropped silently but for one note per
  profile naming the non-default ones; a schema-1 Custom whose own values equal a preset
  stays Custom; the clock and stereo go to `settings.json` only when it hasn't got its
  own; the old file kept once as `profiles.json.schema1`.
- Unknown members inside another engine's or model's object are dropped (noted); unknown
  members directly under `engine` stay extras. Overrides that change `engine` or `model`
  follow the panel's rules.
- flipsid-render ignores another engine's options, with a note.
- Loudness cache key `(md5, subtune, profile hash, clock as played, stereo for multi-SID
  tunes)`; gain is in the hash, so a gain change re-measures (could be taken before the
  gain); a draft's changing hash: measure only once it's stable. **[OPEN]**
- **Heads-up for the user's own file**: "6581 codise" is an 8580 profile (it has been
  since before #241) and the default for 6581 tunes, so 6581 tunes play on an 8580. Set
  its chip to 6581 if that isn't meant (reSID's 6581 then starts from Default; R2 can
  be picked again). **[OPEN]**

**Library, settings and song ends (M2)**

- Standalone Songlengths.md5 / STIL.txt override the HVSC folder's own, with no mode
  switch (§3). **[PROPOSED]**
- Index cache in the per-user cache folder, moved once from the settings folder; only the
  catalog is cached and the index rebuilt each start (§4.5). **[PROPOSED]**
- Library change detection by folder times; a file changed in place needs a Refresh until
  file-system watching exists (§3, §6). **[PROPOSED]**
- A collection found empty keeps the last index until a user Refresh; unreadable folders
  keep their contents; links that loop back are left out (§3). **[PROPOSED]**
- Header parser leniency, and STIL's encoding, reflow and odd-input rules (§3).
  **[PROPOSED]**
- Settings file: unknown members and values kept, comments lost on save, saving off when
  the file can't be read, per-setting merge on save with the last save winning (§4.5).
  **[PROPOSED]**
- Song ends: fade-out inside the length (default off); silence ends only tunes without a
  known length (−60 dBFS, after 250 ms of sound); the player stops after the last subtune
  until playlists (§4.3). **[PROPOSED]**
- core/songlengths: keep the module for the user overlay, or put it in core/library,
  where the Songlengths.md5 parser went (§3)? **[OPEN]**
- core/library loose ends: one Windows-1252 decoder, one whole-file reader, one
  `TuneInfo` type (§3, "Library as built"). **[OPEN]**
- HVSC data: report STIL's "Orph\x82e" (a DOS code page "é") to the STIL maintainer (§3)?
  **[OPEN]**
- Copy ▸ (HVSC Path, File Path, MD5) as a submenu in the Browser's and Search's menus
  too, as the playlist has it (§4.4). **[PROPOSED]**
- A `.json` export leaves out the local files of tunes with an HVSC path (#365, §4.4
  "Playlist file names"); the playlists' own files keep them. **[PROPOSED]**
- Search's subtune rows (#374, §5 "Browser"): Search's keys still step over results
  only, without Right/Left to open and close (the search field has those). **[PROPOSED]**
- Smart playlists (#263, §8): wanted (user decision, 2026-10-08), now that search has
  filters. How a smart playlist looks and is edited so that it's understandable is
  still to design. **[OPEN]**

**HVSC download and update (#181, §8.1, "The UI as built", 2026-10-12)**: built while
the user was away; each line is the assistant's choice.

- The first-start dialog shows only when nothing is set up, the settings file was read
  or is new, and it wasn't answered before (`hvsc.asked`); Skip counts as an answer.
  **[PROPOSED]**
- "Use a folder I have" is the selected choice, so no download starts on one click.
  Make "Download HVSC" the default instead? **[PROPOSED]**
- The download's default folder: `C64Music` in the user data directory, on Windows in
  `%LOCALAPPDATA%\flipSID`. **[PROPOSED]**
- The HVSC folder is set only after a first download is installed. **[PROPOSED]**
- "Check for new HVSC releases" defaults to off for existing users; the dialog's tick
  is on. **[PROPOSED]**
- A folder of SIDs without HVSC's documents is a warning in Settings too, not an error.
  **[PROPOSED]**
- Before the click the window gives the rule and the user's own top entries; the exact
  lists come after. No confirmation stop between unpacking and installing.
  **[PROPOSED]**
- The check also asks the archive's size (a HEAD request), at startup too. Sizes are
  decimal: #85 needs 542.5 MB, shown as "543 MB". **[PROPOSED]**
- A failed startup check is only logged and retried at the next start; only an answer
  is stamped. **[PROPOSED]**
- The status bar item "HVSC #86 is available" stays until the update, with no dismiss.
  **[PROPOSED]**
- "Install #85 again" when up to date; "Download HVSC" with a folder field when the
  folder isn't an HVSC. **[PROPOSED]**
- Closing the window doesn't stop the job; Cancel is off while installing; a quit
  cancels without asking and waits, with the window hidden. **[PROPOSED]**
- Typed path fields beside Browse… on both of the dialog's choices (#207).
  **[PROPOSED]**
- After an update: the result text, a cancel in the normal colour, the note when
  Settings' own Songlengths.md5 or STIL.txt still go first. **[PROPOSED]**
- An `ActivityHold` while an update runs. **[PROPOSED]**
- The startup check runs only with the tick on, an HVSC release installed and a
  settings file that can be written. **[PROPOSED]**
- From the review of 2026-10-12, each a behaviour the user hasn't seen:
  - No download into a folder that isn't an HVSC but has entries under HVSC's top
    names (they would be deleted); the button is off and the line says which. Ask for
    a confirmation instead? **[PROPOSED]**
  - `.download` and `.new` beside the collection carry a marker file; one without it
    that has things in it stops the update instead of being emptied. **[PROPOSED]**
  - A collection that is a mount point or a drive's root is refused, with the advice
    to use a folder on it. Work inside the collection instead? **[PROPOSED]**
  - A symbolic link to the collection is followed, and the work folders are beside
    its target. **[PROPOSED]**
  - A typed folder must be a whole path; `~` is the home folder. **[PROPOSED]**
  - "Looking at the folder…" with no update or download button until the collection's
    folder was read. **[PROPOSED]**
  - The dialog asked again starts its tick as the setting is; during a download the
    empty Browser's button opens the HVSC window. **[PROPOSED]**
  - A download's folder becomes the HVSC folder only if the setting wasn't changed
    meanwhile. **[PROPOSED]**
  - "Check now" and coming back to the app with the HVSC window open read the free
    space again. **[PROPOSED]**
- A quit waits for a name lookup that can't be interrupted (window hidden, process
  stays). Needs an abandonable lookup in the shared HTTP client: a task to make.
  **[OPEN]**
- Settings' HVSC line and the folder fields still read the disk on the UI thread (a
  dead network drive stalls them). A task to make. **[OPEN]**
- Mount points aren't detected on Windows. **[OPEN]**
- The new `hvsc` settings group (`source`, `checkReleases`, `lastCheck`, `latestSeen`,
  `asked`), schema still 1 (§4.5). **[PROPOSED]**
- The arm64 Release app is now 5.05 MB, over the 5 MB target (+266 KB for all of
  #181 in the app). **[OPEN]** with the size budget (§2.5).
- Two flipSIDs updating the same collection at once: no lock (#476).
- The Linux x86_64 and MinGW builds, and the UI on Windows, are untested (#337: Linux
  aarch64 and MSVC done). **[OPEN]**

**Hardware output (§7.3, planned 2026-10-10; on the hardware since then, see its "Scope and status")**

- For the user: do the voltage jumper and the filter capacitors of each socket match
  its chip (6581, 6581, 6581, 8580), or does the unit have to be opened to see? It
  gates the first power-on with flipSID (checklist step 0a). The jumper sides and
  capacitor values we have are from the manual as read through a summariser: check them
  against the printed manual or the board first. **[OPEN]**
- Answered by the user on 2026-10-10, no longer open: the speaker is on the dry jack of
  SIDs 1 and 2 (two 6581s; first said to be 3 and 4, corrected once notes were heard),
  with nothing on the jack of SIDs 3 and 4, so the
  first version plays two SIDs at a time on that pair; libusb is mirrored as
  `extlib/libusb`.
- Left and right of the dry jacks can't be judged on the user's small speaker, and
  sockets 1 and 2 are heard only with the plug moved: the general socket plan (the
  pair preference) is its own, later task (#313). All four sockets and 3SID tunes came
  with #310's default plan, "Play on" with #333. **[PROPOSED]**
- The record stream's packing (§7.3, "Stream and markers"; built in #295): the epoch in
  every record's `arg`, the format's clock in the `arg` of the `Snapshot` records, and a
  `begin()` that burns an epoch when its marker finds no room. The alternative keeps
  the clock in the marker and reads its epoch off the records behind it. **[PROPOSED]**
- **The hardware verification list** (§7.3, "To verify on the hardware", 17 items;
  settled by the bring-up, #261). Answered on 2026-10-10: what `FF FF` means in shape
  A, the cursor step and `pkgCount`, that the status is live, the abort's time and the
  mode after it, `SET_CONFIGURATION` on macOS, no arming writes for a 6581. Still open:
  part-filled packages at our rate for longer than 5 s, underrun, an abort that cuts a
  note, the 1 MHz clock and this unit's ppm, what a delay command costs (and whether
  the first delay after an abort counts), the write gap, the start latency, the reset's
  settle time, notes droning after an unplug or in sleep, the unknown status bytes, the
  8580 in socket 4, and each socket's channel. A full device ring is deliberately not
  tested. **[OPEN]**
- The IOKit transport for macOS (decided 2026-10-10, §10) has no task of its own and no
  size measurement yet; whether the libusb claim panics on other macOS versions or with
  other devices isn't known, and it wasn't reported upstream. **[OPEN]**
- Left unanswered from the plan, each with its default **[PROPOSED]**:
  - Priority p1 with the `F:` prefix, no new milestone.
  - The first bring-up runs with the user present, not unattended (sound from the
    speaker, perhaps a power cycle).
  - Pitch correction on by default, the tempo always corrected, "raw registers" as the
    option.
  - Pause and seek on for a HardSID from the transport task (#310) on (built; checklist
    step 17 verifies them by ear, still to do).
    Pause is by abort, within a render loop plus a tick (up to about 12 ms; measured
    7–17 ms from the command to the log line, which follows the abort).
  - A tune that needs more chips than there are sockets, or a model that isn't fitted:
    play what fits, with a notice, and don't skip.
  - Volume and Mute don't reach the hardware (the tooltips say so); voice mutes and
    filter off do.
  - Unplugged mid-tune: a 30 s notice and no Ask/Stop/Keep question. The player pauses
    only when nothing else is audible; the first draft always paused, which no longer
    fits several outputs in one list.
  - A song end is a hard stop by the silence sequence; a `$D418` fade is a p3 listening
    test (#302).
  - Windows and Linux later (p2, #314); those tasks stay `verifying` until a machine
    with the 4U is at hand.
  - USBSID-Pico and exSID not now (#305, #306). The UPlay and the Uno were built blind
    on 2026-10-26 (#304, user decision), untested until someone with a unit reports.
  - The Settings checkbox question is gone: a HardSID is an entry in the device list
    (user decision, 2026-10-10).
- The SID-out service (#262, §7.3 "The service as built") **[PROPOSED]**: it starts with
  the first ticked entry; the first ticked entry plays whether or not its unit is
  there; a failed unit is reopened after 250 ms, 1 s and 4 s and then only on an event;
  an entry with no socket set reads Failed. None of it ran on the hardware yet.
- The Output tab as built (#309, §7.3) **[PROPOSED]**: the service starts with the first
  tick or the first Test, and attaches its stream at the first tick; one selected row
  with the list keys, Enter and Delete; a test result stays on the row; the socket
  Test's tone (A4 sawtooth, 1 s, volume 15); a Test on another port is refused while a
  unit is open. Not run on the hardware; a ticked row was never seen on a screen.
- Pitch and calibration as built (#311, §7.3; verified by doctest, **not run on the
  unit**). **[PROPOSED]**: a measurement of 3 minutes; a result offered only with a
  bound of 50 ppm or better and inside ±2,000 ppm; "Use" fills the editor's field and
  only Save stores it; a cancelled run offers nothing; closing the editor ends the run;
  refused while a tune plays on the unit; a changed pitch mode or offset applies
  mid-tune with a restart of the notes. **[OPEN]**: whether a tune start should cancel a
  running measurement (today it waits for it); whether the probe's `drift` figures,
  run 19's −46 ppm included, read about one package's worth fast.
- The transport as built (#310, §7.3; verified by doctest and by the unit's log, **not
  heard**). **[PROPOSED]**: the write tee in every session while the device list has a
  HardSID entry (`Player::prepareSidStream()`); `planSockets()` on all four sockets
  instead of one pair, and a tune of one model that finds too few of it playing wholly
  on the other model; the wrong-model notice shown once per change of warning, not per
  epoch; the song end losing the unit's last 30 ms to the next hold; the scheduler
  dropping what the stream holds when the unit opens. **[OPEN]**: the late writes at a
  resume (4 to 728: the 30 ms the unit was cut short by) could be merged into the
  restore (#316); the status bar text is long for a 2SID tune.
- Named SIDs (#309, user decision 2026-10-11): the id's format (8 hex digits, the
  devices' id space) and when it is given (the first save from the Output tab, not at
  startup) are **[PROPOSED]**; moving a SID between sockets in the editor and one chip
  in two entries are **[OPEN]**. The override that points at a SID is #329.
- Named SIDs as override targets (#329, §7.3 "Planned for #329"; user decision
  2026-10-11, not built). **[PROPOSED]**: an override on a multi-SID tune pins the
  first SID only; an override wins over the entry's "Play on" (#333), which wins over
  the defaults (#334). **[OPEN]**: how it fits with a per-profile socket (#303).
- The HardSID row since #342 (§7.3 "The row since #342"; user request 2026-10-12).
  **[PROPOSED]**, for review: one Debug window that follows the last row clicked, not one
  per entry; its lines and their names, and `–` for a value there is none of; it isn't
  in the View menu and isn't reopened at the next start; a test result too long for the
  row's first line goes on the next.
  - Its place (user request 2026-10-12: titled `<name> (debug)`, a tab after Output the
    first time, Debug brings it in front). **[PROPOSED]**: Reset Layout puts it back
    after Output; as a tab of the info column it is hidden and shown with the info side;
    its id is `###usbSidDebugTab`, so the floating place the first build of #342 saved
    doesn't keep it from the default tab. With Output closed it floats at first.
- "Play on" on the row and the defaults (#334, §7.3 "Play on in the row and the
  defaults as built"; **not run on the unit**). **[PROPOSED]**, for review: keys 0 to 4
  on the selected row; one SID twice in a kind is refused by the combos; a kind counts
  only with every SID chosen; a default whose SID is gone keeps its id and plays
  automatic; with "Play on" set, a multi-SID tune's other SIDs take the default's other
  SIDs in order (the default without the "Play on" socket, else without its first
  SID); mixed-model tunes have no default; the member names (`"6581"`, `"2sid6581"`,
  ...) and `#<socket>` for a SID without an id; the row's facts no longer say the
  "Play on" socket.
- The status bar by output and the HardSID's SID switch (#333, §5 "The status bar's
  outputs", §7.3 "The status bar and the SID switch as built"; **not run on the unit**).
  **[PROPOSED]**: the emulation's item is the profile's name alone, with chips, clock,
  engine and the sample rate in its tooltip; an Ultimate's item is its name and state,
  with no SID named; every ticked device has an item whatever its state, a waiting
  HardSID entry too; `No output active` when nothing plays the tune; a SID's name on the bar
  for mono tunes only; "Play on" places a multi-SID tune's first SID and leaves the
  rest to the default plan; "Play on" a socket of the other model is no warning; a
  socket the tune leaves gets `$18 = 0` (a click on a 6581, to be heard on the unit).
  **[OPEN]**: a keyboard shortcut that cycles the SIDs; reading an Ultimate's SID
  configuration for its item; whether the 40–60 ms gap of a switch is short enough, or
  the old socket's 40 ms silence should run beside the new socket's start.
- The status bar with nothing playing (§5 "The status bar's outputs"; user request
  2026-10-12). **[PROPOSED]**, for review: Stopped lists every ticked device like
  Nothing loaded, and Paused counts as playing; a device's item says its state
  (`4U: ready`, `4U: not connected`), not its name alone; Underruns is hidden with Load
  whenever nothing renders, so a count from the last tune isn't on the bar after Stop.
- The device list (#309, settings #294) **[PROPOSED]**: the heading "Output devices";
  Ultimates first, then USB devices; `usbSid.devices` beside `ultimate.devices`; a new
  entry's sockets unset;
  one unit driven at a time in the first version; the first entry added mid-tune
  recreates the session once; no port field in the editor yet; the socket Test buttons
  work only on a saved entry.
- **Telling two units apart**: by USB port location only, since the 4U has no serial
  string; a unit moved to another port looks new. Several units at once: #315, with
  the unit and SID picked per tune (user decision, 2026-10-26). **[OPEN]**
- **One unit as several entries**: dropped by #315's design (user decision,
  2026-10-26: output devices are physical, one entry per unit); per-tune SID choices do
  what it was for. Mirroring is #413.
- Every constant **[PROPOSED]**: P 30 ms, D 100 ms, 15 ms packages, at most 8 pending,
  a 2 ms tick, the 50 ms stale-clock limit, the 128-slot headroom, the timeouts.
- Silence and reset sequences of our own, not tried by ear: 40,000 cycles of settling
  in the silence and none in the reset (about 41 ms from the hold at a tune change, so
  late writes in a tune's first package are possible and counted); a noise register a
  tune locked isn't restored; and `$18` left alone except on open and quit, which
  trades a click for possible hiss from a stopped 6581. **[PROPOSED]**
- A native 1 MHz mode (#301; cycle-exact, PAL tempo +1.5 %): it doesn't fit ring
  pacing. **[OPEN]**
- Hardened runtime: whether a notarised build needs an entitlement to open the device
  through IOKit (the macOS transport since 2026-10-10). **[OPEN]**
- ACID64's silence and reset sequences as an option: ACID64 is GPL-3.0-or-later. May
  its register sequences go into a GPL-2.0-or-later binary? To settle before that task
  (#307). **[OPEN]**
- USBSID-Pico: its driver is GPL-3.0-or-later; a driver of our own (#305), or leave it
  out. **[OPEN]** The reference for either is the device author's host driver,
  <https://github.com/LouDnl/USBSID-Pico-driver> (user, 2026-10-13); its licence as it is
  today wasn't re-checked.
- Windows: the 4U has **no** MS OS descriptors, so Zadig is needed: Windows' cached
  answer for 6581:8580 rev 0001 (`HKLM\SYSTEM\CurrentControlSet\Control\usbflags\
  658185800001`, `osvc`) is `00 00`, "not supported" (Windows 11, 2026-12-13). Whether
  the vendor driver really fails on Windows 11 is still unverified. **[OPEN]**
- Recording from the 4U's audio output: §8's recording covers only the Ultimate.
  **[OPEN]**
- Failures as built (#312, §7.3; verified by doctest, **not on the unit and not through
  a real sleep**). **[PROPOSED]**: the notices' texts; the pause rule ("nothing else
  audible" is local output off, the null device or no device, and no Ultimate) and the
  resume by itself; a unit in use asked about every 2 s where macOS names its owner;
  silence and close before a sleep, the wake as a re-plug with 5 s before a missing unit
  counts as lost; a host 2 s late treated the same; the hold against App Nap and idle
  sleep while the unit plays; `src/platform` as the place for it. **[OPEN]**: power
  notices and a hold on Windows and Linux (stubs today); pausing a tune that *starts*
  with no unit and nothing audible; whether the Ultimates should get the sleep notice;
  whether macOS throttles the 2 ms tick at all without the hold (not measured).
- The null audio device as built (#297, §7.3; verified by doctest and by debug actions,
  **not with a failing audio device, a ticked entry or the unit**). **[PROPOSED]**: it
  opens when no real device opens (or one is lost twice within 2 s) while a HardSID
  entry is ticked, connected or not; it reports 10 ms of latency (one period); the real
  device is tried again when the system's device list gains a device or another
  default, looked at every 2 s while the null device runs, and not on a timer;
  unticking the last entry closes it and shows the device's error; the status bar's
  "No audio device" and the Output panel's line in the warning colour, with Try again;
  `OpenParams::nullDevice` with a rate of 0 meaning the fallback rate. **[OPEN]**: a
  device thread of our own instead of miniaudio's null device, whose callbacks come
  10–15 ms apart (the audible clock wobbles by −10 to +5 ms); trying the real device
  again at every tune start as well; use the null device without SID hardware too, for
  the "Playing 0:00" item under UI?
- The real-C64 comparison's test set and recording tool (#354, §7.3, "Playback
  comparisons", 2026-10-28; split into #435–#439 on 2026-10-29). **[PROPOSED]**: about
  12 real tunes (the table) and 2 hand-made test tunes (a pitch scale, a timing click),
  each taken twice on each side. Built: the capture library and `sid_record` (#435),
  to be trusted after a 30-minute sine, a format check and a level match against
  Audacity or SoX on each OS. **[OPEN]**: a multi-speed tune and a
  test-bit digi for the list; whether the real C64 has a 1541 Ultimate-II+ for an
  unattended run.
- Bug reports with a sample recording for end users (#433, §7.3, "For end users too",
  2026-10-28). **[PROPOSED]**: the capture code as `src/recording`, in the app as "Record
  a sample" in the Help menu. Decided: a report is a folder of plain files (the
  recording, the log, the tune, profile and device details), no zip; the emulated
  output's recording is later (#434). **[OPEN]**: the way users send a report.

**Process**

- Ultimate API: check which one the installed firmware supports (REST vs. port 64) before
  §7.1. **[OPEN]**
- Upstream bug reports: the 13 in §2.4's table (reSID, libresidfp, libsidplayfp, SDL, Dear
  ImGui), libsidplayfp's heap over-read first; who files them, and when? **[OPEN]**
- Tests still missing: the app's mapping of UI commands to the player (`applyCommands`)
  and the player's full-command-queue path (§3). Track them as tasks? **[OPEN]**
- Not yet checked by hand: the fix for the position display freezing, in a long app
  session (§5.1); the dock proportions on screen (§5); the open dialog's OK path (§2.4;
  scripted through Accessibility on 2026-09-28 for #207, keys worked after it); a real
  mouse drag and drop; Wayland; DPI on X11 and Windows; and how soon an engine switch
  is heard in a Release build (§3). **[OPEN]**
- M2 hand tests: settings (#133), ROMs (#192), Browser (#146), Search with a real keyboard
  and mouse (#147), Tune Info (#148), song ends and seeks by ear (#154, #196) (§6).
  **[OPEN]**
- Seen once in M2 and not reproduced: an engine switch 0.6 s after a debug launch with no
  action (a stray Tab to the new window? not verified), a 1.4 s quit, an hvsc-suite
  failure under heavy load, and two player tests failing 1 in 8 under TSan while other
  builds ran (§2.2). **[OPEN]**
- GitLab mirrors: SDL3's `main` branch still points at a 2025-06 commit (checked with
  `git ls-remote`), and the old ocornut-imgui snapshot repo's `master` was left as it was
  too, because the user's verso-based projects pull those branches unpinned. Update them?
  This concerns those projects more than flipSID, which pins tags. **[OPEN]**
- Member naming until a `.clang-format` lands: a trailing `_` in our own code, while code
  ported from libsidplayfp keeps its `m_` (CLAUDE.md, "Code"). **[PROPOSED]**
