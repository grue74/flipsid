# reSID generated files

What reSID's `configure` would generate, for the classic reSID 1.0 that
`lib/cmake/resid/CMakeLists.txt` compiles from the pinned clone in `lib/resid`
(VICE's reSID, commit 3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4, the one libsidplayfp 2.16.1 bundles).

| File | Made from | Notes |
|---|---|---|
| `siddefs.h` | `siddefs.h.in` | Default configure values (inlining and branch hints on), except `NEW_8580_FILTER` = 0 (the classic filter; see the wrapper's CMakeLists.txt) and `HAVE_BUILTIN_EXPECT`, decided per compiler (MSVC has no `__builtin_expect`). One addition: it includes flipSID's `resid_rand.h`, reSID's own `rand()` (see that header) |

Not tracked: the eight waveform tables (`wave6581__ST.h` ...) that the reSID build makes
from the `.dat` samples with `samp2src.pl` (Perl). They're a plain byte-to-text
conversion, so the wrapper does it at configure time with CMake, into the build
directory. That keeps Perl out of the build and 250 KB of generated text out of the repo.

Source: `siddefs.h.in` with sha256 944f934cb87020f70811e7cb71de7a58968c09c86750046968f4c7c98b318d77.

Regenerate with `lib/cmake/resid/update_generated.sh [RESID_DIR]` whenever the reSID
pin in `lib/fetch_externals.sh` changes, and compare `libresid_a_SOURCES` in its
Makefile.am with the wrapper. Don't edit the generated file by hand.
