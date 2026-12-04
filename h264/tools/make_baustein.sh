#!/usr/bin/env bash
# Assembles the TEE Decoder building block from this project's sources into baustein/source/tee_decoder/ - the
# folder baustein/install.sh copies into an app (see TEE-DECODER-INTEGRATION.md):
#   - the PPU sources under names of their own (td_*.c / td_*.h, their #includes rewritten), so that no file
#     of the app's own is overwritten in PSL1GHT's flat build/ folder
#   - td_names.h, included first by every one of them: every global symbol but the interface (tdec_*) gets the
#     prefix tdec__ (made from ppu-nm's list, so a new function is never forgotten), so none clashes with one
#     of the app's (a plat_init, a dpb_init ...)
#   - td_spu_images.c: the SPU programs as built and measured here (spu-gcc 9.5), as C arrays - the app needs no
#     SPU toolchain and gets exactly the measured code
# Then it compiles the folder on its own with ppu-gcc -Wall and checks that only tdec_* symbols are left global.
# Run ps3/build.sh first (the SPU programs and td_spu_images.c come from its build).
# Usage: tools/make_baustein.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$HOME/Library/Caches/tee-decoder-build"
STAGE="$WORK/baustein-stage"
OBJ="$WORK/baustein-obj"
OUT="$ROOT/baustein/source/tee_decoder"
export PS3DEV="$HOME/ps3dev"
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PATH"
IMAGES="$WORK/ps3/data/td_spu_images.c"
[ -f "$IMAGES" ] || { echo "no $IMAGES - run ps3/build.sh first" >&2; exit 1; }
for f in "$ROOT"/ps3/spu_cabac/source/*.c "$ROOT"/ps3/spu_pixel/source/*.c "$ROOT/common/cabac_slice.c" "$ROOT/common/recon.c"; do
	if [ "$f" -nt "$IMAGES" ]; then echo "$f is newer than the built SPU programs - run ps3/build.sh first" >&2; exit 1; fi
done
mkdir -p "$STAGE" "$OBJ" "$OUT"
find "$STAGE" "$OBJ" -maxdepth 1 -type f -delete

# source -> name in the building block
MAP=(
	"ps3/source/tee_decoder.h:tee_decoder.h"
	"ps3/source/tee_decoder.c:tee_decoder.c"
	"ps3/source/decoder.h:td_core.h"
	"ps3/source/decoder.c:td_core.c"
	"ps3/source/plat.h:td_plat.h"
	"ps3/source/plat_ps3.c:td_plat_ps3.c"
	"ps3/source/plat_cell.c:td_plat_cell.c"
	"ps3/source/cabac_job.h:td_cabac_job.h"
	"ps3/source/pixel_job.h:td_pixel_job.h"
	"common/cabac_slice.h:td_cabac_slice.h"
	"common/dpb.h:td_dpb.h"
	"common/dpb.c:td_dpb.c"
	"common/h264_hdr.h:td_h264_hdr.h"
	"common/h264_hdr.c:td_h264_hdr.c"
	"common/recon.h:td_recon.h"
	"common/pichash.h:td_pichash.h"
)
SED=()
for m in "${MAP[@]}"; do
	src=${m%%:*}; dst=${m##*:}; base=$(basename "$src")
	SED+=(-e "s|#include \"$base\"|#include \"$dst\"|")
done
for m in "${MAP[@]}"; do
	src=${m%%:*}; dst=${m##*:}
	{
		echo "/* TEE Decoder building block - made by tools/make_baustein.sh from $src; do not edit here: change the"
		echo "   project's file and run the script again. */"
		sed "${SED[@]}" "$ROOT/$src"
	} > "$STAGE/$dst"
done
cp "$IMAGES" "$STAGE/td_spu_images.c"

# every .c includes td_names.h first (an empty one for the first compile)
for c in "$STAGE"/*.c; do
	{ head -2 "$c"; echo '#include "td_names.h"'; tail -n +3 "$c"; } > "$c.tmp" && mv "$c.tmp" "$c"
done
: > "$STAGE/td_names.h"
CFLAGS=(-O2 -Wall -std=gnu99 -mcpu=cell -I"$STAGE" -I"$PSL1GHT/ppu/include")
compile() {   # PSL1GHT: every file but the Cell SDK's platform (td_plat_cell.c has the same symbols as td_plat_ps3.c)
	local c
	for c in "$STAGE"/*.c; do
		[ "$(basename "$c")" = td_plat_cell.c ] && continue
		ppu-gcc "${CFLAGS[@]}" -c "$c" -o "$OBJ/$(basename "${c%.c}").o"
	done
}
compile
# the global symbols the folder defines, but the interface
SYMS=$(ppu-nm -g --defined-only "$OBJ"/*.o | awk 'NF == 3 { print $3 }' | grep -v '^tdec_' | grep -v '^\.' | sort -u)
{
	echo "/* TEE Decoder building block - made by tools/make_baustein.sh: the building block's own global symbols get"
	echo "   the prefix tdec__, so that none of them clashes with one of the app's. Included first by every .c here. */"
	echo "#ifndef TD_NAMES_H"
	echo "#define TD_NAMES_H"
	for s in $SYMS; do echo "#define $s tdec__$s"; done
	echo "#endif"
} > "$STAGE/td_names.h"
find "$OBJ" -maxdepth 1 -type f -delete
compile 2>&1 | tee "$WORK/baustein-compile.log"
if grep -q "warning" "$WORK/baustein-compile.log"; then echo "warnings - see above" >&2; exit 1; fi
LEFT=$(ppu-nm -g --defined-only "$OBJ"/*.o | awk 'NF == 3 { print $3 }' | grep -v '^\.' | grep -v '^tdec_' | sort -u || true)
if [ -n "$LEFT" ]; then echo "global symbols without the prefix: $LEFT" >&2; exit 1; fi
API=$(ppu-nm -g --defined-only "$OBJ"/*.o | awk 'NF == 3 { print $3 }' | grep -v '^\.' | grep '^tdec_[a-z]' | grep -v '^tdec_spu_' | sort -u | tr '\n' ' ')
rsync -a --delete --checksum "$STAGE/" "$OUT/"
mkdir -p "$ROOT/baustein/rsx"
cp "$ROOT/ps3/shaders/yuv_fp.asm" "$ROOT/ps3/shaders/quad_vp.asm" "$ROOT/baustein/rsx/"
VERSION=$(sed -n 's/^#define TEE_DECODER_VERSION *"\(.*\)"/\1/p' "$OUT/tee_decoder.h")
echo "TEE Decoder building block $VERSION -> $OUT"
echo "  $(ls "$OUT" | wc -l | tr -d ' ') files, $(grep -c '^#define' "$OUT/td_names.h" | tr -d ' ') internal symbols prefixed with tdec__"
echo "  interface: $API"
echo "  compiled on its own with ppu-gcc -Wall: no warnings; global symbols: tdec_* only"
