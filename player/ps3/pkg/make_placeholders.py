#!/usr/bin/env python3
"""make_placeholders.py - the stand-in XMB images of the package (ICON0.PNG 320 x 176, PIC1.PNG 1920 x 1080) for
builds made before player/assets/gen has its own (leaf 1.1); player/ps3/Makefile takes assets/gen's when they are
there. In the design of player/docs/ARCHITECTURE.md: the background gradient #070B14 -> #0E1526, two soft glows (teal
#2DD4BF, violet #7C6CFF), a round play mark in the accent gradient and "TEE" in block letters. Python's standard library
only; the same bytes every run.

    python3 -I player/ps3/pkg/make_placeholders.py      (writes ICON0.PNG and PIC1.PNG next to this file)
"""
import math
import os
import struct
import zlib

BG_TOP = (0x07, 0x0B, 0x14)
BG_BOTTOM = (0x0E, 0x15, 0x26)
TEAL = (0x2D, 0xD4, 0xBF)
VIOLET = (0x7C, 0x6C, 0xFF)
WHITE = (0xF4, 0xF7, 0xFB)


def png(path, w, h, rows):
    def chunk(kind, data):
        c = struct.pack('>I', len(data)) + kind + data
        return c + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)
    raw = b''.join(b'\x00' + bytes(r) for r in rows)
    data = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
    with open(path, 'wb') as f:
        f.write(data)


def clamp01(v):
    return 0.0 if v < 0 else 1.0 if v > 1 else v


def mix(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def coverage_rect(x, y, r):
    """area of the pixel [x, x+1) x [y, y+1) inside the rectangle r = (x0, y0, x1, y1)"""
    cx = max(0.0, min(x + 1, r[2]) - max(x, r[0]))
    cy = max(0.0, min(y + 1, r[3]) - max(y, r[1]))
    return cx * cy


def letters(x0, y0, size):
    """'TEE' as rectangles: each letter size wide and tall, the stroke size / 5"""
    s = size / 5.0
    gap = size * 0.28
    rects = []
    # T
    rects.append((x0, y0, x0 + size, y0 + s))
    rects.append((x0 + (size - s) / 2, y0, x0 + (size + s) / 2, y0 + size))
    for k in (1, 2):                      # E, E
        lx = x0 + k * (size + gap)
        rects.append((lx, y0, lx + s, y0 + size))
        rects.append((lx, y0, lx + size * 0.82, y0 + s))
        rects.append((lx, y0 + (size - s) / 2, lx + size * 0.70, y0 + (size + s) / 2))
        rects.append((lx, y0 + size - s, lx + size * 0.82, y0 + size))
    return rects, 3 * size + 2 * gap


def image(w, h, mark_cx, mark_cy, mark_r, text_x, text_y, text_size):
    """the background, the glows, the play mark (a ring with a triangle) and the letters"""
    glows = [(w * 0.22, h * 0.30, max(w, h) * 0.42, TEAL), (w * 0.80, h * 0.78, max(w, h) * 0.45, VIOLET)]
    rects, _ = letters(text_x, text_y, text_size)
    # the triangle of the play mark, pointing right
    tr = mark_r * 0.46
    tri = [(mark_cx - tr * 0.55, mark_cy - tr), (mark_cx - tr * 0.55, mark_cy + tr), (mark_cx + tr * 0.95, mark_cy)]
    edges = []
    gx0, gy0 = sum(p[0] for p in tri) / 3, sum(p[1] for p in tri) / 3
    for i in range(3):
        (ax, ay), (bx, by) = tri[i], tri[(i + 1) % 3]
        nx, ny = by - ay, ax - bx
        n = math.hypot(nx, ny)
        e = (nx / n, ny / n, -(nx * ax + ny * ay) / n)
        if e[0] * gx0 + e[1] * gy0 + e[2] > 0:          # (the normal points outwards: the centre is inside, < 0)
            e = (-e[0], -e[1], -e[2])
        edges.append(e)
    rows = []
    for y in range(h):
        t = y / (h - 1)
        bg = mix(BG_TOP, BG_BOTTOM, t)
        row = bytearray()
        py = y + 0.5
        for x in range(w):
            px = x + 0.5
            c = bg
            for gx, gy, gr, gc in glows:                # soft glows, 18 % at the centre
                d = math.hypot(px - gx, py - gy) / gr
                if d < 1:
                    c = mix(c, gc, 0.18 * (1 - d) * (1 - d))
            # the ring: accent gradient teal -> violet along x
            d = math.hypot(px - mark_cx, py - mark_cy)
            ring = clamp01(mark_r * 0.12 - abs(d - mark_r * 0.88) + 0.5)
            if ring > 0:
                acc = mix(TEAL, VIOLET, clamp01((px - (mark_cx - mark_r)) / (2 * mark_r)))
                c = mix(c, acc, ring)
            sd = max(e[0] * px + e[1] * py + e[2] for e in edges)
            cov = clamp01(0.5 - sd)
            if cov > 0:
                c = mix(c, WHITE, cov)
            cov = sum(coverage_rect(x, y, r) for r in rects if r[0] < x + 1 and r[2] > x and r[1] < y + 1 and r[3] > y)
            if cov > 0:
                c = mix(c, WHITE, clamp01(cov))
            row += bytes(int(round(v)) for v in c)
        rows.append(row)
    return rows


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    # ICON0: the mark on the left, "TEE" on the right
    png(os.path.join(here, 'ICON0.PNG'), 320, 176, image(320, 176, 82, 88, 52, 156, 64, 44))
    # PIC1: a large, quiet mark on the right side, "TEE" on the left
    png(os.path.join(here, 'PIC1.PNG'), 1920, 1080, image(1920, 1080, 1460, 540, 210, 200, 470, 140))
    print('ICON0.PNG, PIC1.PNG written in', here)


if __name__ == '__main__':
    main()
