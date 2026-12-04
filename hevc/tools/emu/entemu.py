#!/usr/bin/env python3
# entemu.py - TEE HEVC: one dumped picture (hevc/mac/spu_entropy_sim.c -dump) through the SPU entropy program in TEE
# VP9's Python SPU emulator - spusim.py, p1emu.py and fullemu3.py of this folder are unchanged copies of TEE VP9 SPU
# Test's results/feinschliff/leaf-3.8/w/emu: p1emu's run loop and timing model, fullemu3's modelled main memory; here
# only what the HEVC entropy program needs besides: its dump format, a mailbox that hands out the picture's jobs (the
# read after the last job ends the run), the regions a DMA may reach, orx (not in spusim) and rotqbybi / shlqbybi /
# rotqmbybi (spusim takes them for immediate forms: see EntEmu.execute).
#
# The reference for spuemu.c, the C port the measurements use (the Python model takes about 5 us per instruction,
# minutes for a small picture, hours for a 4K one): emu_entropy.mjs selftest runs both on the same pictures and asks
# for equal cycles, instructions, dual issues, branch penalties and stalls of every job, and equal outputs.
#
#   python3 -I -B entemu.py ELF DUMP.hejd OUT.json
import json
import os
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fullemu3 as F  # noqa: E402  (sets p1emu.STUBS = (): nothing is a stub)
P = F.P
S = P.S

JOB_EA = 0x0F000000                     # (spuemu.c: the jobs' addresses as the mailbox carries them)
M32 = 0xFFFFFFFF


class Dump:
    def __init__(self, path):
        d = open(path, 'rb').read()
        assert d[:4] == b'HEJD', 'not a job dump'
        ver, nj, nr = struct.unpack('<III', d[4:16])
        assert ver == 1
        o = 16
        self.regions = []
        for _ in range(nr):
            ea, size, kind, _z = struct.unpack('<QQII', d[o:o + 24])
            o += 24
            self.regions.append((ea, size, kind))
        self.jobs = []
        for _ in range(nj):
            ea, nb, _z = struct.unpack('<QII', d[o:o + 16])
            o += 16
            blocks = []
            for _ in range(nb):
                bea, size, kind = struct.unpack('<QII', d[o:o + 16])
                o += 16
                blocks.append((bea, kind, d[o:o + size]))
                o += size
            self.jobs.append((ea, blocks))
        (self.decode_index, self.poc, self.slice_types, self.nslices, self.pic_w, self.pic_h, self.log2_ctb,
         self.pic_size_ctb) = struct.unpack('<IiIIIIII', d[o:o + 32])
        o += 32
        self.bins = struct.unpack('<QQQ', d[o:o + 24])
        o += 24
        self.rec_ea, n = struct.unpack('<QI', d[o:o + 12])
        o += 12
        self.rec = d[o:o + n]
        o += n
        self.col_ea, n = struct.unpack('<QI', d[o:o + 12])
        o += 12
        self.col = d[o:o + n]
        o += n
        self.stream = d[o:o + 64].split(b'\0')[0].decode()
        self.result_ea = [r[0] for r in self.regions if r[2] == 2][0]


