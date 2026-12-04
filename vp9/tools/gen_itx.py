#!/usr/bin/env python3
"""TEE VP9 SPU Test: libvpx's 1-D inverse transforms (idct4/8/16/32, iadst4/8/16 from common/vp9_refdsp.c) as SPU SIMD
code, 8 transforms side by side (one per halfword lane). Writes ps3/spu_pixel/source/simd_itx_gen.h.

The C is read statement by statement and evaluated symbolically:
  - a product sum (temp1 = a * c1 + b * c2, s0 = x0 * c + ..., (a + b) * c) stays a list of (vector, constant) terms
  - WRAPLOW(dct_const_round_shift(sum)) becomes (sum of the products + 2^13) >> 14 per lane: mpyhha on the even
    halfwords, mpya on the odd ones (32-bit), shifted and packed back to halfwords
  - WRAPLOW(a +- b ...) becomes halfword adds (16-bit, as libvpx's int16 step arrays and its SSE2 code)
(leaf 2.3.4, M3.6) PARTIAL: the same transforms for inputs that are zero beyond the first k (idct16 and idct32 with
k = 4 and 8; libvpx's idct16x16_10/_38 and idct32x32_34 use such kernels for their columns). A zero input is an empty
term list: its products drop out of the sums, a WRAPLOW of a single vector is that vector, a rounding of nothing is 0
((0 + 2^13) >> 14). Every value left is computed by the same instructions, in 32 or 16 bits, as in the full kernel,
so for inputs that are zero there the output is the full kernel's bit for bit. A rounding or a sum that comes out the
same as one before (in the partial kernels: e.g. (in[0] + in[16]) * c16 and (in[0] - in[16]) * c16) is computed once.
Usage: python3 -I tools/gen_itx.py <repo root>
"""
import re
import sys

COS = {1: 16364, 2: 16305, 3: 16207, 4: 16069, 5: 15893, 6: 15679, 7: 15426, 8: 15137, 9: 14811, 10: 14449, 11: 14053,
       12: 13623, 13: 13160, 14: 12665, 15: 12140, 16: 11585, 17: 11003, 18: 10394, 19: 9760, 20: 9102, 21: 8423,
       22: 7723, 23: 7005, 24: 6270, 25: 5520, 26: 4756, 27: 3981, 28: 3196, 29: 2404, 30: 1606, 31: 804}
SIN = {1: 5283, 2: 9929, 3: 13377, 4: 15212}
FUNCS = ['idct4_c', 'iadst4_c', 'idct8_c', 'iadst8_c', 'idct16_c', 'iadst16_c', 'idct32_c']
PARTIAL = [('idct16_c', 4), ('idct16_c', 8), ('idct32_c', 4), ('idct32_c', 8)]   # (function, inputs that may be nonzero)


class Lin:
    """sum of constant * vector terms (a vector is a C variable name)"""

    def __init__(self, terms=None):
        self.t = dict(terms or {})

    def add(self, other, sign=1):
        r = Lin(self.t)
        for k, v in other.t.items():
            r.t[k] = r.t.get(k, 0) + sign * v
            if r.t[k] == 0:
                del r.t[k]
        return r

    def scale(self, c):
        return Lin({k: v * c for k, v in self.t.items() if v * c})


class Round:
    def __init__(self, lin):
        self.lin = lin


class Gen:
    def __init__(self, name, nin=None):
        self.name = name
        self.nin = nin          # inputs nin.. are zero (None: all may be nonzero)
        self.vars = {}          # C variable -> Lin (or Round, briefly)
        self.code = []
        self.consts = {}
        self.ntmp = 0
        self.inputs = set()
        self.done = {}          # a rounding's or a sum's terms -> the vector that holds it

    def const(self, c):
        if c not in self.consts:
            self.consts[c] = 'k%s%d' % ('m' if c < 0 else '', abs(c))
        return self.consts[c]

    def tmp(self):
        self.ntmp += 1
        return 't%d' % self.ntmp

    def round(self, lin):
        if not lin.t:
            return Lin()                 # rounding nothing is 0
        key = ('round',) + tuple(sorted(lin.t.items()))
        if key in self.done:
            return Lin({self.done[key]: 1})
        name = self.tmp()
        self.done[key] = name
        lines = []
        first = True
        for v, c in sorted(lin.t.items()):
            if abs(c) > 32767:
                raise ValueError('%s: constant %d does not fit a halfword' % (self.name, c))
            k = self.const(c)
            if first:
                lines.append('e = spu_mhhadd(%s, %s, rnd); o = spu_madd(%s, %s, rnd);' % (v, k, v, k))
                first = False
            else:
                lines.append('e = spu_mhhadd(%s, %s, e); o = spu_madd(%s, %s, o);' % (v, k, v, k))
        lines.append('%s = (qh)spu_shuffle((qb)spu_rlmaska(e, -14), (qb)spu_rlmaska(o, -14), pk);' % name)
        self.code.append('{ qw e, o; ' + ' '.join(lines) + ' }')
        return Lin({name: 1})

    def wrap(self, lin):
        """WRAPLOW of a sum of +-1 vectors: halfword adds"""
        if not lin.t:
            return Lin()                 # a sum of zeros
        if len(lin.t) == 1:
            (v, c), = lin.t.items()
            if c == 1:
                return lin
        for c in lin.t.values():
            if c not in (1, -1):
                raise ValueError('%s: WRAPLOW of a product sum without rounding' % self.name)
        key = ('wrap',) + tuple(sorted(lin.t.items()))
        if key in self.done:
            return Lin({self.done[key]: 1})
        pos = [v for v, c in sorted(lin.t.items()) if c == 1]
        neg = [v for v, c in sorted(lin.t.items()) if c == -1]
        expr = pos[0] if pos else 'zero'
        for v in pos[1:]:
            expr = 'spu_add(%s, %s)' % (expr, v)
        for v in neg:
            expr = 'spu_sub(%s, %s)' % (expr, v)
        name = self.tmp()
        self.done[key] = name
        self.code.append('%s = %s;' % (name, expr))
        return Lin({name: 1})


