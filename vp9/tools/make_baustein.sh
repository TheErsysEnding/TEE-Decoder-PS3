#!/bin/bash
# make_baustein.sh : the building block tee_vp9 as a folder an app can take - baustein/tee_vp9/: the decoder's PPU
# sources (ps3/source/tee_vp9.*, tv9_plat.h, tv9_plat_ps3.c, ps3/cell/tv9_plat_cell.c, the two job headers), the
# two SPU programs as C arrays (tv9_spu_images.c, from the programs ps3/build.sh built last, stripped), and since 0.2
# the RSX part (rsx_mc.*, rsx_emit.h, rsx_plat.h, tv9_rsx_host.h, the RSX programs as arrays, common/vp9_rsxmc.* with
# the two headers and the tables it needs). Change the project's files and run this again; do not edit the folder.
set -euo pipefail
cd "$(dirname "$0")/.."
B=baustein/tee_vp9
rm -rf "$B" && mkdir -p "$B"
for f in tee_vp9.h tee_vp9.c tv9_plat.h tv9_plat_ps3.c vp9_job.h vp9_pix_job.h; do
  { echo "/* TEE VP9 building block - made by tools/make_baustein.sh from ps3/source/$f; do not edit here: change the"
    echo "   project's file and run the script again. */"; cat ps3/source/$f; } > "$B/$f"
done
{ echo "/* TEE VP9 building block - made by tools/make_baustein.sh from ps3/cell/tv9_plat_cell.c; do not edit here: change the"
  echo "   project's file and run the script again. */"; cat ps3/cell/tv9_plat_cell.c; } > "$B/tv9_plat_cell.c"
# the RSX part (tvp9_config.rsx; an app that does not want it leaves these files out and does not define TV9_RSX)
python3 tools/make_rsx_programs.py --check || python3 tools/make_rsx_programs.py > /dev/null
for f in rsx_mc.c rsx_mc.h rsx_emit.h rsx_plat.h tv9_rsx_host.h tv9_rsx_programs.c tv9_rsx_programs.h; do
  { echo "/* TEE VP9 building block - made by tools/make_baustein.sh from ps3/source/$f; do not edit here: change the"
    echo "   project's file and run the script again. */"; cat ps3/source/$f; } > "$B/$f"
done
for f in vp9_rsxmc.c vp9_rsxmc.h vp9_dec.h vp9_tables.c vp9_tables.h; do
  { echo "/* TEE VP9 building block - made by tools/make_baustein.sh from common/$f; do not edit here: change the"
    echo "   project's file and run the script again. */"; cat common/$f; } > "$B/$f"
