#!/usr/bin/env python3
"""A rough static timing model of the SPU for the loops in spu-gcc assembly (-S output): every backward branch
to a label in the same function is a loop; its body (label .. branch, in program order, every other branch
taken as not taken) is issued again and again in order, and the steady-state cycles per iteration are printed.

The model: in-order issue; an instruction issues when its source registers are ready; two instructions issue
in the same cycle when the first sits at an even address (8-byte aligned), runs in the even pipe, and the
second runs in the odd pipe. Latencies from the Cell BE handbook: simple fixed point 2, word shifts and
rotates 4, quadword shuffles and rotates 4, loads 6, multiplies 7, channels 6. Branch misses (18 cycles)
and hint timing are not modelled: real loops with data-dependent branches are slower.

spu_loops.py file.s [function] [--min N] [--show LABEL]"""
import re
import sys

FX2 = set('a ai ah ahi sf sfi sfh sfhi and andc andi andbi andhi or orc ori orbi orhi xor xori xorbi xorhi nand nor eqv '
          'ceq ceqi ceqb ceqbi ceqh ceqhi cgt cgti cgtb cgtbi cgth cgthi clgt clgti clgtb clgtbi clgth clgthi '
          'il ilh ilhu ila iohl selb xsbh xshw xswd clz cg cgx bg bgx addx sfx avgb absdb sumb fsmbi'.split())
WS4 = set('shl shli shlh shlhi rot roti roth rothi rotm rotmi rothm rothmi rotma rotmai rotmah rotmahi'.split())
MPY7 = set('mpy mpyi mpyu mpyui mpya mpyh mpyhh mpyhha mpyhhu mpyhhau mpys cntb'.split())
SH4 = set('shufb rotqby rotqbyi rotqbybi rotqbi rotqbii rotqmby rotqmbyi rotqmbybi rotqmbi rotqmbii shlqby shlqbyi shlqbybi '
          'shlqbi shlqbii cbd cbx chd chx cwd cwx cdd cdx fsm fsmh fsmb gb gbh gbb orx frest frsqest'.split())
LS6 = set('lqd lqx lqa lqr stqd stqx stqa stqr'.split())
STORES = set('stqd stqx stqa stqr'.split())
CH6 = set('rdch wrch rchcnt'.split())
BR = set('br bra brsl brasl bi bisl brz brnz brhz brhnz biz binz bihz bihnz iret bisled'.split())
HINT = set('hbr hbra hbrr hbrp'.split())
NOPS = set('nop lnop'.split())
COND_BR_SRC = set('brz brnz brhz brhnz biz binz bihz bihnz'.split())
DEST_TOO = set('iohl selb shufb mpya'.split())   # rt is written; for iohl it is also read


def kind(op):
    if op in FX2:
        return 'E', 2
    if op in WS4:
        return 'E', 4
    if op in MPY7:
        return 'E', 7
    if op in SH4:
        return 'O', 4
    if op in LS6:
        return 'O', 6
    if op in CH6:
        return 'O', 6
    if op in BR or op in HINT:
        return 'O', 1
    if op == 'nop':
        return 'E', 0
    if op == 'lnop':
        return 'O', 0
    if op.startswith('f') or op.startswith('df'):
        return 'E', 6
    return 'E', 2


def regs(s):
    return re.findall(r'\$(\d+|lr|sp)', s)


def parse(path, func=None):
    lines = open(path).read().splitlines()
    funcs = {}
    cur = None
    for ln in lines:
        t = ln.strip()
        m = re.match(r'^([A-Za-z_.$][\w.$]*):$', t)
        if m:
            name = m.group(1)
            if not name.startswith('.L'):
                cur = name
                funcs[cur] = []
            elif cur is not None:
                funcs[cur].append(('label', name))
            continue
        if cur is not None and t.startswith('#mark'):
            funcs[cur].append(('mark', t.split()[1]))
            continue
        if cur is None or not t or t.startswith('.') or t.startswith('#'):
            continue
        t = t.split('#')[0].strip()
        if not t:
            continue
        parts = t.split(None, 1)
        op = parts[0]
        args = parts[1] if len(parts) > 1 else ''
        funcs[cur].append(('ins', op, args))
    return funcs if func is None else {func: funcs.get(func, [])}


def deps(op, args):
    r = regs(args)
    if op in STORES or op in COND_BR_SRC or op in ('wrch',):
        return [], r                  # all sources
    if op in BR or op in HINT or op in NOPS:
        return [], r
    if not r:
        return [], []
    dest, src = r[0], r[1:]
    if op in ('iohl',):
        src = src + [dest]
    return [dest], src


def simulate(body, iters=40):
    ready = {}
    t = 0
    ends = []
    for it in range(iters):
        i = 0
        while i < len(body):
            addr, op, args = body[i]
            pipe, lat = kind(op)
            d, s = deps(op, args)
            start = max([t] + [ready.get(x, 0) for x in s])
            t = start
            for x in d:
                ready[x] = t + lat
            issued_pair = False
            if pipe == 'E' and addr % 8 == 0 and i + 1 < len(body):
                addr2, op2, args2 = body[i + 1]
                p2, lat2 = kind(op2)
                d2, s2 = deps(op2, args2)
                if p2 == 'O' and all(ready.get(x, 0) <= t for x in s2) and not (set(d) & set(s2)):
                    for x in d2:
                        ready[x] = t + lat2
                    i += 2
                    issued_pair = True
            if not issued_pair:
                i += 1
            t += 1
        ends.append(t)
    half = iters // 2
    return (ends[-1] - ends[half - 1]) / (iters - half)


def loops(items):
    """(label, body) for every backward branch to a label earlier in the function"""
    addr = 0
    seq = []
    labels = {}
    marks = {}
    for it in items:
        if it[0] == 'label':
            labels[it[1]] = len(seq)
            continue
        if it[0] == 'mark':
            marks.setdefault(len(seq), []).append(it[1])
            continue
        seq.append((addr, it[1], it[2]))
        addr += 4
    out = []
    for k, (a, op, args) in enumerate(seq):
        if op in BR and op not in ('bi', 'bisl', 'brsl', 'brasl'):
            tgt = args.split(',')[-1].strip()
            if tgt in labels and labels[tgt] <= k:
                body = [x for x in seq[labels[tgt]:k + 1] if x[1] not in HINT]
                names = sorted({n for j in range(labels[tgt], k + 1) for n in marks.get(j, [])})
                out.append((tgt, labels[tgt], body, names))
    return out


def main():
    args = [a for a in sys.argv[1:]]
    minn, show = 0, None
    if '--min' in args:
        i = args.index('--min')
        minn = int(args[i + 1])
        del args[i:i + 2]
    if '--show' in args:
        i = args.index('--show')
        show = args[i + 1]
        del args[i:i + 2]
    path = args[0]
    func = args[1] if len(args) > 1 else None
    for fname, items in parse(path, func).items():
        for label, at, body, names in loops(items):
            real = [b for b in body if b[1] not in NOPS]
            if len(real) < minn:
                continue
            ev = sum(1 for b in real if kind(b[1])[0] == 'E')
            cyc = simulate(body)
            print('%-28s %-10s at %5d: %3d instructions (%3d even, %3d odd), %5.1f cycles per iteration %s' % (
                fname, label, at, len(real), ev, len(real) - ev, cyc, ' '.join(names)))
            if show == label:
                for b in body:
                    print('    %4d %-8s %s' % (b[0], b[1], b[2]))


if __name__ == '__main__':
    main()
