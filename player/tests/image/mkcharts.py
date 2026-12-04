#!/usr/bin/env python3
"""mkcharts.py - the test charts and hand-made test files of the TEE Media Player PS3's picture module (leaf 2.6).

Standard library only; run with python3 -I. Called by player/tools/media/mkimages.sh.

  chart W H OUT [--kind K] [--orient O] [--filters] [--interlace] [--idat N]
        a test chart W x H (as displayed) drawn so that a wrong display shows at a glance - colour bars (primaries,
        secondaries, white, black), a gray ramp 0..255, a 1-pixel checkerboard, a 1-pixel grid, a 1-pixel border in
        its own colour on every edge (top red, right green, bottom blue, left yellow), big corner markers (top left
        orange, top right sky blue, bottom left purple, bottom right white, each with a black core), arrows with the
        words OBEN / UNTEN / LINKS / RECHTS, circles (the aspect ratio) - as PNG (OUT *.png) or BMP (*.bmp).
        --orient O stores the chart turned the other way round, so that a viewer that applies EXIF orientation O
        shows it upright again (the JPEG of it gets its APP1 from the exif command). A text file OUT.chart lists the
        markers (upright coordinates and colours) for the tests.
        K for PNG: rgb rgba gray graya pal paltrns rgb16 rgba16 gray16 gray1 gray2 gray4 (default rgb);
        for BMP: bmp24 bmp24td (top-down rows) bmp32 (alpha, BITMAPV5HEADER with masks) bmp8 (palette) bmp16 (565)
  exif IN.jpg OUT.jpg ORIENT [--order II|MM] [--style min|full|afterjfif|badorder|badmagic|badifd|cut|badvalue|badtype]
        a copy of a JPEG with an APP1 Exif segment (TIFF in the byte order given, IFD0 with tag 0x0112 = ORIENT)
        inserted after SOI (afterjfif: after the JFIF APP0). The bad styles must read as orientation 1.
  bigapp IN.jpg OUT.jpg KB      a copy with an APP2 segment of KB kilobytes (filler) before the frame header
  patchsof IN.jpg OUT.jpg W H   a copy whose frame header claims W x H
  truncate IN OUT FRACTION      the first FRACTION of IN
  corrupt IN OUT SEED N         IN with N bytes changed (after the first 2 KB), pseudo-randomly by SEED
  pngbomb OUT W H MB            a PNG claiming W x H (RGB) whose zlib data inflate to MB megabytes
  pngbig OUT W H                a PNG header claiming W x H with one tiny IDAT (a pixel bomb)
  pngidatlie OUT W H MB         a PNG of W x H (RGB) whose IDAT chunk claims MB megabytes and holds 4 KB at most (the file
                                ends there): a reader that sizes its buffer by the claim takes MB megabytes
  fake OUT KIND                 the first bytes of a format the player does not read (webp, heic, avif, tiff, text)
  pngchunk IN.png OUT.png KB    a copy with a zTXt chunk of KB kilobytes before IDAT
"""
import math
import random
import struct
import sys
import zlib

