#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Build flipSID and (re)launch it in one go. macOS, Linux, and Windows from Git Bash or
# MSYS2 (scripts/run.ps1 does the same from PowerShell).
#
#   scripts/run.sh                          build the Debug preset and launch
#   scripts/run.sh -- --subtune 2 a.sid     everything after -- goes to the app
#   scripts/run.sh --run                    relaunch the existing build, no build
#   scripts/run.sh --release                the release preset instead (--debug: debug)
#   BUILD_TYPE=Release scripts/run.sh       the same as --release
#
# What it does:
#   1. Checks what can fail cheaply first (cmake, ninja, the lib/ clones, on Windows the
#      Visual Studio environment), so a missing tool doesn't close a running flipSID for
#      nothing.
#   2. Windows: closes the running flipsid.exe before building, because a running exe
#      locks its file and the link would fail. On macOS and Linux the old instance keeps
#      running during the build, and a failed build leaves it alone.
#   3. Configures build/<preset> unless it's already generated. It looks for build.ninja,
#      not CMakeCache.txt: a failed first configure leaves the cache behind, and skipping
#      configure then would fail every later build. Then builds the flipsid target.
#   4. macOS/Linux: closes the running flipSID (SIGTERM, so it saves its window layout;
#      SIGKILL after 3 s).
#   5. Launches the new build detached from this shell, from the current directory (so
#      relative paths in the app arguments work), and prints the log file's path.
#      Follow it with scripts/watch-logs.sh.
#
# BUILD_TYPE is Debug (default) or Release: presets debug/release, or
# windows-debug/windows-release (MSVC + Ninja) on Windows. --release and --debug override
# it; --run with --release relaunches the release build.
#
# Windows: MSVC with Ninja needs a Visual Studio developer environment. From a developer
# prompt (cl.exe on PATH) the script uses it as is. Otherwise it finds Visual Studio with
# vswhere, runs vcvars64.bat in cmd.exe and imports the resulting environment, so cmake
# and ninja then run as they would in a developer prompt. That needs the "Desktop
# development with C++" workload; its "C++ CMake tools for Windows" component brings
# cmake and ninja if they aren't installed separately.
#
# Exit codes: 0 launched, 1 a check, the build or the launch failed, 2 bad usage.

set -euo pipefail

usage() { sed -n '3,/^$/{/^$/q;s/^# \{0,1\}//p;}' "${BASH_SOURCE[0]}"; }

RUN_ONLY=0
APP_ARGS=()
while (($#)); do
    case "$1" in
        --run) RUN_ONLY=1 ;;
        --release) BUILD_TYPE=Release ;;
        --debug) BUILD_TYPE=Debug ;;
        -h|--help) usage; exit 0 ;;
        --) shift; APP_ARGS=("$@"); break ;;
        *)
            echo "run.sh: unknown option '$1'; app arguments go after -- (see --help)" >&2
            exit 2
            ;;
    esac
    shift
done

case "${BUILD_TYPE:-Debug}" in
    [Dd]ebug) CONFIG=debug ;;
    [Rr]elease) CONFIG=release ;;
    *) echo "run.sh: BUILD_TYPE must be Debug or Release, got '$BUILD_TYPE'" >&2; exit 2 ;;
esac

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

case "$(uname -s)" in
    Darwin) OS=macos ;;
    Linux) OS=linux ;;
    MINGW*|MSYS*|CYGWIN*) OS=windows ;;
    *) echo "run.sh: unsupported system $(uname -s)" >&2; exit 1 ;;
esac

# Where flipSID's log lives: SDL_GetPrefPath("", "flipSID") + logs/.
case "$OS" in
    macos)
        PRESET="$CONFIG"
        PROCESS=flipSID
        BIN="$ROOT/build/$PRESET/apps/flipsid/flipSID.app/Contents/MacOS/flipSID"
        LOG="$HOME/Library/Application Support/flipSID/logs/flipsid.log"
        ;;
    linux)
        PRESET="$CONFIG"
        PROCESS=flipsid
        BIN="$ROOT/build/$PRESET/apps/flipsid/flipsid"
        LOG="${XDG_DATA_HOME:-$HOME/.local/share}/flipSID/logs/flipsid.log"
        ;;
    windows)
        PRESET="windows-$CONFIG"
        PROCESS=flipsid.exe
        BIN="$ROOT/build/$PRESET/apps/flipsid/flipsid.exe"
        LOG="$(cygpath -u "$APPDATA")/flipSID/logs/flipsid.log"
        ;;
