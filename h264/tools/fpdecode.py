#!/usr/bin/env python3
"""Decodes an RSX fragment program as cgcomp writes it (.fpo): header and every instruction
(NV40 encoding, 16-bit halves of each word swapped), to check what the assembler made of the source."""
import struct, sys

OPS = {0: 'NOP', 1: 'MOV', 2: 'MUL', 3: 'ADD', 4: 'MAD', 5: 'DP3', 6: 'DP4', 8: 'MIN', 9: 'MAX', 0x17: 'TEX', 0x18: 'TXP'}
INPUTS = {0: 'WPOS', 1: 'COL0', 2: 'COL1', 3: 'FOGC'}

def sw(w):
    return ((w & 0xFFFF) << 16) | (w >> 16)

def src(v, inp):
    t = v & 3
    reg = (v >> 2) & 63
    swz = ''.join('xyzw'[(v >> (9 + 2 * k)) & 3] for k in range(4))
    neg = '-' if (v >> 17) & 1 else ''
    name = {0: 'R%d' % reg, 1: 'f[%s]' % inp, 2: 'const', 3: '?'}[t]
    return neg + name + '.' + swz

data = open(sys.argv[1], 'rb').read()
magic, _, nregs, nattr, nconst, ninsn, aoff, coff, uoff, ctrl, tcs, tc2, tc3, _ = struct.unpack('>HHHHHHIIIIHHHH', data[:36])
print('magic %04x regs %d attr %d const %d insn %d ucode at %d control %08x texcoords %04x 2D %04x 3D %04x'
      % (magic, nregs, nattr, nconst, ninsn, uoff, ctrl, tcs, tc2, tc3))
for k in range(ninsn):
    w = [sw(x) for x in struct.unpack('>4I', data[uoff + 16 * k: uoff + 16 * k + 16])]
    op = (w[0] >> 24) & 63
    out = (w[0] >> 1) & 63
    mask = ''.join('xyzw'[b] for b in range(4) if (w[0] >> (9 + b)) & 1)
    i = (w[0] >> 13) & 15
    inp = INPUTS.get(i, 'TEX%d' % (i - 4))
    unit = (w[0] >> 17) & 15
    end = ' END' if w[0] & 1 else ''
    half = 'H' if (w[0] >> 7) & 1 else 'R'
    n = 3 if op == 4 else 2 if op in (2, 3) else 1
    s = ', '.join(src(w[1 + j], inp) for j in range(n))
    extra = ' unit %d' % unit if op in (0x17, 0x18) else ''
    print('%2d %-4s %s%d.%s, %s%s%s' % (k, OPS.get(op, '0x%x' % op), half, out, mask, s, extra, end))
