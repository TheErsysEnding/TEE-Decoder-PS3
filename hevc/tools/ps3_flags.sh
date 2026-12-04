#!/bin/bash
# ps3_flags.sh - the flag files of TEE HEVC SPU Test in the console's stream folder /dev_hdd0/tmp/teehevc/streams,
# switched by renaming (NAME <-> OFF_NAME): nothing is ever deleted. (After TEE VP9's tools/ps3_flags.sh.)
#   ps3_flags.sh list                active flags: files without a dot in their name (and PICK_*), not OFF_*
#   ps3_flags.sh on  NAME [NAME ...] OFF_NAME -> NAME; a flag that is not there yet is made as an empty file
#   ps3_flags.sh off NAME [NAME ...] NAME -> OFF_NAME (refused when OFF_NAME is there: nothing is overwritten)
# The app reads its flags at its start (SELFTEST, SELFTEST_TERM, AUTOQUIT - the latter is for RPCS3: on the console
# tools/ps3_cycle.sh ends the app; the stage-1 flow adds its own).
# Names: letters, digits, _ and -, not beginning with OFF_; anything with DUMP in its name is never touched (TEE's
# rule). on / off only while the console is in the XMB (no app running). Every change is read back.
# The console's address: $TEE_PS3_IP or the one line of ~/.tee-ps3-ip - never written into the repository; without
# it the script refuses to run. (THEVC_TEST_HTTP_PORT / THEVC_TEST_FTP_PORT: only for the script's own test against
# a local stand-in of the console.)

# (go on under bash, once)
if [ -z "${THEVC_BASH:-}" ]; then export THEVC_BASH=1; exec /bin/bash "$0" "$@"; fi
unset THEVC_BASH
set -uo pipefail

D=/dev_hdd0/tmp/teehevc/streams

ps3_address() {   # the console's IPv4 address, or nothing
  local ip=${TEE_PS3_IP:-}
  if [ -z "$ip" ] && [ -f "$HOME/.tee-ps3-ip" ]; then ip=$(head -n 1 "$HOME/.tee-ps3-ip" | tr -d ' \t\r'); fi
  case "$ip" in ''|*[!0-9.]*) return 1 ;; esac
  echo "$ip" | awk -F. '{ ok = NF == 4; for (i = 1; i <= NF; i++) if ($i == "" || $i > 255) ok = 0 } END { exit !ok }' || return 1
  echo "$ip"
}
PS3=$(ps3_address) || { echo "FLAGS ERROR: no console address - set TEE_PS3_IP or write it (one line) into ~/.tee-ps3-ip"; exit 2; }
HTTP="http://$PS3:${THEVC_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${THEVC_TEST_FTP_PORT:-21}"

in_xmb() {        # webMAN's status page says the console is in the XMB
  curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null | grep -o -E 'MEM: [^<]{0,40}' | head -1 | grep -q '(XMB)'
}
ls_names() {      # the names in the stream folder (nothing when it is not there)
  curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" 2> /dev/null | tr -d '\r'
}
is_flag() {
  case "$1" in
    .|..|'') return 1 ;;
    PICK_*) return 0 ;;
    *.*) return 1 ;;
    *) return 0 ;;
  esac
}
has() { printf '%s\n' "$names" | grep -qxF -- "$1"; }
ren() {           # RNFR / RNTO in the stream folder
  curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" -Q "RNFR $D/$1" -Q "RNTO $D/$2" > /dev/null 2>&1
}
active() {
  local n
  for n in $(ls_names); do
    if is_flag "$n" && [[ "$n" != OFF_* ]]; then printf '%s ' "$n"; fi
  done
}

cmd=${1:-list}
[ $# -gt 0 ] && shift
case "$cmd" in
  list)
    curl -sS -m 20 --user anonymous: --list-only "$FTP/dev_hdd0/tmp/" > /dev/null 2>&1 || { echo "FLAGS ERROR: the console's FTP does not answer"; exit 2; }
    echo "active: $(active)"
    exit 0 ;;
  on|off) ;;
  *) echo "usage: ps3_flags.sh list | on NAME... | off NAME..."; exit 1 ;;
esac

[ $# -gt 0 ] || { echo "usage: ps3_flags.sh $cmd NAME..."; exit 1; }
for f in "$@"; do
  case "$f" in
    ''|*[!A-Za-z0-9_-]*|OFF_*|*DUMP*) echo "FLAGS ERROR: name not allowed: '$f' (letters, digits, _ -; no OFF_; never DUMP)"; exit 3 ;;
  esac
done
if ! in_xmb; then echo "FLAGS ERROR: the console is not in the XMB (or webMAN does not answer): flags only change between runs"; exit 2; fi
curl -sS -m 20 --user anonymous: --list-only "$FTP/dev_hdd0/tmp/" > /dev/null 2>&1 || { echo "FLAGS ERROR: the console's FTP does not answer"; exit 2; }
names=$(ls_names)

for f in "$@"; do
  if [ "$cmd" = on ]; then
    if has "$f"; then
      echo "on already: $f"
    elif has "OFF_$f"; then
      ren "OFF_$f" "$f"
      names=$(ls_names)
      if has "$f" && ! has "OFF_$f"; then echo "on: $f"; else echo "FLAGS ERROR: renaming OFF_$f -> $f"; exit 4; fi
    else
      e=$(mktemp)
      curl -sS -m 20 --user anonymous: --ftp-create-dirs -T "$e" "$FTP$D/$f" > /dev/null 2>&1
      rm -f "$e"
      names=$(ls_names)
      if has "$f"; then echo "on (new): $f"; else echo "FLAGS ERROR: making $f"; exit 4; fi
    fi
  else
    if has "$f"; then
      if has "OFF_$f"; then echo "FLAGS ERROR: OFF_$f is there already - $f stays on (nothing is overwritten)"; exit 4; fi
      ren "$f" "OFF_$f"
      names=$(ls_names)
      if has "OFF_$f" && ! has "$f"; then echo "off: $f"; else echo "FLAGS ERROR: renaming $f -> OFF_$f"; exit 4; fi
    else
      echo "off already: $f"
    fi
  fi
done
echo "active: $(active)"
