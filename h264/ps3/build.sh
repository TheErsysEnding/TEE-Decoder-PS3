#!/usr/bin/env bash
# Builds tee-decoder.pkg (or another make target: ./build.sh clean).
# Toolchain: ~/ps3dev (GCC 13 PPU, GCC 9.5 SPU), the one TEE SPE Bench, TEE Pixel SPU Test and TEE PS3 Live
# run with on the console. The older GCC 7.2 toolchain on this Mac (Desktop/CLAUDE-CODE/PS3/ps3dev) is for
# the games built with it; mixing them up froze the console once.
# PSL1GHT's makefiles break on paths with spaces, and this project's folder has one: the sources are
# mirrored into ~/Library/Caches/tee-decoder-build (no spaces, kept between builds so make stays
# incremental), built there, and the package is copied back next to this script.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
WORK="$HOME/Library/Caches/tee-decoder-build"
export PS3DEV="$HOME/ps3dev"
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin:$PATH"
command -v ppu-gcc >/dev/null || { echo "ppu-gcc not found in $PS3DEV" >&2; exit 1; }
echo "ppu-gcc: $(ppu-gcc --version | head -1)"
echo "spu-gcc: $(spu-gcc --version | head -1)"
mkdir -p "$WORK"
rsync -a --delete "$ROOT/common/" "$WORK/common/"
rsync -a --delete --exclude 'build/' --exclude 'data/' --exclude '*.elf' --exclude '*.self' --exclude '*.pkg' \
	--exclude 'spu_*/build/' --exclude 'spu_*/build_*/' --exclude 'spu_*/*.elf' "$HERE/" "$WORK/ps3/"
cd "$WORK/ps3"
make "${@:-pkg}"
if [ "${1:-pkg}" = pkg ]; then
	cp "$WORK/ps3/tee-decoder.pkg" "$HERE/tee-decoder.pkg"
	for e in spu_cabac/tee-decoder-cabac spu_cabac/tee-decoder-cabac-v0 spu_cabac/tee-decoder-cabac-prof spu_pixel/tee-decoder-pixel; do
		spu-size "$WORK/ps3/$e.elf" | tail -1 | awk -v n="${e#*/}" '{ printf "%s: text %d, data %d, bss %d = %d of 262144 bytes of local store\n", n, $1, $2, $3, $4 }'
	done
	ls -l "$HERE/tee-decoder.pkg"
	shasum -a 256 "$HERE/tee-decoder.pkg"
fi
