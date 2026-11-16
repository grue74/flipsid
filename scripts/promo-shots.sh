#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# The website's and README's screenshots, retaken in one go (#349): four scenes, each at
# 1x and 2x, as lossless WebP (and the 1x hero as PNG for the README). macOS only: the
# 1x take is a true 1x framebuffer on a Retina display (FLIPSID_LOW_DENSITY), the 2x the
# native one.
#
#   scripts/promo-shots.sh [--hvsc DIR] [--out DIR] [--scene NAME]
#
#   --hvsc DIR    the HVSC folder (default: ../C64Music beside the repo, or $FLIPSID_HVSC_DIR)
#   --out DIR     where the files go (default: build/promo-shots)
#   --scene NAME  one scene (hero, engine, library, interface) instead of all
#   --keep        keep the runs' settings folders and logs (printed) for a look
#
# Needs the DEBUG build (build/debug: it has the screenshot and debug-action hooks; the
# Debug menu is hidden for the takes) and cwebp (brew install webp). Each scene starts a
# fresh flipSID with a settings folder made here from the template below, plays a tune
# and arranges the panels through FLIPSID_DEBUG_ACTIONS (one action per SIGUSR2), then
# SIGUSR1 takes the picture. The window is 1282x829, as the website's srcset expects
# (1x 1282 wide, 2x 2564; the website has no 1.5x take from here: Hugo serves the 2x
# to those screens). The playlists a scene opens are the stock ones, which a fresh
# settings folder gets. Nothing of the user's is touched: FLIPSID_PREF_DIR points here.
#
# Then: copy build/promo-shots/*.webp to ../flipsid-website/static/images/ and
# screenshot-flipsid-1x.png to docs/images/flipsid-screenshot.png, and check
# data/screenshots.yaml's alt texts still describe what's in the pictures.

set -euo pipefail

cd "$(dirname "$0")/.."
root="$PWD"
hvsc="${FLIPSID_HVSC_DIR:-$root/../C64Music}"
out="$root/build/promo-shots"
only=""
keep=""
while [ $# -gt 0 ]; do
    case "$1" in
        --hvsc) hvsc="$2"; shift 2 ;;
        --out) out="$2"; shift 2 ;;
        --scene) only="$2"; shift 2 ;;
        --keep) keep=1; shift ;;
        *) echo "promo-shots: unknown argument $1" >&2; exit 2 ;;
    esac
done
app="$root/build/debug/apps/flipsid/flipSID.app/Contents/MacOS/flipSID"
[ -x "$app" ] || { echo "promo-shots: no debug build at $app (cmake --build build/debug --target flipsid)" >&2; exit 1; }
command -v cwebp >/dev/null || { echo "promo-shots: cwebp isn't installed (brew install webp)" >&2; exit 1; }
[ -d "$hvsc/MUSICIANS" ] || { echo "promo-shots: no HVSC at $hvsc (--hvsc DIR)" >&2; exit 1; }
if pgrep -f "$app" >/dev/null; then
    echo "promo-shots: a flipSID from build/debug is running; quit it first" >&2
    exit 1
fi

mkdir -p "$out"
work="$(mktemp -d "${TMPDIR:-/tmp}/flipsid-promo.XXXXXX")"
if [ -n "$keep" ]; then
    echo "promo-shots: the runs are kept in $work"
else
    trap 'rm -rf "$work"' EXIT
fi

# The settings every scene starts from: the HVSC folder, the defaults otherwise, the
# first-start questions answered, the window at the website's size, the built-in chip
# banner (a theme's own banner may be the user's, not for publication).
settings() {
    cat > "$1/settings.json" <<EOF
{
  "schema": 1,
  "paths": {"hvsc": "$hvsc"},
  "hvsc": {"asked": true, "checkReleases": false},
  "output": {"volume": 1.0, "muted": false},
  "ui": {
    "playingFps": 15,
    "tuneInfoFollowsPlayback": true,
    "browserFollowsPlayback": true,
    "themeBanner": "never",
    "window": {"width": 1282, "height": 829, "x": 60, "y": 60, "maximized": false},
    "panels": {"Filter curves": false}
  }
}
EOF
    # The Filter curves window, when a scene opens it: over the Browser column, sized to
    # its graph (ImGui keeps window placement in imgui.ini, not in the settings).
    cat > "$1/imgui.ini" <<'EOF'
[Window][Filter curves]
Pos=8,128
Size=600,345
Collapsed=0
EOF
}

