#!/bin/bash
# ps3_flags.sh - the flag files of TEE Media Player PS3 in the console's folder /dev_hdd0/tmp/teemp/flags, switched
# by renaming (NAME <-> OFF_NAME): nothing is ever deleted (after hevc/tools/ps3_flags.sh). One flag a call:
#   ps3_flags.sh list               the flags: on (NAME) and off (OFF_NAME), with their contents
#   ps3_flags.sh on  NAME [VALUE]   OFF_NAME -> NAME; a flag that is not there yet is made (empty, or VALUE). VALUE
#                                   (letters, digits, . _ -; e.g. SHOTS 5, AUTOQUIT 90) becomes the file's content -
#                                   the file is overwritten, never deleted
#   ps3_flags.sh off NAME           NAME -> OFF_NAME (refused when OFF_NAME is there: nothing is overwritten)
# The player reads its flags at its start (src/plat/ps3/plat_ps3.h): SHOTS (a screenshot every N s and on L3 + R3),
# AUTOQUIT (the app ends by itself after N s). Names: capitals, digits and _, not beginning with OFF_; anything with DUMP
# in its name is never touched (TEE's rule). Changes only while the console is in the XMB (no app running). Every
# change is read back; a rename that did not happen is tried again, three times in all. The list is printed at the end.
# The console's address: the one line of ~/.tee-ps3-ip only - never written into the repository; without it the script
# refuses to run. (TEEMP_TEST_HTTP_PORT / TEEMP_TEST_FTP_PORT: only for the self-test against a local stand-in.)
# Exit: 0 done, 1 usage, 2 no address / not in the XMB / FTP silent, 3 a name or value not allowed, 4 the change did
#   not happen (three tries).

if [ -z "${TEEMP_BASH:-}" ]; then export TEEMP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset TEEMP_BASH
set -uo pipefail

D=/dev_hdd0/tmp/teemp/flags

ps3_address() {   # the console's IPv4 address from ~/.tee-ps3-ip, or nothing
  local ip=''
  [ -f "$HOME/.tee-ps3-ip" ] && ip=$(head -n 1 "$HOME/.tee-ps3-ip" | tr -d ' \t\r')
  case "$ip" in ''|*[!0-9.]*) return 1 ;; esac
  echo "$ip" | awk -F. '{ ok = NF == 4; for (i = 1; i <= NF; i++) if ($i == "" || $i > 255) ok = 0 } END { exit !ok }' || return 1
  echo "$ip"
}

cmd=${1:-list}
[ $# -gt 0 ] && shift
case "$cmd" in
  list) [ $# -eq 0 ] || { echo "usage: ps3_flags.sh list"; exit 1; } ;;
  on) [ $# -eq 1 ] || [ $# -eq 2 ] || { echo "usage: ps3_flags.sh on NAME [VALUE]   (one flag a call)"; exit 1; } ;;
  off) [ $# -eq 1 ] || { echo "usage: ps3_flags.sh off NAME   (one flag a call)"; exit 1; } ;;
  *) echo "usage: ps3_flags.sh list | on NAME [VALUE] | off NAME"; exit 1 ;;
