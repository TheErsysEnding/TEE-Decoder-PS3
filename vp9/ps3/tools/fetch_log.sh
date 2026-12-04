#!/usr/bin/env bash
# Reads the newest test log from the PS3 (FTP LIST + RETR only) into results/.
# Usage: ps3/tools/fetch_log.sh <ps3-ip>
set -euo pipefail
IP=${1:?"usage: fetch_log.sh <ps3-ip>"}
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$ROOT/results"
R="ftp://$IP/dev_hdd0/tmp/teevp9"
# the newest by the listing's date and time (the console's clock may jump, the names then sort wrong)
last=$(curl -s --max-time 15 "$R/" | tr -d '\r' | awk '$NF ~ /^vp9-[0-9]{8}-[0-9]{6}\.log$/ {
	m = index("JanFebMarAprMayJunJulAugSepOctNovDec", $6); printf "%02d %02d %s %s\n", (m + 2) / 3, $7, $8, $NF }' | sort | tail -1 | awk '{print $4}')
[ -n "$last" ] || { echo "no log in $R"; exit 1; }
curl -s --max-time 120 -o "$ROOT/results/$last" "$R/$last"
echo "$ROOT/results/$last"