# ---- the font: 5 x 7, only the letters the words need ------------------------------------------------------------
FONT = {
    'O': [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'B': ["####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."],
    'E': ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
    'N': ["#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"],
    'U': ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    'T': ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    'L': ["#....", "#....", "#....", "#....", "#....", "#....", "#####"],
    'I': [".###.", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."],
    'K': ["#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"],
    'S': [".####", "#....", "#....", ".###.", "....#", "....#", "####."],
    'R': ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
    'C': [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    'H': ["#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
}

RED, GREEN, BLUE, YELLOW = (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)
CYAN, MAGENTA, WHITE, BLACK = (0, 255, 255), (255, 0, 255), (255, 255, 255), (0, 0, 0)
ORANGE, SKY, PURPLE = (255, 128, 0), (0, 160, 255), (160, 0, 255)
BG = (40, 44, 52)
TEXT = (250, 250, 250)
ARROW = (255, 220, 0)
BARS = [WHITE, YELLOW, CYAN, GREEN, MAGENTA, RED, BLUE, BLACK]


def px(c, a=255):
    return bytes((c[0], c[1], c[2], a))


class Chart:
    """The upright chart, drawn row by row (RGBA, 8 bits); geometry from the size only."""

    def __init__(self, w, h, ramp_levels=256, alpha=False, garbage=True, alpha_levels=256):
        self.w, self.h, self.alpha = w, h, alpha
        self.alpha_levels = alpha_levels
        s = min(w, h)
        self.s = s
        self.m = max(2, s // 8)                    # corner marker side
        self.core = max(0, self.m // 3)            # its black core
        self.big = s >= 48                         # room for the rest
        W, H = w, h
        self.bar = (int(0.15 * W), int(0.85 * W), int(0.22 * H), int(0.36 * H))
        self.ramp = (int(0.15 * W), int(0.85 * W), int(0.38 * H), int(0.46 * H))
        self.chk = (int(0.15 * W), int(0.33 * W), int(0.56 * H), int(0.76 * H))
        self.grid = (int(0.36 * W), int(0.54 * W), int(0.56 * H), int(0.76 * H))
        # circles: (cx, cy, r, stroke or 0 = filled, colour)
        r = max(2, int(0.12 * s))
        self.circles = [(int(0.72 * W), int(0.68 * H), r, max(1, s // 160), WHITE),
                        (int(0.72 * W), int(0.68 * H), max(1, r // 3), 0, RED),
                        (W // 2, H // 2, max(3, int(0.42 * s)), max(1, s // 240), CYAN)]
        # ramp bytes
        x0, x1 = self.ramp[0], self.ramp[1]
        n = max(1, x1 - x0)
        row = bytearray()
        for x in range(n):
            v = (x * 256) // n if n > 1 else 0
            v = min(255, v)
            if ramp_levels < 256:
                step = 256 // ramp_levels
                v = (v // step) * step + step // 2
            row += px((v, v, v))
        self.ramp_row = bytes(row)
        cw = max(0, self.chk[1] - self.chk[0])
        self.chk_rows = (b"".join(px(WHITE) if (x & 1) == 0 else px(BLACK) for x in range(cw)),
                         b"".join(px(BLACK) if (x & 1) == 0 else px(WHITE) for x in range(cw)))
        gw = max(0, self.grid[1] - self.grid[0])
        self.grid_rows = (px(BLACK) * gw,
                          b"".join(px(BLACK) if x % 4 == 0 else px(WHITE) for x in range(gw)))
        # arrows and words: scale of the font's dots
        self.fs = max(1, s // 160)
        fs = self.fs
        self.labels = []
        self.arrows = []
        if self.big:
            al = max(6, int(0.12 * s))             # arrow length
            aw = max(2, al // 3)                   # head half width
            t = max(1, al // 10)                   # shaft half thickness
            cx, cy = W // 2, H // 2
            # up, at the top centre: apex at y = m + 2
            self.arrows.append(('up', cx, self.m + 2, al, aw, t))
            self.labels.append(("OBEN", cx + aw + 2 * fs, self.m + 2))
            # down, at the bottom centre
            self.arrows.append(('down', cx, H - 1 - self.m - 2, al, aw, t))
            self.labels.append(("UNTEN", cx + aw + 2 * fs, H - 1 - self.m - 2 - 7 * fs))
            # left, at the middle left; right, at the middle right
            self.arrows.append(('left', self.m + 2, cy, al, aw, t))
            self.labels.append(("LINKS", self.m + 2 + al + 2 * fs, cy - (7 * fs) // 2))
            self.arrows.append(('right', W - 1 - self.m - 2, cy, al, aw, t))
            self.labels.append(("RECHTS", W - 1 - self.m - 2 - al - 2 * fs - 6 * 6 * fs + fs, cy - (7 * fs) // 2))
        self.garbage = garbage
        self.rng = random.Random(w * 7919 + h)

    def markers(self):
        """(name, x, y, colour) of the corner markers' centres, upright."""
        m, w, h = self.m, self.w, self.h
        c = 2 + m // 2
        out = [("TL", c, c, ORANGE), ("TR", w - 1 - c, c, SKY), ("BL", c, h - 1 - c, PURPLE),
               ("BR", w - 1 - c, h - 1 - c, WHITE)]
        if self.core:   # the centre is the black core: report a point in the coloured ring instead
            d = m // 2 - (m - self.core) // 4
            out = [(n, x + (d if x < w // 2 else -d), y, col) for (n, x, y, col) in out]
        return out

    @staticmethod
    def _fill(row, x0, x1, c):
        if x1 > x0:
            row[4 * x0:4 * x1] = c * (x1 - x0)

    def row(self, y):
        w, h = self.w, self.h
        row = bytearray(px(BG) * w)
        if self.big:
            bx0, bx1, by0, by1 = self.bar
            if by0 <= y < by1 and bx1 > bx0:
                n = bx1 - bx0
                for i, c in enumerate(BARS):
                    self._fill(row, bx0 + n * i // 8, bx0 + n * (i + 1) // 8, px(c))
            rx0, rx1, ry0, ry1 = self.ramp
            if ry0 <= y < ry1 and rx1 > rx0:
                row[4 * rx0:4 * rx1] = self.ramp_row
            cx0, cx1, cy0, cy1 = self.chk
            if cy0 <= y < cy1 and cx1 > cx0:
                row[4 * cx0:4 * cx1] = self.chk_rows[(y - cy0) & 1]
            gx0, gx1, gy0, gy1 = self.grid
            if gy0 <= y < gy1 and gx1 > gx0:
                row[4 * gx0:4 * gx1] = self.grid_rows[0 if (y - gy0) % 4 == 0 else 1]
            for (cx, cy, r, st, col) in self.circles:
                dy = y - cy
                if dy * dy > r * r:
                    continue
                dx = math.isqrt(r * r - dy * dy)
                lo, hi = max(0, cx - dx), min(w - 1, cx + dx)
                if st == 0:
                    self._fill(row, lo, hi + 1, px(col))
                else:
                    ri = r - st
                    if ri > 0 and dy * dy <= ri * ri:
                        di = math.isqrt(ri * ri - dy * dy)
                        self._fill(row, lo, max(lo, cx - di), px(col))
                        self._fill(row, min(hi + 1, cx + di + 1), hi + 1, px(col))
                    else:
                        self._fill(row, lo, hi + 1, px(col))
            for (kind, ax, ay, al, aw, t) in self.arrows:
                self._arrow_row(row, y, kind, ax, ay, al, aw, t)
            if self.s >= 160:                  # (smaller: the words would only be noise)
                for (text, tx, ty) in self.labels:
                    self._text_row(row, y, text, tx, ty)
        # corner markers
        m, core = self.m, self.core
        for (mx, my) in ((2, 2), (w - 2 - m, 2), (2, h - 2 - m), (w - 2 - m, h - 2 - m)):
            if my <= y < my + m and mx >= 0 and mx + m <= w:
                col = ORANGE if (mx, my) == (2, 2) else SKY if my == 2 else PURPLE if mx == 2 else WHITE
                self._fill(row, mx, mx + m, px(col))
                c0 = (m - core) // 2
                if core and my + c0 <= y < my + c0 + core:
                    self._fill(row, mx + c0, mx + c0 + core, px(BLACK))
        # alpha regions
        if self.alpha:
            self._alpha_row(row, y)
        # the border: top red, bottom blue, left yellow, right green
        if y == 0:
            row[:] = px(RED) * w
        elif y == h - 1:
            row[:] = px(BLUE) * w
        else:
            row[0:4] = px(YELLOW)
            row[4 * (w - 1):4 * w] = px(GREEN)
        return row

    def _a(self, a):
        if self.alpha_levels >= 256:
            return a
        k = self.alpha_levels - 1
        return ((a * k + 127) // 255) * 255 // k

    def _alpha_row(self, row, y):
        w, h = self.w, self.h
        # lower left quarter: alpha falls 255 -> 0 to the right; a fully transparent box with odd colours under it
        if h // 2 <= y < h - 1 and w > 4:
            x0, x1 = 1, max(2, w // 2)
            n = x1 - x0
            for x in range(x0, x1):
                row[4 * x + 3] = self._a(255 - (255 * (x - x0)) // max(1, n - 1))
        ty0, ty1 = int(0.80 * h), int(0.92 * h)
        tx0, tx1 = int(0.74 * w), int(0.88 * w)
        if ty0 <= y < ty1 and tx1 > tx0:
            for x in range(tx0, tx1):
                if self.garbage:
                    v = self.rng.randrange(256)
                    row[4 * x:4 * x + 4] = bytes((v, 255 - v, (v * 7) & 255, 0))
                else:
                    row[4 * x:4 * x + 4] = bytes((255, 0, 255, 0))
        # half transparent band at the top right
        if int(0.05 * h) <= y < int(0.18 * h):
            for x in range(int(0.55 * w), int(0.85 * w)):
                row[4 * x + 3] = self._a(128)

    def _arrow_row(self, row, y, kind, ax, ay, al, aw, t):
        w = self.w
        hl = max(2, al // 2)                     # head length
        c = px(ARROW)
        if kind in ('up', 'down'):
            d = y - ay if kind == 'up' else ay - y
            if 0 <= d < hl:
                half = (d * aw) // hl
                self._fill(row, max(0, ax - half), min(w, ax + half + 1), c)
            elif hl <= d < al:
                self._fill(row, max(0, ax - t), min(w, ax + t + 1), c)
        else:
            dy = abs(y - ay)
            if dy <= aw:
                # head: columns where the head's half height >= dy
                start = (dy * hl) // max(1, aw)
                if kind == 'left':
                    self._fill(row, max(0, ax + start), min(w, ax + hl), c)
                else:
                    self._fill(row, max(0, ax - hl + 1), min(w, ax - start + 1), c)
            if dy <= t:
                if kind == 'left':
                    self._fill(row, max(0, ax + hl), min(w, ax + al), c)
                else:
                    self._fill(row, max(0, ax - al + 1), min(w, ax - hl + 1), c)

    def _text_row(self, row, y, text, tx, ty):
        fs = self.fs
        if not (ty <= y < ty + 7 * fs):
            return
        gy = (y - ty) // fs
        x = tx
        c = px(TEXT)
        for ch in text:
            g = FONT.get(ch)
            if g:
                bits = g[gy]
                for i, b in enumerate(bits):
                    if b == '#':
                        x0 = x + i * fs
                        if 0 <= x0 and x0 + fs <= self.w:
                            self._fill(row, x0, x0 + fs, c)
            x += 6 * fs


# ---- orientation: stored = inverse of the display transform -------------------------------------------------------
def stored_size(w, h, o):
    return (h, w) if o >= 5 else (w, h)


def stored_rows(chart, o):
    """The rows of the chart as stored for EXIF orientation o (a viewer applying o shows the chart upright)."""
    W, H = chart.w, chart.h
    if o == 1:
        for y in range(H):
            yield chart.row(y)
        return
    if o in (2, 3, 4):
        rows = [chart.row(y) for y in range(H)]
        order = range(H - 1, -1, -1) if o in (3, 4) else range(H)
        for y in order:
            r = rows[y]
            if o in (2, 3):
                r = b"".join(r[4 * x:4 * x + 4] for x in range(W - 1, -1, -1))
            yield bytearray(r)
        return
    # 5 - 8: the displayed pixel (X, Y) came from stored (x, y) with
    #   5: X = y, Y = x            6: X = H'-1-y, Y = x     7: X = H'-1-y, Y = W'-1-x     8: X = y, Y = W'-1-x
    # where the stored picture is W' x H' = H x W (W, H the displayed size). So stored (x, y) = displayed (X, Y) with
    #   5: X = y, Y = x; 6: X = W-1-y, Y = x; 7: X = W-1-y, Y = H-1-x; 8: X = y, Y = H-1-x
    rows = [chart.row(Y) for Y in range(H)]
    sw, sh = H, W
    for y in range(sh):
        out = bytearray(4 * sw)
        X = y if o in (5, 8) else W - 1 - y
        for x in range(sw):
            Y = x if o in (5, 6) else H - 1 - x
            out[4 * x:4 * x + 4] = rows[Y][4 * X:4 * X + 4]
        yield out


# ---- PNG ------------------------------------------------------------------------------------------------------------
def png_chunk(t, data):
    c = struct.pack(">I", len(data)) + t + data
    return c + struct.pack(">I", zlib.crc32(t + data) & 0xffffffff)


def luma(r, g, b):
    return (77 * r + 150 * g + 29 * b + 128) >> 8


def convert_row(rgba, kind, y, palette):
    """An RGBA row in the PNG sample layout of kind (no filter byte)."""
    n = len(rgba) // 4
    if kind == 'rgb':
        out = bytearray(3 * n)
        out[0::3] = rgba[0::4]
        out[1::3] = rgba[1::4]
        out[2::3] = rgba[2::4]
        return bytes(out)
    if kind == 'rgba':
        return bytes(rgba)
    if kind in ('gray', 'graya', 'gray1', 'gray2', 'gray4', 'gray16'):
        g = bytes(luma(rgba[4 * i], rgba[4 * i + 1], rgba[4 * i + 2]) for i in range(n))
        if kind == 'gray':
            return g
        if kind == 'graya':
            out = bytearray(2 * n)
            out[0::2] = g
            out[1::2] = rgba[3::4]
            return bytes(out)
        if kind == 'gray16':
            out = bytearray(2 * n)
            for i in range(n):
                out[2 * i] = g[i]
                out[2 * i + 1] = (i * 37 + y * 11) & 255
            return bytes(out)
        bits = {'gray1': 1, 'gray2': 2, 'gray4': 4}[kind]
        out = bytearray((n * bits + 7) // 8)
        for i in range(n):
            v = g[i] >> (8 - bits)
            pos = i * bits
            out[pos // 8] |= v << (8 - bits - pos % 8)
        return bytes(out)
    if kind in ('rgb16', 'rgba16'):
        ch = 3 if kind == 'rgb16' else 4
        out = bytearray(2 * ch * n)
        for i in range(n):
            for c in range(ch):
                out[2 * (ch * i + c)] = rgba[4 * i + c]
                out[2 * (ch * i + c) + 1] = (i * 37 + y * 11 + c * 5) & 255
        return bytes(out)
    if kind in ('pal', 'paltrns'):
        idx = bytearray(n)
        for i in range(n):
            key = bytes(rgba[4 * i:4 * i + 4]) if kind == 'paltrns' else bytes(rgba[4 * i:4 * i + 3])
            idx[i] = palette[key]
        return bytes(idx)
    raise SystemExit("unknown png kind " + kind)


def png_filter(raw, prev, bpp, ft):
    """PNG filter ft of one row (raw, the row above prev; bytes per pixel bpp)."""
    if ft == 0:
        return raw
    out = bytearray(len(raw))
    for i in range(len(raw)):
        a = raw[i - bpp] if i >= bpp else 0
        b = prev[i] if prev else 0
        c = prev[i - bpp] if prev and i >= bpp else 0
        if ft == 1:
            p = a
        elif ft == 2:
            p = b
        elif ft == 3:
            p = (a + b) // 2
        else:
            pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
            p = a if pa <= pb and pa <= pc else b if pb <= pc else c
        out[i] = (raw[i] - p) & 255
    return bytes(out)


def write_png(path, w, h, rows, kind, filters=False, interlace=False, idat=1 << 20, chunk_before=None):
    color = {'rgb': 2, 'rgba': 6, 'gray': 0, 'graya': 4, 'pal': 3, 'paltrns': 3, 'rgb16': 2, 'rgba16': 6,
             'gray16': 0, 'gray1': 0, 'gray2': 0, 'gray4': 0}[kind]
    depth = {'rgb16': 16, 'rgba16': 16, 'gray16': 16, 'gray1': 1, 'gray2': 2, 'gray4': 4}.get(kind, 8)
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    bpp = max(1, channels * depth // 8)
    palette = None
    plte = trns = b""
    rows = list(rows) if (kind in ('pal', 'paltrns') or interlace) else rows
    if kind in ('pal', 'paltrns'):
        palette = {}
        for r in rows:
            for i in range(len(r) // 4):
                key = bytes(r[4 * i:4 * i + 4]) if kind == 'paltrns' else bytes(r[4 * i:4 * i + 3])
                if key not in palette:
                    palette[key] = len(palette)
        if len(palette) > 256:
            raise SystemExit("%s: %d colours for a palette" % (path, len(palette)))
        keys = sorted(palette, key=palette.get)
        plte = b"".join(k[:3] for k in keys)
        if kind == 'paltrns':
            trns = bytes(k[3] for k in keys)
    comp = zlib.compressobj(6)
    data = bytearray()
    out = bytearray()

    def emit(b):
        data.extend(comp.compress(b))

    if not interlace:
        prev = None
        for y, r in enumerate(rows):
            raw = convert_row(r, kind, y, palette)
            ft = (y % 5) if filters else 0
            emit(bytes((ft,)) + png_filter(raw, prev, bpp, ft))
            prev = raw
    else:
        xo, yo = [0, 4, 0, 2, 0, 1, 0], [0, 0, 4, 0, 2, 0, 1]
        xs, ys = [8, 8, 4, 4, 2, 2, 1], [8, 8, 8, 4, 4, 2, 2]
        for p in range(7):
            pw = (w - xo[p] + xs[p] - 1) // xs[p]
            ph = (h - yo[p] + ys[p] - 1) // ys[p]
            if pw <= 0 or ph <= 0:
                continue
            prev = None
            for j in range(ph):
                y = yo[p] + j * ys[p]
                r = rows[y]
                sub = b"".join(bytes(r[4 * x:4 * x + 4]) for x in range(xo[p], w, xs[p]))
                raw = convert_row(sub, kind, y, palette)
                ft = (j % 5) if filters else 0
                emit(bytes((ft,)) + png_filter(raw, prev, bpp, ft))
                prev = raw
    data.extend(comp.flush())
    out += b"\x89PNG\r\n\x1a\n"
    out += png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, color, 0, 0, 1 if interlace else 0))
    if chunk_before:
        out += chunk_before
    if plte:
        out += png_chunk(b"PLTE", plte)
    if trns:
        out += png_chunk(b"tRNS", trns)
    for i in range(0, len(data), idat):
        out += png_chunk(b"IDAT", bytes(data[i:i + idat]))
    out += png_chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(out)


# ---- BMP ------------------------------------------------------------------------------------------------------------
def write_bmp(path, w, h, rows, kind):
    rows = list(rows)
    if kind in ('bmp24', 'bmp24td'):
        stride = (3 * w + 3) & ~3
        body = bytearray()
        order = range(h) if kind == 'bmp24td' else range(h - 1, -1, -1)
        for y in order:
            r = rows[y]
            line = bytearray(stride)
            line[0:3 * w:3] = r[2::4]
            line[1:3 * w:3] = r[1::4]
            line[2:3 * w:3] = r[0::4]
            body += line
        hdr = struct.pack("<IiiHHIIiiII", 40, w, -h if kind == 'bmp24td' else h, 1, 24, 0, len(body), 2835, 2835, 0, 0)
        off = 14 + len(hdr)
    elif kind == 'bmp16':
        stride = (2 * w + 3) & ~3
        body = bytearray()
        for y in range(h - 1, -1, -1):
            r = rows[y]
            line = bytearray(stride)
            for x in range(w):
                v = (r[4 * x] >> 3) << 11 | (r[4 * x + 1] >> 2) << 5 | (r[4 * x + 2] >> 3)
                line[2 * x:2 * x + 2] = struct.pack("<H", v)
            body += line
        hdr = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 16, 3, len(body), 2835, 2835, 0, 0)
        hdr += struct.pack("<III", 0xF800, 0x07E0, 0x001F)
        off = 14 + len(hdr)
    elif kind == 'bmp32':
        body = bytearray()
        for y in range(h - 1, -1, -1):
            r = rows[y]
            line = bytearray(4 * w)
            line[0::4] = r[2::4]
            line[1::4] = r[1::4]
            line[2::4] = r[0::4]
            line[3::4] = r[3::4]
            body += line
        # BITMAPV5HEADER, BI_BITFIELDS with an alpha mask
        hdr = struct.pack("<IiiHHIIiiII", 124, w, h, 1, 32, 3, len(body), 2835, 2835, 0, 0)
        hdr += struct.pack("<IIII", 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
        hdr += b"BGRs" + bytes(36) + struct.pack("<III", 0, 0, 0) + struct.pack("<IIII", 4, 0, 0, 0)
        off = 14 + len(hdr)
    elif kind == 'bmp8':
        pal = {}
        for r in rows:
            for x in range(w):
                k = bytes(r[4 * x:4 * x + 3])
                if k not in pal:
                    pal[k] = len(pal)
        if len(pal) > 256:
            raise SystemExit("%s: %d colours for an 8-bit BMP" % (path, len(pal)))
        keys = sorted(pal, key=pal.get)
        ptab = b"".join(bytes((k[2], k[1], k[0], 0)) for k in keys)
        stride = (w + 3) & ~3
        body = bytearray()
        for y in range(h - 1, -1, -1):
            r = rows[y]
            line = bytearray(stride)
            for x in range(w):
                line[x] = pal[bytes(r[4 * x:4 * x + 3])]
            body += line
        hdr = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 8, 0, len(body), 2835, 2835, len(keys), 0) + ptab
        off = 14 + len(hdr)
    else:
        raise SystemExit("unknown bmp kind " + kind)
    fh = b"BM" + struct.pack("<IHHI", off + len(body), 0, 0, off)
    with open(path, "wb") as f:
        f.write(fh + hdr + body)


# ---- JPEG surgery ------------------------------------------------------------------------------------------------
def segments(data):
    """(marker, start, end) of the segments before the first scan, start at the 0xFF."""
    out = []
    i = 2
    while i + 4 <= len(data):
        if data[i] != 0xff:
            break
        m = data[i + 1]
        n = struct.unpack(">H", data[i + 2:i + 4])[0]
        out.append((m, i, i + 2 + n))
        if m == 0xda:
            break
        i += 2 + n
    return out


def exif_app1(orient, order, style):
    le = order == 'II'
    E = '<' if le else '>'

    def u16(v):
        return struct.pack(E + 'H', v)

    def u32(v):
        return struct.pack(E + 'I', v)

    head = (b"II*\x00" if le else b"MM\x00*")
    if style == 'badorder':
        head = b"XX*\x00"
    if style == 'badmagic':
        head = (b"II+\x00" if le else b"MM\x00+")
    otype = 2 if style == 'badtype' else 3
    oval = 9 if style == 'badvalue' else orient
    if style == 'full':
        # IFD0: Make, Model, Orientation, XResolution, YResolution, ResolutionUnit, Software, ExifIFD; data after it
        make, model, soft = b"TEE Kamera\x00", b"Testchart 3000\x00", b"mkcharts.py\x00"
        n = 8
        data_off = 8 + 2 + 12 * n + 4
        data = bytearray()

        def put(b):
            o = data_off + len(data)
            data.extend(b)
            if len(data) & 1:
                data.append(0)
            return o
        ents = [(0x010f, 2, len(make), u32(put(make))),
                (0x0110, 2, len(model), u32(put(model))),
                (0x0112, otype, 1, u16(oval) + b"\x00\x00"),
                (0x011a, 5, 1, u32(put(u32(72) + u32(1)))),
                (0x011b, 5, 1, u32(put(u32(72) + u32(1)))),
                (0x0128, 3, 1, u16(2) + b"\x00\x00"),
                (0x0131, 2, len(soft), u32(put(soft)))]
        exif_ifd = put(u16(1) + u16(0x9000) + u16(7) + u32(4) + b"0232" + u32(0))
        ents.append((0x8769, 4, 1, u32(exif_ifd)))
        ifd = u16(n) + b"".join(u16(t) + u16(ty) + u32(c) + v for (t, ty, c, v) in ents) + u32(0)
        tiff = head + u32(8) + ifd + bytes(data)
    else:
        ifd_off = 0xFFFFFF00 if style == 'badifd' else 8
        ent = u16(0x0112) + u16(otype) + u32(1) + u16(oval) + b"\x00\x00"
        tiff = head + u32(ifd_off) + u16(1) + ent + u32(0)
        if style == 'cut':
            tiff = tiff[:8 + 2 + 6]          # the entry cut off
    payload = b"Exif\x00\x00" + tiff
    return b"\xff\xe1" + struct.pack(">H", len(payload) + 2) + payload


def cmd_exif(a):
    src, dst, orient = a[0], a[1], int(a[2])
    order, style = 'II', 'min'
    i = 3
    while i < len(a):
        if a[i] == '--order':
            order = a[i + 1]
            i += 2
        elif a[i] == '--style':
            style = a[i + 1]
            i += 2
        else:
            raise SystemExit("exif: unknown " + a[i])
    data = open(src, "rb").read()
    app1 = exif_app1(orient, order, style)
    segs = segments(data)
    at = 2
    if style == 'afterjfif':
        for (m, s, e) in segs:
            if m == 0xe0:
                at = e
                break
    out = data[:at] + app1 + data[at:]
    open(dst, "wb").write(out)


def cmd_bigapp(a):
    src, dst, kb = a[0], a[1], int(a[2])
    data = open(src, "rb").read()
    segs = []
    total = kb * 1024
    rng = random.Random(kb)
    while total > 0:
        n = min(total, 65000)
        body = b"ICC_PROFILE\x00" + bytes(rng.randrange(256) for _ in range(n))
        segs.append(b"\xff\xe2" + struct.pack(">H", len(body) + 2) + body)
        total -= n
    open(dst, "wb").write(data[:2] + b"".join(segs) + data[2:])


def cmd_patchsof(a):
    src, dst, w, h = a[0], a[1], int(a[2]), int(a[3])
    data = bytearray(open(src, "rb").read())
    for (m, s, e) in segments(data):
        if m in (0xc0, 0xc1, 0xc2):
            data[s + 5:s + 7] = struct.pack(">H", h)
            data[s + 7:s + 9] = struct.pack(">H", w)
            break
    else:
        raise SystemExit("patchsof: no frame header")
    open(dst, "wb").write(data)


def cmd_truncate(a):
    data = open(a[0], "rb").read()
    n = int(len(data) * float(a[2]))
    open(a[1], "wb").write(data[:n])


def cmd_corrupt(a):
    data = bytearray(open(a[0], "rb").read())
    rng = random.Random(int(a[2]))
    for _ in range(int(a[3])):
        i = rng.randrange(min(2048, len(data) - 1), len(data))
        data[i] = rng.randrange(256)
    open(a[1], "wb").write(data)


def cmd_pngbomb(a):
    path, w, h, mb = a[0], int(a[1]), int(a[2]), int(a[3])
    comp = zlib.compressobj(9)
    chunk = bytes(1 << 20)
    data = bytearray()
    for _ in range(mb):
        data += comp.compress(chunk)
    data += comp.flush()
    out = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    out += png_chunk(b"IDAT", bytes(data)) + png_chunk(b"IEND", b"")
    open(path, "wb").write(out)


def cmd_pngbig(a):
    path, w, h = a[0], int(a[1]), int(a[2])
    data = zlib.compress(bytes(4 * (3 * w + 1)))
    out = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    out += png_chunk(b"IDAT", data) + png_chunk(b"IEND", b"")
    open(path, "wb").write(out)


def cmd_pngidatlie(a):
    path, w, h, mb = a[0], int(a[1]), int(a[2]), int(a[3])
    data = zlib.compress(bytes((3 * w + 1) * h))[:4096]
    out = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    out += struct.pack(">I", mb << 20) + b"IDAT" + data
    open(path, "wb").write(out)


def cmd_fake(a):
    path, kind = a[0], a[1]
    body = {
        'webp': b"RIFF" + struct.pack("<I", 1000) + b"WEBPVP8 " + bytes(200),
        'heic': struct.pack(">I", 24) + b"ftypheic" + b"\x00\x00\x00\x00mif1heic" + bytes(200),
        'avif': struct.pack(">I", 24) + b"ftypavif" + b"\x00\x00\x00\x00mif1avif" + bytes(200),
        'text': b"Das ist kein Bild, nur Text mit der Endung .jpg\n" * 20,
    }[kind]
    open(path, "wb").write(body)


def cmd_pngchunk(a):
    src, dst, kb = a[0], a[1], int(a[2])
    data = open(src, "rb").read()
    rng = random.Random(kb + 1)
    text = b"Comment\x00\x00" + zlib.compress(bytes(rng.randrange(256) for _ in range(kb * 1024)), 0)
    ihdr_end = 8 + 25
    open(dst, "wb").write(data[:ihdr_end] + png_chunk(b"zTXt", text) + data[ihdr_end:])


def cmd_chart(a):
    w, h, out = int(a[0]), int(a[1]), a[2]
    kind, orient, filters, interlace, idat = None, 1, False, False, 1 << 20
    i = 3
    while i < len(a):
        if a[i] == '--kind':
            kind = a[i + 1]
            i += 2
        elif a[i] == '--orient':
            orient = int(a[i + 1])
            i += 2
        elif a[i] == '--filters':
            filters = True
            i += 1
        elif a[i] == '--interlace':
            interlace = True
            i += 1
        elif a[i] == '--idat':
            idat = int(a[i + 1])
            i += 2
        else:
            raise SystemExit("chart: unknown " + a[i])
    is_bmp = out.endswith(".bmp")
    if kind is None:
        kind = 'bmp24' if is_bmp else 'rgb'
    alpha = kind in ('rgba', 'graya', 'paltrns', 'rgba16', 'bmp32')
    levels = 64 if kind in ('pal', 'paltrns', 'bmp8') else 256
    chart = Chart(w, h, ramp_levels=levels, alpha=alpha, garbage=kind not in ('paltrns',),
                  alpha_levels=8 if kind == 'paltrns' else 256)
    sw, sh = stored_size(w, h, orient)
    rows = stored_rows(chart, orient)
    if is_bmp:
        write_bmp(out, sw, sh, rows, kind)
    else:
        write_png(out, sw, sh, rows, kind, filters=filters, interlace=interlace, idat=idat)
    with open(out + ".chart", "w") as f:
        f.write("size %d %d\n" % (w, h))
        for (n, x, y, c) in chart.markers():
            f.write("marker %s %d %d %d %d %d %d\n" % (n, x, y, c[0], c[1], c[2], chart.m))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    cmd, a = sys.argv[1], sys.argv[2:]
    {'chart': cmd_chart, 'exif': cmd_exif, 'bigapp': cmd_bigapp, 'patchsof': cmd_patchsof,
     'truncate': cmd_truncate, 'corrupt': cmd_corrupt, 'pngbomb': cmd_pngbomb, 'pngbig': cmd_pngbig,
     'pngidatlie': cmd_pngidatlie, 'fake': cmd_fake, 'pngchunk': cmd_pngchunk}[cmd](a)


if __name__ == "__main__":
    main()
