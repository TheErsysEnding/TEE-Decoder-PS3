#!/bin/bash
# run_check.sh - gate G1 of leaf 2.1 (make -s -C player/tests/library check): the media library on the Mac.
#   1. lib_test (lib_test.c: the platform, the demuxer, the picture module, the library, built as the simulator is)
#      runs its ten phases - unit, make, first, live, grow, hold, big, seen, pace, pics (leaf 2.7: pictures probed by
#      their header) - each a process of its own on a tree of its own under
#      ~/Library/Caches/tee-player-libtest/check-<phase> (made anew), each ending with "LIBTEST <phase> OK";
#   2. the same ten phases built with ThreadSanitizer (no timing limit: the sanitizer is slow), each OK and not one
#      "ThreadSanitizer" report;
#   3. live, big and seen once more under the system's leaks tool (leaks --atExit): "0 leaks for 0 total leaked bytes"
#      (and lib_test itself checks that a stopped library holds no allocation of its own);
#   4. negative controls - faults planted into a copy of src/library, each of which the oracle must refuse:
#        order      numbers compared as text ("Folge 10" before "Folge 2")      -> unit fails
#        growing    a file probed at its first sight, still growing             -> grow fails
#        hold       mp_library_hold ignored                                     -> hold fails
#        seen       an opened file not written to library.seen                  -> live fails
#        unchanged  every folder compared again at every look                   -> big fails
#        truncated  a folder read in part with nothing new: the kind not marked -> big fails
#        leak       a gone item's path never freed                              -> leaks reports a leak
#        race       mp_library_take_news without the lock                       -> ThreadSanitizer reports a race
#                   (live: a third thread takes the news and calls nothing else)
#      (a planted copy that equals the original fails this check: the fault must be there).
# Prints the timing of the 3000-file look and the looks' pace, then "LIBRARY MAC OK", else
# "LIBRARY MAC FAILED: <why>" (exit 1).
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
B="$HERE/build"
W="$HOME/Library/Caches/tee-player-libtest"
PHASES="unit make first live grow hold big seen pace pics"
fail() { echo "LIBRARY MAC FAILED: $*"; exit 1; }

mkdir -p "$B" "$W"
make -s -C "$HERE" bins > "$B/check-build.txt" 2>&1 || { tail -20 "$B/check-build.txt"; fail "the test programs did not build"; }

# 1. the phases
for p in $PHASES; do
  log="$B/check-$p.log"
  "$B/lib_test" "$W/check-$p" "$p" > "$log" 2>&1
  rc=$?
  last=$(grep '^LIBTEST ' "$log" | tail -1)
  if [ $rc -ne 0 ] || [ "$last" != "LIBTEST $p OK" ]; then
    grep -E '^(FAIL|LIBTEST)' "$log" | head -12
    fail "phase $p (log: $log)"
  fi
done
echo "phases: $PHASES - OK"
grep -h '^big: ' "$B/check-big.log"
grep -h '^pace: ' "$B/check-pace.log"

# 2. ThreadSanitizer
for p in $PHASES; do
  log="$B/check-tsan-$p.log"
  TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1" "$B/lib_test_tsan" "$W/check-tsan-$p" "$p" notiming > "$log" 2>&1
  rc=$?
  if grep -q 'ThreadSanitizer' "$log"; then
    grep -m8 -E 'ThreadSanitizer|^    #[0-3] ' "$log"
    fail "ThreadSanitizer reports in phase $p (log: $log)"
  fi
  [ $rc -eq 0 ] && grep -qx "LIBTEST $p OK" "$log" || { grep -E '^(FAIL|LIBTEST)' "$log" | head -8; fail "phase $p with ThreadSanitizer (log: $log)"; }
done
echo "ThreadSanitizer: $PHASES - no report"

# 3. leaks
for p in live big seen; do
  log="$B/check-leaks-$p.log"
  leaks --atExit -- "$B/lib_test" "$W/check-leaks-$p" "$p" > "$log" 2>&1
  grep -qx "LIBTEST $p OK" "$log" || fail "phase $p under leaks (log: $log)"
  grep -q ': 0 leaks for 0 total leaked bytes\.' "$log" || { grep -m3 'leaks for' "$log"; fail "leaks found a leak in phase $p (log: $log)"; }
done
echo "leaks: live, big, seen - 0 leaks"

