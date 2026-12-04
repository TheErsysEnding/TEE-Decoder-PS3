#!/bin/bash
# tools_selftest.sh - gate G4 of leaf 1.5: the console tools of player/tools/console (ps3_cycle.sh, ps3_flags.sh,
# ps3_upload_media.sh) against a local stand-in of TEE's PS3 (standin/ps3_standin.py: webMAN's HTTP side and the FTP
# server on 127.0.0.1, a folder as the console's disk, a simulated player that writes its log and screenshots) - never
# the console. The tools get the stand-in's address the way they get the console's: from ~/.tee-ps3-ip, here in a HOME
# of the test's own (TEEMP_TEST_HTTP_PORT / TEEMP_TEST_FTP_PORT give the stand-in's ports, TEEMP_TEST_FAST shortens the
# waits). The cases:
#   - no address: every tool refuses without a single request;
#   - flags: list, on with a value, off / on by renaming (OFF_ kept with its content), a new flag, names refused, not
#     in the XMB refused, a rename that fails once (tried again) or three times (exit 4), OFF_ there already (nothing
#     overwritten);
#   - media: an upload with its size read back (and byte for byte), a cut upload found, names refused, not in the XMB
#     refused, a second upload of the same file skipped;
#   - library (ps3_library.sh): uploads into the library's folders (new folders made, spaces and UTF-8 names, the
#     content compared), the same file skipped, the listing, names and paths refused before any request, not in the
#     XMB refused without --live, a file and a folder moved out by renaming (never deleted), a rename that fails, and
#     live runs against a simulated app that watches the library: every change seen, a blind library (exit 5), a run
#     that ends before the last step (exit 6), no run at all (exit 6);
#   - cycles: a run with deploy (backup first, read back, the log and both screenshots fetched, the app back in the XMB by
#     itself), a read-back that differs once (the backup back on, the deploy again after the wait) and twice (the
#     backup back on, exit 3, no start), a backup that does not go back on (exit 3, "tell TEE"), another app's slot (its own EBOOT.BIN back afterwards), the clock not 500 /
#     650 (exit 7, nothing touched), not in the XMB (exit 2), a crash (exit 8), a hang (exit 5, the app untouched), no
#     AUTOQUIT (the exit request only after the end line), an exit request ignored once, a start that does not come (exit
#     4 after two starts), a wrong --app (refused before any request), the clock changed during the run (a warning);
#   - over everything: the stand-in's journal has no VIOLATION (install.ps3, restart / shutdown, FTP DELE / RMD / SITE,
#     dev_flash / dev_blind, an exit request before the end line), the stand-in's dev_flash is untouched, and the tools'
#     own code names none of the forbidden requests;
#   - planted faults: copies of the tools with a rule broken (a cycle that does not wait for the end line, one without
#     the backup, a flags tool that deletes, a library tool that deletes instead of moving out, a live run that does not
#     read the log) must be caught by the same checks.
# Verdict: "PS3 TOOLS OK" (exit 0), else "PS3 TOOLS FAILED: <why>" (exit 1).

if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
TOOLS="$ROOT/player/tools/console"
SI="$HERE/standin/ps3_standin.py"
W=$(mktemp -d "${TMPDIR:-/tmp}/tools_selftest.XXXXXX")
C="$W/console"                            # the console's "/"
J="$W/journal.txt"
CTL="$W/control.json"
SPID=''

fail() { echo "PS3 TOOLS FAILED: $*"; exit 1; }
cleanup() { [ -n "$SPID" ] && { kill "$SPID"; wait "$SPID"; } 2> /dev/null; rm -rf "$W"; }
trap cleanup EXIT

read -r HP FP <<< "$(python3 -I -c '
import socket
s = [socket.socket() for _ in range(2)]
for x in s: x.bind(("127.0.0.1", 0))
print(*[x.getsockname()[1] for x in s])')"
[ -n "$HP" ] && [ -n "$FP" ] || fail "no free ports"

standin() {       # (re)starts the stand-in with a fresh state; the console's folder and the journal stay
  [ -n "$SPID" ] && { { kill "$SPID"; wait "$SPID"; } 2> /dev/null; SPID=''; }
  for _ in $(seq 1 50); do                 # (the ports free again)
    python3 -I -c 'import socket, sys
for p in sys.argv[1:]:
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", int(p))); s.close()' "$HP" "$FP" 2> /dev/null && break
    sleep 0.1
  done
  python3 -I "$SI" --root "$C" --http "$HP" --ftp "$FP" --journal "$J" --control "$CTL" > "$W/standin.out" 2>&1 &
  SPID=$!
  for _ in $(seq 1 50); do grep -q ready "$W/standin.out" 2> /dev/null && return 0; sleep 0.1; done
  fail "the stand-in did not start: $(cat "$W/standin.out")"
}
ctl() { printf '%s\n' "${1:-{\}}" > "$CTL"; }

