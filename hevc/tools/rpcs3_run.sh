#!/bin/bash
# rpcs3_run.sh [--no-build] MODE - runs TEE HEVC SPU Test in RPCS3 (never on the console) and checks its log.
#   rpcs3_run.sh selftest     the self-test, with its terminate tests; the verdict line is "RPCS3 SELFTEST OK" only
#                             when the log's last line is "TEEHEVC RUN END: OK (version ...)" and it has the line
#                             "SELFTEST OK" - else "RPCS3 SELFTEST FAILED: <why>" (exit 1)
#   rpcs3_run.sh stage1       the stage-1 flow (flags STAGE1, LIMIT60) on f12_slices (4 slices a picture), f05_b
#                             (B pictures, TMVP) and elden_1080p60_8M (a real 1080p stream, its first 60 pictures),
#                             each with the Mac's record hashes (tools/make_rhash.mjs, made anew); "RPCS3 STAGE1 OK"
#                             only when every picture's record hash equals the Mac's, the three streams are complete
#                             and the log ends with "TEEHEVC RUN END: OK". (RPCS3's times say nothing.)
#   rpcs3_run.sh stage2       the stage-2 flow (flags STAGE2, LIMIT30: entropy on SPE 0, pixels on SPE 1) on f02_intra
#                             (intra with deblocking and SAO), f06_tools (B pictures with TMVP, weighted prediction,
#                             AMP, transform skip) and elden_1080p60_8M (a real 1080p stream), the first 30 pictures
#                             each, with their references (<name>.framemd5, or <name>.vt.framemd5 where it differs:
#                             check_mac.mjs's rule); "RPCS3 STAGE2 OK" only when every output picture's MD5 equals the
#                             reference, the three streams ran and the log ends with "TEEHEVC RUN END: OK"
#   rpcs3_run.sh module       the module test (flags MODULE, SPLIT2x2, LIMIT30, PACED: the building block tee_hevc on
#                             2 entropy + 2 pixel SPEs, a timed and an exact pass per stream) on f02_intra, f06_tools,
#                             f12_slices (4 slices a picture), f20_cra (open GOP, CRA pictures) and elden_1080p60_8M
#                             (a real 1080p stream), the first 30 pictures each, with their references (as stage2);
#                             "RPCS3 MODULE OK" only when every stream's MODULE line says status=OK with every output
#                             picture equal to the reference, no PIC line says md5=BAD, the MODULE DONE line has
#                             streams=5 and mismatches=0, and the log ends with "TEEHEVC RUN END: OK"
#                             (leaf 1.5.2: on 2 entropy SPEs the pictures' entropy follows the collocated pictures'
#                             progress lines; every stream set up for 3840x2160: the picture block carved by its size)
#                             (leaf 1.5.5: PACED - the timed pass with the display thread, Annex B fed in 64 KB pieces;
#                             every stream's line must have the display's count with every picture shown; the picture
#                             buffers from the memory left, the "MODULE memory" line with the budget)
#   rpcs3_run.sh modulex      the same streams and checks with all six SPEs - the decoder's default split, 1 entropy +
#                             5 pixel SPEs at the start, and an SPE switching its program every 8 pictures (SWITCH8:
#                             thp_spe_stop / thp_spe_start with the other program; every stream's MODULE line must say
#                             switches > 0) - every picture in CTB-row bands (BANDS1), LENGTH (MP4-like samples with an
#                             hvcC record), PACED200 (the display with a start buffer of 200 ms): "RPCS3 MODULEX OK"
#   rpcs3_run.sh list         the modes
#   --no-build                runs the .self as it is (default: "build.sh fast" first, so the run tests the sources)
#
# A mode is one row of MODES below (its flag files besides AUTOQUIT, its time limit in seconds) and two functions:
#   mode_<name>_prepare      puts what the run needs into the stream folder $U (streams, references) - may do
#                            nothing; returns non-zero to give up
#   mode_<name>_check LOG    prints the verdict as its last line ("RPCS3 <NAME> OK" or "RPCS3 <NAME> FAILED: ...")
#                            and returns 0 only for a pass
#
# RPCS3 (~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app, or $RPCS3_APP) runs with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/hevc-home - cloned once from cabac-test-home - and that home's test-config.yml (no
# sound, RPCS3 ends with the app): the user's RPCS3 settings stay untouched. The app reads streams and flags from
# /dev_hdd0/game/TEEHEVC01/USRDIR/streams there ($U: RPCS3 empties /dev_hdd0/tmp at boot); its log is the newest
# dev_hdd0/tmp/teehevc/hevc-*.log of this run, copied to hevc/results/rpcs3-<mode>-<name>. AUTOQUIT is always set,
# so the app ends by itself; RPCS3 then often hangs in its teardown and is stopped once the log has its run end line.
# Earlier runs' flag files (no dot in the name) are removed from $U first - a folder of this private test home,
# not the console's. RPCS3's times say nothing about the console's.

