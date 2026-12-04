#!/bin/bash
# maxsize_mac.sh - V0.0.2, the driver's check for node-2 (make -s -C player/tests/plat maxsize): a picture too large
# names the largest size allowed (TEE 3 Dec) - "Bild zu groß (W x H; höchstens MW x MH)", the largest picture of its
# kind and aspect that the viewer shows. test_maxsize.c with the picture module and the Mac platform, AddressSanitizer
# and UBSan, on the test pictures (player/tools/media/mkimages.sh). Last line: "MAXSIZE MAC OK (...)" or
# "MAXSIZE MAC FAILED: why".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$HERE/../.." && pwd)
B="$HERE/build/maxsize"
IMAGES=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
fail() { echo "MAXSIZE MAC FAILED: $*"; exit 1; }

[ -s "$IMAGES/jpeg420_9000x9000.jpg" ] || fail "no test pictures in $IMAGES (player/tools/media/mkimages.sh)"
rm -rf "$B"
mkdir -p "$B/data"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
SRCS="$(ls "$P"/src/image/*.c | grep -v '_ps3\.c$' | tr '\n' ' ') $P/src/plat/mac/plat_mac.c $HERE/test_maxsize.c"
if ! clang -std=gnu99 -O1 -g -Wall -Wextra -Werror $SAN -DMP_PLAT_MAC=1 -I"$P/src/core" -I"$P/src/image" \
     -I"$P/src/plat/mac" -I"$P/third_party/build/mac/include" $SRCS -o "$B/test_maxsize" -lm -lpthread \
     > "$B/build.txt" 2>&1; then
  cat "$B/build.txt"
  fail "test_maxsize does not build"
fi
[ -s "$B/build.txt" ] && { cat "$B/build.txt"; fail "test_maxsize's build printed messages"; }
echo "build: test_maxsize (AddressSanitizer, UBSan)"
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1
export MP_SIM_DATA="$B/data" MP_SIM_REALTIME=1
"$B/test_maxsize" "$IMAGES" > "$B/run.txt" 2> "$B/stderr.txt"
rc=$?
grep -v '^MAXSIZE' "$B/run.txt"
if grep -qE 'AddressSanitizer|runtime error:|LeakSanitizer' "$B/stderr.txt"; then
  grep -E -A12 'AddressSanitizer|runtime error:' "$B/stderr.txt" | head -30
  fail "a sanitizer report (build/maxsize/stderr.txt)"
fi
last=$(tail -1 "$B/run.txt")
[ $rc -eq 0 ] && case "$last" in "MAXSIZE MAC OK"*) ;; *) false ;; esac || fail "test_maxsize (exit $rc): $last"
echo "$last"