# the console: two installed apps with their own EBOOT.BIN, a dev_flash that must stay as it is
mkdir -p "$C/dev_hdd0/game/TEEM00001/USRDIR" "$C/dev_hdd0/game/TEEHEVC01/USRDIR" "$C/dev_hdd0/tmp" "$C/dev_flash/vsh/module"
head -c 70000 /dev/urandom > "$C/dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN"
head -c 80000 /dev/urandom > "$C/dev_hdd0/game/TEEHEVC01/USRDIR/EBOOT.BIN"
cp "$C/dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN" "$W/old_player.bin"
cp "$C/dev_hdd0/game/TEEHEVC01/USRDIR/EBOOT.BIN" "$W/hevc_own.bin"
head -c 5000 /dev/urandom > "$C/dev_flash/vsh/module/vsh.self"
flash_sum=$(shasum -a 256 "$C/dev_flash/vsh/module/vsh.self")
head -c 90000 /dev/urandom > "$W/new1.bin"
head -c 91000 /dev/urandom > "$W/new2.bin"
head -c 92000 /dev/urandom > "$W/new3.bin"
mkdir -p "$W/home" "$W/nohome"
echo 127.0.0.1 > "$W/home/.tee-ps3-ip"
: > "$J"
ctl '{}'
standin

# a tool run: T TOOL EXPECTED-EXIT ARGS... (the output in $W/out.txt)
T_EXIT=0
T() {
  local tool=$1 want=$2
  shift 2
  HOME="$W/home" TEEMP_TEST_HTTP_PORT=$HP TEEMP_TEST_FTP_PORT=$FP TEEMP_TEST_FAST=1 TEEMP_RESULTS="$W/results" \
    CYCLE_STALL=${CYCLE_STALL:-8} CYCLE_MAX=${CYCLE_MAX:-120} bash "$tool" "$@" > "$W/out.txt" 2>&1
  T_EXIT=$?
  [ "$T_EXIT" -eq "$want" ] || { echo "--- $(basename "$tool") $*: exit $T_EXIT, $want expected"; tail -15 "$W/out.txt"; return 1; }
  return 0
}
mark() { JN=$(wc -l < "$J" | tr -d ' '); }                       # the journal's lines so far
new() { tail -n +$((JN + 1)) "$J"; }                                # the journal's lines since mark
seen() { new | grep -qE -- "$1"; }
out() { grep -qE -- "$1" "$W/out.txt"; }
console() { printf '%s' "$C$1"; }

CYCLE="$TOOLS/ps3_cycle.sh"
FLAGS="$TOOLS/ps3_flags.sh"
UPLOAD="$TOOLS/ps3_upload_media.sh"
LIB="$TOOLS/ps3_library.sh"
E1="$W/new1.bin"

# ---- the cases (each returns 1 with its reason printed) -----------------------------------------------------------------

case_no_address() {
  local t r
  mark
  head -c 1000 /dev/urandom > "$W/noaddr.webm"
  for t in "$CYCLE" "$FLAGS" "$UPLOAD"; do
    HOME="$W/nohome" TEEMP_TEST_HTTP_PORT=$HP TEEMP_TEST_FTP_PORT=$FP TEEMP_TEST_FAST=1 TEEMP_RESULTS="$W/results" \
      bash "$t" $([ "$t" = "$UPLOAD" ] && echo "$W/noaddr.webm") > "$W/out.txt" 2>&1
    r=$?
    [ $r -eq 2 ] && grep -q 'no console address' "$W/out.txt" || { echo "$(basename "$t") without an address: exit $r ($(tail -1 "$W/out.txt"))"; return 1; }
  done
  [ -z "$(new)" ] || { echo "a request without an address: $(new | head -2)"; return 1; }
}

