#!/usr/bin/env python3
# pxjob.py - TEE HEVC: what both SPU emulators of the pixel program share (pxemu.py, the fast one; pxref.py, TEE
# VP9's Python model): the compiled program (spu-objdump -d, spu-nm -S of the ELF, its loadable segments), one dumped
# job of hevc/mac/spu_pixel_sim.c -dump (DIR/job<N>.bin, .mem, .out: see the comment above dump_job there), the check
# of what the job wrote against the Mac model's picture, the result block (hevc/common/hevc_pjob.h, hevc_pres).
#
# The disassembly is parsed as TEE VP9's spusim.parse_dis does (the same operand kinds: r register, c channel,
# a address, m offset(register), i immediate), with one check more: spu-objdump repeats an operand's value in hex
# after '#' (immediates of 10 and more, offsets, branch targets); every such operand must equal its comment, and a
# number that spusim would take for a decimal immediate but whose comment says it is the same digits in hex (an
# address without a <symbol>) is taken as the address it is.
import os
import re
import shutil
import struct
import subprocess

LS = 262144
DUMP_JOB = 0x00010000                    # (spu_pixel_sim.c: DUMP_JOB, the job's address in the mailbox)
PRES_MAGIC = 0x48505253                  # "HPRS"
PJOB_MAGIC = 0x48504A42                  # "HPJB"


class EmuError(Exception):
    pass


def tool(name):
    p = shutil.which(name)
    if p:
        return p
    p = os.path.join(os.path.expanduser('~/ps3dev/spu/bin'), name)
    if os.path.exists(p):
        return p
    raise EmuError('%s not found (PATH or ~/ps3dev/spu/bin)' % name)


class Ins:
    __slots__ = ('addr', 'word', 'm', 'ops', 'text', 'pipe', 'lat')


_LINE = re.compile(r'\s*([0-9a-f]+):\t([0-9a-f ]{11}) \t(\S+)\s*(.*)$')
_MEM = re.compile(r'(-?\d+)\(\$(\d+)\)$')


def parse_dis(text):
    """spu-objdump -d text -> {address: Ins} (pipe and lat left None: the timing model's tables set them)"""
    prog = {}
    for line in text.splitlines():
        mm = _LINE.match(line)
        if not mm:
            continue
        ins = Ins()
        ins.addr = int(mm.group(1), 16)
        ins.word = int(mm.group(2).replace(' ', ''), 16)
        ins.m = mm.group(3)
        rest, _, com = mm.group(4).partition('#')
        rest, com = rest.strip(), com.strip()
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
                    q = _MEM.match(tok)
                    if not q:
                        raise EmuError('cannot parse operand %r: %s' % (tok, line))
                    ops.append(('m', int(q.group(1)), int(q.group(2))))
                elif re.match(r'-?\d+$', tok):
                    ops.append(('i', int(tok)))
                elif re.match(r'[0-9a-f]+$', tok):
                    ops.append(('a', int(tok, 16)))
                else:
                    raise EmuError('cannot parse operand %r: %s' % (tok, line))
        if com and re.match(r'[0-9a-f]+$', com):
            c = int(com, 16)
            num = [k for k, o in enumerate(ops) if o[0] in 'iam']
            if num:
                k = num[-1]
                o = ops[k]
                v = o[1]
                if (v & 0xFFFFFFFF) != c:
                    if o[0] == 'i' and int(str(v), 16) == c:
                        ops[k] = ('a', c)                 # an address printed without a symbol
                    else:
                        raise EmuError('operand %d of %r is %d, its comment says %#x' % (k, line, v, c))
        ins.ops = ops
        ins.text = ins.m + ' ' + rest
        ins.pipe = ins.lat = None
        prog[ins.addr] = ins
    return prog


def read_symbols(nm_text):
    """spu-nm -S text -> (text symbols [(start, size, name)] sorted, every symbol {name: (addr, size, type)})"""
    syms = {}
    text = []
    for line in nm_text.splitlines():
        p = line.split()
        if len(p) == 4:
            a, sz, ty, name = int(p[0], 16), int(p[1], 16), p[2], p[3]
        elif len(p) == 3 and re.match(r'[0-9a-f]+$', p[0]):
            a, sz, ty, name = int(p[0], 16), 0, p[1], p[2]
        else:
            continue
        syms[name] = (a, sz, ty)
        if ty in 'tTwW':
            text.append((a, sz, name))
    text.sort()
    return text, syms


def functions(text_syms):
    """the address ranges the profile charges to: a sized text symbol covers [start, start + size), one without a
       size up to the next symbol; [(start, end, name)] sorted"""
    out = []
    for k, (a, sz, name) in enumerate(text_syms):
        end = a + sz if sz else (text_syms[k + 1][0] if k + 1 < len(text_syms) else a + 4)
        out.append((a, end, name))
    return out


