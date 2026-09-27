# flipSID — Design (draft)

Status: **draft**. Items marked **[OPEN]** are undecided; items marked
**[PROPOSED]** are defaults awaiting confirmation. See [Open questions](#open-questions).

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
| UI | Dear ImGui (docking branch), custom theme, FreeType fonts | Redraw only on events or while playing visuals |
| Fonts | **Inter** 4.1 (UI text; SemiBold for headings) + **JetBrains Mono** 2.304 (addresses, MD5s, registers), both SIL OFL 1.1 | Latin subsets, ~110 KB in total, embedded in the binary (§5.5) |
| Emulation | libsidplayfp **3.x** + **libresidfp** (reSIDfp, a separate library since libsidplayfp 3.0) + **classic reSID 1.0** via our own builder | See §2.4. GPL-2.0-or-later ⇒ the app is GPL |
| License | **GPL-2.0-or-later** | Same as libsidplayfp; "or later" lets anyone use it under GPL-3 as well |
| Loudness analysis | **libebur128** (MIT), vendored | EBU R128 integrated loudness + true peak, for auto-normalize and recording level checks |
| Hardware SID | Later, but designed for from the start: **1541 Ultimate-II+ and Ultimate 64 / C64 Ultimate** only | See §7 |
| Settings / profiles / playlists | **JSON** via **yyjson**, wrapped in thin C++ helpers | Human-readable, diffable, versioned schemas |
| Player-routine detection | SIDId, with a **bundled** `sidid.cfg` | The user can point to a newer file |
| Minimum OS | **Windows 10, macOS 11 (universal: Intel + Apple Silicon), Linux distros from ~2020** (X11 and Wayland) | |
| Library index cache | **Own binary cache**, rebuilt when HVSC changes; search runs in memory | |

Target size: **under 5 MB** per platform, excluding HVSC.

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
- Presets: `debug`, `release`, `release-universal` (macOS arm64 + x86_64), and
  `windows-debug` / `windows-release` (MSVC + Ninja from a developer prompt). CMake 3.25+.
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
  which finds HVSC via `$FLIPSID_HVSC_DIR` or a `C64Music/` above the source dir and is
  reported as **Skipped** when it's missing. Engine tests use a tiny hand-made PSID built
  in memory.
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
- Packaging via CPack: DMG (macOS), zip/installer (Windows), AppImage/tarball (Linux).

### 2.5 Binary size

Measured 2026-09 with the placeholder app (all libraries linked, little of them used):

| Build | Size |
|---|---|
| macOS arm64 Release, stripped | 1.99 MB |
| macOS universal (arm64 + x86_64) | 4.22 MB |
| Linux aarch64 Release, GCC 10, stripped | 2.9 MB |

- SDL is the biggest part (about 1.2 MB per architecture on macOS): its **dynamic API
  table** references every SDL function, so the linker can't drop any of them. Turning
  the table off needs a change to `SDL_dynapi.h` (or an internal define), which saved about
  0.6 MB in a test, at the cost of users no longer being able to swap in a newer SDL at
  run time. **[OPEN]**
- ImGui adds about 450 KB, miniaudio 77 KB, libsidplayfp + libresidfp about 175 KB once
  the player uses them.
- A universal macOS binary carries two architectures, so it will likely pass 5 MB.
  Whether the budget counts per architecture or per shipped file is **[OPEN]**.

### 2.3 Modularity

- **No dynamic plugins.** They save well under 1 MB on disk and essentially no RAM
  (unused code isn't loaded into memory until it runs). They'd cost a stable C interface,
  ImGui context sharing across DLLs, shared libsidplayfp/SDL, and signing and packaging per
  platform. GPL applies to plugins anyway.
- Every feature is a **static library with a narrow interface** (core, library, sidstate,
  output, ultimate, recording, visuals, ui). This keeps boundaries clean without a
  plugin interface.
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
  for `play(5000)`), and `getBufSize()` isn't a hard upper bound. `initMixer()` has to be
  called again after every `load()` or `config()`.
- The first `config()` builds the 6581 filter tables (about 130 ms in Release), once per
  process. reSIDfp renders a 6581 tune at about 20× real time on an Apple M2 (8580: 25×).
- libresidfp builds its filter tables on several threads and shares a dither counter
  between them without a lock, so output differs by up to about 10 LSB between runs
  (upstream bug, found 2026-09; worth reporting). Tests use thresholds, not exact samples.
- On macOS, `SidTune` must be given `separatorIsSlash = true`, or it treats `:` as the path
  separator (a classic Mac OS leftover).
- JSIDPlay2's own reSIDfp is Antti Lankila's original model with presets such as
  `FilterAlankila6581R4AR_3789`. libsidplayfp's reSIDfp has since moved to a newer model
  (Leandro Nini), so those presets can't be copied over as numbers.

Plan:

- Base on **libsidplayfp 3.x** for the newest reSIDfp (6581/8580 filters, combined
  waveforms, `dacLeakage`, `offset6581`, …).
- Add a **classic reSID 1.0 engine** through our own `sidbuilder` (vendored reSID 1.0 plus
  the builder from libsidplayfp 2.16), to get the JSIDPlay2/DeepSID sound.
- Sampling option **interpolate** (no sinc) vs. **resample**, and optional **triangular
  dither**.
- An 8580 "Light / Average / Dark" option for reSID (a linear filter at 13400 / 12500 /
  11700 Hz).
- Multi-SID stereo defaults like JSIDPlay2's (§8).
- The default engine gets picked after A/B listening in milestone 1. **[OPEN]**

## 3. Architecture

```
┌──────────────────────────── UI (ImGui) ────────────────────────────┐
│ Browser │ Search │ Playlist │ Now Playing │ Profiles │ Song lengths │
└──────────────┬───────────────────────────────────────────┬────────┘
               │ commands / state snapshots                │
┌──────────────▼──────────┐   ┌────────────────────────────▼────────┐
│ Player (audio thread)   │   │ Library                             │
│  libsidplayfp engine    │   │  HVSC index, STIL, Songlengths      │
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

- **core/sidstate**: the per-voice SID state (oscillator, envelope, registers) that feeds
  visuals. It's fed by the player's SID writes, whatever the output.
- **core/player**: owns the libsidplayfp `sidplayfp` instance on an audio thread. It renders
  into a ring buffer that the miniaudio device callback reads from. It handles play, pause, stop,
  next/previous subtune, seek (fast-forward emulation) and end-of-song by song length
  (with an optional fade-out). The UI talks to it through a lock-free command queue.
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
- **ui/**: ImGui panels and theme.
- **core/output**: the output target: emulated audio (libsidplayfp + audio library), or a
  hardware device (Ultimate over the network, §7.1).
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
| Chip | Chip revision preset (6581R2, R3, R4, R4AR, 8580R5 …) | | Named presets over the filter parameters |
| Filter | Filter on/off | ✅ | |
| Filter | reSIDfp 6581 filter curve | ✅ | "Filter character" slider |
| Filter | reSIDfp 6581 filter range | | Depends on the libsidplayfp version |
| Filter | reSIDfp 8580 filter curve | ✅ | |
| Filter | reSID filter bias (mV) | | Classic reSID only |
| Filter | reSID 8580 Light / Average / Dark | | Classic reSID only |
| Filter | reSIDfp DAC leakage, 6581 offset, DC-blocker resistance, old 6581 caps | | libsidplayfp 3.x |
| Waveforms | Combined waveform strength (average / weak / strong) | | reSIDfp |
| Digis | 8580 digi boost | ✅ | |
| Machine | Clock: PAL / NTSC / old NTSC / Drean / PAL-M + force | ✅ PAL/NTSC | |
| Machine | CIA model (6526 / 8521 / 6526W4485) | | Affects some CIA-timed tunes |
| Machine | Power-on delay | | Affects some RSID tunes |
| Sampling | Method: interpolate / resample-interpolate; fast sampling | ✅ | Affects brightness (§2.4) |
| Sampling | Triangular dither | | |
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

Per-user config directory via `SDL_GetPrefPath`: `settings`, `profiles`, `assignments`,
`songlengths.user.md5`, `playlists/`, and the index cache. The HVSC location is set
by the user.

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
- **C64 Pro Mono** (Style) stays out of the repo. It's the right font for **PETSCII
  content** (e.g. a future PETSCII view of tune data or STIL art), loaded from the user's
  VICE/ROM directory when present.

### 5.6 Adding tunes (v1)

- From the HVSC browser or search results → add to playlist, or play now.
- From disk: file dialog → add to playlist, or drag and drop from the OS file manager.
  Folders are added recursively.

## 6. Milestones (proposed)

1. **Skeleton**: CMake, SDL3 + ImGui window, libsidplayfp plays a file from the command
   line/drag and drop, audio via miniaudio. Both engines (reSIDfp and classic reSID) with
   an A/B switch to pick the default.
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
- **Multi-SID / stereo**: 2SID and 3SID tunes, with profile settings for each chip.
- **Export to WAV/FLAC**: render tunes or whole playlists to files.
- **HVSC download and update**: fetch HVSC and apply `#NN` update packages in the app.
- **Chip heuristic** for tunes whose header says unknown/either (§4.2).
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
    program.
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
  tests take ~15 s. Windows uses no cache (reportedly slower than cloning there).

## Open questions

- Ultimate API: check which one the installed firmware supports (REST vs. port 64) before
  §7.1.
- **Size budget**: SDL dynamic API table on or off, and per-architecture vs. per-file
  budget for the universal macOS binary (§2.5).
- **PETSCII font**: VICE ships Style's "C64 Pro Mono" TTF. Its license allows bundling
  it unmodified, under its original filename, but only in software that's free to end
  users, and it isn't an open-source license. Decision: keep it out of the repo; use it
  only for PETSCII content, loaded from the user's VICE/ROM directory (§5.5).
- **macOS CI**: GitLab's hosted macOS runners need Premium (the group is on Free), so the
  `macos` job can't run yet. Options: Premium, a self-hosted runner on a Mac, or keep
  checking macOS builds locally (§2.2).
- **Linux floor**: the GCC 10 build on Ubuntu 20.04 needs glibc 2.29+ and GLIBCXX_3.4.26,
  which rules out Debian 10 and RHEL 8. Accept that as what "distros from ~2020" means, or
  build on an older base (§2.2)?