TOK = re.compile(r'\s*(?:(\d+)|([A-Za-z_][A-Za-z_0-9]*)|(.))')


def tokenize(s):
    out = []
    pos = 0
    s = s.strip()
    while pos < len(s):
        m = TOK.match(s, pos)
        if not m:
            break
        pos = m.end()
        if m.group(1):
            out.append(('num', int(m.group(1))))
        elif m.group(2):
            out.append(('id', m.group(2)))
        elif m.group(3) and not m.group(3).isspace():
            out.append(('op', m.group(3)))
    return out


class Parser:
    TYPES = {'int16_t', 'int', 'tran_high_t', 'tran_low_t'}

    def __init__(self, g, toks):
        self.g = g
        self.t = toks
        self.i = 0

    def peek(self, k=0):
        return self.t[self.i + k] if self.i + k < len(self.t) else (None, None)

    def take(self, kind=None, val=None):
        tk = self.peek()
        if (kind and tk[0] != kind) or (val is not None and tk[1] != val):
            raise ValueError('%s: expected %s %s, got %s' % (self.g.name, kind, val, tk))
        self.i += 1
        return tk

    def expr(self):
        v = self.term()
        while self.peek() in (('op', '+'), ('op', '-')):
            op = self.take()[1]
            w = self.term()
            v = self.addv(v, w, 1 if op == '+' else -1)
        return v

    def addv(self, a, b, sign):
        if isinstance(a, int) and isinstance(b, int):
            return a + sign * b
        if isinstance(a, int) or isinstance(b, int):
            raise ValueError('%s: constant plus vector' % self.g.name)
        return a.add(b, sign)

    def term(self):
        v = self.unary()
        while self.peek() in (('op', '*'), ('op', '/')):
            op = self.take()[1]
            w = self.unary()
            if op == '/':
                if not (isinstance(v, int) and isinstance(w, int)):
                    raise ValueError('%s: division of a vector' % self.g.name)
                v = v // w               # only in indexes: input[16 / 2]
            elif isinstance(v, int) and isinstance(w, int):
                v = v * w
            elif isinstance(v, int):
                v = w.scale(v)
            elif isinstance(w, int):
                v = v.scale(w)
            else:
                raise ValueError('%s: vector times vector' % self.g.name)
        return v

    def unary(self):
        if self.peek() == ('op', '-'):
            self.take()
            v = self.unary()
            return -v if isinstance(v, int) else v.scale(-1)
        if self.peek() == ('op', '(') and self.peek(1)[0] == 'id' and self.peek(1)[1] in self.TYPES and \
                self.peek(2) == ('op', ')'):
            self.i += 3                  # a cast: the values are the same here
            return self.unary()
        return self.primary()

    def primary(self):
        kind, val = self.peek()
        if kind == 'num':
            self.take()
            return val
        if kind == 'op' and val == '(':
            self.take()
            v = self.expr()
            self.take('op', ')')
            return v
        if kind != 'id':
            raise ValueError('%s: unexpected %s' % (self.g.name, (kind, val)))
        self.take()
        m = re.match(r'cospi_(\d+)_64$', val)
        if m:
            return COS[int(m.group(1))]
        m = re.match(r'sinpi_(\d+)_9$', val)
        if m:
            return SIN[int(m.group(1))]
        if val in ('WRAPLOW', 'dct_const_round_shift'):
            self.take('op', '(')
            v = self.expr()
            self.take('op', ')')
            if val == 'dct_const_round_shift':
                return Round(v)
            if isinstance(v, Round):
                return self.g.round(v.lin)
            return self.g.wrap(v)
        if self.peek() == ('op', '['):
            self.take()
            idx = self.expr()
            self.take('op', ']')
            if not isinstance(idx, int):
                raise ValueError('%s: index not constant' % self.g.name)
            if val == 'input':
                if self.g.nin is not None and idx >= self.g.nin:
                    return Lin()         # (PARTIAL) an input that is zero
                self.g.inputs.add(idx)
                return Lin({'i%d' % idx: 1})
            key = '%s[%d]' % (val, idx)
        else:
            key = val
        if key not in self.g.vars:
            raise ValueError('%s: %s read before it is set' % (self.g.name, key))
        return self.g.vars[key]


