#!/usr/bin/env python3
"""make_rsx_programs.py [--check] : the RSX programs the prediction uses (ps3/data/*.vpo, *.fpo - cgcomp's output) as C
arrays in ps3/source/tv9_rsx_programs.c / .h, so that the building block needs no bin2o (Sony's SDK has none).
--check: exit 1 when the arrays are not the files' bytes (ps3/build.sh then runs this again)."""
import hashlib, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'ps3', 'data')
OUT_C = os.path.join(ROOT, 'ps3', 'source', 'tv9_rsx_programs.c')
OUT_H = os.path.join(ROOT, 'ps3', 'source', 'tv9_rsx_programs.h')
PROGRAMS = ['vp_w2.vpo', 'vp_w2c.vpo', 'vp_w2a.vpo', 'vp_w2ca.vpo',
            'w2.fpo', 'w2a.fpo', 'w3.fpo', 'w3a.fpo', 'w3t.fpo', 'w3ta.fpo', 'w3k.fpo', 'cp.fpo']

def name(f):
    return 'tv9_prog_' + f.rsplit('.', 1)[0]

def build():
    c = ['/* TEE VP9: the RSX programs of the prediction (vertex programs .vpo, fragment programs .fpo, as cgcomp wrote them),',
         '   made by tools/make_rsx_programs.py from ps3/data - do not edit. */',
         '#include "tv9_rsx_programs.h"', '']
    h = ['/* TEE VP9: the RSX programs of the prediction as arrays (tv9_rsx_programs.c, made by tools/make_rsx_programs.py). */',
         '#ifndef TV9_RSX_PROGRAMS_H', '#define TV9_RSX_PROGRAMS_H', '']
    for f in PROGRAMS:
        b = open(os.path.join(DATA, f), 'rb').read()
        rows = [','.join('0x%02x' % x for x in b[i:i + 24]) for i in range(0, len(b), 24)]
        c.append('/* %s: %d bytes, sha256 %s */' % (f, len(b), hashlib.sha256(b).hexdigest()[:16]))
        c.append('const unsigned char %s[%d] __attribute__((aligned(16))) = {\n\t%s\n};\n' % (name(f), len(b), ',\n\t'.join(rows)))
        h.append('extern const unsigned char %s[%d];' % (name(f), len(b)))
    h += ['', '#endif', '']
    return '\n'.join(c), '\n'.join(h)

c, h = build()
if '--check' in sys.argv:
    same = all(os.path.exists(p) and open(p).read() == t for p, t in ((OUT_C, c), (OUT_H, h)))
    sys.exit(0 if same else 1)
open(OUT_C, 'w').write(c)
open(OUT_H, 'w').write(h)
print('tv9_rsx_programs.c: %d programs' % len(PROGRAMS))
