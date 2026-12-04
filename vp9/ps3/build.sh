#!/usr/bin/env bash
# Builds tee-vp9-spu-test.pkg (or another make target: ./build.sh clean).
# Toolchain: ~/ps3dev (GCC 13 PPU, GCC 9.5 SPU), the one TEE SPE Bench and TEE PS3 Live run with on
# the console. The older GCC 7.2 toolchain on this Mac (Desktop/CLAUDE-CODE/PS3/ps3dev) is for the games
# built with it; mixing them up froze the console once. The path must not contain spaces.
set -euo pipefail
cd "$(dirname "$0")"
export PS3DEV="$HOME/ps3dev"
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"
command -v ppu-gcc >/dev/null || { echo "ppu-gcc not found in $PS3DEV" >&2; exit 1; }
echo "ppu-gcc: $(ppu-gcc --version | head -1)"
echo "spu-gcc: $(spu-gcc --version | head -1)"
# the entropy SPU is built from common/vp9_parse_pb.c (vp9_parse.c with measured branch probabilities): it must have been
# made from the vp9_parse.c that is there now
want=$(shasum -a 256 ../common/vp9_parse.c | cut -c1-64)
have=$(head -1 ../common/vp9_parse_pb.c | sed -E 's/.*sha256 ([0-9a-f]{64}).*/\1/')
if [ "$want" != "$have" ]; then
  echo "common/vp9_parse_pb.c was made from another vp9_parse.c - run tools/pb_profile.sh first" >&2; exit 1
fi
want=$(shasum -a 256 spu_pixel/source/main.c | cut -c1-64)
have=$(head -1 spu_pixel/source/main_pb.inc | sed -E 's/.*sha256 ([0-9a-f]{64}).*/\1/')
if [ "$want" != "$have" ]; then
  echo "spu_pixel/source/main_pb.inc was made from another main.c - run tools/pb_profile_pixel.sh first" >&2; exit 1
fi
touch spu/source/main.c spu_pixel/source/main.c    # (they include the generated copies: make does not see that)
# the RSX programs as C arrays (source/tv9_rsx_programs.c) must be data/*.vpo / *.fpo's bytes
python3 ../tools/make_rsx_programs.py --check || python3 ../tools/make_rsx_programs.py
make "${@:-pkg}"
# The building block inside the test app (tee_vp9.c, the MODUL tests) loads the SPU programs from source/tv9_spu_images.c,
# a packed copy made by tools/make_baustein.sh - not the programs make has just built. After a change to an SPU program
# the copy is stale: pack again and link once more (the SPU programs are not built again: nothing touched them).
case "${1:-pkg}" in clean*) exit 0;; esac
if ! bash ../tools/check_spu_images.sh > /dev/null 2>&1; then
  echo "the SPU programs changed: packing them again for the building block (tools/make_baustein.sh), linking once more"
  bash ../tools/make_baustein.sh > /dev/null
  cp ../baustein/tee_vp9/tv9_spu_images.c source/tv9_spu_images.c
  make "${@:-pkg}"
  bash ../tools/check_spu_images.sh
fi
