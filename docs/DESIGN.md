# flipSID — Design (draft)

Status: **draft**. Items marked **[OPEN]** are undecided; items marked
**[PROPOSED]** are defaults awaiting confirmation. See [Open questions](#open-questions).

M1 was built in 2026-09. Its decisions that await review are marked **[PROPOSED]**, and
the ones most worth a look are listed in [Open questions](#open-questions).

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
| UI | Dear ImGui (docking branch), custom theme, FreeType fonts | Redraw only on events or while playing visuals. FreeType is postponed: M1 draws fonts with ImGui's built-in rasterizer (§5.5) |
| Fonts | **Inter** 4.1 (UI text; SemiBold for headings) + **JetBrains Mono** 2.304 (addresses, MD5s, registers), both SIL OFL 1.1 | Latin subsets, ~110 KB in total, embedded in the binary (§5.5) |
| Emulation | libsidplayfp **3.x** + **libresidfp** (reSIDfp, a separate library since libsidplayfp 3.0) + **classic reSID 1.0** via our own builder | See §2.4. GPL-2.0-or-later ⇒ the app is GPL |
| License | **GPL-2.0-or-later** | Same as libsidplayfp; "or later" lets anyone use it under GPL-3 as well |
| Loudness analysis | **libebur128** (MIT), vendored | EBU R128 integrated loudness + true peak, for auto-normalize and recording level checks |
| Hardware SID | Later, but designed for from the start: **1541 Ultimate-II+ and Ultimate 64 / C64 Ultimate** only | See §7 |
| Settings / profiles / playlists | **JSON** via **yyjson**, wrapped in thin C++ helpers | Human-readable, diffable, versioned schemas |
| Player-routine detection | SIDId, with a **bundled** `sidid.cfg` | The user can point to a newer file |
| Minimum OS | **Windows 10, macOS 11 (universal: Intel + Apple Silicon), Linux distros from ~2020** (X11 and Wayland) | |
| Library index cache | **Own binary cache**, rebuilt when HVSC changes; search runs in memory | |

Target size: **under 5 MB** per platform, excluding HVSC. The universal macOS file is
5.50 MB, over it if the budget counts per shipped file (§2.5, **[OPEN]**).

Licence files: `COPYING` holds the GPL-2.0 text, and every source added since M1 starts
with `SPDX-License-Identifier: GPL-2.0-or-later` (three older test files don't yet;
ported files keep their upstream copyright headers) **[PROPOSED]**. No copyright holder
line yet **[OPEN]**. A third-party notices file (SDL: zlib; ImGui, yyjson, libebur128:
MIT; miniaudio: MIT-0; the fonts: OFL) comes with packaging (M6).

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
  backends never fall back to miniaudio's null device (tests ask for it explicitly). A
  reopen with the same rate, channels and ring size keeps the ring, so switching devices
  keeps the buffered audio (reopen 55–75 ms, 0 underruns, measured on macOS).
- **Events** (`pollEvents()`): `DeviceNotFound`, `Rerouted`, `DeviceLost`. Some backends
  stop without telling anyone, which polling detects, so the UI polls while playing. The
  wake callback may run on miniaudio's threads, never inside the data callback. The app
  reopens a lost device once (the same one, then the system default); lost again within
  2 s, it's left to the user ("Try again"). **[PROPOSED]**
- **Idle stop**: the app stops the device after **5 s** without playing (paused, stopped
  or empty, and no transition in flight), and starts it again before any command that
  plays or makes a transition (25 ms on Core Audio). A running device keeps a Mac from
  idle sleep (coreaudiod's `PreventUserIdleSystemSleep`) and wakes every period (0.45 % of
  a core while paused, Debug, §5.1). **[PROPOSED]**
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
    stream moves to the device's rate just before the next load, subtune change, stop or
    seek, which start over anyway. With nothing loaded, or stopped (also by an emulation
    failure, which sends no transition), it moves at once. A load that fails after such a
    reopen brings the tune back where it was (§3). (`RatePolicy` in
    `apps/flipsid/device_policy.h`.)
  - A reroute moves the rate only where miniaudio updates the device's rate before it
    reports the reroute: Core Audio and WASAPI do. On PulseAudio (and PipeWire through
    it), miniaudio only passes the notification on (`ma_device_on_rerouted__pulse`), so
    the stream keeps the old sink's rate, the sound server converts, and the Output panel
    says nothing converts. From miniaudio's source; not tried on Linux.
  - The log says which rate was chosen and whether miniaudio converts, and why; the
    Output panel and the status bar's tooltip say it too. Measured on a Mac mini M2 with
    a Stealth 500X headset (44.1 kHz): the stream opened at 44.1 kHz; switching to a
    48 kHz monitor while playing kept 44.1 kHz with no gap, and the next subtune reopened
    at 48 kHz (112 ms for the reopen), 0 underruns. A reroute of the system default was
    not tried by hand.
- Measured (2026-09, Mac mini M2, macOS 26, Core Audio): the built-in output runs at
  48 kHz natively, miniaudio reports ~1440 frames (30 ms) of device buffering, audio flows
  ~60 ms after `start()`, and the 150 ms ring gives 0 underruns.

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
    thresholds, §2.4).
  - `FLIPSID_TEST_REALTIME=0` turns the pure real-time checks (no underruns, render load
    below 100 %) into messages, for loaded or shared machines; sanitizer builds skip them
    anyway. CI doesn't set it yet (Open questions).
  - 165 test cases plus 2 HVSC ones (2026-09). Release ctest takes ~15–20 s and Debug
    ~45–70 s (M2 and Linux Docker), mostly player tests that wait in real time.
- **Sanitizers**: the `tsan` and `asan` (ASan + UBSan + LSan) presets are Debug at `-O1`,
  because at `-O0` TSan emulates slower than real time. Run them on Linux (checked in the
  Ubuntu 20.04 Docker image, g++-10, `--security-opt seccomp=unconfined`): on the
  development Mac (macOS 26, AppleClang 17) TSan segfaults and ASan hangs even on hello
  world (cause not verified). `tests/sanitizers/tsan.supp` suppresses only libresidfp's
  noise race (§2.4); a GCC 10 TSan workaround is explained in `src/core/player/shared.h`.
- **Windows without Windows**: a MinGW-w64 GCC 12 cross build in Docker (Debian bookworm)
  builds everything, and all 165 test cases pass under wine 8 (2026-09). These Docker
  images are local; no Dockerfile is in the repo. MSVC, real Windows and PowerShell 5.1
  haven't run yet: the CI `windows` job will be the first MSVC build.
  - MSVC links its runtime statically (`/MT`, every target including SDL), so the Windows
    zip needs no VC++ Redistributable. Not built yet. **[PROPOSED]**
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
    `--bias…` then override them wherever they are on the line (§2.4). Its command line
    is a small library (`render_options.cpp`) so the tests parse it. `render_ab.sh`
    renders the A/B set (§2.4) into `out/ab/` (git-ignored).
  - `tools/player_probe` (play, seek and A/B on a real device; `--bench` for speeds) and
    `tools/audio_probe` (a sine through `AudioOutput`) are manual checks per platform,
    built only with the tests.
  - `flipsid --self-test` opens a hidden GL window, draws one ImGui frame and checks audio
    through `AudioOutput`. Debug builds add a Debug menu and, on POSIX, signal hooks for
    screenshots and scripted actions (`FLIPSID_SCREENSHOT`, `FLIPSID_DEBUG_ACTIONS`).
- **CI [PROPOSED]** (GitLab, `.gitlab-ci.yml` + `ci/`): one job per platform builds a
  release preset, runs `ctest` and keeps the app plus `COPYING` as a 2-week artifact.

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
  Already in M1:
  - macOS builds the bundle `flipSID.app` (executable `flipSID.app/Contents/MacOS/flipSID`),
    bundle id `com.dahliazone.flipsid` **[PROPOSED]**. Its Info.plist sets Retina support,
    automatic GPU switching (the integrated GPU on dual-GPU Macs), minimum macOS 11 and the
    music category; no file associations yet.
  - Windows builds a GUI-subsystem exe with no console. It borrows the parent console only
    for `--help`, `--version`, `--self-test` and command-line errors. **[PROPOSED]**

### 2.3 Modularity

- **No dynamic plugins.** They save well under 1 MB on disk and essentially no RAM
  (unused code isn't loaded into memory until it runs). They'd cost a stable C interface,
  ImGui context sharing across DLLs, shared libsidplayfp/SDL, and signing and packaging per
  platform. GPL applies to plugins anyway.
- Every feature is a **static library with a narrow interface** (core/common, core/log,
  core/engines, core/player, core/output, core/library, core/songlengths, core/profiles,
  core/playlist, core/sidstate, ultimate, recording, visuals, ui, platform; §3). This
  keeps boundaries clean without a plugin interface.
- **No compile-time feature flags for now.** Every feature is always built. Advanced
  features stay out of the basic player's way in the UI: they appear only after they're
  enabled or configured (e.g. an Ultimate device added in settings). Flags can be added
  later if a minimal build is ever wanted.
- **Ultimate control is core**: it's small and it's an output target.
- Estimated extra size: Ultimate control ~50–100 KB, recording ~0.4–0.5 MB (mostly
  libFLAC).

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
  (Leandro Nini), so those presets can't be copied over as numbers.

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
  Tab switches engines (§5). Until the pick, `EngineSettings` defaults to reSIDfp.
  **[OPEN]**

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
  although FASTMEM measured no faster and costs 66 ms and 6.4 MB per chip on every load.
  **[PROPOSED]**
- **Filter off** goes through `sidplayfp::filter()` on both engines (it masks the routing
  bits in `$D417`), so a voice 3 muted with 3OFF stays muted. reSID's own filter bypass
  ignores 3OFF.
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
- **Frames per emulated second differ.** At 48 kHz: reSIDfp resample 48010.5, reSIDfp
  interpolate 48001.5, reSID 48000.0. libresidfp truncates cycles per sample to 1/1024 in
  each resampler pass, so its pitch is also off by −0.025 % (48 kHz) to −0.049 % (96 kHz).
  Lined up by frame count, an A/B switch jumped by 0.022 % of the position (~39 ms at
  3 min), so the player lines switches up by emulated time (`cyclesPerSample()`, §3).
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
  | libsidplayfp 3.1.1 | a MUS file whose path has no `.` throws `std::out_of_range` (`createNewFileName()` erases at `npos`) |
  | SDL 3.4.16 | on macOS 26, closing a file dialog leaves the app with no key window (checked for Cancel only) |
  | libsidplayfp 3.1.1 | `mute(sid, voice, true)` mutes, while the header says `true` unmutes (`sidplayfp.h:163` vs `sidemu.cpp:62-66`) |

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

| Preset | The chip | reSIDfp | reSID (`filter8580new.cc`) |
|---|---|---|---|
| Default | – | 6581 curve 0.5 / 8580 curve 0.5 | 0 mV / 0 mV |
| **6581R2 (SOASC)** | MOS 6581 4982 (week 49, 1982) | curve **0.37** | bias **+250 mV** |
| **6581R3 (SOASC)** | MOS 6581 2383 (1983; SOASC called it R2 until 2015) | curve **0.60** | **+700 mV** |
| **6581R4 (SOASC)** | MOS 6581R4 3387 | curve **0.06**, combined waveforms **strong** | **−375 mV** |
| **8580R5 (SOASC)** | CSG 8580R5 in SOASC's C64C | 8580 curve **0.55** | 8580 bias **−2200 mV** |

- **As built**: `core/engines/chip_presets.h` holds the table. `EngineSettings` has
  `preset6581` and `preset8580` (the presets above plus **Custom**) next to the per-chip
  settings, which stay what the engines use: picking a preset sets its model's settings
  for both engines, and changing one by hand makes that model Custom. `sameSound()`
  counts the preset names too, since the UI shows the playing session's. **[PROPOSED]**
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
  DAC leakage and `offset6581` made no chip-specific difference (below).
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

### 2.5 Binary size

Measured 2026-09 with the M1 player (Release, stripped):

| Build | Size |
|---|---|
| macOS arm64 | 2,615,784 B (2.62 MB) |
| macOS universal (x86_64 2,874,512 B + arm64 2,615,784 B) | **5,499,368 B (5.50 MB), over 5 MB** |
| Linux aarch64, GCC 10 | 3,684,256 B (3.68 MB) |
| Windows x86_64, MinGW-w64 GCC 12, runtime DLLs not included | 4,248,576 B (4.25 MB); +1.06 MB with `-static` (measured on an earlier build) |
| Windows x86_64, MSVC `/MT` | not measured yet |

- Where the arm64 binary goes (approximate, from linker maps and before/after builds):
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
and the app. Each module is a static library `flipsid_<name>` (alias `flipsid::<name>`)
with its public headers under `include/flipsid/<name>/`; `src/core` uses no SDL, ImGui or
GL.

- **core/common**: lock-free building blocks: `SpscQueue`, `AudioRing` (float frames,
  free-running positions, writer-requested flush, end-of-stream mark) and `TripleBuffer`
  for snapshots. Atomics shared between threads sit 128 bytes apart (Apple Silicon's cache
  line; Intel prefetches pairs of 64-byte lines).
- **core/log**: the app's log file (§4.5) plus stderr, printf-style (`std::format` is
  missing in g++-10, and libc++'s float formatting needs macOS 13.3).
  `log::RealtimeThreadScope` marks real-time threads; logging from one aborts debug builds.
- **core/engines**: `EngineSettings` (engine, sampling, fast sampling, dither, filter,
  chip, clock, digi boost, reSIDfp filter curves, reSID 6581 and 8580 biases), free of
  libsidplayfp's types so profiles and the UI don't need its headers; the factory that
  turns them into a builder and a `SidConfig`; `ReSIDBuilder` (§2.4); `TpdfDither`;
  `cyclesPerSample()`, each engine's exact rate; and `sameSound()`, whether two settings
  sound the same (the sample rate doesn't count, stereo does). Only the reSID builder sees
  libsidplayfp's private headers.
- **core/sidstate**: the per-voice SID state (oscillator, envelope, registers) that feeds
  visuals. It's fed by the player's SID writes, whatever the output.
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
    woken while paused. Its priority is raised (QoS user-interactive on macOS,
    `THREAD_PRIORITY_HIGHEST` on Windows) because a fully loaded machine starved it into
    underruns; Linux keeps the default, since raising it needs privileges. **[PROPOSED]**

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
    keeps the current tune playing; next/previous at the first or last subtune do
    nothing. **[PROPOSED]**
  - **Seeks re-emulate from the subtune's start**, skipping `mix()`: about 1/20 of the
    target position with reSIDfp (60 s takes ~3 s) and 1/30 with reSID. A newer seek
    retargets the running one. **[PROPOSED]**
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
    are capped at 4 MB, and header strings are read as Latin-1 and converted to UTF-8.
    **[PROPOSED]**
  - Not yet: end-of-song by song length (with an optional fade-out) comes with song
    lengths (M2).
- **core/library**: scans HVSC (`C64Music/`), parses PSID/RSID headers, and loads
  `DOCUMENTS/Songlengths.md5`, `DOCUMENTS/STIL.txt` and `DOCUMENTS/BUGlist.txt`. It builds
  the in-memory search index (§5.4). HVSC #85 has about 61k tunes, which easily fits in
  memory. The index is saved as a binary cache and rebuilt when HVSC changes (detected
  from the HVSC version in `DOCUMENTS/` plus directory mtimes). Each data source is
  optional: HVSC can be a full collection, only `Songlengths.md5` (and optionally
  `STIL.txt`), or missing entirely.
- **core/songlengths**: merges the HVSC database with the user overlay (§4.3).
- **core/profiles**: the profile store and the resolution logic (§4.2).
- **core/playlist**: playlist model, persistence, import and export.
- **ui/**: ImGui panels and theme, without SDL. The panels draw the player's snapshot and
  return `ui::Commands`, which the app carries out. `FrameScheduler` and `PlayerFrames`
  decide when frames are drawn (§5.1).
- **core/output**: `AudioOutput` (the miniaudio device, the ring, device events) and
  `OutputStage` (the callback's work, testable without a device); the contract is in
  §2.1. Later also the hardware target (Ultimate over the network, §7.1).
- **apps/flipsid**: the SDL window, GL context and event loop; the command line
  (`flipsid::cli`); and the device policies (`DeviceIdlePolicy`, `ReopenPolicy`,
  `RatePolicy`), unit-tested without a device, with the time passed in. The mapping from UI
  commands to the player (`applyCommands`) isn't tested yet.
- **platform/**: media keys and "now playing" (SMTC / MPNowPlayingInfoCenter / MPRIS),
  file associations, and macOS menu bar.

## 4. Data model

### 4.1 Tune identity

A tune is identified by its **HVSC MD5**, the same hash `Songlengths.md5` uses
(libsidplayfp `SidTune::createMD5New`). A subtune is `(md5, subtune#)`. Paths are kept
as hints only, so assignments and playlists survive HVSC updates that move files.

### 4.2 SID profiles

A profile is a named set of emulation and output settings. The **output target**
(emulation vs. an Ultimate device) is **not** part of a profile; it's a separate global
switch (§7.1).

#### All possible profile settings

✅ = exposed in the v1 editor. The rest are in the schema from the start (so profiles and
playlists stay forward compatible) but stay at defaults or are hidden until later.

| Group | Setting | v1 | Notes |
|---|---|---|---|
| Engine | Emulation: reSIDfp / classic reSID 1.0 | ✅ | §2.4 |
| Chip | Model 6581 / 8580 + force (vs. default only when the header is unknown) | ✅ | |
| Chip | Chip preset, one per model: 6581R2, 6581R3, 6581R4 (SOASC); 8580R5 (SOASC); Default; Custom | ✅ | Built 2026-09 (#202): named after the real chip it was fitted to, sets that model's settings in both engines (§2.4) |
| Filter | Filter on/off | ✅ | |
| Filter | reSIDfp 6581 filter curve | ✅ | "Filter character" slider |
| Filter | reSIDfp 6581 filter range | | Shared by every reSIDfp chip in the process (libresidfp 1.2.2), so not per profile as it stands (§2.4) |
| Filter | reSIDfp 8580 filter curve | ✅ | |
| Filter | reSID 6581 and 8580 filter bias (mV, VICE's units) | | Classic reSID only (§2.4) |
| Filter | reSID filter model (`filter8580new.cc` / `filter.cc`) | | Later (#204, §8) |
| Filter | reSIDfp DAC leakage, 6581 offset, DC-blocker resistance, old 6581 caps | | libsidplayfp 3.x. Old caps is process-wide, like the range |
| Waveforms | Combined waveform strength (average / weak / strong), per model | | reSIDfp. Built (§2.4); the R4 preset sets strong |
| Digis | 8580 digi boost | ✅ | |
| Machine | Clock: PAL / NTSC / old NTSC / Drean / PAL-M + force | ✅ PAL/NTSC | |
| Machine | CIA model (6526 / 8521 / 6526W4485) | | Affects some CIA-timed tunes |
| Machine | Power-on delay | | Affects some RSID tunes. M1 fixes it per tune from the MD5 (§3) |
| Sampling | Method: interpolate / resample-interpolate; fast sampling | ✅ | Affects brightness (§2.4) |
| Sampling | Triangular dither | | Classic reSID only (§2.4) |
| Output | **Gain** (dB) | ✅ | 6581 and 8580 levels differ a lot |
| Output | C64 output stage / DC and low-pass colouration | | Mimics a real C64 audio output |
| Output | Fade-out length at song end | | |
| Multi-SID | Settings for each chip (model, filter, gain) for 2SID/3SID | | Until then, all chips use the same settings |
| Multi-SID | Stereo placement / separation for each SID | | |
| Multi-SID | Forced extra-SID addresses | | For tunes with wrong headers |
| Stereo | Headphone crossfeed | | |
| Voices | Per-voice mute defaults | | Mostly useful for debugging and study |
| Ultimate | UltiSID filter profile, SID socket/chip selection | | Used only when the output target is an Ultimate (§7.1) |

Built-in defaults: **"Default 6581"** and **"Default 8580"**. The user can create more
profiles and pick which one is their default for each chip model.

**Resolution order** (first match wins):

1. Playlist entry override
2. Subtune assignment `(md5, subtune)`
3. Tune assignment `(md5)`
4. Auto: the chip model from the PSID header flags → the user's default profile for that chip
5. Unknown/either chip → the user's **global default profile** (a setting that picks the
   6581 or 8580 default). *Future:* a heuristic guess (release year, STIL hints) before
   falling back to the default.

**Overrides are stored in both places.** A playlist entry can hold its own override, and
a "save for this tune everywhere" action writes a tune/subtune assignment.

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
    "9f1c…": { "name": "My 6581 R4AR", "schema": 1, "hash": "sha1:…",
               "engine": "residfp", "chip": { "model": "6581", "force": false },
               "filter": { "enabled": true, "curve6581": 0.5, "range6581": 0.5 },
               "clock": { "type": "PAL", "force": false },
               "sampling": "resample", "digiboost": false }
  },
  "entries": [
    { "md5": "5f08a730b280e54fd1e75a7046b93fdc", "subtune": 1,
      "path": "/MUSICIANS/G/Galway_Martin/Delta.sid",
      "profile": "9f1c…", "length": null }
  ]
}
```

#### Loudness

- **Profile gain**: each profile has a gain in dB.
- **Auto-normalize** (a global setting, can be turned on or off): each tune/subtune is
  brought to a configurable **target loudness** (default e.g. −18 LUFS). The tune is
  measured once by rendering it offline in the background (emulation runs far faster than
  real time). The result is cached in user data, keyed by `(md5, subtune, profile hash)`.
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

### 4.4 Playlists

A native JSON format (see the example in §4.2). Each entry stores md5 + subtune + path
hint + an optional profile override (referring to the embedded `profiles` table) + an
optional song-length override. Playlists can also import and export `.m3u` (paths only).

When a tune is loaded, the path hint is tried first. If the file is missing or its MD5
doesn't match, the tune is looked up by MD5 in the HVSC index.

### 4.5 Storage locations

A per-user directory from `SDL_GetPrefPath` with no organisation folder, named
**flipSID** **[PROPOSED]**:

| OS | Directory |
|---|---|
| macOS | `~/Library/Application Support/flipSID/` |
| Windows | `%APPDATA%\flipSID\` |
| Linux | `$XDG_DATA_HOME/flipSID/` (default `~/.local/share/flipSID/`) |

- M1 keeps `logs/flipsid.log` and `imgui.ini` (the dock layout) there.
- Planned: `settings`, `profiles`, `assignments`, `songlengths.user.md5`, `playlists/`,
  and the index cache. The HVSC location is set by the user. Window size and position
  aren't saved until the settings store (M2).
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
RSIDs and a few other tunes need them. The ROMs are copyrighted, so they're **never
bundled**. The user can point the app at a ROM directory in the VICE layout (e.g.
`C64/kernal-901227-03.bin`, `C64/basic-901226-01.bin`, `C64/chargen-901225-01.bin`). M1
plays without ROMs; ROM loading comes with the settings store (M2). A local `roms/`
directory in the repo is git-ignored for development.

## 5. UI

Layout: a **dense, dockable workspace** (foobar2000/IDE-like). Panels:

- **Browser**: HVSC tree (MUSICIANS / GAMES / DEMOS), with a filter box.
- **Search**: incremental search over title, author, released, path and STIL; a results
  table with sortable columns.
- **Playlist(s)**: tabs; drag and drop from the browser, search and file manager.
  Columns: title, author, subtune, length, chip, profile.
- **Now playing**: header info, STIL entry, subtune selector, seek bar. (Per-voice
  visuals come after v1, see §8.)
- **Profiles**: profile editor with A/B preview on the current tune.
- **Song lengths**: edit the lengths for the current tune and its subtunes.

### M1 player window (built 2026-09)

One window: 1100×720 at 100 % (never more than 90 % of the screen), at least 480×320.
ImGui's dark style with neutral greys. Panels dock inside the window only (no ImGui
multi-viewports), and every dock node keeps its proportions when the window is resized
(tested, not checked visually). View > Reset Layout restores the default below. The
theme, the default layout and the volume range are **[PROPOSED]**.

| Panel (default place) | Contents |
|---|---|
| Now Playing (top left) | Title, author, released, format ("PSID v2"), chips and clock as the header says, "Emulated as", subtune, elapsed time, MD5 (click to copy), path |
| Transport (bottom left) | Previous, play/pause, stop, next, subtune list, −10 s / +10 s, "go to" a time, seek progress, a large elapsed time. No seek bar until song lengths exist (M2) |
| Engine (top right) | reSIDfp / reSID toggle, sampling, then only what the engine supports: fast sampling and dither (reSID), filter, "6581 chip" and "8580 chip" presets (§2.4; Default, the SOASC chips, and Custom once edited), chip, clock, digi boost. A collapsed "Advanced" holds what the presets are made of: reSIDfp's two filter curves and combined waveforms per model, or reSID's 6581 and 8580 biases; changing one makes its chip Custom. "Reset to defaults". Sliders apply on release, the rest at once; settings for a chip the tune doesn't use are marked "(not used by this tune)", dimmed in the combos |
| Output (bottom right) | Device list with "System default" (refreshed when opened), volume −40..0 dB (no boost), mute. Switching devices keeps playing. Backend, rate and channels, and when the device runs at another rate, that miniaudio converts (and until when, §2.1) |
| Status bar | State, engine, sample rate (its tooltip: the device's rate when miniaudio converts), underruns, render load (only while playing or busy), last error (until clicked or a new tune loads) |

Keys **[PROPOSED]**:

| Key | Action |
|---|---|
| Space | Play / pause |
| Tab | Switch engine (the A/B toggle) |
| Left / Right | Previous / next subtune |
| Shift+Left / Shift+Right | Seek −10 s / +10 s; they repeat when held and add up |
| Esc | Stop |
| Cmd+O / Ctrl+O | Open |
| Cmd+Q / Ctrl+Q | Quit |

- The single keys take over from ImGui's keyboard navigation (Up/Down still navigate; Tab
  no longer moves the focus) and are ignored while text is typed. Without a tune only Tab
  works; Esc does nothing while a popup or drag is active, or when already stopped.
- **"Emulated as"** says what plays now and why, in one line: the engine and sampling,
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
- Tunes open from the command line (one file, `--subtune N`), by drag and drop, or with
  File > Open (SID tunes: sid, psid, rsid, mus, str; it starts in the last folder used this
  session). Folders can't be opened yet.
- Times show as m:ss, with minutes not rolling into hours ("75:03", as in
  `Songlengths.md5`); "go to" also takes plain seconds and h:mm:ss, with up to three
  decimals.
- The audio device and a command-line tune start after the first frame, so the window
  doesn't wait for them. Engine settings last for the session only until the settings
  store (M2).

### 5.1 Rendering and power use

- **The player UI renders only when something changes** (input, a playback state change,
  the position display updating once per second, a file-system event). When idle, the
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
| Paused | 0.45 % until the device stops, then 0.1 % (both Debug); 0.0 % in Release after the stop | The audio device stops after 5 s (§2.1); 0.5–1.5 context switches a second |
| Playing (reSIDfp resample, 48 kHz) | 15–16 % of one core in two runs, 5–6 % in another | Almost all on the render thread; the UI thread 0.3 %, at 1 frame a second |
| Playing, minimised | render thread only | 0 frames drawn |

- Rendering at 20× real time predicts ~5 % while playing, which the 5–6 % run matches.
  Why the other runs showed about 3× that is unknown; reduced clock speed at light load
  is a guess, not verified.
- **Frames**: 3 after each input; every 50 ms for up to 1 s while hovering (for ImGui's
  tooltips); about 30 a second while a mouse button is held; once a second while playing,
  just after the second turns; every 100 ms while the player is busy. Without vsync,
  frames are capped at the display's rate. No animations exist yet, so the animation-rate
  setting isn't built.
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
  80–90 ms (up to 285 ms cold), and a command-line tune is audible ~400 ms after launch.
- Windows: SDL raises the timer resolution to 1 ms for the whole process by default,
  which keeps the render thread's short sleeps short but may cost idle power (not
  measured).

### 5.2 Playback controls (v1)

- Play / pause / stop / next / previous (tune and subtune).
- Modes: **play single** (stop after the current tune), **normal** (advance through the
  playlist), **repeat** (one / all), **shuffle**, and the **play forever** toggle (§4.3).
- Volume and mute.
- Position and length display, and a seek bar (seeking = fast-forward emulation).

### 5.3 Tune info viewer (v1)

A panel that shows everything known about the **selected** tune, whether it's playing or
not (it follows the selection in the browser, search or playlist):

- Header: format (PSID/RSID + version), title, author, released, load/init/play addresses,
  data size, subtunes and start subtune, speed (VBI/CIA) per subtune, clock, chip
  model(s), extra SID addresses, BASIC flag.
- HVSC: path, song lengths per subtune (and whether each comes from HVSC or the user
  overlay), STIL entry (comments, covers, subtune names), BUGlist entry.
- Player routine (§5.4).
- The resolved SID profile and why it was chosen (override / assignment / auto).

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
- *Future:* play count, rating and "last played", stored in user data.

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

- M1 draws them with ImGui's built-in rasterizer and 1.92's dynamic font sizes; FreeType
  (§2) is postponed **[PROPOSED]**. They're crisp at 2× pixel density and legible at 1×
  (checked on macOS). ImGui top-aligns text, so different sizes on one row don't share a
  baseline.
- **C64 Pro Mono** (Style) stays out of the repo. It's the right font for **PETSCII
  content** (e.g. a future PETSCII view of tune data or STIL art), loaded from the user's
  VICE/ROM directory when present. Its licence (in the font and at style64.org) allows
  bundling it only unmodified, under its original filename, in software that's free to end
  users, and isn't open source; so it can't be subsetted or embedded like the UI fonts.

### 5.6 Adding tunes (v1)

- From the HVSC browser or search results → add to playlist, or play now.
- From disk: file dialog → add to playlist, or drag and drop from the OS file manager.
  Folders are added recursively.

## 6. Milestones (proposed)

1. **Skeleton** (**built**, 2026-09): CMake, SDL3 + ImGui window, libsidplayfp plays a
   file from the command line/drag and drop, audio via miniaudio. Both engines (reSIDfp
   and classic reSID) with an A/B switch to pick the default. Remaining: pick the default
   engine by listening to the A/B set in `out/ab/` (§2.4). **[OPEN]**
2. **HVSC library**: scan, index, browser, song lengths, STIL, search.
3. **Playlists**: model, UI, persistence, auto-advance.
4. **Profiles**: profile editor, chip auto-detection, per-tune and per-entry assignments.
5. **User song lengths**: overlay, editor.
6. **Polish**: theme, platform integration, packaging (DMG, zip/installer, AppImage).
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
- is selected with the global **output switch** ("Emulation" / "Ultimate at <address>"),
  not through profiles. Profiles can later hold optional Ultimate settings (UltiSID
  filter profile, SID socket/chip selection) that are used only when the output is an
  Ultimate.

Which API the installed firmware supports must be verified before building on it.

## 8. Future features (not in v1)

- **Per-voice visuals**: scopes and meters for each voice, and a register view. Built on
  core/sidstate.
- **Multi-SID / stereo**: per-chip settings and stereo placement for 2SID/3SID (they
  already play with shared settings, §2.4).
- **Export to WAV/FLAC**: render tunes or whole playlists to files.
- **HVSC download and update**: fetch HVSC and apply `#NN` update packages in the app.
- **Chip heuristic** for tunes whose header says unknown/either (§4.2).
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

## 9. Far-future features (sparsely defined)

- **Other formats than SID, especially `.prg`**: playing a `.prg` needs a full C64
  (VIC, CIAs, KERNAL/BASIC ROMs, sometimes a drive), not just a SID player.
  - Easiest path: on the **Ultimate output** a `.prg` just runs on the real machine
    (the Ultimate can load and run programs directly).
  - Emulated path: embed a full C64 emulator core (candidates to evaluate later, with
    licence and size in mind), capture its SID output, and ideally show its screen.
  - Other music formats (e.g. MUS, or tracker/module formats) would be decided case by case.
- **Export a playlist to a directory**: copy the tunes (SID/PRG files) into a folder
  with a sensible layout and names, plus the playlist itself (JSON + `.m3u`) and a
  `Songlengths.md5` subset, so the folder is self-contained.
- **Convert on export for real hardware**:
  - SID → **`.prg`** with a player/relocator (the approach PSID64 uses: relocate the tune
    and add a small driver and info screen).
  - Pack several tunes into **disk images** (`.d64` / `.d71` / `.d81`) with a menu
    program. A tool to evaluate: **SidPirat** (https://csdb.dk/release/?id=251850):
    licence, command-line use, and whether to call it or reuse its approach (not checked
    yet).
  - Pack a playlist into an **EasyFlash 3 cartridge** (`.crt`) with a launcher menu.
  - Details to be defined; RSID tunes, and tunes that collide with the driver's memory,
    need special handling.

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
- **Audio**: miniaudio instead of SDL audio (the user's bad experience with SDL2/SDL3
  audio).
- **No plugins**: see §2.3.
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
  would change saved settings silently on a recalibration (to revisit with the settings
  store, M2).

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
  distance; a possible later optimisation), and reSID's fast sampling (reSID only, and it
  leaves slightly different filter state).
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

## Open questions

The review list after M1: every **[OPEN]** item, and the **[PROPOSED]** decisions most
worth a look. Each names the section with the details.

**Engines and sound**

- Default engine: listen to `out/ab/` (blind copies in `blind/`, answers in `KEY.txt`) and
  pick (§2.4, §6). **[OPEN]**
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
- Power-on delay fixed per tune from its MD5 (§3, §10). **[PROPOSED]**
- Engine switch costs: 10 ms crossfade, 100 ms lead, and a fast-forward from the subtune's
  start, so a switch late in a tune is heard seconds later (§3). **[PROPOSED]**
- Seeks re-emulate from the subtune's start (60 s ≈ 3 s with reSIDfp); fast-forward the
  playing session for forward seeks later? (§3, §10). **[PROPOSED]**
- Render thread priority raised on macOS and Windows, default on Linux (§3). **[PROPOSED]**
- Tune files capped at 4 MB; header strings read as Latin-1 (§3). **[PROPOSED]**
- The stream at the device's own rate (8–192 kHz, else 48 kHz converted), and a rate
  change put off to the next transition while a tune plays (§2.1). **[PROPOSED]**

**Build, size and platforms**

- Size budget per architecture or per shipped file: the universal macOS binary is 5.50 MB
  (§2.5). **[OPEN]**
- SDL's dynamic API table: keep it (users can swap in a newer SDL) or turn it off
  (~0.6 MB per architecture) (§2.5). **[OPEN]**
- Linux floor: glibc 2.29+ and GLIBCXX_3.4.26 rule out Debian 10 and RHEL 8. Accept that as
  "distros from ~2020", or build on an older base (§2.2)? **[OPEN]**
- macOS CI needs GitLab Premium (the group is on Free): Premium, a self-hosted runner on a
  Mac, or keep checking macOS builds locally (§2.2). **[OPEN]**
- MinGW as a shipping Windows toolchain: runtime DLLs next to the exe, or `-static`
  (+1.06 MB, over budget) (§2.2). **[OPEN]**
- Windows has only run under wine (MinGW); the first MSVC build and real Windows run come
  with the CI `windows` job (§2.2).
- MSVC runtime linked statically (`/MT`), not built yet (§2.2, §10). **[PROPOSED]**
- Toolchain minimums: GCC 10, Clang with libstdc++ 10 or libc++, MSVC 19.29, AppleClang
  from Xcode 13 (§2.2). **[PROPOSED]**
- Pin check: configure stops when a `lib/` clone isn't at its pin; should it only warn by
  default (§2.2)? **[PROPOSED]**
- CI layout: hosted runners, one job per platform, CMake 4.0.3, clone caches (§2.2).
  **[PROPOSED]**
- Set `FLIPSID_TEST_REALTIME=0` in the CI jobs? Hosted runners are shared, and the one
  unexplained test failure under load was probably a real-time check (§2.2). **[OPEN]**
- Licence: `COPYING` and SPDX lines are in; which copyright holder to name, and the
  third-party notices file with packaging (§2). **[OPEN]**
- macOS bundle id `com.dahliazone.flipsid` (§2.2). **[PROPOSED]**

**UI**

- Settings directory named `flipSID`, and the log's format and launch-time rotation
  (§4.5). **[PROPOSED]**
- The M1 window: ImGui's dark style with neutral greys, the default panel layout, and
  volume −40..0 dB with no boost (§5). **[PROPOSED]**
- Stop means paused at the subtune's start with the ring filled; next/previous at the
  first or last subtune do nothing (§3). **[PROPOSED]**
- With no audio device the player stays busy and shows "Playing 0:00"; show "no output"
  instead (§3). **[OPEN]**
- The M1 keys (Space, Tab for A/B, arrows, Shift+arrows, Esc) over ImGui's keyboard
  navigation (§5). **[PROPOSED]**
- The audio device stops 5 s after playback stops (§2.1). **[PROPOSED]**
- The display may sleep while flipSID is open (§5.1). **[PROPOSED]**
- The macOS display-link pause reads a private SDL field: keep it, drop it, or get a fix
  into SDL (§5.1). **[PROPOSED]**
- Font sizes, and FreeType postponed while M1 uses ImGui's built-in rasterizer (§2,
  §5.5). **[PROPOSED]**
- Fallback font for non-Latin text, e.g. Cyrillic or Japanese in STIL (§5.5). **[OPEN]**

**Process**

- Ultimate API: check which one the installed firmware supports (REST vs. port 64) before
  §7.1. **[OPEN]**
- Upstream bug reports: the seven in §2.4 (reSID, libresidfp, libsidplayfp, SDL) are worth
  reporting; who files them, and when? **[OPEN]**
- Tests still missing: the app's mapping of UI commands to the player (`applyCommands`)
  and the player's full-command-queue path (§3). Track them as tasks? **[OPEN]**
- Not yet checked by hand: the fix for the position display freezing, in a long app
  session (§5.1); the dock proportions on screen (§5); the open dialog's OK path (§2.4); a
  real mouse drag and drop; Wayland; DPI on X11 and Windows; and how soon an engine switch
  is heard in a Release build (§3). **[OPEN]**
- GitLab mirrors: SDL3's `main` branch still points at a 2025-06 commit (checked with
  `git ls-remote`), and the old ocornut-imgui snapshot repo's `master` was left as it was
  too, because the user's verso-based projects pull those branches unpinned. Update them?
  This concerns those projects more than flipSID, which pins tags. **[OPEN]**
- Member naming until a `.clang-format` lands: a trailing `_` in our own code, while code
  ported from libsidplayfp keeps its `m_` (CLAUDE.md, "Code"). **[PROPOSED]**
