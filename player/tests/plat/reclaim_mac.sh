#!/bin/bash
# reclaim_mac.sh - V0.0.2, the driver's check for node-2 (make -s -C player/tests/plat reclaim): a picture after a
# video. The player keeps its picture block for the next video (up to 146 MB at VP9 1440p); on the console a picture
# opened after a video found no memory for its decode. The picture module now asks the app to give back what it keeps
# (mp_image_on_low_memory -> mp_player_give_back_memory) and tries again. test_reclaim.c checks the module's side on
# the Mac under the simulator's memory limit (MP_SIM_BIG_MB, plat_mac.c), with AddressSanitizer and UBSan; the
# player's side (mp_player_give_back_memory -> vdec.c gives the block back) is compiled here too and its log line is
# looked for on the console (the "pictures" run: a picture after the Elden video).
# The limit itself is checked too: the kept block within it is given, the decode beside it refused (case 1).
# Last line: "RECLAIM MAC OK (...)" or "RECLAIM MAC FAILED: why".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$HERE/../.." && pwd)
B="$HERE/build/reclaim"
IMAGES=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
PHOTO="$IMAGES/photo_12mp.jpg"
fail() { echo "RECLAIM MAC FAILED: $*"; exit 1; }

[ -s "$PHOTO" ] || fail "no $PHOTO (player/tools/media/mkimages.sh)"
rm -rf "$B"
mkdir -p "$B/data"

# the test with the module and the Mac platform, as player/tests/image/run_mac.sh builds them
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
SRCS="$(ls "$P"/src/image/*.c | grep -v '_ps3\.c$' | tr '\n' ' ') $P/src/plat/mac/plat_mac.c $HERE/test_reclaim.c"
if ! clang -std=gnu99 -O1 -g -Wall -Wextra -Werror $SAN -DMP_PLAT_MAC=1 -I"$P/src/core" -I"$P/src/image" \
     -I"$P/src/plat/mac" -I"$P/third_party/build/mac/include" $SRCS -o "$B/test_reclaim" -lm -lpthread \
     > "$B/build.txt" 2>&1; then
  cat "$B/build.txt"
  fail "test_reclaim does not build"
fi
[ -s "$B/build.txt" ] && { cat "$B/build.txt"; fail "test_reclaim's build printed messages"; }

# the player's side compiles with the simulator's flags (the function the app hands the module)
FLAGS="-std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1"
INC=""
for d in core render demux audio playback library image ui app plat/mac; do INC="$INC -I$P/src/$d"; done
INC="$INC -I$P/assets/gen -I$P/third_party/build/mac/include"
for f in playback/vdec.c playback/player.c app/app_main.c; do
  clang $FLAGS $INC -c "$P/src/$f" -o "$B/$(basename "$f" .c).o" > "$B/cc.txt" 2>&1 && [ ! -s "$B/cc.txt" ] ||
    { cat "$B/cc.txt"; fail "src/$f does not compile cleanly"; }
done
grep -q 'mp_image_on_low_memory(mp_player_give_back_memory)' "$P/src/app/app_main.c" ||
  fail "src/app/app_main.c does not hand the module mp_player_give_back_memory"
echo "build: test_reclaim (AddressSanitizer, UBSan); vdec.c, player.c, app_main.c with the simulator's flags"

export ASAN_OPTIONS=detect_leaks=0:abort_on_error=0
export UBSAN_OPTIONS=print_stacktrace=1
export MP_SIM_DATA="$B/data" MP_SIM_REALTIME=1
"$B/test_reclaim" "$PHOTO" > "$B/run.txt" 2> "$B/stderr.txt"
rc=$?
grep -v '^RECLAIM' "$B/run.txt"
if grep -qE 'AddressSanitizer|runtime error:|LeakSanitizer' "$B/stderr.txt"; then
  grep -E -A12 'AddressSanitizer|runtime error:' "$B/stderr.txt" | head -30
  fail "a sanitizer report (build/reclaim/stderr.txt)"
fi
last=$(tail -1 "$B/run.txt")
[ $rc -eq 0 ] && case "$last" in "RECLAIM MAC OK"*) ;; *) false ;; esac || fail "test_reclaim (exit $rc): $last"
grep -q 'image: no memory for a block' "$B/stderr.txt" "$B/run.txt" ||
  fail "the module did not log the block it found no memory for"
[ -n "$(ls "$B/data/thumbs" 2> /dev/null)" ] || fail "case 4's thumbnail is not in the test's own data folder"
echo "$last"
