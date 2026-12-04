#!/bin/bash
# ps3_cycle.sh [--deploy] : optional EBOOT.BIN aus build/pkg auf die PS3, App per webMAN starten,
# auf das Ende des Laufs warten (Zeile 'done: N/N streams'), App beenden, Log abholen, Kurzfassung ausgeben.
set -uo pipefail
PS3=${PS3_IP:-$(cat ~/.tee-ps3-ip 2>/dev/null)}; [ -n "$PS3" ] || { echo "set PS3_IP to the console's address (or put it in ~/.tee-ps3-ip)"; exit 2; }; APP=TEEVP9SP1; FTP="ftp://$PS3"; HTTP="http://$PS3"
P=$(cd "$(dirname "$0")/.." && pwd); R="$P/results"
ftp_ls() { curl -sS -m 20 --user anonymous: --list-only "$FTP/dev_hdd0/tmp/teevp9/" | grep -E '^vp9-.*\.log$' | sort; }
state() { curl -sS -m 10 "$HTTP/cpursx.ps3" | grep -o -E 'MEM: [^<]{0,40}' | head -1; }
# (2026-11-26) the RSX clock as webMAN shows it; runs only at TEE's original 500 MHz GPU / 650 MHz VRAM
clock() { curl -sS -m 10 "$HTTP/cpursx.ps3" | sed -e 's/<[^>]*>/ /g' | tr -s ' ' | grep -o -E 'GPU: [0-9]+ Mhz[^A-Z]{0,20}VRAM: [0-9/]+ Mhz' | head -1; }
current_state=$(state)
if [[ "$current_state" != *'(XMB)'* ]]; then echo "ABORT: XMB nicht bestätigt: $current_state"; exit 2; fi
echo "START STATE $current_state"
clk=$(clock); echo "TAKT START $clk"
if [[ "$clk" != "GPU: 500 Mhz"*"VRAM: 650"* ]]; then echo "ABORT: RSX nicht im Originaltakt 500/650: ${clk:-unbekannt}"; exit 7; fi
if [[ "${1:-}" == --deploy ]]; then
  E="${EBOOT:-$P/ps3/build/pkg/USRDIR/EBOOT.BIN}"; B="$R/ps3-eboot-backups"; mkdir -p "$B"   # (EBOOT=... : a build in a clone)
  echo "EBOOT $E"
  curl -fsS -m 60 --user anonymous: -o "$B/EBOOT-$(date +%Y%m%d-%H%M%S).BIN" "$FTP/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN" || { echo 'ABORT: Sicherung der EBOOT.BIN fehlgeschlagen'; exit 3; }
  curl -fsS -m 90 --user anonymous: -T "$E" "$FTP/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN" || { echo 'ABORT: Upload fehlgeschlagen'; exit 3; }
  T=$(mktemp); curl -fsS -m 60 --user anonymous: -o "$T" "$FTP/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN"
  cmp -s "$E" "$T" && echo "DEPLOY ok $(shasum -a 256 "$E" | cut -c1-16)" || { echo 'ABORT: Rücklese weicht ab'; exit 3; }; rm -f "$T"
fi
before=$(ftp_ls | tail -1)
sleep 5                                   # (right after an upload a start once failed with 80028F14)
L=''
for try in 1 2; do
  curl -sS -m 30 -o /dev/null -w "start $try HTTP %{http_code}\n" "$HTTP/play.ps3?$APP"
  for i in $(seq 1 12); do sleep 5; n=$(ftp_ls | tail -1); if [[ -n "$n" && "$n" != "$before" ]]; then L=$n; break; fi; done
  [[ -n "$L" ]] && break
  if state | grep -q 'XMB'; then echo 'kein Log nach 60 s, PS3 im XMB (Startfehler?) - zweiter Versuch'; sleep 10; else break; fi
done
[[ -z "$L" ]] && { echo 'ABORT: App nicht gestartet (kein neues Log)'; exit 4; }
echo "log $L"; last=0; still=0; completed=0
for i in $(seq 1 ${CYCLE_MAX:-120}); do   # (CYCLE_MAX: polls of 10 s; 120 = 20 minutes)
  curl -sS -m 30 --user anonymous: -o "$R/ps3-161-$L" "$FTP/dev_hdd0/tmp/teevp9/$L" 2>/dev/null
  if grep -q 'TEEVP9 RUN END:' "$R/ps3-161-$L"; then echo "ENDE nach $((i*10)) s: $(grep -o 'TEEVP9 RUN END: .*' "$R/ps3-161-$L" | tail -1)"; completed=1; break; fi
  s=$(wc -c < "$R/ps3-161-$L"); if [[ $s -eq $last ]]; then still=$((still+1)); else still=0; last=$s; fi
  if [[ $still -ge 18 ]]; then echo 'HANG? Log seit 180 s unverändert - App wird NICHT beendet, bitte prüfen'; exit 5; fi
  sleep 10
done
[[ $completed -eq 1 ]] || { echo "ABORT: kein RUN END innerhalb des Zeitlimits"; exit 6; }
clk2=$(clock); echo "TAKT ENDE $clk2"; [[ "$clk2" == "$clk" ]] || echo "WARNUNG: RSX-Takt hat sich während des Laufs geändert ($clk -> $clk2)"
sleep 3; curl -sS -m 20 -o /dev/null -w "exit HTTP %{http_code}\n" "$HTTP/xmb.ps3\$exit"; sleep 12; echo "state $(state)"
grep -E 'TEE VP9 SPU Test |micro done|tile check|timing run|done: |RUN END' "$R/ps3-161-$L" | sed -E 's/^[0-9:]+ +\+[0-9:]+ +//' | sed -E 's/ = [0-9.]+ frames\/s, [0-9.]+ pictures\/s; from frame 11 on/;/' | cut -c1-230
echo CYCLE_DONE