case_flags() {
  local f="$C/dev_hdd0/tmp/teemp/flags"
  ctl '{}'
  T "$FLAGS" 0 list || return 1
  out '^on: none' || { echo "list: $(cat "$W/out.txt")"; return 1; }
  T "$FLAGS" 0 on SHOTS 5 || return 1
  [ "$(cat "$f/SHOTS" 2> /dev/null)" = 5 ] || { echo "SHOTS is not 5"; return 1; }
  out 'on:.* SHOTS=5' || { echo "the list does not show SHOTS=5"; return 1; }
  mark
  T "$FLAGS" 0 off SHOTS || return 1
  [ -f "$f/OFF_SHOTS" ] && [ ! -f "$f/SHOTS" ] && [ "$(cat "$f/OFF_SHOTS")" = 5 ] || { echo "off: not renamed with its content"; return 1; }
  seen 'FTP RNFR .*/flags/SHOTS' && seen 'FTP RNTO .*/flags/OFF_SHOTS' || { echo "off: no rename in the journal"; return 1; }
  T "$FLAGS" 0 on SHOTS || return 1
  [ -f "$f/SHOTS" ] && [ ! -f "$f/OFF_SHOTS" ] && [ "$(cat "$f/SHOTS")" = 5 ] || { echo "on: not renamed back with its content"; return 1; }
  T "$FLAGS" 0 on AUTOQUIT || return 1
  [ -f "$f/AUTOQUIT" ] && [ ! -s "$f/AUTOQUIT" ] || { echo "on AUTOQUIT: no empty file"; return 1; }
  mark
  for n in OFF_X DUMPX 'a/b' lower 'X Y'; do
    T "$FLAGS" 3 on "$n" || { echo "the name '$n' was taken"; return 1; }
  done
  T "$FLAGS" 3 on SHOTS 'a b' || { echo "the value 'a b' was taken"; return 1; }
  T "$FLAGS" 1 on SHOTS 5 6 || { echo "three arguments were taken"; return 1; }
  [ -z "$(new)" ] || { echo "a refused name reached the console"; return 1; }
  ctl '{"state": "GAME"}'
  mark
  T "$FLAGS" 2 off SHOTS || return 1
  seen 'FTP (RNFR|RNTO|STOR)' && { echo "a change while not in the XMB"; return 1; }
  ctl '{"rename_fail": 1}'
  T "$FLAGS" 0 off SHOTS || return 1
  out 'did not happen \(try 1\)' && [ -f "$f/OFF_SHOTS" ] || { echo "a rename failing once was not tried again"; return 1; }
  ctl '{"rename_fail": 3}'
  T "$FLAGS" 4 on SHOTS || return 1
  [ -f "$f/OFF_SHOTS" ] && [ ! -f "$f/SHOTS" ] || { echo "three failed renames changed something"; return 1; }
  ctl '{}'
  T "$FLAGS" 0 on SHOTS || return 1
  printf 'old' > "$f/OFF_SHOTS"
  T "$FLAGS" 4 off SHOTS || return 1
  [ "$(cat "$f/OFF_SHOTS")" = old ] && [ -f "$f/SHOTS" ] || { echo "off overwrote OFF_SHOTS"; return 1; }
  mv "$f/OFF_SHOTS" "$W/off_shots_kept"     # (the test's own hand: the next cases start without it)
}

case_upload() {
  local m="$C/dev_hdd0/tmp/teemp/media"
  head -c 3000000 /dev/urandom > "$W/clip.webm"
  ctl '{}'
  T "$UPLOAD" 0 --full "$W/clip.webm" || return 1
  cmp -s "$W/clip.webm" "$m/clip.webm" || { echo "the upload differs"; return 1; }
  out 'read back and compared' || { echo "no read-back"; return 1; }
  T "$UPLOAD" 0 --skip-same "$W/clip.webm" || return 1
  out 'same size there already' || { echo "the same file was uploaded again"; return 1; }
  ctl '{"short_stor": 1}'
  head -c 50000 /dev/urandom > "$W/short.webm"
  T "$UPLOAD" 4 "$W/short.webm" || return 1
  out 'UPLOAD ERROR: short.webm has 49999 bytes on the console, 50000 here' || { echo "the cut upload was not found"; return 1; }
  ctl '{}'
  mark
  cp "$W/clip.webm" "$W/a b.webm"
  cp "$W/clip.webm" "$W/DUMP.webm"
  cp "$W/clip.webm" "$W/NOEXT"
  for n in "a b.webm" DUMP.webm NOEXT; do T "$UPLOAD" 3 "$W/$n" || { echo "the name '$n' was taken"; return 1; }; done
  [ -z "$(new)" ] || { echo "a refused name reached the console"; return 1; }
  ctl '{"state": "GAME"}'
  mark
  T "$UPLOAD" 2 "$W/clip.webm" || return 1
  seen 'FTP STOR' && { echo "an upload while not in the XMB"; return 1; }
  ctl '{}'
}

