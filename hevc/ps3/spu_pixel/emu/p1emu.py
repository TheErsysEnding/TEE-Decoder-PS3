#!/usr/bin/env python3
# p1emu.py - leaf 2.3.3: runs a compiled pixel SPU program (bau.mjs's ELF) from main() through one job in the SPU
# emulator of leaf 2.3.1 (results/fps-umsetzung/leaf-2.3.1/w/spusim.py: in-order issue, dual issue, latencies, static
# branch hints; no instruction fetch, no DMA timing) on a job the Mac model dumped (w/dump: the pix_job and its records,
# big-endian). The kernels and the passes after pass 1 are stubs: the convolutions (mc_pred), intra prediction (ipred),
# the inverse transforms (itx_dc, itx_run), row_done (pass 2 and 3 with their waits), final_upto, the loop filter masks
# (mask_block, sb_masks_begin, sb_masks_end) - they return at once and cost nothing. What runs is pass 1's management:
# the records, the heads, the window planning and its DMA lists, the transform blocks' walk, the coefficients put for
# the transforms, the superblock begin and end. The MFC: a GET from the job or the records copies the bytes, every
# other DMA is only logged; every tag is complete at once; the decrementer runs at 1/40 of the cycles.
#
# The log of everything that leaves the program - each DMA element transfer (local store address, effective address,
# size), each stub's arguments (with the coefficients itx_run gets, the window bytes' addresses mc_pred gets) and the
# result's counters - is the same for two programs that decode alike: --log FILE writes its digest per event kind.
#
#   python3 -I p1emu.py ELF JOB.bin [--log FILE] [--prof FILE] [--max-steps N]
import hashlib
import os
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'leaf-2.3.1', 'w'))
import spusim as S  # noqa: E402

for m in ('rdch', 'wrch', 'rchcnt'):
    S.LSI.add(m)                    # channel instructions: odd pipe, 6 cycles (as leaf 2.3.2's lfbench.py)
S.BRI.add('heq')
S.BRI.add('heqi')
S.FX2.add('clz')

STOP = 0x3FF80
ADD_FLAGS = 0                       # --flags N: or-ed into the job's flags (PIXJ_HALF_LAZY 8192, PIXJ_LF_LAG2 32768)
REF_STEP = 0                        # --refs-slow N: the references are not complete: each read of a reference's progress
                                    # line gives N luma rows more than the one before (from 0; chroma half as many), so
                                    # windows wait for rows (plan_block 512, ref_wait) as when the reference's job is behind
REF_EA = 0x7F000000                 # (the references' progress lines then lie here, 16 bytes apart)
JOB_EA = 0x10000
STUBS = ('mc_pred', 'ipred', 'itx_dc', 'itx_run', 'row_done', 'final_upto', 'mask_block', 'sb_masks_begin',
         'sb_masks_end')
PASSES = False                      # --passes: pass 2 and 3 run as well (row_done, final_upto not stubs); every progress
                                    # line read (the other half's, the references') says: all done
M32 = 0xFFFFFFFF


class Done(Exception):
    pass