# (the checks run it as "sh rpcs3_run.sh": go on under bash, once)
if [ -z "${THEVC_BASH:-}" ]; then export THEVC_BASH=1; exec /bin/bash "$0" "$@"; fi
unset THEVC_BASH
set -uo pipefail

#   name       flags (comma-separated; - for none)             time limit (s)
MODES='
selftest     SELFTEST,SELFTEST_TERM                          900
stage1       STAGE1,LIMIT60                                  2400
stage2       STAGE2,LIMIT30                                  3600
module       MODULE,SPLIT2x2,LIMIT30,PACED                   3600
modulex      MODULE,SWITCH8,BANDS1,LENGTH,LIMIT30,PACED200   3600
'

mode_selftest_prepare() {
  return 0                               # (no streams: the self-test only needs its flags)
}

mode_selftest_check() {
  local log=$1 last
  last=$(grep -v '^[[:space:]]*$' "$log" | tail -1)
  if ! printf '%s\n' "$last" | grep -Eq '^[0-9:]{8}  \+[0-9:]{8}  TEEHEVC RUN END: OK \(version [^)]+\)$'; then
    echo "RPCS3 SELFTEST FAILED: the log does not end with \"TEEHEVC RUN END: OK\" (its last line: ${last:-none})"
    return 1
  fi
  if ! grep -Eq '^[0-9:]{8}  \+[0-9:]{8}  SELFTEST OK' "$log"; then
    echo "RPCS3 SELFTEST FAILED: the log has no \"SELFTEST OK\" line"
    return 1
  fi
  echo "RPCS3 SELFTEST OK"
}

STAGE1_STREAMS='f12_slices f05_b elden_1080p60_8M'

