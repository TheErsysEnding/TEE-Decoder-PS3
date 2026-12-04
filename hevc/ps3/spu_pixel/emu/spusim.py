#!/usr/bin/env python3
# spusim.py - leaf 2.3.1: a functional emulator of SPU code (the subset the MC kernels use) with a static timing model,
# to count the cycles of the real compiled kernels call by call.
#
# Timing model (Cell BE Handbook, SPU pipeline): in-order issue; two instructions issue in one cycle when the first is
# an even-pipe instruction at an address = 0 mod 8, the second an odd-pipe one at the next address, neither waits on
# an operand and the second does not read the first's result. Latencies: FX2 2 (add/logic/compare/select/immediates),
# FX3 4 (word shifts/rotates), BO 4 (avgb/absdb/sumb/cntb), FP7 7 (integer multiplies), SHUF 4 (shufb, quadword
# shifts/rotates, masks, gather), LS 6 (loads/stores). Branches: a taken branch without a matching hint (or a hinted
# branch not taken) costs 18 cycles; a hint must be issued at least 11 cycles before its branch (later: the rest of
# those 11 as a stall). Not modelled: instruction fetch stalls (hbrp), DMA contention, the hint's 4-pair window.
import re
import struct
import subprocess
import sys
import os

M128 = (1 << 128) - 1
LS = 262144
BR_PENALTY = 18
HINT_MIN = 11

FX2 = set('a ah ai ahi sf sfh sfi sfhi and andc andi andhi andbi or orc ori orhi orbi xor xori xorhi xorbi nand nor eqv '
          'selb ceq ceqh ceqb ceqi ceqhi ceqbi cgt cgth cgtb cgti cgthi cgtbi clgt clgth clgtb clgti clgthi clgtbi il '
          'ilh ilhu ila iohl xsbh xshw xswd addx cg cgx sfx bg bgx nop clz'.split())
FX3 = set('shl shlh shli shlhi rot roth roti rothi rotm rothm rotmi rothmi rotma rotmah rotmai rotmahi'.split())
BO = set('cntb absdb avgb sumb'.split())
FP7 = set('mpy mpyu mpyi mpyui mpya mpyh mpys mpyhh mpyhha mpyhhu mpyhhau'.split())
SHUF = set('shufb shlqbi shlqbii shlqby shlqbyi shlqbybi rotqbi rotqbii rotqby rotqbyi rotqbybi rotqmbi rotqmbii '
           'rotqmby rotqmbyi rotqmbybi cbd cbx chd chx cwd cwx cdd cdx fsm fsmb fsmh fsmbi gb gbb gbh orx'.split())
LSI = set('lqd lqx lqa lqr stqd stqx stqa stqr'.split())
BRI = set('br bra brsl brasl bi bisl brz brnz brhz brhnz biz binz bihz bihnz hbr hbra hbrr hbrp lnop stop sync dsync'.split())


def pipe_lat(m):
    if m in FX2: return 'E', 2
    if m in FX3: return 'E', 4
    if m in BO: return 'E', 4
    if m in FP7: return 'E', 7
    if m in SHUF: return 'O', 4
    if m in LSI: return 'O', 6
    if m in BRI: return 'O', 1
    raise KeyError(m)