class EntEmu(P.Emu):
    def __init__(self, prog, mem, sym, dump):
        s2 = dict(sym)
        s2.setdefault('itx_ct', (0, 0))      # (p1emu.Emu reads this VP9 symbol)
        super().__init__(prog, mem, s2, b'', b'', 0)
        self.mm = F.Mem()
        self.dump = dump
        self.nread = 0
        self.t0 = []
        self.t1 = []
        self.snap = []
        self.results = []
        self.mfc_text = ''
        self.n_get = self.n_put = self.b_get = self.b_put = 0

    def region_ok(self, ea, n):
        for (rea, size, kind) in self.dump.regions:
            if kind == 1:
                rea = JOB_EA
            if rea <= ea and ea + n <= rea + size:
                return True
        return False

    def one(self, get, lsa, ea, n):
        ok = n <= 16384 and ((n in (1, 2, 4, 8) and lsa % n == 0 and (lsa & 15) == (ea & 15)) or
                             (n % 16 == 0 and n and lsa % 16 == 0 and ea % 16 == 0))
        if not ok or not self.region_ok(ea, n):
            self.bad += 1
            self.mfc_text = self.mfc_text or '%s ls %05x ea %x size %u' % ('get' if get else 'put', lsa, ea, n)
            return
        if get:
            self.n_get += 1
            self.b_get += n
            self.mem[lsa:lsa + n] = self.mm.read(ea, n)
        else:
            self.n_put += 1
            self.b_put += n
            self.mm.write(ea, bytes(self.mem[lsa:lsa + n]))

    def mfc_cmd(self, cmd):
        lsa = self.ch.get(16, 0) & (S.LS - 1)
        eah, eal = self.ch.get(17, 0), self.ch.get(18, 0)
        size = self.ch.get(19, 0)
        op = cmd & 0xFFFF
        if op in (0x40, 0x41, 0x42):
            self.one(True, lsa, eah << 32 | eal, size)
        elif op in (0x20, 0x21, 0x22):
            self.one(False, lsa, eah << 32 | eal, size)
        elif op in (0x44, 0x45, 0x46, 0x24, 0x25, 0x26):
            la = eal & (S.LS - 1) & ~7
            for i in range(size // 8):
                e0, e1 = struct.unpack('>II', bytes(self.mem[la + 8 * i:la + 8 * i + 8]))
                n = e0 & 0x7FFF
                self.one(bool(op & 0x40), lsa, eah << 32 | e1, n)
                lsa = (lsa + n) & (S.LS - 1)
        else:
            raise RuntimeError('MFC command %#x not modelled' % cmd)

    def execute(self, ins):
        m, o = ins.m, ins.ops
        if m == 'rdch' and o[1][1] == 29:               # the inbound mailbox: the next job, or the end
            if self.nread > 0:
                self.t1.append(self.cycles)
                self.results.append(self.mm.read(self.dump.result_ea, 384))
            self.snap.append((self.count, self.dual, self.penalty, self.stall))
            self.nread += 1
            if self.nread > len(self.dump.jobs):
                raise P.Done()
            for (ea, kind, b) in self.dump.jobs[self.nread - 1][1]:
                self.mm.write(JOB_EA if kind == 1 else ea, b)
            self.t0.append(self.cycles)
            self.r[o[0][1]] = S.from_words([JOB_EA, 0, 0, 0])
            return ins.addr + 4, False, None
        if m == 'orx':
            w = S.words(self.r[o[1][1]])
            self.r[o[0][1]] = S.from_words([w[0] | w[1] | w[2] | w[3], 0, 0, 0])
            return ins.addr + 4, False, None
        if m in ('rotqbybi', 'shlqbybi', 'rotqmbybi'):
            # spusim.py takes these register forms for immediate ones (their names end in 'i': n = the register's
            # NUMBER); the shift count is bits 24..28 of RB's preferred slot (the VP9 programs never ran them)
            v, n = self.r[o[1][1]], (self.pref(o[2][1]) >> 3) & 31
            if m == 'rotqbybi':
                n &= 15
                v = ((v << (8 * n)) | (v >> (128 - 8 * n))) if n else v
            elif m == 'shlqbybi':
                v = 0 if n >= 16 else v << (8 * n)
            else:
                n = (-n) & 31
                v = 0 if n >= 16 else v >> (8 * n)
            self.r[o[0][1]] = v & S.M128
            return ins.addr + 4, False, None
        return super().execute(ins)


def main():
    elf, dumpf, out = sys.argv[1:4]
    dis = subprocess.run(['spu-objdump', '-d', elf], capture_output=True, text=True, check=True).stdout
    prog = S.parse_dis(dis)
    sym = S.symbols(elf)
    mem = bytearray(S.LS)
    S.load_elf(elf, mem)
    dump = Dump(dumpf)
    cpu = EntEmu(prog, mem, sym, dump)
    cpu.prof = None
    cpu.r[0] = S.from_words([P.STOP, 0, 0, 0])
    cpu.r[1] = S.from_words([0x3FFF0, 0, 0, 0])
    t0 = time.time()
    try:
        P.run_loop(cpu, sym['main'][0], 40_000_000_000)
    except P.Done:
        pass
    dt = time.time() - t0
    jobs = []
    bins = [0, 0, 0]
    rec_total = 0
    why = ''
    for k in range(len(dump.jobs)):
        r = cpu.results[k]
        w = struct.unpack('>24I', r[:96])
        jobs.append({'cycles': cpu.t1[k] - cpu.t0[k], 'instructions': cpu.snap[k + 1][0] - cpu.snap[k][0],
                     'dual': cpu.snap[k + 1][1] - cpu.snap[k][1], 'penalty': cpu.snap[k + 1][2] - cpu.snap[k][2],
                     'stall': cpu.snap[k + 1][3] - cpu.snap[k][3], 'status': w[2], 'num_ctb': w[4]})
        if w[0] != 0x48455253 or w[2] != 0:
            why = why or 'job %d: status %d' % (k, w[2])
        rec_total += w[5]
        bins = [bins[0] + w[10], bins[1] + w[11], bins[2] + w[12]]
    if not why and rec_total != len(dump.rec):
        why = '%d record bytes, the Mac model %d' % (rec_total, len(dump.rec))
    if not why and cpu.mm.read(dump.rec_ea, len(dump.rec)) != dump.rec:
        why = 'records differ'
    if not why and cpu.mm.read(dump.col_ea, len(dump.col)) != dump.col:
        why = 'TMVP motion differs'
    if not why and tuple(bins) != dump.bins:
        why = 'bins %s, the Mac model %s' % (bins, dump.bins)
    if not why and cpu.bad:
        why = '%d MFC violations: %s' % (cpu.bad, cpu.mfc_text)
    o = {'stream': dump.stream, 'decode_index': dump.decode_index, 'poc': dump.poc, 'elf': elf,
         'equal': not why, 'why': why or 'equal',
         'cycles': sum(j['cycles'] for j in jobs), 'instructions': sum(j['instructions'] for j in jobs),
         'dual': sum(j['dual'] for j in jobs), 'penalty': sum(j['penalty'] for j in jobs),
         'stall': sum(j['stall'] for j in jobs), 'bins_ctx': bins[0], 'bins_bypass': bins[1], 'bins_term': bins[2],
         'rec_bytes': rec_total, 'gets': cpu.n_get, 'get_bytes': cpu.b_get, 'puts': cpu.n_put,
         'put_bytes': cpu.b_put, 'mfc_bad': cpu.bad, 'seconds': dt, 'jobs': jobs}
    json.dump(o, open(out, 'w'), indent=1, sort_keys=True)
    print('%s %d (POC %d): %d cycles, %d instructions (%d dual), penalties %d, stalls %d; %s; %.0f s' % (
        dump.stream, dump.decode_index, dump.poc, o['cycles'], o['instructions'], o['dual'], o['penalty'], o['stall'],
        'outputs equal' if not why else 'OUTPUTS DIFFER: ' + why, dt))
    sys.exit(0 if not why else 1)


if __name__ == '__main__':
    main()
