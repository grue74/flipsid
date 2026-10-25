#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Follow flipSID's log live. macOS, Linux, and Windows from Git Bash or MSYS2
# (scripts/watch-logs.ps1 does the same from PowerShell).
#
#   scripts/watch-logs.sh              everything, from the latest launch on
#   scripts/watch-logs.sh 'open ('     only lines containing "open (" (plus launch markers)
#
# flipSID writes its log to <pref dir>/logs/flipsid.log however it's started:
#   macOS    ~/Library/Application Support/flipSID/logs/flipsid.log
#   Linux    ${XDG_DATA_HOME:-~/.local/share}/flipSID/logs/flipsid.log
#   Windows  %APPDATA%\flipSID\logs\flipsid.log
# On Windows the app has no console, so this is the only place its output goes.
#
# Output starts at the most recent "==== flipsid launched ..." marker rather than the
# top of a file that may hold several sessions, and keeps following across relaunches.
# Markers always show, filter or not, so each relaunch is visible.
#
# The filter is a case-sensitive substring, not a regex (grep -F), so [ ] ( ) need no
# escaping. tail -F rather than -f: it follows the path, not the open file, so the stream
# picks up the new file when the app rotates the log at launch (past 1 MB) or the file
# is deleted.

set -euo pipefail

usage() { sed -n '3,/^$/{/^$/q;s/^# \{0,1\}//p;}' "${BASH_SOURCE[0]}"; }

case "${1:-}" in
    -h|--help) usage; exit 0 ;;
esac
if (($# > 1)); then
    echo "watch-logs.sh: one filter at most (quote it if it has spaces); see --help" >&2
    exit 2
fi
FILTER="${1:-}"

case "$(uname -s)" in
    Darwin) LOG="$HOME/Library/Application Support/flipSID/logs/flipsid.log" ;;
    Linux) LOG="${XDG_DATA_HOME:-$HOME/.local/share}/flipSID/logs/flipsid.log" ;;
    MINGW*|MSYS*|CYGWIN*) LOG="$(cygpath -u "$APPDATA")/flipSID/logs/flipsid.log" ;;
    *) echo "watch-logs.sh: unsupported system $(uname -s)" >&2; exit 1 ;;
esac
MARKER='==== flipsid '

if [ -z "$FILTER" ]; then
    echo "tip: pass a substring to filter, e.g. $(basename "$0") 'open ('" >&2
fi

if [ ! -f "$LOG" ]; then
    echo "waiting for $LOG (start flipSID)" >&2
    while [ ! -f "$LOG" ]; do sleep 0.5; done
fi

# How many lines from the end the latest launch marker is, for tail -n.
lines_since_last_launch() {
    local total last
    total="$(wc -l <"$LOG" | tr -d ' ')"
    last="$(grep -nF -- "$MARKER" "$LOG" | tail -n 1 | cut -d: -f1 || true)"
    if [ -n "$last" ]; then
        echo $((total - last + 1))
    else
        echo 20
    fi
}

if [ -n "$FILTER" ]; then
    tail -n "$(lines_since_last_launch)" -F "$LOG" | grep --line-buffered -F -e "$MARKER" -e "$FILTER"
else
    exec tail -n "$(lines_since_last_launch)" -F "$LOG"
fi