def load_segments(elf_bytes):
    """the ELF's PT_LOAD segments into a 256 KB local store image"""
    data = elf_bytes
    if data[:4] != b'\x7fELF':
        raise EmuError('not an ELF file')
    ls = bytearray(LS)
    e_phoff, = struct.unpack('>I', data[28:32])
    e_phentsize, e_phnum = struct.unpack('>HH', data[42:46])
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz = struct.unpack('>IIIIII', data[off:off + 24])
        if p_type == 1:
            if p_vaddr + p_memsz > LS:
                raise EmuError('segment beyond the local store')
            ls[p_vaddr:p_vaddr + p_filesz] = data[p_offset:p_offset + p_filesz]
    return ls


def disassemble(elf, dis=None, nm=None):
    dtext = open(dis).read() if dis else subprocess.run([tool('spu-objdump'), '-d', elf], capture_output=True,
                                                        text=True, check=True).stdout
    ntext = open(nm).read() if nm else subprocess.run([tool('spu-nm'), '-S', elf], capture_output=True, text=True,
                                                      check=True).stdout
    return dtext, ntext


# ---- the job ------------------------------------------------------------------------------------------------------
class Job:
    """DIR/job<N>.bin / .mem / .out"""

    def __init__(self, dumpdir, n):
        b = open(os.path.join(dumpdir, 'job%d.bin' % n), 'rb').read()
        if b[:4] != b'TPJB':
            raise EmuError('job%d.bin: not a job dump' % n)
        ver, size = struct.unpack('<II', b[4:12])
        if ver != 1 or len(b) < 12 + size:
            raise EmuError('job%d.bin: version %d, %d bytes' % (n, ver, size))
        self.job = b[12:12 + size]
        j = self.job
        self.magic, self.version, self.seq, self.flags = struct.unpack('>IIII', j[0:16])
        self.pic_w, self.pic_h, self.pic_w_ctb, self.pic_h_ctb = struct.unpack('>HHHH', j[16:24])
        self.log2_ctb = j[24]
        self.result_ea, = struct.unpack('>Q', j[120:128])
        m = open(os.path.join(dumpdir, 'job%d.mem' % n), 'rb').read()
        if m[:4] != b'TPMM':
            raise EmuError('job%d.mem: not a memory dump' % n)
        nr, = struct.unpack('<I', m[4:8])
        o = 8
        self.regions = [(DUMP_JOB, bytes(self.job))]
        for _ in range(nr):
            a, sz = struct.unpack('<II', m[o:o + 8])
            o += 8
            self.regions.append((a, m[o:o + sz]))
            o += sz
        self.regions.sort()
        for (a0, d0), (a1, _) in zip(self.regions, self.regions[1:]):
            if a0 + len(d0) > a1:
                raise EmuError('job%d.mem: regions overlap at %#x' % (n, a1))
        u = open(os.path.join(dumpdir, 'job%d.out' % n), 'rb').read()
        if u[:4] != b'TPOU':
            raise EmuError('job%d.out: not an output dump' % n)
        np_, = struct.unpack('<I', u[4:8])
        o = 8
        self.out = []
        for _ in range(np_):
            a, st, w, r = struct.unpack('<IIII', u[o:o + 16])
            o += 16
            self.out.append((a, st, w, r, u[o:o + w * r]))
            o += w * r


def check_out(job, read):
    """the planes the job had to write against job.out; read(ea, n) -> bytes. (mismatching samples, first text)"""
    bad, first = 0, ''
    for c, (a, st, w, rows, exp) in enumerate(job.out):
        for y in range(rows):
            got = read(a + y * st, w)
            want = exp[y * w:(y + 1) * w]
            if got != want:
                k = [i for i in range(w) if got[i] != want[i]]
                bad += len(k)
                if not first:
                    first = 'plane %d sample (%d,%d) is %d, the Mac model\'s %d' % (c, k[0], y, got[k[0]], want[k[0]])
    return bad, first


PRES_FIELDS = ('magic seq status code ctbs cus tus pus intra_tbs bi_pus pcm_cus coded_tbs boxes box_bytes box_fixes '
               'list_elems ticks_total ticks_wait_rec ticks_wait_ref ticks_wait_carry ticks_wait_out ticks_intra '
               'ticks_inter ticks_resid ticks_dbk ticks_sao ticks_idle ticks_answer jobs stack_low ls_end dma_gets '
               'dma_puts get_bytes put_bytes plan_ahead').split()


def parse_result(b):
    """hevc_pres (hevc_pjob.h: 36 u32 fields from byte 0, the message at byte 256)"""
    v = struct.unpack('>%dI' % len(PRES_FIELDS), b[:4 * len(PRES_FIELDS)])
    r = dict(zip(PRES_FIELDS, v))
    r['code'] = struct.unpack('>i', b[12:16])[0]
    r['msg'] = b[256:384].split(b'\0')[0].decode('latin-1')
    return r
