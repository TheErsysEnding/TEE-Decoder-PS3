#!/bin/bash
# ps3_cycle.sh [--deploy] [--app ID] [--eboot FILE] [--keep] - one run of TEE Media Player PS3 on TEE's PS3, under
# TEE's console rules (after hevc/tools/ps3_cycle.sh):
#   1. the console must be in the XMB (webMAN's cpursx.ps3 says "(XMB)") and the RSX at its original clock, GPU 500 /
#      VRAM 650 MHz - else ABORT, nothing touched;
#   2. --deploy: the EBOOT.BIN (default player/ps3/build/pkg/USRDIR/EBOOT.BIN, or --eboot FILE) goes into
#      /dev_hdd0/game/<ID>/USRDIR by FTP - ID is TEEM00001 unless --app names another installed app's slot (the
#      player may run in a test app's slot, e.g. TEEHEVC01). The console's EBOOT.BIN is backed up first (into the
#      results folder, eboot-backups/), the new one read back and compared; when it differs, the backup goes back on
#      and the deploy is tried once more after 30 s; when that differs too, the backup goes back on and the cycle stops.
#      The app must be installed (its .pkg by hand, never through webMAN's install.ps3);
#   3. the start only through webMAN's play.ps3?<ID>, from the XMB; the run is the new /dev_hdd0/tmp/teemp/log.txt (its
#      first line differs from the one before the start; a second start only when the console is still in the XMB a
#      minute after the first);
#   4. then it waits for the log's end line "TEEMP RUN END: ..." (the player writes it when it ends: for a run that ends
#      by itself set the flag AUTOQUIT first - ps3_flags.sh on AUTOQUIT 90 - and SHOTS for screenshots - ps3_flags.sh on
#      SHOTS 10) and never ends the app before it. While the player's UI runs its log grows at least once a minute
#      (the platform's "plat: alive" line); a log that does not grow for CYCLE_STALL seconds (default 180) with the
#      app still running, or the app's watch saying its UI thread has stood for 60 s or more, is "HANG?" - the script
#      saves what can be read (the log, webMAN's status page, the folder's
#      listing) and stops without touching the app; TEE decides;
#   5. after the end line: the log and the screenshots it names ("shot: /dev_hdd0/tmp/teemp/shot-<n>.bmp") are fetched;
#      the app ends by itself after its end line - if it is not back in the XMB within 10 s, webMAN's xmb.ps3$exit is
#      sent (only now, after the end line), once more after 30 s; the clock is checked again;
#   6. --app another slot: its own EBOOT.BIN (the backup) is put back afterwards, read back and compared (--keep: not);
#   7. the results in $TEEMP_RESULTS (default ~/Library/Caches/tee-player-console)/run-<date>-<time>-<ID>/ (log.txt,
#      the screenshots, cpursx.html), the key lines printed, "CONSOLE FREE" when the console is back in the XMB.
# Never: webMAN's install.ps3, restart.ps3 or shutdown.ps3, a power-off, ending the app before its end line, anything
# in dev_flash or dev_blind, deleting anything on the console (every FTP path is checked against what this script may
# touch: the slot's EBOOT.BIN and /dev_hdd0/tmp/teemp). Flags and media beforehand: ps3_flags.sh, ps3_upload_media.sh.
# The console's address: the one line of ~/.tee-ps3-ip only - never written into the repository; without it the script
# refuses to run. One cycle at a time (a lock in the results folder). The script runs from a copy of itself, so that it
# can be edited meanwhile.
# CYCLE_MAX: the longest wait for the end line in seconds (default 1800); CYCLE_STALL: see 4.
# (TEEMP_TEST_HTTP_PORT / TEEMP_TEST_FTP_PORT / TEEMP_TEST_FAST: only for the self-test against a local stand-in of the
# console, player/tests/plat/tools_selftest.sh.)
# Exit: 0 the run ended (its verdict is the end line), 2 not in the XMB / no address / webMAN silent / locked / wrong
#   arguments, 3 the deploy failed, 4 the app did not start, 5 HANG?, 6 no end line within CYCLE_MAX (the app runs on),
#   7 the clock is not the original one, 8 the app ended without its end line, 9 the app did not go back to the XMB
#   after the exit request, 10 the slot's own EBOOT.BIN could not be put back.

