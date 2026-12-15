> [!WARNING]
> **This is an unofficial copy of flipSID, not the official project in any way.**
> It is not made, endorsed or supported by flipSID's author (codise) or Alumni.
> The official flipSID is **<https://gitlab.com/dahliazone/c64/flipsid>**; downloads are
> at **<https://flipsid.thealumni.fi/>**. Report bugs and ideas there, not here.
>
> This copy exists only to offer one change to flipSID's author: the branch
> [`residfp-grue`](https://github.com/grue74/flipsid/tree/residfp-grue), which adds a
> fourth emulation engine, reSIDfp-grue
> ([github.com/grue74/residfp-grue](https://github.com/grue74/residfp-grue): reSIDfp with
> a 6581 filter model fitted to real chips). `main` here is an unchanged copy of the
> official `main` at the time of the offer. Nothing from this copy is released or
> supported. To take the change, the author:
>
> 1. mirrors `https://github.com/grue74/residfp-grue.git` to
>    `gitlab.com/dahliazone/pc/extlib/residfp-grue` (the branch's fetch scripts pin
>    commit `248c9f6` from there), then
> 2. `git fetch https://github.com/grue74/flipsid.git residfp-grue`, reviews it and runs
>    CI. Built and tested on Windows (MSVC) only; GCC, Clang and macOS are untested.

# flipSID by [Alumni](https://thealumni.fi/)

A small, fast, cross-platform (Windows, macOS, Linux) native player for Commodore 64 SID
music, written in C++20. It plays through emulation (reSIDfp, reSID, resid-fp) and
through real SID chips: Ultimate devices over the network and HardSID USB devices (the
4U, tested; the UPlay and the Uno, untested).

**Download** for Windows, macOS and Linux: **<https://flipsid.thealumni.fi/>**

[What's new](CHANGELOG.md) · [Report a bug or idea](https://gitlab.com/dahliazone/c64/flipsid/-/work_items)

![flipSID playing Rob Hubbard's Commando from the ZOO 2026 games playlist: the Browser on Rob Hubbard's tunes, the playlist, and Tune Info with the song lengths and STIL comment](docs/images/flipsid-screenshot.png)

Human-designed, agent-built, human-tested.

## Features

**Playback**

- Three emulation engines, switchable per tune: **reSIDfp** (the default), classic
  **reSID 1.0**, and Antti Lankila's original **resid-fp** with the community's measured
  filter curve presets.
- Real SID chips: **Ultimate** devices (1541 Ultimate-II+, Ultimate 64) over the network,
  and **HardSID USB** devices (the 4U; the UPlay and the Uno untested), with a socket per
  SID for 2SID tunes and mixed chip models, and several units at once.
- **Named SIDs**: give each chip a name and notes, choose the SIDs a tune, subtune or
  playlist entry plays on, and keep spare chips in the SID Chips window.
- Song ends from the song lengths, with silence detection and a play forever mode; seeking,
  subtunes, and a subtune from the file name (`Commando.3.sid`).
- **Fade-outs**: tunes fade out over their last few seconds. Changing the tune or pressing
  Stop fades out quickly too.
- **Software-controlled mixer** (Behringer X Air, tried on an XR18): its channel's fader
  fades with the tunes, so real SIDs fade out too. The row shows the fader in dB, with a
  mute and manual control.
- Graphs of the filter curves, to compare chips and presets.

**Library**

- Browses and searches the **High Voltage SID Collection**: title, author, released, path,
  STIL and the BUGlist, with filters and sortable columns, and subtunes with their STIL
  names, covers and artists.
- **Downloads HVSC** for you on the first start, and updates it to a new release in
  place, keeping your own folders beside it. An optional weekly check says when a new
  release is out; nothing is downloaded without a click.
- Song lengths from `Songlengths.md5`, with your own lengths on top.
- Works without HVSC too, or with only `Songlengths.md5` and `STIL.txt`: open or drop any
  `.sid` file.

**Profiles and playlists**

- **SID profiles**: one complete sound each (engine, chip model, filter and more). A tune
  gets its profile from its chip, and you can override the chip or the profile per tune or
  per playlist entry.
- Several **playlists** in tabs, with drag and drop, play modes (repeat, shuffle), a
  filter, colour markers, **Liked Songs**, and M3U and JSON import and export. Each
  playlist remembers where listening stopped.
- **Stock playlists** to start with: nine of HVSC tunes, from the Epic C64 SID Collection
  to ZOO 2026's 2SID picks.
- Tunes are identified by their HVSC MD5, so playlists survive a moved or updated
  collection.

**Interface**

- A dense, dockable workspace: Browser, Search, Playlist, Tune Info, Engine and Output.
- Themes with an editor, and your own banner image.
- Fast, smooth GPU rendering of the UI using OpenGL.
- Renders only when something changes, with no busy loops, to keep power use low.

## Support

flipSID's development was kindly supported by [Finer Things Software](http://finerthings.software/).
To support flipSID, try out their products.

## Special thanks

flipSID is built on the shoulders of giants: more than thirty years of SID emulation
work, begun in the early 1990s and carried on ever since by the people behind the
emulators, the players, the collection and the hardware that plays real chips today.
Thank you.

**How it started**

- **Tero "Terwiz" Tervala**, for inspiring this project in the first place.

**Artwork**

- The **Alumni logo**, the Alumni theme's banner (`assets/themes/alumni/alumni-logo.png`),
  is Copyright Tero "Terwiz" Tervala and is used with permission.

**Testing and ideas**

- **Grue**, **Zamdee** and **Ziili**, for testing flipSID and for their feedback and
  suggestions.

**The music**

- The **High Voltage SID Collection** crew, past and present, for collecting,
  correcting and documenting more than 60,000 tunes, with their song lengths and STIL.
- **Stone Oakvalley**, for SOASC: recordings of the collection from real chips, which
  flipSID's emulation was compared against.

**SID emulation**

- **Dag Lem**, for reSID.
- **Antti Lankila** (Alankila), for resid-fp, the original engine of sidplayfp: the
  distortion model, the combined waveforms and the filter curve presets.
- **Leandro Nini**, for reSIDfp and libsidplayfp.
- **Simon White** and **Michael Schwendt**, for libsidplay2 and the libsidplay it grew
  from.
- **Ken Händel**, for JSIDPlay2.
- The **VICE** team, whose C64 emulation libsidplayfp builds on: **Jouko Valta** and
  **Teemu Rantanen**, who began it as X64, **Ettore Perazzoli**, **André Fachat**,
  **Andreas Boose**, **Hannu Nuotio**, **Daniel Kahlin**, **Marco van den Heuvel**,
  **Groepaz** and [many more](https://vice-emu.sourceforge.io/vice_19.html).
- **Antti Lankila**, **Grue**, **KruLLo**, **Lord Nightmare**, **Nata**, **Trurl** and
  **ZrX**, who measured the filter curves of their own SID chips; flipSID's chip presets
  carry their names.
- **Jens-Christian Huus**, for DeepSID: inspiration, and ideas for the filter.

**Real SID hardware**

- **Grue**, for important background information and feedback, and for lending the
  HardSID 4U that flipSID's driver was developed and tested on.
- **Gideon Zweijtzer**, for the Ultimate cartridges and the Ultimate 64, and everyone
  who contributes to their firmware.
- **Sandor Téli**, for the HardSID client library, and **Ken Händel**, for its Java and
  JavaScript ports in [JSIDPlay2](https://sourceforge.net/projects/jsidplay2/). The
  HardSID 4U has no published protocol; flipSID's driver is its own code, but what it
  knows about the wire protocol was learnt from their work.
- **pjthulin**, for [hardsid4u](https://github.com/pjthulin/hardsid4u): the protocol
  written down, with USB captures of a real unit.
- **Bob Yannes** and the MOS Technology team, for the SID itself.

**Libraries**

- **Sam Lantinga**, **Ryan C. Gordon** and the SDL contributors, for SDL.
- **Omar Cornut**, for Dear ImGui, and **Evan Pezent**, for ImPlot.
- **David Reid**, for miniaudio.
- **YaoYuan**, for yyjson; **Jan Kokemüller**, for libebur128; the **libusb** project.
- **Tim Kientzle** and the libarchive contributors, for libarchive; **Lasse Collin**, for
  XZ Utils' liblzma.
- **David Turner**, **Robert Wilhelm**, **Werner Lemberg** and the FreeType contributors,
  for FreeType.
- **Viktor Kirilov**, for doctest, and **Björn Fahller**, for trompeloeil.
- **Rasmus Andersson**, for the Inter typeface, and **JetBrains**, for JetBrains Mono.

## Tech

- **C++20**, CMake with presets, Ninja. Runs on Windows 10, macOS 11 (universal binary)
  and Linux distributions from about 2020 on.
- **SDL3** for the window, input and dialogs; **Dear ImGui** (docking) and **ImPlot** on
  OpenGL 3.3, with **FreeType** rasterizing the fonts (hinted, so text is crisp on 100 %
  displays too).
- **libsidplayfp 3.x** for the C64 and reSIDfp, with classic reSID and the original
  resid-fp through flipSID's own SID builders.
- **miniaudio** for audio output.
- HardSID 4U: flipSID's own driver, on IOKit (macOS) and **libusb** (Linux, Windows).
  Ultimate devices: their REST API, with flipSID's own HTTP client.
- **yyjson** for settings, profiles and playlists; **libarchive** and **liblzma** for
  unpacking HVSC releases.
- Tests with **doctest** and **trompeloeil**.
- Every library is a pinned clone built from source into one binary of about 5 MB (the
  target, excluding HVSC). No system packages and no plugins.

## HardSID USB support and setup

| Model | Windows | macOS | Linux |
|---|---|---|---|
| HardSID 4U | Supported, tested | Supported, tested | Supported, tested |
| HardSID UPlay, Uno | Supported, untested | Supported, untested | Supported, untested |

The 4U is the unit flipSID is developed and tested with. The UPlay and the Uno are built
from the reference code alone and nobody has played one with flipSID yet: reports are
welcome.

flipSID drives the HardSID USB units (4U, UPlay, Uno) itself, with no vendor driver. When
the system refuses to open one, the unit's row in the Output panel says so, and its **Fix...**
button opens these steps in the app (also **Help > HardSID USB Help...**), each command
with a Copy button.

- **macOS**: nothing to set up.
- **Linux**: a udev rule gives the logged-in user the unit. Run these one at a time, then
  press Test on the HardSID's row; if it's still refused, replug the unit. The release
  package has the rule as `70-hardsid.rules` too.

  ```sh
  echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="6581", ATTR{idProduct}=="858[0-2]", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/70-hardsid.rules
  sudo udevadm control --reload-rules
  sudo udevadm trigger --subsystem-match=usb --attr-match=idVendor=6581
  ```

  The same on Arch, Debian, Ubuntu, Fedora and openSUSE (systemd's udev and logind).
  Without systemd-logind (Alpine, Void), write `MODE="0666"` in place of `TAG+="uaccess"`:
  every user may then open the unit (not tested).
- **Audio drops out, the HardSID slows down**: the 4U reserves part of its USB bus as
  soon as it's plugged in, and another USB device that streams on the same USB controller
  (a second HardSID, a sound card, headset, microphone or webcam) may then not get enough
  bandwidth. On Windows the second of the two to start is refused instead. flipSID says so
  on the status bar. Plug that device or the HardSID into a port on another controller
  (back ports instead of front ones, for example), or that device into a USB 2.0 hub. Two
  HardSIDs: each on its own controller, or each behind its own USB 2.0 hub. Or, to listen
  to the HardSID only, turn off **Play through this computer** in the Output panel: then
  no sound card is used.
- **Windows**: the unit needs the WinUSB driver. Uninstall the vendor driver in Device
  Manager ("Delete the driver software" ticked) and restart, then bind WinUSB to the
  HardSID with [Zadig](https://zadig.akeo.ie), once for each model.

## Building a release

Fetch the pinned libraries once (`lib/fetch_externals.sh`, or `lib\fetch_externals.cmd`
on Windows; over HTTPS, no account needed, or `--ssh` for SSH), then run the release
script for your platform:

```sh
scripts/release.sh          # macOS, Linux, and Windows from Git Bash or MSYS2
scripts\release.ps1         # Windows PowerShell 5.1 or PowerShell 7
```

Both take the same options: `--clean` (an empty build directory first), `--skip-tests`
and `--allow-dirty` (package uncommitted changes, for a test package). On Windows they
set up the Visual Studio environment themselves (the "Desktop development with C++"
workload). They configure, build and test the platform's release preset, then package it
with `cmake/package_release.cmake` into `build/dist/`:

| Platform | Preset | Package |
|---|---|---|
| Windows | `windows-release` | `flipSID-<version>-windows-x64.zip` |
| macOS | `release-universal` | `flipSID-<version>-macos-universal.zip` |
| Linux | `release` | `flipSID-<version>-linux-<arch>.zip` |

**The Linux package for others** comes from `scripts/release-linux.sh` (the same options),
not from `release.sh` on a desktop distribution: that links against the host's glibc and
libstdc++, which on a rolling distribution are newer than most users have. It runs
`release.sh` in a Podman (or Docker) container on Ubuntu 20.04 with GCC 13, libstdc++ and
libgcc linked statically, so the app needs glibc 2.30 or newer: Ubuntu 20.04, Debian 11
and anything since. It builds a clone of HEAD (commit first) and puts the zips in
`build/dist-linux/`.

The names carry the version only, from any commit; README.txt in the package says which
commit it was built from. Beside each zip is a `.sha256` file. The zip holds one folder with the app (with
`themes/` beside it, or inside `flipSID.app`), `README.txt` (from
[`assets/dist/README.txt.in`](assets/dist/README.txt.in)), `CHANGELOG.txt` (from
[`CHANGELOG.md`](CHANGELOG.md)), `COPYING.txt`, `licenses/`
(the shipped libraries' and fonts' licenses, with an index). `-DPREVIEW=ON` to the
packaging script opens README.txt with a "private preview" notice, for a test build
sent to a few people.

The source goes beside the packages as `flipSID-<version>-source.zip` (the same for every
platform): the repository at the commit with every `lib/` clone at its pin, so it builds
offline as it is, without `fetch_externals`. About 44 MB, most of it SDL3.

Beside each zip, `-symbols.zip` is the full package again with the app's debug symbols
beside the app (`flipSID.app.dSYM`, `flipsid.pdb` or `flipsid.debug`), with its own
`.sha256`: unzipped, it runs and debugs the release by itself. Keep it with the release
to read crash reports from it, and don't hand it out.

A tree with uncommitted changes to tracked files is refused, since the source zip has to
be the build's own. The Windows, macOS and Linux packages have been built and tried; signing,
installers and the CI's use of the script are still to do (DESIGN §2.2, "Release
packages").

## Bugs and ideas

Report bugs and suggest features in the [GitLab issues](https://gitlab.com/dahliazone/c64/flipsid/-/work_items)
(Help > Report a Bug or Idea… in the app). For a bug, the log helps: Help > Open Log
Folder has this run's `flipsid.log` and the one before's `flipsid.log.1`.

## Documents and license

- What changed in each release: [`CHANGELOG.md`](CHANGELOG.md).
- Design, scope and decisions: [`docs/DESIGN.md`](docs/DESIGN.md).
- HardSID USB support (the 4U): [`docs/hardsid-usb.md`](docs/hardsid-usb.md).
- Copyright (C) 2026 Max A. Vilkki a.k.a. codise. License: GPL-2.0-or-later, see [`COPYING`](COPYING).
