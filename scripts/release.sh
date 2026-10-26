#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Build, test and package a flipSID release. macOS, Linux, and Windows from Git Bash or
# MSYS2 (scripts/release.ps1 does the same from PowerShell).
#
#   scripts/release.sh                  build the release preset, test it, package it
#   scripts/release.sh --clean          from an empty build directory
#   scripts/release.sh --skip-tests     package without running the tests
#   scripts/release.sh --allow-dirty    package uncommitted changes (a test package)
#
# The preset and the package's platform name:
#   Windows   windows-release     windows-x64      (MSVC, /MT: no runtime DLLs)
#   macOS     release-universal   macos-universal  (arm64 and x86_64)
#   Linux     release             linux-<arch>     (uname -m); for a package others can
#             run, scripts/release-linux.sh runs this in an Ubuntu 20.04 container
#
# What it does:
#   1. Checks what can fail cheaply first: the lib/ clones, git, a tree without
#      uncommitted changes to tracked files (the package carries this commit's source),
#      on Windows the Visual Studio environment, cmake and ninja.
#   2. Configures and builds the preset, then runs its tests (ctest).
#   3. Packages it with cmake/package_release.cmake into build/dist/:
#      flipSID-<version>[-g<commit>]-<platform>.zip and its .sha256. The zip holds the app
#      (with roms/ and themes/ beside it, or inside flipSID.app), README.txt, COPYING.txt
#      and licenses/. Beside it, each with a .sha256: -symbols.zip, the same package with
#      the app's debug symbols (.dSYM, .pdb or .debug) beside the app (keep it with the
#      release to read crash reports, don't hand it out), and flipSID-<version>[-g<commit>]
#      -source.zip, the repo with every lib/ clone, which builds as it is. A build of the
#      tag v<version> is named by the version alone.
#
# Windows: the Visual Studio environment is set up as scripts/run.sh does: from a
# developer prompt (cl.exe on PATH) as it is, otherwise through vswhere and vcvars64.bat.
#
# Not yet: signing and notarising the macOS app, or a Linux AppImage (DESIGN §2.2).
#
# Exit codes: 0 packaged, 1 a check, the build, a test or the packaging failed, 2 bad
# usage.

set -euo pipefail

usage() { sed -n '3,/^$/{/^$/q;s/^# \{0,1\}//p;}' "${BASH_SOURCE[0]}"; }

CLEAN=0
SKIP_TESTS=0
ALLOW_DIRTY=0
while (($#)); do
    case "$1" in
        --clean) CLEAN=1 ;;
        --skip-tests) SKIP_TESTS=1 ;;
        --allow-dirty) ALLOW_DIRTY=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "release.sh: unknown option '$1' (see --help)" >&2; exit 2 ;;
    esac
    shift
done

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

case "$(uname -s)" in
    Darwin) OS=macos; PRESET=release-universal; PLATFORM=macos-universal ;;
    Linux) OS=linux; PRESET=release; PLATFORM="linux-$(uname -m)" ;;
    MINGW*|MSYS*|CYGWIN*) OS=windows; PRESET=windows-release; PLATFORM=windows-x64 ;;
    *) echo "release.sh: unsupported system $(uname -s)" >&2; exit 1 ;;
esac

# The time since the start tells how long each step took; a blank line before each.
step() {
    echo
    echo ">>> $1 (at ${SECONDS} s)"
}

fail() {
    echo "release.sh: $1" >&2
    shift
    for line in "$@"; do echo "            $line" >&2; done
    exit 1
}

# --- Windows: the MSVC developer environment (as in run.sh) ----------------------------