# (under bash, from a copy of itself)
if [ -z "${TEEMP_CYCLE_COPY:-}" ]; then
  me=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
  copy=$(mktemp "${TMPDIR:-/tmp}/ps3_cycle.XXXXXX") || exit 2
  cp "$me" "$copy" || exit 2
  export TEEMP_CYCLE_COPY="$copy" TEEMP_CYCLE_ME="$me"
  exec /bin/bash "$copy" "$@"
fi
set -uo pipefail

ME=$TEEMP_CYCLE_ME
PLAYER=$(cd "$(dirname "$ME")/../.." && pwd)
RES=${TEEMP_RESULTS:-$HOME/Library/Caches/tee-player-console}
WORKDIR=/dev_hdd0/tmp/teemp
LOGR=$WORKDIR/log.txt
CYCLE_MAX=${CYCLE_MAX:-1800}
CYCLE_STALL=${CYCLE_STALL:-180}
POLL=10                                   # seconds between two looks at the log
FAST=0                                    # (the stand-in test makes every wait a tenth)
if [ -n "${TEEMP_TEST_FAST:-}" ]; then POLL=1; FAST=1; fi

locked=0
finish() {
  [ $locked -eq 1 ] && rm -rf "$LOCK"
  rm -f "$TEEMP_CYCLE_COPY"
}
trap finish EXIT
trap 'say "INTERRUPTED: the script stops; the app was not touched (state: $(state 2> /dev/null))"; exit 130' INT TERM

say() { echo "$(date +%H:%M:%S) $*"; }
nap() { if [ $FAST -eq 1 ]; then sleep "$(awk -v n="$1" 'BEGIN { printf "%.2f", n / 10 }')"; else sleep "$1"; fi; }
stop() { say "$2"; exit "$1"; }           # stop CODE TEXT

# ---- the arguments ------------------------------------------------------------------------------------------------
APP=TEEM00001
EBOOT=$PLAYER/ps3/build/pkg/USRDIR/EBOOT.BIN
deploy=0
keep=0
while [ $# -gt 0 ]; do
  case "$1" in
    --deploy) deploy=1; shift ;;
    --keep) keep=1; shift ;;
    --app) APP=${2:-}; shift 2 ;;
    --eboot) EBOOT=${2:-}; shift 2 ;;
    *) stop 2 "ABORT: unknown argument $1 (ps3_cycle.sh [--deploy] [--app ID] [--eboot FILE] [--keep])" ;;
  esac
done
# a title id: nine capitals or digits (TEEM00001, TEEHEVC01, TEEVP9SP1) - nothing else reaches a path on the console
[[ "$APP" =~ ^[A-Z0-9]{9}$ ]] || stop 2 "ABORT: --app $APP is not a title id (nine capitals or digits)"
EBOOT_REMOTE="/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN"

ps3_address() {   # the console's IPv4 address from ~/.tee-ps3-ip, or nothing
  local ip=''
  [ -f "$HOME/.tee-ps3-ip" ] && ip=$(head -n 1 "$HOME/.tee-ps3-ip" | tr -d ' \t\r')
  case "$ip" in ''|*[!0-9.]*) return 1 ;; esac
  echo "$ip" | awk -F. '{ ok = NF == 4; for (i = 1; i <= NF; i++) if ($i == "" || $i > 255) ok = 0 } END { exit !ok }' || return 1
  echo "$ip"
}
PS3=$(ps3_address) || stop 2 "ABORT: no console address - write it (one line) into ~/.tee-ps3-ip"
HTTP="http://$PS3:${TEEMP_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${TEEMP_TEST_FTP_PORT:-21}"

