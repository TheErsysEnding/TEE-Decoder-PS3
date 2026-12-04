#!/bin/bash
# rpcs3_plat.sh - gate G3 of leaf 1.5: the PS3 platform (src/plat/ps3/plat_ps3.c and main.c) runs in RPCS3. Builds the
# platform test program (tests/plat/ps3/plat_test.c as mp_main, stubs/stubs_min.c for the display and the sound) with
# player/ps3/Makefile into player/ps3/build/g3, runs its .self in RPCS3 (never on the console) and checks the log
# the platform writes, /dev_hdd0/tmp/teemp/log.txt:
#   - the platform's start lines (the start line, the pad with its enter button, the data folder);
#   - every "PLATTEST <name>: ok" line of the checks (threads of the four priorities, conds with and without a time
#     limit, files beyond 4 GB, folders, the volume list with its sizes, input, the clock) and no FAIL, and
#     "PLATTEST DONE checks=<n> failed=0" with n = the expected count;
#   - the log from four threads: each of the 4 x 50 "PLATTEST logline" lines exactly once and whole; a line of 3000
#     characters cut at the log's line length;
#   - the end: the last line "TEEMP RUN END: OK (version 0.0.2, mp_main 0, quit none)", and RPCS3's process ended by
#     itself (the app returned from main; test-config.yml ends RPCS3 with it) or hung only in its teardown after it.
# The checker first rejects planted faults (a log without its end line, with a FAIL, with a log line missing or twice,
# with a garbled line) - else the gate fails. Verdict: "PLAT RPCS3 OK" (exit 0), else "PLAT RPCS3 FAILED: <why>".
#
# One RPCS3 at a time on this Mac: the lock ~/Library/Caches/tee-player-rpcs3.lock (AGENT-RULES), released by a trap.
# RPCS3 (~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app, or $RPCS3_APP) runs with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/player-plat-home, cloned once from cabac-test-home (firmware installed,
# test-config.yml: no sound, the null renderer, RPCS3 ends with the app, "Enter with cross").

if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
P="$ROOT/player"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-plat-home"
R="$H/Library/Application Support/rpcs3"
LOGF="$R/dev_hdd0/tmp/teemp/log.txt"
SELF="$P/ps3/build/g3/plat-test.self"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
LIMIT=${RPCS3_LIMIT:-600}
WORK=$(mktemp -d "${TMPDIR:-/tmp}/rpcs3_plat.XXXXXX")
CHECKS_WANT=29                            # the checks plat_test.c makes (its check() calls that run)

fail() { echo "PLAT RPCS3 FAILED: $*"; exit 1; }

