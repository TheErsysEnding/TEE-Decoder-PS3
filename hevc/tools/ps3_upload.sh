#!/bin/bash
# ps3_upload.sh [--full] [--skip-same] FILE [FILE ...] - streams and reference files for TEE HEVC SPU Test onto the
# console, into /dev_hdd0/tmp/teehevc/streams/ (by FTP; the folder is made when it is not there). Every file is
# checked afterwards: the size the console reports must be the local size.
#   --full        also reads every file back and compares it byte for byte
#   --skip-same   leaves a file alone when the console has one of that name and size already
# Only while the console is in the XMB (no app running). Names: letters, digits, . _ - with a dot in them (a name
# without one is a flag: tools/ps3_flags.sh); anything with DUMP in its name is never touched (TEE's rule); nothing on
# the console is deleted - a file of the same name is overwritten. A failed check: "UPLOAD ERROR", exit 4 (the file
# on the console is then incomplete or wrong: upload it again).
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

full=0
skip=0
while [ $# -gt 0 ]; do
  case "$1" in
    --full) full=1; shift ;;
    --skip-same) skip=1; shift ;;
    --) shift; break ;;
    -*) echo "UPLOAD ERROR: unknown option $1"; exit 1 ;;
    *) break ;;
  esac
done
[ $# -gt 0 ] || { echo "usage: ps3_upload.sh [--full] [--skip-same] FILE [FILE ...]"; exit 1; }
for f in "$@"; do
  n=$(basename "$f")
  [ -f "$f" ] || { echo "UPLOAD ERROR: no file $f"; exit 1; }
  case "$n" in
    *[!A-Za-z0-9._-]*|*DUMP*|.*) echo "UPLOAD ERROR: name not allowed: $n (letters, digits, . _ -; never DUMP)"; exit 3 ;;
    *.*) ;;
    *) echo "UPLOAD ERROR: $n has no dot - flags are set with tools/ps3_flags.sh"; exit 3 ;;
  esac
done

PS3=$(ps3_address) || { echo "UPLOAD ERROR: no console address - set TEE_PS3_IP or write it (one line) into ~/.tee-ps3-ip"; exit 2; }
HTTP="http://$PS3:${THEVC_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${THEVC_TEST_FTP_PORT:-21}"
if ! curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null | grep -o -E 'MEM: [^<]{0,40}' | head -1 | grep -q '(XMB)'; then
  echo "UPLOAD ERROR: the console is not in the XMB (or webMAN does not answer): uploads only between runs"; exit 2
fi

local_size() { stat -f %z "$1"; }
remote_size() {   # the console's size of streams/$1: FTP SIZE (curl -I), else the LIST line; nothing if not there
  local s
  s=$(curl -sS -m 20 --user anonymous: -I "$FTP$D/$1" 2> /dev/null | tr -d '\r' |
      awk 'tolower($1) == "content-length:" { print $2 }' | tail -1)
  if [ -z "$s" ]; then
    s=$(curl -sS -m 20 --user anonymous: "$FTP$D/" 2> /dev/null | tr -d '\r' |
        awk -v n="$1" 'NF >= 9 && $NF == n { print $5 }' | tail -1)
  fi
  echo "$s"
}
T=$(mktemp)
trap 'rm -f "$T"' EXIT

bad=0
for f in "$@"; do
  n=$(basename "$f")
  want=$(local_size "$f")
  if [ $skip -eq 1 ] && [ "$(remote_size "$n")" = "$want" ]; then
    echo "same size there already: $n ($want bytes)"
    continue
  fi
  echo "upload $n ($want bytes) ..."
  # (no overall time limit for big streams: a transfer slower than 10 KB/s for a minute is given up)
  if ! curl -sS --user anonymous: --ftp-create-dirs --speed-limit 10240 --speed-time 60 -T "$f" "$FTP$D/$n"; then
    echo "UPLOAD ERROR: the transfer of $n failed"; bad=1; continue
  fi
  have=$(remote_size "$n")
  if [ "$have" != "$want" ]; then
    echo "UPLOAD ERROR: $n has ${have:-no} bytes on the console, $want here"; bad=1; continue
  fi
  if [ $full -eq 1 ]; then
    if ! curl -sS --user anonymous: --speed-limit 10240 --speed-time 60 -o "$T" "$FTP$D/$n" || ! cmp -s "$f" "$T"; then
      echo "UPLOAD ERROR: $n read back from the console differs"; bad=1; continue
    fi
    echo "ok: $n ($want bytes, read back and compared)"
  else
    echo "ok: $n ($want bytes on the console)"
  fi
done
[ $bad -eq 0 ] || exit 4
echo "UPLOAD DONE: $# files in $D"
