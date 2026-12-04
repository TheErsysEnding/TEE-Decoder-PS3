#!/usr/bin/env python3
# stubrun.py ELF OUT.bin N - runs the SPU build of stubtest.c in the pixel program's SPU emulator
# (hevc/ps3/spu_pixel/emu/pxemu.py, used as it is: its instructions, its MFC) and writes the N result quadwords the
# program put by DMA to OUT.bin. The emulator's main memory here: the "job" at its mailbox address (unused) and the
# results' region 64 KB above it; the run ends at the program's second mailbox read (pxemu's rule for a job).
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'emu'))
import pxemu  # noqa: E402
import pxjob as J  # noqa: E402


class StubJob:
    """what pxemu.Emu takes of a job: its main memory regions"""

    def __init__(self, n):
        self.regions = [(J.DUMP_JOB, bytes(1280)), (J.DUMP_JOB + 65536, bytes(16 * n))]


def main():
    if len(sys.argv) != 4:
        print('usage: stubrun.py ELF OUT.bin RESULTS')
        sys.exit(2)
    elf, out, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
    dtext, ntext = J.disassemble(elf, None, None)
    emu = pxemu.Emu(open(elf, 'rb').read(), dtext, ntext, StubJob(n))
    try:
        emu.run(None)
    except J.EmuError as x:
        print('stubrun: %s' % x)
        sys.exit(1)
    if emu.mfc_bad:
        print('stubrun: %d DMAs broke the MFC rules (first: %s)' % (emu.mfc_bad, emu.mfc_text))
        sys.exit(1)
    open(out, 'wb').write(emu.read(J.DUMP_JOB + 65536, 16 * n))
    print('stubrun: %d results, %d instructions emulated' % (n, sum(emu.FN)))


if __name__ == '__main__':
    main()
