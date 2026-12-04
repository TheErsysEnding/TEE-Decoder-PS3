#!/bin/bash
# rpcs3_scene.sh - G3: the PS3 test program draws the test scenes in RPCS3 as the Mac does.
#
#   1. builds what it runs: ps3_build.sh (the programs checked, out/ps3/render-test.self) and the Mac's frames
#      (out/mac_test: out/mac/<scene>-<w>x<h>.png, which must pass G1 themselves);
#   2. runs out/ps3/render-test.self in RPCS3 twice - display 1920x1080, then 1280x720 - under the project's RPCS3 lock
#      (~/Library/Caches/tee-player-rpcs3.lock: one RPCS3 at a time on this Mac), with a HOME of its own
#      (~/Library/Caches/tee-rpcs3-tests/player-render-home, cloned once from cabac-test-home: firmware installed, the
#      user's RPCS3 settings untouched) and a config of its own (Vulkan, "Write Color Buffers" on so that the PPU reads
#      the RSX's frames back, the programs compiled before their first draw - "Legacy Recompiler": the asynchronous
#      modes draw with RPCS3's shader interpreter (which ignored the blending here) or skip draws while they compile -
#      no sound, RPCS3 ends with the app);
#   3. fetches the frames the program read back from its display buffer (dev_hdd0/tmp/teemp/render/*.bmp of that HOME)
#      and its log (last line "RENDER RUN END: OK"), and compares every frame with the Mac's (compare.c: mean absolute
#      difference over all pixels and over the non-edge pixels <= 0.6 levels of 255, non-edge values beyond 8 levels
#      <= 0.01 %); negative controls: a frame moved by two pixels, and one 1.5 levels darker, must each differ.
#      What RPCS3 does not emulate: quads that overlap within ONE draw command are blended by RPCS3 against the frame as
#      it was before that draw (the RSX blends them in order: a later quad over an earlier one). The program therefore
#      draws every scene twice - a quad a draw command (mp_rsx_draw_each_quad, the frames compared here) and a batch a
#      draw command as the player does ("-batched", listed for information only; on the console both must be equal).
# Prints "RENDER RPCS3 PARITY OK" last when every frame of both runs is within, else "RENDER RPCS3 PARITY FAILED: why"
# (exit 1). RPCS3's timing says nothing about the console's; the PERF lines of its log are informational.

# (the gate runs it as "sh rpcs3_scene.sh": go on under bash, once)
if [ -z "${MP_RENDER_BASH:-}" ]; then export MP_RENDER_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_RENDER_BASH
set -uo pipefail
cd "$(dirname "$0")" || exit 1
T=$(pwd)
fail() { echo "RENDER RPCS3 PARITY FAILED: $*"; exit 1; }

APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-render-home"
R="$H/Library/Application Support/rpcs3"
OUTDIR="$R/dev_hdd0/tmp/teemp/render"
SELF="$T/out/ps3/render-test.self"
RES="$T/out/rpcs3"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
LIMIT=300
SCENES="shapes clip images video text ui"

[ -x "$APP" ] || fail "no RPCS3 at $APP"
mkdir -p "$RES"

# 1. what runs, and the Mac's frames
sh "$T/ps3_build.sh" > "$RES/ps3_build.txt" 2>&1
tail -1 "$RES/ps3_build.txt" | grep -qx "RENDER PS3 BUILD OK" || { tail -5 "$RES/ps3_build.txt"; fail "ps3_build.sh failed"; }
make -s -C "$T" out/mac_test out/compare > "$RES/mac_build.txt" 2>&1 || { cat "$RES/mac_build.txt"; fail "out/mac_test / out/compare did not build"; }
(cd "$T" && ./out/mac_test "$(make -s -C "$T" -f Makefile --no-print-directory print-lato 2>/dev/null || true)") \
  > "$RES/mac_test.txt" 2>&1
tail -1 "$RES/mac_test.txt" | grep -qx "RENDER MAC OK" || { tail -5 "$RES/mac_test.txt"; fail "the Mac's frames are not right (G1)"; }

# RPCS3's home: a clone of the CABAC test's (firmware installed); configs for the two display modes
if [ ! -d "$H" ]; then
  [ -d "$BASE/cabac-test-home" ] || fail "no $BASE/cabac-test-home to clone"
  cp -cR "$BASE/cabac-test-home" "$H" 2> /dev/null || cp -R "$BASE/cabac-test-home" "$H" || fail "cloning cabac-test-home failed"
