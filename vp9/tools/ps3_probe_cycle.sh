#!/bin/bash
# ps3_probe_cycle.sh : runs the RSX probe (rsx-probe/build/pkg/USRDIR/EBOOT.BIN) in TEE VP9 SPU Test's app slot on
# the .161 and puts the decoder's EBOOT.BIN (ps3/build/pkg/USRDIR/EBOOT.BIN) back afterwards.
#   1. XMB check, backup of the EBOOT.BIN on the console (results/ps3-eboot-backups)
#   2. probe EBOOT up, read back and compared; started with webMAN (play.ps3), its log fetched until 'TEEVP9 RUN END'
#   3. the probe ends by itself (back to the XMB); only if it is still running after 20 s: xmb.ps3$exit
#   4. decoder EBOOT up, read back and compared
# A hang (log unchanged for 120 s) is reported and nothing more is done: the console needs a look first.
set -uo pipefail
PS3=${PS3_IP:-$(cat ~/.tee-ps3-ip 2>/dev/null)}; [ -n "$PS3" ] || { echo "set PS3_IP to the console's address (or put it in ~/.tee-ps3-ip)"; exit 2; }; APP=TEEVP9SP1; FTP="ftp://$PS3"; HTTP="http://$PS3"
P=$(cd "$(dirname "$0")/.." && pwd); R="$P/results"
PROBE="$P/${1:-rsx-probe}/build/pkg/USRDIR/EBOOT.BIN"; DEC="$P/ps3/build/pkg/USRDIR/EBOOT.BIN"   # (probe folder: argument 1)
DST="$FTP/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN"
ftp_ls() { curl -sS -m 20 --user anonymous: --list-only "$FTP/dev_hdd0/tmp/teevp9/" | grep -E '^vp9-.*\.log$' | sort; }
state() { curl -sS -m 10 "$HTTP/cpursx.ps3" | grep -o -E 'MEM: [^<]{0,40}' | head -1; }
put() {   # put <file> <what>
  curl -fsS -m 90 --user anonymous: -T "$1" "$DST" || { echo "ABORT: upload of $2 failed"; return 1; }
  local T; T=$(mktemp); curl -fsS -m 60 --user anonymous: -o "$T" "$DST"
  if cmp -s "$1" "$T"; then echo "UP $2 ok $(shasum -a 256 "$1" | cut -c1-16)"; rm -f "$T"; return 0; fi
  rm -f "$T"; echo "ABORT: read-back of $2 differs"; return 1
}
s=$(state); [[ "$s" == *'(XMB)'* ]] || { echo "ABORT: XMB not confirmed: $s"; exit 2; }
echo "START STATE $s"
[[ -f "$PROBE" && -f "$DEC" ]] || { echo 'ABORT: probe or decoder EBOOT missing'; exit 3; }
B="$R/ps3-eboot-backups"; mkdir -p "$B"
curl -fsS -m 60 --user anonymous: -o "$B/EBOOT-$(date +%Y%m%d-%H%M%S).BIN" "$DST" || { echo 'ABORT: backup failed'; exit 3; }
put "$PROBE" probe || exit 3
before=$(ftp_ls | tail -1); sleep 5
L=''
for try in 1 2; do
  curl -sS -m 30 -o /dev/null -w "start $try HTTP %{http_code}\n" "$HTTP/play.ps3?$APP"
  for i in $(seq 1 12); do sleep 5; n=$(ftp_ls | tail -1); if [[ -n "$n" && "$n" != "$before" ]]; then L=$n; break; fi; done
  [[ -n "$L" ]] && break
  if state | grep -q 'XMB'; then echo 'no log after 60 s, PS3 in the XMB - second try'; sleep 10; else break; fi
done
if [[ -z "$L" ]]; then echo 'probe did not start (no new log)'; put "$DEC" decoder; exit 4; fi
echo "log $L"; last=0; still=0; done_=0
for i in $(seq 1 60); do
  curl -sS -m 30 --user anonymous: -o "$R/ps3-161-$L" "$FTP/dev_hdd0/tmp/teevp9/$L" 2>/dev/null
  if grep -q 'TEEVP9 RUN END:' "$R/ps3-161-$L"; then echo "END after $((i*5)) s: $(grep -o 'TEEVP9 RUN END: .*' "$R/ps3-161-$L" | tail -1)"; done_=1; break; fi
  sz=$(wc -c < "$R/ps3-161-$L"); if [[ $sz -eq $last ]]; then still=$((still+1)); else still=0; last=$sz; fi
  if [[ $still -ge 24 ]]; then echo 'HANG? log unchanged for 120 s - nothing more is done, the console needs a look'; exit 5; fi
  sleep 5
done
[[ $done_ -eq 1 ]] || { echo 'ABORT: no RUN END within 300 s - nothing more is done'; exit 6; }
for i in 1 2 3 4; do sleep 5; s=$(state); [[ "$s" == *'(XMB)'* ]] && break; done
if [[ "$s" != *'(XMB)'* ]]; then
  curl -sS -m 20 -o /dev/null -w "exit HTTP %{http_code}\n" "$HTTP/xmb.ps3\$exit"; sleep 12; s=$(state)
fi
echo "state $s"
[[ "$s" == *'(XMB)'* ]] || { echo 'ABORT: not back in the XMB - decoder EBOOT not restored'; exit 7; }
put "$DEC" decoder || exit 3
sed -E 's/^[0-9:]+ +\+[0-9:]+ +//' "$R/ps3-161-$L"
echo PROBE_CYCLE_DONE
