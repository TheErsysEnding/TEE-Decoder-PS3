#!/usr/bin/env bash
# Runs the TEE Decoder in RPCS3 with an own HOME (~/Library/Caches/tee-rpcs3-tests/decoder-home) and its own
# config (audio Null, exit with the process), so the user's RPCS3 settings stay untouched. The stream, the
# reference and a decoder.cfg go to /dev_hdd0/game/TEEDECOD1/USRDIR (RPCS3 empties /dev_hdd0/tmp at boot);
# the app's log ends up in dev_hdd0/tmp/teedecoder. RPCS3's times say nothing about the console.
# Usage: tools/rpcs3_run.sh <stream.264> <stream.dref> <decoder.cfg> [timeout_s [more streams / references ...]]
set -euo pipefail
STREAM=${1:?stream}; REF=${2:?reference}; CFG=${3:?config}; TIMEOUT=${4:-900}
MORE=("${@:5}")
H="$HOME/Library/Caches/tee-rpcs3-tests/decoder-home"
R="$H/Library/Application Support/rpcs3"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
SELF="$HOME/Library/Caches/tee-decoder-build/ps3/tee-decoder.self"
U="$R/dev_hdd0/game/TEEDECOD1/USRDIR"
if pgrep -f "MacOS/rpcs3.*decoder-home" >/dev/null; then echo "an RPCS3 with decoder-home is still running" >&2; exit 1; fi
mkdir -p "$U"
cp "$STREAM" "$U/$(basename "$STREAM")"
cp "$REF" "$U/$(basename "$REF")"
cp "$CFG" "$U/decoder.cfg"
for f in "${MORE[@]+"${MORE[@]}"}"; do cp "$f" "$U/$(basename "$f")"; done
touch "$U/AUTOQUIT"
rm -f "$H/Library/Caches/rpcs3/TTY.log"
HOME="$H" "$APP" --no-gui --config "$R/test-config.yml" "$SELF" > "$H/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID"
for ((t = 0; t < TIMEOUT; t += 5)); do
	if ! kill -0 $PID 2>/dev/null; then break; fi
	sleep 5
done
if kill -0 $PID 2>/dev/null; then echo "timeout: stopping RPCS3 pid $PID"; kill $PID; sleep 2; kill -9 $PID 2>/dev/null || true; fi
LOG=$(ls -t "$R/dev_hdd0/tmp/teedecoder/"decoder-*.log 2>/dev/null | head -1 || true)
echo "log: $LOG"
