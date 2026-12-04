#!/bin/bash
# build.sh - builds TEE HEVC SPU Test (title ID TEEHEVC01) from scratch: the SPU programs (every spu_<name>/), the
# app's ELF, the .self files, EBOOT.BIN (build/pkg/USRDIR) and the installable packages.
#   sh hevc/ps3/build.sh          everything anew (make clean, then make pkg)
#   sh hevc/ps3/build.sh fast     only what changed (make pkg)
#   sh hevc/ps3/build.sh clean    removes the build products
# Extra make variables pass through, e.g. "build.sh fast PPUOPT=-DSOMETHING".
# Products (all ignored by git): tee-hevc-spu-test.elf / .self / .fake.self / .pkg / .gnpdrm.pkg and
# build/pkg/USRDIR/EBOOT.BIN in hevc/ps3. Install the .pkg on the console by hand (never through webMAN's
# install.ps3); afterwards tools/ps3_cycle.sh --deploy replaces EBOOT.BIN alone.
# Toolchain: ~/ps3dev (GCC 13 PPU, GCC 9.5 SPU), the one TEE's apps run with on the console. The older GCC 7.2
# toolchain on this Mac (Desktop/CLAUDE-CODE/PS3/ps3dev) belongs to the games built with it: mixing the two froze
# the console once - this script refuses any other compiler.

# (the checks run it as "sh build.sh": go on under bash, once)
if [ -z "${THEVC_BASH:-}" ]; then export THEVC_BASH=1; exec /bin/bash "$0" "$@"; fi
unset THEVC_BASH
set -euo pipefail

cd "$(dirname "$0")"
here=$(pwd)
case "$here" in
  *' '*) echo "build.sh: the path must not contain spaces (PSL1GHT's make rules): $here" >&2; exit 1 ;;
esac

export PS3DEV="$HOME/ps3dev"
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"

# the compilers must be ~/ps3dev's: GCC 13 for the PPU, GCC 9 for the SPU
ppu=$(command -v ppu-gcc || true)
spu=$(command -v spu-gcc || true)
if [ "$ppu" != "$PS3DEV/ppu/bin/ppu-gcc" ] || [ "$spu" != "$PS3DEV/spu/bin/spu-gcc" ]; then
  echo "build.sh: ppu-gcc / spu-gcc are not those of $PS3DEV (found: ${ppu:-none}, ${spu:-none})" >&2; exit 1
fi
ppuv=$(ppu-gcc -dumpversion)
spuv=$(spu-gcc -dumpversion)
case "$ppuv" in 13.*) ;; *) echo "build.sh: ppu-gcc $ppuv, expected GCC 13 (~/ps3dev)" >&2; exit 1 ;; esac
case "$spuv" in 9.*) ;; *) echo "build.sh: spu-gcc $spuv, expected GCC 9 (~/ps3dev)" >&2; exit 1 ;; esac
echo "ppu-gcc $ppuv, spu-gcc $spuv ($PS3DEV)"

what=${1:-all}
[ $# -gt 0 ] && shift
case "$what" in
  all)   make clean; make pkg "$@" ;;
  fast)  make pkg "$@" ;;
  clean) make clean "$@"; exit 0 ;;
  *)     echo "usage: build.sh [all|fast|clean] [make variables]" >&2; exit 2 ;;
esac

# everything there, and the SPU programs fit their local store (256 KB, with room for the stack)
T=tee-hevc-spu-test
for f in "$T.elf" "$T.self" "$T.fake.self" "$T.pkg" "$T.gnpdrm.pkg" build/pkg/USRDIR/EBOOT.BIN build/pkg/PARAM.SFO \
         build/pkg/ICON0.PNG; do
  [ -s "$f" ] || { echo "build.sh: $f is missing" >&2; exit 1; }
done
for b in build/spu/*.bin; do
  [ -e "$b" ] || { echo "build.sh: no SPU program was built" >&2; exit 1; }
  ls=$(spu-size "$b" | awk 'NR == 2 { print $4 }')
  # 224 KB: 32 KB stay for the stack; spu_pixel 240 KB: hevc/tools/check_spu_pixel.mjs build bounds its stack
  # exactly (its deepest call chain, about 5 KB, and a reserve of 8 KB)
  lim=229376
  [ "$(basename "$b" .bin)" = spu_pixel ] && lim=245760
  if [ "$ls" -gt "$lim" ]; then
    echo "build.sh: $(basename "$b" .bin) needs $ls bytes of local store - more than $((lim / 1024)) KB" >&2; exit 1
  fi
  echo "SPU program $(basename "$b" .bin): $ls bytes of local store (text, data, bss)"
done
echo "EBOOT.BIN $(wc -c < build/pkg/USRDIR/EBOOT.BIN | tr -d ' ') bytes, sha256 $(shasum -a 256 build/pkg/USRDIR/EBOOT.BIN | cut -c1-16)"
echo "packages: $here/$T.pkg, $here/$T.gnpdrm.pkg"
