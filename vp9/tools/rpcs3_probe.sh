#!/usr/bin/env bash
# Runs the RSX probe (rsx-probe/tee-rsx-probe.self) in RPCS3 with the VP9 test's own HOME and a copy of its config
# that writes render targets back to emulated memory (probe-config.yml). RPCS3 renders with the Mac's GPU: this finds
# mistakes in the probe (crashes, hangs, wrong command streams), it says nothing about the RSX's rounding or speed.
# Waits for the log's "TEEVP9 RUN END" line (at most 300 s), then stops RPCS3 and prints the log.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
H="$HOME/Library/Caches/tee-rpcs3-tests/vp9-home"
R="$H/Library/Application Support/rpcs3"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
D="${1:-rsx-probe}"                      # the probe's folder: rsx-probe (default) or rsx-probe4
SELF=$(ls "$ROOT/$D"/tee-rsx-probe*.self | grep -v fake | head -1)
LD="$R/dev_hdd0/tmp/teevp9"
# (any RPCS3: TEE may be using it for something else - then no second one is started)
if pgrep -f "MacOS/rpcs3" >/dev/null; then echo "an RPCS3 is running already - not starting another one" >&2; exit 1; fi
before=$(ls -t "$LD"/vp9-*.log 2>/dev/null | head -1 || true)
HOME="$H" "$APP" --no-gui --config "$R/probe-config.yml" "$SELF" > "$H/rpcs3-probe-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID"
LOG=''
for ((t = 0; t < 300; t += 3)); do
	sleep 3
	n=$(ls -t "$LD"/vp9-*.log 2>/dev/null | head -1 || true)
	if [[ -n "$n" && "$n" != "$before" ]]; then LOG=$n; fi
	if [[ -n "$LOG" ]] && grep -q 'TEEVP9 RUN END' "$LOG"; then echo "run end after ${t} s"; break; fi
	if ! kill -0 $PID 2>/dev/null; then echo "RPCS3 ended after ${t} s"; break; fi
done
sleep 2
if kill -0 $PID 2>/dev/null; then kill $PID; sleep 2; kill -9 $PID 2>/dev/null || true; fi
echo "log: ${LOG:-none}"
[[ -n "$LOG" ]] && cat "$LOG"
grep -E -i 'error|fatal|exception' "$H/rpcs3-probe-stdout.txt" | head -20
