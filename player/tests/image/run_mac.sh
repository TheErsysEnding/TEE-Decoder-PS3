#!/bin/bash
# run_mac.sh - gate G2 of leaf 2.6 (make -s -C player/tests/image check): the picture module on the Mac.
#   1. the test pictures (player/tools/media/mkimages.sh, IMAGE MEDIA OK);
#   2. every source of player/src/image (the Mac's: not *_ps3.c) compiled with the simulator's own flags
#      (player/mac/Makefile: clang -std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1): no
#      message at all;
#   3. img_test.c with the module and the Mac platform (plat_mac.c) built with AddressSanitizer and
#      UndefinedBehaviorSanitizer (every report fatal);
#   4. the negative controls: a heap overflow on purpose must be stopped by the sanitizer, and the suite's checkers
#      must catch six planted faults (a pixel off by 2, a mirrored orientation, a picture moved by a pixel, an
#      estimate below the peak, a mirrored chart's markers; leaf 2.7: a region's window a pixel off);
#   5. the suite (img_test.c: info, decodes at full size and into three boxes against ffmpeg (JPEG: its planes, JFIF's
#      conversion), libjpeg-turbo's djpeg, the charts and stb_image's own decoder, the memory against the estimate and
#      the shares' limits, the limits, four threads under a small budget, the thumbnail cache, broken files and
#      fuzzing; leaf 2.7: regions - windows of the scaled picture the same pixels as its whole, in every orientation,
#      within their estimate -, the hold stopping running decodes, the thumbnails' reasons, the covers, the UI
#      thread's guard) with a data folder of its own and a simulator volume (/dev_usb000) - no failure, no sanitizer
#      report, at least 1500 checks, nothing of the module's memory left.
# Prints a summary (the scaler against ffmpeg's area scaler, the decodes against the charts, the memory per megapixel)
# and "IMAGE MAC OK" last, else "IMAGE MAC FAILED: <why>" (exit 1). Work files in build/ (not committed).
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
P="$ROOT/player"
B="$HERE/build"
IMAGES=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
MIN_CHECKS=1500
fail() { echo "IMAGE MAC FAILED: $*"; exit 1; }

mkdir -p "$B"
# 1. the pictures
sh "$P/tools/media/mkimages.sh" > "$B/mkimages.txt" 2>&1
tail -1 "$B/mkimages.txt" | grep -qx 'IMAGE MEDIA OK' || { tail -5 "$B/mkimages.txt"; fail "the test pictures (mkimages.sh)"; }
echo "pictures: $(grep -c . "$IMAGES/images.tsv") in $IMAGES"

# 2. the module with the simulator's flags
FLAGS="-std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1"
INC=""
for d in core render demux audio playback library image ui app plat/mac; do INC="$INC -I$P/src/$d"; done
INC="$INC -I$P/assets/gen -I$P/third_party/build/mac/include"
n=0
mkdir -p "$B/objs"
for f in "$P"/src/image/*.c; do
  case "$f" in *_ps3.c) continue ;; esac
  o="$B/objs/$(basename "$f" .c).o"
  if ! clang $FLAGS $INC -c "$f" -o "$o" > "$o.txt" 2>&1 || [ -s "$o.txt" ]; then
    cat "$o.txt"
    fail "$(basename "$f") does not compile cleanly with the simulator's flags"
  fi
  n=$((n + 1))
done
[ $n -ge 8 ] || fail "only $n sources in player/src/image"
echo "build: $n files of player/src/image with the simulator's flags, no message"

# 3. the test program with the sanitizers
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
SRCS="$(ls "$P"/src/image/*.c | grep -v '_ps3\.c$' | tr '\n' ' ') $P/src/plat/mac/plat_mac.c $HERE/img_md5.c $HERE/img_test.c"
if ! clang -std=gnu99 -O1 -g -Wall -Wextra -Werror $SAN -DMP_PLAT_MAC=1 -I"$P/src/core" -I"$P/src/image" \
     -I"$P/src/plat/mac" -I"$P/third_party/build/mac/include" $SRCS -o "$B/img_test" -lm -lpthread > "$B/build.txt" 2>&1; then
  cat "$B/build.txt"
  fail "img_test does not build"
fi
[ -s "$B/build.txt" ] && { cat "$B/build.txt"; fail "img_test's build printed messages"; }
echo "test program: build/img_test (AddressSanitizer, UndefinedBehaviorSanitizer)"

# 4. the negative controls
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=0
export UBSAN_OPTIONS=print_stacktrace=1
"$B/img_test" asan > "$B/asan.txt" 2>&1 && fail "the planted heap overflow was not stopped (no sanitizer?)"
grep -q 'AddressSanitizer: heap-buffer-overflow' "$B/asan.txt" || fail "the planted heap overflow gave no sanitizer report"
echo "negative control: the sanitizer stops a planted heap overflow"
export MP_SIM_DATA="$B/data"
rm -rf "$B/data" "$B/work"
mkdir -p "$B/data" "$B/work/thumbpics"
for what in exact orient psnr memory marker region; do
  "$B/img_test" plant "$IMAGES" "$B/work" $what > "$B/plant-$what.txt" 2>&1
  rc=$?
  [ $rc -eq 0 ] && grep -q "PLANT $what caught" "$B/plant-$what.txt" || { cat "$B/plant-$what.txt" | tail -5; fail "the planted fault '$what' was not caught (rc $rc)"; }
done
echo "negative controls: six planted faults caught (a pixel off by 2, a mirrored orientation, a picture moved by a pixel, an estimate below the peak, mirrored markers, a region window a pixel off)"

# 5. the suite
rm -rf "$B/data" "$B/work"
mkdir -p "$B/data" "$B/work/thumbpics"
export MP_SIM_VOLUMES="$B/work/thumbpics=USB 1:usb"
T0=$(date +%s)
"$B/img_test" suite "$IMAGES" "$B/work" > "$B/suite.txt" 2> "$B/suite-stderr.txt"
rc=$?
T1=$(date +%s)
grep '^FAIL' "$B/suite.txt" | head -25
if grep -qE 'AddressSanitizer|runtime error:|LeakSanitizer' "$B/suite-stderr.txt"; then
  grep -E -A12 'AddressSanitizer|runtime error:' "$B/suite-stderr.txt" | head -40
  fail "a sanitizer report in the suite (build/suite-stderr.txt)"
fi
last=$(tail -1 "$B/suite.txt")
echo "suite: $last ($((T1 - T0)) s)"
[ $rc -eq 0 ] || fail "the suite exited with $rc: $last"
checks=$(echo "$last" | sed -n 's/^SUITE checks=\([0-9]*\) failed=\([0-9]*\).*/\1/p')
failed=$(echo "$last" | sed -n 's/^SUITE checks=\([0-9]*\) failed=\([0-9]*\).*/\2/p')
[ -n "$checks" ] && [ "$failed" = 0 ] || fail "the suite: $last"
[ "$checks" -ge $MIN_CHECKS ] || fail "only $checks checks (at least $MIN_CHECKS expected)"

