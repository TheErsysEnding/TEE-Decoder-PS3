#!/usr/bin/env bash
# Puts the test on a PS3 over webMAN's FTP (writes only these paths):
#   ~/Library/Caches/tee-vp9-streams/*.ivf + refs/*.ref  ->  /dev_hdd0/tmp/teevp9/streams/   (the app reads them there)
#   the sound test's karts_aac128.aac, karts_opus160.opk + refs/*.aref  ->  the same folder (always, they are small)
#   ps3/tee-vp9-spu-test.pkg                               ->  /dev_hdd0/packages/TEE-VP9-SPU-Test.pkg
# Every file is read back and its sha256 compared. Installing and starting stay with TEE.
#   refs/*.framemd5 (ffmpeg's MD5 of every picture, the decode run checks against them)  ->  the same folder
#   limit.txt with the frame limit per stream (0: all), when --limit N is given
# Usage: ps3/tools/upload.sh <ps3-ip> [--no-streams] [--limit N]   (--no-streams: not the VP9 streams, they are there)
set -euo pipefail
IP=${1:?"usage: upload.sh <ps3-ip> [--no-streams] [--limit N]"}
NOSTREAMS=0
LIMIT=
shift
while [ $# -gt 0 ]; do
	case "$1" in
	--no-streams) NOSTREAMS=1 ;;
	--limit) LIMIT=$2; shift ;;
	esac
	shift
done
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
STREAMS="$HOME/Library/Caches/tee-vp9-streams"
PKG="$ROOT/ps3/tee-vp9-spu-test.pkg"
R="ftp://$IP"
put() {   # put <local> <remote path>; a failed transfer is tried once more (webMAN drops one now and then)
	local f=$1 dst=$2 want got try
	want=$(shasum -a 256 "$f" | cut -d' ' -f1)
	for try in 1 2; do
		got=
		if curl -s --show-error --max-time 900 --ftp-create-dirs -T "$f" "$R$dst"; then
			got=$(curl -s --show-error --max-time 900 "$R$dst" | shasum -a 256 | cut -d' ' -f1) || got=
		fi
		[ "$want" = "$got" ] && { echo "ok   $dst (${want:0:12})"; return 0; }
		echo "retry $dst (read back ${got:-nothing})"
	done
	echo "BAD  $dst: read back ${got:-nothing}, expected $want"
	exit 1
}
if [ "$NOSTREAMS" = 0 ]; then
	for f in "$STREAMS"/*.ivf; do
		n=$(basename "$f" .ivf)
		put "$f" "/dev_hdd0/tmp/teevp9/streams/$n.ivf"
		put "$ROOT/refs/$n.ref" "/dev_hdd0/tmp/teevp9/streams/$n.ref"
	done
fi
for n in karts_aac128.aac karts_opus160.opk; do
	put "$STREAMS/$n" "/dev_hdd0/tmp/teevp9/streams/$n"
	put "$ROOT/refs/${n%.*}.aref" "/dev_hdd0/tmp/teevp9/streams/${n%.*}.aref"
done
for f in "$ROOT"/refs/*.framemd5; do
	put "$f" "/dev_hdd0/tmp/teevp9/streams/$(basename "$f")"
done
if [ -n "$LIMIT" ]; then
	T=$(mktemp)
	echo "$LIMIT" > "$T"
	put "$T" "/dev_hdd0/tmp/teevp9/streams/limit.txt"
	rm -f "$T"
fi
put "$PKG" "/dev_hdd0/packages/TEE-VP9-SPU-Test.pkg"
