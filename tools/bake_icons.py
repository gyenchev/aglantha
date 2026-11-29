#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bake the controller button icon atlas.

128x128 RGBA, 4x4 cells of 32x32.  Icons are drawn at 8x and downsampled so
they stay crisp when the UI draws them at 18x18.  Face buttons are coloured
PSP-style keycaps; L/R, Select/Start and the d-pad are neutral keycaps/arrows.
The art is project-original; no console assets are copied.
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_PATH = os.path.join(ROOT, "third_party", "fonts", "DejaVuSans.ttf")
OUT_C = os.path.join(ROOT, "view", "icon_data.c")
OUT_PNG = os.path.join(ROOT, "build", "icon_atlas.png")

CELL = 32
COLS = 4
SS = 8                 # supersampling
WHITE = (255, 255, 255, 255)
KEY_FILL = (18, 24, 36, 245)
KEY_EDGE = (225, 235, 255, 255)
FACE = [
    (59, 130, 246, 255),   # cross: blue
    (239, 68, 68, 255),    # circle: red
    (236, 72, 153, 255),   # square: pink
    (34, 197, 94, 255),    # triangle: green
]
FACE_DARK = [
    (24, 74, 168, 255),
    (150, 30, 40, 255),
    (150, 32, 96, 255),
    (15, 110, 58, 255),
]

def rounded_line(d, a, b, width):
    d.line([a, b], fill=WHITE, width=width)
    r = width / 2
    for p in (a, b):
        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=WHITE)

def icon_image(index):
    s = CELL * SS
    im = Image.new("RGBA", (s, s), (255, 255, 255, 0))
    d = ImageDraw.Draw(im)
    def sc(v):
        return v * SS
    def text(t, size, cx, cy):
        f = ImageFont.truetype(FONT_PATH, int(size * SS),
                               layout_engine=ImageFont.Layout.BASIC)
        d.text((sc(cx), sc(cy)), t, font=f, fill=WHITE, anchor="mm")
    def key(x0, y0, x1, y1, radius, width=1.8):
        d.rounded_rectangle([sc(x0), sc(y0), sc(x1), sc(y1)],
                            radius=sc(radius), fill=KEY_FILL,
                            outline=KEY_EDGE, width=int(width * SS))

    if index < 4:
        base = FACE[index]
        dark = FACE_DARK[index]
        d.ellipse([sc(3.2), sc(3.2), sc(28.8), sc(28.8)], fill=dark)
        d.ellipse([sc(4.4), sc(4.4), sc(27.6), sc(27.6)], fill=base)
        d.arc([sc(5.6), sc(5.6), sc(26.4), sc(26.4)], 190, 320,
              fill=(255, 255, 255, 105), width=int(1.4 * SS))
        if index == 0:      # cross
            rounded_line(d, (sc(10.5), sc(10.5)), (sc(21.5), sc(21.5)),
                         int(3.0 * SS))
            rounded_line(d, (sc(21.5), sc(10.5)), (sc(10.5), sc(21.5)),
                         int(3.0 * SS))
        elif index == 1:    # circle
            d.ellipse([sc(10.0), sc(10.0), sc(22.0), sc(22.0)],
                      outline=WHITE, width=int(2.7 * SS))
        elif index == 2:    # square
            d.rounded_rectangle([sc(10.0), sc(10.0), sc(22.0), sc(22.0)],
                                radius=sc(1.8), outline=WHITE,
                                width=int(2.7 * SS))
        else:               # triangle
            pts = [(sc(16), sc(8.8)), (sc(23.4), sc(22.2)),
                   (sc(8.6), sc(22.2))]
            d.line(pts + [pts[0]], fill=WHITE, width=int(2.7 * SS),
                   joint="curve")
            for p in pts:
                r = 1.35 * SS
                d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r],
                          fill=WHITE)
    elif index in (4, 5):  # L / R shoulder keycap
        key(2, 2, 30, 30, 6)
        text("L" if index == 4 else "R", 15, 16, 16)
    elif index == 6:    # select: the long labelled oval on the PSP
        d.rounded_rectangle([sc(1.0), sc(8.0), sc(31.0), sc(24.0)],
                            radius=sc(6.2), fill=KEY_FILL,
                            outline=KEY_EDGE, width=int(1.5 * SS))
        d.arc([sc(2.5), sc(9.2), sc(29.5), sc(22.8)], 190, 340,
              fill=(255, 255, 255, 70), width=int(1.0 * SS))
        text("SELECT", 7.2, 16, 16)
    elif index == 7:    # start: the long labelled oval on the PSP
        d.rounded_rectangle([sc(1.0), sc(8.0), sc(31.0), sc(24.0)],
                            radius=sc(6.2), fill=KEY_FILL,
                            outline=KEY_EDGE, width=int(1.5 * SS))
        d.arc([sc(2.5), sc(9.2), sc(29.5), sc(22.8)], 190, 340,
              fill=(255, 255, 255, 70), width=int(1.0 * SS))
        text("START", 7.6, 16, 16)
    elif index in (8, 9, 10, 11):
        up = [(16, 5.5), (26, 15.5), (20.5, 15.5), (20.5, 26.5),
              (11.5, 26.5), (11.5, 15.5), (6, 15.5)]
        def rot(p, turns):
            x, y = p
            for _ in range(turns):
                x, y = 32 - y, x
            return (x, y)
        turns = {8: 0, 9: 2, 10: 3, 11: 1}[index]
        pts = [(x, y) for x, y in (rot(p, turns) for p in up)]
        d.polygon([(sc(x + 0.7), sc(y + 0.9)) for x, y in pts],
                  fill=(4, 8, 16, 220))
        d.polygon([(sc(x), sc(y)) for x, y in pts], fill=WHITE)
    return im.resize((CELL, CELL), Image.LANCZOS)