# scene <name> <density: 1|2> <actions...>: a run, one SIGUSR2 per action, then the shot.
scene() {
    local name="$1" density="$2" actions="$3"
    local pref="$work/$name-$density" shot="$work/$name-$density.bmp"
    mkdir -p "$pref"
    settings "$pref"
    # The library's index cache from the first run (a fresh folder scans HVSC otherwise:
    # 4 s and 350 MB read, every scene), and the stock playlists it made.
    if [ -f "$work/cache/library.index" ]; then
        mkdir -p "$pref/cache"
        cp "$work/cache/library.index" "$pref/cache/"
    fi
    local low=""
    [ "$density" = 1 ] && low=1
    env FLIPSID_PREF_DIR="$pref" FLIPSID_NO_DEBUG_MENU=1 FLIPSID_NO_HOVER=1 \
        ${low:+FLIPSID_LOW_DENSITY=1} FLIPSID_SCREENSHOT="$shot" \
        FLIPSID_DEBUG_ACTIONS="$actions" "$app" > "$pref/run.log" 2>&1 &
    local pid=$!
    sleep 5 # the window, the library index and the stock playlists
    local n
    n="$(printf '%s' "$actions" | awk -F, '{print NF}')"
    for _ in $(seq 1 "$n"); do
        kill -USR2 "$pid"
        sleep 3
    done
    sleep 4 # the tune info, the playlist's scroll
    kill -USR1 "$pid"
    sleep 2
    kill -TERM "$pid"
    wait "$pid" 2>/dev/null || true
    if [ ! -f "$work/cache/library.index" ] && [ -f "$pref/cache/library.index" ]; then
        mkdir -p "$work/cache"
        cp "$pref/cache/library.index" "$work/cache/"
    fi
    local taken="${shot%.bmp}-1.bmp" # the first shot is at settle; -1 is SIGUSR1's
    [ -f "$taken" ] || { echo "promo-shots: no screenshot for $name at ${density}x; see $pref/run.log" >&2; return 1; }
    local base="$out/screenshot-$name-${density}x"
    # Through PNG: cwebp doesn't read SDL's BMP.
    sips -s format png "$taken" --out "$base.png" >/dev/null
    cwebp -quiet -lossless -z 9 -m 6 "$base.png" -o "$base.webp"
    if [ "$name" != flipsid ] || [ "$density" != 1 ]; then
        rm -f "$base.png" # the README takes the 1x hero as PNG; the website the WebPs
    fi
    local size
    size="$(sips -g pixelWidth -g pixelHeight "$taken" | awk '/pixel/ {printf "%s ", $2}')"
    echo "promo-shots: $base.webp ($size)"
    if grep -q "WARN  debug action" "$pref/run.log"; then
        grep "WARN  debug action" "$pref/run.log" >&2
    fi
}

# The scenes: the website's four (data/screenshots.yaml there) in the order of the page.
# Themes: hero in flipSID, Engine in Alumni, Library in DOTT, Interface in SID chip
# (user choice 2026-11-16). Paths are HVSC's; the playlists the stock ones, which
# restoreplaylists makes in the fresh settings folder (a first start only offers them).
hero="restoreplaylists,openplaylist:ZOO 2026-games,playentry:14,reveal:MUSICIANS/H/Hubbard_Rob/Commando.sid"
engine="restoreplaylists,theme:alumni,openplaylist:ZOO 2026-games,playentry:14,front:Engine,header:Engine:Profiles:on,filtercurves"
library="restoreplaylists,theme:dott,openplaylist:Epic C64 SID Collection,openplaylist:10 Years HVSC,playentry:3,reveal:MUSICIANS/G/Galway_Martin/Mikie.sid,output"
interface="restoreplaylists,theme:sid-chip,openplaylist:ZOO 2026-games,play:MUSICIANS/G/Galway_Martin/Mikie.sid,search:galway,front:Tune Info"

run() {
    local name="$1" file="$2" actions="$3"
    if [ -n "$only" ] && [ "$only" != "$name" ]; then
        return
    fi
    scene "$file" 1 "$actions"
    scene "$file" 2 "$actions"
}
run hero flipsid "$hero"
run engine alumni "$engine"
run library dott "$library"
run interface sid-chip "$interface"
echo "promo-shots: done, in $out"