# 4. the planted faults
plant() {         # plant NAME FILE PERL PHASE KIND WHY: the fault in a copy of src/library must be refused - by the
                  # check meant for it: the first FAIL line matches WHY (kind fail; the phase runs without its timing)
  local name=$1 file=$2 expr=$3 phase=$4 kind=$5 why=${6:-} d="$B/plant-$1" log="$B/plant-$1.log" rc
  rm -rf "$d"
  mkdir -p "$d"
  cp "$ROOT"/player/src/library/*.c "$ROOT"/player/src/library/*.h "$d/" || fail "copying src/library for $name"
  perl -0pi -e "$expr" "$d/$file"
  cmp -s "$d/$file" "$ROOT/player/src/library/$file" && fail "planted fault '$name' changed nothing in $file"
  if [ "$kind" = race ]; then
    make -s -C "$HERE" plant PLANT="$d" OUT="$d/lib_test" "PLANT_FLAGS=-O1 -fno-omit-frame-pointer -fsanitize=thread" \
      > "$d/build.txt" 2>&1 || { tail -5 "$d/build.txt"; fail "planted '$name' did not build"; }
    TSAN_OPTIONS="halt_on_error=1 abort_on_error=0" LIBTEST_WAIT_MS=8000 "$d/lib_test" "$W/plant-$name" "$phase" notiming > "$log" 2>&1
    grep -q 'ThreadSanitizer: data race' "$log" || fail "the planted fault '$name' went through ThreadSanitizer (log: $log)"
  elif [ "$kind" = leak ]; then
    make -s -C "$HERE" plant PLANT="$d" OUT="$d/lib_test" > "$d/build.txt" 2>&1 || { tail -5 "$d/build.txt"; fail "planted '$name' did not build"; }
    LIBTEST_WAIT_MS=8000 leaks --atExit -- "$d/lib_test" "$W/plant-$name" "$phase" > "$log" 2>&1
    grep -q ': 0 leaks for 0 total leaked bytes\.' "$log" && fail "the planted fault '$name' went through leaks (log: $log)"
    grep -qE ': [1-9][0-9]* leaks? for' "$log" || fail "leaks gave no verdict on the planted fault '$name' (log: $log)"
  else
    make -s -C "$HERE" plant PLANT="$d" OUT="$d/lib_test" > "$d/build.txt" 2>&1 || { tail -5 "$d/build.txt"; fail "planted '$name' did not build"; }
    LIBTEST_WAIT_MS=8000 "$d/lib_test" "$W/plant-$name" "$phase" notiming > "$log" 2>&1
    rc=$?
    [ $rc -eq 1 ] && grep -q "^LIBTEST $phase FAILED" "$log" || fail "the oracle let the planted fault '$name' through (phase $phase, exit $rc, log: $log)"
    grep -m1 '^FAIL' "$log" | grep -Eq "$why" || fail "the planted fault '$name' was refused for another reason: $(grep -m1 '^FAIL' "$log" | cut -c1-120)"
  fi
  echo "planted fault refused: $name ($phase: $(grep -m1 -E '^FAIL|ThreadSanitizer: data race|: [0-9]+ leaks? for' "$log" | cut -c1-110))"
}
plant order lib_util.c 's/if \(!x\.pend && !y\.pend && is_digit\(\*x\.p\) && is_digit\(\*y\.p\)\) \{/if (0) {/' unit fail 'name order'
plant growing library.c 's/if \(c->stable >= 1\) \{/if (c->stable >= 0) {/' grow fail 'the growing file'
plant hold library.c 's/const int v = on \? 1 : 0,/const int v = 0 * on,/' hold fail 'not held'
plant seen library.c 's/if \(lib_set_add\(&S\.seen, key\) > 0\) \{\n(\t+)S\.seen_ver\+\+;\n\t+S\.seen_dirty = 1;/if (lib_set_add(&S.seen, key) > 0) {\n$1S.seen_ver++;/' live fail 'library\.seen'
plant unchanged library.c 's/if \(!f->force && !partial && f->sig_n == nent && f->sig == sig\) \{/if (0) {/' big fail 'compared [0-9]+ folders again'
plant truncated library.c 's/\tif \(f->skipped != \(uint8_t\)skipped\) \{\n\t\tf->skipped = \(uint8_t\)skipped;\n\t\tS\.dirty\[kind\] = 1;\n\t\}\n/\tf->skipped = (uint8_t)skipped;\n/' big fail 'grown to 8200 entries'
plant leak library.c 's/(static void node_free\(int32_t i\)[^{]*\{\n\tnode \*n = N\(i\);\n\n)\tlib_free\(n->rel\);\n/$1/' live leak
plant race library.c 's/mp_mutex_lock\(m\);\n(\tfor \(k = 0; k < MP_LIB_KINDS; k\+\+\) \{\n\t\tadded\[k\] = S\.news\[k\];\n\t\tS\.news\[k\] = 0;\n\t\}\n)\tmp_mutex_unlock\(m\);\n/$1/' live race
echo "LIBRARY MAC OK"
