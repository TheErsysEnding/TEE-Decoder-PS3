#!/usr/bin/env bash
# Packs the TEE Decoder project for another session or machine: TEE-Decoder-Baustein-<version>_<date>.zip in the
# project folder, one top folder with the sources, the module (baustein/), the guides, the references and the
# results' markdown (plus results/baustein/, the module's console run) - without build output, binaries, the old
# raw logs and the folders other projects left here.
# Usage: tools/make_zip.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
V=$(sed -n 's/^#define TEE_DECODER_VERSION *"\(.*\)"/\1/p' "$ROOT/baustein/source/tee_decoder/tee_decoder.h")
NAME="TEE-Decoder-Baustein-$V"
ZIP="$ROOT/${NAME}_$(date +%Y-%m-%d).zip"
STAGE="$HOME/Library/Caches/tee-decoder-build/zip-stage"
mkdir -p "$STAGE/$NAME"
rsync -a --delete --prune-empty-dirs \
	--exclude '/tee-vanced-build/' --exclude '/tee-ps3-live/' --exclude '/tee-spe-bench/' --exclude '/pr-fself.md' \
	--exclude '/TEE-Live-Plugin_*.zip' --exclude '/TEE-Decoder-Baustein-*.zip' \
	--exclude '/ps3/tee-decoder.pkg' --exclude '*.o' --exclude '*.elf' --exclude '*.self' --exclude 'build/' --exclude 'build_*/' \
	--exclude '/mac/pixel_tool' --exclude '/mac/stream_stats' --exclude '/mac/tdec_sim' --exclude '/mac/tdec_sim_baustein' \
	--exclude '/mac/spu_cabac_sim' --exclude '/mac/spu_cabac_sim_v0' --exclude '*.dSYM/' \
	--exclude '.DS_Store' --exclude '__pycache__/' \
	--include '/results/baustein/***' --include '/results/**/' --include '/results/**.md' --include '/results/*.txt' \
	--exclude '/results/**' \
	"$ROOT/" "$STAGE/$NAME/"
(cd "$STAGE" && zip -r -X -q -FS "$ZIP" "$NAME")      # -FS: an older archive of the same name follows the folder
echo "$ZIP"
echo "  $(unzip -l "$ZIP" | tail -1 | awk '{print $2}') files, $(du -h "$ZIP" | cut -f1)"
shasum -a 256 "$ZIP" | cut -c1-16
