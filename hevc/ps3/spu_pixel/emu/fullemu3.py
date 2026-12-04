#!/usr/bin/env python3
# fullemu3.py - leaf 3.3: leaf 3.1's fullemu2.py (below) plus the digests of what the job wrote: 'frame_sha1' over the
# current frame's three planes with their borders (every byte of the buffers, as the PPU allocates them: luma
# stride_y x (ah + 2 * 80) from the border's top-left, chroma stride_c x (ah / 2 + 2 * 48)), and 'puts_sha1' over all
# of main memory the job wrote (every page, in address order) with the pix_result zeroed (its timers differ between two
# programs). Two programs that decode a job alike give the same digests. With a 5th argument the visible frame is
# written as I420.
#
# fullemu.py - leaf 3.1: one whole pixel job through the compiled pixel SPU program (the production ELF of 0.4.1) in
# the SPU emulator of leaf 2.3.1 / 2.3.3 (copies here: spusim.py, p1emu.py - in-order issue, dual issue, latencies,
# static branch hints, 18 cycles a mispredicted branch; no instruction fetch, no DMA timing), with NOTHING stubbed:
# the convolutions, intra prediction, the inverse transforms, the loop filter masks, pass 2 (loop filter) and pass 3
# (borders) all run on real data.
#
# Main memory is modelled: every PUT writes into a sparse memory and every GET reads from it, so the loop filter and
# the superblock store read what pass 1 wrote; the reference frames' buffers come from the Mac model's dump
# (w/dump/patch_dump2.py: job<N>.mem). The progress lines (this frame's, the references') say "all done", every tag is
# complete at once: the run counts the SPU's computing only, no waiting.
#
# Output: total cycles, instructions, branch penalties, stalls; cycles per function (symbol) and the program's own
# timers (pix_result, decrementer = cycles / 40) - written as JSON to OUT.
#
#   python3 -I -B fullemu.py ELF JOB.bin JOB.mem OUT.json
import json
import os
import struct
import sys
import time
import bisect
import hashlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import p1emu as P  # noqa: E402
S = P.S

P.STUBS = ()                            # nothing is a stub
P.PASSES = True                         # (row_done, final_upto run)
PAGE = 4096


class Mem:
    def __init__(self):
        self.pages = {}

    def read(self, ea, n):
        out = bytearray(n)
        o = 0
        while o < n:
            pg, off = divmod(ea + o, PAGE)
            k = min(n - o, PAGE - off)
            p = self.pages.get(pg)
            if p is not None:
                out[o:o + k] = p[off:off + k]
            o += k
        return bytes(out)

    def write(self, ea, data):
        n = len(data)
        o = 0
        while o < n:
            pg, off = divmod(ea + o, PAGE)
            k = min(n - o, PAGE - off)
            p = self.pages.get(pg)
            if p is None:
                p = self.pages[pg] = bytearray(PAGE)
            p[off:off + k] = data[o:o + k]
            o += k