# ---- what this script may touch ------------------------------------------------------------------------------------
remote_ok() {     # a console path this script may read or write: the slot's EBOOT.BIN, the files of /dev_hdd0/tmp/teemp
  case "$1" in
    *dev_flash*|*dev_blind*|*..*|*//*|*' '*) return 1 ;;
    "$EBOOT_REMOTE") return 0 ;;
    "$WORKDIR"/*) [[ "$1" =~ ^/dev_hdd0/tmp/teemp/[A-Za-z0-9._/-]*$ ]] ;;
    "$WORKDIR") return 0 ;;
    *) return 1 ;;
  esac
}
refuse() { say "REFUSED: $*"; exit 2; }
ftp_get() {       # ftp_get REMOTE LOCAL [TIMEOUT]
  remote_ok "$1" || refuse "FTP read of $1"
  curl -fsS -m "${3:-60}" --user anonymous: -o "$2" "$FTP$1" 2> /dev/null
}
ftp_put() {       # ftp_put LOCAL REMOTE (overwrites, never deletes)
  remote_ok "$2" || refuse "FTP write of $2"
  curl -fsS -m 120 --user anonymous: -T "$1" "$FTP$2" 2> /dev/null
}
ftp_names() {     # ftp_names FOLDER: the names in it
  remote_ok "$1" || refuse "FTP listing of $1"
  curl -sS -m 20 --user anonymous: --list-only "$FTP$1/" 2> /dev/null | tr -d '\r'
}
web() {           # web PATH: the HTTP code of one of webMAN's three pages this script uses
  case "$1" in
    cpursx.ps3|"play.ps3?$APP"|'xmb.ps3$exit') ;;
    *) refuse "webMAN $1" ;;
  esac
  curl -sS -m 30 -o /dev/null -w '%{http_code}' "$HTTP/$1" 2> /dev/null
}
page() { curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null; }             # webMAN's status page
state() { page | grep -o -E 'MEM: [^<]{0,40}' | head -1; }             # "... (XMB)" in the XMB
clock() {                                                               # "GPU: 500 Mhz ... VRAM: 650 Mhz"
  page | sed -e 's/<[^>]*>/ /g' | tr -s ' ' | grep -o -E 'GPU: [0-9]+ Mhz[^A-Z]{0,20}VRAM: [0-9/]+ Mhz' | head -1
}
in_xmb() { [[ "$(state)" == *'(XMB)'* ]]; }
original_clock() { [[ "$1" == "GPU: 500 Mhz"*"VRAM: 650"* ]]; }
first_line() {    # the first line of the console's log.txt (nothing if there is none)
  local t r=''
  t=$(mktemp)
  ftp_get "$LOGR" "$t" 30 && r=$(head -1 "$t" | tr -d '\r')
  rm -f "$t"
  echo "$r"
}

# ---- one cycle at a time ------------------------------------------------------------------------------------------
mkdir -p "$RES" || stop 2 "ABORT: no folder $RES"
LOCK="$RES/.ps3_cycle.lock"
if ! mkdir "$LOCK" 2> /dev/null; then
  other=$(cat "$LOCK/pid" 2> /dev/null || true)
  if [ -n "$other" ] && kill -0 "$other" 2> /dev/null; then stop 2 "ABORT: another ps3_cycle.sh (pid $other) is running"; fi
  rm -rf "$LOCK"
  mkdir "$LOCK" 2> /dev/null || stop 2 "ABORT: no lock $LOCK"
  say "(the lock of an ended cycle removed)"
fi
locked=1
echo $$ > "$LOCK/pid"
RUN="$RES/run-$(date +%Y%m%d-%H%M%S)-$APP"
mkdir -p "$RUN" || stop 2 "ABORT: no folder $RUN"

dump() {          # what can be read without touching the app
  page > "$RUN/cpursx.html" 2> /dev/null
  ftp_names "$WORKDIR" > "$RUN/listing.txt" 2> /dev/null
  ftp_get "$LOGR" "$RUN/log.txt" 30
  say "dump: $RUN (cpursx.html, listing.txt, log.txt)"
}

# ---- 1. the XMB, the original clock ---------------------------------------------------------------------------------
st=$(state)
[ -n "$st" ] || stop 2 "ABORT: webMAN does not answer (cpursx.ps3)"
[[ "$st" == *'(XMB)'* ]] || stop 2 "ABORT: the console is not in the XMB: $st"
say "START STATE $st"
clk=$(clock)
say "CLOCK START ${clk:-unknown}"
original_clock "$clk" || stop 7 "ABORT: the RSX is not at its original clock 500 / 650: ${clk:-unknown}"

# ---- 2. the EBOOT.BIN ------------------------------------------------------------------------------------------------
readback() {      # the console's EBOOT.BIN equals the file $1
  local t r
  t=$(mktemp)
  ftp_get "$EBOOT_REMOTE" "$t" && cmp -s "$1" "$t"
  r=$?
  rm -f "$t"
  return $r
}
put_back() {      # the backup onto the console, read back
  ftp_put "$backup" "$EBOOT_REMOTE"
  readback "$backup"
}
deployed=0
backup=''
if [ $deploy -eq 1 ]; then
  [ -s "$EBOOT" ] || stop 3 "ABORT: no $EBOOT (make -C player/ps3)"
  B="$RES/eboot-backups"
  mkdir -p "$B"
  backup="$B/$APP-EBOOT-$(date +%Y%m%d-%H%M%S).BIN"
  if ! ftp_get "$EBOOT_REMOTE" "$backup" || [ ! -s "$backup" ]; then
    rm -f "$backup"
    stop 3 "ABORT: no EBOOT.BIN of $APP to back up (not installed, or the console's FTP does not answer) - the app's .pkg is installed by hand (never through install.ps3)"
  fi
  say "EBOOT backup $backup ($(wc -c < "$backup" | tr -d ' ') bytes)"
  if cmp -s "$EBOOT" "$backup"; then
    say "DEPLOY: the console has this EBOOT.BIN already ($(shasum -a 256 "$EBOOT" | cut -c1-16))"
  else
    for try in 1 2; do
      ftp_put "$EBOOT" "$EBOOT_REMOTE"
      if readback "$EBOOT"; then
        say "DEPLOY ok $(shasum -a 256 "$EBOOT" | cut -c1-16) ($(wc -c < "$EBOOT" | tr -d ' ') bytes) into $APP"
        deployed=1
        break
      fi
      say "DEPLOY: the EBOOT.BIN read back differs (try $try) - putting the backup back"
      put_back || stop 3 "ABORT: deploy failed and the backup did not go back on - $APP's EBOOT.BIN may be broken: tell TEE (backup: $backup)"
      [ $try -eq 2 ] && stop 3 "ABORT: deploy failed twice, the old EBOOT.BIN is back on the console"
      say "the backup is back on; one more try in 30 s"
      nap 30
    done
  fi
fi

# ---- 3. the start ---------------------------------------------------------------------------------------------------
before=$(first_line)
[ $deployed -eq 1 ] && nap 5               # (right after an upload a start once failed with 80028F14)
new_run() { local f; f=$(first_line); [ -n "$f" ] && [ "$f" != "$before" ]; }
started=0
for try in 1 2; do
  st=$(state)
  if [[ "$st" != *'(XMB)'* ]]; then
    if new_run; then started=1; break; fi
    dump
    stop 5 "HANG? the console left the XMB without a new log of the app (state: ${st:-webMAN silent}) - nothing touched: tell TEE"
  fi
  say "start $try: webMAN play.ps3?$APP HTTP $(web "play.ps3?$APP")"
  say "CONSOLE BUSY: TEE Media Player PS3 starts ($APP)"
  for _ in 1 2 3 4 5 6 7 8 9 10 11 12; do
    nap 5
    if new_run; then started=1; break; fi
  done
  [ $started -eq 1 ] && break
  if in_xmb; then
    nap 10
    if new_run; then started=1; break; fi
    if in_xmb; then
      [ $try -lt 2 ] && { say "no new log after 70 s and the console is in the XMB: the start failed - once more"; continue; }
      stop 4 "ABORT: the app did not start (two starts, no new log, the console in the XMB)"
    fi
  fi
  dump
  stop 5 "HANG? no new log of the app within 70 s and the console is not in the XMB (state: $(state)) - nothing touched: tell TEE"
done
[ $started -eq 1 ] || stop 4 "ABORT: the app did not start"
say "run: $(first_line | cut -c1-160)"

# ---- 4. the run, up to its end line -----------------------------------------------------------------------------------
T=$(mktemp)
last=-1
still=0
silent=0
completed=0
t0=$(date +%s)
while [ $(( $(date +%s) - t0 )) -lt "$CYCLE_MAX" ]; do
  if ftp_get "$LOGR" "$T" 30; then
    silent=0
    cp "$T" "$RUN/log.txt"
    if grep -q 'TEEMP RUN END:' "$T"; then completed=1; break; fi
    # the app's watch (plat_ps3.c): its lines grow the log while the UI thread stands - a minute of standing is a hang
    w=$(grep -E 'watch: the UI thread (has stood for [0-9.]+ s|goes on)' "$T" | tail -1)
    case "$w" in
      *"has stood for"*)
        ws=$(echo "$w" | sed -E 's/.*has stood for ([0-9]+).*/\1/')
        if [ "${ws:-0}" -ge 60 ]; then
          dump
          stop 5 "HANG? the app's $(echo "$w" | sed -E 's/^.*(watch: )/\1/' | cut -c1-160) - the app is not touched: tell TEE"
        fi ;;
    esac
    s=$(wc -c < "$T" | tr -d ' ')
    if [ "$s" -eq "$last" ]; then still=$(( still + POLL )); else still=0; last=$s; fi
  else
    silent=$(( silent + POLL ))           # (FTP did not answer: counts as a log that does not grow)
    still=$(( still + POLL ))
  fi
  if [ $still -ge "$CYCLE_STALL" ]; then
    if in_xmb; then
      dump
      stop 8 "the app ended WITHOUT its end line (crashed?) - the console is in the XMB; see $RUN/log.txt"
    fi
    dump
    [ $silent -ge "$CYCLE_STALL" ] &&
      stop 5 "HANG? the console's FTP has not answered for $silent s (state: $(state)) - the app is not touched: tell TEE"
    stop 5 "HANG? the log has not grown for $still s (state: $(state)) - the app is not touched: tell TEE"
  fi
  nap "$POLL"
