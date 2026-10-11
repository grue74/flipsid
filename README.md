# flipSID

A small, fast, cross-platform (Windows, macOS, Linux) native player for Commodore 64 SID
music, written in C++20. It plays through emulation (reSIDfp, reSID, resid-fp) and
through real SID chips: Ultimate devices over the network and the HardSID 4U over USB.

- Design, scope and decisions: [`docs/DESIGN.md`](docs/DESIGN.md).
- HardSID 4U support: [`docs/hardsid-usb.md`](docs/hardsid-usb.md).
- License: GPL-2.0-or-later, see [`COPYING`](COPYING).

## Special thanks

The HardSID 4U has no published protocol. flipSID's driver is its own code, but what it
knows about the wire protocol was learnt from the work of others:

- **Sandor Téli**, for the HardSID client library, and **Ken Händel**, for its Java and
  JavaScript ports in [JSIDPlay2](https://sourceforge.net/projects/jsidplay2/).
- **pjthulin**, for [hardsid4u](https://github.com/pjthulin/hardsid4u): the protocol
  written down, with USB captures of a real unit.
