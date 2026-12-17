#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
"""Regenerate src/core/engines/grue_chip_profiles.inc from a VICE fork checkout.

reSIDfp-grue's chip profiles (Engine::Grue, DESIGN §2.4) are fitted to recordings of real
6581s with the VICE fork's fit tools, and live in the library as "Resource=value;..."
strings: vice/src/lib/libresidfp/src/chip_profiles_6581.inc in the fork (src/ in
residfp-grue; until the fork's fd0c0cbbd6 they were in its GTK3 sidfilterpresets.c).
This copies those strings as they are, so flipSID applies the same numbers through the
same mapping (grue_presets.cpp).

    update_grue_presets.py VICE_CHECKOUT [OUTPUT]

Every profile needs a row in PROFILES below (flipSID's name, file key and description). A
profile VICE added or renamed stops the script: add its row. A key, once released, never
changes: profiles and playlists know a preset by it.
"""

import pathlib
import re
import sys

# VICE's name -> (flipSID's name, key, description). In VICE's order.
PROFILES = {
    "6581 average (16 chips)": (
        "6581 average (16 chips)", "average-6581",
        "Not one chip: the 16 working 6581s recorded with the frame-exact SID test, "
        "averaged (Grue's, Trurl's and Rixa's)"),
    "6581 1283 grue": ("6581 1283 (Grue)", "grue-6581-1283", "MOS 6581 1283, Korea"),
    "6581 2383 grue": ("6581 2383 (Grue)", "grue-6581-2383", "MOS 6581 23/83, Korea"),
    "6581 3284 grue": ("6581 3284 (Grue)", "grue-6581-3284", "MOS 6581 3284, Thailand"),
    "6581 3384 grue": ("6581 3384 (Grue)", "grue-6581-3384", "MOS 6581 3384, Taiwan"),
    "6581 3484 grue": ("6581 3484 (Grue)", "grue-6581-3484", "MOS 6581 3484, Taiwan"),
    "6581 0784 Trurl": ("6581 0784 (Trurl)", "trurl-6581-0784", "MOS 6581 0784, Korea"),
    "6581 1185 grue": ("6581 1185 (Grue)", "grue-6581-1185", "MOS 6581 CBM 1185, Korea"),
    "6581 2185 grue": ("6581 2185 (Grue)", "grue-6581-2185", "MOS 6581 CBM 2185, Korea"),
    "6581 0586 Rixa": ("6581 0586 (Rixa)", "rixa-6581-0586", "MOS 6581 0586"),
    "6581R3 4885 Rixa": ("6581R3 4885 (Rixa)", "rixa-6581r3-4885", "6581R3 4885"),
    "6581R3 4885 grue": ("6581R3 4885 (Grue)", "grue-6581r3-4885", "MOS 6581R3 4885, Korea"),
    "6581R3 0686 grue": ("6581R3 0686 (Grue)", "grue-6581r3-0686",
                         "MOS 6581R3 0686, Hong Kong"),
    "6581R4AR 3488 grue": ("6581R4AR 3488 (Grue)", "grue-6581r4ar-3488",
                           "MOS 6581R4AR 3488"),
    "6581R4AR 3488 grue (dead)": ("6581R4AR 3488 dead (Grue)", "grue-6581r4ar-3488-dead",
                                  "Grue's own MOS 6581R4AR 3488, long dead: a dark chip"),
    "6581R4AR 5286 Trurl": ("6581R4AR 5286 (Trurl)", "trurl-6581r4ar-5286",
                            "MOS 6581R4AR 5286, Hong Kong"),
    "6581R4AR 4486 Trurl": ("6581R4AR 4486 (Trurl)", "trurl-6581r4ar-4486",
                            "MOS 6581R4AR 4486, Hong Kong"),
    "6581R4AR 3789 Trurl": ("6581R4AR 3789 (Trurl)", "trurl-6581r4ar-3789",
                            "CSG 6581R4AR 3789, Hong Kong"),
    "6581 4383 Trurl SX-64": ("6581 4383 SX-64 (Trurl)", "trurl-6581-4383-sx64",
                              "MOS 6581 CBM 4383, Korea, in an SX-64 with its original "
                              "2200 pF filter caps (a C64 has 470 pF): the chip and the "
                              "board together"),
    "6581 4383 Trurl": ("6581 4383 (Trurl)", "trurl-6581-4383",
                        "The same MOS 6581 CBM 4383, Korea, in a C64 with the normal 470 pF "
                        "filter caps: it sounds very different there"),
    "6581R3 4885 Trurl": ("6581R3 4885 (Trurl)", "trurl-6581r3-4885-c128d",
                          "MOS 6581R3 4885, Philippines: the brightest 6581 measured"),
    "6581 3384 Trurl": ("6581 3384 (Trurl)", "trurl-6581-3384",
                        "MOS 6581 CBM 3384, Taiwan: a sister serial of Grue's oscillating and "
                        "latching 3384s that works normally; dark at low cutoff, then a "
                        "steep rise"),
    "6581 3084 Trurl": ("6581 3084 (Trurl)", "trurl-6581-3084",
                        "MOS 6581 3084, Taiwan: a dark chip with no revision letter, almost "
                        "the cutoff curve of Trurl's 6581R4AR 3789"),
    "6581R3 4785 Trurl": ("6581R3 4785 (Trurl)", "trurl-6581r3-4785",
                          "MOS 6581R3 4785, Philippines: dark at the bottom, near Rixa's "
                          "6581R3 4885"),
    "6581R3 0486S Trurl": ("6581R3 0486S (Trurl)", "trurl-6581r3-0486s-v13",
                           "MOS 6581R3 0486 S, Philippines: Trurl's first SID, recorded with "
                           "SID TEST V13; almost the curve of the 6581R3 4885 (Grue)"),
}

