#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Renders the A/B listening set for picking flipSID's default engine (DESIGN §2.4): a few
# well-known HVSC tunes, each with reSIDfp and with classic reSID (resample, default
# filter settings), scaled to the same integrated loudness (EBU R128) so that level
# doesn't bias the comparison. Writes out/ab/ (git-ignored) with a README.md listing what
# was rendered, and a blind/ copy with the engines hidden behind X and Y.
#
#   tools/flipsid_render/render_ab.sh                       the default set
#   LUFS=-23 LENGTH=30 tools/flipsid_render/render_ab.sh    another level or length (s)
#   tools/flipsid_render/render_ab.sh -- --sampling interpolate   extra flipsid-render options
#
# Needs a release build of flipsid-render (cmake --build build/release --target
# flipsid_render) and HVSC: $FLIPSID_HVSC_DIR, or C64Music/ in the source directory.
# OUT sets the output directory (default out/ab).

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
RENDER="${RENDER:-$ROOT/build/release/tools/flipsid_render/flipsid-render}"
HVSC="${FLIPSID_HVSC_DIR:-$ROOT/C64Music}"
OUT="${OUT:-$ROOT/out/ab}"
LUFS="${LUFS:--21}"
# Not SECONDS: bash keeps its own variable of that name.
LENGTH="${LENGTH:-60}"
EXTRA=()
if [ "${1:-}" = "--" ]; then
    shift
    EXTRA=("$@")
fi

# path in HVSC | subtune | why it's in the set
TUNES=(
    "MUSICIANS/H/Hubbard_Rob/Commando.sid|1|6581 classic: bass, lead and filtered drums"
    "MUSICIANS/H/Hubbard_Rob/Monty_on_the_Run.sid|1|6581 classic: fast arpeggios and pulse-width leads"
    "MUSICIANS/G/Galway_Martin/Wizball.sid|4|6581: Galway's filter sweeps"
    "MUSICIANS/G/Galway_Martin/Arkanoid.sid|1|6581 digi: the first published C64 tune with samples (RSID)"
    "MUSICIANS/T/Tel_Jeroen/Cybernoid_II.sid|1|6581: heavy filter use"
    "MUSICIANS/D/Daglish_Ben/Last_Ninja.sid|3|6581: quiet, atmospheric start"
    "MUSICIANS/L/Laxity/Close_to_You.sid|1|8580: modern Laxity"
    "MUSICIANS/J/Jammer/Advanced_Chemistry.sid|1|8580: Jammer, bright resonant filter"
    "MUSICIANS/L/LMan/Blade_Runner_Main_Titles_2SID.sid|1|2 x 8580, stereo: filtered pads"
)

[ -x "$RENDER" ] || { echo "render_ab.sh: $RENDER not found; build the release preset first" >&2; exit 1; }
[ -d "$HVSC" ] || { echo "render_ab.sh: HVSC not found at $HVSC (set FLIPSID_HVSC_DIR)" >&2; exit 1; }

mkdir -p "$OUT/blind"
rm -f "$OUT"/*.wav "$OUT"/blind/*.wav
key="$OUT/blind/KEY.txt"
: > "$key"
rows=()
n=0
for entry in "${TUNES[@]}"; do
    IFS='|' read -r path subtune why <<< "$entry"
    n=$((n + 1))
    name="$(printf '%02d' "$n")_$(basename "$path" .sid)"
    # Plain variables, not an associative array: macOS still ships bash 3.2.
    lufsResidfp=""
    lufsResid=""
    for engine in residfp resid; do
        label=$([ "$engine" = residfp ] && echo reSIDfp || echo reSID)
        file="${name}_${label}.wav"
        result="$("$RENDER" -q --engine "$engine" --subtune "$subtune" --seconds "$LENGTH" \
            --lufs "$LUFS" ${EXTRA[@]+"${EXTRA[@]}"} "$HVSC/$path" "$OUT/$file")"
        echo "$file: $result"
        before="$(sed -E 's/^loudness (-?[0-9.inf]+) LUFS.*/\1/' <<< "$result")"
        if [ "$engine" = residfp ]; then lufsResidfp="$before"; else lufsResid="$before"; fi
    done
    chips="$("$RENDER" --engine resid --subtune "$subtune" --seconds 0.1 "$HVSC/$path" /dev/null \
        | sed -nE 's/^chips: +//p')"
    # The blind copies: X and Y at random, the key in a file not to peek at. Copies, not
    # hard links, with one timestamp for the pair: links share the named file's inode and
    # mtime, and reSIDfp is always rendered first, so sorting by date gave the key away.
    if ((RANDOM % 2)); then x=reSIDfp y=reSID; else x=reSID y=reSIDfp; fi
    cp "$OUT/${name}_${x}.wav" "$OUT/blind/${name}_X.wav"
    cp "$OUT/${name}_${y}.wav" "$OUT/blind/${name}_Y.wav"
    touch -r "$OUT/${name}_reSIDfp.wav" "$OUT/blind/${name}_X.wav" "$OUT/blind/${name}_Y.wav"
    echo "${name}: X = $x, Y = $y" >> "$key"
    rows+=("| $n | \`$path\` #$subtune | $chips | $lufsResidfp | $lufsResid | $why |")
done

{
    echo "# A/B listening set: reSIDfp vs classic reSID"
    echo
    echo "For picking flipSID's default engine by ear (DESIGN §2.4 [OPEN])."
    echo "Rendered $(date '+%Y-%m-%d %H:%M') by \`tools/flipsid_render/render_ab.sh\`."
    echo
    echo "- ${LENGTH} s from the start of each subtune, 48 kHz, 16-bit (mono; stereo"
    echo "  for 2SID), through the same sessions the player uses (fixed power-on delay per tune)."
    echo "- Both engines: resample sampling, filter on, chip and clock from the tune's header,"
    echo "  default filter settings (reSIDfp curves 0.5; reSID with VICE's filter8580new.cc, 6581"
    echo "  and 8580 bias 0 mV)${EXTRA[*]:+, plus: \`${EXTRA[*]}\`}."
    echo "- **Loudness-matched**: every file is scaled to **${LUFS} LUFS** integrated (EBU R128,"
    echo "  mono counted as dual mono), rounded to 16 bits with triangular dither, so a level"
    echo "  difference can't decide the test. The columns below are the loudness *before*"
    echo "  matching."
    echo
    echo "| # | Tune (HVSC path, subtune) | Chips, clock | reSIDfp LUFS | reSID LUFS | Why |"
    echo "|---|---|---|---|---|---|"
    printf '%s\n' "${rows[@]}"
    echo
    echo "Files: \`NN_Title_reSIDfp.wav\` and \`NN_Title_reSID.wav\`. For a blind test, listen"
    echo "to \`blind/NN_Title_X.wav\` and \`_Y.wav\` (the same files, engines assigned at random"
    echo "per tune), note which you prefer, then look at \`blind/KEY.txt\`."
    echo
    echo "## Re-rendering"
    echo
    echo '```sh'
    echo "cmake --build build/release --target flipsid_render"
    echo "tools/flipsid_render/render_ab.sh                          # this set"
    echo "LUFS=-23 LENGTH=30 tools/flipsid_render/render_ab.sh       # other level or length"
    echo "tools/flipsid_render/render_ab.sh -- --sampling interpolate # JSIDPlay2's sampling"
    echo '```'
    echo
    echo "One file by hand: \`build/release/tools/flipsid_render/flipsid-render --help\`."
} > "$OUT/README.md"

echo "wrote $OUT (README.md, ${n} pairs, blind/ with KEY.txt)"
