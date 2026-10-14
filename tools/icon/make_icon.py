#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Draws flipSID's icon, a SID chip lying on its back with its legs in the air, as SVG
# (DESIGN §5, "App icon"). Writes the masters into assets/icon/; render_icons.sh turns them
# into the .icns, .ico and PNGs. Needs fontTools for the label (Inter SemiBold's outlines,
# so the SVGs don't depend on installed fonts):
#
#   python3 -m venv /tmp/venv && /tmp/venv/bin/pip install fonttools
#   /tmp/venv/bin/python tools/icon/make_icon.py
#
# Three levels of detail, because 28 legs and a label turn to noise at 16 px:
#   full    14 legs a side, the mould marks and the label   (128 px and up)
#   medium  10 legs a side, no label                         (48 and 64 px)
#   small    6 thick legs a side                              (16 to 32 px)
# Each comes as "mac" (on macOS's rounded square, 824 of 1024 px, with a gradient) and
# "chip" (the chip alone on transparency, for Windows and Linux).

import math
import os

from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "assets", "icon")
FONT = os.path.join(ROOT, "assets", "fonts", "Inter-SemiBold.ttf")

# The C64's cyan (Pepto's palette), as a top-to-bottom gradient like macOS's own icons.
CYAN_TOP, CYAN, CYAN_BOTTOM = "#9fd3de", "#70a4b2", "#4b8290"
BODY_TOP, BODY_FRONT, BODY_END = "#2c2d31", "#17181a", "#0f1012"
MARK = "#1c1d20"
INK = "#c8c8c4"
LEG_LIGHT, LEG_DARK = "#ece3bd", "#a89c70"

# The package, in millimetres: a 28-pin DIP is about 36 x 15 mm. It's drawn a little
# thicker than it is, so it reads as a slab.
LENGTH, WIDTH = 36.0, 15.0
# The view: the length axis runs right and a little down, the width axis towards the
# viewer, down and to the left; height is straight up.
AX, AY = 0.94, 0.34
BX, BY = -0.42, 0.60


def glyph_path(font, text, size_em):
    """The text's outlines as one SVG path in font units scaled to size_em per em, from
    (0, 0) on the baseline, y up; and its advance width."""
    glyphs = font.getGlyphSet()
    cmap = font.getBestCmap()
    hmtx = font["hmtx"]
    scale = size_em / font["head"].unitsPerEm
    pen = SVGPathPen(glyphs)
    x = 0.0
    for ch in text:
        name = cmap[ord(ch)]
        glyphs[name].draw(TransformPen(pen, (scale, 0, 0, scale, x, 0)))
        x += hmtx[name][0] * scale
    return pen.getCommands(), x


class Chip:
    def __init__(self, scale, cx, cy, thick, legs, leg_len, leg_scale, marks, label):
        self.s, self.T = scale, thick
        self.legs, self.leg_len, self.leg_scale = legs, leg_len, leg_scale
        self.marks, self.label = marks, label
        self.ox = cx - (LENGTH * AX + WIDTH * BX) / 2 * scale
        self.oy = cy - (LENGTH * AY + WIDTH * BY) / 2 * scale + thick * scale * 0.5

    def P(self, x, y, z):
        return (self.ox + (x * AX + y * BX) * self.s, self.oy + (x * AY + y * BY - z) * self.s)

    def poly(self, points, fill):
        p = " ".join(f"{x:.1f},{y:.1f}" for x, y in (self.P(*pt) for pt in points))
        return f'<polygon points="{p}" fill="{fill}"/>'

    def leg(self, x, y, side):
        # Out of the side at mid-height, a short shoulder outwards, then up past the face:
        # a wide part, then the narrow tip.
        T = self.T
        out = 0.9 * side
        wide, narrow = 1.5 * self.leg_scale, 0.55 * self.leg_scale
        z0, zb, zt = T * 0.45, T + 1.0, T + self.leg_len
        shoulder = self.poly([(x - wide / 2, y, z0), (x + wide / 2, y, z0),
                              (x + wide / 2, y + out, z0 + 0.35), (x - wide / 2, y + out, z0 + 0.35)],
                             LEG_DARK)
        upright = self.poly([(x - wide / 2, y + out, z0), (x + wide / 2, y + out, z0),
                             (x + wide / 2, y + out, zb), (x + narrow / 2, y + out, zb + 0.5),
                             (x + narrow / 2, y + out, zt), (x - narrow / 2, y + out, zt),
                             (x - narrow / 2, y + out, zb + 0.5), (x - wide / 2, y + out, zb)],
                            "url(#leg)")
        return shoulder + upright

    def label_svg(self, font):
        # The label lies on the face, readable: along the length, letters' tops towards the
        # back. A matrix maps the outlines (y up) onto the face.
        s, T = self.s, self.T
        out = ""
        for text, size, y in (("MOS", 4.0, 5.4), ("6581", 3.3, 9.0)):
            path, width = glyph_path(font, text, size)
            x0 = LENGTH / 2 - width / 2
            a, b = s * AX, s * AY
            c, d = -s * BX, -s * BY
            e = self.ox + s * (AX * x0 + BX * y)
            f = self.oy + s * (AY * x0 + BY * y - T)
            out += (f'<path d="{path}" fill="{INK}" fill-opacity="0.85" '
                    f'transform="matrix({a:.4f} {b:.4f} {c:.4f} {d:.4f} {e:.2f} {f:.2f})"/>')
        return out

    def svg(self, font):
        T = self.T
        pitch = (LENGTH - 3.0) / (self.legs - 1)
        xs = [1.5 + i * pitch for i in range(self.legs)]
        back = "".join(self.leg(x, 0.0, -1) for x in xs)
        front = "".join(self.leg(x, WIDTH, +1) for x in xs)
        face = self.poly([(0, 0, T), (LENGTH, 0, T), (LENGTH, WIDTH, T), (0, WIDTH, T)], BODY_TOP)
        side = self.poly([(0, WIDTH, T), (LENGTH, WIDTH, T), (LENGTH, WIDTH, 0), (0, WIDTH, 0)],
                         BODY_FRONT)
        end = self.poly([(LENGTH, 0, T), (LENGTH, WIDTH, T), (LENGTH, WIDTH, 0), (LENGTH, 0, 0)],
                        BODY_END)
        marks = ""
        if self.marks:
            for mx, my in ((4.6, 4.2), (31.6, 9.6)):
                pts = [(mx + 1.5 * math.cos(t), my + 1.5 * math.sin(t), T)
                       for t in (i * math.pi / 16 for i in range(32))]
                marks += self.poly(pts, MARK)
        label = self.label_svg(font) if self.label else ""
        return back + face + side + end + marks + label + front


