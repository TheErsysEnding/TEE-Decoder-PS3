#!/bin/bash
# rpcs3_pictures.sh - G7 of leaf 2.7: the pictures in RPCS3. The whole app (player/ps3's build, through
# player/tests/console/rpcs3_app.sh as it is) with a test playlist of HOME entries (src/ui/ui_test.c): home -> the
# gallery -> its Bilder tab with the thumbnails, then the 12-megapixel photo in the viewer, the next picture, the next
# (the photo turned by its EXIF orientation), the previous, BACK to the gallery - a screenshot after each. The same
# playlist runs in the Mac simulator (player/tests/ui's mp_sim, MP_SIM_PLAYLIST, the real clock, 1920 x 1080) on the
# same pictures; rpcs3_pictures.mjs then compares the two: the same states (the log's "ui: shot ... of <view>" lines
# equal pair by pair) and the same pictures within the tolerance it states (RPCS3's RSX output is not bit-exact and
# its timing says nothing about the console's), and lists the decode times and the textures from RPCS3's log.
#
# The library: seven pictures (the photo, the photo turned by EXIF, a portrait chart, a broken JPEG, a BMP, a GIF, a PNG
# with transparency, from ~/Library/Caches/tee-player-media/images) in RPCS3's /dev_hdd0/TEE_mediaplayer/bilder - put
# there for the run and taken away after it, with the app's thumbnail cache and its library.seen (each moved aside
# before and back after when there were some; under RPCS3's lock, ~/Library/Caches/tee-player-rpcs3.lock).
# Output: player/tests/ui/build/rpcs3-pictures/ (the playlist, both logs, the shots of both, the comparison).
# Last line: "PICTURES RPCS3 OK (...)" or "PICTURES RPCS3 FAILED: why".
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PLAYER=$(cd "$HERE/../.." && pwd)
MEDIA=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
H="$HOME/Library/Caches/tee-rpcs3-tests/player-render-home"
R="$H/Library/Application Support/rpcs3"
LIBR="$R/dev_hdd0/TEE_mediaplayer"
DATA="$R/dev_hdd0/game/TEEM00001/USRDIR"
WORKR="$R/dev_hdd0/tmp/teemp"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
O="$HERE/build/rpcs3-pictures"
fail() { echo "PICTURES RPCS3 FAILED: $*"; exit 1; }
[ -d "$R" ] || fail "no $R (made by player/tests/render/rpcs3_scene.sh)"

# the pictures: <file in the media's images/>|<name in bilder/>, one a line
PICS='photo_12mp.jpg|Costa Rica.jpg
chart_480x640.png|Diagramm.png
photo_12mp_o6.jpg|Hochformat.jpg
trunc50.jpg|Kaputt.jpg
bmp24_640x480.bmp|Skizze.bmp
gif_640x480.gif|Testbild.gif
png_rgba_640x480.png|Transparenz.png'
put_pictures() {   # put_pictures DIR: the library's three folders, the pictures in bilder/
  mkdir -p "$1/video" "$1/audio" "$1/bilder" || return 1
  printf '%s\n' "$PICS" | while IFS='|' read -r src dst; do
    [ -n "$src" ] || continue
    [ -s "$MEDIA/images/$src" ] || { echo "no $MEDIA/images/$src (player/tools/media's mkimages.sh makes it)"; exit 1; }
    cp -f "$MEDIA/images/$src" "$1/bilder/$dst" || exit 1
  done
}

rm -rf "$O"
mkdir -p "$O/sim" "$O/rpcs3" "$O/aside" || fail "cannot make $O"
# the playlist: HOME entries (the keys go to whatever screen is on top). The shots 6 - 7 s after a key, when the
# viewer's top and bottom bars have faded (3 s without a key): the picture alone, the same in both whatever the time.
cat > "$O/pictures.txt" << 'EOF'
# rpcs3_pictures.sh - the gallery's Bilder tab with the thumbnails; the viewer: the photo, next, next, previous, BACK
HOME 26 OK@1.5 R1@3.5 R1@4.5 SHOT@22
HOME 46 OK@1 SHOT@8 RIGHT@10 SHOT@17 RIGHT@19 SHOT@26 LEFT@28 SHOT@35 BACK@37 SHOT@43
EOF