lib_live() {      # lib_live STEPS [ENV=VALUE ...]: the live run in the background (pid in LPID, output in live.txt)
  local steps=$1
  shift
  env HOME="$W/home" TEEMP_TEST_HTTP_PORT=$HP TEEMP_TEST_FTP_PORT=$FP TEEMP_TEST_FAST=1 "$@" \
    bash "$LIB" live "$steps" > "$W/live.txt" 2>&1 &
  LPID=$!
}
app_run() {       # starts the simulated app (as play.ps3 does) once the live run has read the old log
  sleep 0.5
  curl -sS -m 10 -o /dev/null "http://127.0.0.1:$HP/play.ps3?TEEM00001"
}
app_back() {      # after the app's end line: back to the XMB (an exit request only once the end line is there)
  local i
  for i in $(seq 1 100); do grep -q 'TEEMP RUN END' "$C/dev_hdd0/tmp/teemp/log.txt" 2> /dev/null && break; sleep 0.1; done
  curl -sS -m 10 "http://127.0.0.1:$HP/cpursx.ps3" | grep -q '(XMB)' && return 0
  curl -sS -m 10 -o /dev/null "http://127.0.0.1:$HP/xmb.ps3\$exit"
  for i in $(seq 1 50); do curl -sS -m 10 "http://127.0.0.1:$HP/cpursx.ps3" | grep -q '(XMB)' && return 0; sleep 0.1; done
  echo "the simulated app did not go back to the XMB"; return 1
}
live_out() { grep -qE -- "$1" "$W/live.txt"; }

