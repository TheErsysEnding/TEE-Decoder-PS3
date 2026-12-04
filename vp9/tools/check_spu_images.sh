#!/bin/bash
# check_spu_images.sh [images.c] : whether the SPU programs packed as C arrays for the building block (default
# ps3/source/tv9_spu_images.c, the copy the test app links) are the programs ps3/build.sh built last (ps3/data/spu.bin,
# spu_pixel.bin): what the kernel loads of each - the program's segments - must be the same bytes. Exit 0: the same.
# The arrays are a copy made by tools/make_baustein.sh; after a change to an SPU program they are stale until that
# script ran again and the test app was linked once more - 3.67 nearly measured the old entropy program through the
# building block that way. ps3/build.sh calls this and repairs it.
set -euo pipefail
cd "$(dirname "$0")/.."
C="${1:-ps3/source/tv9_spu_images.c}"
export PATH="${PS3DEV:-$HOME/ps3dev}/spu/bin:$PATH"
T=$(mktemp -d /tmp/tv9-check.XXXX)
trap 'rm -rf "$T"' EXIT
python3 - "$C" "$T" <<'PY'
import re, sys
src, out = sys.argv[1:3]
text = open(src).read()
for name, file in (('tv9_spu_entropy', 'spu'), ('tv9_spu_pixel', 'spu_pixel')):
    m = re.search(r'const unsigned char %s\[(\d+)\][^=]*=\s*\{(.*?)\};' % name, text, re.S)
    if not m:
        sys.exit('no array %s in %s' % (name, src))
    b = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', m.group(2)))
    if len(b) != int(m.group(1)):
        sys.exit('%s: %d bytes, the array says %s' % (name, len(b), m.group(1)))
    open('%s/%s.packed' % (out, file), 'wb').write(b)
PY
rc=0
for n in spu spu_pixel; do
  src=$n; [ $n = spu_pixel ] && src=spu_pixel_prod   # (3.82, M3.7) the block packs the production variant
  spu-objcopy -O binary "ps3/data/$src.bin" "$T/$n.a"
  spu-objcopy -O binary "$T/$n.packed" "$T/$n.b"
  if cmp -s "$T/$n.a" "$T/$n.b"; then echo "$n: the packed program is the built one"; else echo "$n: the packed program is NOT the built one"; rc=1; fi
done
exit $rc
