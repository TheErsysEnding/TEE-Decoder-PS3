#!/usr/bin/env python3
# pxemu.py - TEE HEVC: one job of the SPU pixel program (hevc/ps3/spu_pixel, the compiled ELF) in TEE VP9's SPU timing
# model, fast: the program runs from main() through its mailbox loop on a job that hevc/mac/spu_pixel_sim.c -dump
# wrote (DIR/job<N>.bin, .mem, .out), and the samples it writes into the picture must equal the Mac model's.
#
# The timing model is TEE VP9's (spusim.py of leaf 2.3.1 with p1emu.py's run loop, unchanged copies in this folder),
# instruction for instruction: in-order issue; two instructions issue in one cycle when the first is an even-pipe
# instruction at an address = 0 mod 8, the second the odd-pipe one after it, the second waits on no operand (ready by
# the first's issue) and does not read the first's result; latencies FX2 2, FX3 4, BO 4, FP7 7, SHUF 4, LS 6 (and the
# channel instructions), branches 1 (spusim.pipe_lat with p1emu's additions); a taken branch without a matching hint
# (or a hinted branch not taken) costs 18 cycles, a hint closer than 11 cycles to its branch the rest of those 11
# (the hint stays until the next one). Not modelled: instruction fetch, DMA timing (every DMA is done when issued,
# every tag is complete), the MFC queue. The decrementer runs at the cycles / 40 (channel 8 read, channel 7 write).
# The profile charges an instruction the cycles from its issue to the next issue (as fullemu3.py's prof).
# pxref.py runs the same job in TEE's Python model itself; pxtest.py compares the two (cycles, instructions, dual
# issues, branch penalties, stalls, per-function cycles) and this file's instructions against spusim's on random data.
#
# How it is fast: the program is disassembled once (spu-objdump, parsed as spusim.parse_dis does, pxjob.py) and every
# basic block - from an address a branch reaches (or the one after a branch) to the next branch - is compiled into one
# Python function the first time it runs: the instructions' semantics as expressions on 128-bit Python ints (SWAR for
# the lanes), the registers in local variables while the block runs, the timing model's issue times computed in the
# same code with the checks a block's own order makes unnecessary left out (an operand that is surely ready, a pair
# that surely dual-issues), the local store as a list of 16384 quadword ints. The dual-issue rule only ever pairs two
# instructions of one block (a block starts after a branch). The program's code is not self-modifying (the blocks are
# never recompiled).
#
# The channels: rdch 29 (inbound mailbox) gives the job's address (0x10000) at its first read and ends the run at the
# second; wrch 28 / 30 (outbound / interrupt mailbox) are the answer (spu_thread_throw_event); MFC channels 16 - 24,
# commands get / put (0x40 / 0x20 and the b / f forms) and the lists getl / putl (0x44 / 0x24 and b / f: 8-byte
# elements {u32 notify|size, u32 eal} at the local store address EAL, the local store address advancing by each
# element's size, the EA = EAH << 32 | the element's eal). Every DMA must keep the MFC's rules (size 1, 2, 4, 8
# naturally aligned with equal low 4 bits, or a multiple of 16 with both addresses 16-aligned, at most 16 KB; lists
# 8-aligned, no stall-and-notify, elements of whole quadwords; tags 0 - 31) and lie inside one main memory region of
# the dump; a DMA that does not is counted (mfc_bad) and fails the job. An instruction the emulator does not have, or
# one the timing model has no pipe for, stops the run with its address and text - when it runs, not before.
#
# The job's numbers are those from the first mailbox read to the second (the job's address in, the program back at
# its mailbox after the answer): cycles, instructions, dual issues (pairs), branch penalty cycles, stall cycles
# (cycles = instructions - pairs + stalls + penalties), per function (spu-nm's text symbols, static ones included).
#
# Diagnostics: --dma-at-wait moves a DMA's data at its tag wait (rdch 24, as the Mac simulation's stand-in MFC does)
# instead of at its issue - a program whose picture differs between the two reads a buffer it asked a GET for before
# waiting for it (or changes a PUT's buffer before its wait); --check-dma does the same and reports every load / store
# of the local store that touches a GET in flight (the instruction, the GET and where it was issued). Neither changes
# the timing model (no DMA timing in either).
#
#   python3 -I -B pxemu.py ELF DUMPDIR N OUT.json [--dis F --nm F] [--max-blocks N] [--dma-at-wait | --check-dma]
#                          [--quiet]
# exit 0: the picture equals the Mac model's, the result's status 0, no MFC rule broken; 1: not; 2: the run failed.
import bisect
import json
import os
import re
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import spusim as S  # noqa: E402  (TEE VP9's timing tables, unchanged)
import p1emu as P  # noqa: E402  (adds rdch / wrch / rchcnt, heq / heqi, clz to them, as TEE's runs had them)
import pxjob as J  # noqa: E402

M = (1 << 128) - 1
M32 = 0xFFFFFFFF