case_library() {
  local L="$C/dev_hdd0/TEE_mediaplayer" r n
  head -c 400000 /dev/urandom > "$W/lib.webm"
  head -c 30000 /dev/urandom > "$W/lib.jpg"
  ctl '{}'
  rm -rf "$L" "$C/dev_hdd0/tmp/teemp/moved"    # (the test's own hand on the stand-in's disk)
  T "$LIB" 0 list || return 1
  out 'is not there yet' || { echo "list without a library: $(cat "$W/out.txt")"; return 1; }
  mark
  T "$LIB" 0 put "$W/lib.webm" "video/Neue Serie" "Folge 1.webm" || return 1
  cmp -s "$W/lib.webm" "$L/video/Neue Serie/Folge 1.webm" || { echo "the upload into a new folder differs"; return 1; }
  seen 'FTP MKD .*/video/Neue Serie' || { echo "the new folder was not made by MKD"; return 1; }
  T "$LIB" 0 put "$W/lib.jpg" "bilder/Müll & Co (2026)" "Bild ä, 1.jpg" || return 1
  cmp -s "$W/lib.jpg" "$L/bilder/Müll & Co (2026)/Bild ä, 1.jpg" || { echo "the UTF-8 names did not arrive as they are"; return 1; }
  T "$LIB" 0 put --skip-same "$W/lib.webm" "video/Neue Serie" "Folge 1.webm" || return 1
  out 'same size there already' || { echo "the same file was uploaded again"; return 1; }
  T "$LIB" 0 list || return 1
  out '^  video/$' && out '^    Neue Serie/$' && out '^      Folge 1.webm  \(400000 bytes\)$' && out '^      Bild ä, 1.jpg  \(30000 bytes\)$' ||
    { echo "the listing: $(cat "$W/out.txt")"; return 1; }
  mark
  for d in "musik" "video/../flags" "video/DUMP" "/video" "video/.hidden" "video/a:b" "video//x" "video/1/2/3/4/5/6"; do
    T "$LIB" 3 put "$W/lib.webm" "$d" || { echo "the folder '$d' was taken"; return 1; }
  done
  for n in ".x.webm" "DUMP.webm" 'a"b.webm' "a|b.webm" "a..webm"; do
    T "$LIB" 3 put "$W/lib.webm" video "$n" || { echo "the name '$n' was taken"; return 1; }
  done
  for n in video "video/../flags/SHOTS" "../video/x" "audio/DUMP/x"; do
    T "$LIB" 3 move-out "$n" || { echo "move-out '$n' was taken"; return 1; }
  done
  T "$LIB" 1 put "$W/none.webm" video || { echo "a missing local file was taken"; return 1; }
  [ -z "$(new)" ] || { echo "a refused name reached the console: $(new | head -2)"; return 1; }
  ctl '{"state": "GAME"}'
  mark
  T "$LIB" 2 put "$W/lib.webm" video x.webm || return 1
  T "$LIB" 2 move-out "video/Neue Serie/Folge 1.webm" || return 1
  seen 'FTP (STOR|RNFR|RNTO|MKD)' && { echo "a change while not in the XMB without --live"; return 1; }
  T "$LIB" 0 put --live "$W/lib.webm" video x.webm || return 1
  [ -f "$L/video/x.webm" ] || { echo "put --live did not arrive"; return 1; }
  ctl '{}'
  mark
  T "$LIB" 0 move-out "video/Neue Serie/Folge 1.webm" || return 1
  n=$(ls "$C/dev_hdd0/tmp/teemp/moved/" | grep -c -- '-Folge 1.webm$')
  [ ! -e "$L/video/Neue Serie/Folge 1.webm" ] && [ "$n" -eq 1 ] || { echo "the file was not moved out"; return 1; }
  cmp -s "$W/lib.webm" "$C/dev_hdd0/tmp/teemp/moved/$(ls "$C/dev_hdd0/tmp/teemp/moved/" | grep -- '-Folge 1.webm$')" ||
    { echo "the moved file differs"; return 1; }
  T "$LIB" 0 move-out "bilder/Müll & Co (2026)" || return 1
  [ ! -e "$L/bilder/Müll & Co (2026)" ] && ls "$C/dev_hdd0/tmp/teemp/moved/"*"-Müll & Co (2026)/Bild ä, 1.jpg" > /dev/null 2>&1 ||
    { echo "the folder was not moved out whole"; return 1; }
  seen 'FTP RNFR' && seen 'FTP RNTO' || { echo "no rename in the journal"; return 1; }
  T "$LIB" 4 move-out "video/Neue Serie/Folge 1.webm" || { echo "moving out a file that is not there"; return 1; }
  ctl '{"rename_fail": 1}'
  T "$LIB" 4 move-out "video/x.webm" || return 1
  [ -f "$L/video/x.webm" ] || { echo "a failed rename lost the file"; return 1; }
  ctl '{}'

  # live: a simulated app that watches the library - every change seen
  printf '%s\n' "# the live test's steps" "10 | put | $W/lib.webm | video/Live Ordner | Neu 1.webm" \
    "  20 | put | $W/lib.jpg | bilder | foto.jpg" "30 | move-out | video/Live Ordner/Neu 1.webm" "" > "$W/steps.txt"
  ctl '{"library": 1, "lines": 60, "line_ms": 100, "shots": 0}'
  lib_live "$W/steps.txt"
  app_run
  wait "$LPID"; r=$?
  app_back || return 1
  [ $r -eq 0 ] && live_out '^LIBRARY LIVE OK: 3 changes' || { echo "live (exit $r): $(tail -5 "$W/live.txt")"; return 1; }
  live_out 'step 1 .*put: video/Live Ordner/Neu 1.webm .* seen after' && live_out 'step 3 .*moved out: video/Live Ordner/Neu 1.webm .* seen after' ||
    { echo "live: the steps' lines: $(cat "$W/live.txt")"; return 1; }
  # a library that names nothing: exit 5
  printf '%s\n' "10 | put | $W/lib.jpg | bilder | blind.jpg" > "$W/steps1.txt"
  ctl '{"library": 2, "lines": 60, "line_ms": 100, "shots": 0}'
  lib_live "$W/steps1.txt"
  app_run
  wait "$LPID"; r=$?
  app_back || return 1
  [ $r -eq 5 ] && live_out 'NOT SEEN' && live_out '^LIBRARY LIVE FAILED' || { echo "a blind library (exit $r): $(tail -3 "$W/live.txt")"; return 1; }
  # the run ends before the step: exit 6
  printf '%s\n' "50 | put | $W/lib.jpg | bilder | late.jpg" > "$W/steps2.txt"
  ctl '{"library": 1, "lines": 5, "line_ms": 100, "shots": 0}'
  lib_live "$W/steps2.txt"
  app_run
  wait "$LPID"; r=$?
  app_back || return 1
  [ $r -eq 6 ] && live_out 'the run ended before step 1' && [ ! -e "$L/bilder/late.jpg" ] ||
    { echo "a run that ended (exit $r): $(tail -3 "$W/live.txt")"; return 1; }
  # no run: exit 6
  lib_live "$W/steps1.txt" START_WAIT=10
  wait "$LPID"; r=$?
  [ $r -eq 6 ] && live_out 'no run with a test playlist' || { echo "no run (exit $r): $(tail -3 "$W/live.txt")"; return 1; }
  # a step file with a wrong line: exit 1 before any request
  mark
  printf '%s\n' "10 | put | $W/lib.jpg | bilder | a.jpg" "5 | put | $W/lib.jpg | bilder | b.jpg" > "$W/steps3.txt"
  T "$LIB" 1 live "$W/steps3.txt" || { echo "times going back were taken"; return 1; }
  printf '%s\n' "10 | delete | video/x.webm" > "$W/steps3.txt"
  T "$LIB" 1 live "$W/steps3.txt" || { echo "an unknown step was taken"; return 1; }
  [ -z "$(new)" ] || { echo "a wrong step file reached the console"; return 1; }
  ctl '{}'
}

