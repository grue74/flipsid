#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Regenerate the built-in themes' fonts (DESIGN §5.8) in assets/themes/ from pinned
# upstream files.
#
#   tools/fonts/update_theme_fonts.sh
#
# Needs curl, unzip and python3 (fonttools is installed into a temporary venv).
#
# - Silkscreen (Alumni's headings) and Sixtyfour (ZOO 2026's effect font) are SIL OFL 1.1
#   without Reserved Font Names, so they're subset to Latin like the UI fonts. Sixtyfour is
#   a variable font (BLED, SCAN axes): its default instance is made static first, since
#   ImGui reads only that anyway.
# - IBM Plex (ZOO 2026's text, headings and mono) has the Reserved Font Name "Plex": a
#   subset would be a modified version that can't keep the name, so IBM's static files ship
#   unmodified (about 540 KB for the three).
#
set -euo pipefail

GOOGLE_FONTS=2eb0b48d5f760f62e286216f0859a8c540dbc1bd # google/fonts, 2026-10-08
PLEX_SANS=1.1.0
PLEX_MONO=2.5.0
UNICODES="U+0020-007E,U+00A0-017F,U+2010-2027,U+2030-203A,U+2044,U+20AC,U+2122,U+2190-2195,U+2212,U+2215,U+2261,U+2264-2265,U+25A0-25FF,U+2713,U+2717,U+FFFD"

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
gf="https://raw.githubusercontent.com/google/fonts/$GOOGLE_FONTS/ofl"
plex="https://github.com/IBM/plex/releases/download"

echo "Downloading Silkscreen, Sixtyfour and IBM Plex Sans $PLEX_SANS / Mono $PLEX_MONO..."
curl -fsSL -o "$tmp/Silkscreen-Regular.ttf" "$gf/silkscreen/Silkscreen-Regular.ttf"
curl -fsSL -o "$tmp/Silkscreen-OFL.txt" "$gf/silkscreen/OFL.txt"
curl -fsSL -o "$tmp/Sixtyfour.ttf" "$gf/sixtyfour/Sixtyfour%5BBLED,SCAN%5D.ttf"
curl -fsSL -o "$tmp/Sixtyfour-OFL.txt" "$gf/sixtyfour/OFL.txt"
curl -fsSL -o "$tmp/sans.zip" "$plex/%40ibm%2Fplex-sans%40$PLEX_SANS/ibm-plex-sans.zip"
curl -fsSL -o "$tmp/mono.zip" "$plex/%40ibm%2Fplex-mono%40$PLEX_MONO/ibm-plex-mono.zip"
unzip -q "$tmp/sans.zip" -d "$tmp/sans"
unzip -q "$tmp/mono.zip" -d "$tmp/mono"

python3 -m venv "$tmp/venv"
"$tmp/venv/bin/pip" -q install fonttools

subset() { # in out
	"$tmp/venv/bin/pyftsubset" "$1" --unicodes="$UNICODES" --layout-features=kern \
		--no-hinting --desubroutinize --output-file="$2"
}

alumni="assets/themes/alumni"
mkdir -p "$alumni"
subset "$tmp/Silkscreen-Regular.ttf" "$alumni/Silkscreen-Regular.ttf"
cp "$tmp/Silkscreen-OFL.txt" "$alumni/Silkscreen-OFL.txt"

zoo="assets/themes/zoo-2026"
mkdir -p "$zoo"
"$tmp/venv/bin/fonttools" varLib.instancer "$tmp/Sixtyfour.ttf" BLED=drop SCAN=drop \
	-o "$tmp/Sixtyfour-static.ttf"
subset "$tmp/Sixtyfour-static.ttf" "$zoo/Sixtyfour-Regular.ttf"
cp "$tmp/Sixtyfour-OFL.txt" "$zoo/Sixtyfour-OFL.txt"
for w in Regular SemiBold; do
	cp "$(find "$tmp/sans" -path "*complete/ttf/IBMPlexSans-$w.ttf")" "$zoo/"
done
cp "$(find "$tmp/mono" -path "*complete/ttf/IBMPlexMono-Regular.ttf")" "$zoo/"
cp "$(find "$tmp/sans" -maxdepth 2 -name LICENSE.txt | head -1)" "$zoo/IBMPlex-OFL.txt"

ls -l "$alumni" "$zoo"
echo "Done. Update the versions in the themes' README.md if they changed."