# The engine's own default: flipSID's Default preset, not a table row. The fork renamed it
# "reSIDfp stock" when it made the average its default (bc375af1db, 2026-12-15).
SKIP = {"reSIDfp default", "reSIDfp stock"}

SOURCE = "vice/src/lib/libresidfp/src/chip_profiles_6581.inc"


def c_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main(argv):
    if len(argv) not in (2, 3):
        sys.stderr.write(__doc__)
        return 2
    vice = pathlib.Path(argv[1])
    here = pathlib.Path(__file__).resolve().parent
    out = pathlib.Path(argv[2]) if len(argv) == 3 else \
        here.parent.parent / "src" / "core" / "engines" / "grue_chip_profiles.inc"

    text = (vice / SOURCE).read_text(encoding="utf-8")
    body = re.sub(r"/\*.*?\*/", "", text, flags=re.S)

    # { "name", "part" "part" ... },  and the terminating { NULL, NULL }
    rows = []
    for m in re.finditer(r"\{\s*\"([^\"]*)\"\s*,((?:\s*\"[^\"]*\")+)\s*\}", body):
        name = m.group(1)
        values = "".join(re.findall(r"\"([^\"]*)\"", m.group(2)))
        rows.append((name, values))
    if not rows:
        sys.exit("update_grue_presets.py: no profile rows in " + SOURCE)

    names = [name for name, _ in rows if name not in SKIP]
    unknown = [name for name in names if name not in PROFILES]
    gone = [name for name in PROFILES if name not in names]
    if unknown or gone:
        if unknown:
            sys.stderr.write("New in VICE, add to PROFILES: " + ", ".join(unknown) + "\n")
        if gone:
            sys.stderr.write("Gone from VICE (keep the key retired): " + ", ".join(gone) +
                             "\n")
        return 1

    lines = [
        "// Generated by tools/grue_presets/update_grue_presets.py from the VICE fork's",
        "// " + SOURCE + ". Do not edit.",
        "//",
        "// {name, key, VICE's name, description, VICE's \"Resource=value;...\"}",
    ]
    for name, values in rows:
        if name in SKIP:
            continue
        shown, key, description = PROFILES[name]
        lines.append("{" + ", ".join(map(c_string, (shown, key, name, description))) + ",")
        parts = [p + ";" for p in values.split(";") if p]
        line = " "
        for part in parts:
            piece = " " + c_string(part)
            if len(line) + len(piece) > 92:
                lines.append(line)
                line = " "
            line += piece
        lines.append(line + "},")
    out.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{out}: {len(names)} profiles")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
