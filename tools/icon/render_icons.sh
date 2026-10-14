#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Renders flipSID's icon masters (assets/icon/*.svg, from make_icon.py) into what the
# platforms use, next to them in assets/icon/ (DESIGN §5, "App icon"):
#
#   flipsid.icns          macOS: the bundle's icon, 16 to 1024 px
#   flipsid.ico           Windows: the exe's icon, 16 to 256 px
#   flipsid-linux-32.png  Linux: the window icon (SDL_SetWindowIcon), compiled in
#   flipsid-linux-64.png
#
# Needs rsvg-convert (librsvg), ImageMagick 7 (magick) and python3; Homebrew has the first
# two. Runs on any system: the .icns and .ico are packed by hand. The outputs
# are committed, so a build needs none of this.

set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ICON="$ROOT/assets/icon"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# render <master> <size> <out.png>: the level of detail is the master's (make_icon.py).
render() {
    rsvg-convert -w "$2" -h "$2" "$ICON/$1.svg" -o "$3"
}

# Recompresses a PNG as tightly as ImageMagick can, losslessly, without metadata.
squeeze() {
    magick "$1" -strip -define png:compression-level=9 -define png:compression-filter=5 \
        -define png:compression-strategy=1 "PNG32:$1"
}

# Which level of detail a size gets: 16-32 small, 48-64 medium, 128 and up full.
level() {
    if (($1 <= 32)); then echo small; elif (($1 <= 64)); then echo medium; else echo full; fi
}

# macOS: an .icns of PNGs, one per size and scale, packed here rather than by iconutil,
# which recompresses them less tightly (503 KB against about 360). The types are Apple's
# (icp4 is 16 px, ic11 16 px @2x, ...); every one holds a PNG since macOS 10.7.
icns=()
for entry in icp4:16 ic11:32 icp5:32 ic12:64 ic07:128 ic13:256 ic08:256 ic14:512 ic09:512 \
             ic10:1024; do
    type=${entry%%:*}
    size=${entry##*:}
    # Each size's level of detail goes by the pixels it has, @2x included.
    render "flipsid-mac-$(level "$size")" "$size" "$TMP/icns-$type.png"
    squeeze "$TMP/icns-$type.png"
    icns+=("$type" "$TMP/icns-$type.png")
done
python3 - "$ICON/flipsid.icns" "${icns[@]}" <<'PY'
import struct, sys
out, args = sys.argv[1], sys.argv[2:]
body = b""
for kind, path in zip(args[0::2], args[1::2]):
    blob = open(path, "rb").read()
    body += kind.encode() + struct.pack(">I", 8 + len(blob)) + blob
open(out, "wb").write(b"icns" + struct.pack(">I", 8 + len(body)) + body)
PY

# Windows: one .ico with every size the shell asks for, each stored as PNG (Windows
# Vista and later read those). ImageMagick would store all but 256 px as uncompressed
# bitmaps, about 310 KB instead of about 40.
ico=()
for size in 16 20 24 32 40 48 64 256; do
    render "flipsid-chip-$(level "$size")" "$size" "$TMP/ico-$size.png"
    squeeze "$TMP/ico-$size.png"
    ico+=("$TMP/ico-$size.png")
done
python3 - "$ICON/flipsid.ico" "${ico[@]}" <<'PY'
import struct, sys
out, pngs = sys.argv[1], sys.argv[2:]
data = [open(p, "rb").read() for p in pngs]
header = struct.pack("<HHH", 0, 1, len(data))
offset = 6 + 16 * len(data)
entries = b""
for blob in data:
    width, height = struct.unpack(">II", blob[16:24])  # the PNG's IHDR
    entries += struct.pack("<BBBBHHII", width % 256, height % 256, 0, 0, 1, 32, len(blob), offset)
    offset += len(blob)
open(out, "wb").write(header + entries + b"".join(data))
PY

# Linux: the window icon, two sizes (the window manager picks).
for size in 32 64; do
    render "flipsid-chip-$(level "$size")" "$size" "$ICON/flipsid-linux-$size.png"
    # Without metadata, the bytes only change when the picture does.
    squeeze "$ICON/flipsid-linux-$size.png"
done

ls -l "$ICON" | awk 'NR > 1 { printf "%8d  %s\n", $5, $9 }'
