# flipSID

A small, fast, cross-platform (Windows, macOS, Linux) native player for Commodore 64 SID
music, written in C++20. It plays through emulation (reSIDfp, reSID, resid-fp) and
through real SID chips: Ultimate devices over the network and HardSID USB devices (the
4U today; the UPlay and the Uno are recognised but not played yet).

- Design, scope and decisions: [`docs/DESIGN.md`](docs/DESIGN.md).
- HardSID USB support (the 4U): [`docs/hardsid-usb.md`](docs/hardsid-usb.md).
- License: GPL-2.0-or-later, see [`COPYING`](COPYING).

## Special thanks

flipSID is built on the shoulders of giants: more than thirty years of SID emulation
work, begun in the early 1990s and carried on ever since by the people behind the
emulators, the players, the collection and the hardware that plays real chips today.
Thank you.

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
- **Viktor Kirilov**, for doctest, and **Björn Fahller**, for trompeloeil.
- **Rasmus Andersson**, for the Inter typeface, and **JetBrains**, for JetBrains Mono.