def s(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


def words(v): return [(v >> (96 - 32 * i)) & 0xFFFFFFFF for i in range(4)]
def halves(v): return [(v >> (112 - 16 * i)) & 0xFFFF for i in range(8)]
def bytes_(v): return [(v >> (120 - 8 * i)) & 0xFF for i in range(16)]
def from_words(ws): return sum((w & 0xFFFFFFFF) << (96 - 32 * i) for i, w in enumerate(ws))
def from_halves(hs): return sum((h & 0xFFFF) << (112 - 16 * i) for i, h in enumerate(hs))
def from_bytes(bs): return sum((b & 0xFF) << (120 - 8 * i) for i, b in enumerate(bs))


def splat_w(x): return from_words([x] * 4)


class Instr:
    __slots__ = ('addr', 'm', 'ops', 'pipe', 'lat', 'text')


def parse_dis(text):
    prog = {}
    for line in text.splitlines():
        mm = re.match(r'\s*([0-9a-f]+):\t([0-9a-f ]{11}) \t(\S+)\s*(.*)$', line)
        if not mm:
            continue
        ins = Instr()
        ins.addr = int(mm.group(1), 16)
        ins.m = mm.group(3)
        rest = mm.group(4).split('#')[0].strip()
        ops = []
        if rest:
            for tok in rest.split(','):
                tok = tok.strip()
                if tok.startswith('$ch'):
                    ops.append(('c', int(tok[3:])))
                elif tok.startswith('$'):
                    ops.append(('r', int(tok[1:])))
                elif '<' in tok:
                    ops.append(('a', int(tok.split()[0], 16)))
                elif '(' in tok:
                    q = re.match(r'(-?\d+)\(\$(\d+)\)', tok)
                    ops.append(('m', int(q.group(1)), int(q.group(2))))
                elif re.match(r'-?\d+$', tok):
                    ops.append(('i', int(tok)))
                elif re.match(r'[0-9a-f]+$', tok):
                    ops.append(('a', int(tok, 16)))
                else:
                    raise ValueError(line)
        ins.ops = ops
        ins.text = mm.group(3) + ' ' + rest
        try:
            ins.pipe, ins.lat = pipe_lat(ins.m)
        except KeyError:
            ins.pipe, ins.lat = None, None
        prog[ins.addr] = ins
    return prog


def load_elf(path, mem):
    data = open(path, 'rb').read()
    e_phoff, = struct.unpack('>I', data[28:32])
    e_phentsize, e_phnum = struct.unpack('>HH', data[42:46])
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz = struct.unpack('>IIIIII', data[off:off + 24])
        if p_type == 1:
            mem[p_vaddr:p_vaddr + p_filesz] = data[p_offset:p_offset + p_filesz]


def symbols(path, tool='spu-nm'):
    out = subprocess.run([tool, '-S', path], capture_output=True, text=True, check=True).stdout
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4:
            syms[p[3]] = (int(p[0], 16), int(p[1], 16))
        elif len(p) == 3:
            syms[p[2]] = (int(p[0], 16), 0)
    return syms


class SPU:
    def __init__(self, prog, mem):
        self.prog = prog
        self.mem = mem
        self.r = [0] * 128
        self.ready = [0] * 128
        self.cycles = 0
        self.count = 0
        self.dual = 0
        self.penalty = 0
        self.stall = 0
        self.pipe_e = 0
        self.pipe_o = 0
        self.log = None
        self.prof = None
        self._lastpc = None
        self._lastt = 0

    def lq(self, a):
        a &= (LS - 1) & ~15
        return int.from_bytes(self.mem[a:a + 16], 'big')

    def sq(self, a, v):
        a &= (LS - 1) & ~15
        self.mem[a:a + 16] = (v & M128).to_bytes(16, 'big')

    def pref(self, reg): return words(self.r[reg])[0]

    def run(self, pc, stop_pc, max_steps=10_000_000):
        t_next = 0          # earliest issue of the next instruction
        last = None          # (instr, issue time) of the previous instruction, for pairing
        hint = None          # (branch addr, target, issue time)
        steps = 0
        while pc != stop_pc:
            steps += 1
            if steps > max_steps:
                raise RuntimeError('too many steps')
            ins = self.prog.get(pc)
            if ins is None:
                raise RuntimeError('no instruction at %x' % pc)
            if ins.pipe is None:
                raise RuntimeError('unknown instruction %s at %x' % (ins.text, pc))
            dsts, srcs = self.regs(ins)
            ready = max([self.ready[x] for x in srcs], default=0)
            t = max(t_next, ready)
            paired = False
            if last is not None:
                li, lt = last
                if (li.addr % 8 == 0 and li.addr + 4 == ins.addr and li.pipe == 'E' and ins.pipe == 'O'
                        and not (set(srcs) & set(self.regs(li)[0])) and max(ready, lt) <= lt and t_next == lt + 1):
                    t = lt
                    paired = True
            if not paired:
                self.stall += t - t_next
            self.count += 1
            if paired:
                self.dual += 1
            if ins.pipe == 'E':
                self.pipe_e += 1
            else:
                self.pipe_o += 1
            npc, taken, target = self.execute(ins)
            for d in dsts:
                self.ready[d] = t + ins.lat
            t_next = t + 1
            last = (ins, t)
            if ins.m in ('hbr', 'hbra', 'hbrr'):
                b = ins.ops[0][1]
                if ins.m == 'hbr':
                    tgt = self.pref(ins.ops[1][1]) & (LS - 4)
                else:
                    tgt = ins.ops[1][1]
                hint = (b, tgt, t)
            if ins.m in ('br', 'bra', 'brsl', 'brasl', 'bi', 'bisl', 'brz', 'brnz', 'brhz', 'brhnz', 'biz', 'binz',
                         'bihz', 'bihnz'):
                hinted = hint is not None and hint[0] == ins.addr
                if taken:
                    if hinted and hint[1] == target:
                        d = t - hint[2]
                        pen = 0 if d >= HINT_MIN else HINT_MIN - d
                    else:
                        pen = BR_PENALTY
                else:
                    pen = BR_PENALTY if hinted else 0
                self.penalty += pen
                if pen and self.log is not None:
                    self.log[(ins.addr, taken, pen, None if hint is None else hint[0])] = \
                        self.log.get((ins.addr, taken, pen, None if hint is None else hint[0]), 0) + 1
                t_next = t + 1 + pen
                last = None
            if self.prof is not None:
                if self._lastpc is not None:
                    self.prof[self._lastpc] = self.prof.get(self._lastpc, 0) + (t - self._lastt)
                self._lastpc, self._lastt = ins.addr, t
            pc = npc
            self.cycles = t_next
        return self.cycles

    def regs(self, ins):
        m, o = ins.m, ins.ops
        R = lambda k: o[k][1]
        if m in ('stqd',):
            return [], [R(0), o[1][2]]
        if m in ('stqx',):
            return [], [R(0), R(1), R(2)]
        if m in ('stqr', 'stqa'):
            return [], [R(0)]
        if m in ('lqd', 'cbd', 'chd', 'cwd', 'cdd'):
            return [R(0)], [o[1][2]]
        if m in ('lqr', 'lqa', 'il', 'ilh', 'ilhu', 'ila', 'fsmbi'):
            return [R(0)], []
        if m == 'iohl':
            return [R(0)], [R(0)]
        if m in ('br', 'bra', 'hbrr', 'hbra', 'hbrp', 'lnop', 'stop', 'sync', 'dsync'):
            return [], []
        if m == 'nop':
            return [], []
        if m in ('brsl', 'brasl'):
            return [R(0)], []
        if m in ('brz', 'brnz', 'brhz', 'brhnz'):
            return [], [R(0)]
        if m == 'bi':
            return [], [R(0)]
        if m == 'bisl':
            return [R(0)], [R(1)]
        if m in ('biz', 'binz', 'bihz', 'bihnz'):
            return [], [R(0), R(1)]
        if m == 'hbr':
            return [], [R(1)]
        if m in ('mpyhha', 'mpyhhau', 'addx', 'sfx', 'cgx', 'bgx'):
            return [R(0)], [R(k) for k in range(1, len(o)) if o[k][0] == 'r'] + [R(0)]
        return [R(0)], [o[k][1] for k in range(1, len(o)) if o[k][0] == 'r']

    def execute(self, ins):
        m, o, r = ins.m, ins.ops, self.r
        R = lambda k: r[o[k][1]]
        I = lambda k: o[k][1]
        rt = o[0][1] if o and o[0][0] == 'r' else None
        npc = ins.addr + 4
        taken, target = False, None

        def setw(f):
            r[rt] = from_words(f)

        def setr(v):
            r[rt] = v & M128

        if m in ('nop', 'lnop', 'hbrp', 'hbr', 'hbra', 'hbrr', 'sync', 'dsync'):
            pass
        elif m == 'lqd':
            setr(self.lq(self.pref(o[1][2]) + o[1][1]))
        elif m == 'lqx':
            setr(self.lq(self.pref(o[1][1]) + self.pref(o[2][1])))
        elif m in ('lqr', 'lqa'):
            setr(self.lq(I(1)))
        elif m == 'stqd':
            self.sq(self.pref(o[1][2]) + o[1][1], R(0))
        elif m == 'stqx':
            self.sq(self.pref(o[1][1]) + self.pref(o[2][1]), R(0))
        elif m in ('stqr', 'stqa'):
            self.sq(I(1), R(0))
        elif m == 'il':
            setr(splat_w(s(I(1), 16)))
        elif m == 'ilh':
            setr(from_halves([I(1)] * 8))
        elif m == 'ilhu':
            setr(splat_w(I(1) << 16))
        elif m == 'ila':
            setr(splat_w(I(1) & 0x3FFFF))
        elif m == 'iohl':
            setr(from_words([w | (I(1) & 0xFFFF) for w in words(R(0))]))
        elif m in ('fsm', 'fsmh', 'fsmb'):
            v = self.pref(o[1][1])
            if m == 'fsm':
                setr(from_words([0xFFFFFFFF if (v >> (3 - i)) & 1 else 0 for i in range(4)]))
            elif m == 'fsmh':
                setr(from_halves([0xFFFF if (v >> (7 - i)) & 1 else 0 for i in range(8)]))
            else:
                setr(from_bytes([0xFF if (v >> (15 - i)) & 1 else 0 for i in range(16)]))
        elif m == 'fsmbi':
            v = I(1)
            setr(from_bytes([0xFF if (v >> (15 - i)) & 1 else 0 for i in range(16)]))
        elif m in ('a', 'sf', 'and', 'or', 'xor', 'andc', 'orc', 'nand', 'nor', 'eqv', 'ceq', 'cgt', 'clgt'):
            A, B = words(R(1)), words(R(2))
            f = {'a': lambda x, y: x + y, 'sf': lambda x, y: y - x, 'and': lambda x, y: x & y,
                 'or': lambda x, y: x | y, 'xor': lambda x, y: x ^ y, 'andc': lambda x, y: x & ~y,
                 'orc': lambda x, y: x | ~y, 'nand': lambda x, y: ~(x & y), 'nor': lambda x, y: ~(x | y),
                 'eqv': lambda x, y: ~(x ^ y),
                 'ceq': lambda x, y: -1 if x == y else 0,
                 'cgt': lambda x, y: -1 if s(x, 32) > s(y, 32) else 0,
                 'clgt': lambda x, y: -1 if x > y else 0}[m]
            setw([f(x, y) for x, y in zip(A, B)])
        elif m in ('ai', 'sfi', 'andi', 'ori', 'xori', 'ceqi', 'cgti', 'clgti'):
            A, v = words(R(1)), s(I(2), 10) & 0xFFFFFFFF
            f = {'ai': lambda x: x + v, 'sfi': lambda x: v - x, 'andi': lambda x: x & v, 'ori': lambda x: x | v,
                 'xori': lambda x: x ^ v, 'ceqi': lambda x: -1 if x == v else 0,
                 'cgti': lambda x: -1 if s(x, 32) > s(v, 32) else 0, 'clgti': lambda x: -1 if x > v else 0}[m]
            setw([f(x) for x in A])
        elif m in ('ah', 'sfh', 'ceqh', 'cgth', 'clgth', 'andhi', 'orhi', 'xorhi', 'ahi', 'sfhi', 'ceqhi', 'cgthi',
                   'clgthi'):
            A = halves(R(1))
            if m.endswith('i'):
                B = [s(I(2), 10) & 0xFFFF] * 8
                mm = m[:-1]
            else:
                B = halves(R(2))
                mm = m
            f = {'ah': lambda x, y: x + y, 'sfh': lambda x, y: y - x, 'ceqh': lambda x, y: -1 if x == y else 0,
                 'cgth': lambda x, y: -1 if s(x, 16) > s(y, 16) else 0, 'clgth': lambda x, y: -1 if x > y else 0,
                 'andh': lambda x, y: x & y, 'orh': lambda x, y: x | y, 'xorh': lambda x, y: x ^ y}[mm]
            r[rt] = from_halves([f(x, y) for x, y in zip(A, B)])
        elif m in ('ceqb', 'cgtb', 'clgtb', 'ceqbi', 'cgtbi', 'clgtbi', 'andbi', 'orbi', 'xorbi'):
            A = bytes_(R(1))
            if m.endswith('bi'):
                B = [I(2) & 0xFF] * 16
                mm = m[:-1]
            else:
                B = bytes_(R(2))
                mm = m
            f = {'ceqb': lambda x, y: -1 if x == y else 0, 'cgtb': lambda x, y: -1 if s(x, 8) > s(y, 8) else 0,
                 'clgtb': lambda x, y: -1 if x > y else 0, 'andb': lambda x, y: x & y, 'orb': lambda x, y: x | y,
                 'xorb': lambda x, y: x ^ y}[mm]
            r[rt] = from_bytes([f(x, y) for x, y in zip(A, B)])
        elif m == 'selb':
            a_, b_, c_ = R(1), R(2), R(3)
            setr((a_ & ~c_) | (b_ & c_))
        elif m == 'shufb':
            ab = bytes_(R(1)) + bytes_(R(2))
            out = []
            for c in bytes_(R(3)):
                if c >= 0xE0:
                    out.append(0x80)
                elif c >= 0xC0:
                    out.append(0xFF)
                elif c >= 0x80:
                    out.append(0)
                else:
                    out.append(ab[c & 31])
            setr(from_bytes(out))
        elif m in ('rotqby', 'rotqbyi', 'shlqby', 'shlqbyi', 'rotqmby', 'rotqmbyi', 'rotqbybi', 'shlqbybi',
                   'rotqmbybi'):
            v = R(1)
            if m.endswith('i'):
                n = I(2)
            else:
                n = self.pref(o[2][1])
            if m.endswith('bybi'):
                n = n >> 3
            if m.startswith('rotqby'):
                n &= 15
                setr(((v << (8 * n)) | (v >> (128 - 8 * n))) if n else v)
            elif m.startswith('shlqby'):
                n &= 31
                setr(0 if n >= 16 else v << (8 * n))
            else:
                n = (-n) & 31
                setr(0 if n >= 16 else v >> (8 * n))
        elif m in ('rotqbi', 'rotqbii', 'shlqbi', 'shlqbii', 'rotqmbi', 'rotqmbii'):
            v = R(1)
            n = I(2) if m.endswith('ii') else self.pref(o[2][1])
            if m.startswith('rotqbi'):
                n &= 7
                setr(((v << n) | (v >> (128 - n))) if n else v)
            elif m.startswith('shlqbi'):
                setr(v << (n & 7))
            else:
                setr(v >> ((-n) & 7))
        elif m in ('cbd', 'chd', 'cwd', 'cdd', 'cbx', 'chx', 'cwx', 'cdx'):
            if m.endswith('d'):
                ea = self.pref(o[1][2]) + o[1][1]
            else:
                ea = self.pref(o[1][1]) + self.pref(o[2][1])
            pat = list(range(0x10, 0x20))
            if m[1] == 'b':
                pat[ea & 15] = 3
            elif m[1] == 'h':
                k = ea & 14
                pat[k:k + 2] = [2, 3]
            elif m[1] == 'w':
                k = ea & 12
                pat[k:k + 4] = [0, 1, 2, 3]
            else:
                k = ea & 8
                pat[k:k + 8] = list(range(8))
            setr(from_bytes(pat))
        elif m in ('shli', 'shl', 'rotmi', 'rotm', 'rotmai', 'rotma', 'roti', 'rot'):
            A = words(R(1))
            N = [I(2)] * 4 if m.endswith('i') else words(R(2))
            out = []
            for x, n in zip(A, N):
                if m in ('shli', 'shl'):
                    n &= 63
                    out.append(0 if n >= 32 else x << n)
                elif m in ('rotmi', 'rotm'):
                    n = (-n) & 63
                    out.append(0 if n >= 32 else x >> n)
                elif m in ('rotmai', 'rotma'):
                    n = (-n) & 63
                    out.append(s(x, 32) >> min(n, 31))
                else:
                    n &= 31
                    out.append(((x << n) | (x >> (32 - n))) if n else x)
            setw(out)
        elif m in ('shlhi', 'shlh', 'rothmi', 'rothm', 'rotmahi', 'rotmah', 'rothi', 'roth'):
            A = halves(R(1))
            N = [I(2)] * 8 if m.endswith('i') else halves(R(2))
            out = []
            for x, n in zip(A, N):
                if m in ('shlhi', 'shlh'):
                    n &= 31
                    out.append(0 if n >= 16 else x << n)
                elif m in ('rothmi', 'rothm'):
                    n = (-n) & 31
                    out.append(0 if n >= 16 else x >> n)
                elif m in ('rotmahi', 'rotmah'):
                    n = (-n) & 31
                    out.append(s(x, 16) >> min(n, 15))
                else:
                    n &= 15
                    out.append(((x << n) | (x >> (16 - n))) if n else x)
            r[rt] = from_halves(out)
        elif m in ('mpy', 'mpyu', 'mpya', 'mpyh', 'mpys', 'mpyhh', 'mpyhha', 'mpyhhu', 'mpyhhau', 'mpyi', 'mpyui'):
            A = words(R(1))
            B = words(R(2)) if m not in ('mpyi', 'mpyui') else [s(I(2), 10) & 0xFFFF] * 4
            out = []
            C = words(R(3)) if m == 'mpya' else words(r[rt]) if m in ('mpyhha', 'mpyhhau') else None
            for k, (x, y) in enumerate(zip(A, B)):
                if m in ('mpy', 'mpya', 'mpyi'):
                    p = s(x, 16) * s(y, 16)
                elif m in ('mpyu', 'mpyui'):
                    p = (x & 0xFFFF) * (y & 0xFFFF)
                elif m == 'mpyh':
                    p = ((x >> 16) * (y & 0xFFFF)) << 16
                elif m == 'mpys':
                    p = (s(x, 16) * s(y, 16)) >> 16
                elif m in ('mpyhh', 'mpyhha'):
                    p = s(x >> 16, 16) * s(y >> 16, 16)
                else:
                    p = (x >> 16) * (y >> 16)
                if C is not None:
                    p += C[k]
                out.append(p)
            setw(out)
        elif m in ('avgb', 'absdb'):
            A, B = bytes_(R(1)), bytes_(R(2))
            if m == 'avgb':
                r[rt] = from_bytes([(x + y + 1) >> 1 for x, y in zip(A, B)])
            else:
                r[rt] = from_bytes([abs(x - y) for x, y in zip(A, B)])
        elif m == 'sumb':                   # (leaf 3.1) per word: RB's 4 bytes summed in the high halfword, RA's in the low
            A, B = bytes_(R(1)), bytes_(R(2))
            hs = []
            for k in range(4):
                hs += [sum(B[4 * k:4 * k + 4]), sum(A[4 * k:4 * k + 4])]
            r[rt] = from_halves(hs)
        elif m == 'cntb':                   # (leaf 3.1) the ones in each byte
            r[rt] = from_bytes([bin(x).count('1') for x in bytes_(R(1))])
        elif m == 'xsbh':
            r[rt] = from_halves([s(h & 0xFF, 8) for h in halves(R(1))])
        elif m == 'xshw':
            setw([s(w & 0xFFFF, 16) for w in words(R(1))])
        elif m in ('br', 'bra'):
            taken, target = True, I(0)
        elif m in ('brsl', 'brasl'):
            r[rt] = splat_w(npc) & from_words([0xFFFFFFFF, 0, 0, 0])
            taken, target = True, I(1)
        elif m in ('brz', 'brnz', 'brhz', 'brhnz'):
            v = self.pref(rt)
            if m.startswith('brh'):
                v &= 0xFFFF
            z = v == 0
            if (m in ('brz', 'brhz')) == z:
                taken, target = True, I(1)
        elif m == 'bi':
            taken, target = True, self.pref(rt) & (LS - 4)
        elif m == 'bisl':
            target = self.pref(o[1][1]) & (LS - 4)
            r[rt] = from_words([npc, 0, 0, 0])
            taken = True
        elif m in ('biz', 'binz'):
            v = self.pref(rt)
            if (m == 'biz') == (v == 0):
                taken, target = True, self.pref(o[1][1]) & (LS - 4)
        elif m == 'stop':
            raise RuntimeError('stop')
        else:
            raise RuntimeError('not emulated: %s at %x' % (ins.text, ins.addr))
        if taken:
            npc = target
        return npc, taken, target


# ---- libvpx's convolution, the reference -------------------------------------------------------------------------
def ref_convolve(src, sstride, sx, sy, kx, ky, w, h, dst, dstride, dx, dy, avg):
    """src/dst: bytearrays; (sx, sy) the block's first sample; kx/ky: 8 taps each"""
    def clip(v): return 0 if v < 0 else 255 if v > 255 else v
    tmp = [[0] * w for _ in range(h + 7)]
    for r_ in range(h + 7):
        for c in range(w):
            acc = sum(src[(sy - 3 + r_) * sstride + sx - 3 + c + k] * kx[k] for k in range(8))
            tmp[r_][c] = clip((acc + 64) >> 7)
    for r_ in range(h):
        for c in range(w):
            acc = sum(tmp[r_ + k][c] * ky[k] for k in range(8))
            v = clip((acc + 64) >> 7)
            a = (dy + r_) * dstride + dx + c
            dst[a] = (dst[a] + v + 1) >> 1 if avg else v


if __name__ == '__main__':
    print('library module; see mcbench.py')
