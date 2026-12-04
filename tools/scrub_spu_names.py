#!/usr/bin/env python3
"""scrub_spu_names.py FILE.c - the build machine's path out of SPU programs embedded as C arrays (bin2c output).

An SPU ELF names itself in its .note.spu_name section by the full path it was linked to - a home folder with the
user's name. This rewrites that string, in place and at the same length, to the program's bare file name followed
by NULs: no instruction, no array length changes (TEE Vanced ships the TEE Decoder's td_spu_images.c the same way).
Arrays are written back 24 bytes a line, tab-indented, as bin2c.py writes them. A no-op on a scrubbed file.
Prints "scrubbed N" ; exit 1 on anything it does not recognise."""
import re
import struct
import sys

ARRAY = re.compile(r"(const unsigned char (\w+)\[(\d+)\][^=]*=\s*\{)(.*?)(\};)", re.S)


def note_span(d):
    if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 2:
        sys.exit("not a big-endian ELF32 SPU program")
    shoff = struct.unpack(">I", d[0x20:0x24])[0]
    shentsize, shnum, shstrndx = struct.unpack(">HHH", d[0x2E:0x34])
    sec = [struct.unpack(">10I", d[shoff + i * shentsize:shoff + i * shentsize + 40]) for i in range(shnum)]
    names = d[sec[shstrndx][4]:sec[shstrndx][4] + sec[shstrndx][5]]
    for s in sec:
        if names[s[0]:names.index(b"\0", s[0])] != b".note.spu_name":
            continue
        off, size = s[4], s[5]
        namesz, descsz, _ = struct.unpack(">III", d[off:off + 12])
        desc = off + 12 + ((namesz + 3) & ~3)
        if desc + descsz > off + size:
            sys.exit(".note.spu_name is malformed")
        return desc, descsz
    return None


def main():
    path = sys.argv[1]
    src = open(path, encoding="utf-8", newline="").read()
    n = 0

    def sub(m):
        nonlocal n
        head, name, length, body, tail = m.groups()
        d = bytearray(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
        if len(d) != int(length):
            sys.exit("%s: %d bytes listed, %s declared" % (name, len(d), length))
        span = note_span(bytes(d))
        if not span:
            return m.group(0)
        a, size = span
        text = bytes(d[a:a + size]).split(b"\0")[0]
        base = text.rsplit(b"/", 1)[-1]
        if text == base:
            return m.group(0)
        d[a:a + size] = base + b"\0" * (size - len(base))
        n += 1
        rows = ["\t" + ",".join("0x%02x" % b for b in d[i:i + 24]) + "," for i in range(0, len(d), 24)]
        return head + "\n" + "\n".join(rows) + "\n" + tail

    out = ARRAY.sub(sub, src)
    if out.count("const unsigned char ") != src.count("const unsigned char "):
        sys.exit("arrays lost while rewriting")
    open(path, "w", encoding="utf-8", newline="").write(out)
    print("scrubbed %d" % n)


main()
