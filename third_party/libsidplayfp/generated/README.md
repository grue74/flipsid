# libsidplayfp generated files

What a libsidplayfp release tarball has on top of the git tree, for **libsidplayfp
3.1.1**. `third_party/libsidplayfp/CMakeLists.txt` compiles the pinned clone in
`lib/libsidplayfp` with these. Paths under `src/` mirror the source tree.

| File | Origin |
|---|---|
| `src/psiddrv.bin`, `src/sidtune/sidplayer1.bin`, `src/sidtune/sidplayer2.bin` | Copied from the tarball. 6502 code (PSID driver, Sidplayer for MUS files) that upstream assembles from the `.a65` sources with xa65, as hex byte lists |
| `src/sidplayfp/sidversion.h` | Made from `src/sidplayfp/sidversion.h.in` (version numbers) |
| `src/config.h` | **Hand-written** and portable (decisions listed at its top). The script only updates its version strings |
| `config.h.in` | Upstream's template, kept to spot new macros on the next update. Not compiled |

Source: libsidplayfp-3.1.1.tar.gz (sha256 12b79190593bf480b2d11481b5c2de62bac07f344437a66cd8d887329875c626).

Regenerate with `third_party/libsidplayfp/update_generated.sh VERSION [SOURCE_DIR]`
whenever the pin in `lib/fetch_externals.sh` changes, and compare Makefile.am's source
lists with the wrapper. Don't edit the generated files by hand.
