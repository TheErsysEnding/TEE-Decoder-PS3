#!/usr/bin/env python3
# pxref.py - TEE HEVC: one dumped job of the SPU pixel program in TEE VP9's Python SPU model itself - spusim.py,
# p1emu.py, fullemu3.py of this folder are unchanged copies of TEE VP9 SPU Test's results/feinschliff/leaf-3.8/w/emu:
# spusim's parse and instructions, p1emu's run loop and timing model (p1emu.run_loop with its prof), fullemu3's
# modelled main memory (FullEmu: every GET reads it, every PUT writes it). Here only what the HEVC pixel job needs
# besides (as hevc/tools/emu/entemu.py does for the entropy program): the dump (pxjob.py), the inbound mailbox (the
# job's address at the first read, the end at the second), the answer's mailboxes, and the instructions spusim does
# not have or takes wrongly: orx; rotqbybi / shlqbybi / rotqmbybi (spusim reads them as immediate forms, their names
# end in 'i'); cgx, bgx, bihz, bihnz.
#
# The reference for pxemu.py (the fast emulator the measurements use; this model takes some microseconds an
# instruction): pxtest.py job runs both on the same job and asks for equal cycles, instructions, dual issues, branch
# penalties, stalls and cycles of every function, and for equal pictures.
#
#   python3 -I -B pxref.py ELF DUMPDIR N OUT.json
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fullemu3 as F  # noqa: E402  (sets p1emu.STUBS = (): nothing is a stub)
import pxjob as J  # noqa: E402
P = F.P
S = P.S
M32 = 0xFFFFFFFF


class RefEmu(F.FullEmu):
    def __init__(self, prog, mem, sym, job):
        s2 = dict(sym)
        s2.setdefault('itx_ct', (0, 0))      # (p1emu.Emu reads this VP9 symbol)
        super().__init__(prog, mem, s2, b'', b'', 0)
        for a, d in job.regions:
            self.mm.write(a, d)
        self.job = job
        self.nread = 0
        self.snaps = []
        self.outmb = []
        self.prof = {}

    def mem_get(self, ea, size):
        return self.mm.read(ea, size)

    def execute(self, ins):
        m, o, r = ins.m, ins.ops, self.r
        if m == 'rdch' and o[1][1] == 29:
            # (the profile closed at this instruction's issue, so that the job's functions add up to its cycles)
            if self._lastpc is not None:
                self.prof[self._lastpc] = self.prof.get(self._lastpc, 0) + (self.cycles - self._lastt)
            self._lastpc, self._lastt = ins.addr, self.cycles
            self.snaps.append((self.cycles, self.count, self.dual, self.penalty, self.stall, dict(self.prof)))
            self.nread += 1
            if self.nread > 1:
                raise P.Done()
            r[o[0][1]] = S.from_words([J.DUMP_JOB, 0, 0, 0])
            return ins.addr + 4, False, None
        if m == 'wrch' and o[0][1] in (28, 30):
            self.outmb.append((o[0][1], self.w(o[1][1]), self.cycles))
            return ins.addr + 4, False, None
        if m == 'orx':
            w = S.words(r[o[1][1]])
            r[o[0][1]] = S.from_words([w[0] | w[1] | w[2] | w[3], 0, 0, 0])
            return ins.addr + 4, False, None
        if m in ('rotqbybi', 'shlqbybi', 'rotqmbybi'):
            v, n = r[o[1][1]], (self.pref(o[2][1]) >> 3) & 31
            if m == 'rotqbybi':
                n &= 15
                v = ((v << (8 * n)) | (v >> (128 - 8 * n))) if n else v
            elif m == 'shlqbybi':
                v = 0 if n >= 16 else v << (8 * n)
            else:
                n = (-n) & 31
                v = 0 if n >= 16 else v >> (8 * n)
            r[o[0][1]] = v & S.M128
            return ins.addr + 4, False, None
        if m in ('cgx', 'bgx'):
            A, B, T = S.words(r[o[1][1]]), S.words(r[o[2][1]]), S.words(r[o[0][1]])
            if m == 'cgx':
                out = [(a + b + (t & 1)) >> 32 for a, b, t in zip(A, B, T)]
            else:
                out = [(b + (~a & M32) + (t & 1)) >> 32 for a, b, t in zip(A, B, T)]
            r[o[0][1]] = S.from_words(out)
            return ins.addr + 4, False, None
        if m in ('bihz', 'bihnz'):
            v = self.pref(o[0][1]) & 0xFFFF
            if (m == 'bihz') == (v == 0):
                tgt = self.pref(o[1][1]) & (S.LS - 4)
                return tgt, True, tgt
            return ins.addr + 4, False, None
        return super().execute(ins)


