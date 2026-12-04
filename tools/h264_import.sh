#!/bin/bash
# h264_import.sh [SRC] : the TEE Decoder (H.264) into h264/ from its master folder (default ~/Desktop/CLAUDE-CODE/
# TEE-Decoder PS3) - the same selection as the decoder's own tools/make_zip.sh: sources, the building block
# (baustein/), the guides, the references, the results' markdown and the block's console run; not the build output,
# binaries, raw logs, the ZIPs and the folders other projects left there. The SPU programs embedded in
# baustein/source/tee_decoder/td_spu_images.c get their linked path scrubbed (tools/scrub_spu_names.py: the bare file
# name, same length - as TEE Vanced ships the block), the console's address in the documents <PS3-IP>. h264/LICENSE (the decoder's LGPL-2.1-or-later) stays.
# h264/ is replaced otherwise (rsync --delete). Prints "H264 IMPORT OK <files>".
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${1:-$HOME/Desktop/CLAUDE-CODE/TEE-Decoder PS3}
[ -f "$SRC/baustein/source/tee_decoder/tee_decoder.h" ] || { echo "H264 IMPORT FAILED: $SRC is no TEE Decoder folder"; exit 1; }
mkdir -p "$ROOT/h264"
rsync -a --delete --prune-empty-dirs --filter 'P /LICENSE' \
	--exclude '/tee-vanced-build/' --exclude '/tee-ps3-live/' --exclude '/tee-spe-bench/' --exclude '/pr-fself.md' \
	--exclude '/b3.txt' --exclude '/o3.txt' --exclude '/TEE-Live-Plugin_*.zip' --exclude '/TEE-Decoder-Baustein-*.zip' \
	--exclude '/ps3/tee-decoder.pkg' --exclude '*.o' --exclude '*.elf' --exclude '*.self' --exclude '*.pkg' \
	--exclude 'build/' --exclude 'build_*/' \
	--exclude '/mac/pixel_tool' --exclude '/mac/stream_stats' --exclude '/mac/tdec_sim' --exclude '/mac/tdec_sim_baustein' \
	--exclude '/mac/spu_cabac_sim' --exclude '/mac/spu_cabac_sim_v0' --exclude '*.dSYM/' \
	--exclude '.DS_Store' --exclude '__pycache__/' \
	--include '/results/baustein/***' --include '/results/**/' --include '/results/**.md' --include '/results/*.txt' \
	--exclude '/results/**' \
	"$SRC/" "$ROOT/h264/"
# the console's address (the private repository's check refuses it in new files): <PS3-IP> in the copies
if [ -f ~/.tee-ps3-ip ]; then
	IP=$(tr -d ' \n' < ~/.tee-ps3-ip) perl -pi -e 'my $ip = quotemeta($ENV{IP}); s{(?<![0-9.])$ip(?![0-9])}{<PS3-IP>}g' \
		$(grep -rlF "$(tr -d ' \n' < ~/.tee-ps3-ip)" "$ROOT/h264" | tr '\n' ' ') /dev/null
fi
python3 -I "$ROOT/tools/scrub_spu_names.py" "$ROOT/h264/baustein/source/tee_decoder/td_spu_images.c" > /dev/null
[ -f "$ROOT/h264/LICENSE" ] || { echo "H264 IMPORT FAILED: h264/LICENSE missing"; exit 1; }
echo "H264 IMPORT OK $(find "$ROOT/h264" -type f | wc -l | tr -d ' ') files, $(du -sh "$ROOT/h264" | cut -f1)"
