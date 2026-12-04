#!/usr/bin/env bash
# Reads the newest TEE Decoder log (and snapshots, if any) from the PS3 into results/ (FTP LIST + RETR only).
# Usage: ps3/tools/fetch_log.sh <ps3-ip>
set -euo pipefail
IP=${1:?"usage: fetch_log.sh <ps3-ip>"}
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$ROOT/results"
R="ftp://$IP/dev_hdd0/tmp/teedecoder"
list=$(curl -s --max-time 15 --list-only "$R/" | tr -d '\r')
last=$(echo "$list" | grep -E '^decoder-[0-9]{8}-[0-9]{6}\.log$' | sort | tail -1)
[ -n "$last" ] || { echo "no log in $R"; exit 1; }
curl -s --max-time 120 -o "$ROOT/results/$last" "$R/$last"
echo "$ROOT/results/$last"
for s in $(echo "$list" | grep -E '^snapshot-.*\.ppm$' || true); do
	curl -s --max-time 120 -o "$ROOT/results/$s" "$R/$s" && echo "$ROOT/results/$s"
done