class Emu(S.SPU):
    def __init__(self, prog, mem, sym, job_bytes, records, rec_ea):
        super().__init__(prog, mem)
        self.sym = sym
        self.job_bytes = job_bytes
        self.records = records
        self.rec_ea = rec_ea
        self.ch = {}
        self.dec_base = 0
        self.dec_t0 = 0
        self.mbox_reads = 0
        self.tagmask = 0
        self.events = []
        self.nev = {}
        self.stub_at = {}
        for n, (a, sz) in sym.items():
            base = n.split('.')[0]
            if base in STUBS and sz and not (PASSES and base in ('row_done', 'final_upto')):
                self.stub_at[a] = base
        self.prog_eas = set()
        self.bad = 0
        self.ref_reads = {}
        self.regcache = {}
        self.itx_ct = sym['itx_ct'][0]

    # -- the log ------------------------------------------------------------------------------------------------
    def ev(self, kind, *vals):
        self.events.append((kind,) + vals)
        self.nev[kind] = self.nev.get(kind, 0) + 1

    def w(self, reg):
        return (self.r[reg] >> 96) & M32

    # -- the MFC ------------------------------------------------------------------------------------------------
    def mem_get(self, ea, size):
        if REF_STEP and REF_EA <= ea < REF_EA + 48 and size == 16:   # a reference's progress line, advancing
            k = (ea - REF_EA) // 16
            n = self.ref_reads.get(k, 0)
            self.ref_reads[k] = n + 1
            ly = n * REF_STEP
            if ly >= 4096 + 160:
                return struct.pack('>IiiI', 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0)
            return struct.pack('>IiiI', ly // 64, ly, ly // 2, 0)
        if ea in self.prog_eas and size == 16:      # a progress line (pix_prog): all done
            return struct.pack('>IiiI', 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0)
        if JOB_EA <= ea and ea + size <= JOB_EA + len(self.job_bytes):
            return self.job_bytes[ea - JOB_EA:ea - JOB_EA + size]
        if self.rec_ea <= ea and ea + size <= self.rec_ea + len(self.records) + 128:
            o = ea - self.rec_ea
            b = self.records[o:o + size]
            return b + bytes(size - len(b))
        return None

    def check(self, what, lsa, ea, size):
        """the MFC's rules for a transfer (CBEA): 1, 2, 4, 8 bytes naturally aligned, or a multiple of 16 up to 16 KB with
        local store and effective address 16-aligned"""
        ok = size <= 16384 and ((size in (1, 2, 4, 8) and lsa % size == 0 and (lsa & 15) == (ea & 15)) or
                                (size % 16 == 0 and lsa % 16 == 0 and ea % 16 == 0))
        if not ok:
            self.bad += 1
            self.ev('BAD', what, lsa, ea, size)

    def mfc_cmd(self, cmd):
        lsa = self.ch.get(16, 0) & (S.LS - 1)
        eah = self.ch.get(17, 0)
        eal = self.ch.get(18, 0)
        size = self.ch.get(19, 0)
        tag = self.ch.get(20, 0)
        op = cmd & 0xFFFF
        if tag > 31:
            self.bad += 1
            self.ev('BAD', 'tag', tag, cmd, 0)
        if op in (0x40, 0x41, 0x42):                     # get, getb, getf
            ea = eah << 32 | eal
            self.check('get', lsa, ea, size)
            b = self.mem_get(ea, size)
            if b is not None:
                self.mem[lsa:lsa + size] = b
            self.ev('get', lsa, ea, size, tag)
        elif op in (0x20, 0x21, 0x22):                   # put, putb, putf
            self.check('put', lsa, eah << 32 | eal, size)
            self.ev('put', lsa, eah << 32 | eal, size, tag)
        elif op in (0x44, 0x45, 0x46, 0x24, 0x25, 0x26):  # getl, getlb, getlf, putl, putlb, putlf
            kind = 'gle' if op & 0x40 else 'ple'
            if eal % 8 or size % 8 or size > 16384 or size == 0:
                self.bad += 1
                self.ev('BAD', kind + '-list', eal, size, 0)
            la = eal & (S.LS - 1) & ~7
            for i in range(size // 8):
                e0, e1 = struct.unpack('>II', bytes(self.mem[la + 8 * i:la + 8 * i + 8]))
                n = e0 & 0x7FFF
                if e0 >> 31:                              # stall-and-notify: the MFC would stop here for an acknowledge
                    self.bad += 1
                    self.ev('BAD', kind + '-notify', lsa, e1, n)
                self.check(kind, lsa, e1, n)
                self.ev(kind, lsa, eah << 32 | e1, n, tag)
                lsa = (lsa + n) & (S.LS - 1)
        else:
            raise RuntimeError('MFC command %#x not modelled' % cmd)

    # -- channels and the instructions spusim does not have -----------------------------------------------------
    def execute(self, ins):
        m, o = ins.m, ins.ops
        if m == 'wrch':
            c, v = o[0][1], self.w(o[1][1])
            self.ch[c] = v
            if c == 21:
                self.mfc_cmd(v)
            elif c == 7:
                self.dec_base, self.dec_t0 = v, self.cycles
            elif c == 22:
                self.tagmask = v
            elif c in (28, 30):
                self.ev('mbox', c, v)
            return ins.addr + 4, False, None
        if m == 'rdch':
            c = o[1][1]
            if c == 8:
                v = (self.dec_base - (self.cycles - self.dec_t0) // 40) & M32
            elif c == 24:
                v = self.tagmask
            elif c == 29:
                self.mbox_reads += 1
                if self.mbox_reads > 1:
                    raise Done()
                v = JOB_EA
            else:
                raise RuntimeError('rdch %d at %x' % (c, ins.addr))
            self.r[o[0][1]] = S.from_words([v, 0, 0, 0])
            return ins.addr + 4, False, None
        if m == 'rchcnt':
            c = o[1][1]
            self.r[o[0][1]] = S.from_words([16 if c == 21 else 1, 0, 0, 0])
            return ins.addr + 4, False, None
        r = self.r
        if m in ('cg', 'addx', 'bg', 'sfx'):
            A, B = S.words(r[o[1][1]]), S.words(r[o[2][1]])
            T = S.words(r[o[0][1]])
            if m == 'cg':
                out = [(a + b) >> 32 for a, b in zip(A, B)]
            elif m == 'addx':
                out = [(a + b + (t & 1)) & M32 for a, b, t in zip(A, B, T)]
            elif m == 'bg':
                out = [1 if b >= a else 0 for a, b in zip(A, B)]
            else:
                out = [(b + (~a & M32) + (t & 1)) & M32 for a, b, t in zip(A, B, T)]
            r[o[0][1]] = S.from_words(out)
            return ins.addr + 4, False, None
        if m == 'xswd':
            A = S.words(r[o[1][1]])
            out = []
            for k in (1, 3):
                out += [M32 if A[k] >> 31 else 0, A[k]]
            r[o[0][1]] = S.from_words(out)
            return ins.addr + 4, False, None
        if m in ('gb', 'gbh', 'gbb'):
            v = r[o[1][1]]
            bits = [b & 1 for b in (S.bytes_(v) if m == 'gbb' else S.halves(v) if m == 'gbh' else S.words(v))]
            x = 0
            for b in bits:
                x = x << 1 | b
            r[o[0][1]] = S.from_words([x, 0, 0, 0])
            return ins.addr + 4, False, None
        if m == 'clz':
            out = []
            for x in S.words(r[o[1][1]]):
                out.append(32 - x.bit_length())
            r[o[0][1]] = S.from_words(out)
            return ins.addr + 4, False, None
        if m in ('heq', 'heqi'):
            a = self.w(o[1][1])
            b = self.w(o[2][1]) if m == 'heq' else S.s(o[2][1], 10) & M32
            if a == b:
                raise RuntimeError('halt at %x' % ins.addr)
            return ins.addr + 4, False, None
        return super().execute(ins)

    def regs(self, ins):
        x = self.regcache.get(ins.addr)
        if x is None:
            m = ins.m
            if m == 'wrch':
                x = ([], [ins.ops[1][1]])
            elif m in ('rdch', 'rchcnt'):
                x = ([ins.ops[0][1]], [])
            elif m in ('heq',):
                x = ([], [ins.ops[1][1], ins.ops[2][1]])
            elif m in ('heqi',):
                x = ([], [ins.ops[1][1]])
            elif m in ('addx', 'sfx'):
                x = ([ins.ops[0][1]], [ins.ops[1][1], ins.ops[2][1], ins.ops[0][1]])
            else:
                x = super().regs(ins)
            self.regcache[ins.addr] = x
        return x

    # -- the stubs ----------------------------------------------------------------------------------------------
    def stub(self, name):
        a = [self.w(k) for k in range(3, 17)]
        if name == 'mc_pred':
            self.ev('mc', *a[:14])
        elif name == 'itx_run':
            n = {0: 4, 1: 8, 2: 32, 3: 128}[a[0]]
            h = hashlib.sha1(bytes(self.mem[self.itx_ct:self.itx_ct + 16 * n])).hexdigest()[:16]
            self.ev('itx', a[0], a[1], a[2], a[3], a[4], h)
        elif name == 'itx_dc':
            self.ev('dc', a[0], a[1] & 0xFFFF, a[2], a[3])
        elif name == 'ipred':
            ab = hashlib.sha1(bytes(self.mem[a[6] - 16:a[6] + 80])).hexdigest()[:12]
            lb = hashlib.sha1(bytes(self.mem[a[7]:a[7] + 48])).hexdigest()[:12]
            self.ev('ip', a[0], a[1], a[2], a[3], a[4], a[5], ab, lb)
        elif name == 'mask_block':
            self.ev('mask', a[0], a[1], a[2], bytes(self.mem[a[0]:a[0] + 16]).hex())
        else:
            self.ev(name, *a[:{'row_done': 1, 'final_upto': 2, 'sb_masks_begin': 0, 'sb_masks_end': 3}[name]])
        self.r[3] = 0

    def symbolize(self, v):
        """a value that is a local store address of the program's data: (symbol, offset); the stack: 'stack'"""
        if not isinstance(v, int):
            return v
        if self._dlo <= v < self._dhi:
            import bisect
            i = bisect.bisect_right(self._dstarts, v) - 1
            if i >= 0:
                a, sz, n = self._dsyms[i]
                if a <= v < a + max(sz, 1):
                    return '%s+%d' % (n, v - a)
        if 0x30000 <= v < 0x40000:
            return 'stack'
        return v

    def setup_symbols(self, elf):
        out = subprocess.run(['spu-nm', '-S', elf], capture_output=True, text=True, check=True).stdout
        ds = []
        for line in out.splitlines():
            p = line.split()
            if len(p) == 4 and p[2] in 'bBdDrR':
                ds.append((int(p[0], 16), int(p[1], 16), p[3]))
        ds.sort()
        self._dsyms = ds
        self._dstarts = [d[0] for d in ds]
        self._dlo = ds[0][0]
        self._dhi = ds[-1][0] + ds[-1][1]


def run(elf, jobfile, max_steps=2_000_000_000, prof=None):
    dis = subprocess.run(['spu-objdump', '-d', elf], capture_output=True, text=True, check=True).stdout
    prog = S.parse_dis(dis)
    sym = S.symbols(elf)
    mem = bytearray(S.LS)
    S.load_elf(elf, mem)
    data = open(jobfile, 'rb').read()
    assert data[:4] == b'TJOB'
    _, jsz, rbytes = struct.unpack('<III', data[4:16])
    job = bytearray(data[16:16 + jsz])
    records = data[16 + jsz:16 + jsz + rbytes]
    rec_ea, = struct.unpack('>Q', bytes(job[80:88]))
    for k in range(3):                  # the references are complete (the Mac model's jobs have no progress words)
        job[240 + 8 * k:248 + 8 * k] = bytes(8)   # (pix_job.ref_prog_ea: offset 240, checked with offsetof)
        if REF_STEP:                    # ... or they are behind (--refs-slow)
            job[240 + 8 * k:248 + 8 * k] = struct.pack('>Q', REF_EA + 16 * k)
    if ADD_FLAGS:
        f, = struct.unpack('>I', bytes(job[4:8]))
        job[4:8] = struct.pack('>I', f | ADD_FLAGS)
    cpu = Emu(prog, mem, sym, bytes(job), records, rec_ea)
    # the progress lines (pix_job: prog_ea 232, rec_ea 264, peer_ea 272): reads of them say all done (--passes)
    for off in (232, 264, 272):
        e, = struct.unpack('>Q', bytes(job[off:off + 8]))
        if e:
            cpu.prog_eas.add(e)
    cpu.setup_symbols(elf)
    if prof is not None:
        cpu.prof = {}
    cpu.r[0] = S.from_words([STOP, 0, 0, 0])
    cpu.r[1] = S.from_words([0x3FFF0, 0, 0, 0])
    t0 = time.time()
    try:
        run_loop(cpu, sym['main'][0], max_steps)
    except Done:
        pass
    return cpu, time.time() - t0


def run_loop(cpu, pc, max_steps):
    """spusim's SPU.run with the stubs (a call into a stub returns at once, free) and a cache of operand registers"""
    prog, ready, stub_at = cpu.prog, cpu.ready, cpu.stub_at
    t_next = 0
    last = None
    hint = None
    steps = 0
    BR = ('br', 'bra', 'brsl', 'brasl', 'bi', 'bisl', 'brz', 'brnz', 'brhz', 'brhnz', 'biz', 'binz', 'bihz', 'bihnz')
    while pc != STOP:
        if pc in stub_at:
            cpu.stub(stub_at[pc])
            pc = cpu.w(0) & (S.LS - 4)
            last = None
            continue
        steps += 1
        if steps > max_steps:
            raise RuntimeError('too many steps')
        ins = prog.get(pc)
        if ins is None:
            raise RuntimeError('no instruction at %x' % pc)
        dsts, srcs = cpu.regs(ins)
        rdy = 0
        for x in srcs:
            if ready[x] > rdy:
                rdy = ready[x]
        t = t_next if t_next > rdy else rdy
        paired = False
        if last is not None:
            li, lt = last
            if (li.addr % 8 == 0 and li.addr + 4 == ins.addr and li.pipe == 'E' and ins.pipe == 'O'
                    and t_next == lt + 1 and rdy <= lt and not (set(srcs) & set(cpu.regs(li)[0]))):
                t = lt
                paired = True
        if not paired:
            cpu.stall += t - t_next
        cpu.count += 1
        if paired:
            cpu.dual += 1
        cpu.cycles = t
        npc, taken, target = cpu.execute(ins)
        lat = ins.lat
        for d in dsts:
            ready[d] = t + lat
        t_next = t + 1
        last = (ins, t)
        m = ins.m
        if m in ('hbr', 'hbra', 'hbrr'):
            b = ins.ops[0][1]
            tgt = (cpu.w(ins.ops[1][1]) & (S.LS - 4)) if m == 'hbr' else ins.ops[1][1]
            hint = (b, tgt, t)
        elif m in BR:
            hinted = hint is not None and hint[0] == ins.addr
            if taken:
                if hinted and hint[1] == target:
                    d = t - hint[2]
                    pen = 0 if d >= S.HINT_MIN else S.HINT_MIN - d
                else:
                    pen = S.BR_PENALTY
            else:
                pen = S.BR_PENALTY if hinted else 0
            cpu.penalty += pen
            t_next = t + 1 + pen
            last = None
        if cpu.prof is not None:
            if cpu._lastpc is not None:
                cpu.prof[cpu._lastpc] = cpu.prof.get(cpu._lastpc, 0) + (t - cpu._lastt)
            cpu._lastpc, cpu._lastt = ins.addr, t
        pc = npc
    cpu.cycles = t_next


def result_counters(cpu):
    a = cpu.sym['result'][0]
    w = struct.unpack('>64I', bytes(cpu.mem[a:a + 256]))
    # pix_result: seq, status, ticks_total, p1, p2, p3, inter, intra, resid, wait_ref, wait_rec, wait_io, lfmask, idle,
    # answer, blocks, ref_windows, slow_windows, prefetched
    return {'status': w[1], 'blocks': w[15], 'ref_windows': w[16], 'slow_windows': w[17], 'prefetched': w[18]}


def main():
    elf, jobfile = sys.argv[1], sys.argv[2]
    a = sys.argv[3:]
    logf = proff = None
    max_steps = 2_000_000_000
    while a:
        if a[0] == '--log':
            logf, a = a[1], a[2:]
        elif a[0] == '--prof':
            proff, a = a[1], a[2:]
        elif a[0] == '--max-steps':
            max_steps, a = int(a[1]), a[2:]
        elif a[0] == '--passes':
            global PASSES
            PASSES, a = True, a[1:]
        elif a[0] == '--flags':
            global ADD_FLAGS
            ADD_FLAGS, a = int(a[1], 0), a[2:]
        elif a[0] == '--refs-slow':
            global REF_STEP
            REF_STEP, a = int(a[1]), a[2:]
        else:
            raise SystemExit('unknown ' + a[0])
    cpu, dt = run(elf, jobfile, max_steps, prof=proff)
    rc = result_counters(cpu)
    digests = {}
    sev = [tuple(cpu.symbolize(x) for x in e) for e in cpu.events]
    for e in sev:
        h = digests.setdefault(e[0], hashlib.sha1())
        h.update(repr(e[1:]).encode())
    if logf:
        with open(logf, 'w') as f:
            for e in sev:
                f.write(' '.join(str(x) for x in e) + '\n')
    print('%s %s: %d cycles, %d instructions (%d dual), branch penalties %d, stalls %d; %.1f s' % (
        os.path.basename(elf), os.path.basename(jobfile), cpu.cycles, cpu.count, cpu.dual, cpu.penalty, cpu.stall, dt))
    print('result: ' + ' '.join('%s %d' % kv for kv in rc.items()) + '; MFC rule violations %d' % cpu.bad +
          ('; reference progress read %s times' % dict(sorted(cpu.ref_reads.items())) if REF_STEP else ''))
    print('events: ' + ' '.join('%s %d %s' % (k, cpu.nev[k], digests[k].hexdigest()[:12]) for k in sorted(cpu.nev)))
    if proff:
        sym = cpu.sym
        funcs = sorted((v[0], v[0] + v[1], n) for n, v in sym.items() if v[1] and v[0] < 0x30000)
        perfn = {}
        import bisect
        starts = [f[0] for f in funcs]
        for addr, c in cpu.prof.items():
            i = bisect.bisect_right(starts, addr) - 1
            n = funcs[i][2] if i >= 0 and funcs[i][0] <= addr < funcs[i][1] else '?'
            perfn[n] = perfn.get(n, 0) + c
        with open(proff, 'w') as f:
            for k, v in sorted(perfn.items(), key=lambda x: -x[1]):
                f.write('%-32s %12d\n' % (k, v))
            f.write('\n')
            for addr, c in sorted(cpu.prof.items()):
                f.write('%x %d\n' % (addr, c))


if __name__ == '__main__':
    main()
