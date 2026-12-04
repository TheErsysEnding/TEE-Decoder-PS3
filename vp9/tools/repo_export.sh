#!/bin/bash
# repo_export.sh SRC DST : copies the sources and docs of a TEE VP9 tree (the project or one of the night's clones in
# results/fps-umsetzung/baum/<ver>) into DST/vp9 for the TEE-PS3-Codecs repository - code, Makefiles, scripts, the
# building block and its docs, the references of the synthetic clips. Left out: build products, packages, old version
# snapshots, test videos and their copies, the results folder (logs, work dirs) and .unlazy (the skill keeps it
# untracked). DST/vp9 is replaced as a whole (rsync --delete), nothing outside it is touched.
set -euo pipefail
SRC=${1:?source tree}; DST=${2:?repository folder}
[ -d "$SRC/ps3/source" ] || { echo "EXPORT FEHLER: $SRC ist kein TEE-VP9-Baum"; exit 1; }
[ -d "$DST/.git" ] || { echo "EXPORT FEHLER: $DST ist kein git-Arbeitsordner"; exit 1; }
mkdir -p "$DST/vp9"
rsync -a --delete \
  --exclude '.DS_Store' --exclude '*.o' --exclude '*.d' --exclude '*.elf' --exclude '*.self' --exclude '*.pkg' \
  --exclude '*.zip' --exclude '*.dSYM' --exclude '*.map' --exclude '*.stripped' --exclude 'build/' --exclude 'build-prod/' \
  --exclude 'versions/' --exclude 'fat_kopie/' --exclude 'ps3/data/*.bin' --exclude '*.ivf' --exclude '*.ivs' \
  --exclude '*.webm' --exclude '*.yuv' --exclude '*.mp4' --exclude '*.mkv' --exclude '*.aac' --exclude '*.opk*' \
  --exclude '__pycache__/' --exclude '*.pyc' \
  --exclude 'mac/spu_sim' --exclude 'mac/spu_pixel_sim' --exclude 'mac/vp9dec' --exclude 'mac/vp9parse' \
  --exclude 'mac/test_chroma_plan' --exclude 'ps3/source/spu_bin.h' --exclude 'ps3/source/spu_pixel_bin.h' \
  --include '/ps3/***' --include '/common/***' --include '/mac/***' --include '/tools/***' --include '/baustein/***' \
  --include '/refs/***' --include '/opus/***' --include '/README.md' --include '/START-HERE.md' --exclude '*' \
  "$SRC/" "$DST/vp9/"
echo "EXPORT OK $(find "$DST/vp9" -type f | wc -l | tr -d ' ') Dateien, $(du -sh "$DST/vp9" | cut -f1)"
