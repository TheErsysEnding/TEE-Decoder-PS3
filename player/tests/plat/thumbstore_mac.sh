#!/bin/bash
# thumbstore_mac.sh - V0.0.2, the driver's check for node-2 (make -s -C player/tests/plat thumbstore): the viewer's
# placeholder without a decode of its own - mp_image_thumb_cached (the cache only) and mp_image_thumb_store (the
# thumbnail made from the fitted picture), as src/ui/ui_pics.c uses them since the console's run of 3 Dec (a 12 MP
# photo's thumbnail cost the PPU 1.8 s beside its fitted picture's 2.1 s). test_thumbstore.c with the picture module
# and the Mac platform, AddressSanitizer and UBSan. Last line: "THUMBSTORE MAC OK (...)" or "THUMBSTORE MAC FAILED: why".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$HERE/../.." && pwd)
B="$HERE/build/thumbstore"
IMAGES=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
fail() { echo "THUMBSTORE MAC FAILED: $*"; exit 1; }

[ -s "$IMAGES/photo_12mp.jpg" ] && [ -s "$IMAGES/photo_12mp_o6.jpg" ] || fail "no test photos in $IMAGES (mkimages.sh)"
rm -rf "$B"
mkdir -p "$B/data"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
SRCS="$(ls "$P"/src/image/*.c | grep -v '_ps3\.c$' | tr '\n' ' ') $P/src/plat/mac/plat_mac.c $HERE/test_thumbstore.c"
if ! clang -std=gnu99 -O1 -g -Wall -Wextra -Werror $SAN -DMP_PLAT_MAC=1 -I"$P/src/core" -I"$P/src/image" \
     -I"$P/src/plat/mac" -I"$P/third_party/build/mac/include" $SRCS -o "$B/test_thumbstore" -lm -lpthread \
     > "$B/build.txt" 2>&1; then
  cat "$B/build.txt"
  fail "test_thumbstore does not build"
fi
[ -s "$B/build.txt" ] && { cat "$B/build.txt"; fail "test_thumbstore's build printed messages"; }
echo "build: test_thumbstore (AddressSanitizer, UBSan)"
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1
export MP_SIM_DATA="$B/data" MP_SIM_REALTIME=1
"$B/test_thumbstore" "$IMAGES" > "$B/run.txt" 2> "$B/stderr.txt"
rc=$?
grep -v '^THUMBSTORE' "$B/run.txt"
if grep -qE 'AddressSanitizer|runtime error:|LeakSanitizer' "$B/stderr.txt"; then
  grep -E -A12 'AddressSanitizer|runtime error:' "$B/stderr.txt" | head -30
  fail "a sanitizer report (build/thumbstore/stderr.txt)"
fi
[ -d "$B/data/thumbs" ] || fail "the thumbnail cache was not in the test's own data folder"
last=$(tail -1 "$B/run.txt")
[ $rc -eq 0 ] && case "$last" in "THUMBSTORE MAC OK"*) ;; *) false ;; esac || fail "test_thumbstore (exit $rc): $last"
echo "$last"
