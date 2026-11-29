#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the PSP XMB icon and background picture (project artwork)."""
import math
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT = os.path.join(ROOT, "third_party", "fonts", "DejaVuSans.ttf")

ACCENT = (116, 226, 214)
ACCENT_DIM = (72, 154, 158)
TEXT = (232, 236, 244)
FAINT = (132, 142, 166)


def gradient(w, h, top, bottom):
    im = Image.new("RGB", (w, h))
    d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / max(1, h - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        d.line([(0, y), (w, y)], fill=c)
    return im


def jellyfish(d, cx, cy, r, color, tentacle_len):
    """A simple bell + wavy tentacles mark."""
    d.pieslice([cx - r, cy - r, cx + r, cy + r], 180, 360, fill=color)
    d.rectangle([cx - r, cy, cx + r, cy + max(2, r // 8)], fill=color)
    # scalloped rim
    n = 4
    step = (2 * r) / n
    for i in range(n):
        x0 = cx - r + i * step
        d.arc([x0, cy - r // 4, x0 + step, cy + r // 4], 0, 180, fill=color,
              width=max(1, r // 10))
    # tentacles
    for k in range(-2, 3):
        x0 = cx + k * (r / 3.0)
        pts = []
        for y in range(int(cy + r // 2), int(cy + r // 2 + tentacle_len), 2):
            pts.append((x0 + (r / 6.0) * math.sin((y - cy) / 7.0 + k), y))
        if len(pts) > 1:
            d.line(pts, fill=color, width=max(1, r // 14))


def main():
    out = os.path.join(ROOT, "psp")
    os.makedirs(out, exist_ok=True)

    # ICON0 144x80
    icon = gradient(144, 80, (8, 12, 24), (24, 38, 62))
    d = ImageDraw.Draw(icon)
    jellyfish(d, 26, 26, 16, ACCENT, 20)
    name = ImageFont.truetype(FONT, 20)
    small = ImageFont.truetype(FONT, 10)
    tiny = ImageFont.truetype(FONT, 9)
    d.text((48, 8), "Aglantha", font=name, fill=ACCENT)
    d.text((48, 34), "Jellyfin client", font=small, fill=TEXT)
    d.text((48, 50), "WireGuard VPN", font=tiny, fill=FAINT)
    icon.save(os.path.join(out, "icon0.png"))

    # PIC1 480x272
    pic = gradient(480, 272, (6, 10, 20), (22, 32, 56))
    d = ImageDraw.Draw(pic)
    d.rectangle([0, 0, 479, 271], outline=ACCENT_DIM, width=1)
    jellyfish(d, 404, 88, 46, ACCENT, 96)
    big = ImageFont.truetype(FONT, 54)
    small = ImageFont.truetype(FONT, 17)
    tiny = ImageFont.truetype(FONT, 13)
    footer = ImageFont.truetype(FONT, 11)
    d.text((56, 46), "Aglantha", font=big, fill=ACCENT)
    d.text((60, 114), "a Jellyfin client for the PSP", font=small,
           fill=TEXT)
    d.text((60, 142), "browse · play · resume · WireGuard VPN",
           font=tiny, fill=FAINT)
    d.text((60, 224), "Unofficial homebrew · GPL-3.0-or-later",
           font=tiny, fill=FAINT)
    d.text((60, 246), "Not affiliated with Jellyfin or Sony",
           font=footer, fill=(104, 114, 138))
    pic.save(os.path.join(out, "pic1.png"))
    print("wrote psp/icon0.png and psp/pic1.png")


if __name__ == "__main__":
    main()
