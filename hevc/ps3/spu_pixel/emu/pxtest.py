#!/usr/bin/env python3
# pxtest.py - TEE HEVC: the checks of the fast SPU emulator (pxemu.py) against TEE VP9's Python model (pxref.py on
# spusim.py / p1emu.py / fullemu3.py).
#
#   pxtest.py sem [ROUNDS]
#       every instruction pxemu.py compiles, against spusim's (p1emu's, pxref's fixes) on random operands: the
#       registers written, the local store written; also the insertion pattern (cbd / chd / cwd / cdd, then shufb with
#       that control, which pxemu.py compiles into one insertion). Last line "SEM OK <n>" or "SEM FAIL <n>".
#   pxtest.py job PXEMU.json PXREF.json
#       the two emulators' results of one job: equal cycles, instructions, dual issues, penalties, stalls, cycles of
#       every function, both pictures equal to the Mac model's. Last line "JOB SAME" or "JOB DIFFERENT".
import json
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pxemu as X  # noqa: E402
import pxref as RF  # noqa: E402
S, P, J, F = X.S, X.P, X.J, RF.F
M = X.M

RRR = ('a ah sf sfh and or xor andc orc nand nor eqv ceq ceqh ceqb cgt cgth cgtb clgt clgth clgtb shl rotm rotma rot '
       'shlh rothm rotmah roth rotqby shlqby rotqmby rotqbybi shlqbybi rotqmbybi rotqbi shlqbi rotqmbi mpy mpyu mpyh '
       'mpys mpyhh mpyhhu mpyhha mpyhhau cg cgx addx sfx bg bgx avgb absdb sumb cbx chx cwx cdx').split()
RR = 'xsbh xshw xswd clz cntb fsm fsmh fsmb gb gbh gbb orx'.split()
RI10 = ('ai ahi sfi sfhi andi ori xori andhi orhi xorhi andbi orbi xorbi ceqi ceqhi ceqbi cgti cgthi cgtbi clgti clgthi '
        'clgtbi mpyi mpyui').split()
RI7 = 'shli rotmi rotmai roti shlhi rothmi rotmahi rothi rotqbyi shlqbyi rotqmbyi rotqbii shlqbii rotqmbii'.split()
RRRR = 'selb shufb mpya'.split()
RI16 = 'il ilh ilhu iohl fsmbi'.split()
RM = 'cbd chd cwd cdd'.split()
MEM = 'lqd stqd lqx stqx lqr stqr lqa stqa'.split()


class TRef(RF.RefEmu):
    def __init__(self):
        F.FullEmu.__init__(self, {}, bytearray(S.LS), {'itx_ct': (0, 0)}, b'', b'', 0)
        self.snaps, self.outmb, self.nread, self.prof = [], [], 0, None