# ---- the checker --------------------------------------------------------------------------------------------------
check_log() {     # check_log LOG: prints the reason and returns 1 on a fault
  local log=$1 body last n line t j bad
  [ -s "$log" ] || { echo "no log"; return 1; }
  body=$(sed -E 's/^[0-9:]{8} \+ *[0-9]+\.[0-9]{3}  //' "$log")
  last=$(grep -v '^[[:space:]]*$' "$log" | tail -1 | sed -E 's/^[0-9:]{8} \+ *[0-9]+\.[0-9]{3}  //')
  printf '%s\n' "$body" | grep -q '^TEE Media Player PS3 V0.0.2 start: run ' || { echo "no start line"; return 1; }
  printf '%s\n' "$body" | grep -Eq '^plat: pad ready; (cross|circle) confirms' || { echo "no pad line"; return 1; }
  printf '%s\n' "$body" | grep -Eq '^plat: data folder /dev_hdd0/game/' || { echo "no data folder line"; return 1; }
  if printf '%s\n' "$body" | grep -q '^PLATTEST [a-z_0-9]*: FAIL'; then
    echo "a check failed: $(printf '%s\n' "$body" | grep '^PLATTEST [a-z_0-9]*: FAIL' | head -3 | tr '\n' ';' | cut -c1-300)"
    return 1
  fi
  n=$(printf '%s\n' "$body" | grep -c '^PLATTEST [a-z_0-9]*: ok')
  [ "$n" -eq "$CHECKS_WANT" ] || { echo "$n checks ok, $CHECKS_WANT expected"; return 1; }
  printf '%s\n' "$body" | grep -qx "PLATTEST DONE checks=$CHECKS_WANT failed=0" ||
    { echo "no \"PLATTEST DONE checks=$CHECKS_WANT failed=0\" ($(printf '%s\n' "$body" | grep '^PLATTEST DONE' | head -1))"; return 1; }
  for t in 0 1 2 3; do
    for j in $(seq 0 49); do
      n=$(printf '%s\n' "$body" | grep -cx "PLATTEST logline t=$t n=$j")
      [ "$n" -eq 1 ] || { echo "the log line t=$t n=$j is there $n times"; return 1; }
    done
  done
  n=$(printf '%s\n' "$body" | grep -c '^PLATTEST logline')
  [ "$n" -eq 200 ] || { echo "$n log lines of the threads (garbled ones?), 200 expected"; return 1; }
  line=$(grep 'PLATTEST longline' "$log" | head -1)
  [ -n "$line" ] && [ "${#line}" -le 1023 ] && [ "${#line}" -ge 1000 ] || { echo "the long line is ${#line} characters (wanted cut at 1023)"; return 1; }
  [ "$last" = "TEEMP RUN END: OK (version 0.0.2, mp_main 0, quit none)" ] || { echo "the last line is not the end line: ${last:0:200}"; return 1; }
  return 0
}

# ---- the planted faults the checker must catch ----------------------------------------------------------------------
planted() {       # planted GOOD NAME PERL-EXPRESSION: the checker must reject the good log changed so
  local good=$1 name=$2 expr=$3 why
  perl -pe "$expr" "$good" > "$WORK/bad.log"
  if cmp -s "$good" "$WORK/bad.log"; then fail "the planted fault '$name' changed nothing"; fi
  if why=$(check_log "$WORK/bad.log"); then fail "the checker took the planted fault '$name'"; fi
  echo "planted fault caught: $name ($why)"
}

# ---- the build --------------------------------------------------------------------------------------------------------
[ -x "$APP" ] || fail "no RPCS3 at $APP"
make -C "$P/ps3" -j8 BUILD=build/g3 TARGET=plat-test PLAYER_SRCS="$P/src/plat/ps3/plat_ps3.c $P/src/plat/ps3/main.c" \
  BLOCK_SRCS= TP_SRCS= TP_LIBS= FPASM= VPASM= EXTRA_SRCS="$P/tests/plat/ps3/plat_test.c $P/tests/plat/stubs/stubs_min.c" \
  self > "$WORK/build.txt" 2>&1 || { tail -20 "$WORK/build.txt"; fail "the build failed"; }
if grep -qi 'warning' "$WORK/build.txt"; then grep -i warning "$WORK/build.txt" | head -5; fail "the build has warnings"; fi
[ -s "$SELF" ] || fail "no $SELF"

# ---- one RPCS3 at a time ---------------------------------------------------------------------------------------------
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
locked=0
cleanup() { stop_rpcs3; [ $locked -eq 1 ] && rmdir "$LOCK" 2> /dev/null; rm -rf "$WORK"; }
trap cleanup EXIT
trap 'exit 130' INT TERM
waited=0
until mkdir "$LOCK" 2> /dev/null; do
  [ $waited -eq 0 ] && echo "waiting for the RPCS3 lock $LOCK ..."
  sleep 5
  waited=$((waited + 5))
  [ $waited -ge 3600 ] && fail "the RPCS3 lock was not free within an hour"
done
locked=1

# RPCS3's home for these runs: a clone of the CABAC test's (firmware installed, test-config.yml)
if [ ! -d "$H" ]; then
  [ -d "$BASE/cabac-test-home" ] || fail "no $BASE/cabac-test-home to clone"
  cp -cR "$BASE/cabac-test-home" "$H" 2> /dev/null || cp -R "$BASE/cabac-test-home" "$H" || fail "cloning cabac-test-home failed"