# the summary
awk '$1 == "AREA" { n++; s += $NF; if (min == "" || $NF < min) { min = $NF; at = $2 } }
     END { if (n) printf "scaler against ffmpeg'"'"'s area scaler: %d scaled pictures, %.2f dB on average, lowest %.2f dB (%s)\n", n, s / n, min, at }' "$B/suite.txt"
awk '$1 == "JPEG" { n++; split($4, a, "="); split($6, b, "="); split($8, c, "=")
       if (fa == "" || a[2] + 0 < fa) { fa = a[2] + 0; fat = $2 }
       if (b[2] + 0 < 99 && (fb == "" || b[2] + 0 < fb)) { fb = b[2] + 0; fbt = $2 }
       if (c[2] + 0 < 99 && (fc == "" || c[2] + 0 < fc)) { fc = c[2] + 0; fct = $2 } }
     END { if (n) printf "JPEG at full size: %d, lowest %.2f dB against ffmpeg'"'"'s decode (%s), %.2f against djpeg (%s); ffmpeg'"'"'s own RGBA %.2f (%s)\n", n, fa, fat, fb, fbt, fc, fct }' "$B/suite.txt"
grep '^SLIP' "$B/suite.txt"
awk '$1 == "TRUTH" { n++; if (min == "" || $NF < min) { min = $NF; at = $2 " " $3 } }
     END { if (n) printf "lossless pictures, GIF and the photo against their chart / photo: %d, lowest %.2f dB (%s)\n", n, min, at }' "$B/suite.txt"
awk '$1 == "TRUTHLUMA" { n++; if (min == "" || $NF < min) { min = $NF; at = $2 " " $3 } }
     END { if (n) printf "JPEG charts, luma against the chart: %d, lowest %.2f dB (%s)\n", n, min, at }' "$B/suite.txt"
awk '$1 == "TRUTHRGB" { n++; if (min == "" || $NF < min) { min = $NF; at = $2 " " $3 } }
     END { if (n) printf "  (their colours, for the record: lowest %.2f dB (%s) - 1-pixel colour detail, lost to the chroma subsampling)\n", min, at }' "$B/suite.txt"
grep '^SHARES' "$B/suite.txt"
grep '^REGIONS\|^REGION64\|^HOLD\|^GUARD' "$B/suite.txt"
grep '^FUZZ' "$B/suite.txt"
grep '^LIMIT' "$B/suite.txt"
echo "memory per megapixel (the module's peak, as decoded into 1920 x 1080; refused ones measured without limits):"
grep '^MEM .*@1920x1080\|^MEM .* unlimited' "$B/suite.txt" | awk '{ split($0, a, " "); name = a[2]; peak = 0; px = 0
  for (i = 3; i <= NF; i++) { split($i, kv, "="); if (kv[1] == "peak") peak = kv[2]; if (kv[1] == "px") px = kv[2] }
  if (px >= 4000000) printf "  %-34s %6.1f MP  peak %6.1f MB  %5.2f bytes a pixel\n", name ($0 ~ /unlimited/ ? " (no limits)" : ""), px / 1e6, peak / 1048576, peak / px }'
echo "IMAGE MAC OK"