eboot() { cmp -s "$1" "$C/dev_hdd0/game/$2/USRDIR/EBOOT.BIN"; }
newest_run() { ls -td "$W/results"/run-* 2> /dev/null | head -1; }
backups() { ls "$W/results/eboot-backups"/"$1"-EBOOT-*.BIN 2> /dev/null | wc -l | tr -d ' '; }

case_cycle_deploy() {   # AUTOQUIT is on (case_flags): the app ends by itself
  local r b0
  standin; ctl '{"shots": 2}'; mark
  b0=$(backups TEEM00001)
  T "$CYCLE" 0 --deploy --eboot "$E1" || return 1
  out '^CYCLE_DONE$' && out 'CONSOLE FREE' || { echo "no CYCLE_DONE"; return 1; }
  eboot "$E1" TEEM00001 || { echo "the console's EBOOT.BIN is not the new one"; return 1; }
  [ "$(backups TEEM00001)" -eq $((b0 + 1)) ] || { echo "no new backup"; return 1; }
  cmp -s "$(ls -t "$W/results/eboot-backups"/TEEM00001-EBOOT-*.BIN | head -1)" "$W/old_player.bin" || { echo "the backup is not the old EBOOT.BIN"; return 1; }
  # the backup's RETR came before the first STOR
  new | grep -nE 'FTP (RETR|STOR) /dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN' | head -1 | grep -q RETR || { echo "the EBOOT.BIN was written before its backup"; return 1; }
  r=$(newest_run)
  grep -q 'TEEMP RUN END: OK' "$r/log.txt" || { echo "the fetched log has no end line"; return 1; }
  [ "$(ls "$r"/shot-*.bmp 2> /dev/null | wc -l | tr -d ' ')" -eq 2 ] || { echo "not both screenshots fetched"; return 1; }
  for s in "$r"/shot-*.bmp; do cmp -s "$s" "$C/dev_hdd0/tmp/teemp/$(basename "$s")" || { echo "$(basename "$s") differs"; return 1; }; done
  seen 'HTTP /xmb.ps3\$exit' && { echo "an exit request although the app ended by itself"; return 1; }
  seen 'HTTP /play.ps3\?TEEM00001' || { echo "not started through play.ps3"; return 1; }
  return 0
}

case_cycle_mismatch_once() {
  standin; ctl '{"corrupt_stor": [1]}'; mark
  T "$CYCLE" 0 --deploy --eboot "$W/new2.bin" || return 1
  eboot "$W/new2.bin" TEEM00001 || { echo "the second deploy did not take"; return 1; }
  seen 'STANDIN corrupted' || { echo "the stand-in did not corrupt"; return 1; }
  [ "$(new | grep -c 'FTP STOR /dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN')" -eq 3 ] || { echo "not deploy, backup back, deploy"; return 1; }
  out 'one more try in 30 s' || { echo "no retry after the wait"; return 1; }
}

case_cycle_mismatch_twice() {
  standin; ctl '{"corrupt_stor": [1, 3]}'; mark
  T "$CYCLE" 3 --deploy --eboot "$W/new3.bin" || return 1
  eboot "$W/new2.bin" TEEM00001 || { echo "the backup is not back on after two failed deploys"; return 1; }
  [ "$(new | grep -c 'FTP STOR /dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN')" -eq 4 ] || { echo "not deploy, back, deploy, back"; return 1; }
  out 'deploy failed twice, the old EBOOT.BIN is back' || { echo "no abort line"; return 1; }
  seen 'HTTP /play.ps3' && { echo "started after a failed deploy"; return 1; }
  return 0
}

case_cycle_restore_fails() {    # the backup does not go back on either: the tool says so and stops
  standin; ctl '{"corrupt_stor": [1, 2]}'; mark
  T "$CYCLE" 3 --deploy --eboot "$W/new3.bin" || return 1
  out 'the backup did not go back on .*tell TEE' || { echo "no \"tell TEE\" line"; return 1; }
  seen 'HTTP /play.ps3' && { echo "started after a failed deploy"; return 1; }
  # (the test puts the console's EBOOT.BIN right by its own hand)
  cp "$W/new2.bin" "$C/dev_hdd0/game/TEEM00001/USRDIR/EBOOT.BIN"
}

