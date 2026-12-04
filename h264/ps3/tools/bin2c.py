#!/usr/bin/env python3
"""TEE Decoder: the built SPU programs as C arrays (td_spu_images.c), so an app needs neither an SPU toolchain
nor bin2o - the file compiles with PSL1GHT's ppu-gcc and with the Cell SDK alike.

bin2c.py out.c name=file.bin [name=file.bin ...]
Every array is 128-byte aligned (sysSpuImageImport / sys_spu_image_import read the ELF in place)."""
import hashlib
import os
import sys


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = sys.argv[1]
    parts = ['/* TEE Decoder: the SPU programs, made by tools/bin2c.py from the built programs - do not edit.\n']
    arrays = []
    for spec in sys.argv[2:]:
        name, path = spec.split('=', 1)
        data = open(path, 'rb').read()
        parts.append('   %s: %s, %d bytes, sha256 %s\n' % (name, os.path.basename(path), len(data),
                                                        hashlib.sha256(data).hexdigest()[:16]))
        lines = []
        for i in range(0, len(data), 24):
            lines.append('\t' + ','.join('0x%02x' % b for b in data[i:i + 24]) + ',')
        arrays.append('const unsigned char %s[%d] __attribute__((aligned(128))) = {\n%s\n};\n'
                      'const unsigned int %s_size = %d;\n' % (name, len(data), '\n'.join(lines), name, len(data)))
    parts.append('*/\n\n')
    text = ''.join(parts) + '\n'.join(arrays)
    tmp = out + '.tmp'
    with open(tmp, 'w') as f:
        f.write(text)
    if os.path.exists(out) and open(out).read() == text:
        os.remove(tmp)          # unchanged: keep the old file (and its time stamp, so make stays quiet)
    else:
        os.replace(tmp, out)


if __name__ == '__main__':
    main()
