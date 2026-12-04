#!/usr/bin/env bash
# Puts the TEE Decoder on a PS3 over webMAN's FTP (writes only these paths):
#   the stream, its reference (.dref) and decoder.cfg  ->  /dev_hdd0/tmp/teedecoder/
#   tee-decoder.pkg                                     ->  /dev_hdd0/packages/<name>.pkg
# Every file is read back and its sha256 compared. Installing and starting stay with TEE (never through
# webMAN's /install.ps3: it froze the console twice).
# Usage: ps3/tools/upload.sh <ps3-ip> <stream.264> <stream.dref> <decoder.cfg> [--no-stream] [--pkg-name name]
#        [--extra <file>]...   (more streams / references for a config with several streams, also to teedecoder/)
set -euo pipefail
IP=${1:?"usage: upload.sh <ps3-ip> <stream.264> <stream.dref> <decoder.cfg> [--no-stream] [--pkg-name name]"}
STREAM=${2:?stream}; REF=${3:?reference}; CFG=${4:?config}
shift 4
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PKG="$ROOT/ps3/tee-decoder.pkg"
NAME=TEE-Decoder-Test
WITH_STREAM=1
EXTRA=()
while [ $# -gt 0 ]; do
	case "$1" in
	--no-stream) WITH_STREAM=0 ;;
	--pkg-name) NAME=$2; shift ;;
	--extra) EXTRA+=("$2"); shift ;;
	*) echo "unknown option $1" >&2; exit 2 ;;
	esac
	shift
done
R="ftp://$IP"
D=/dev_hdd0/tmp/teedecoder
put() {   # put <local> <remote path>
	local f=$1 dst=$2 want got
	curl -s --show-error --max-time 900 --ftp-create-dirs -T "$f" "$R$dst"
	want=$(shasum -a 256 "$f" | cut -d' ' -f1)
	got=$(curl -s --max-time 900 "$R$dst" | shasum -a 256 | cut -d' ' -f1)
	if [ "$want" = "$got" ]; then echo "ok   $dst (${want:0:12})"; else echo "BAD  $dst: read back $got, expected $want"; exit 1; fi
}
if [ "$WITH_STREAM" = 1 ]; then
	put "$STREAM" "$D/$(basename "$STREAM")"
fi
put "$REF" "$D/$(basename "$REF")"
put "$CFG" "$D/decoder.cfg"
for f in "${EXTRA[@]+"${EXTRA[@]}"}"; do put "$f" "$D/$(basename "$f")"; done
put "$PKG" "/dev_hdd0/packages/$NAME.pkg"