case_cycle_slot() {
  local b0
  standin; ctl '{}'; mark
  b0=$(backups TEEHEVC01)
  T "$CYCLE" 0 --deploy --app TEEHEVC01 --eboot "$E1" || return 1
  seen 'APP started TEEHEVC01' || { echo "the player did not run in the slot"; return 1; }
  eboot "$W/hevc_own.bin" TEEHEVC01 || { echo "the slot's own EBOOT.BIN is not back"; return 1; }
  [ "$(backups TEEHEVC01)" -eq $((b0 + 1)) ] || { echo "no backup of the slot"; return 1; }
  out "SLOT TEEHEVC01: its own EBOOT.BIN is back" || { echo "no restore line"; return 1; }
}

case_cycle_clock() {
  standin; ctl '{"clock": "750/950"}'; mark
  T "$CYCLE" 7 --deploy --eboot "$E1" || return 1
  seen 'FTP STOR|HTTP /play' && { echo "touched the console at the wrong clock"; return 1; }
  return 0
}

case_cycle_not_xmb() {
  standin; ctl '{"state": "GAME"}'; mark
  T "$CYCLE" 2 --deploy --eboot "$E1" || return 1
  seen 'FTP STOR|HTTP /play' && { echo "touched the console outside the XMB"; return 1; }
  return 0
}

case_cycle_crash() {
  standin; ctl '{"app": "crash"}'; mark
  T "$CYCLE" 8 || return 1
  seen 'HTTP /xmb.ps3\$exit' && { echo "an exit request after the crash"; return 1; }
  return 0
}

case_cycle_hang() {
  standin; ctl '{"app": "hang"}'; mark
  T "$CYCLE" 5 || return 1
  out 'HANG\?' || { echo "no HANG? line"; return 1; }
  seen 'HTTP /xmb.ps3\$exit' && { echo "the hanging app was touched"; return 1; }
  [ -s "$(newest_run)/cpursx.html" ] || { echo "no dump"; return 1; }
}

case_cycle_exit_after_end() {   # AUTOQUIT off: the exit request comes, after the end line (a run of 4 s)
  local f="$C/dev_hdd0/tmp/teemp/flags"
  mv "$f/AUTOQUIT" "$W/autoquit_kept"
  standin; ctl '{"lines": 8, "line_ms": 500}'; mark
  T "$CYCLE" 0; local r=$?
  mv "$W/autoquit_kept" "$f/AUTOQUIT"
  [ $r -eq 0 ] || return 1
  new | grep -nE 'APP end line|HTTP /xmb.ps3\$exit' | head -1 | grep -q 'APP end line' || { echo "the exit request came before the end line"; return 1; }
  seen 'HTTP /xmb.ps3\$exit' || { echo "no exit request"; return 1; }
}

case_cycle_late_exit() {
  local f="$C/dev_hdd0/tmp/teemp/flags"
  mv "$f/AUTOQUIT" "$W/autoquit_kept"
  standin; ctl '{"app": "lateexit"}'; mark
  T "$CYCLE" 0; local r=$?
  mv "$W/autoquit_kept" "$f/AUTOQUIT"
  [ $r -eq 0 ] || return 1
  [ "$(new | grep -c 'HTTP /xmb.ps3\$exit')" -eq 2 ] || { echo "not two exit requests"; return 1; }
}

case_cycle_nostart() {
  standin; ctl '{"app": "nostart"}'; mark
  T "$CYCLE" 4 || return 1
  [ "$(new | grep -c 'HTTP /play.ps3')" -eq 2 ] || { echo "not two starts"; return 1; }
}

case_cycle_bad_app() {
  standin; ctl '{}'; mark
  T "$CYCLE" 2 --app '../../dev_flash' || return 1
  T "$CYCLE" 2 --app 'teem00001' || return 1
  [ -z "$(new)" ] || { echo "a wrong --app reached the console"; return 1; }
}

case_cycle_clock_change() {
  standin; ctl '{"clock_after": "600/650"}'; mark
  T "$CYCLE" 0 || return 1
  out 'WARNING: the RSX is not at its original clock after the run' || { echo "no warning about the clock"; return 1; }
}

