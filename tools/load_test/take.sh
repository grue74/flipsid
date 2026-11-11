#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# take.sh: one take of a playback test under load (DESIGN §2.1, #425), on macOS or Linux.
# It starts the capture, flipSID's scripted run (--play-seconds) and, a few seconds in, the
# load; then it reports the capture, the bursts' gaps and the log's trouble lines.
#
#   tools/load_test/take.sh --out DIR --settings SETTINGS.json --device ID --channels N \
#       --channel C [--output HardSID|emulation] [--seconds S] [--tune FILE] [--rate HZ] \
#       [--app PATH] [--load-after S] [-- LOAD COMMAND...]
#
# --settings is copied into a fresh settings folder for the take (FLIPSID_PREF_DIR, which
# only a build without NDEBUG reads: use an optimised one, see the README). --channel is
# the 1-based channel the analysis reads. Without a LOAD COMMAND the take has no load.

set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out="" settings="" device="" channels="" channel="" output=HardSID seconds=40
tune="$root/tools/test_tunes/timing_click.sid" rate=48000 app="" load_after=3
python=${PYTHON:-python3}
while [ $# -gt 0 ]; do
    case "$1" in
    --out) out=$2; shift 2 ;;
    --settings) settings=$2; shift 2 ;;
    --device) device=$2; shift 2 ;;
    --channels) channels=$2; shift 2 ;;
    --channel) channel=$2; shift 2 ;;
    --output) output=$2; shift 2 ;;
    --seconds) seconds=$2; shift 2 ;;
    --tune) tune=$2; shift 2 ;;
    --rate) rate=$2; shift 2 ;;
    --app) app=$2; shift 2 ;;
    --load-after) load_after=$2; shift 2 ;;
    --) shift; break ;;
    *) echo "take.sh: unknown option $1" >&2; exit 2 ;;
    esac
done
if [ -z "$out" ] || [ -z "$settings" ] || [ -z "$device" ] || [ -z "$channels" ] || [ -z "$channel" ]; then
    echo "take.sh: --out, --settings, --device, --channels and --channel are needed" >&2
    exit 2
fi
if [ -z "$app" ]; then
    for candidate in "$root"/build/perf/apps/flipsid/flipSID.app/Contents/MacOS/flipSID \
                     "$root"/build/perf/apps/flipsid/flipsid; do
        [ -x "$candidate" ] && app=$candidate && break
    done
fi
record=""
for candidate in "$root"/build/perf/tools/sid_record/sid_record "$root"/build/debug/tools/sid_record/sid_record; do
    [ -x "$candidate" ] && record=$candidate && break
done
if [ ! -x "$app" ] || [ ! -x "$record" ]; then
    echo "take.sh: build flipsid and sid_record first (see the README), or pass --app" >&2
    exit 2
fi

mkdir -p "$out"
prefs="$out/prefs"
rm -rf "$prefs"
mkdir -p "$prefs"
cp "$settings" "$prefs/settings.json"

"$record" capture --out "$out/take.wav" --seconds $((seconds + 6)) --device "$device" \
    --rate "$rate" --channels "$channels" --format f32 > "$out/capture.txt" 2>&1 &
capture=$!
sleep 1
started=$(date +%T)
FLIPSID_PREF_DIR="$prefs" "$app" --play-seconds "$seconds" --output "$output" "$tune" \
    > "$out/app.txt" 2>&1 &
player=$!
load=""
if [ $# -gt 0 ]; then
    sleep "$load_after"
    "$@" > "$out/load.txt" 2>&1 &
    load=$!
fi
wait "$player"
status=$?
if [ -n "$load" ] && ! kill "$load" 2> /dev/null; then
    # It should still be running: one that ended early (a bad argument) wasn't a load.
    echo "WARNING: the load ended before the take did:"
    sed 's/^/  /' "$out/load.txt"
fi
wait "$capture"
cp "$prefs/logs/flipsid.log" "$out/flipsid.log" 2> /dev/null

echo "== $out: $output, $(basename "$tune"), started $started, load: ${*:-none}; flipSID exit $status"
grep -E "^Captured|frames/s|^Result" "$out/capture.txt"
if grep -q "^Result: FAILED" "$out/capture.txt"; then
    # The load starved the capture too: what the gaps say isn't the player's.
    echo "WARNING: the recording failed (see capture.txt): only the log below counts"
fi
"$python" "$root/tools/sid_analysis/sid_analysis.py" gaps "$out/take.wav" --channel "$channel" \
    > "$out/gaps.json" 2>&1 && "$python" - "$out/gaps.json" <<'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
print(f"bursts {r['bursts']} over {r['spanSeconds']:.1f} s, worst gap error {r['maxGapErrorMs']:.1f} ms")
for g in r["irregular"]:
    print(f"  at {g['at']:7.2f} s: {g['gapSeconds']:.4f} s ({g['periods']} periods), {g['errorMs']:+.1f} ms")
EOF
grep -q "^[A-Za-z]*Error:" "$out/gaps.json" 2> /dev/null && tail -1 "$out/gaps.json"
grep -E "thread at|stale clock|since the last such line|audio underruns|^.*audio: " "$out/flipsid.log" \
    | sed 's/^[0-9:.]* [A-Z]* *//' | sort | uniq -c | sort -rn | head -12
grep "sid out: playing:" "$out/flipsid.log" | sed 's/.*lost [0-9]*; //' | sort -t' ' -k3 -rn | head -1
exit "$status"