def value(rnd):
    k = rnd.random()
    if k < 0.55:
        return rnd.getrandbits(128)
    lanes = rnd.choice((32, 16, 8))
    v = 0
    for _ in range(128 // lanes):
        x = rnd.choice((0, 1, 2, (1 << lanes) - 1, 1 << (lanes - 1), (1 << (lanes - 1)) - 1, rnd.getrandbits(lanes),
                        rnd.getrandbits(5), (1 << lanes) - rnd.getrandbits(5) - 1))
        v = (v << lanes) | (x & ((1 << lanes) - 1))
    return v


def mk(cls, addr, m, ops):
    ins = cls()
    ins.addr, ins.m, ins.ops, ins.text = addr, m, ops, m
    if cls is J.Ins:
        ins.word, ins.pipe, ins.lat = 0, None, None
    return ins


def run_mine(seq, regs, ls):
    """the instructions' generated code (one Gen, as in a block) on registers regs (list of 128) and the local store
       ls (list of quadwords)"""
    g = X.Gen()
    for ins in seq:
        if not X.gen_sem(g, ins, 'tn'):
            raise RuntimeError('not emulated: %s' % ins.m)
    src = 'def f(R=R, Q=Q, DEC=DEC, CHV=CHV):\n    tn = 0\n' + '\n'.join(g.L) + '\n' + \
        ''.join('    R[%d] = r%d\n' % (r, r) for r in sorted(g.dirty)) + '    return 0\n'
    ns = dict(X.HELPERS)
    ns.update(R=regs, Q=ls, DEC=[0, 0], CHV=[0] * 32)
    exec(compile(src, '<test>', 'exec'), ns)
    ns['f']()
    return src


def run_ref(seq, regs, mem):
    cpu = TRef()
    cpu.r = list(regs)
    cpu.mem = mem
    for ins in seq:
        cpu.execute(ins)
    return cpu.r, cpu.mem


def cmd_sem(rounds):
    rnd = random.Random(20261201)
    bad = 0
    count = 0
    cases = [(m, 'rrr') for m in RRR] + [(m, 'rr') for m in RR] + [(m, 'ri10') for m in RI10] + \
        [(m, 'ri7') for m in RI7] + [(m, 'rrrr') for m in RRRR] + [(m, 'ri16') for m in RI16] + \
        [('ila', 'ri18')] + [(m, 'rm') for m in RM] + [(m, 'mem') for m in MEM] + [(m, 'ins') for m in RM]
    for m, kind in cases:
        nb = 0
        for it in range(rounds):
            regs = [value(rnd) for _ in range(128)]
            rr = [rnd.choice((3, 4, 5, 6)) for _ in range(4)] if rnd.random() < 0.3 else [3, 4, 5, 6]
            ls_bytes = bytearray(rnd.randbytes(S.LS)) if kind == 'mem' else bytearray(S.LS)
            if kind == 'rrr':
                ops = [('r', rr[0]), ('r', rr[1]), ('r', rr[2])]
            elif kind == 'rr':
                ops = [('r', rr[0]), ('r', rr[1])]
            elif kind == 'ri10':
                ops = [('r', rr[0]), ('r', rr[1]), ('i', rnd.randint(-512, 511))]
            elif kind == 'ri7':
                ops = [('r', rr[0]), ('r', rr[1]), ('i', rnd.randint(-64, 63))]
            elif kind == 'rrrr':
                ops = [('r', rr[0]), ('r', rr[1]), ('r', rr[2]), ('r', rr[3])]
            elif kind == 'ri16':
                ops = [('r', rr[0]), ('i', rnd.randint(-32768, 32767) if m == 'il' else rnd.randint(0, 65535))]
            elif kind == 'ri18':
                ops = [('r', rr[0]), ('i', rnd.randint(0, 262143))]
            elif kind == 'rm':
                ops = [('r', rr[0]), ('m', rnd.randint(-64, 63), rr[1])]
            elif kind == 'mem':
                if m in ('lqd', 'stqd'):
                    ops = [('r', rr[0]), ('m', 16 * rnd.randint(-512, 511), rr[1])]
                elif m in ('lqx', 'stqx'):
                    ops = [('r', rr[0]), ('r', rr[1]), ('r', rr[2])]
                else:
                    ops = [('r', rr[0]), ('a', rnd.randint(0, S.LS - 1) & ~3)]
            else:                                   # 'ins': cbd .. into rX, then shufb rt, ra, rb, rX
                ops = [('r', 7), ('m', rnd.randint(-64, 63), rr[1])]
            seq_m = [mk(J.Ins, 0x100, m, ops)]
            seq_r = [mk(S.Instr, 0x100, m, ops)]
            if kind == 'ins':
                sops = [('r', rr[0]), ('r', rr[2]), ('r', rr[3]), ('r', 7)]
                seq_m.append(mk(J.Ins, 0x104, 'shufb', sops))
                seq_r.append(mk(S.Instr, 0x104, 'shufb', sops))
            mine = list(regs)
            ls_q = [int.from_bytes(ls_bytes[i:i + 16], 'big') for i in range(0, S.LS, 16)] if kind == 'mem' else []
            src = run_mine(seq_m, mine, ls_q)
            ref, ref_mem = run_ref(seq_r, regs, bytearray(ls_bytes))
            count += 1
            diff = [k for k in range(128) if mine[k] != ref[k]]
            mdiff = []
            if kind == 'mem':
                mem_q = [int.from_bytes(ref_mem[i:i + 16], 'big') for i in range(0, S.LS, 16)]
                mdiff = [k for k in range(16384) if mem_q[k] != ls_q[k]]
            if diff or mdiff:
                bad += 1
                nb += 1
                if nb <= 2:
                    print('DIFF %s %s: registers %s %s' % (m, ops, diff, ['%032x / %032x' % (mine[k], ref[k])
                                                                         for k in diff]))
                    print('  inputs: %s' % ['$%d=%032x' % (k, regs[k]) for k in sorted(set(rr)) + [7]])
                    if mdiff:
                        print('  local store quadwords differ: %s' % mdiff[:4])
                    print(src)
        print('%-10s %-5s %s' % (m, kind, 'ok' if not nb else '%d of %d DIFFER' % (nb, rounds)))
    print('SEM %s %d' % ('OK' if not bad else 'FAIL', count if not bad else bad))
    return bad == 0


def cmd_job(a, b):
    x, y = json.load(open(a)), json.load(open(b))
    keys = ['cycles', 'instructions', 'dual', 'penalty', 'stall']
    ok = True
    for k in keys:
        same = x.get(k) == y.get(k)
        ok &= same
        print('%-14s %16s %16s %s' % (k, x.get(k), y.get(k), 'same' if same else 'DIFFERENT'))
    fx = {k: v['cycles'] for k, v in x.get('functions', {}).items()}
    fy = {k: v['cycles'] for k, v in y.get('functions', {}).items()}
    fd = sorted(k for k in set(fx) | set(fy) if fx.get(k, 0) != fy.get(k, 0))
    print('functions: %d, cycles %s' % (len(set(fx) | set(fy)), 'all the same' if not fd else 'DIFFERENT: ' +
                                         ', '.join('%s %s/%s' % (k, fx.get(k), fy.get(k)) for k in fd[:8])))
    ok &= not fd
    for z, nm in ((x, 'pxemu'), (y, 'pxref')):
        print('%s: %s' % (nm, z.get('why')))
        ok &= bool(z.get('equal'))
    print('JOB SAME' if ok else 'JOB DIFFERENT')
    return ok


if __name__ == '__main__':
    if len(sys.argv) >= 2 and sys.argv[1] == 'sem':
        sys.exit(0 if cmd_sem(int(sys.argv[2]) if len(sys.argv) > 2 else 300) else 1)
    if len(sys.argv) == 4 and sys.argv[1] == 'job':
        sys.exit(0 if cmd_job(sys.argv[2], sys.argv[3]) else 1)
    print('usage: pxtest.py sem [ROUNDS] | job PXEMU.json PXREF.json')
    sys.exit(2)