done
if LC_ALL=C grep -l -e '/Users/' -e '/private/' "$B"/*.c "$B"/*.h; then echo "ERROR: a path of this machine in a source file"; exit 1; fi
# the SPU programs without symbols and debug sections: those hold the build machine's paths (and 30 % of the bytes).
# What the kernel loads - the program's segments - must be the same bytes as in the programs that were tested
export PATH="${PS3DEV:-$HOME/ps3dev}/spu/bin:$PATH"
T=$(mktemp -d /tmp/tv9-baustein.XXXX)
for n in spu spu_pixel; do
  src=$n; [ $n = spu_pixel ] && src=spu_pixel_prod   # (3.82, M3.7) the block gets the pixel program's production variant
  cp ps3/data/$src.bin "$T/$n.elf"
  spu-strip --strip-all -o "$T/$n.stripped" "$T/$n.elf"
  # the note .note.spu_name (for debuggers) holds the ELF's path: the file's name alone goes there, the rest zeros
  python3 - "$T/$n.stripped" "tee-vp9-$n.elf" <<'PY'
import struct, sys
path, name = sys.argv[1], sys.argv[2].encode()
b = bytearray(open(path, 'rb').read())
i = b.find(b'SPUNAME\0')
if i >= 12:
    namesz, descsz = struct.unpack('>II', b[i - 12:i - 4])
    d = i + ((namesz + 3) & ~3)
    assert namesz == 8 and 0 < descsz < 4096 and d + descsz <= len(b) and len(name) < descsz
    b[d:d + descsz] = name + bytes(descsz - len(name))
    open(path, 'wb').write(b)
PY
  spu-objcopy -O binary "$T/$n.elf" "$T/$n.a"
  spu-objcopy -O binary "$T/$n.stripped" "$T/$n.b"
  cmp -s "$T/$n.a" "$T/$n.b" || { echo "ERROR: stripping changed the program $n"; exit 1; }
  if LC_ALL=C strings -a "$T/$n.stripped" | grep -q -i -e '/Users/' -e '/private/' -e '/home/'; then
    echo "ERROR: a path is left in $n"; exit 1
  fi
done
python3 - "$B/tv9_spu_images.c" "$T/spu.stripped" "$T/spu_pixel.stripped" <<'PY'
import hashlib, sys
out, ent, pix = sys.argv[1:4]
def arr(name, path):
    b = open(path, 'rb').read()
    assert b[:4] == b'\x7fELF', path
    rows = [','.join('0x%02x' % x for x in b[i:i + 24]) for i in range(0, len(b), 24)]
    return ('const unsigned char %s[%d] __attribute__((aligned(128))) = {\n\t' % (name, len(b)) + ',\n\t'.join(rows) + '\n};\n',
            '%s: %s, %d bytes, sha256 %s' % (name, path.split('/')[-1], len(b), hashlib.sha256(b).hexdigest()[:16]))
a, la = arr('tv9_spu_entropy', ent)
p, lp = arr('tv9_spu_pixel', pix)
open(out, 'w').write('/* TEE VP9: the SPU programs, made by tools/make_baustein.sh from the built programs - do not edit.\n   %s\n   %s\n*/\n\n%s\n%s' % (la, lp, a, p))
print(la); print(lp)
PY
rm -rf "$T"
# the SPU programs hold code taken from libvpx (its C reference functions, the parser follows its decoder): its
# licence and patent grant go along, as its licence asks of a redistribution in binary form
LIBVPX="${LIBVPX_SRC:-$HOME/Library/Caches/tee-vp9-libvpx/src}"
cp "$LIBVPX/LICENSE" "$B/libvpx.LICENSE"
cp "$LIBVPX/PATENTS" "$B/libvpx.PATENTS"
# rsx_emit.h's command functions are PSL1GHT's librsx functions cut down (MIT): its notice goes along
cp results/rsx-recherche/quellen/PSL1GHT/LICENSE "$B/PSL1GHT.LICENSE"
cat > "$B/tee_vp9.NOTICE" <<'TXT'
TEE VP9 building block

The two SPU programs in tv9_spu_images.c contain code from libvpx (the WebM project's VP9 library): its C
reference functions for the inverse transforms, intra prediction, convolution and loop filter, and tables; the
bitstream parser follows libvpx's decoder. libvpx is Copyright (c) 2010, The WebM Project authors, under the
licence in libvpx.LICENSE with the patent grant in libvpx.PATENTS. A program that ships this building block has
to reproduce that licence in its documentation or other materials.

The tables in vp9_tables.c and the structures in vp9_dec.h (the RSX part's rectangle builder needs them) follow
libvpx as well and fall under the same licence.

rsx_emit.h (the RSX part's command words) is derived from PSL1GHT's librsx (ppu/librsx/commands_impl.h and its
program accessors): Copyright (c) 2011 PSL1GHT Development Team, MIT licence, see PSL1GHT.LICENSE. Its copyright
notice and permission notice have to be included with copies of that file.

Everything else here is the TEE VP9 project's own. It has no licence file of its own yet.
TXT
( cd "$B" && shasum -a 256 *.c *.h > tee_vp9.sha256 )
grep -o 'TEE_VP9_VERSION "[^"]*"' "$B/tee_vp9.h"
ls -la "$B" | awk '{print $5, $9}' | tail -n +4
