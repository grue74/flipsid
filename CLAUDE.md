# flipSID

A small, fast, cross-platform (Windows, macOS, Linux) native C64 SID player in C++20.
`docs/DESIGN.md` is the source of truth for scope and decisions. Read the relevant
DESIGN section before starting a task.

## Stack (decided — don't swap without discussing)

- C++20, CMake (modern, target-based) + `CMakePresets.json`, Ninja.
- SDL3 (window, input, dialogs), Dear ImGui (docking branch) on **OpenGL 3.3**.
- ImPlot for graphs (the filter curves, #248), on that ImGui.
- libsidplayfp **3.x** (reSIDfp) + **classic reSID 1.0** and Antti Lankila's original
  **resid-fp** (libsidplayfp 0.1.1, patched copies) through our own sidbuilders.
- miniaudio for audio output/capture. **Not** SDL audio.
- HardSID USB output (the 4U today; UPlay and Uno are #304; DESIGN §7.3): IOKit directly on macOS, libusb 1.0.30 on Linux and
  Windows. Never libusb on macOS: its interface claim panics the kernel there.
- yyjson for JSON, libebur128 for loudness, libFLAC (recording), bundled `sidid.cfg`.
- libarchive 3.8.9 (7z reader only) with liblzma from xz 5.8.4, for unpacking HVSC's
  releases (DESIGN §8.1). HVSC is downloaded over plain HTTP with our own client.
- License: **GPL-2.0-or-later**.
- Minimum OS: Windows 10, macOS 11 (universal binary), Linux distros from ~2020.

## Lean and fast is a feature

- **Size budget: about 5 MB** per platform (excluding HVSC), a target, not a hard
  limit. Say what a change adds to the binary when it adds a dependency or a big feature.
- **New dependencies need a reason**, and are discussed first. Prefer single-file or
  small C/C++ libraries. Libraries are **pinned git clones** in `lib/<name>/`, fetched by
  `lib/fetch_externals.sh` / `.cmd` (keep both scripts in sync; HTTPS by default, `--ssh`
  and `--https` switch the scheme of every clone). The clones are
  git-ignored; the scripts and `lib/cmake/` are tracked. Repos come from the user's mirrors
  in `gitlab.com/dahliazone/pc/extlib`; if a library isn't mirrored or needs a newer
  version, clone it from upstream and tell the user to mirror it. Our build glue is one
  tracked wrapper `lib/cmake/<lib>/CMakeLists.txt` (plus any generated files). Never edit
  the clones under `lib/<name>/`. Builds work offline after one fetch. No system packages,
  no FetchContent.
- **No dynamic plugins, no feature flags** for now. Features are static libraries with
  narrow interfaces. Advanced features stay hidden in the UI until they're enabled or
  configured.
- **Power use**: the UI renders only when something changes (`SDL_WaitEvent`, no busy
  loops). Animation runs at a capped, configurable rate (lower on battery) and stops
  when hidden. Frame pacing is by vsync, so 50 Hz displays just work.
- **Audio thread rules**: no allocation, locks, I/O or logging in the audio callback or
  the render path. Talk to it through lock-free queues and ring buffers.
- The HVSC index is in memory with our own binary cache. Keep startup fast; do heavy
  work (scans, loudness analysis) on background threads.

## Code

- Match the surrounding code: its naming, comment density and idioms. Until a
  `.clang-format` lands, use 4-space indents, `PascalCase` types, `camelCase`
  functions and variables, `snake_case` file names, and `namespace flipsid`.
- Stick to the standard library that all three platforms ship at the minimum OS. On
  macOS 11, libc++ marks some C++17/20 parts unavailable: notably `std::from_chars` /
  `std::to_chars` for **floating point** (macOS 26+; the integer overloads are fine).
  Parse floats with `std::strtod` on a terminated string. Code tested on Windows only
  isn't done: build it on macOS (the `release-universal` preset) and Linux too.
- Modules live under `src/` as static libraries (core/player, core/library,
  core/songlengths, core/profiles, core/playlist, core/sidstate, core/output, core/sidout,
  hardsid, hvsc, ultimate,
  recording, visuals, ui, platform), plus `apps/flipsid`. Keep
  UI code out of core libraries.
- Tunes are identified by **HVSC MD5** (+ subtune), and paths are only hints.
  Persisted formats (settings, profiles, playlists) carry a `schema` version; playlists
  embed full profile parameters.
- The app must work **without HVSC**, and with only `Songlengths.md5` (optionally
  plus `STIL.txt`).
- Tests: write tests wherever it's feasible, with **doctest** (and **trompeloeil** for
  mocks). Parser and model code gets unit tests that don't need HVSC. Tests that use the
  local `C64Music/` are optional and skip when it's missing.

## Repository

- `C64Music/` is a local HVSC copy (#85). It's git-ignored: **never commit it**, never
  copy HVSC files into the repo (test fixtures are small, hand-made files).
- `roms/` holds the user's full VICE ROM set. It's git-ignored: never commit it. The C64
  ROMs are copyrighted, so the repository and the release packages have none (user
  decision, 2026-10-25, DESIGN §4.6): the user sets a ROM folder in Settings.
- Remote: `git@gitlab.com:dahliazone/c64/flipsid.git`, branch `main`.
- Commits: short imperative subject, a body explaining why when it isn't obvious.

## Documentation

- When a decision is made or changed, update `docs/DESIGN.md` in the same change. Mark
  undecided items **[OPEN]** and proposals awaiting confirmation **[PROPOSED]**. Keep
  the "Open questions" list and §10 (decisions and alternatives) current.
- Style: concise plain English, short paragraphs and bullets, tables for comparisons,
  concrete numbers (sizes, rates, versions) over adjectives. Mark findings that weren't
  verified as such.
- Comments in code explain *why*, not *what*.

## Project management (TimeOnTrack)

- MCP server `timeontrack`, team **`codise`** (Personal), project **flipSID (id 4)**,
  single milestone **"Rolling release" (id 10)**.
- Task titles are prefixed with the DESIGN milestone: `M1:` … `M7:`, or `F:` for
  future/far-future features. Priorities: p0 = the current milestone, p1 = v1 and near-term
  hardware needs, p2 = polish, p3 = future. Estimates are in hours, and
  dependencies go in `blocked_by`.
- When starting a task, set it to `doing`; when it's finished, set it to `done`
  (or `verifying` if it needs the user to test on hardware). New scope discovered during
  work becomes a new task with `scope_origin` `missed`, `change` or `creep`, and it goes
  into DESIGN.md too.
- Don't log time entries unless asked.
