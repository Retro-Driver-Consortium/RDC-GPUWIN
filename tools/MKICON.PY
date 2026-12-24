#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKICON.PY - the icon of GPUWIN's programs: the chip glyph in the colours of
# a package (GWTHEME.H), as an .ICO file with 16 and 32 pixels in 16 and 256
# colours and 48 in 256. Windows 3.x and NT 3.1 take the 16-colour ones.
# Usage: python3 tools/MKICON.PY <vendor 0..4, 7> <out.ico> [old]
#   old: only 32 x 32 with 16 colours, for 16-bit programs
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).
import struct
import sys

EGA = [(0, 0, 0), (128, 0, 0), (0, 128, 0), (128, 128, 0), (0, 0, 128), (128, 0, 128), (0, 128, 128), (192, 192, 192),
       (128, 128, 128), (255, 0, 0), (0, 255, 0), (255, 255, 0), (0, 0, 255), (255, 0, 255), (0, 255, 255),
       (255, 255, 255)]
# main, bright, dark, stripe; the 16-colour fill, its shade and the stripe
THEMES = {0: ((0, 104, 112), (0, 160, 164), (0, 36, 42), (250, 188, 48), 6, 6, 11),
          1: ((158, 14, 28), (226, 48, 58), (54, 4, 10), (255, 180, 64), 9, 1, 11),
          2: ((0, 84, 166), (0, 146, 226), (0, 28, 64), (110, 220, 255), 12, 4, 14),
          3: ((70, 118, 0), (118, 180, 14), (20, 36, 4), (206, 240, 96), 2, 2, 10),
          4: ((66, 76, 106), (116, 132, 176), (22, 26, 42), (90, 214, 204), 8, 8, 14),
          7: ((104, 48, 132), (166, 92, 204), (36, 12, 50), (255, 176, 92), 13, 5, 14)}


def draw(size, theme, low):
    """rows of palette indexes (None: transparent) and the palette"""
    main, bright, dark, stripe, lfill, lshade, lstripe = theme
    pal = list(EGA)
    if not low:
        steps = 16
        pal += [tuple(b + (m - b) * i // (steps - 1) for b, m in zip(bright, main)) for i in range(steps)]
        pal += [dark, stripe, (196, 206, 230), (150, 160, 186), (255, 255, 255)]
        iedge, istripe, ileg, ileg2, iwhite = 32, 33, 34, 35, 36
    else:
        iedge, istripe, ileg, ileg2, iwhite = 0, lstripe, 7, 8, 15
    px = [[None] * size for _ in range(size)]
    s = size / 32.0

    def box(x0, y0, x1, y1, c):
        for y in range(max(0, round(y0 * s)), min(size, max(round(y0 * s) + 1, round(y1 * s)))):
            for x in range(max(0, round(x0 * s)), min(size, max(round(x0 * s) + 1, round(x1 * s)))):
                px[y][x] = c(y) if callable(c) else c
    n = 5 if size >= 32 else 4
    for i in range(n):                          # the legs
        o = 6.5 + i * (17.0 / (n - 1))
        box(o, 1, o + 2, 31, ileg)
        box(1, o, 31, o + 2, ileg)
        box(o + 1.2, 1, o + 2, 31, ileg2)
        box(1, o + 1.2, 31, o + 2, ileg2)
    box(4, 4, 28, 28, iedge)
    if low:
        box(5, 5, 27, 27, lfill)
        box(5, 17, 27, 27, lshade)
    else:
        y0, y1 = round(5 * s), round(27 * s)
        box(5, 5, 27, 27, lambda y: 16 + (y - y0) * 15 // max(1, y1 - y0 - 1))
    # a white screen on the chip: a monitor's outline, and the stripe below
    box(8, 8, 24, 19, iwhite)
    box(9.5, 9.5, 22.5, 17.5, iedge if low else 32)
    box(14, 19, 18, 21, iwhite)
    box(9, 23, 23, 25, istripe)
    return px, pal


def image(size, theme, bpp):
    px, pal = draw(size, theme, bpp == 4)
    n = 1 << bpp
    pal = (pal + [(0, 0, 0)] * n)[:n]
    head = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, bpp, 0, 0, 0, 0, 0, 0)
    d = head + b"".join(struct.pack("BBBB", b, g, r, 0) for r, g, b in pal)
    for row in reversed(px):
        v = [0 if p is None else p for p in row]
        if bpp == 8:
            l = bytes(v)
        else:
            l = bytes((v[i] << 4) | v[i + 1] for i in range(0, size, 2))
        d += l + b"\0" * (-len(l) % 4)
    for row in reversed(px):
        m = 0
        for p in row:
            m = (m << 1) | (p is None)
        l = m.to_bytes(size // 8, "big")
        d += l + b"\0" * (-len(l) % 4)
    return d


def icon(vendor, old=False):
    t = THEMES[vendor]
    kinds = [(32, 4)] if old else [(32, 4), (16, 4), (48, 8), (32, 8), (16, 8)]
    imgs = [image(s, t, b) for s, b in kinds]
    off = 6 + 16 * len(kinds)
    d = struct.pack("<HHH", 0, 1, len(kinds))
    for (s, b), im in zip(kinds, imgs):
        d += struct.pack("<BBBBHHII", s, s, 16 if b == 4 else 0, 0, 1, b, len(im), off)
        off += len(im)
    return d + b"".join(imgs)


if __name__ == "__main__":
    with open(sys.argv[2], "wb") as f:
        f.write(icon(int(sys.argv[1]), len(sys.argv) > 3))
