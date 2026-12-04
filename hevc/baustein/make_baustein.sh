#!/bin/bash
# make_baustein.sh - the building block tee_hevc as a folder an app can take: hevc/baustein/tee_hevc/ - the decoder's
# PPU side (tee_hevc.c / .h, the platform thp_plat.h with its PSL1GHT implementation thp_plat_ps3.c, the sources and
# headers of hevc/common it needs), the two SPU programs as C arrays (thevc_spu_images.c: build/spu/spu_entropy.bin and
# spu_pixel.bin as hevc/ps3/build.sh built them last, stripped), the integration guide README.md (from
# hevc/baustein/README.md) and tee_hevc.sha256 (the SHA-256 of every file in the folder). Every source file gets a
# first line that says where it comes from: change the project's file and run this script again.
#   sh hevc/baustein/make_baustein.sh          (after sh hevc/ps3/build.sh)
# The check: node hevc/tools/analyze_module.mjs baustein (the folder builds alone with the PS3 toolchain, the checksums
# match).

if [ -z "${THEVC_BASH:-}" ]; then export THEVC_BASH=1; exec /bin/bash "$0" "$@"; fi
unset THEVC_BASH
set -euo pipefail

cd "$(dirname "$0")/.."
H=$(pwd)                                     # hevc/
B="$H/baustein/tee_hevc"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export PATH="$HOME/ps3dev/bin:$HOME/ps3dev/spu/bin:$HOME/ps3dev/ppu/bin:$PATH"

for b in "$H/ps3/build/spu/spu_entropy.bin" "$H/ps3/build/spu/spu_pixel.bin"; do
  [ -s "$b" ] || { echo "make_baustein.sh: no $b - run sh hevc/ps3/build.sh first" >&2; exit 1; }
done
rm -rf "$B"
mkdir -p "$B"

note() {   # the first line of a copied source
  echo "/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/$1; do not edit here: change the
   project's file and run the script again. */"
}
for f in tee_hevc.h tee_hevc.c thp_plat.h thp_plat_ps3.c; do
  { note "ps3/source/$f"; cat "$H/ps3/source/$f"; } > "$B/$f"
done
COMMON="hevc_bits hevc_ps hevc_sh hevc_sei hevc_dpb hevc_dec md5 hevc_avail hevc_cabac hevc_ctu hevc_mv hevc_bs hevc_recon
        hevc_intra hevc_tr hevc_inter hevc_dbk hevc_sao"
for n in $COMMON; do
  { note "common/$n.c"; cat "$H/common/$n.c"; } > "$B/$n.c"
done
for f in "$H"/common/*.h; do
  n=$(basename "$f")
  { note "common/$n"; cat "$f"; } > "$B/$n"
done

# the SPU programs: stripped (no symbols, no paths of this machine), their loaded segments unchanged
for n in spu_entropy spu_pixel; do
  spu-strip --strip-all -o "$T/$n.stripped" "$H/ps3/build/spu/$n.bin"
  # the note .note.spu_name (for debuggers) holds the ELF's path: the file's name alone goes there, the rest zeros
  # (as TEE VP9's tools/make_baustein.sh)
  python3 - "$T/$n.stripped" "tee-hevc-${n//_/-}.elf" <<'PY'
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
  spu-objcopy -O binary "$H/ps3/build/spu/$n.bin" "$T/$n.a"
  spu-objcopy -O binary "$T/$n.stripped" "$T/$n.b"
  cmp -s "$T/$n.a" "$T/$n.b" || { echo "make_baustein.sh: stripping changed the program $n" >&2; exit 1; }
  if LC_ALL=C strings -a "$T/$n.stripped" | grep -q -i -e '/Users/' -e '/private/' -e '/home/'; then
    echo "make_baustein.sh: the program $n still names a path of this machine" >&2; exit 1
  fi
done
python3 - "$B/thevc_spu_images.c" "$T/spu_entropy.stripped" "$T/spu_pixel.stripped" "$H/ps3/build/spu/spu_entropy.bin" \
  "$H/ps3/build/spu/spu_pixel.bin" <<'PY'
import hashlib, sys
out, se, sp, oe, op = sys.argv[1:6]
def arr(name, path):
    b = open(path, 'rb').read()
    body = ',\n'.join('\t' + ', '.join('0x%02x' % x for x in b[i:i + 16]) for i in range(0, len(b), 16))
    return ('const uint8_t %s[] __attribute__((aligned(128))) = {\n%s\n};\nconst uint32_t %s_size = %d;\n'
            % (name, body, name, len(b)), len(b), hashlib.sha256(b).hexdigest()[:16])
a, na, ha = arr('thevc_spu_entropy', se)
p, np_, hp = arr('thevc_spu_pixel', sp)
he = hashlib.sha256(open(oe, 'rb').read()).hexdigest()[:16]
hpo = hashlib.sha256(open(op, 'rb').read()).hexdigest()[:16]
open(out, 'w').write(
    '/* TEE HEVC building block: the SPU programs, made by hevc/baustein/make_baustein.sh from the built programs (do not\n'
    '   edit). ELF images (spu-strip --strip-all; their loaded segments are those of the tested programs):\n'
    '   spu_entropy: %d bytes, sha256 %s (built: %s)\n'
    '   spu_pixel:   %d bytes, sha256 %s (built: %s)\n'
    '   tee_hevc.c loads them with thp_program_add (an SPU ELF in main memory, 16-byte aligned). */\n'
    '#include <stdint.h>\n\n%s\n%s' % (na, ha, he, np_, hp, hpo, a, p))
PY
cp "$H/baustein/README.md" "$B/README.md"
( cd "$B" && shasum -a 256 $(ls | grep -v '^tee_hevc.sha256$' | sort) > tee_hevc.sha256 )
echo "baustein: $B ($(ls "$B" | wc -l | tr -d ' ') files, $(du -sk "$B" | cut -f1) KB)"
