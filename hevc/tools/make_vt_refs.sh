#!/bin/bash
# make_vt_refs.sh : a second, independent reference for every test stream: Apple's VideoToolbox HEVC decoder
# (ffmpeg -hwaccel videotoolbox) writes <name>.vt.framemd5 next to ffmpeg's <name>.framemd5. check_mac.mjs uses
# it only where ffmpeg and VideoToolbox disagree (then the encoder's MD5 SEI decides; plan revision 3).
set -euo pipefail
OUT=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams}
cd "$OUT"
for f in $(awk -F '\t' '{print $1}' streams.tsv); do
  [[ -s "$f.vt.framemd5" ]] && continue
  ffmpeg -hide_banner -loglevel error -nostdin -hwaccel videotoolbox -i "$f.hevc" -f framemd5 -pix_fmt yuv420p "$f.vt.tmp"
  mv "$f.vt.tmp" "$f.vt.framemd5"
  a=$(grep -v '^#' "$f.framemd5" | awk -F, '{print $6}' | tr -d ' ' | md5 -q)
  b=$(grep -v '^#' "$f.vt.framemd5" | awk -F, '{print $6}' | tr -d ' ' | md5 -q)
  [[ "$a" == "$b" ]] && echo "vt $f: same as ffmpeg" || echo "vt $f: DIFFERS from ffmpeg"
done
echo "VT REFS DONE"
