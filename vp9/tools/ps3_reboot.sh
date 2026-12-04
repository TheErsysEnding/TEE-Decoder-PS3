#!/bin/bash
# ps3_reboot.sh - TEE-approved soft reboot of the PS3 (2026-11-26): webMAN MOD's standard restart (/restart.ps3).
# Never a power-off command (the console could only be switched on again by hand). Only from the XMB: refuses while
# an app runs. Waits until webMAN answers again in the XMB and prints the RSX clock webMAN shows.
set -uo pipefail
PS3=${PS3_IP:-$(cat ~/.tee-ps3-ip 2>/dev/null)}; [ -n "$PS3" ] || { echo "set PS3_IP to the console's address (or put it in ~/.tee-ps3-ip)"; exit 2; }; HTTP="http://$PS3"
page() { curl -sS -m 10 "$HTTP/cpursx.ps3" 2>/dev/null | sed -e 's/<[^>]*>/ /g' | tr -s ' '; }
st=$(page | grep -o -E 'MEM: [^ ]+ [^ ]+ [^ ]+' | head -1)
if [[ "$st" != *'(XMB)'* ]]; then echo "REBOOT ABGELEHNT: nicht im XMB (${st:-keine Antwort})"; exit 2; fi
echo "vorher: $st | $(page | grep -o -E 'GPU: [0-9]+ Mhz[^A-Z]{0,20}VRAM: [0-9/]+ Mhz' | head -1)"
curl -sS -m 20 -o /dev/null -w "restart HTTP %{http_code}\n" "$HTTP/restart.ps3"
sleep 30
for i in $(seq 1 36); do      # up to 6 more minutes
  st=$(page | grep -o -E 'MEM: [^ ]+ [^ ]+ [^ ]+' | head -1)
  if [[ "$st" == *'(XMB)'* ]]; then
    sleep 15
    echo "nachher: $(page | grep -o -E 'MEM: [^ ]+ [^ ]+ [^ ]+' | head -1) | $(page | grep -o -E 'GPU: [0-9]+ Mhz[^A-Z]{0,20}VRAM: [0-9/]+ Mhz' | head -1)"
    echo "REBOOT OK nach $((30 + i * 10)) s"; exit 0
  fi
  sleep 10
done
echo "REBOOT: PS3 antwortet nach 6,5 Minuten nicht im XMB - TEE Bescheid sagen, nichts weiter versuchen"; exit 3