def main():
    elf, dumpdir, n, out = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
    dis = subprocess.run([J.tool('spu-objdump'), '-d', elf], capture_output=True, text=True, check=True).stdout
    nm = subprocess.run([J.tool('spu-nm'), '-S', elf], capture_output=True, text=True, check=True).stdout
    prog = S.parse_dis(dis)
    sym = {}
    for line in nm.splitlines():
        p = line.split()
        if len(p) == 4:
            sym[p[3]] = (int(p[0], 16), int(p[1], 16))
        elif len(p) == 3:
            sym[p[2]] = (int(p[0], 16), 0)
    mem = bytearray(S.LS)
    S.load_elf(elf, mem)
    job = J.Job(dumpdir, n)
    cpu = RefEmu(prog, mem, sym, job)
    cpu.r[0] = S.from_words([P.STOP, 0, 0, 0])
    cpu.r[1] = S.from_words([0x3FFD0, 0, 0, 0])      # (as pxemu.py: _start's stack pointer at main)
    t0 = time.time()
    try:
        P.run_loop(cpu, sym['main'][0], 40_000_000_000)
    except P.Done:
        pass
    dt = time.time() - t0
    (c0, n0, d0, p0, s0, f0), (c1, n1, d1, p1, s1, f1) = cpu.snaps[0], cpu.snaps[1]
    tsyms, _ = J.read_symbols(nm)
    funcs = J.functions(tsyms)
    starts = [f[0] for f in funcs]
    import bisect
    fn = {}
    for a, c in f1.items():
        c -= f0.get(a, 0)
        if not c:
            continue
        i = bisect.bisect_right(starts, a) - 1
        name = funcs[i][2] if i >= 0 and funcs[i][0] <= a < funcs[i][1] else '?'
        fn[name] = fn.get(name, 0) + c
    bad, first = J.check_out(job, cpu.mm.read)
    res = J.parse_result(cpu.mm.read(job.result_ea, 384))
    why = []
    if bad:
        why.append('%d samples differ from the Mac model\'s (first: %s)' % (bad, first))
    if res['status'] != 0 or res['magic'] != J.PRES_MAGIC:
        why.append('result status %d magic %#x: %s' % (res['status'], res['magic'], res['msg']))
    o = {'job': '%s/job%d' % (dumpdir, n), 'equal': not why, 'why': '; '.join(why) or 'equal',
         'cycles': c1 - c0, 'instructions': n1 - n0, 'dual': d1 - d0, 'penalty': p1 - p0, 'stall': s1 - s0,
         'functions': {k: {'cycles': v} for k, v in sorted(fn.items(), key=lambda kv: -kv[1])}, 'result': res,
         'seconds': dt, 'instructions_per_second': (n1 - n0) / max(dt, 1e-9), 'total_instructions': cpu.count}
    json.dump(o, open(out, 'w'), indent=1)
    print('pxref %s job%d: %d cycles, %d instructions (%d dual), penalties %d, stalls %d; %s; %.0f s' % (
        os.path.basename(dumpdir.rstrip('/')), n, o['cycles'], o['instructions'], o['dual'], o['penalty'], o['stall'],
        'EQUAL' if not why else 'DIFFERS: ' + o['why'], dt))
    sys.exit(0 if not why else 1)


if __name__ == '__main__':
    main()