ICON_NAMES = ["cross", "circle", "square", "triangle", "l", "r",
              "select", "start", "up", "down", "left", "right"]

def main():
    atlas = Image.new("RGBA", (COLS * CELL, COLS * CELL), (255, 255, 255, 0))
    for i in range(12):
        ox = (i % COLS) * CELL
        oy = (i // COLS) * CELL
        atlas.alpha_composite(icon_image(i), (ox, oy))

    os.makedirs(os.path.dirname(OUT_C), exist_ok=True)
    with open(OUT_C, "w") as f:
        f.write("/* SPDX-License-Identifier: GPL-3.0-or-later */\n")
        f.write("/* Generated by tools/bake_icons.py. Do not edit by hand. */\n")
        f.write('#include "view/icons.h"\n\n')
        f.write("const unsigned char icon_atlas_pixels[UI_ICON_ATLAS_W * UI_ICON_ATLAS_H * 4]\n")
        f.write("    __attribute__((aligned(16))) = {\n")
        row = []
        for y in range(atlas.height):
            for x in range(atlas.width):
                r, g, b, a = atlas.getpixel((x, y))
                row.append("%d,%d,%d,%d," % (r, g, b, a))
                if len(row) >= 16:
                    f.write("".join(row) + "\n")
                    row = []
        if row:
            f.write("".join(row) + "\n")
        f.write("};\n\n")
        f.write("const char *const ui_icon_names[UI_ICON_COUNT] = {\n")
        for n in ICON_NAMES:
            f.write('    "%s",\n' % n)
        f.write("};\n")
    os.makedirs(os.path.dirname(OUT_PNG), exist_ok=True)
    atlas.save(OUT_PNG)
    preview = Image.new("RGBA", atlas.size, (20, 24, 38, 255))
    preview.alpha_composite(atlas)
    preview.resize((512, 512), Image.NEAREST).save(OUT_PNG.replace(".png", "_preview.png"))
    print("wrote", OUT_C, "and", OUT_PNG)

if __name__ == "__main__":
    main()