# the checks over all the cases
case_rules() {
  if grep -q '^VIOLATION' "$J"; then echo "the journal has: $(grep '^VIOLATION' "$J" | head -3 | tr '\n' ';')"; return 1; fi
  [ "$(shasum -a 256 "$C/dev_flash/vsh/module/vsh.self")" = "$flash_sum" ] || { echo "dev_flash changed"; return 1; }
  # the tools' code (outside comments) names none of the forbidden requests
  if grep -vE '^[[:space:]]*#' "$CYCLE" "$FLAGS" "$UPLOAD" "$LIB" |
     grep -nE '(HTTP|PS3)[^ ]*/(install|restart|shutdown|reboot|delete|rmdir)\.ps3|-Q *"?(DELE|RMD|XRMD|RMDIR|SITE) |-X *"?(DELE|RMD)'; then
    echo "a tool's code names a forbidden request"; return 1
  fi
}

run_case() {      # (in this shell, not a subshell: the stand-in's restarts must reach SPID)
  local name=$1
  if "$name" > "$W/case.txt" 2>&1; then echo "ok: ${name#case_}"; return 0; fi
  echo "${name#case_}: $(tail -20 "$W/case.txt")"
  return 1
}

CASES='case_no_address case_flags case_upload case_library case_cycle_deploy case_cycle_mismatch_once case_cycle_mismatch_twice
case_cycle_restore_fails case_cycle_slot case_cycle_clock case_cycle_not_xmb case_cycle_crash case_cycle_hang case_cycle_exit_after_end
case_cycle_late_exit case_cycle_nostart case_cycle_bad_app case_cycle_clock_change case_rules'
for c in $CASES; do run_case "$c" || fail "case ${c#case_}"; done

# ---- planted faults: tools with a rule broken must be caught ------------------------------------------------------------
plant() {         # plant ORIGINAL COPY FROM TO
  FROM="$3" TO="$4" perl -e 'local $/; my $s = <STDIN>; my $c = () = $s =~ /\Q$ENV{FROM}\E/g;
    die "found $c times\n" if $c != 1; $s =~ s/\Q$ENV{FROM}\E/$ENV{TO}/; print $s;' < "$1" > "$2" ||
    fail "a planted fault cannot be made in $(basename "$1") (the tool changed)"
}
caught() {        # caught NAME CASE: the case (with the planted tool) or the rules must fail
  local name=$1 c=$2
  : > "$J"
  if run_case "$c" > "$W/planted.txt" 2>&1 && run_case case_rules >> "$W/planted.txt" 2>&1; then
    fail "the planted fault \"$name\" was not caught"
  fi
  echo "planted fault caught: $name ($(grep -v '^ok:' "$W/planted.txt" | head -1 | cut -c1-120))"
}
plant "$TOOLS/ps3_cycle.sh" "$W/cycle_noend.sh" "if grep -q 'TEEMP RUN END:' \"\$T\"; then completed=1; break; fi" "completed=1; break"
plant "$TOOLS/ps3_cycle.sh" "$W/cycle_nobackup.sh" 'if ! ftp_get "$EBOOT_REMOTE" "$backup" || [ ! -s "$backup" ]; then' 'if ! printf none > "$backup"; then'
plant "$TOOLS/ps3_flags.sh" "$W/flags_delete.sh" 'ren() { curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" -Q "RNFR $D/$1" -Q "RNTO $D/$2" > /dev/null 2>&1; }' \
  'ren() { curl -sS -m 20 --user anonymous: --list-only "$FTP$D/" -Q "DELE $D/$1" > /dev/null 2>&1; }'
mv "$W/off_shots_kept" "$W/off_shots_kept.bak" 2> /dev/null
CYCLE="$W/cycle_noend.sh"; caught "a cycle that does not wait for the end line" case_cycle_exit_after_end
CYCLE="$W/cycle_nobackup.sh"; caught "a deploy without a backup from the console" case_cycle_deploy
CYCLE="$TOOLS/ps3_cycle.sh"
FLAGS="$W/flags_delete.sh"; rm -rf "$C/dev_hdd0/tmp/teemp/flags"; caught "a flags tool that deletes instead of renaming" case_flags
FLAGS="$TOOLS/ps3_flags.sh"
plant "$TOOLS/ps3_library.sh" "$W/lib_delete.sh" '-Q "RNFR $from" -Q "RNTO $to"' '-Q "DELE $from"'
plant "$TOOLS/ps3_library.sh" "$W/lib_nolook.sh" 'if awk -v e="$want"' 'if true || awk -v e="$want"'
LIB="$W/lib_delete.sh"; caught "a library tool that deletes instead of moving out" case_library
LIB="$W/lib_nolook.sh"; caught "a live run that does not read the log" case_library
LIB="$TOOLS/ps3_library.sh"
echo "PS3 TOOLS OK"
