# libresidfp generated files

What `configure` would generate for **libresidfp 1.2.2**, which
`third_party/libresidfp/CMakeLists.txt` compiles against the pinned clone in
`lib/libresidfp`. Paths mirror the source tree (`src/...`).

| File | Made from | Notes |
|---|---|---|
| `src/siddefs-fp.h` | `src/siddefs-fp.h.in` | Default (non-debug) configure values: branch hints and inlining on. `HAVE_BUILTIN_EXPECT` is decided per compiler (MSVC has no `__builtin_expect`) |
| `src/residfp/sidversion.h` | `src/residfp/sidversion.h.in` | Version numbers |

Source: libresidfp-1.2.2.tar.gz (sha256 2eb0204b76d52fe825c0e1f98826f62a179033a60543032d0e8b90060ecaa50e).

Regenerate with `third_party/libresidfp/update_generated.sh VERSION [SOURCE_DIR]`
whenever the pin in `lib/fetch_externals.sh` changes. Don't edit these files by hand.