fi
CONFIG="$R/test-config.yml"
[ -f "$CONFIG" ] || fail "no $CONFIG"
grep -q 'Exit RPCS3 when process finishes: true' "$CONFIG" || fail "$CONFIG does not end RPCS3 with the app"
mkdir -p "$R/dev_hdd0/tmp/teemp"
[ -f "$LOGF" ] && mv "$LOGF" "$LOGF.before"       # (this test home's own file: the run writes a new one)

T0=$(date +%s)
HOME="$H" "$APP" --no-gui --config "$CONFIG" "$SELF" > "$WORK/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID ($(basename "$SELF"))"
ended=0
exited=0
while [ $(( $(date +%s) - T0 )) -lt "$LIMIT" ]; do
  if ! kill -0 "$PID" 2> /dev/null; then exited=1; break; fi
  if [ -f "$LOGF" ] && grep -q 'TEEMP RUN END' "$LOGF"; then
    ended=1
    for _ in $(seq 1 20); do kill -0 "$PID" 2> /dev/null || { exited=1; break; }; sleep 1; done
    break
  fi
  sleep 2
done
[ $exited -eq 1 ] || stop_rpcs3              # (RPCS3 hangs in its teardown now and then)
wait "$PID" 2> /dev/null
PID=''
echo "RPCS3 ran $(( $(date +%s) - T0 )) s; the app's end line: $([ $ended -eq 1 ] && echo yes || echo no); RPCS3 ended by itself: $([ $exited -eq 1 ] && echo yes || echo no)"
mkdir -p "$P/tests/plat/build"
[ -f "$LOGF" ] && cp "$LOGF" "$P/tests/plat/build/rpcs3-plat-log.txt"
if [ ! -f "$LOGF" ]; then
  grep -aE '^·[EF] ' "$H/Library/Caches/rpcs3/RPCS3.log" 2> /dev/null | tail -15
  fail "no log $LOGF"
fi
grep -E 'PLATTEST [a-z_0-9]*: |PLATTEST DONE|PLATTEST enter|plat: (pad|data|volume|/dev)|TEEMP RUN END' "$LOGF" | cut -c1-160
[ $ended -eq 1 ] || { grep -aE '^·[EF] ' "$H/Library/Caches/rpcs3/RPCS3.log" 2> /dev/null | tail -15; fail "no end line within $LIMIT s"; }

# the enter button the platform read must be RPCS3's setting
want_enter=cross
grep -q 'Enter button assignment: Enter with circle' "$CONFIG" && want_enter=circle
grep -q "PLATTEST enter $want_enter" "$LOGF" || fail "the platform read another enter button than RPCS3's setting ($want_enter)"

cp "$LOGF" "$WORK/good.log"
if why=$(check_log "$WORK/good.log"); then :; else fail "$why (log: player/tests/plat/build/rpcs3-plat-log.txt)"; fi
G="$WORK/good.log"
planted "$G" "no end line" '$_ = "" if /TEEMP RUN END/'
planted "$G" "a FAIL" 's/PLATTEST cond_timeout: ok/PLATTEST cond_timeout: FAIL/'
planted "$G" "a log line missing" '$_ = "" if /PLATTEST logline t=2 n=17\n/'
planted "$G" "a log line twice" '$_ = $_ . $_ if /PLATTEST logline t=1 n=3\n/'
planted "$G" "a garbled log line" 's/PLATTEST logline t=3 n=40\n/PLATTEST logline t=3 n=4PLATTEST logline\n/'
planted "$G" "mp_main failed" 's/mp_main 0, quit none/mp_main 1, quit none/'
planted "$G" "a check missing" '$_ = "" if /PLATTEST volume_sizes: ok/'
planted "$G" "the long line not cut" 's/(PLATTEST longline x+)/$1 . ("x" x 2000)/e'
echo "PLAT RPCS3 OK"
