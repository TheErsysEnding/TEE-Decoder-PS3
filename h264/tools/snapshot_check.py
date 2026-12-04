#!/usr/bin/env python3
"""Compares a TEE Decoder screen snapshot (snapshot-<run>-out<N>-pic<M>.ppm: the TV picture after the RSX's
colour conversion, every step-th pixel) with ffmpeg's decode of the same output picture converted to RGB
(BT.709, limited range). The display path is only meant to look right - chroma upsampling and rounding
differ - so this prints the mean difference per channel and the PSNR; a wrong colour matrix, a swapped
plane or a shifted texture shows up as a large difference.

snapshot_check.py snapshot.ppm stream.264 [step]"""
import math
import re
import subprocess
import sys


def read_ppm(path):
    data = open(path, 'rb').read()
    m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+(\d+)\s', data)
    w, h = int(m.group(1)), int(m.group(2))
    return w, h, data[m.end():m.end() + w * h * 3]


def main():
    snap, stream = sys.argv[1], sys.argv[2]
    step = int(sys.argv[3]) if len(sys.argv) > 3 else 2
    out = int(re.search(r'out(\d+)', snap).group(1))
    w, h, got = read_ppm(snap)
    cmd = ['ffmpeg', '-v', 'error', '-i', stream, '-vf',
           'select=eq(n\\,%d),scale=in_color_matrix=bt709:in_range=tv:out_range=pc:flags=bilinear,format=rgb24' % out,
           '-frames:v', '1', '-f', 'rawvideo', '-']
    ref = subprocess.run(cmd, check=True, capture_output=True).stdout
    fw = 1920
    sums = [0, 0, 0]
    sq = 0
    n = 0
    worst = 0
    for y in range(h):
        for x in range(w):
            g = got[(y * w + x) * 3:(y * w + x) * 3 + 3]
            r = ref[((y * step) * fw + x * step) * 3:((y * step) * fw + x * step) * 3 + 3]
            for c in range(3):
                d = g[c] - r[c]
                sums[c] += abs(d)
                sq += d * d
                worst = max(worst, abs(d))
            n += 1
    mse = sq / (3 * n)
    psnr = 99.0 if mse == 0 else 10 * math.log10(255 * 255 / mse)
    print('%s vs ffmpeg output picture %d: mean |diff| R %.2f G %.2f B %.2f, worst %d, PSNR %.1f dB'
          % (snap, out, sums[0] / n, sums[1] / n, sums[2] / n, worst, psnr))


if __name__ == '__main__':
    main()