def function_body(src, name):
    m = re.search(r'static void %s\(const tran_low_t \*input, tran_low_t \*output\) \{\n(.*?)\n\}\n' % name, src, re.S)
    if not m:
        raise ValueError('no %s' % name)
    return m.group(1)


def gen(src, name, nin=None):
    g = Gen(name.replace('_c', '') + ('_%d' % nin if nin else ''), nin)
    body = function_body(src, name)
    body = re.sub(r'//[^\n]*', '', body)
    body = re.sub(r'if \(!\([^;]*?\)\) \{\s*memset\([^;]*;\s*return;\s*\}', '', body, flags=re.S)
    outputs = {}
    for stmt in body.split(';'):
        stmt = ' '.join(stmt.split())
        if not stmt:
            continue
        m = re.match(r'^(?:int16_t|tran_high_t|tran_low_t|int)\s+(.*)$', stmt)
        if m:
            decl = m.group(1)
            if '=' not in decl:
                continue                 # declarations only
            stmt = decl                  # "tran_high_t x0 = input[7]"
        m = re.match(r'^([A-Za-z_][A-Za-z_0-9]*(?:\[\d+\])?)\s*=\s*(.*)$', stmt)
        if not m:
            raise ValueError('%s: cannot read "%s"' % (name, stmt))
        lhs, rhs = m.group(1), m.group(2)
        p = Parser(g, tokenize(rhs))
        v = p.expr()
        if p.i != len(p.t):
            raise ValueError('%s: trailing tokens in "%s"' % (name, stmt))
        if isinstance(v, int):
            raise ValueError('%s: constant assigned in "%s"' % (name, stmt))
        if isinstance(v, Round):
            raise ValueError('%s: rounding without WRAPLOW in "%s"' % (name, stmt))
        mo = re.match(r'output\[(\d+)\]$', lhs)
        if mo:
            outputs[int(mo.group(1))] = g.wrap(v)
        else:
            g.vars[lhs] = v
    n = len(outputs)
    if nin:
        out = ['/* %s: %s for in[%d..%d] zero - reads in[0..%d] only (libvpx\'s %s), 8 lanes */' %
               (g.name, g.name.split('_')[0], nin, n - 1, nin - 1, name)]
    else:
        out = ['/* %s (libvpx\'s %s), 8 lanes */' % (g.name, name)]
    out += ['static void itx_%s(const qh *in, qh *out)' % g.name, '{']
    for i in sorted(g.inputs):
        out.append('\tconst qh i%d = in[%d];' % (i, i))
    out.append('\tconst qw rnd = spu_splats((int)8192);')
    out.append('\tconst qb pk = itx_pk;')
    if any('zero' in c for c in g.code) or any(len(l.t) != 1 for l in outputs.values()):
        out.append('\tconst qh zero = spu_splats((short)0);')
    for c, kname in sorted(g.consts.items()):
        out.append('\tconst qh %s = spu_splats((short)%d);' % (kname, c))
    if g.ntmp:
        out.append('\tqh ' + ', '.join('t%d' % i for i in range(1, g.ntmp + 1)) + ';')
    for c in g.code:
        out.append('\t' + c)
    for i in range(n):
        lin = outputs[i]
        if not lin.t:
            out.append('\tout[%d] = zero;' % i)
            continue
        (v, c), = lin.t.items()
        assert c == 1
        out.append('\tout[%d] = %s;' % (i, v))
    out.append('}')
    return '\n'.join(out), g


def main():
    root = sys.argv[1]
    src = open(root + '/common/vp9_refdsp.c').read()
    parts = ['/* TEE VP9 SPU Test, pixel SPU: libvpx\'s 1-D inverse transforms as SIMD, 8 side by side (one per halfword lane).',
             '   Written by tools/gen_itx.py from the C in common/vp9_refdsp.c - do not edit. Products in 32 bits (mpyhha / mpya),',
             '   (sum + 2^13) >> 14, stored as 16 bits like libvpx\'s int16 steps. Needs qh, qw, qb and itx_pk (simd_itx.h).',
             '   (M3.6) After the full ones the partial kernels: idct16/idct32 for inputs that are zero beyond the first 4 or 8. */',
             '']
    stats = []
    for f, nin in [(f, None) for f in FUNCS] + PARTIAL:
        code, g = gen(src, f, nin)
        parts.append(code)
        parts.append('')
        nround = sum(1 for c in g.code if c.startswith('{'))
        nmul = sum(c.count('spu_mhhadd') + c.count('spu_madd') for c in g.code)
        nadd = sum(1 for c in g.code if not c.startswith('{'))
        stats.append('%s: %d roundings, %d multiplies, %d adds, %d constants' % (g.name, nround, nmul, nadd, len(g.consts)))
    open(root + '/ps3/spu_pixel/source/simd_itx_gen.h', 'w').write('\n'.join(parts))
    print('\n'.join(stats))


if __name__ == '__main__':
    main()
