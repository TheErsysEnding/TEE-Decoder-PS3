#!/bin/bash
# ps3_cycle.sh [--deploy] - one run of TEE HEVC SPU Test (title ID TEEHEVC01) on TEE's PS3, under TEE's console
# rules (after TEE VP9's tools/ps3_cycle.sh):
#   1. the console must be in the XMB (webMAN's cpursx.ps3 says "(XMB)") - else ABORT, nothing touched;
#   2. the RSX at its original clock, GPU 500 / VRAM 650 MHz (webMAN's cpursx.ps3) - else ABORT before the start;
#   3. --deploy: hevc/ps3/build/pkg/USRDIR/EBOOT.BIN (or the file $EBOOT) onto the console by FTP: the console's
#      EBOOT.BIN is backed up first (hevc/results/ps3-eboot-backups/), the new one read back and compared - when it
#      differs, the backup goes back on and the cycle stops. The app must be installed already: its .pkg by hand,
#      never through webMAN's install.ps3;
#   4. the start only through webMAN's play.ps3, from the XMB; the run's log is the new hevc-*.log in
#      /dev_hdd0/tmp/teehevc (a second start only when the console is still in the XMB a minute after the first);
#   5. then it waits for the log's last line "TEEHEVC RUN END: ..." and never ends the app before it: a log that does
#      not grow for $CYCLE_STALL seconds (default 180) with the app still running is "HANG?" - the script dumps what
#      can be read (the log, webMAN's status page, the folder's listing) into hevc/results and stops without
#      touching the app; TEE decides what comes next (no restart, no power-off, no exit);
#   6. after the run end line: the app ended through webMAN's xmb.ps3$exit, the console back in the XMB, the clock
#      checked again;
#   7. the log in hevc/results/ps3-<log name>, its key lines printed; "CONSOLE FREE" when the console is back in the
#      XMB (to report to the TEE Vanced session).
# Never: webMAN's install.ps3, a power-off or a restart, killing or ending the app before its run end line, deleting
# anything on the console. Flags and streams beforehand: tools/ps3_flags.sh, tools/ps3_upload.sh.
# The console's address: $TEE_PS3_IP or the one line of ~/.tee-ps3-ip - never written into the repository; without
# it the script refuses to run. One cycle at a time (a lock in hevc/results). The script runs from a copy of
# itself, so that it can be edited meanwhile.
# CYCLE_MAX: the longest wait for the run end line in seconds (default 1800); CYCLE_STALL: see 5.
# (THEVC_TEST_HTTP_PORT / THEVC_TEST_FTP_PORT / THEVC_TEST_FAST: only for the script's own test against a local
# stand-in of the console.)
# Exit: 0 the run ended (its verdict is the RUN END line), 2 not in the XMB / no address / webMAN silent / locked,
#   3 the deploy failed, 4 the app did not start, 5 HANG?, 6 no run end line within CYCLE_MAX (the app runs on),
#   7 the clock is not the original one, 8 the app ended without its run end line, 9 the app did not go back to the
#   XMB after the exit request.

# (under bash, from a copy of itself: the checks start it as "sh", and others may edit the file during a long run)
if [ -z "${THEVC_CYCLE_COPY:-}" ]; then
  me=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
  copy=$(mktemp "${TMPDIR:-/tmp}/ps3_cycle.XXXXXX") || exit 2
  cp "$me" "$copy" || exit 2
  export THEVC_CYCLE_COPY="$copy" THEVC_CYCLE_ME="$me"
  exec /bin/bash "$copy" "$@"
fi
set -uo pipefail

ME=$THEVC_CYCLE_ME
HEVC=$(cd "$(dirname "$ME")/.." && pwd)
RES="$HEVC/results"
APP=TEEHEVC01                                   # (the app lives in its own folder, copied there by FTP: webMAN starts it without a package install)
LOGDIR=/dev_hdd0/tmp/teehevc
EBOOT_REMOTE="/dev_hdd0/game/$APP/USRDIR/EBOOT.BIN"
CYCLE_MAX=${CYCLE_MAX:-1800}
CYCLE_STALL=${CYCLE_STALL:-180}
POLL=10                                   # seconds between two looks at the log
UNIT=1                                    # (the stand-in test makes every wait shorter)
if [ -n "${THEVC_TEST_FAST:-}" ]; then POLL=1; UNIT=0; fi
LOCK="$RES/.ps3_cycle.lock"