done
rm -f "$T"
[ $completed -eq 1 ] || stop 6 "ABORT: no end line within $CYCLE_MAX s - the app keeps running and is not touched; see $RUN/log.txt"
END=$(grep -o 'TEEMP RUN END: .*' "$RUN/log.txt" | tail -1)
say "RUN END after $(( $(date +%s) - t0 )) s: $END"

# ---- 5. the screenshots, the XMB, the clock ---------------------------------------------------------------------------
shots=0
for s in $(grep -oE 'shot: /dev_hdd0/tmp/teemp/shot-[0-9]+\.bmp' "$RUN/log.txt" | cut -d' ' -f2 | sort -u); do
  if ftp_get "$s" "$RUN/$(basename "$s")"; then shots=$(( shots + 1 )); else say "screenshot $s: not there"; fi
done
say "screenshots: $shots fetched into $RUN"
back=0
for _ in 1 2; do nap 5; if in_xmb; then back=1; break; fi; done   # (the app ends by itself after its end line)
if [ $back -eq 0 ]; then
  say "exit: webMAN xmb.ps3\$exit HTTP $(web 'xmb.ps3$exit') (after the end line)"
  for i in 1 2 3 4 5 6 7 8 9 10 11 12; do
    nap 5
    if in_xmb; then back=1; break; fi
    [ $i -eq 6 ] && say "exit again: HTTP $(web 'xmb.ps3$exit')"
  done