# Runs vcvars64.bat and imports its environment into this shell. A generated batch file
# instead of cmd //c "call ... && set": MSYS escapes quotes for the C runtime's argument
# parser, which cmd.exe doesn't use, so a quoted path with spaces wouldn't survive.
import_msvc_environment() {
    # printenv: ${ProgramFiles(x86)} isn't a valid bash name.
    local pf86 vswhere vs vcvars tmp bat vcvars_env line name value
    pf86="$(printenv 'ProgramFiles(x86)' || true)"
    [ -n "$pf86" ] || pf86='C:\Program Files (x86)'
    vswhere="$(cygpath -u "$pf86")/Microsoft Visual Studio/Installer/vswhere.exe"
    [ -x "$vswhere" ] || fail "cl.exe isn't on PATH and Visual Studio's vswhere.exe wasn't found." \
        "Install Visual Studio 2019 16.10+ or 2022 with \"Desktop development with C++\"," \
        "or run this from a \"x64 Native Tools Command Prompt\"."
    vs="$("$vswhere" -latest -products '*' \
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 \
        -property installationPath 2>/dev/null | head -1 | tr -d '\r')"
    [ -n "$vs" ] || fail "no Visual Studio with the C++ x64 tools found (vswhere)." \
        "Add the \"Desktop development with C++\" workload in the Visual Studio Installer."
    vcvars="$vs\\VC\\Auxiliary\\Build\\vcvars64.bat"
    [ -f "$(cygpath -u "$vcvars")" ] || fail "$vcvars not found."

    step "importing the MSVC environment ($vcvars)"
    tmp="$(mktemp -d)"
    bat="$tmp/vcvars.cmd"
    printf '@call "%s" >nul 2>&1 || exit /b 1\r\n@set\r\n' "$vcvars" >"$bat"
    # The short (8.3) form keeps spaces in the temp path away from cmd's quote handling.
    if ! vcvars_env="$(cmd //c "$(cygpath -d "$bat")")"; then
        rm -rf "$tmp"
        fail "vcvars64.bat failed."
    fi
    rm -rf "$tmp"
    while IFS= read -r line; do
        line="${line%$'\r'}"
        name="${line%%=*}"
        value="${line#*=}"
        # Skips names bash can't hold, e.g. CommonProgramFiles(x86).
        [[ "$name" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]] || continue
        if [[ "$name" == [Pp][Aa][Tt][Hh] ]]; then
            PATH="$(cygpath -u -p "$value")"
            export PATH
        else
            export "$name=$value"
        fi
    done <<<"$vcvars_env"
    command -v cl.exe >/dev/null || fail "vcvars64.bat ran, but cl.exe still isn't on PATH."
}

# --- Pre-flight -----------------------------------------------------------------------

step "checking the tools and the tree"
"$ROOT/lib/fetch_externals.sh" --check >/dev/null ||
    fail "external libraries are missing; run lib/fetch_externals.sh first."
command -v git >/dev/null || fail "git not found: the package carries the source as git archive makes it."
if ((!ALLOW_DIRTY)); then
    changes="$(git -C "$ROOT" status --porcelain --untracked-files=no)"
    [ -z "$changes" ] || fail "tracked files have uncommitted changes, so the source in the package" \
        "wouldn't be this build's. Commit them, or pass --allow-dirty for a test package." \
        "$changes"
fi
if [ "$OS" = windows ] && ! command -v cl.exe >/dev/null; then
    import_msvc_environment
fi
command -v cmake >/dev/null || fail "cmake not found (3.25 or newer is needed)."
command -v ninja >/dev/null || command -v ninja-build >/dev/null ||
    fail "ninja not found (the presets use the Ninja generator)."

# --- Build, test, package -------------------------------------------------------------

cd "$ROOT"
if ((CLEAN)) && [ -d "build/$PRESET" ]; then
    step "removing build/$PRESET"
    rm -rf "build/$PRESET"
fi

step "configuring ($PRESET)"
cmake --preset "$PRESET" || fail "configure failed."

step "building ($PRESET)"
cmake --build --preset "$PRESET" || fail "the build failed."

if ((SKIP_TESTS)); then
    step "tests skipped (--skip-tests)"
else
    # Without HVSC, flipsid_hvsc_tests reports Skipped, which doesn't fail the run.
    step "testing ($PRESET)"
    ctest --preset "$PRESET" || fail "the tests failed."
fi

step "packaging"
package=(-DBUILD_DIR="build/$PRESET" -DPLATFORM="$PLATFORM")
((ALLOW_DIRTY)) && package+=(-DALLOW_DIRTY=ON)
cmake "${package[@]}" -P cmake/package_release.cmake || fail "packaging failed."

step "done"
