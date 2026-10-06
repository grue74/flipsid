# resid-fp generated files

What resid-fp's `configure` would generate, for Antti Lankila's original resid-fp that
`lib/cmake/residfp-2011/CMakeLists.txt` compiles from the pinned clone in
`lib/residfp-2011` (libsidplayfp 0.1.1, `builders/residfp-builder/residfp/`).

| File | Made from | Notes |
|---|---|---|
| `siddefs-fp.h` | `siddefs-fp.h.in` | Inlining on, `RESID_USE_SSE` 0, no `config.h` include, `HAVE_LOGF`/`HAVE_EXPF` defined (configure's `config.h` would), `resid_version_string` in C++ linkage instead of `extern "C"`, and flipSID's `TablesFP` (the per-chip tables) added |

Source: `siddefs-fp.h.in` with sha256 22c85b32ceaab12b7f527f98f3ae5b2dd68c33672433930e11611258d6e810ce.

The wrapper also patches copies of the sources at configure time (the per-chip tables, a
guard in `fastexp()` and a faster `convolve()`); see its header comment. Those copies
live in the build tree.

Regenerate with `lib/cmake/residfp-2011/update_generated.sh [CLONE_DIR]` whenever the
residfp-2011 pin in `lib/fetch_externals.sh` changes, and compare
`libresidfp_a_SOURCES` in resid-fp's Makefile.am with the wrapper. Don't edit the
generated file by hand.