class FullEmu(P.Emu):
    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.mm = Mem()
        self.n_get = self.n_put = self.b_get = self.b_put = 0

    def mem_get(self, ea, size):
        b = super().mem_get(ea, size)
        if b is not None:
            return b
        return self.mm.read(ea, size)

    def mfc_cmd(self, cmd):
        lsa = self.ch.get(16, 0) & (S.LS - 1)
        eah = self.ch.get(17, 0)
        eal = self.ch.get(18, 0)
        size = self.ch.get(19, 0)
        op = cmd & 0xFFFF
        if op in (0x40, 0x41, 0x42):                     # get
            ea = eah << 32 | eal
            self.n_get += 1
            self.b_get += size
            self.mem[lsa:lsa + size] = self.mem_get(ea, size)
        elif op in (0x20, 0x21, 0x22):                   # put
            ea = eah << 32 | eal
            self.n_put += 1
            self.b_put += size
            self.mm.write(ea, bytes(self.mem[lsa:lsa + size]))
        elif op in (0x44, 0x45, 0x46, 0x24, 0x25, 0x26):  # lists
            get = bool(op & 0x40)
            la = eal & (S.LS - 1) & ~7
            for i in range(size // 8):
                e0, e1 = struct.unpack('>II', bytes(self.mem[la + 8 * i:la + 8 * i + 8]))
                n = e0 & 0x7FFF
                ea = eah << 32 | e1
                if get:
                    self.n_get += 1
                    self.b_get += n
                    self.mem[lsa:lsa + n] = self.mem_get(ea, n)
                else:
                    self.n_put += 1
                    self.b_put += n
                    self.mm.write(ea, bytes(self.mem[lsa:lsa + n]))
                lsa = (lsa + n) & (S.LS - 1)
        else:
            raise RuntimeError('MFC command %#x not modelled' % cmd)

    def ev(self, kind, *vals):                       # (no event log: it would hold millions of entries)
        self.nev[kind] = self.nev.get(kind, 0) + 1


TRACE = ('sb_end', 'rows_final', 'lf_planes.constprop.0', 'borders_tb', 'row_done', 'pass1')


def run_loop(cpu, pc, max_steps):
    """p1emu.run_loop without stubs, plus a trace: at the entry of a function in TRACE (name, cycles, r3, sb_r, sb_c) and
    at its return (name + '/', cycles)"""
    prog, ready = cpu.prog, cpu.ready
    trace_at = cpu.trace_at
    pending = {}
    t_next = 0
    last = None
    hint = None
    steps = 0
    t = 0
    BR = ('br', 'bra', 'brsl', 'brasl', 'bi', 'bisl', 'brz', 'brnz', 'brhz', 'brhnz', 'biz', 'binz', 'bihz', 'bihnz')
    tr = cpu.trace
    sbr_a, sbc_a = cpu.sym['sb_r'][0], cpu.sym['sb_c'][0]
    while pc != P.STOP:
        if pc in trace_at:
            name = trace_at[pc]
            ra = cpu.w(0) & (S.LS - 4)
            sbr = struct.unpack('>i', bytes(cpu.mem[sbr_a:sbr_a + 4]))[0]
            sbc = struct.unpack('>i', bytes(cpu.mem[sbc_a:sbc_a + 4]))[0]
            tr.append((name, t_next, cpu.w(3), sbr, sbc))
            pending[ra] = name
        elif pc in pending:
            tr.append((pending.pop(pc) + '/', t_next, 0, 0, 0))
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
            if t > t_next:
                cpu.stall_at[ins.addr] = cpu.stall_at.get(ins.addr, 0) + (t - t_next)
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
            if pen:
                cpu.pen_at[ins.addr] = cpu.pen_at.get(ins.addr, 0) + pen
            t_next = t + 1 + pen
            last = None
        if cpu._lastpc is not None:
            cpu.prof[cpu._lastpc] = cpu.prof.get(cpu._lastpc, 0) + (t - cpu._lastt)
        cpu._lastpc, cpu._lastt = ins.addr, t
        pc = npc
    cpu.cycles = t_next


RES = ['seq', 'status', 'ticks_total', 'ticks_pass1', 'ticks_pass2', 'ticks_pass3', 'ticks_inter', 'ticks_intra',
       'ticks_resid', 'ticks_wait_ref', 'ticks_wait_rec', 'ticks_wait_io', 'ticks_lfmask', 'ticks_idle', 'ticks_answer',
       'blocks', 'ref_windows', 'slow_windows', 'prefetched']
RES2 = {30: 'ticks_lf', 35: 'lf_edges', 36: 'lf_f4', 37: 'lf_f8', 38: 'lf_f16', 39: 'ticks_lf_tr', 46: 'ticks_plan',
        47: 'ticks_coef', 48: 'ticks_next', 52: 'ticks_wait_prog', 61: 'ticks_lf_wait', 62: 'ticks_wait_half',
        72: 'ticks_txloop'}


def main():
    elf, jobfile, memfile, out = sys.argv[1:5]
    import subprocess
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
    for k in range(3):                  # the references are complete
        job[240 + 8 * k:248 + 8 * k] = bytes(8)
    cpu = FullEmu(prog, mem, sym, bytes(job), records, rec_ea)
    for off in (232, 264, 272):         # this frame's / the halves' progress lines: all done
        e, = struct.unpack('>Q', bytes(job[off:off + 8]))
        if e:
            cpu.prog_eas.add(e)
    if memfile != '-':
        m = open(memfile, 'rb').read()
        assert m[:4] == b'TMEM'
        nb, = struct.unpack('<I', m[4:8])
        o = 8
        for _ in range(nb):
            base, sz = struct.unpack('<QI', m[o:o + 12])
            o += 12
            cpu.mm.write(base, m[o:o + sz])
            o += sz
    cpu.setup_symbols(elf)
    cpu.prof = {}
    cpu.trace = []
    cpu.pen_at = {}
    cpu.stall_at = {}
    cpu.trace_at = {sym[n][0]: n for n in TRACE if n in sym}
    cpu.r[0] = S.from_words([P.STOP, 0, 0, 0])
    cpu.r[1] = S.from_words([0x3FFF0, 0, 0, 0])
    t0 = time.time()
    try:
        run_loop(cpu, sym['main'][0], 4_000_000_000)
    except P.Done:
        pass
    dt = time.time() - t0
    a = sym['result'][0]
    w = struct.unpack('>256I', bytes(cpu.mem[a:a + 1024]))
    res = {n: w[i] for i, n in enumerate(RES)}
    res.update({n: w[i] for i, n in RES2.items()})
    funcs = sorted((v[0], v[0] + v[1], n) for n, v in sym.items() if v[1] and v[0] < 0x30000)
    starts = [f[0] for f in funcs]
    perfn = {}
    for addr, c in cpu.prof.items():
        i = bisect.bisect_right(starts, addr) - 1
        n = funcs[i][2] if i >= 0 and funcs[i][0] <= addr < funcs[i][1] else '?'
        perfn[n] = perfn.get(n, 0) + c
    pfn, sfn, cfn = {}, {}, {}
    for d, tgt in ((cpu.pen_at, pfn), (cpu.stall_at, sfn)):
        for addr, c in d.items():
            i = bisect.bisect_right(starts, addr) - 1
            n = funcs[i][2] if i >= 0 and funcs[i][0] <= addr < funcs[i][1] else '?'
            tgt[n] = tgt.get(n, 0) + c
    # the frame as it went out: a digest of everything PUT (the same decode, the same digest)
    h = hashlib.sha1()
    for pg in sorted(cpu.mm.pages):
        h.update(pg.to_bytes(8, 'big'))
        h.update(cpu.mm.pages[pg])
    # (leaf 3.3) the digests: the frame with its borders; everything written, the result zeroed
    w_, h_ = struct.unpack('>II', bytes(job[8:16]))
    aw_, ah_ = struct.unpack('>II', bytes(job[16:24]))
    sy_, sc_ = struct.unpack('>II', bytes(job[24:32]))
    cy, cu, cv = struct.unpack('>QQQ', bytes(job[104:128]))
    res_ea, = struct.unpack('>Q', bytes(job[96:104]))
    fh = hashlib.sha1()
    fh.update(cpu.mm.read(cy - 80 * sy_ - 80, sy_ * (ah_ + 160)))
    for base in (cu, cv):
        fh.update(cpu.mm.read(base - 48 * sc_ - 48, sc_ * (ah_ // 2 + 96)))
    rsz = sym['result'][1]
    cpu.mm.write(res_ea, bytes(rsz))
    ph = hashlib.sha1()
    for pg in sorted(cpu.mm.pages):
        ph.update(pg.to_bytes(8, 'big'))
        ph.update(cpu.mm.pages[pg])
    if len(sys.argv) > 5:
        with open(sys.argv[5], 'wb') as f:
            for r in range(h_):
                f.write(cpu.mm.read(cy + r * sy_, w_))
            for base in (cu, cv):
                for r in range((h_ + 1) // 2):
                    f.write(cpu.mm.read(base + r * sc_, (w_ + 1) // 2))
    o = {'frame_sha1': fh.hexdigest(), 'puts_sha1': ph.hexdigest(), 'result_bytes': rsz,
         'elf': os.path.basename(elf), 'job': os.path.basename(jobfile), 'cycles': cpu.cycles, 'instructions': cpu.count,
         'dual': cpu.dual, 'penalty': cpu.penalty, 'stall': cpu.stall, 'seconds': dt, 'result': res, 'functions': perfn,
         'gets': cpu.n_get, 'get_bytes': cpu.b_get, 'puts': cpu.n_put, 'put_bytes': cpu.b_put, 'mfc_bad': cpu.bad,
         'records_bytes': rbytes, 'trace': cpu.trace,
         'penalty_by_function': pfn, 'stall_by_function': sfn,
         'prof_by_address': {('%x' % a): c for a, c in cpu.prof.items()},
         'penalty_by_address': {('%x' % a): c for a, c in cpu.pen_at.items()}}
    json.dump(o, open(out, 'w'), indent=1, sort_keys=True)
    print('%s %s: %d cycles (%.2f ms at 3.2 GHz), %d instructions, penalties %d, stalls %d; status %d; %.0f s; frame %s, puts %s' % (
        os.path.basename(elf), os.path.basename(jobfile), cpu.cycles, cpu.cycles / 3.2e6, cpu.count, cpu.penalty,
        cpu.stall, res['status'], dt, fh.hexdigest()[:16], ph.hexdigest()[:16]))


if __name__ == '__main__':
    main()
