#!/usr/bin/env python3
# (leaf 1.3.5, a review tool beside the emulator - not part of it: spuemu.c and the Python models are the frozen files)
# usage: spu-objdump -d hevc/tools/emu/build/cur/spu_entropy.elf > /tmp/x.dis; python3 safehints_check.py /tmp/x.dis
#        [FUNC ...] (default residual_coding) [--elf ELF: also targets kept in tables in .rodata / .data]
# safehints_check.py DIS [FUNC ...]: GCC's -msafe-hints rule (gcc/config/spu: "the SPU might hang when it executes 48
# inline instructions after a hinted branch jumps to its hinted target") checked on FUNC's code, including what its
# inline asm made (GCC cannot see into an asm). Landing places of hinted branches: every hbrr/hbra target, every code
# address an ila loads (the asm's labels: 1f, 3f, 4f, 88f, 89f, the entry bases), and the asm's computed entries (the
# starts of RC_SIG_ASM's steps, RC_G1_ASM's ranks, RC_PFX_ASM's steps, by their first pair). At each the first branch
# must come within 32 instructions, at an even address when after the first 10 (a hinted branch: anywhere) - else
# two hbrps, within 6 and 22 instructions (GCC aims at 4 and 16).
import re, sys
args = sys.argv[1:]
elf = None
if '--elf' in args:
    i = args.index('--elf'); elf = args[i + 1]; del args[i:i + 2]
dis = args[0]; funcs = [a for a in args[1:] if a != '-v'] or ['residual_coding']
# with --elf ELF: also every word of the data sections that is a code address (tables of branch targets, loaded
# instead of made by ila)
datawords = {}
if elf:
    import subprocess
    out = subprocess.run(['spu-objdump', '-s', '-j', '.rodata', '-j', '.data', elf], capture_output=True, text=True).stdout
    for l in out.split('\n'):
        m = re.match(r'^ ([0-9a-f]+) ((?:[0-9a-f]{8} ?){1,4})', l)
        if not m: continue
        base = int(m.group(1), 16)
        for k, w in enumerate(m.group(2).split()):
            if len(w) == 8: datawords[int(w, 16)] = base + 4 * k
code = {}; fn_of = {}; cur = None; rng = {}
for l in open(dis):
    m = re.match(r'^([0-9a-f]+) <([^>]+)>:$', l)
    if m: cur = m.group(2); rng.setdefault(cur, int(m.group(1), 16)); continue
    m = re.match(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} ){4})\s*(\S+)\s*(.*)$', l.rstrip('\n'))
    if m and cur:
        a = int(m.group(1), 16); code[a] = (m.group(3), m.group(4).split('#')[0].strip()); fn_of[a] = cur
BR = set('br bra brsl brasl bi bisl brz brnz brhz brhnz biz binz bihz bihnz bisled iret'.split())
hinted = set()
for a0, (op0, args0) in code.items():
    if op0 in ('hbr', 'hbrr', 'hbra'):
        try: hinted.add(int(args0.split(',')[0].split()[0], 16))
        except ValueError: pass
def first_branch(t):
    a = t; n = 0; hbrp = []
    while a in code and n < 32:
        op = code[a][0]
        if op == 'hbrp': hbrp.append(n)
        if op in BR: return n, a, hbrp
        a += 4; n += 1
    return None, a, hbrp
def pair(a):
    return (code.get(a, ('', ''))[0] + ' ' + code.get(a, ('', ''))[1]).strip(), (code.get(a + 4, ('', ''))[0] + ' ' + code.get(a + 4, ('', ''))[1]).strip()
bad = 0; total = 0
for f in funcs:
    addrs = sorted(a for a in code if fn_of[a] == f)
    if not addrs: continue
    lo, hi = addrs[0], addrs[-1] + 4
    targets = {}
    for a in addrs:
        op, args = code[a]
        if a in datawords and a not in targets:
            targets[a] = 'data@%x' % datawords[a]
        if op == 'ila':
            v = int(args.split(',')[1].split()[0], 0)
            if lo <= v < hi and v % 4 == 0 and v in code: targets[v] = 'ila@%x' % a
        if op in ('hbrr', 'hbra'):
            v = int(args.split(',')[1].split()[0], 16)
            if lo <= v < hi: targets[v] = op + '@%x' % a
        e, o = pair(a)
        if a % 8 == 0 and re.match(r'sf \$\d+,\$73,\$\d+$', e) and o == 'rotqby $64,$78,$65': targets.setdefault(a, 'SIG step')
        if a % 8 == 0 and re.match(r'sf \$\d+,\$73,\$\d+$', e) and o == 'rotqby $64,$76,$65': targets.setdefault(a, 'PFX step')
        if a % 8 == 0 and e == 'or $76,$76,$75' and o == 'rotqby $64,$78,$65': targets.setdefault(a, 'G1 rank')
    for t in sorted(targets):
        n, a, hb = first_branch(t)
        ok = (n is not None and (n <= 10 or a % 8 == 0 or a in hinted)) or (any(h <= 6 for h in hb) and len([h for h in hb if h <= 22]) >= 2)
        total += 1
        tag = 'ok ' if ok else 'BAD'
        if not ok: bad += 1
        if not ok or '-v' in sys.argv:
            print('%s %s %6x %-16s first branch at %s (%s at %x%s)%s' % (tag, f, t, targets[t], n, code.get(a, ('-', ''))[0] if n is not None else '-', a, ', hinted' if a in hinted else '', (', hbrps %s' % hb) if hb else ''))
print('checked %d landing places of hinted branches in %s: %d break the rule' % (total, ', '.join(funcs), bad))
# (a code address loaded by ila is only a guess: round 3's program lists two that are none - RC_PFX_ASM's end, reached
# by unhinted branches alone, and the constant 0x8000 of the escape's range test)
