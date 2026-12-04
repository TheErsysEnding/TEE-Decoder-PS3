#!/usr/bin/env bash
# The CABAC SPU program as spu-gcc assembly, for tools/spu_loops.py: tools/spu_asm.sh out.s [-DCABAC_V0]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${1:?out.s}; shift
export PATH="$HOME/ps3dev/spu/bin:$PATH"
spu-gcc -O2 -Wall -std=gnu99 -mdual-nops -fmodulo-sched -ffunction-sections -fdata-sections \
	-I"$ROOT/ps3/source" -I"$ROOT/common" -I"$HOME/ps3dev/spu/include" "$@" -S "$ROOT/ps3/spu_cabac/source/main.c" -o "$OUT"