ps3_address() {   # the console's IPv4 address, or nothing
  local ip=${TEE_PS3_IP:-}
  if [ -z "$ip" ] && [ -f "$HOME/.tee-ps3-ip" ]; then ip=$(head -n 1 "$HOME/.tee-ps3-ip" | tr -d ' \t\r'); fi
  case "$ip" in ''|*[!0-9.]*) return 1 ;; esac
  echo "$ip" | awk -F. '{ ok = NF == 4; for (i = 1; i <= NF; i++) if ($i == "" || $i > 255) ok = 0 } END { exit !ok }' || return 1
  echo "$ip"
}

nap() { sleep $(( $1 * UNIT > 0 ? $1 * UNIT : 1 )); }   # a wait of $1 seconds (1 s in the stand-in test)
say() { echo "$(date +%H:%M:%S) $*"; }

locked=0
finish() {
  [ $locked -eq 1 ] && rm -rf "$LOCK"
  rm -f "$THEVC_CYCLE_COPY"
}
trap finish EXIT
trap 'say "INTERRUPTED: the script stops; the app was not touched (state: $(state))"; exit 130' INT TERM
stop() { say "$2"; exit "$1"; }           # stop CODE TEXT

PS3=$(ps3_address) || stop 2 "ABORT: no console address - set TEE_PS3_IP or write it (one line) into ~/.tee-ps3-ip"
HTTP="http://$PS3:${THEVC_TEST_HTTP_PORT:-80}"
FTP="ftp://$PS3:${THEVC_TEST_FTP_PORT:-21}"

page() { curl -sS -m 10 "$HTTP/cpursx.ps3" 2> /dev/null; }              # webMAN's status page
state() { page | grep -o -E 'MEM: [^<]{0,40}' | head -1; }             # "... (XMB)" in the XMB
clock() {                                                               # "GPU: 500 Mhz ... VRAM: 650 Mhz"
  page | sed -e 's/<[^>]*>/ /g' | tr -s ' ' | grep -o -E 'GPU: [0-9]+ Mhz[^A-Z]{0,20}VRAM: [0-9/]+ Mhz' | head -1
}
in_xmb() { [[ "$(state)" == *'(XMB)'* ]]; }
original_clock() { [[ "$1" == "GPU: 500 Mhz"*"VRAM: 650"* ]]; }
logs() {          # the app's log names on the console, sorted (nothing while the folder is not there)
  curl -sS -m 20 --user anonymous: --list-only "$FTP$LOGDIR/" 2> /dev/null | tr -d '\r' |
    grep -E '^hevc-[0-9]{8}-[0-9]{6}\.log$' | sort
}
newer_log() {     # the newest log name not among $1
  local n new=''
  for n in $(logs); do
    case $'\n'"$1"$'\n' in *$'\n'"$n"$'\n'*) ;; *) new=$n ;; esac
  done
  echo "$new"
}
dump() {          # what can be read without touching the app, into hevc/results
  local t
  t=$(date +%Y%m%d-%H%M%S)
  page > "$RES/ps3-dump-$t-cpursx.html" 2> /dev/null
  curl -sS -m 20 --user anonymous: "$FTP$LOGDIR/" > "$RES/ps3-dump-$t-listing.txt" 2> /dev/null
  say "dump: hevc/results/ps3-dump-$t-cpursx.html, -listing.txt${L:+, the log hevc/results/ps3-$L}"
}

# ---- one cycle at a time ----------------------------------------------------------------------------------------
mkdir -p "$RES" || stop 2 "ABORT: no folder $RES"
if ! mkdir "$LOCK" 2> /dev/null; then
  other=$(cat "$LOCK/pid" 2> /dev/null || true)
  if [ -n "$other" ] && kill -0 "$other" 2> /dev/null; then stop 2 "ABORT: another ps3_cycle.sh (pid $other) is running"; fi
  rm -rf "$LOCK"
  mkdir "$LOCK" 2> /dev/null || stop 2 "ABORT: no lock $LOCK"
  say "(the lock of an ended cycle removed)"
fi
locked=1
echo $$ > "$LOCK/pid"