DEFS = ('<defs>'
        '<linearGradient id="leg" x1="0" y1="0" x2="1" y2="0">'
        f'<stop offset="0" stop-color="{LEG_LIGHT}"/><stop offset="1" stop-color="{LEG_DARK}"/>'
        '</linearGradient>'
        '<linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">'
        f'<stop offset="0" stop-color="{CYAN_TOP}"/><stop offset="0.5" stop-color="{CYAN}"/>'
        f'<stop offset="1" stop-color="{CYAN_BOTTOM}"/></linearGradient>'
        '<filter id="chipShadow" x="-20%" y="-20%" width="140%" height="140%">'
        '<feDropShadow dx="0" dy="16" stdDeviation="16" flood-color="#0b2a33" flood-opacity="0.45"/>'
        '</filter>'
        '<filter id="tileShadow" x="-10%" y="-10%" width="120%" height="125%">'
        '<feDropShadow dx="0" dy="10" stdDeviation="12" flood-opacity="0.3"/></filter>'
        '</defs>')


def document(content):
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024" width="1024" '
            f'height="1024">{DEFS}{content}</svg>\n')


def mac_tile():
    # macOS's grid: an 824 x 824 rounded square in the middle of 1024, and a soft shadow
    # below it, as Apple's own icons have.
    return ('<rect x="100" y="100" width="824" height="824" rx="185" fill="url(#bg)" '
            'filter="url(#tileShadow)"/>'
            # A faint highlight along the top edge.
            '<rect x="100" y="100" width="824" height="824" rx="185" fill="none" '
            'stroke="#ffffff" stroke-opacity="0.18" stroke-width="4"/>')


LEVELS = {
    #          legs leg_len leg_scale thick marks label
    "full":   (14,  5.2,    1.0,      4.0,  True, True),
    "medium": (10,  6.0,    1.4,      4.8,  False, False),
    "small":  (6,   7.0,    2.1,      5.6,  False, False),
}


def main():
    font = TTFont(FONT)
    os.makedirs(OUT, exist_ok=True)
    for level, (legs, leg_len, leg_scale, thick, marks, label) in LEVELS.items():
        # On macOS's tile the chip stays inside the grid; alone it fills the canvas.
        mac = Chip(19.5, 512, 548, thick, legs, leg_len, leg_scale, marks, label)
        alone = Chip(22.5, 512, 548, thick, legs, leg_len, leg_scale, marks, label)
        with open(os.path.join(OUT, f"flipsid-mac-{level}.svg"), "w") as f:
            f.write(document(mac_tile() + f'<g filter="url(#chipShadow)">{mac.svg(font)}</g>'))
        with open(os.path.join(OUT, f"flipsid-chip-{level}.svg"), "w") as f:
            f.write(document(alone.svg(font)))
    print("wrote", OUT)


if __name__ == "__main__":
    main()
