#!/bin/bash
# rpcs3_app.sh PLAYLIST [LIMIT] - the whole app (player/ps3's build: the UI, the renderer, the engine, both decoders)
# in RPCS3 with a test playlist (src/ui/ui_test.c), to look at what a console run did without the console. RPCS3
# empties /dev_hdd0/tmp at its boot, so everything goes into the app's data folder there,
# /dev_hdd0/game/TEEM00001/USRDIR: the playlist's /dev_hdd0/tmp/teemp/media/<name> files (copied from
# ~/Library/Caches/tee-player-media and its perf/) into media/, the playlist (its paths moved there) as playlist.txt,
# the flags PLAY and AUTOQUIT (LIMIT s, default 600) into flags/ - the platform takes the playlist next to the flags. RPCS3 runs under the project's lock
# (~/Library/Caches/tee-player-rpcs3.lock), with the render test's HOME (~/Library/Caches/tee-rpcs3-tests/
# player-render-home: firmware installed, Vulkan) and a config of its own (Vulkan, sound Null, RPCS3 ends with the
# app). It is stopped when the app's log has not grown for STALL s (default 120) - "STALL" - or after LIMIT + 120 s.
# Output: player/tests/console/build/rpcs3-<time>/ (log.txt, RPCS3.log, the summary). RPCS3's timing says nothing about
# the console's. Last line: "RPCS3 APP ENDED" (the end line came) or "RPCS3 APP STALLED" / "RPCS3 APP FAILED: why".
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PLAYER=$(cd "$HERE/../.." && pwd)
LIST=${1:-}
LIMIT=${2:-600}
STALL=${STALL:-120}
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-render-home"
R="$H/Library/Application Support/rpcs3"
C="$H/Library/Caches/rpcs3"
W="$R/dev_hdd0/game/TEEM00001/USRDIR"
LOGW="$R/dev_hdd0/tmp/teemp"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
MEDIA="$HOME/Library/Caches/tee-player-media"
SELF="$PLAYER/ps3/build/tee-media-player.fake.self"
O="$HERE/build/rpcs3-$(date +%Y%m%d-%H%M%S)"
fail() { echo "RPCS3 APP FAILED: $*"; exit 1; }
[ -s "$LIST" ] || fail "usage: rpcs3_app.sh PLAYLIST [LIMIT]"
[ -x "$APP" ] || fail "no RPCS3 at $APP"
[ -d "$H" ] || fail "no $H (made by player/tests/render/rpcs3_scene.sh)"
mkdir -p "$O"

make -s -C "$PLAYER/ps3" -j8 > "$O/build.txt" 2>&1 || { tail -5 "$O/build.txt"; fail "the PS3 build"; }
[ -s "$SELF" ] || fail "no $SELF"

CFG="$R/player-app.yml"
sed -e 's/^  Resolution: .*/  Resolution: 1920x1080/' \
    -e 's/^  Exit RPCS3 when process finishes: .*/  Exit RPCS3 when process finishes: true/' "$R/test-config.yml" |
awk '
  /^[A-Za-z]/ { sect = $0 }
  sect == "Audio:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  sect == "Audio:" && /^  Master Volume:/ { print "  Master Volume: 0"; next }
  { print }' > "$CFG"
grep -q '^  Renderer: Vulkan' "$CFG" || fail "the config's video renderer is not Vulkan"

PID=''
have_lock=0
stop_rpcs3() {
  [ -n "$PID" ] || return 0
  pkill -P "$PID" 2> /dev/null || true
  kill "$PID" 2> /dev/null || true
  for _ in 1 2 3 4 5; do kill -0 "$PID" 2> /dev/null || break; sleep 1; done
  kill -9 "$PID" 2> /dev/null || true
  wait "$PID" 2> /dev/null || true
  PID=''
}
cleanup() { stop_rpcs3; [ $have_lock -eq 1 ] && rmdir "$LOCK" 2> /dev/null; have_lock=0; }
trap cleanup EXIT
trap 'exit 130' INT TERM
until mkdir "$LOCK" 2> /dev/null; do sleep 5; done
have_lock=1

# the virtual console's work folder: media, playlist, flags (only this test's HOME)
mkdir -p "$W/media" "$W/flags"
for n in $(grep -oE '/dev_hdd0/tmp/teemp/media/[A-Za-z0-9._-]+' "$LIST" | sort -u | sed 's|.*/||'); do
  if [ -s "$MEDIA/$n" ]; then src="$MEDIA/$n"; elif [ -s "$MEDIA/perf/$n" ]; then src="$MEDIA/perf/$n"
  else fail "$n is not in $MEDIA"; fi
  cmp -s "$src" "$W/media/$n" || cp -f "$src" "$W/media/$n" || fail "copying $n"
done
sed 's|/dev_hdd0/tmp/teemp/media/|/dev_hdd0/game/TEEM00001/USRDIR/media/|g' "$LIST" > "$W/playlist.txt"
printf '' > "$W/flags/PLAY"
printf '%s' "$LIMIT" > "$W/flags/AUTOQUIT"
[ -f "$LOGW/log.txt" ] && mv -f "$LOGW/log.txt" "$LOGW/log-before.txt"

T0=$(date +%s)
HOME="$H" "$APP" --no-gui --config "$CFG" "$SELF" > "$O/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID, the app with $(grep -cvE '^\s*(#|$)' "$LIST") playlist entries, up to $((LIMIT + 120)) s"
verdict=STALLED last=0 grew=$T0
while [ $(( $(date +%s) - T0 )) -lt $((LIMIT + 120)) ]; do
  if ! kill -0 "$PID" 2> /dev/null; then verdict=EXITED; break; fi
  if [ -f "$LOGW/log.txt" ]; then
    n=$(wc -c < "$LOGW/log.txt")
    [ "$n" -ne "$last" ] && { last=$n; grew=$(date +%s); }
    grep -q 'TEEMP RUN END' "$LOGW/log.txt" && { verdict=ENDED; sleep 3; break; }
  fi
  [ $(( $(date +%s) - grew )) -ge "$STALL" ] && { verdict=STALLED; break; }
  sleep 2
done
stop_rpcs3
cp -f "$LOGW/log.txt" "$O/log.txt" 2> /dev/null || : > "$O/log.txt"
cp -f "$C/RPCS3.log" "$O/RPCS3.log" 2> /dev/null || true
echo "RPCS3 ran $(( $(date +%s) - T0 )) s; the log: $O/log.txt ($(wc -l < "$O/log.txt") lines)"
node "$HERE/summary.mjs" "$O/log.txt" > "$O/summary.md" 2>&1 && cat "$O/summary.md"
if [ "$verdict" != ENDED ]; then
  echo "the log's last lines:"; tail -8 "$O/log.txt" | cut -c1-200
  echo "RPCS3's errors:"; grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10 | cut -c1-200
fi
case "$verdict" in
  ENDED) echo "RPCS3 APP ENDED" ;;
  STALLED) echo "RPCS3 APP STALLED (the log stood still for $STALL s)" ;;
  *) echo "RPCS3 APP FAILED: RPCS3 ended without the app's end line" ;;
esac