# ---- 1. the XMB, 2. the original clock ----------------------------------------------------------------------------
st=$(state)
[ -n "$st" ] || stop 2 "ABORT: webMAN does not answer (cpursx.ps3)"
[[ "$st" == *'(XMB)'* ]] || stop 2 "ABORT: the console is not in the XMB: $st"
say "START STATE $st"
clk=$(clock)
say "CLOCK START ${clk:-unknown}"
original_clock "$clk" || stop 7 "ABORT: the RSX is not at its original clock 500 / 650: ${clk:-unknown}"
L=''

# ---- 3. the EBOOT.BIN ---------------------------------------------------------------------------------------------
deployed=0
if [ "${1:-}" = --deploy ]; then
  E=${EBOOT:-$HEVC/ps3/build/pkg/USRDIR/EBOOT.BIN}
  [ -s "$E" ] || stop 3 "ABORT: no $E (sh hevc/ps3/build.sh)"
  B="$RES/ps3-eboot-backups"
  mkdir -p "$B"
  backup="$B/EBOOT-$(date +%Y%m%d-%H%M%S).BIN"
  if ! curl -fsS -m 60 --user anonymous: -o "$backup" "$FTP$EBOOT_REMOTE" 2> /dev/null || [ ! -s "$backup" ]; then
    rm -f "$backup"
    stop 3 "ABORT: no EBOOT.BIN of $APP to back up (not installed, or the console's FTP does not answer) - the app's .pkg is installed by hand (never through install.ps3)"
  fi
  say "EBOOT backup hevc/results/ps3-eboot-backups/$(basename "$backup")"
  readback() {    # the console's EBOOT.BIN equals the file $1
    local t r
    t=$(mktemp)
    curl -fsS -m 60 --user anonymous: -o "$t" "$FTP$EBOOT_REMOTE" 2> /dev/null && cmp -s "$1" "$t"
    r=$?
    rm -f "$t"
    return $r
  }
  if cmp -s "$E" "$backup"; then
    say "DEPLOY: the console has this EBOOT.BIN already ($(shasum -a 256 "$E" | cut -c1-16))"
  else
    curl -fsS -m 120 --user anonymous: -T "$E" "$FTP$EBOOT_REMOTE" 2> /dev/null
    if readback "$E"; then
      say "DEPLOY ok $(shasum -a 256 "$E" | cut -c1-16) ($(wc -c < "$E" | tr -d ' ') bytes)"
      deployed=1
    else
      say "DEPLOY: the EBOOT.BIN read back differs - putting the backup back on"
      curl -fsS -m 120 --user anonymous: -T "$backup" "$FTP$EBOOT_REMOTE" 2> /dev/null
      if readback "$backup"; then stop 3 "ABORT: deploy failed, the old EBOOT.BIN is back on the console"; fi
      stop 3 "ABORT: deploy failed and the backup did not go back on - the app's EBOOT.BIN may be broken: tell TEE (backup: $backup)"
    fi
  fi
fi

# ---- 4. the start -------------------------------------------------------------------------------------------------
before=$(logs)
[ $deployed -eq 1 ] && nap 5               # (right after an upload a start once failed with 80028F14)
try=0
while [ -z "$L" ]; do
  try=$(( try + 1 ))
  st=$(state)
  if [[ "$st" != *'(XMB)'* ]]; then        # (the second try only: the first start may have come through late)
    L=$(newer_log "$before")
    [ -n "$L" ] && break
    dump
    stop 5 "HANG? the console left the XMB without a log of the app (state: ${st:-webMAN silent}) - nothing touched: tell TEE"
  fi
  code=$(curl -sS -m 30 -o /dev/null -w '%{http_code}' "$HTTP/play.ps3?$APP" 2> /dev/null)
  say "start $try: webMAN play.ps3?$APP HTTP ${code:-none}"
  say "CONSOLE BUSY: TEE HEVC SPU Test starts"
  for _ in 1 2 3 4 5 6 7 8 9 10 11 12; do
    nap 5
    L=$(newer_log "$before")
    [ -n "$L" ] && break
  done
  [ -n "$L" ] && break
  # no log after a minute: a failed start leaves the console in the XMB
  st=$(state)
  if [[ "$st" == *'(XMB)'* ]]; then
    nap 10
    L=$(newer_log "$before")
    [ -n "$L" ] && break
    st=$(state)
    if [[ "$st" == *'(XMB)'* ]]; then
      [ $try -lt 2 ] && { say "no log after 70 s and the console is in the XMB: the start failed - once more"; continue; }
      stop 4 "ABORT: the app did not start (two starts, no new log, the console in the XMB)"
    fi
  fi
  dump
  stop 5 "HANG? no log of the app within 70 s and the console is not in the XMB (state: ${st:-webMAN silent}) - nothing touched: tell TEE"