def rep(v, w):
    v &= (1 << w) - 1
    r = 0
    for _ in range(128 // w):
        r = (r << w) | v
    return r


def sx(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


WL, WH, W1 = rep(0x7FFFFFFF, 32), rep(0x80000000, 32), rep(1, 32)
HL, HH, H1 = rep(0x7FFF, 16), rep(0x8000, 16), rep(1, 16)
BL, BH, B1 = rep(0x7F, 8), rep(0x80, 8), rep(1, 8)
LANES = {32: (WL, WH, 31, M32), 16: (HL, HH, 15, 0xFFFF), 8: (BL, BH, 7, 0xFF)}

BRANCHES = ('br', 'bra', 'brsl', 'brasl', 'bi', 'bisl', 'brz', 'brnz', 'brhz', 'brhnz', 'biz', 'binz', 'bihz', 'bihnz')
HINTS = ('hbr', 'hbra', 'hbrr')
BR_PENALTY, HINT_MIN = S.BR_PENALTY, S.HINT_MIN


class Done(Exception):
    pass


# diagnostics (pxemu.py --dma-at-wait / --check-dma): DMAs done at their tag wait (rdch 24, as the Mac simulation's
# stand-in MFC does) instead of at the issue; and every load / store of the local store checked against the GETs in
# flight (a read of a buffer whose GET has not been waited for: the data are those of before only by luck)
DEFER = False
CHECK = False


EmuError = J.EmuError


# ---- the timing model's tables (TEE's) -----------------------------------------------------------------------------
def pipe_lat(m):
    try:
        return S.pipe_lat(m)
    except KeyError:
        return None, None


_REGS = P.Emu.__new__(P.Emu)
_REGS.regcache = {}


def regs_of(ins):
    """(destinations, sources) of the timing model: p1emu.Emu.regs / spusim.SPU.regs"""
    _REGS.regcache.pop(ins.addr, None)
    d, s = _REGS.regs(ins)
    return list(d), list(s)


# ---- helpers the compiled blocks call ------------------------------------------------------------------------------
SHUF_TAIL = b'\x00' * 64 + b'\xff' * 32 + b'\x80' * 32
SHC = {}


def shuf_plan(c):
    """a shufb control: (1, keep, shr, field, shl) when it inserts bytes of RA into RB (the cbd / chd / cwd / cdd
       patterns), else (0,)"""
    cb = c.to_bytes(16, 'big')
    run = [i for i in range(16) if cb[i] != 0x10 + i]
    plan = (0,)
    if not run:
        plan = (1, M, 0, 0, 0)
    elif run == list(range(run[0], run[-1] + 1)):
        p, k = run[0], len(run)
        s0 = cb[p]
        if s0 + k <= 16 and all(cb[p + j] == s0 + j for j in range(k)):
            fm = (1 << (8 * k)) - 1
            plan = (1, M ^ (fm << (8 * (16 - p - k))), 8 * (16 - s0 - k), fm, 8 * (16 - p - k))
    if len(SHC) < 65536:
        SHC[c] = plan
    return plan


def SHUFB(a, b, c):
    p = SHC.get(c)
    if p is None:
        p = shuf_plan(c)
    if p[0]:
        return (b & p[1]) | (((a >> p[2]) & p[3]) << p[4])
    tab = (((a << 128) | b).to_bytes(32, 'big') * 4) + SHUF_TAIL
    return int.from_bytes(c.to_bytes(16, 'big').translate(tab), 'big')


def _w4(v):
    return (v >> 96, (v >> 64) & M32, (v >> 32) & M32, v & M32)


def _j4(a, b, c, d):
    return (a << 96) | (b << 64) | (c << 32) | d


def MPY(a, b):
    return _j4((((((a >> 96) & 0xFFFF) ^ 0x8000) - 0x8000) * ((((b >> 96) & 0xFFFF) ^ 0x8000) - 0x8000)) & M32,
               (((((a >> 64) & 0xFFFF) ^ 0x8000) - 0x8000) * ((((b >> 64) & 0xFFFF) ^ 0x8000) - 0x8000)) & M32,
               (((((a >> 32) & 0xFFFF) ^ 0x8000) - 0x8000) * ((((b >> 32) & 0xFFFF) ^ 0x8000) - 0x8000)) & M32,
               ((((a & 0xFFFF) ^ 0x8000) - 0x8000) * (((b & 0xFFFF) ^ 0x8000) - 0x8000)) & M32)


def MPYU(a, b):
    return ((((a >> 96) & 0xFFFF) * ((b >> 96) & 0xFFFF)) << 96 | (((a >> 64) & 0xFFFF) * ((b >> 64) & 0xFFFF)) << 64 |
            (((a >> 32) & 0xFFFF) * ((b >> 32) & 0xFFFF)) << 32 | (a & 0xFFFF) * (b & 0xFFFF))


def MPYH(a, b):
    return ((((a >> 112) * ((b >> 96) & 0xFFFF)) & 0xFFFF) << 112 |
            (((((a >> 80) & 0xFFFF) * ((b >> 64) & 0xFFFF)) & 0xFFFF) << 80) |
            (((((a >> 48) & 0xFFFF) * ((b >> 32) & 0xFFFF)) & 0xFFFF) << 48) |
            (((((a >> 16) & 0xFFFF) * (b & 0xFFFF)) & 0xFFFF) << 16))


def _s16(v):
    return ((v & 0xFFFF) ^ 0x8000) - 0x8000


def MPYS(a, b):
    return _j4(*[((_s16(x) * _s16(y)) >> 16) & M32 for x, y in zip(_w4(a), _w4(b))])


def MPYHH(a, b):
    return _j4(*[(_s16(x >> 16) * _s16(y >> 16)) & M32 for x, y in zip(_w4(a), _w4(b))])


def MPYHHU(a, b):
    return _j4(*[((x >> 16) * (y >> 16)) & M32 for x, y in zip(_w4(a), _w4(b))])


def MPYHHA(a, b, t):
    return _j4(*[(z + _s16(x >> 16) * _s16(y >> 16)) & M32 for x, y, z in zip(_w4(a), _w4(b), _w4(t))])


def MPYHHAU(a, b, t):
    return _j4(*[(z + (x >> 16) * (y >> 16)) & M32 for x, y, z in zip(_w4(a), _w4(b), _w4(t))])


def MPYA(a, b, c):
    return _j4(*[(_s16(x) * _s16(y) + z) & M32 for x, y, z in zip(_w4(a), _w4(b), _w4(c))])


def MPYI(a, c):
    return _j4(*[(_s16(x) * c) & M32 for x in _w4(a)])


def _h8(v):
    return [(v >> (112 - 16 * i)) & 0xFFFF for i in range(8)]


def _j8(hs):
    r = 0
    for h in hs:
        r = (r << 16) | h
    return r


def SHL(a, b):
    return _j4(*[((x << (n & 63)) & M32) if (n & 63) < 32 else 0 for x, n in zip(_w4(a), _w4(b))])


def ROTM(a, b):
    return _j4(*[(x >> ((-n) & 63)) if ((-n) & 63) < 32 else 0 for x, n in zip(_w4(a), _w4(b))])


def ROTMA(a, b):
    return _j4(*[((x - ((x & 0x80000000) << 1)) >> min((-n) & 63, 31)) & M32 for x, n in zip(_w4(a), _w4(b))])


def ROT(a, b):
    return _j4(*[((x << (n & 31)) | (x >> (32 - (n & 31)))) & M32 for x, n in zip(_w4(a), _w4(b))])


def SHLH(a, b):
    return _j8([((x << (n & 31)) & 0xFFFF) if (n & 31) < 16 else 0 for x, n in zip(_h8(a), _h8(b))])


def ROTHM(a, b):
    return _j8([(x >> ((-n) & 31)) if ((-n) & 31) < 16 else 0 for x, n in zip(_h8(a), _h8(b))])


def ROTMAH(a, b):
    return _j8([((x - ((x & 0x8000) << 1)) >> min((-n) & 31, 15)) & 0xFFFF for x, n in zip(_h8(a), _h8(b))])


def ROTH(a, b):
    return _j8([((x << (n & 15)) | (x >> (16 - (n & 15)))) & 0xFFFF for x, n in zip(_h8(a), _h8(b))])


def CLZ(a):
    return _j4(*[32 - x.bit_length() for x in _w4(a)])


def GB(a):
    return ((((a >> 96) & 1) << 3) | (((a >> 64) & 1) << 2) | (((a >> 32) & 1) << 1) | (a & 1)) << 96


def GBH(a):
    r = 0
    for i in range(8):
        r = (r << 1) | ((a >> (112 - 16 * i)) & 1)
    return r << 96


def GBB(a):
    r = 0
    for i in range(16):
        r = (r << 1) | ((a >> (120 - 8 * i)) & 1)
    return r << 96


FSM = tuple(sum(M32 << (96 - 32 * i) for i in range(4) if (v >> (3 - i)) & 1) for v in range(16))
FSMH = tuple(sum(0xFFFF << (112 - 16 * i) for i in range(8) if (v >> (7 - i)) & 1) for v in range(256))
FSMB_HI = tuple(sum(0xFF << (120 - 8 * i) for i in range(8) if (v >> (7 - i)) & 1) for v in range(256))
FSMB_LO = tuple(x >> 64 for x in FSMB_HI)


def fsmb_const(v):
    return FSMB_HI[(v >> 8) & 0xFF] | FSMB_LO[v & 0xFF]


def _ctl(kind):
    """the cbd / chd / cwd / cdd masks by address & 15"""
    tab = []
    for t in range(16):
        pat = list(range(0x10, 0x20))
        if kind == 'b':
            pat[t] = 3
        elif kind == 'h':
            k = t & 14
            pat[k:k + 2] = [2, 3]
        elif kind == 'w':
            k = t & 12
            pat[k:k + 4] = [0, 1, 2, 3]
        else:
            k = t & 8
            pat[k:k + 8] = list(range(8))
        tab.append(int.from_bytes(bytes(pat), 'big'))
    return tuple(tab)


CTL = {k: _ctl(k) for k in 'bhwd'}
CTL_MASK = {'b': 15, 'h': 14, 'w': 12, 'd': 8}
# the insertion a cbd .. control makes shufb do: RA's field (mask, shift down: its preferred slot, bytes .. 3 or
# 0 .. 7) into RB at byte p = address & CTL_MASK (shift up: dst - 8 p); keep: RB's bytes outside the field
CTL_FIELD = {'b': (0xFF, 96, 120), 'h': (0xFFFF, 96, 112), 'w': (M32, 96, 96), 'd': ((1 << 64) - 1, 64, 64)}
CTL_KEEP = {k: tuple(M ^ (CTL_FIELD[k][0] << (CTL_FIELD[k][2] - 8 * (t & CTL_MASK[k]))) for t in range(16))
            for k in 'bhwd'}


HELPERS = {'SHUFB': SHUFB, 'MPY': MPY, 'MPYU': MPYU, 'MPYH': MPYH, 'MPYS': MPYS, 'MPYHH': MPYHH, 'MPYHHU': MPYHHU,
           'MPYHHA': MPYHHA, 'MPYHHAU': MPYHHAU, 'MPYA': MPYA, 'MPYI': MPYI, 'SHL': SHL, 'ROTM': ROTM, 'ROTMA': ROTMA,
           'ROT': ROT, 'SHLH': SHLH, 'ROTHM': ROTHM, 'ROTMAH': ROTMAH, 'ROTH': ROTH, 'CLZ': CLZ, 'GB': GB, 'GBH': GBH,
           'GBB': GBB, 'FSM': FSM, 'FSMH': FSMH, 'FSMB_HI': FSMB_HI, 'FSMB_LO': FSMB_LO}
for _k in 'bhwd':
    HELPERS['CTL_' + _k] = CTL[_k]
    HELPERS['CTL_KEEP_' + _k] = CTL_KEEP[_k]


# ---- the code generator ----------------------------------------------------------------------------------------------
class Gen:
    """the source of one block: registers in locals r<n> (loaded at the first read, written back at the exit), the
       registers' ready times of the block's own results in locals d<n>"""

    def __init__(self):
        self.L = []
        self.loaded = set()
        self.dirty = set()
        self.dready = set()
        self.ctl = {}                  # register -> (kind, local with its address & 15): a cbd .. result, unchanged

    def e(self, s):
        self.L.append('    ' + s)

    def rd(self, r):
        if r not in self.loaded:
            self.e('r%d = R[%d]' % (r, r))
            self.loaded.add(r)
        return 'r%d' % r

    def wr(self, r):
        self.loaded.add(r)
        self.dirty.add(r)
        self.ctl.pop(r, None)
        return 'r%d' % r


def s_add(x, y, w):
    Lm, Hm = LANES[w][:2]
    return '(((%s & %#x) + (%s & %#x)) ^ ((%s ^ %s) & %#x))' % (x, Lm, y, Lm, x, y, Hm)


def s_addc(x, c, w):
    Lm, Hm = LANES[w][:2]
    if c == 0:
        return x
    return '(((%s & %#x) + %#x) ^ (%s & %#x) ^ %#x)' % (x, Lm, c & Lm, x, Hm, c & Hm)


def s_sub(x, y, w):
    """x - y per lane"""
    Lm, Hm = LANES[w][:2]
    return '(((%s | %#x) - (%s & %#x)) ^ ((%s ^ ~%s) & %#x))' % (x, Hm, y, Lm, x, y, Hm)


def s_subcx(c, y, w):
    """c - y per lane, c a constant"""
    Lm, Hm = LANES[w][:2]
    return '((%#x - (%s & %#x)) ^ (%s & %#x) ^ %#x)' % (c | Hm, y, Lm, y, Hm, (c & Hm) ^ Hm)


def s_eqz(z, w):
    """all ones in the lanes where z is 0"""
    Lm, Hm, sh, ones = LANES[w]
    return '(((~(((%s & %#x) + %#x) | %s) & %#x) >> %d) * %#x)' % (z, Lm, Lm, z, Hm, sh, ones)


def g_gtu(g, T, x, y, w):
    """T = all ones in the lanes where x > y (unsigned): the borrow of y - x"""
    Lm, Hm, sh, ones = LANES[w]
    g.e('u = %s' % s_sub(y, x, w))
    g.e('%s = (((((~%s) & %s) | (~(%s ^ %s) & u)) & %#x) >> %d) * %#x' % (T, y, x, y, x, Hm, sh, ones))


def lit(v):
    return '%#x' % v


def splat(v, w):
    return rep(v, w)


IMM_LOGIC = {'andi': ('&', 32), 'ori': ('|', 32), 'xori': ('^', 32), 'andhi': ('&', 16), 'orhi': ('|', 16),
             'xorhi': ('^', 16), 'andbi': ('&', 8), 'orbi': ('|', 8), 'xorbi': ('^', 8)}
CMP = {'ceq': ('eq', 32, 0), 'ceqh': ('eq', 16, 0), 'ceqb': ('eq', 8, 0), 'cgt': ('gt', 32, 0), 'cgth': ('gt', 16, 0),
       'cgtb': ('gt', 8, 0), 'clgt': ('gtu', 32, 0), 'clgth': ('gtu', 16, 0), 'clgtb': ('gtu', 8, 0),
       'ceqi': ('eq', 32, 1), 'ceqhi': ('eq', 16, 1), 'ceqbi': ('eq', 8, 1), 'cgti': ('gt', 32, 1),
       'cgthi': ('gt', 16, 1), 'cgtbi': ('gt', 8, 1), 'clgti': ('gtu', 32, 1), 'clgthi': ('gtu', 16, 1),
       'clgtbi': ('gtu', 8, 1)}
SHIFT_IMM = {'shli': ('shl', 32), 'rotmi': ('rotm', 32), 'rotmai': ('rotma', 32), 'roti': ('rot', 32),
             'shlhi': ('shl', 16), 'rothmi': ('rotm', 16), 'rotmahi': ('rotma', 16), 'rothi': ('rot', 16)}
SHIFT_REG = {'shl': 'SHL', 'rotm': 'ROTM', 'rotma': 'ROTMA', 'rot': 'ROT', 'shlh': 'SHLH', 'rothm': 'ROTHM',
             'rotmah': 'ROTMAH', 'roth': 'ROTH'}
CALL2 = {'mpy': 'MPY', 'mpyu': 'MPYU', 'mpyh': 'MPYH', 'mpys': 'MPYS', 'mpyhh': 'MPYHH', 'mpyhhu': 'MPYHHU'}
NOPS = ('nop', 'lnop', 'hbrp', 'sync', 'dsync')
CHANNEL_OK_RD = (8, 24, 29)
CHANNEL_OK_WR = (7, 16, 17, 18, 19, 20, 21, 22, 23, 28, 30)


def shift_imm(kind, w, A, I):
    lm = (1 << w) - 1
    if kind == 'shl':
        n = I & (2 * w - 1)
        if n >= w:
            return '0'
        if n == 0:
            return A
        return '(%s << %d) & %#x' % (A, n, rep((lm << n) & lm, w))
    if kind == 'rotm':
        n = (-I) & (2 * w - 1)
        if n >= w:
            return '0'
        if n == 0:
            return A
        return '(%s >> %d) & %#x' % (A, n, rep(lm >> n, w))
    if kind == 'rotma':
        n = min((-I) & (2 * w - 1), w - 1)
        if n == 0:
            return A
        return '((%s >> %d) & %#x) | (((%s & %#x) >> %d) * %#x)' % (A, n, rep(lm >> n, w), A, rep(1 << (w - 1), w),
                                                                     w - 1, (lm << (w - n)) & lm)
    n = I & (w - 1)
    if n == 0:
        return A
    return '((%s << %d) & %#x) | ((%s >> %d) & %#x)' % (A, n, rep((lm << n) & lm, w), A, w - n, rep(lm >> (w - n), w))


def gen_sem(g, ins, T):
    """the semantics of a non-branch instruction; T: the expression of its issue time. False: not emulated."""
    m, o = ins.m, ins.ops
    e = g.e

    def rr(k):
        return g.rd(o[k][1])

    def wt(k=0):
        return g.wr(o[k][1])

    if m in NOPS:
        return True
    if m in ('a', 'ah', 'sf', 'sfh'):
        w = 32 if m in ('a', 'sf') else 16
        A, B = rr(1), rr(2)
        e('%s = %s' % (wt(), s_add(A, B, w) if m[0] == 'a' else s_sub(B, A, w)))
        return True
    if m in ('ai', 'ahi', 'sfi', 'sfhi'):
        w = 32 if m in ('ai', 'sfi') else 16
        c = splat(sx(o[2][1], 10), w)
        A = rr(1)
        e('%s = %s' % (wt(), s_addc(A, c, w) if m[0] == 'a' else s_subcx(c, A, w)))
        return True
    if m in ('and', 'or', 'xor', 'andc', 'orc', 'nand', 'nor', 'eqv'):
        A, B = rr(1), rr(2)
        x = {'and': '%s & %s', 'or': '%s | %s', 'xor': '%s ^ %s', 'andc': '%s & ~%s',
             'orc': '%%s | (%#x ^ %%s)' % M, 'nand': '%#x ^ (%%s & %%s)' % M, 'nor': '%#x ^ (%%s | %%s)' % M,
             'eqv': '%#x ^ %%s ^ %%s' % M}[m] % (A, B)
        e('%s = %s' % (wt(), x))
        return True
    if m in IMM_LOGIC:
        op, w = IMM_LOGIC[m]
        v = o[2][1] & 0xFF if w == 8 else sx(o[2][1], 10)
        c = splat(v, w)
        A = rr(1)
        if (op == '&' and c == M) or (op in '|^' and c == 0):
            e('%s = %s' % (wt(), A))
        elif op == '&' and c == 0:
            e('%s = 0' % wt())
        else:
            e('%s = %s %s %#x' % (wt(), A, op, c))
        return True
    if m in ('il', 'ilh', 'ilhu', 'ila', 'fsmbi'):
        I = o[1][1]
        v = {'il': lambda: splat(sx(I, 16), 32), 'ilh': lambda: splat(I, 16), 'ilhu': lambda: splat(I << 16, 32),
             'ila': lambda: splat(I & 0x3FFFF, 32), 'fsmbi': lambda: fsmb_const(I & 0xFFFF)}[m]()
        e('%s = %#x' % (wt(), v))
        return True
    if m == 'iohl':
        A = rr(0)
        e('%s = %s | %#x' % (wt(), A, splat(o[1][1] & 0xFFFF, 32)))
        return True
    if m in CMP:
        kind, w, imm = CMP[m]
        Lm, Hm, sh, ones = LANES[w]
        A = rr(1)
        if imm:
            v = o[2][1] & 0xFF if w == 8 else sx(o[2][1], 10)
            B = lit(splat(v, w))
        else:
            B = rr(2)
        Tn = wt()
        if kind == 'eq':
            e('z = %s ^ %s' % (A, B))
            e('%s = %s' % (Tn, s_eqz('z', w)))
        elif kind == 'gtu':
            g_gtu(g, Tn, A, B, w)
        else:
            e('v = %s ^ %#x' % (A, Hm))
            if imm:
                Bv = lit(int(B, 16) ^ Hm)
            else:
                e('y = %s ^ %#x' % (B, Hm))
                Bv = 'y'
            g_gtu(g, Tn, 'v', Bv, w)
        return True
    if m == 'selb':
        A, B, C = rr(1), rr(2), rr(3)
        e('%s = %s ^ ((%s ^ %s) & %s)' % (wt(), A, A, B, C))
        return True
    if m == 'shufb':
        A, B = rr(1), rr(2)
        cr = o[3][1]
        C = rr(3)
        if cr in g.ctl:                       # the control is a cbd .. result: insert RA's field into RB
            kind, pl = g.ctl[cr]
            fm, src, dst = CTL_FIELD[kind]
            Tn = wt()
            e('%s = (%s & CTL_KEEP_%s[%s]) | (((%s >> %d) & %#x) << (%d - (%s << 3)))' % (
                Tn, B, kind, pl, A, src, fm, dst, pl))
        else:
            e('%s = SHUFB(%s, %s, %s)' % (wt(), A, B, C))
        return True
    if m in ('cbd', 'chd', 'cwd', 'cdd', 'cbx', 'chx', 'cwx', 'cdx'):
        kind = m[1]
        if m.endswith('d'):
            A = g.rd(o[1][2])
            addr = '((%s >> 96) + %d)' % (A, o[1][1]) if o[1][1] else '(%s >> 96)' % A
        else:
            A, B = rr(1), rr(2)
            addr = '((%s >> 96) + (%s >> 96))' % (A, B)
        r = o[0][1]
        pl = 'p%d' % r
        e('%s = %s & %d' % (pl, addr, CTL_MASK[kind]))
        e('%s = CTL_%s[%s]' % (wt(), kind, pl))
        g.ctl[r] = (kind, pl)
        return True
    if m in ('xsbh', 'xshw', 'xswd'):
        A = rr(1)
        x = {'xsbh': '(%s & %#x) | (((%s & %#x) >> 7) * 0xff00)' % (A, rep(0xFF, 16), A, rep(0x80, 16)),
             'xshw': '(%s & %#x) | (((%s & %#x) >> 15) * 0xffff0000)' % (A, rep(0xFFFF, 32), A, rep(0x8000, 32)),
             'xswd': '(%s & %#x) | (((%s & %#x) >> 31) * 0xffffffff00000000)' % (A, rep(M32, 64), A,
                                                                              rep(0x80000000, 64))}[m]
        e('%s = %s' % (wt(), x))
        return True
    if m in SHIFT_IMM:
        kind, w = SHIFT_IMM[m]
        A = rr(1)
        e('%s = %s' % (wt(), shift_imm(kind, w, A, o[2][1])))
        return True
    if m in SHIFT_REG:
        A, B = rr(1), rr(2)
        e('%s = %s(%s, %s)' % (wt(), SHIFT_REG[m], A, B))
        return True
    if m in ('rotqbyi', 'shlqbyi', 'rotqmbyi', 'rotqbii', 'shlqbii', 'rotqmbii'):
        A = rr(1)
        I = o[2][1]
        if m == 'rotqbyi':
            n = 8 * (I & 15)
            x = A if n == 0 else '((%s << %d) | (%s >> %d)) & %#x' % (A, n, A, 128 - n, M)
        elif m == 'shlqbyi':
            n = I & 31
            x = '0' if n >= 16 else A if n == 0 else '(%s << %d) & %#x' % (A, 8 * n, M)
        elif m == 'rotqmbyi':
            n = (-I) & 31
            x = '0' if n >= 16 else A if n == 0 else '%s >> %d' % (A, 8 * n)
        elif m == 'rotqbii':
            n = I & 7
            x = A if n == 0 else '((%s << %d) | (%s >> %d)) & %#x' % (A, n, A, 128 - n, M)
        elif m == 'shlqbii':
            n = I & 7
            x = A if n == 0 else '(%s << %d) & %#x' % (A, n, M)
        else:
            n = (-I) & 7
            x = A if n == 0 else '%s >> %d' % (A, n)
        e('%s = %s' % (wt(), x))
        return True
    if m in ('rotqby', 'shlqby', 'rotqmby', 'rotqbybi', 'shlqbybi', 'rotqmbybi', 'rotqbi', 'shlqbi', 'rotqmbi'):
        A, B = rr(1), rr(2)
        cnt = {'rotqby': '(%s >> 93) & 0x78', 'shlqby': '(%s >> 93) & 0xf8', 'rotqmby': '((-(%s >> 96)) & 31) << 3',
               'rotqbybi': '(%s >> 96) & 0x78', 'shlqbybi': '(%s >> 96) & 0xf8',
               'rotqmbybi': '((-((%s >> 99) & 31)) & 31) << 3', 'rotqbi': '(%s >> 96) & 7', 'shlqbi': '(%s >> 96) & 7',
               'rotqmbi': '(-(%s >> 96)) & 7'}[m] % B
        e('u = %s' % cnt)
        if m.startswith('rotqm'):
            x = '%s >> u' % A
        elif m.startswith('rotq'):
            x = '((%s << u) | (%s >> (128 - u))) & %#x' % (A, A, M)
        else:
            x = '(%s << u) & %#x' % (A, M)
        e('%s = %s' % (wt(), x))
        return True
    if m in CALL2:
        A, B = rr(1), rr(2)
        e('%s = %s(%s, %s)' % (wt(), CALL2[m], A, B))
        return True
    if m in ('mpyhha', 'mpyhhau'):
        A, B, Tv = rr(1), rr(2), rr(0)
        e('%s = %s(%s, %s, %s)' % (wt(), 'MPYHHA' if m == 'mpyhha' else 'MPYHHAU', A, B, Tv))
        return True
    if m == 'mpya':
        A, B, C = rr(1), rr(2), rr(3)
        e('%s = MPYA(%s, %s, %s)' % (wt(), A, B, C))
        return True
    if m == 'mpyi':
        A = rr(1)
        e('%s = MPYI(%s, %d)' % (wt(), A, sx(o[2][1], 10)))
        return True
    if m == 'mpyui':
        A = rr(1)
        e('%s = (%s & %#x) * %d' % (wt(), A, rep(0xFFFF, 32), sx(o[2][1], 10) & 0xFFFF))
        return True
    if m in ('cg', 'cgx', 'addx', 'sfx', 'bg', 'bgx'):
        A, B = rr(1), rr(2)
        if m in ('cgx', 'addx', 'sfx', 'bgx'):
            Tv = rr(0)
            e('w = %s & %#x' % (Tv, W1))
        if m in ('sfx', 'bg', 'bgx'):
            e('v = %s ^ %#x' % (A, M))           # ~RA
            X, Y = B, 'v'
        else:
            X, Y = A, B
        e('z = %s' % s_add(X, Y, 32))
        if m in ('cgx', 'addx', 'sfx', 'bgx'):
            e('z = ((z & %#x) + w) ^ (z & %#x)' % (WL, WH))
        elif m == 'bg':
            e('z = ((z & %#x) + %#x) ^ (z & %#x)' % (WL, W1, WH))
        Tn = wt()
        if m in ('addx', 'sfx'):
            e('%s = z' % Tn)
        else:                                   # the carry out of each word: X + Y (+ carry in)
            e('%s = (((%s & %s) | ((%s | %s) & ~z)) & %#x) >> 31' % (Tn, X, Y, X, Y, WH))
        return True
    if m == 'clz':
        A = rr(1)
        e('%s = CLZ(%s)' % (wt(), A))
        return True
    if m == 'cntb':
        A = rr(1)
        e('u = %s - ((%s >> 1) & %#x)' % (A, A, rep(0x55, 8)))
        e('u = (u & %#x) + ((u >> 2) & %#x)' % (rep(0x33, 8), rep(0x33, 8)))
        e('%s = (u + (u >> 4)) & %#x' % (wt(), rep(0x0F, 8)))
        return True
    if m == 'avgb':
        A, B = rr(1), rr(2)
        e('%s = (%s | %s) - (((%s ^ %s) >> 1) & %#x)' % (wt(), A, B, A, B, BL))
        return True
    if m == 'absdb':
        A, B = rr(1), rr(2)
        g_gtu(g, 'v', A, B, 8)
        e('%s = (%s & v) | (%s & ~v)' % (wt(), s_sub(A, B, 8), s_sub(B, A, 8)))
        return True
    if m == 'sumb':
        A, B = rr(1), rr(2)
        for nm_, X in (('u', A), ('v', B)):
            e('%s = (%s & %#x) + ((%s >> 8) & %#x)' % (nm_, X, rep(0xFF, 16), X, rep(0xFF, 16)))
            e('%s = (%s & %#x) + ((%s >> 16) & %#x)' % (nm_, nm_, rep(0xFFFF, 32), nm_, rep(0xFFFF, 32)))
        e('%s = (v << 16) | u' % wt())
        return True
    if m == 'orx':
        A = rr(1)
        e('%s = (((%s >> 96) | (%s >> 64) | (%s >> 32) | %s) & %#x) << 96' % (wt(), A, A, A, A, M32))
        return True
    if m in ('gb', 'gbh', 'gbb'):
        A = rr(1)
        e('%s = %s(%s)' % (wt(), m.upper(), A))
        return True
    if m in ('fsm', 'fsmh', 'fsmb'):
        A = rr(1)
        x = {'fsm': 'FSM[(%s >> 96) & 15]', 'fsmh': 'FSMH[(%s >> 96) & 255]',
             'fsmb': 'FSMB_HI[(%s >> 104) & 255] | FSMB_LO[(%s >> 96) & 255]'}[m]
        e('%s = %s' % (wt(), x % ((A,) * x.count('%s'))))
        return True
    if m in ('lqd', 'stqd', 'lqx', 'stqx', 'lqr', 'lqa', 'stqr', 'stqa'):
        if m in ('lqd', 'stqd'):
            base = g.rd(o[1][2])
            off = o[1][1]
            idx = '(%s >> 100) & 0x3fff' % base if off == 0 else '(((%s >> 96) + %d) >> 4) & 0x3fff' % (base, off)
        elif m in ('lqx', 'stqx'):
            A, B = rr(1), rr(2)
            idx = '(((%s >> 96) + (%s >> 96)) >> 4) & 0x3fff' % (A, B)
        else:
            idx = '%d' % ((o[1][1] >> 4) & 0x3FFF)
        if CHECK:
            e('u = %s' % idx)
            e('if PEND[u]: PRD(u, %d, %d)' % (ins.addr, m[0] == 's'))
            idx = 'u'
        if m[0] == 'l':
            e('%s = Q[%s]' % (wt(), idx))
        else:
            e('Q[%s] = %s' % (idx, rr(0)))
        return True
    if m in HINTS:
        b = o[0][1]
        if m == 'hbr':
            tg = '(%s >> 96) & 0x3fffc' % rr(1)
        else:
            tg = '%d' % o[1][1]
        e('H[0] = %d; H[1] = %s; H[2] = %s' % (b, tg, T))
        return True
    if m == 'rdch':
        c = o[1][1]
        if c == 8:
            e('%s = ((DEC[0] - ((%s - DEC[1]) // 40)) & %#x) << 96' % (wt(), T, M32))
        elif c == 24:
            e(('%s = TAGSTAT() << 96' if DEFER else '%s = CHV[22] << 96') % wt())
        elif c == 29:
            e('%s = MBOX(%s) << 96' % (wt(), T))
        else:
            e('%s = BADCH(%d, %d, "rdch")' % (wt(), ins.addr, c))
        return True
    if m == 'wrch':
        c = o[0][1]
        A = rr(1)
        if 16 <= c <= 20 or c in (22, 23):
            e('CHV[%d] = %s >> 96' % (c, A))
        elif c == 21:
            e('MFC(%s >> 96, %d)' % (A, ins.addr))
        elif c == 7:
            e('DEC[0] = %s >> 96; DEC[1] = %s' % (A, T))
        elif c in (28, 30):
            e('OUTMB(%d, %s >> 96, %s)' % (c, A, T))
        else:
            e('BADCH(%d, %d, "wrch")' % (ins.addr, c))
        return True
    if m == 'rchcnt':
        c = o[1][1]
        e('%s = %#x' % (wt(), (16 if c == 21 else 1) << 96))
        return True
    if m in ('heq', 'heqi'):
        A = rr(1)
        B = '(%s >> 96)' % rr(2) if m == 'heq' else '%d' % (sx(o[2][1], 10) & M32)
        e('if (%s >> 96) == %s: HALT(%d)' % (A, B, ins.addr))
        return True
    return False


def static_schedule(seq, dsts, srcs, pair):
    """the timing model on a block whose registers from before it are all ready when it reads them: the issue times T
       (from the first instruction's), the stall cycles and the pair of each instruction, and for every register the
       block reads before it writes it the deadline: the latest ready time that leaves the schedule as it is (the time
       of its first reader: the first instruction's time when that one pairs with the one before)"""
    n = len(seq)
    T, st, du = [0] * n, [0] * n, [0] * n
    ready = {}
    ext = {}
    tn = 0
    for k in range(n):
        rdy = None
        for r in srcs[k]:
            if r in ready and (rdy is None or ready[r] > rdy):
                rdy = ready[r]
        if pair[k] and (rdy is None or rdy <= tn - 1):
            t = tn - 1
            du[k] = 1
        else:
            t = tn if rdy is None or rdy <= tn else rdy
            st[k] = t - tn
        T[k] = t
        for r in srcs[k]:
            if r not in ready and r not in ext:
                ext[r] = t
        for d in dsts[k]:
            ready[d] = t + seq[k].lat
        tn = t + 1
    return {'T': T, 'st': st, 'du': du, 'ext': ext}


# ---- the emulator ---------------------------------------------------------------------------------------------------
class Emu:
    def __init__(self, elf_bytes, dis_text, nm_text, job):
        self.prog = J.parse_dis(dis_text)
        for ins in self.prog.values():
            ins.pipe, ins.lat = pipe_lat(ins.m)
        tsyms, self.syms = J.read_symbols(nm_text)
        self.funcs = J.functions(tsyms)
        self.fnames = [f[2] for f in self.funcs] + ['?']
        nf = len(self.fnames)
        self.fi_of = [nf - 1] * (J.LS // 4)
        for k, (a, b, _) in enumerate(self.funcs):
            for x in range(a >> 2, min(b, J.LS) >> 2):
                self.fi_of[x] = k
        ls = J.load_segments(elf_bytes)
        self.Q = [int.from_bytes(ls[i:i + 16], 'big') for i in range(0, J.LS, 16)]
        self.R = [0] * 128
        self.RD = [0] * 128
        self.S = [0]
        self.H = [-1, -1, 0]
        self.DEC = [0, 0]
        self.CHV = [0] * 32
        self.FN = [0] * nf
        self.FS = [0] * nf
        self.FD = [0] * nf
        self.FP = [0] * nf
        self.FC = [0] * nf
        self.CALLS = [0] * nf
        main = self.syms['main'][0]
        self.entry = main
        self.PF = [self.fi_of[main >> 2], 0]
        self.blocks = [None] * (J.LS // 4)
        self.nblocks = 0
        self.compile_s = 0.0
        # main memory: the job's regions, one bytearray each
        self.job = job
        self.rbase = [a for a, _ in job.regions]
        self.rend = [a + len(d) for a, d in job.regions]
        self.rbuf = [bytearray(d) for _, d in job.regions]
        self.n_get = self.n_put = self.b_get = self.b_put = self.n_list = 0
        self.mfc_bad = 0
        self.mfc_text = ''
        self.nread = 0
        self.snap0 = self.snap1 = None
        self.outmb = []
        self.ns = dict(HELPERS)
        self.ns.update({'R': self.R, 'Q': self.Q, 'RD': self.RD, 'S': self.S, 'H': self.H, 'PF': self.PF,
                        'FN': self.FN, 'FS': self.FS, 'FD': self.FD, 'FP': self.FP, 'FC': self.FC,
                        'CALLS': self.CALLS, 'DEC': self.DEC, 'CHV': self.CHV, 'FIO': self.fi_of,
                        'MBOX': self.mbox, 'MFC': self.mfc, 'OUTMB': self.out_mbox, 'BADCH': self.bad_channel,
                        'HALT': self.halt, 'STOP': self.stop, 'UNK': self.unknown, 'TAGSTAT': self.tagstat,
                        'PRD': self.pending_access})
        self.pending = []                      # (--dma-at-wait) DMAs issued, not yet waited for
        self.PEND = bytearray(16384)           # (--check-dma) quadwords of the GETs in flight
        self.pinfo = []
        self.hazards = {}
        self.ns['PEND'] = self.PEND

    # -- the channels, the mailbox ------------------------------------------------------------------------------
    def snapshot(self, t):
        return {'t': t, 'FN': list(self.FN), 'FS': list(self.FS), 'FD': list(self.FD), 'FP': list(self.FP),
                'FC': list(self.FC), 'CALLS': list(self.CALLS),
                'dma': (self.n_get, self.b_get, self.n_put, self.b_put, self.n_list)}

    def mbox(self, t):
        pf = self.PF
        self.FC[pf[0]] += t - pf[1]
        pf[1] = t
        self.nread += 1
        if self.nread == 1:
            self.snap0 = self.snapshot(t)
            return J.DUMP_JOB
        self.snap1 = self.snapshot(t)
        raise Done()

    def out_mbox(self, c, v, t):
        self.outmb.append((c, v, t))

    def bad_channel(self, addr, c, what):
        raise EmuError('%s channel %d at %05x: not modelled' % (what, c, addr))

    def halt(self, addr):
        raise EmuError('halt (heq/heqi) at %05x: %s' % (addr, self.prog[addr].text))

    def stop(self, addr):
        raise EmuError('stop at %05x' % addr)

    def unknown(self, addr, why):
        ins = self.prog.get(addr)
        raise EmuError('%s at %05x: %s' % (why, addr, ins.text if ins else '(no instruction)'))

    # -- the MFC ------------------------------------------------------------------------------------------------
    def bad(self, text):
        self.mfc_bad += 1
        if not self.mfc_text:
            self.mfc_text = text

    def mfc(self, cmd, pc=0):
        self.issue_pc = pc
        ch = self.CHV
        lsa, eah, eal, size, tag = ch[16] & 0x3FFFF, ch[17], ch[18], ch[19], ch[20]
        op = cmd & 0xFFFF
        if tag > 31:
            self.bad('tag %d of command %#x' % (tag, cmd))
        if op in (0x40, 0x41, 0x42):
            self.xfer(True, lsa, (eah << 32) | eal, size)
        elif op in (0x20, 0x21, 0x22):
            self.xfer(False, lsa, (eah << 32) | eal, size)
        elif op in (0x44, 0x45, 0x46, 0x24, 0x25, 0x26):
            get = bool(op & 0x40)
            if eal % 8 or size % 8 or size == 0 or size > 2048 * 8:
                self.bad('list at %05x of %d bytes' % (eal & 0x3FFFF, size))
                return
            la = eal & 0x3FFF8
            Q = self.Q
            self.n_list += 1
            for i in range(size // 8):
                p = (la + 8 * i) & 0x3FFFF
                q = Q[p >> 4]
                el = (q & 0xFFFFFFFFFFFFFFFF) if p & 8 else (q >> 64)
                e0, e1 = el >> 32, el & M32
                n = e0 & 0x7FFF
                if e0 >> 31:
                    self.bad('list element with stall-and-notify')
                if n == 0 or n % 16:
                    self.bad('list element of %d bytes (not whole quadwords)' % n)
                    continue
                self.xfer(get, lsa, (eah << 32) | e1, n)
                lsa = (lsa + n) & 0x3FFFF
        else:
            raise EmuError('MFC command %#x not modelled' % cmd)

    def pending_access(self, q, pc, store):
        a = q << 4
        who = [x for x in self.pinfo if x[0] <= a < x[0] + x[1]]
        k = (pc, store, who[0][4] if who else None)
        if k not in self.hazards:
            self.hazards[k] = [0, a, who[0] if who else None]
        self.hazards[k][0] += 1

    def tagstat(self):
        m = self.CHV[22]
        keep = []
        for d in self.pending:
            if (m >> d[4]) & 1:
                get, lsa, ea, n, tag, snap = d
                if get:
                    for j in range(lsa >> 4, (lsa + n + 15) >> 4):
                        self.PEND[j & 0x3FFF] -= 1
                    self.pinfo = [x for x in self.pinfo if not (x[0] == lsa and x[1] == n and x[2] == ea)]
                    self.xfer_now(True, lsa, ea, n)
                else:
                    if n >= 16:
                        cur = b''.join([self.Q[((lsa >> 4) + j) & 0x3FFF].to_bytes(16, 'big') for j in range(n >> 4)])
                        if cur != snap:
                            self.bad('put ls %05x ea %#x: its local store changed before the tag wait' % (lsa, ea))
                    self.xfer_now(False, lsa, ea, n, snap)
            else:
                keep.append(d)
        self.pending = keep
        return m

    def xfer(self, get, lsa, ea, n):
        if not DEFER:
            return self.xfer_now(get, lsa, ea, n)
        if not get:
            if n >= 16:
                snap = b''.join([self.Q[((lsa >> 4) + j) & 0x3FFF].to_bytes(16, 'big') for j in range(n >> 4)])
            else:
                snap = self.Q[lsa >> 4].to_bytes(16, 'big')[lsa & 15:(lsa & 15) + n]
            self.pending.append((False, lsa, ea, n, self.CHV[20], snap))
            return
        self.pending.append((True, lsa, ea, n, self.CHV[20], None))
        for j in range(lsa >> 4, (lsa + n + 15) >> 4):
            self.PEND[j & 0x3FFF] += 1
        self.pinfo.append((lsa, n, ea, self.CHV[20], self.issue_pc))

    def xfer_now(self, get, lsa, ea, n, snap=None):
        if not (n <= 16384 and ((n in (1, 2, 4, 8) and lsa % n == 0 and (lsa & 15) == (ea & 15)) or
                                (n and n % 16 == 0 and lsa % 16 == 0 and ea % 16 == 0))):
            self.bad('%s ls %05x ea %#x size %d breaks the MFC rules' % ('get' if get else 'put', lsa, ea, n))
            return
        i = bisect.bisect_right(self.rbase, ea) - 1
        if i < 0 or ea + n > self.rend[i]:
            self.bad('%s ls %05x ea %#x size %d outside the dump\'s main memory' % ('get' if get else 'put', lsa, ea, n))
            return
        buf = self.rbuf[i]
        o = ea - self.rbase[i]
        Q = self.Q
        if get:
            self.n_get += 1
            self.b_get += n
            if n >= 16:
                q0 = lsa >> 4
                k = n >> 4
                vals = struct.unpack_from('>%dQ' % (2 * k), buf, o)
                it = iter(vals)
                words = [(h << 64) | l for h, l in zip(it, it)]
                if q0 + k <= 16384:
                    Q[q0:q0 + k] = words
                else:
                    for j, v in enumerate(words):
                        Q[(q0 + j) & 0x3FFF] = v
            else:
                qi = lsa >> 4
                b = bytearray(Q[qi].to_bytes(16, 'big'))
                b[lsa & 15:(lsa & 15) + n] = buf[o:o + n]
                Q[qi] = int.from_bytes(b, 'big')
        else:
            self.n_put += 1
            self.b_put += n
            if snap is not None:
                buf[o:o + n] = snap
            elif n >= 16:
                q0 = lsa >> 4
                k = n >> 4
                if q0 + k <= 16384:
                    qs = Q[q0:q0 + k]
                else:
                    qs = [Q[(q0 + j) & 0x3FFF] for j in range(k)]
                buf[o:o + n] = b''.join([v.to_bytes(16, 'big') for v in qs])
            else:
                b = Q[lsa >> 4].to_bytes(16, 'big')
                buf[o:o + n] = b[lsa & 15:(lsa & 15) + n]

    def read(self, ea, n):
        i = bisect.bisect_right(self.rbase, ea) - 1
        if i < 0 or ea + n > self.rend[i]:
            raise EmuError('read of %#x + %d outside the dump' % (ea, n))
        o = ea - self.rbase[i]
        return bytes(self.rbuf[i][o:o + n])

    # -- the block compiler -------------------------------------------------------------------------------------
    def compile_block(self, pc0):
        t0 = time.time()
        src = self.gen_block(pc0)
        code = compile(src, '<block %05x>' % pc0, 'exec')
        ns = self.ns
        exec(code, ns)
        f = ns.pop('blk')
        self.blocks[pc0 >> 2] = f
        self.nblocks += 1
        self.compile_s += time.time() - t0
        return f

    def block_seq(self, pc0):
        """the block's instructions from pc0 to its branch; (seq, bad): bad the address of an instruction that is not
           there or has no pipe in the timing model (the block ends before it), else None"""
        prog = self.prog
        seq = []
        a = pc0
        bad = None
        while True:
            ins = prog.get(a)
            if ins is None or ins.pipe is None:
                bad = a
                break
            seq.append(ins)
            if ins.m in BRANCHES or ins.m == 'stop':
                break
            a = (a + 4) & (J.LS - 1)
            if len(seq) > 4096:
                raise EmuError('block at %05x has no end' % pc0)
        return seq, bad

    def gen_block(self, pc0):
        seq, bad = self.block_seq(pc0)
        n = len(seq)
        dsts, srcs = [], []
        for ins in seq:
            d, s = regs_of(ins)
            dsts.append(d)
            srcs.append(sorted(set(s)))
        pair = [False] * n
        for k in range(1, n):
            p, i = seq[k - 1], seq[k]
            if p.addr % 8 == 0 and p.pipe == 'E' and i.pipe == 'O' and not (set(srcs[k]) & set(dsts[k - 1])):
                pair[k] = True
        fis = [self.fi_of[ins.addr >> 2] for ins in seq]
        L = ['def blk(R=R, Q=Q, RD=RD, S=S, H=H, PF=PF, FN=FN, FS=FS, FD=FD, FP=FP, FC=FC, CALLS=CALLS, DEC=DEC, '
             'CHV=CHV):', '    tn = S[0]']
        slow = self.gen_slow(pc0, seq, bad, dsts, srcs, pair, fis)
        fast = None
        if bad is None and n and seq[-1].m in BRANCHES:
            sch = static_schedule(seq, dsts, srcs, pair)
            fast = self.gen_fast(pc0, seq, dsts, srcs, pair, fis, sch)
        if fast is None:
            L += slow
        elif sch['ext']:
            L.append('    if %s:' % ' and '.join('RD[%d] <= tn%s' % (r, ' + %d' % D if D else '')
                                                for r, D in sorted(sch['ext'].items(), key=lambda x: (x[1], x[0]))))
            L += ['    ' + x for x in fast]
            L += slow
        else:
            L += fast
        return '\n'.join(L) + '\n'

    # the issue times of a block when every register from before the block is ready by the time the block's static
    # schedule reads it: T[k] (from the block's start, the time of its first instruction), the stalls and pairs of
    # each instruction, for every register read before the block writes it its deadline (the latest ready time that
    # leaves the schedule as it is: the time of its first reader), for every register written the ready time of the
    # last write
    def gen_fast(self, pc0, seq, dsts, srcs, pair, fis, sch):
        T, stk, duk = sch['T'], sch['st'], sch['du']
        n = len(seq)
        br = seq[-1]
        loop = self.loop_ok(pc0, seq, fis, sch)
        g = Gen()
        e = g.e

        def tex(k):
            return 'tn' if T[k] == 0 else '(tn + %d)' % T[k]

        e('if PF[0] != %d:' % fis[0])
        e('    FC[PF[0]] += tn - PF[1]; PF[0] = %d; PF[1] = tn' % fis[0])
        seg = [fis[0], 0, 0, 0]

        def flush():
            fi, a, b, c = seg
            if a:
                e('FN[%d] += %d' % (fi, a))
            if b:
                e('FS[%d] += %d' % (fi, b))
            if c:
                e('FD[%d] += %d' % (fi, c))
            seg[1] = seg[2] = seg[3] = 0

        hint_local = None
        if loop:
            body = Gen()
            body.e = lambda x: body.L.append('        ' + x)
            body.ctl = {}
            for k in range(n - 1):
                ins = seq[k]
                if ins.m in HINTS:
                    hint_local = (ins.ops[0][1], ins.ops[1][1], T[k])
                    continue
                if not gen_sem(body, ins, tex(k)):
                    return None
            cond, tgt, tstat = self.branch_parts(body, br)
            hoist = [x for x in body.L if re.match(r'\s+r(\d+) = R\[\1\]$', x)]
            body.L = [x for x in body.L if x not in hoist]
            Tb = T[n - 1]
            A = br.addr
            # the penalties: of the first taken branch, of every later one, of the branch not taken
            if hint_local is not None:
                hb, htg, th = hint_local
                if hb == A:
                    x = Tb - th
                    p1 = pt = (0 if x >= HINT_MIN else HINT_MIN - x) if htg == pc0 else BR_PENALTY
                    pnt = BR_PENALTY
                else:
                    p1 = pt = BR_PENALTY
                    pnt = 0
                e('p1 = %d; pt = %d; pnt = %d' % (p1, pt, pnt))
            else:
                e('if H[0] == %d and H[1] == %d:' % (A, pc0))
                e('    x = tn + %d - H[2]; p1 = 0 if x >= %d else %d - x; pt = 0' % (Tb, HINT_MIN, HINT_MIN))
                e('else: p1 = pt = %d' % BR_PENALTY)
                e('pnt = %d if H[0] == %d else 0' % (BR_PENALTY, A))
            for x in hoist:
                e(x.strip())
            e('it = 0')
            e('while True:')
            g.L += body.L
            e('    if not (%s):' % cond)
            e('        nt = 1; break')
            e('    it += 1')
            e('    if it > 0xffffff:')
            e('        nt = 0; break')
            e('k = it + nt')
            e('pen = (p1 + (it - 1) * pt if it else 0) + (pnt if nt else 0)')
            e('tn2 = tn + k * %d + pen' % (Tb + 1))
            e('te = tn2 - %d - (pnt if nt else (pt if it > 1 else p1))' % (Tb + 1))
            W = {}
            for k in range(n):
                for d in dsts[k]:
                    W[d] = T[k] + seq[k].lat
            for r in sorted(W):
                e('RD[%d] = te + %d' % (r, W[r]))
            if hint_local is not None:
                e('H[0] = %d; H[1] = %d; H[2] = te + %d' % (hint_local[0], hint_local[1], hint_local[2]))
            fi = fis[0]
            e('FN[%d] += %d * k' % (fi, n))
            if sum(stk):
                e('FS[%d] += %d * k' % (fi, sum(stk)))
            if sum(duk):
                e('FD[%d] += %d * k' % (fi, sum(duk)))
            e('if pen: FP[%d] += pen' % fi)
            for r in sorted(body.dirty):
                e('R[%d] = r%d' % (r, r))
            e('S[0] = tn2')
            e('return %d if nt else %d' % ((A + 4) & (J.LS - 1), pc0))
            return g.L
        for k in range(n):
            ins = seq[k]
            fi = fis[k]
            if k and fi != fis[k - 1]:
                flush()
                seg[0] = fi
                e('FC[PF[0]] += %s - PF[1]; PF[0] = %d; PF[1] = %s' % (tex(k), fi, tex(k)))
            seg[1] += 1
            seg[2] += stk[k]
            seg[3] += duk[k]
            if k == n - 1:
                break
            if ins.m == 'rdch' and ins.ops[1][1] == 29:
                flush()
            if ins.m in HINTS:
                hint_local = (ins.ops[0][1], ins.ops[1][1] if ins.m != 'hbr' else None, T[k])
            if not gen_sem(g, ins, tex(k)):
                return None
        cond, tgt, tstat = self.branch_parts(g, br)
        self.gen_pen(g, br, cond, tgt, tstat, tex(n - 1), T[n - 1], hint_local)
        W = {}
        for k in range(n):
            for d in dsts[k]:
                W[d] = T[k] + seq[k].lat
        for r in sorted(W):
            e('RD[%d] = tn + %d' % (r, W[r]))
        e('tn += %d + pen' % (T[n - 1] + 1))
        e('if pen: FP[%d] += pen' % seg[0])
        flush()
        for r in sorted(g.dirty):
            e('R[%d] = r%d' % (r, r))
        e('S[0] = tn')
        e('return npc')
        return g.L

    def loop_ok(self, pc0, seq, fis, sch):
        """a block that branches back to itself and runs its static schedule every time: in one function, no channel,
           no hbr, every register it reads from the round before ready by the next round's deadline"""
        br = seq[-1]
        if br.m not in ('brz', 'brnz', 'brhz', 'brhnz') or br.ops[1][1] != pc0:
            return False
        if any(f != fis[0] for f in fis):
            return False
        if any(i.m in ('rdch', 'wrch', 'rchcnt', 'hbr', 'stop') for i in seq):
            return False
        T = sch['T']
        Tb = T[-1]
        W = {}
        for k, ins in enumerate(seq):
            d, _ = regs_of(ins)
            for r in d:
                W[r] = T[k] + ins.lat
        for r, D in sch['ext'].items():
            if r in W and W[r] > Tb + 1 + D:
                return False
        return True

    def gen_slow(self, pc0, seq, bad, dsts, srcs, pair, fis):
        """the block with the timing model's checks at run time (the instructions' order makes some unnecessary)"""
        g = Gen()
        e = g.e
        e('st = 0')
        e('du = 0')
        n = len(seq)
        nadv = [0] * (n + 1)                     # non-pairable instructions among 0 .. k - 1
        for k in range(n):
            nadv[k + 1] = nadv[k] + (0 if pair[k] else 1)
        known = {}                               # register -> k: its ready time <= t of instruction k, surely
        writer = {}                              # register -> (k, latency) of its last writer in the block
        fi_prev = None
        seg_n = 0
        seg_st = seg_du = False
        hint_local = None                        # (branch address, target or None, time expression)
        Tlast = None

        def flush_seg(fi):
            nonlocal seg_n, seg_st, seg_du
            if seg_n:
                e('FN[%d] += %d' % (fi, seg_n))
            if seg_st:
                e('FS[%d] += st; st = 0' % fi)
            if seg_du:
                e('FD[%d] += du; du = 0' % fi)
            seg_n = 0
            seg_st = seg_du = False

        for k, ins in enumerate(seq):
            fi = fis[k]
            if k and fi != fi_prev:
                flush_seg(fi_prev)
            # -- the issue time
            dyn = []
            for r in srcs[k]:
                kr = known.get(r)
                if kr is not None and kr <= k - 1:
                    continue
                wb = writer.get(r)
                if wb is not None:
                    j, Lt = wb
                    adv = nadv[k] - nadv[j + 1]
                    if adv >= Lt or (not pair[k] and adv + 1 >= Lt):
                        continue
                    dyn.append('d%d' % r)
                else:
                    dyn.append('RD[%d]' % r)
            if dyn:
                seg_st = True
                e('x = %s' % dyn[0])
                for dx in dyn[1:]:
                    e('y = %s' % dx)
                    e('if y > x: x = y')
            if pair[k]:
                seg_du = True
                if not dyn:
                    e('du += 1')
                    T = 'tn - 1'
                else:
                    e('if x < tn: t = tn - 1; du += 1')
                    e('elif x > tn: st += x - tn; t = x')
                    e('else: t = tn')
                    T = 't'
            else:
                if not dyn:
                    T = 'tn'
                else:
                    e('if x > tn: st += x - tn; t = x')
                    e('else: t = tn')
                    T = 't'
            seg_n += 1
            for r in srcs[k]:
                if r not in known:
                    known[r] = k
            # -- the function's cycles: from the issue of its first instruction
            if k == 0:
                e('if PF[0] != %d:' % fi)
                e('    FC[PF[0]] += %s - PF[1]; PF[0] = %d; PF[1] = %s' % (T, fi, T))
            elif fi != fi_prev:
                e('FC[PF[0]] += %s - PF[1]; PF[0] = %d; PF[1] = %s' % (T, fi, T))
            fi_prev = fi
            m = ins.m
            if m in BRANCHES:
                Tlast = T
                break
            if m == 'rdch' and ins.ops[1][1] == 29:
                flush_seg(fi)
            if m in HINTS:                       # (the hint's branch, target and time, for a branch of this block)
                e('th = %s' % T)
                hint_local = (ins.ops[0][1], ins.ops[1][1] if m != 'hbr' else None, 'th')
            if m == 'stop':
                e('STOP(%d)' % ins.addr)
                return g.L
            if not gen_sem(g, ins, T):
                e('UNK(%d, "not emulated")' % ins.addr)
                return g.L
            for d in dsts[k]:
                e('d%d = %s + %d' % (d, T, ins.lat))
                g.dready.add(d)
                writer[d] = (k, ins.lat)
                known.pop(d, None)
            if T == 'tn':
                e('tn += 1')
            elif T == 't':
                e('tn = t + 1')
        if Tlast is None:
            # the block ends without a branch: an instruction that is not there / has no pipe in the model
            if fi_prev is not None:
                flush_seg(fi_prev)
            e('UNK(%d, "%s")' % (bad, 'no instruction' if self.prog.get(bad) is None else
                                 'no pipe in the timing model for'))
            return g.L
        br = seq[-1]
        cond, tgt, tstat = self.branch_parts(g, br)
        for d in dsts[-1]:
            e('d%d = %s + %d' % (d, Tlast, br.lat))
            g.dready.add(d)
        self.gen_pen(g, br, cond, tgt, tstat, Tlast, None, hint_local)
        e('tn = %s + 1 + pen' % Tlast)
        e('if pen: FP[%d] += pen' % fi_prev)
        flush_seg(fi_prev)
        for r in sorted(g.dirty):
            e('R[%d] = r%d' % (r, r))
        for r in sorted(g.dready):
            e('RD[%d] = d%d' % (r, r))
        e('S[0] = tn')
        e('return npc')
        return g.L

    def branch_parts(self, g, ins):
        """the branch's link register write and target: (condition or None, target expression, static target or
           None)"""
        e = g.e
        m, o = ins.m, ins.ops
        npc_seq = (ins.addr + 4) & (J.LS - 1)
        if m in ('br', 'bra'):
            return None, '%d' % o[0][1], o[0][1]
        if m in ('brsl', 'brasl'):
            e('%s = %#x' % (g.wr(o[0][1]), npc_seq << 96))
            e('CALLS[%d] += 1' % self.fi_of[(o[1][1] & (J.LS - 4)) >> 2])
            return None, '%d' % o[1][1], o[1][1]
        if m == 'bi':
            e('tg = (%s >> 96) & 0x3fffc' % g.rd(o[0][1]))
            return None, 'tg', None
        if m == 'bisl':
            e('tg = (%s >> 96) & 0x3fffc' % g.rd(o[1][1]))
            e('%s = %#x' % (g.wr(o[0][1]), npc_seq << 96))
            e('CALLS[FIO[tg >> 2]] += 1')
            return None, 'tg', None
        v = g.rd(o[0][1])
        h = m in ('brhz', 'brhnz', 'bihz', 'bihnz')
        x = '((%s >> 96) & 0xffff)' % v if h else '(%s >> 96)' % v
        cond = '%s %s 0' % (x, '==' if m in ('brz', 'brhz', 'biz', 'bihz') else '!=')
        if m in ('brz', 'brnz', 'brhz', 'brhnz'):
            return cond, '%d' % o[1][1], o[1][1]
        e('tg = (%s >> 96) & 0x3fffc' % g.rd(o[1][1]))
        return cond, 'tg', None

    def gen_pen(self, g, ins, cond, tgt, tstat, T, Tstat, hint_local):
        """pen and npc: a taken branch costs 18 cycles unless the last hint names it with its target (then the rest
           of the 11 cycles a hint needs, if any); a hinted branch not taken costs 18"""
        e = g.e
        A = ins.addr
        npc_seq = (A + 4) & (J.LS - 1)
        hinted = tmatch = None                   # None: known at run time only (H)
        if hint_local is not None:
            hb, htg, th = hint_local
            hinted = hb == A
            if hinted and htg is not None and tstat is not None:
                tmatch = htg == tstat

        def taken(pre):
            if hinted is None:
                e(pre + 'if H[0] == %d and H[1] == %s:' % (A, tgt))
                e(pre + '    x = %s - H[2]; pen = 0 if x >= %d else %d - x' % (T, HINT_MIN, HINT_MIN))
                e(pre + 'else: pen = %d' % BR_PENALTY)
            elif not hinted or tmatch is False:
                e(pre + 'pen = %d' % BR_PENALTY)
            else:
                th = hint_local[2]
                if isinstance(th, int) and Tstat is not None:
                    x = Tstat - th
                    xs = 'pen = %d' % (0 if x >= HINT_MIN else HINT_MIN - x)
                else:
                    xs = 'x = %s - %s; pen = 0 if x >= %d else %d - x' % (T, th, HINT_MIN, HINT_MIN)
                if tmatch:
                    e(pre + xs)
                else:
                    e(pre + 'if H[1] == %s: %s' % (tgt, xs))
                    e(pre + 'else: pen = %d' % BR_PENALTY)

        if cond is None:
            taken('')
            e('npc = %s' % tgt)
        else:
            e('if %s:' % cond)
            taken('    ')
            e('    npc = %s' % tgt)
            e('else:')
            if hinted is None:
                e('    pen = %d if H[0] == %d else 0' % (BR_PENALTY, A))
            else:
                e('    pen = %d' % (BR_PENALTY if hinted else 0))
            e('    npc = %d' % npc_seq)

    # -- the run --------------------------------------------------------------------------------------------------
    def run(self, max_blocks=None):
        R = self.R
        R[0] = P.STOP << 96
        R[1] = 0x3FFD0 << 96                   # (_start's stack pointer at main: __stack - 32)
        blocks = self.blocks
        comp = self.compile_block
        pc = self.entry
        nb = 0
        limit = max_blocks or (1 << 62)
        t0 = time.time()
        try:
            while nb <= limit:
                for _ in range(4096):
                    pc = (blocks[pc >> 2] or comp(pc))()
                nb += 4096
            raise EmuError('more than %d blocks: stopped' % limit)
        except Done:
            pass
        self.seconds = time.time() - t0


def summarize(emu):
    s0, s1 = emu.snap0, emu.snap1
    names = emu.fnames
    fn = {}
    tot = [0, 0, 0, 0, 0, 0]
    for k, name in enumerate(names):
        v = [s1[x][k] - s0[x][k] for x in ('FC', 'FN', 'FD', 'FS', 'FP', 'CALLS')]
        if any(v):
            fn[name] = v
            for i in range(6):
                tot[i] += v[i]
    cycles = s1['t'] - s0['t']
    return cycles, tot, fn


def main():
    a = sys.argv[1:]
    if len(a) < 4:
        print('usage: pxemu.py ELF DUMPDIR N OUT.json [--dis F --nm F] [--max-blocks N] [--dma-at-wait | --check-dma] '
              '[--quiet]')
        sys.exit(2)
    elf, dumpdir, n, out = a[0], a[1], int(a[2]), a[3]
    a = a[4:]
    dis = nm = None
    max_blocks = None
    quiet = False
    while a:
        if a[0] == '--dis':
            dis, a = a[1], a[2:]
        elif a[0] == '--nm':
            nm, a = a[1], a[2:]
        elif a[0] == '--max-blocks':
            max_blocks, a = int(a[1]), a[2:]
        elif a[0] == '--quiet':
            quiet, a = True, a[1:]
        elif a[0] == '--dma-at-wait':
            global DEFER
            DEFER, a = True, a[1:]
        elif a[0] == '--check-dma':
            global CHECK
            DEFER = CHECK = True
            a = a[1:]
        else:
            print('unknown option %s' % a[0])
            sys.exit(2)
    t_start = time.time()
    try:
        dtext, ntext = J.disassemble(elf, dis, nm)
        job = J.Job(dumpdir, n)
        emu = Emu(open(elf, 'rb').read(), dtext, ntext, job)
        emu.run(max_blocks)
    except EmuError as x:
        o = {'error': str(x), 'equal': False, 'job': '%s/job%d' % (dumpdir, n)}
        json.dump(o, open(out, 'w'), indent=1)
        print('pxemu: %s' % x)
        sys.exit(2)
    hz = []
    for (pc, st, ipc), (cnt, a, w) in sorted(emu.hazards.items()):
        hz.append({'access': 'store' if st else 'load', 'pc': '%05x' % pc, 'function': emu.fnames[emu.fi_of[pc >> 2]],
                   'count': cnt, 'ls': '%05x' % a, 'get_ls': '%05x' % w[0] if w else None,
                   'get_size': w[1] if w else None, 'get_ea': '%#x' % w[2] if w else None,
                   'get_tag': w[3] if w else None, 'get_issued_at': '%05x' % ipc if ipc is not None else None,
                   'get_issued_in': emu.fnames[emu.fi_of[ipc >> 2]] if ipc is not None else None})
    cycles, tot, fn = summarize(emu)
    res = J.parse_result(emu.read(job.result_ea, 384))
    bad, first = J.check_out(job, emu.read)
    why = []
    if bad:
        why.append('%d samples differ from the Mac model\'s (first: %s)' % (bad, first))
    if res['magic'] != J.PRES_MAGIC or res['seq'] != job.seq:
        why.append('result block: magic %#x seq %d (job seq %d)' % (res['magic'], res['seq'], job.seq))
    elif res['status'] != 0:
        why.append('result status %d code %d: %s' % (res['status'], res['code'], res['msg']))
    ans = [v for c, v, t in emu.outmb if c == 30]
    d1 = [v for c, v, t in emu.outmb if c == 28]
    if not ans:
        why.append('no answer (interrupt mailbox)')
    else:                                       # (sys_spu_thread_throw_event: 0x40000000 | port << 24 | data0)
        w = ans[-1] & 0xFFFFFF
        if (w >> 8) != (job.seq & 0xFFFF) or (w & 0xFF) != res['status'] or ((ans[-1] >> 24) & 63) != 16 or \
                not d1 or d1[-1] != res['ticks_total']:
            why.append('answer %#x / %s does not match the result' % (ans[-1], d1[-1:] or '-'))
    if hz:
        why.append('%d local store accesses of GETs in flight (first: %s at %s in %s, GET issued at %s in %s)' % (
            sum(h['count'] for h in hz), hz[0]['access'], hz[0]['pc'], hz[0]['function'], hz[0]['get_issued_at'],
            hz[0]['get_issued_in']))
    if emu.mfc_bad:
        why.append('%d DMAs broke the MFC rules or left the dump\'s memory (first: %s)' % (emu.mfc_bad, emu.mfc_text))
    if cycles != tot[0] or cycles != tot[1] - tot[2] + tot[3] + tot[4]:
        why.append('internal: cycles %d, by function %d, instructions - pairs + stalls + penalties %d' % (
            cycles, tot[0], tot[1] - tot[2] + tot[3] + tot[4]))
    d0, d1s = emu.snap0['dma'], emu.snap1['dma']
    o = {'job': '%s/job%d' % (dumpdir, n), 'elf': os.path.abspath(elf), 'equal': not why,
         'why': '; '.join(why) or 'equal', 'mismatch_samples': bad,
         'pic_w': job.pic_w, 'pic_h': job.pic_h, 'log2_ctb': job.log2_ctb,
         'cycles': cycles, 'instructions': tot[1], 'dual': tot[2], 'stall': tot[3], 'penalty': tot[4],
         'ms_3_2GHz': cycles / 3.2e6, 'cycles_per_luma_sample': cycles / (job.pic_w * job.pic_h),
         'functions': {k: {'cycles': v[0], 'instructions': v[1], 'dual': v[2], 'stall': v[3], 'penalty': v[4],
                           'calls': v[5]} for k, v in sorted(fn.items(), key=lambda kv: -kv[1][0])},
         'result': res, 'decrementer_ticks_x40': res['ticks_total'] * 40,
         'dma': {'gets': d1s[0] - d0[0], 'get_bytes': d1s[1] - d0[1], 'puts': d1s[2] - d0[2],
                 'put_bytes': d1s[3] - d0[3], 'lists': d1s[4] - d0[4]},
         'mfc_bad': emu.mfc_bad, 'dma_mode': 'at the tag wait' if DEFER else 'at the issue',
         'pending_get_accesses': hz, 'blocks_compiled': emu.nblocks, 'compile_seconds': emu.compile_s,
         'seconds': emu.seconds, 'total_seconds': time.time() - t_start,
         'instructions_per_second': tot[1] / max(emu.seconds, 1e-9), 'shufb_plans': len(SHC)}
    json.dump(o, open(out, 'w'), indent=1)
    if not quiet:
        print('%s job%d %dx%d: %d cycles (%.2f ms at 3.2 GHz, %.1f per luma sample), %d instructions, %d pairs, '
              'penalties %d, stalls %d; ticks_total %d; %s; %.0f s (%.2f M instructions/s)' % (
                  os.path.basename(dumpdir.rstrip('/')), n, job.pic_w, job.pic_h, cycles, cycles / 3.2e6,
                  cycles / (job.pic_w * job.pic_h), tot[1], tot[2], tot[4], tot[3], res['ticks_total'],
                  'EQUAL' if not why else 'DIFFERS: ' + '; '.join(why), emu.seconds,
                  tot[1] / max(emu.seconds, 1e-9) / 1e6))
    sys.exit(0 if not why else 1)


if __name__ == '__main__':
    main()
