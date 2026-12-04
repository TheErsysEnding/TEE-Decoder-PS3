#!/usr/bin/env bash
# TEE VP9 SPU Test: the references every own decoder is checked against - the MD5 of every shown picture (Y, U, V of
# the visible size, as ffmpeg's rawvideo yuv420p), by two independent decoders: ffmpeg's own VP9 decoder and libvpx.
# They must agree; their list goes to refs/<stream>.framemd5 (ffmpeg's framemd5 format).
# Usage: tools/make_refs.sh [stream dir]   (default ~/Library/Caches/tee-vp9-streams)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIR="${1:-$HOME/Library/Caches/tee-vp9-streams}"
mkdir -p "$ROOT/refs"
for f in "$DIR"/*.ivf; do
	n=$(basename "${f%.ivf}")
	a=$(ffmpeg -hide_banner -loglevel error -c:v vp9 -i "$f" -an -f framemd5 -pix_fmt yuv420p - | grep -v '^#')
	b=$(ffmpeg -hide_banner -loglevel error -c:v libvpx-vp9 -i "$f" -an -f framemd5 -pix_fmt yuv420p - | grep -v '^#')
	if [ "$(echo "$a" | awk -F, '{print $6}')" = "$(echo "$b" | awk -F, '{print $6}')" ]; then
		ffmpeg -hide_banner -loglevel error -c:v vp9 -i "$f" -an -f framemd5 -pix_fmt yuv420p "$ROOT/refs/$n.framemd5"
		echo "$n: $(echo "$a" | wc -l | tr -d ' ') pictures, ffmpeg's vp9 = libvpx"
	else
		echo "$n: ffmpeg's vp9 and libvpx DIFFER - no reference written" >&2
	fi
done
