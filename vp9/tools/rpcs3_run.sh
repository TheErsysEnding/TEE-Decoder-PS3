#!/usr/bin/env bash
# Runs the VP9 test in RPCS3 with an own HOME (~/Library/Caches/tee-rpcs3-tests/vp9-home, cloned once from the CABAC
# test's) and its own config, so the user's RPCS3 settings stay untouched. Streams and references go to
# /dev_hdd0/game/TEEVP9SP1/USRDIR/streams (RPCS3 empties /dev_hdd0/tmp at boot) with AUTOQUIT and LIMIT<frames>;
# the app's log ends up in dev_hdd0/tmp/teevp9. RPCS3's times say nothing about the console: this only checks that
# the app and the SPU program run and that every frame's records match the Mac's.
# Usage: tools/rpcs3_run.sh <frames per stream> <stream.ivf> [more streams ...]
set -euo pipefail
LIMIT=${1:?frames}; shift
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
H="$HOME/Library/Caches/tee-rpcs3-tests/vp9-home"
R="$H/Library/Application Support/rpcs3"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
SELF="$ROOT/ps3/tee-vp9-spu-test.self"
U="$R/dev_hdd0/game/TEEVP9SP1/USRDIR/streams"
if pgrep -f "MacOS/rpcs3.*vp9-home" >/dev/null; then echo "an RPCS3 with vp9-home is still running" >&2; exit 1; fi
if [ ! -d "$H" ]; then cp -cR "$HOME/Library/Caches/tee-rpcs3-tests/cabac-test-home" "$H"; fi
mkdir -p "$U"
for s in "$@"; do
	n=$(basename "$s" .ivf)
	cp -c "$s" "$U/$n.ivf"
	cp "$ROOT/refs/$n.ref" "$U/$n.ref"
	[ -f "$ROOT/refs/$n.framemd5" ] && cp "$ROOT/refs/$n.framemd5" "$U/$n.framemd5"   # (2026-11-26: the check run needs it)
done
touch "$U/AUTOQUIT" "$U/LIMIT$LIMIT"
HOME="$H" "$APP" --no-gui --config "$R/test-config.yml" "$SELF" > "$H/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID"
T0=$(date +%s)
for ((t = 0; t < 1500; t += 5)); do
	if ! kill -0 $PID 2>/dev/null; then break; fi
	# (2026-11-26) RPCS3 often hangs in its teardown after the app ended (and leaves an error dialog): once the
	# newest log of this run has its RUN END, give it 10 s and stop it
	N=$(ls -t "$R/dev_hdd0/tmp/teevp9/"vp9-*.log 2>/dev/null | head -1 || true)
	if [ -n "$N" ] && [ $(stat -f %m "$N") -ge $T0 ] && grep -q "TEEVP9 RUN END" "$N"; then sleep 10; pkill -P $PID 2>/dev/null || true; kill $PID 2>/dev/null || true; sleep 2; kill -9 $PID 2>/dev/null || true; break; fi
	sleep 5
done
if kill -0 $PID 2>/dev/null; then echo "timeout: stopping RPCS3 pid $PID"; kill $PID; sleep 2; kill -9 $PID 2>/dev/null || true; fi
LOG=$(ls -t "$R/dev_hdd0/tmp/teevp9/"vp9-*.log 2>/dev/null | head -1 || true)
echo "log: $LOG"
