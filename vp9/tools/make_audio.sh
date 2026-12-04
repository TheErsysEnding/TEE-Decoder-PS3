#!/usr/bin/env bash
# The sound test's input: the audio of TEE-Karts intro v2 (TEE's own game, 53 s, AAC 48 kHz stereo) as YouTube serves
# audio, made with ffmpeg:
#   karts_aac128.aac   AAC-LC 128 kbit/s 44.1 kHz stereo, ADTS (like itag 140, which TEE Vanced plays)
#   karts_opus160.opk  Opus 160 kbit/s 48 kHz stereo (like itag 251), the Ogg packets in a plain packet file
# and per file a reference refs/<name>.aref from ffmpeg's own decoder: samples per channel and the sum of squares
# (the PS3 compares its decode with it; float decoders differ only in the last bits).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$HOME/Library/Caches/tee-vp9-streams"
KARTS=${KARTS:?the path of the TEE Karts intro video (1080p60) - not part of this repository}
mkdir -p "$OUT/work" "$ROOT/refs"
ffmpeg -v error -y -i "$KARTS" -vn -ar 44100 -ac 2 -c:a aac -b:a 128k -f adts "$OUT/karts_aac128.aac"
ffmpeg -v error -y -i "$KARTS" -vn -ar 48000 -ac 2 -c:a libopus -b:a 160k "$OUT/work/karts_opus160.ogg"
python3 -I "$ROOT/tools/ogg_to_opk.py" "$OUT/work/karts_opus160.ogg" "$OUT/karts_opus160.opk"
for f in karts_aac128.aac work/karts_opus160.ogg; do
	n=$(basename "$f"); n=${n%.*}
	ffmpeg -v error -i "$OUT/$f" -f f32le -ac 2 - | python3 -I -c '
import sys, struct, array
a = array.array("f"); a.frombytes(sys.stdin.buffer.read())
if sys.byteorder != "little": a.byteswap()
print("%d %.6f" % (len(a) // 2, sum(x * x for x in a)))' > "$ROOT/refs/$n.aref"
	echo "$n: $(cat "$ROOT/refs/$n.aref")"
done
ls -la "$OUT"/karts_aac128.aac "$OUT"/karts_opus160.opk
