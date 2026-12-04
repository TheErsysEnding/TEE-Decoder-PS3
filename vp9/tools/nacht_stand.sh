#!/bin/bash
# nacht_stand.sh KETTE [BLATT] : snapshot of one chain's files from the live tree (taken when no agent of that chain is
# working, i.e. right after the driver accepted the chain's last leaf). nacht_bau.sh builds from these snapshots, so
# agents of other chains may keep editing while the driver builds and runs the console. Without build products.
set -euo pipefail
P=$(cd "$(dirname "$0")/.." && pwd); S="$P/results/fps-umsetzung/stand"; mkdir -p "$S"
case "${1:?kette}" in
  entropie) paths=(ps3/spu common/vp9_parse.c common/vp9_parse_pb.c) ;;
  pixel)    paths=(ps3/spu_pixel common/vp9_refdsp.c) ;;
  ablauf)   paths=(ps3/source/tee_vp9.c ps3/source/tee_vp9.h ps3/source/rsx_mc.c ps3/source/rsx_mc.h) ;;
  *) echo "kette: entropie | pixel | ablauf"; exit 1 ;;
esac
cd "$P"
tar -cf "$S/kette-$1.tar.neu" --exclude='*.o' --exclude='*.elf' --exclude='*.self' --exclude='*.d' --exclude='*.map' \
    --exclude='*.stripped' --exclude='build' "${paths[@]}"
mv "$S/kette-$1.tar.neu" "$S/kette-$1.tar"
[[ -n "${2:-}" ]] && cp "$S/kette-$1.tar" "$S/$2.tar"
echo "STAND $1 ${2:-} $(tar -tf "$S/kette-$1.tar" | wc -l | tr -d ' ') Dateien, sha256 $(shasum -a 256 "$S/kette-$1.tar" | cut -c1-16)"