esac
NAME=${1:-}
VALUE=${2-}
HAVE_VALUE=0
[ $# -eq 2 ] && HAVE_VALUE=1
if [ "$cmd" != list ]; then
  case "$NAME" in
    ''|*[!A-Z0-9_]*|OFF_*|*DUMP*) echo "FLAGS ERROR: name not allowed: '$NAME' (capitals, digits, _; no OFF_; never DUMP)"; exit 3 ;;
  esac
  if [ $HAVE_VALUE -eq 1 ]; then
    case "$VALUE" in
      ''|*[!A-Za-z0-9._-]*) echo "FLAGS ERROR: value not allowed: '$VALUE' (letters, digits, . _ -)"; exit 3 ;;
    esac
    [ ${#VALUE} -le 31 ] || { echo "FLAGS ERROR: the value is longer than 31 characters"; exit 3; }
  fi
fi

PS3=$(ps3_address) || { echo "FLAGS ERROR: no console address - write it (one line) into ~/.tee-ps3-ip"; exit 2; }
HTTP="http://$PS3:${TEEMP_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${TEEMP_TEST_FTP_PORT:-21}"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

in_xmb() { curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null | grep -o -E 'MEM: [^<]{0,40}' | head -1 | grep -q '(XMB)'; }
ftp_ok() { curl -sS -m 20 --user anonymous: --list-only "$FTP/dev_hdd0/tmp/" > /dev/null 2>&1; }
names() { curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" 2> /dev/null | tr -d '\r'; }
has() { printf '%s\n' "$names" | grep -qxF -- "$1"; }
content() { curl -fsS -m 20 --user anonymous: "$FTP$D/$1" 2> /dev/null | tr -d '\r\n' | cut -c1-40; }
ren() { curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" -Q "RNFR $D/$1" -Q "RNTO $D/$2" > /dev/null 2>&1; }
put() {           # put NAME: the file NAME with VALUE (or empty), the folder made when needed; read back
  printf '%s' "$VALUE" > "$T/v"
  curl -sS -m 20 --user anonymous: --ftp-create-dirs -T "$T/v" "$FTP$D/$1" > /dev/null 2>&1
  [ "$(curl -fsS -m 20 --user anonymous: "$FTP$D/$1" 2> /dev/null)" = "$VALUE" ]
}
print_list() {
  local n on='' off=''
  names=$(names)
  for n in $names; do
    case "$n" in
      OFF_*) off="$off $n" ;;
      *[!A-Z0-9_]*|'') ;;
      *) on="$on $n$(v=$(content "$n"); [ -n "$v" ] && printf '=%s' "$v")" ;;
    esac
  done
  echo "on:${on:- none}"
  echo "off:${off:- none}"
}

ftp_ok || { echo "FLAGS ERROR: the console's FTP does not answer"; exit 2; }
if [ "$cmd" = list ]; then
  print_list
  exit 0
fi
in_xmb || { echo "FLAGS ERROR: the console is not in the XMB (or webMAN does not answer): flags only change between runs"; exit 2; }
names=$(names)

if [ "$cmd" = on ]; then
  if has "$NAME"; then
    echo "on already: $NAME"
  elif has "OFF_$NAME"; then
    ok=0
    for try in 1 2 3; do
      ren "OFF_$NAME" "$NAME"
      names=$(names)
      if has "$NAME" && ! has "OFF_$NAME"; then ok=1; break; fi
      echo "rename OFF_$NAME -> $NAME did not happen (try $try)"
      sleep "${TEEMP_TEST_FAST:+0.2}${TEEMP_TEST_FAST:-1}"
    done
    [ $ok -eq 1 ] || { echo "FLAGS ERROR: renaming OFF_$NAME -> $NAME failed three times"; exit 4; }
    echo "on: $NAME"
  else
    put "$NAME" || { echo "FLAGS ERROR: making $NAME failed"; exit 4; }
    echo "on (new): $NAME${VALUE:+=$VALUE}"
    HAVE_VALUE=0
  fi
  if [ $HAVE_VALUE -eq 1 ]; then
    put "$NAME" || { echo "FLAGS ERROR: writing $NAME=$VALUE failed"; exit 4; }
    echo "value: $NAME=$VALUE"
  fi
else
  if has "$NAME"; then
    has "OFF_$NAME" && { echo "FLAGS ERROR: OFF_$NAME is there already - $NAME stays on (nothing is overwritten)"; exit 4; }
    ok=0
    for try in 1 2 3; do
      ren "$NAME" "OFF_$NAME"
      names=$(names)
      if has "OFF_$NAME" && ! has "$NAME"; then ok=1; break; fi
      echo "rename $NAME -> OFF_$NAME did not happen (try $try)"
      sleep "${TEEMP_TEST_FAST:+0.2}${TEEMP_TEST_FAST:-1}"
    done
    [ $ok -eq 1 ] || { echo "FLAGS ERROR: renaming $NAME -> OFF_$NAME failed three times"; exit 4; }
    echo "off: $NAME"
  else
    echo "off already: $NAME"
  fi
fi
print_list
