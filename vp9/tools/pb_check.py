#!/usr/bin/env python3
"""pb_check.py annotated.c source.c : the annotated copy with every VP9_PB(condition, p) unwrapped (nested ones too)
must be the source itself, byte for byte. The copy's first line (the GENERATED note) is skipped."""
import re
import sys


def unwrap(a):
    out, i, n = [], 0, 0
    while True:
        j = a.find("VP9_PB(", i)
        if j < 0:
            out.append(a[i:])
            break
        ls = a.rfind("\n", 0, j) + 1
        before = a[ls:j].lstrip()
        k, depth = j + 7, 1
        while depth:
            depth += (a[k] == "(") - (a[k] == ")")
            k += 1
        m = re.match(r"^(.*), [01]\.\d+$", a[j + 7:k - 1], re.S)
        if before.startswith(("#", "/*", "tools/")) or not m:     # the macro's definition and its comment
            out.append(a[i:j + 7])
            i = j + 7
            continue
        out.append(a[i:j] + m.group(1))
        i = k
        n += 1
    return "".join(out), n


a = open(sys.argv[1]).read().split("\n", 1)[1]
b = open(sys.argv[2]).read()
total = 0
while True:
    a, n = unwrap(a)
    total += n
    if not n:
        break
print("%s: %d annotations; unwrapped equals %s: %s" % (sys.argv[1].split("/")[-1], total, sys.argv[2].split("/")[-1], a == b))
sys.exit(0 if a == b else 1)