fi
[ $back -eq 1 ] || { dump; stop 9 "the app did not go back to the XMB within 60 s of the exit request (state: $(state)) - tell TEE"; }
say "state $(state)"
ftp_get "$LOGR" "$RUN/log.txt" 30          # (the complete last lines)
page > "$RUN/cpursx.html" 2> /dev/null
clk2=$(clock)
say "CLOCK END ${clk2:-unknown}"
if ! original_clock "$clk2"; then
  say "WARNING: the RSX is not at its original clock after the run: ${clk2:-unknown} (before: $clk) - tell TEE"
elif [ "$clk2" != "$clk" ]; then
  say "WARNING: the clock reading changed during the run ($clk -> $clk2)"
fi

# ---- 6. another app's slot: its own EBOOT.BIN back ------------------------------------------------------------------------
if [ $deployed -eq 1 ] && [ "$APP" != TEEM00001 ] && [ $keep -eq 0 ]; then
  if put_back; then
    say "SLOT $APP: its own EBOOT.BIN is back ($(shasum -a 256 "$backup" | cut -c1-16))"
  else
    stop 10 "the slot $APP's own EBOOT.BIN did not go back on (backup: $backup) - tell TEE"
  fi
fi

# ---- 7. the log ---------------------------------------------------------------------------------------------------
say "log: $RUN/log.txt"
grep -E 'start: run|plat: (pad|data folder|flag|user memory)|main: |shot: |TEEMP RUN END' "$RUN/log.txt" |
  sed -E 's/^[0-9:]{8} \+ *[0-9.]+  //' | cut -c1-200
say "CONSOLE FREE"
echo CYCLE_DONE