fi
SRC_CONFIG="$R/test-config.yml"
[ -f "$SRC_CONFIG" ] || fail "no $SRC_CONFIG"
for mode in 1920x1080 1280x720; do
  sed -e "s/^  Resolution: .*/  Resolution: $mode/" \
      -e 's/^  Write Color Buffers: .*/  Write Color Buffers: true/' \
      -e 's/^  Shader Mode: .*/  Shader Mode: Legacy Recompiler (single-threaded)/' \
      -e 's/^  Exit RPCS3 when process finishes: .*/  Exit RPCS3 when process finishes: true/' \
      "$SRC_CONFIG" > "$R/render-$mode.yml"
  grep -q "^  Resolution: $mode" "$R/render-$mode.yml" || fail "the config for $mode was not made"
  grep -q '^  Renderer: Vulkan' "$R/render-$mode.yml" || fail "the config's video renderer is not Vulkan"
  grep -q '^  Write Color Buffers: true' "$R/render-$mode.yml" || fail "the config does not write the colour buffers back"
  grep -q '^  Shader Mode: Legacy Recompiler' "$R/render-$mode.yml" || fail "the config's shader mode is not the synchronous recompiler"
done

# 2. the runs, one RPCS3 at a time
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
have_lock=0
cleanup() { stop_rpcs3; if [ $have_lock -eq 1 ]; then rmdir "$LOCK" 2> /dev/null || true; fi; }
trap cleanup EXIT
trap 'exit 130' INT TERM
echo "waiting for the RPCS3 lock ($LOCK)"
until mkdir "$LOCK" 2> /dev/null; do sleep 5; done
have_lock=1

run_mode() {   # mode: one RPCS3 run; the frames and the log into $RES/<mode>/
  local mode=$1 t0 ended=0 log
  mkdir -p "$RES/$mode" "$OUTDIR"
  for f in "$OUTDIR"/*.bmp "$OUTDIR"/log.txt; do [ -f "$f" ] && : > "$f"; done
  t0=$(date +%s)
  HOME="$H" "$APP" --no-gui --config "$R/render-$mode.yml" "$SELF" > "$RES/$mode/rpcs3-stdout.txt" 2>&1 &
  PID=$!
  echo "RPCS3 $mode: pid $PID"
  while [ $(( $(date +%s) - t0 )) -lt $LIMIT ]; do
    if [ -s "$OUTDIR/log.txt" ] && grep -q 'RENDER RUN END' "$OUTDIR/log.txt"; then ended=1; sleep 3; break; fi
    kill -0 "$PID" 2> /dev/null || break
    sleep 2
  done
  stop_rpcs3
  echo "RPCS3 $mode ran $(( $(date +%s) - t0 )) s"
  log="$RES/$mode/log.txt"
  cp -f "$OUTDIR/log.txt" "$log" 2> /dev/null || : > "$log"
  if [ $ended -eq 0 ]; then
    grep -aE '^·[EF] ' "$H/Library/Caches/rpcs3/RPCS3.log" 2> /dev/null | tail -15
    fail "$mode: no run end line within $LIMIT s (log: $log)"
  fi
  grep -E 'display|scene|PERF|picture|render_rsx|RENDER RUN END' "$log" | sed 's/^/  /'
  tail -1 "$log" | grep -qx 'RENDER RUN END: OK' || fail "$mode: the program's log does not end with RENDER RUN END: OK"
  grep -q "^display ${mode/x/ x }," "$log" || fail "$mode: the program did not run at $mode ($(grep -m1 '^display' "$log"))"
  for s in $SCENES; do
    for v in "" -batched; do
      [ -s "$OUTDIR/$s-$mode$v.bmp" ] || fail "$mode: no frame $s-$mode$v.bmp"
      cp -f "$OUTDIR/$s-$mode$v.bmp" "$RES/$mode/"
    done
  done
}
run_mode 1920x1080
run_mode 1280x720
rmdir "$LOCK" 2> /dev/null || true
have_lock=0

# 3. the comparison: the frames drawn a quad a draw must be within the limits; the frames drawn a batch a draw (as the
#    player draws) are shown for information - RPCS3 blends quads that overlap within one draw against the frame as
#    it was before the draw, the RSX in their order (on the console the two variants must be equal)
bad=0
for mode in 1920x1080 1280x720; do
  for s in $SCENES; do
    printf '  %-7s ' "$s"
    "$T/out/compare" "$T/out/mac/$s-$mode.png" "$RES/$mode/$s-$mode.bmp" || bad=$((bad + 1))
  done
done
echo "  (for information: the frames drawn a batch a draw)"
for mode in 1920x1080 1280x720; do
  for s in $SCENES; do
    printf '  %-7s ' "$s"
    "$T/out/compare" "$T/out/mac/$s-$mode.png" "$RES/$mode/$s-$mode-batched.bmp" | sed 's/-> within/(within)/; s/-> differs/(differs)/'
  done
done
printf '  planted: ui moved 2 px:      '
if "$T/out/compare" "$T/out/mac/ui-1920x1080.png" "$RES/1920x1080/ui-1920x1080.bmp" --plant-shift; then
  fail "the comparison did not notice a frame moved by two pixels"
fi
printf '  planted: ui 1.5 levels darker: '
if "$T/out/compare" "$T/out/mac/ui-1280x720.png" "$RES/1280x720/ui-1280x720.bmp" --plant-dark; then
  fail "the comparison did not notice a frame 1.5 levels darker"
fi
[ $bad -eq 0 ] || fail "$bad of 12 frames differ from the Mac's beyond the limits"
echo "RENDER RPCS3 PARITY OK"