# ---- the simulator --------------------------------------------------------------------------------------------------------
make -s -C "$HERE" sim || fail "the simulator did not build"
SIMHDD="$O/sim/hdd"
put_pictures "$SIMHDD/TEE_mediaplayer" > "$O/sim/put.txt" 2>&1 || fail "$(cat "$O/sim/put.txt")"
mkdir -p "$O/sim/data" "$O/sim/shots"
env -u MP_SIM_SCRIPT -u FAKE_LIBRARY_INFO -u FAKE_LIBRARY_LATE -u TEE_IMAGE_DELAY -u MP_SIM_WAV \
  MP_SIM_PLAYLIST="$O/pictures.txt" MP_SIM_SHOT_DIR="$O/sim/shots" MP_SIM_DATA="$O/sim/data" \
  MP_SIM_VOLUMES="$SIMHDD=:hdd" MP_SIM_LIBRARY=/dev_hdd0/TEE_mediaplayer MP_SIM_REALTIME=1 MP_SIM_DISPLAY=1920x1080 \
  MP_SIM_LIMIT_S=300 "$HERE/build/sim/mp_sim" > "$O/sim/log.txt" 2>&1
grep -q 'TEEMP RUN END: OK' "$O/sim/log.txt" || { tail -5 "$O/sim/log.txt"; fail "the simulator's run did not end well"; }
echo "simulator: $(grep -c '^\[.*\] ui: shot ' "$O/sim/log.txt") shots"

# ---- RPCS3 ------------------------------------------------------------------------------------------------------------------
take_lock() { until mkdir "$LOCK" 2> /dev/null; do sleep 5; done; }
aside() {   # moves what the run would change out of the way (under the lock)
  for p in "$LIBR" "$DATA/thumbs" "$DATA/library.seen"; do
    [ -e "$p" ] && mv "$p" "$O/aside/$(basename "$p")"
  done
  put_pictures "$LIBR" > "$O/rpcs3/put.txt" 2>&1
}
restore() {   # the run's library, thumbnails and library.seen into the output; what was there before back
  mkdir -p "$O/rpcs3/after"
  for p in "$LIBR" "$DATA/thumbs" "$DATA/library.seen"; do
    [ -e "$p" ] && mv "$p" "$O/rpcs3/after/$(basename "$p")"
    [ -e "$O/aside/$(basename "$p")" ] && mv "$O/aside/$(basename "$p")" "$p"
  done
  return 0
}
take_lock
aside_rc=0
aside || aside_rc=1
rmdir "$LOCK"
if [ $aside_rc -ne 0 ]; then take_lock; restore; rmdir "$LOCK"; fail "$(cat "$O/rpcs3/put.txt")"; fi
bash "$PLAYER/tests/console/rpcs3_app.sh" "$O/pictures.txt" 240 > "$O/rpcs3/run.txt" 2>&1
# the shots at once (a later RPCS3 boot empties /dev_hdd0/tmp), then the log the runner copied
for f in "$WORKR"/shot-*.bmp; do [ -f "$f" ] && cp -f "$f" "$O/rpcs3/"; done
RUNLOG=$(sed -n 's/^RPCS3 ran .* the log: \(.*\/log\.txt\) (.*/\1/p' "$O/rpcs3/run.txt" | tail -1)
[ -n "$RUNLOG" ] && [ -s "$RUNLOG" ] && cp -f "$RUNLOG" "$O/rpcs3/log.txt"
take_lock
restore
rmdir "$LOCK"
tail -1 "$O/rpcs3/run.txt" | grep -q 'RPCS3 APP ENDED' || { tail -15 "$O/rpcs3/run.txt"; fail "the app in RPCS3 did not end well"; }
[ -s "$O/rpcs3/log.txt" ] || fail "no log of the RPCS3 run"
echo "RPCS3: $(grep -c 'ui: shot ' "$O/rpcs3/log.txt") shots, $(ls "$O"/rpcs3/shot-*.bmp 2> /dev/null | wc -l | tr -d ' ') files"

# ---- the comparison ------------------------------------------------------------------------------------------------------------
node "$HERE/rpcs3_pictures.mjs" "$O"