done
say "log $L"

# ---- 5. the run, up to its run end line ---------------------------------------------------------------------------
OUT="$RES/ps3-$L"
T=$(mktemp)
last=-1
still=0
silent=0
completed=0
t0=$(date +%s)
while [ $(( $(date +%s) - t0 )) -lt "$CYCLE_MAX" ]; do
  if curl -sS -m 30 --user anonymous: -o "$T" "$FTP$LOGDIR/$L" 2> /dev/null; then
    silent=0
    cp "$T" "$OUT"
    if grep -q 'TEEHEVC RUN END:' "$OUT"; then
      completed=1
      break
    fi
    s=$(wc -c < "$OUT" | tr -d ' ')
    if [ "$s" -eq "$last" ]; then still=$(( still + POLL )); else still=0; last=$s; fi
  else
    silent=$(( silent + POLL ))   # (FTP did not answer: counts as a log that does not grow)
    still=$(( still + POLL ))
  fi
  if [ $still -ge "$CYCLE_STALL" ]; then
    st=$(state)
    if [[ "$st" == *'(XMB)'* ]]; then
      dump
      stop 8 "the app ended WITHOUT its run end line (crashed?) - the console is in the XMB; see hevc/results/ps3-$L"
    fi
    dump
    if [ $silent -ge "$CYCLE_STALL" ]; then
      stop 5 "HANG? the console's FTP has not answered for $silent s (state: ${st:-webMAN silent}) - the app is not touched: tell TEE"
    fi
    stop 5 "HANG? the log has not grown for $still s (state: ${st:-webMAN silent}) - the app is not touched: tell TEE"
  fi
  nap "$POLL"
done
rm -f "$T"
if [ $completed -ne 1 ]; then
  stop 6 "ABORT: no run end line within $CYCLE_MAX s - the app keeps running and is not touched; see hevc/results/ps3-$L"
fi
nap 2
curl -sS -m 30 --user anonymous: -o "$OUT" "$FTP$LOGDIR/$L" 2> /dev/null   # (the complete last line)
END=$(grep -o 'TEEHEVC RUN END: .*' "$OUT" | tail -1)
say "RUN END after $(( $(date +%s) - t0 )) s: $END"

# ---- 6. ending the app (only now), the XMB, the clock -------------------------------------------------------------
nap 3
code=$(curl -sS -m 20 -o /dev/null -w '%{http_code}' "$HTTP/xmb.ps3\$exit" 2> /dev/null)
say "exit: webMAN xmb.ps3\$exit HTTP ${code:-none}"
back=0
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do
  nap 5
  if in_xmb; then back=1; break; fi
  if [ $i -eq 6 ]; then           # (after the run end line a second exit request may go)
    code=$(curl -sS -m 20 -o /dev/null -w '%{http_code}' "$HTTP/xmb.ps3\$exit" 2> /dev/null)
    say "exit again: HTTP ${code:-none}"
  fi
done
[ $back -eq 1 ] || { dump; stop 9 "the app did not go back to the XMB within 60 s of the exit request (state: $(state)) - tell TEE"; }
say "state $(state)"
clk2=$(clock)
say "CLOCK END ${clk2:-unknown}"
if ! original_clock "$clk2"; then
  say "WARNING: the RSX is not at its original clock after the run: ${clk2:-unknown} (before: $clk) - tell TEE"
elif [ "$clk2" != "$clk" ]; then
  say "WARNING: the clock reading changed during the run ($clk -> $clk2)"
fi

# ---- 7. the log ---------------------------------------------------------------------------------------------------
say "log: hevc/results/ps3-$L"
grep -E 'TEE HEVC SPU Test |run: |SELFTEST (summary|FAIL|FAILED|OK|CANCELLED)|STAGE1 |thp: .*(lost|did not)|TEEHEVC RUN END' "$OUT" |
  sed -E 's/^[0-9:]{8}  \+[0-9:]{8}  //' | cut -c1-220
say "CONSOLE FREE"
echo CYCLE_DONE