mode_stage1_prepare() {
  local src=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams} f n
  # exactly these streams in the private stream folder (earlier runs' streams go: this is RPCS3's test home)
  for f in "$U"/*.hevc "$U"/*.rhash; do
    [ -f "$f" ] && rm -f "$f"
  done
  if ! node "$HEVC/tools/make_rhash.mjs" "$(echo $STAGE1_STREAMS | tr ' ' ',')" > "$RES/rpcs3-stage1-rhash.txt" 2>&1; then
    tail -5 "$RES/rpcs3-stage1-rhash.txt"
    return 1
  fi
  for n in $STAGE1_STREAMS; do
    for f in "$src/$n.hevc" "$src/$n.rhash"; do
      cp -c "$f" "$U/" 2> /dev/null || cp "$f" "$U/" || return 1
    done
  done
  echo "streams: $STAGE1_STREAMS (with their .rhash)"
}

mode_stage1_check() {
  local log=$1 last n line
  last=$(grep -v '^[[:space:]]*$' "$log" | tail -1)
  for n in $STAGE1_STREAMS; do
    line=$(sed -E 's/^[0-9:]{8}  \+[0-9:]{8}  //' "$log" | grep -E "^STAGE1 $n pictures=" | tail -1)
    if [ -z "$line" ]; then
      echo "RPCS3 STAGE1 FAILED: no STAGE1 line for $n"
      return 1
    fi
    if ! printf '%s\n' "$line" | awk '{ for (i = 1; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } }
         END { exit !(f["status"] == "OK" && f["pictures"] > 0 && f["pictures"] == f["equal"] && f["pictures"] == f["want"]) }'; then
      echo "RPCS3 STAGE1 FAILED: $(printf '%s' "$line" | cut -c1-200)"
      return 1
    fi
  done
  if grep -E 'PIC [^ ]+ [0-9]+ .*hash=' "$log" | grep -vq 'hash=ok'; then
    echo "RPCS3 STAGE1 FAILED: a picture's record hash differs from the Mac's ($(grep -E 'PIC .*hash=' "$log" | grep -v 'hash=ok' | head -1 | cut -c1-160))"
    return 1
  fi
  if ! grep -Eq 'STAGE1 DONE streams=3 pictures=[0-9]+ mismatches=0' "$log"; then
    echo "RPCS3 STAGE1 FAILED: no \"STAGE1 DONE streams=3 ... mismatches=0\" ($(grep -E 'STAGE1 DONE' "$log" | tail -1 | cut -c1-160))"
    return 1
  fi
  if ! printf '%s\n' "$last" | grep -Eq '^[0-9:]{8}  \+[0-9:]{8}  TEEHEVC RUN END: OK \(version [^)]+\)$'; then
    echo "RPCS3 STAGE1 FAILED: the log does not end with \"TEEHEVC RUN END: OK\" (its last line: ${last:-none})"
    return 1
  fi
  echo "RPCS3 STAGE1 OK"
}

STAGE2_STREAMS='f02_intra f06_tools elden_1080p60_8M'

mode_stage2_prepare() {
  local src=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams} f n
  # exactly these streams and their references in the private stream folder
  for f in "$U"/*.hevc "$U"/*.rhash "$U"/*.framemd5; do
    [ -f "$f" ] && rm -f "$f"
  done
  for n in $STAGE2_STREAMS; do
    cp -c "$src/$n.hevc" "$U/" 2> /dev/null || cp "$src/$n.hevc" "$U/" || return 1
    if [ -f "$src/$n.vt.framemd5" ] && ! cmp -s <(grep -v '^#' "$src/$n.framemd5" | awk -F, '{ print $NF }') \
         <(grep -v '^#' "$src/$n.vt.framemd5" | awk -F, '{ print $NF }'); then
      cp "$src/$n.vt.framemd5" "$U/" || return 1            # (ffmpeg out-voted: VideoToolbox's is the reference)
    else
      cp "$src/$n.framemd5" "$U/" || return 1
    fi
  done
  echo "streams: $STAGE2_STREAMS (with their references)"
}

mode_stage2_check() {
  local log=$1 last n line
  last=$(grep -v '^[[:space:]]*$' "$log" | tail -1)
  for n in $STAGE2_STREAMS; do
    line=$(sed -E 's/^[0-9:]{8}  \+[0-9:]{8}  //' "$log" | grep -E "^STAGE2 $n pictures=" | tail -1)
    if [ -z "$line" ]; then
      echo "RPCS3 STAGE2 FAILED: no STAGE2 line for $n"
      return 1
    fi
    if ! printf '%s\n' "$line" | awk '{ for (i = 1; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } }
         END { exit !(f["status"] == "OK" && f["pictures"] > 0 && f["output"] > 0 && f["output"] == f["equal"]) }'; then
      echo "RPCS3 STAGE2 FAILED: $(printf '%s' "$line" | cut -c1-240)"
      return 1
    fi
  done
  if grep -E 'PIC [^ ]+ [0-9]+ .*md5=' "$log" | grep -vq 'md5=ok'; then
    echo "RPCS3 STAGE2 FAILED: an output picture's MD5 differs ($(grep -E 'PIC .*md5=' "$log" | grep -v 'md5=ok' | head -1 | cut -c1-200))"
    return 1
  fi
  if ! grep -Eq 'STAGE2 DONE streams=3 pictures=[0-9]+ mismatches=0' "$log"; then
    echo "RPCS3 STAGE2 FAILED: no \"STAGE2 DONE streams=3 ... mismatches=0\" ($(grep -E 'STAGE2 DONE' "$log" | tail -1 | cut -c1-160))"
    return 1
  fi
  if ! printf '%s\n' "$last" | grep -Eq '^[0-9:]{8}  \+[0-9:]{8}  TEEHEVC RUN END: OK \(version [^)]+\)$'; then
    echo "RPCS3 STAGE2 FAILED: the log does not end with \"TEEHEVC RUN END: OK\" (its last line: ${last:-none})"
    return 1
  fi
  echo "RPCS3 STAGE2 OK"
}

MODULE_STREAMS='f02_intra f06_tools f12_slices f20_cra elden_1080p60_8M'

mode_module_prepare() {
  local src=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams} f n
  # exactly these streams and their references in the private stream folder (as stage2)
  for f in "$U"/*.hevc "$U"/*.rhash "$U"/*.framemd5; do
    [ -f "$f" ] && rm -f "$f"
  done
  for n in $MODULE_STREAMS; do
    cp -c "$src/$n.hevc" "$U/" 2> /dev/null || cp "$src/$n.hevc" "$U/" || return 1
    if [ -f "$src/$n.vt.framemd5" ] && ! cmp -s <(grep -v '^#' "$src/$n.framemd5" | awk -F, '{ print $NF }') \
         <(grep -v '^#' "$src/$n.vt.framemd5" | awk -F, '{ print $NF }'); then
      cp "$src/$n.vt.framemd5" "$U/" || return 1            # (ffmpeg out-voted: VideoToolbox's is the reference)
    else
      cp "$src/$n.framemd5" "$U/" || return 1
    fi
  done
  echo "streams: $MODULE_STREAMS (with their references)"
}

mode_module_check() {
  local log=$1 last n line
  last=$(grep -v '^[[:space:]]*$' "$log" | tail -1)
  for n in $MODULE_STREAMS; do
    line=$(sed -E 's/^[0-9:]{8}  \+[0-9:]{8}  //' "$log" | grep -E "^MODULE $n pictures=" | tail -1)
    if [ -z "$line" ]; then
      echo "RPCS3 MODULE FAILED: no MODULE line for $n"
      return 1
    fi
    if ! printf '%s\n' "$line" | awk -v want="$MODULE_SPLIT" -v sw="$MODULE_SWITCHES" -v paced="$MODULE_PACED" '{ for (i = 1; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } }
         END { exit !(f["status"] == "OK" && f["output"] > 0 && f["output"] == f["equal"] && f["split"] == want &&
                      (sw == "" || f["switches"] > 0) && f["pics"] != "" &&
                      (paced == "" || (f["paced"] == paced && f["shown"] == f["output"]))) }'; then
      echo "RPCS3 MODULE FAILED: $(printf '%s' "$line" | cut -c1-240)"
      return 1
    fi
  done
  if grep -Eq 'PIC [^ ]+ [0-9]+ .*md5=BAD' "$log"; then
    echo "RPCS3 MODULE FAILED: an output picture's MD5 differs ($(grep -E 'PIC .*md5=BAD' "$log" | head -1 | cut -c1-200))"
    return 1
  fi
  if ! grep -Eq 'MODULE DONE streams=5 pictures=[0-9]+ mismatches=0' "$log"; then
    echo "RPCS3 MODULE FAILED: no \"MODULE DONE streams=5 ... mismatches=0\" ($(grep -E 'MODULE DONE' "$log" | tail -1 | cut -c1-160))"
    return 1
  fi
  if ! printf '%s\n' "$last" | grep -Eq '^[0-9:]{8}  \+[0-9:]{8}  TEEHEVC RUN END: OK \(version [^)]+\)$'; then
    echo "RPCS3 MODULE FAILED: the log does not end with \"TEEHEVC RUN END: OK\" (its last line: ${last:-none})"
    return 1
  fi
  echo "RPCS3 MODULE OK"
}

MODULE_SPLIT=2x2
MODULE_SWITCHES=''
MODULE_PACED=500
mode_modulex_prepare() {
  mode_module_prepare
}

mode_modulex_check() {
  local r
  MODULE_SPLIT=1x5
  MODULE_SWITCHES=1
  MODULE_PACED=200
  r=$(mode_module_check "$1")
  printf '%s\n' "$r" | sed 's/RPCS3 MODULE /RPCS3 MODULEX /'
  printf '%s\n' "$r" | grep -q '^RPCS3 MODULE OK$'
}

# ---- the run ----------------------------------------------------------------------------------------------------
HEVC="$(cd "$(dirname "$0")/.." && pwd)"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/hevc-home"
R="$H/Library/Application Support/rpcs3"
U="$R/dev_hdd0/game/TEEHEVC01/USRDIR/streams"
LOGDIR="$R/dev_hdd0/tmp/teehevc"
SELF="$HEVC/ps3/tee-hevc-spu-test.self"
RES="$HEVC/results"
LOCK="$BASE/hevc-home.lock"

build=1
while [ $# -gt 0 ]; do
  case "$1" in
    --no-build) build=0; shift ;;
    -*) echo "rpcs3_run.sh: unknown option $1" >&2; exit 2 ;;
    *) break ;;
  esac
done
MODE=${1:-}
if [ "$MODE" = list ]; then echo "$MODES" | awk 'NF { print $1 }'; exit 0; fi
case "$MODE" in
  ''|*[!a-z0-9_]*) echo "usage: rpcs3_run.sh [--no-build] MODE   (modes: $(echo "$MODES" | awk 'NF { printf "%s ", $1 }'))" >&2; exit 2 ;;
esac
row=$(echo "$MODES" | awk -v m="$MODE" '$1 == m { print; exit }')
if [ -z "$row" ]; then echo "rpcs3_run.sh: no mode $MODE (modes: $(echo "$MODES" | awk 'NF { printf "%s ", $1 }'))" >&2; exit 2; fi
FLAGS=$(echo "$row" | awk '$2 != "-" { print $2 }' | tr ',' ' ')
LIMIT=$(echo "$row" | awk '{ print $3 }')
case "$LIMIT" in ''|*[!0-9]*) echo "rpcs3_run.sh: mode $MODE has no time limit in MODES" >&2; exit 2 ;; esac
for fl in $FLAGS; do
  case "$fl" in *[!A-Za-z0-9_-]*) echo "rpcs3_run.sh: mode $MODE: flag name not allowed: $fl" >&2; exit 2 ;; esac
done
declare -F "mode_${MODE}_prepare" > /dev/null && declare -F "mode_${MODE}_check" > /dev/null ||
  { echo "rpcs3_run.sh: mode $MODE needs the functions mode_${MODE}_prepare and mode_${MODE}_check" >&2; exit 2; }
NAME=$(echo "$MODE" | tr '[:lower:]' '[:upper:]')
say_fail() { echo "RPCS3 $NAME FAILED: $*"; exit 1; }

mkdir -p "$RES"
if [ $build -eq 1 ]; then
  if ! sh "$HEVC/ps3/build.sh" fast > "$RES/rpcs3-build.txt" 2>&1; then
    tail -20 "$RES/rpcs3-build.txt"
    say_fail "the build failed (hevc/results/rpcs3-build.txt)"
  fi
fi
[ -s "$SELF" ] || say_fail "no $SELF (sh hevc/ps3/build.sh)"
[ -x "$APP" ] || say_fail "no RPCS3 at $APP"

# one run at a time with this home
if pgrep -f "MacOS/rpcs3.*hevc-home" > /dev/null; then say_fail "an RPCS3 with hevc-home is still running"; fi
if ! mkdir "$LOCK" 2> /dev/null; then
  other=$(cat "$LOCK/pid" 2> /dev/null || true)
  if [ -n "$other" ] && kill -0 "$other" 2> /dev/null; then say_fail "another rpcs3_run.sh (pid $other) is running"; fi
  echo "(a lock of an ended run removed: $LOCK)"
  rm -rf "$LOCK"; mkdir "$LOCK" || say_fail "no lock $LOCK"
fi
echo $$ > "$LOCK/pid"
PID=''
stop_rpcs3() {
  [ -n "$PID" ] || return 0
  pkill -P "$PID" 2> /dev/null || true
  kill "$PID" 2> /dev/null || true
  for _ in 1 2 3 4 5; do kill -0 "$PID" 2> /dev/null || break; sleep 1; done
  kill -9 "$PID" 2> /dev/null || true
  wait "$PID" 2> /dev/null || true
  PID=''
}
cleanup() { stop_rpcs3; rm -rf "$LOCK"; }
trap cleanup EXIT
trap 'exit 130' INT TERM

# RPCS3's home for these runs: a clone of the CABAC test's (firmware installed, test-config.yml)
if [ ! -d "$H" ]; then
  [ -d "$BASE/cabac-test-home" ] || say_fail "no $BASE/cabac-test-home to clone"
  cp -cR "$BASE/cabac-test-home" "$H" || say_fail "cloning cabac-test-home failed"
fi
CONFIG="$R/test-config.yml"
[ -f "$CONFIG" ] || say_fail "no $CONFIG"
grep -q 'Exit RPCS3 when process finishes: true' "$CONFIG" || say_fail "$CONFIG does not end RPCS3 with the app"

# the stream folder: earlier runs' flag files go (streams and references stay), this mode's come
mkdir -p "$U" || say_fail "no stream folder $U"
for f in "$U"/*; do
  [ -f "$f" ] || continue
  case "$(basename "$f")" in *.*) ;; *) rm -f "$f" ;; esac
done
for fl in AUTOQUIT $FLAGS; do : > "$U/$fl"; done
"mode_${MODE}_prepare" || say_fail "preparing the run failed"
echo "RPCS3 $MODE: flags AUTOQUIT $FLAGS; time limit ${LIMIT} s"

newest_log() {   # the newest app log, if it was written since $1 (epoch seconds); the path has spaces
  local f
  f=$(ls -t "$LOGDIR"/hevc-*.log 2> /dev/null | head -1)
  if [ -n "$f" ] && [ "$(stat -f %m "$f")" -ge "$1" ]; then echo "$f"; fi
  return 0
}

T0=$(date +%s)
HOME="$H" "$APP" --no-gui --config "$CONFIG" "$SELF" > "$H/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID"
ended=0
while [ $(( $(date +%s) - T0 )) -lt "$LIMIT" ]; do
  if ! kill -0 "$PID" 2> /dev/null; then break; fi
  L=$(newest_log "$T0")
  if [ -n "$L" ] && grep -q 'TEEHEVC RUN END' "$L"; then
    ended=1
    sleep 5                              # (the app ends by itself: AUTOQUIT)
    break
  fi
  sleep 2
done
timed_out=0
if kill -0 "$PID" 2> /dev/null; then
  [ $ended -eq 1 ] || timed_out=1
  stop_rpcs3                             # (it hangs in its teardown, or the run took too long)
fi
echo "RPCS3 ran $(( $(date +%s) - T0 )) s"

L=$(newest_log "$T0")
if [ -z "$L" ]; then
  grep -aE '^·[EF] ' "$H/Library/Caches/rpcs3/RPCS3.log" 2> /dev/null | tail -15
  say_fail "no log of this run in $LOGDIR"
fi
cp "$L" "$RES/rpcs3-$MODE-$(basename "$L")"
echo "log: hevc/results/rpcs3-$MODE-$(basename "$L")"
grep -E 'SELFTEST (summary|FAIL|FAILED|OK|CANCELLED)|STAGE1 |STAGE2 |MODULE |TEE HEVC stops|thp: .*(terminated|lost|did not)|TEEHEVC RUN END' "$L" |
  sed -E 's/^[0-9:]{8}  \+[0-9:]{8}  //' | cut -c1-200
if [ $timed_out -eq 1 ]; then
  grep -aE '^·[EF] ' "$H/Library/Caches/rpcs3/RPCS3.log" 2> /dev/null | tail -15
  say_fail "no run end line within $LIMIT s"
fi
"mode_${MODE}_check" "$L"
