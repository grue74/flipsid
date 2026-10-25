#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Regenerate the bundled UI fonts in assets/fonts/ from pinned upstream releases.
#
#   tools/fonts/update_fonts.sh
#
# Needs curl, unzip and python3 (fonttools is installed into a temporary venv).
# The fonts are subset to Latin (ASCII, Latin-1, Latin Extended-A) plus the punctuation,
# arrows and shapes the UI uses; that keeps all three files at ~110 KB instead of ~1.1 MB.
# Inter's tabular digits are frozen in as the default digits, because ImGui doesn't apply
# OpenType features and proportional digits make times and lengths jitter.
# Both fonts are SIL OFL 1.1 without Reserved Font Names, so subsetting is allowed.
#
set -euo pipefail

INTER_VERSION=4.1
JBMONO_VERSION=2.304
UNICODES="U+0020-007E,U+00A0-017F,U+2010-2027,U+2030-203A,U+2044,U+20AC,U+2122,U+2190-2195,U+2212,U+2215,U+2261,U+2264-2265,U+25A0-25FF,U+2713,U+2717,U+FFFD"

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
out="assets/fonts"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

echo "Downloading Inter $INTER_VERSION and JetBrains Mono $JBMONO_VERSION..."
curl -fsSL -o "$tmp/inter.zip" "https://github.com/rsms/inter/releases/download/v$INTER_VERSION/Inter-$INTER_VERSION.zip"
curl -fsSL -o "$tmp/jbmono.zip" "https://github.com/JetBrains/JetBrainsMono/releases/download/v$JBMONO_VERSION/JetBrainsMono-$JBMONO_VERSION.zip"
unzip -q "$tmp/inter.zip" -d "$tmp/inter"
unzip -q "$tmp/jbmono.zip" -d "$tmp/jbmono"

python3 -m venv "$tmp/venv"
"$tmp/venv/bin/pip" -q install fonttools opentype-feature-freezer

subset() { # in out
	"$tmp/venv/bin/pyftsubset" "$1" --unicodes="$UNICODES" --layout-features=kern \
		--no-hinting --desubroutinize --output-file="$2"
}

mkdir -p "$out"
for w in Regular SemiBold; do
	"$tmp/venv/bin/pyftfeatfreeze" -f tnum "$tmp/inter/extras/ttf/Inter-$w.ttf" "$tmp/Inter-$w-tnum.ttf"
	subset "$tmp/Inter-$w-tnum.ttf" "$out/Inter-$w.ttf"
done
subset "$tmp/jbmono/fonts/ttf/JetBrainsMono-Regular.ttf" "$out/JetBrainsMono-Regular.ttf"
cp "$tmp/inter/LICENSE.txt" "$out/Inter-LICENSE.txt"
cp "$tmp/jbmono/OFL.txt" "$out/JetBrainsMono-LICENSE.txt"

ls -l "$out"
echo "Done. Update the versions in assets/fonts/README.md if they changed."