esac

stepped=0
step() {
    ((stepped)) && echo
    echo ">>> $1"
    stepped=1
}

fail() {
    echo "run.sh: $1" >&2
    shift
    for line in "$@"; do echo "        $line" >&2; done
    exit 1
}

# --- Windows: the MSVC developer environment ------------------------------------------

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

if ((RUN_ONLY)); then
    [ -x "$BIN" ] || fail "$BIN not found; --run needs an existing build." \
        "Run without --run once to configure and build."
    step "--run: relaunching the existing $PRESET build"
else
    "$ROOT/lib/fetch_externals.sh" --check >/dev/null ||
        fail "external libraries are missing; run lib/fetch_externals.sh first."
    if [ "$OS" = windows ] && ! command -v cl.exe >/dev/null; then
        import_msvc_environment
    fi
    command -v cmake >/dev/null || fail "cmake not found (3.25 or newer is needed)."
    command -v ninja >/dev/null || command -v ninja-build >/dev/null ||
        fail "ninja not found (the presets use the Ninja generator)."
fi

# --- Close, build, launch -------------------------------------------------------------

running() {
    if [ "$OS" = windows ]; then
        # The // keeps MSYS from turning /FI and /NH into paths.
        tasklist //FI "IMAGENAME eq $PROCESS" //NH 2>/dev/null | grep -qi "^$PROCESS"
    else
        pgrep -x -u "$(id -u)" "$PROCESS" >/dev/null
    fi
}

close_running() {
    running || return 0
    step "closing the running $PROCESS"
    if [ "$OS" = windows ]; then
        taskkill //IM "$PROCESS" >/dev/null 2>&1 || true # WM_CLOSE: a clean quit
    else
        pkill -TERM -x -u "$(id -u)" "$PROCESS" || true
    fi
    for _ in $(seq 30); do
        running || return 0
        sleep 0.1
    done
    echo "    still running after 3 s; killing it"
    if [ "$OS" = windows ]; then
        taskkill //F //IM "$PROCESS" >/dev/null 2>&1 || true
    else
        pkill -KILL -x -u "$(id -u)" "$PROCESS" || true
    fi
    sleep 0.2
}

if [ "$OS" = windows ]; then
    close_running
fi

if ((!RUN_ONLY)); then
    if [ ! -f "$ROOT/build/$PRESET/build.ninja" ]; then
        step "configuring build/$PRESET"
        (cd "$ROOT" && cmake --preset "$PRESET") || fail "configure failed."
    fi
    step "building flipsid ($PRESET)"
    (cd "$ROOT" && cmake --build --preset "$PRESET" --target flipsid) || fail "build failed."
    [ -x "$BIN" ] || fail "the build finished, but $BIN isn't there."
fi

if [ "$OS" != windows ]; then
    close_running
fi

launching="${BIN#"$ROOT/"}"
if ((${#APP_ARGS[@]})); then
    launching+=" ${APP_ARGS[*]}"
fi
step "launching $launching"
nohup "$BIN" ${APP_ARGS[@]+"${APP_ARGS[@]}"} >/dev/null 2>&1 &
pid=$!
disown "$pid" 2>/dev/null || true

# A crash at startup would otherwise go unnoticed.
sleep 1
if ! kill -0 "$pid" 2>/dev/null && ! running; then
    echo "run.sh: flipsid exited right away; the end of its log:" >&2
    tail -n 15 "$LOG" >&2 2>/dev/null || true
    exit 1
fi
echo "    log: $LOG"
echo "    follow it with scripts/watch-logs.sh"
