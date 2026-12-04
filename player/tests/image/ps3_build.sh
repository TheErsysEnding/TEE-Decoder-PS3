#!/bin/bash
# ps3_build.sh - gate G3 of leaf 2.6: the picture module builds with PSL1GHT (~/ps3dev, ppu-gcc 13) without a warning,
# and its PPU code has no floating-point load or store at all (the PPU's rule: a float load from an address that is not
# word-aligned stops the thread on the console - the module is integer code, its listing must show it):
#   1. every source of player/src/image (not *_mac.c), and G4's test program (ps3/image_ps3.c, img_md5.c), compiled on
#      its own with the player's flags and -Wextra besides (-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell
#      -DMP_PLAT_PS3=1 and PSL1GHT's MACHDEP, its headers as system headers): no message at all;
#   2. the PPU listing (ppu-objdump -d) of every module object: no floating-point instruction (lfs / lfd / stfs / stfd
#      and their indexed and update forms, and every f* arithmetic); the count per object printed;
#   3. G4's test program linked by player/ps3/Makefile from the PS3 platform (plat_ps3.c, main.c), the module, img_md5.c
#      and ps3/image_ps3.c into build/ps3/image-ps3.self: no "warning" in make's output, the module's interface and
#      sysThreadGetId (the decodes' shares) in the ELF; the listing of the module's objects as the Makefile built them
#      checked again;
#   4. the whole app (player/ps3/Makefile, every part's folder as it is) into build/app-ps3: the module's interface in
#      the ELF and src/image's objects in its map - reported; a failure there that is not src/image's is another
#      part's and only noted.
# Negative controls: a copy of image.c with a planted warning (an unused variable) must fail the compile, and a planted
# float read from a byte buffer must show in the listing scan.
# Prints "IMAGE PS3 BUILD OK" last, else "IMAGE PS3 BUILD FAILED: <why>" (exit 1).
# "ps3_build.sh program" (rpcs3_image.sh) does 1 - 3 only and ends with "IMAGE PS3 PROGRAM OK".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
P="$ROOT/player"
B="$HERE/build"
PS3DEV="$HOME/ps3dev"
CC="$PS3DEV/ppu/bin/ppu-gcc"
NM="$PS3DEV/ppu/bin/ppu-nm"
OBJDUMP="$PS3DEV/ppu/bin/ppu-objdump"
fail() { echo "IMAGE PS3 BUILD FAILED: $*"; exit 1; }

[ -x "$CC" ] || fail "no $CC"
[ -x "$OBJDUMP" ] || fail "no $OBJDUMP"
v=$("$CC" -dumpversion)
case "$v" in 13.*) ;; *) fail "ppu-gcc $v, expected GCC 13 (~/ps3dev)" ;; esac
case "$ROOT" in *' '*) fail "the path must not contain spaces (PSL1GHT's make rules): $ROOT" ;; esac
[ -s "$P/third_party/build/ppu/include/stb_image.h" ] || fail "no stb_image.h in player/third_party/build/ppu/include (build_libs.sh)"
O="$B/ps3-objs"
rm -rf "$O"
mkdir -p "$O"

# the floating-point instructions in an object's listing: "<count> <first ones>"
fp_scan() {
  "$OBJDUMP" -d "$1" | awk -F'\t' 'NF >= 3 { split($3, a, " "); m = a[1]
      if (m ~ /^(lf|stf|f[a-z])/ && m != "fence") { n++; if (n <= 3) first = first " " m } }
    END { printf "%d%s\n", n, first }'
}

# 1. the sources alone
INC="-I$P/src/core -I$P/src/image -I$P/src/plat/ps3 -I$HERE -I$P/third_party/build/ppu/include -isystem $PS3DEV/ppu/include"
FLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections"
FLAGS="$FLAGS -DMP_PLAT_PS3=1"
n=0
MODOBJS=""
for f in "$P"/src/image/*.c "$HERE/img_md5.c" "$HERE/ps3/image_ps3.c"; do
  case "$f" in *_mac.c) continue ;; esac
  o="$O/$(basename "$f" .c).o"
  if ! "$CC" $FLAGS $INC -c "$f" -o "$o" > "$o.txt" 2>&1 || [ -s "$o.txt" ]; then
    cat "$o.txt"
    fail "$(basename "$f") does not compile cleanly with ppu-gcc"
  fi
  case "$f" in "$P"/src/image/*) MODOBJS="$MODOBJS $o" ;; esac
  n=$((n + 1))
done
[ $n -ge 10 ] || fail "only $n sources (player/src/image and the test program)"
echo "sources: $n files (player/src/image, tests/image/img_md5.c, tests/image/ps3/image_ps3.c) compiled with ppu-gcc $v -Wall -Wextra -Werror, no message"
# (negative control: a warning)
{ cat "$P/src/image/image.c"; printf 'int planted_fn(void);\nint planted_fn(void)\n{\n\tint planted_unused;\n\treturn 0;\n}\n'; } \
  > "$O/planted.c"
if "$CC" $FLAGS $INC -c "$O/planted.c" -o "$O/planted.o" > "$O/planted.txt" 2>&1; then
  fail "a planted warning went through the flags"
fi
grep -q 'planted_unused' "$O/planted.txt" || { cat "$O/planted.txt"; fail "the planted warning failed for another reason"; }
echo "negative control: a planted warning stops the compile"

# 2. the listing
total=0
line=""
for o in $MODOBJS; do
  r=$(fp_scan "$o")
  c=${r%% *}
  [ "$c" = "$r" ] && first="" || first=${r#* }
  [ "$c" -eq 0 ] || fail "$(basename "$o"): $c floating-point instructions in its PPU listing ($first)"
  total=$((total + c))
  line="$line $(basename "$o" .o)=$c"
done
echo "PPU listing: no floating-point instruction in the module's objects:$line"
# (negative control: a float read from a byte buffer must show)
printf '#include <stdint.h>\nfloat planted_get(const uint8_t *p);\nfloat planted_get(const uint8_t *p)\n{\n\treturn *(const float *)(p + 1);\n}\n' > "$O/planted_fp.c"
"$CC" $FLAGS -Wno-cast-align -c "$O/planted_fp.c" -o "$O/planted_fp.o" > "$O/planted_fp.txt" 2>&1 || { cat "$O/planted_fp.txt"; fail "the planted float read does not compile"; }
r=$(fp_scan "$O/planted_fp.o")
[ "${r%% *}" -ge 1 ] || fail "the listing scan missed a planted float read from a byte buffer"
echo "negative control: the scan finds a planted float read from a byte buffer ($r)"

# 3. G4's test program
SRCS="$P/src/plat/ps3/plat_ps3.c $P/src/plat/ps3/main.c $(ls "$P"/src/image/*.c | grep -v '_mac\.c$' | tr '\n' ' ')"
rm -rf "$B/ps3"                         # (built anew: make's output must show every file's compile)
if ! make -C "$P/ps3" -j8 BUILD=../tests/image/build/ps3 TARGET=image-ps3 FPASM= VPASM= BLOCK_SRCS= TP_SRCS= TP_LIBS= \
     "PLAYER_SRCS=$SRCS" "EXTRA_SRCS=$HERE/img_md5.c $HERE/ps3/image_ps3.c" "EXTRA_CFLAGS=-I$HERE" self \
     > "$B/ps3-build.txt" 2>&1; then
  grep -E 'error|Error|undefined' "$B/ps3-build.txt" | head -20
  fail "the PS3 test program did not build (log: $B/ps3-build.txt)"
fi
if grep -i 'warning' "$B/ps3-build.txt"; then fail "the PS3 test program's build printed warnings"; fi
[ -s "$B/ps3/image-ps3.self" ] || fail "no build/ps3/image-ps3.self"
syms=$("$NM" "$B/ps3/image-ps3.elf" 2> /dev/null)
for s in mp_main mp_image_info mp_image_load mp_image_free mp_image_thumb img_share_begin img_md5_hex sysThreadGetId; do
  grep -Eq " [TDW] \.?$s$" <<< "$syms" || fail "the test program has no $s"
done
for o in "$B"/ps3/obj/player/src/image/*.o; do
  r=$(fp_scan "$o")
  [ "${r%% *}" -eq 0 ] || fail "$(basename "$o") as the Makefile built it: ${r%% *} floating-point instructions (${r#* })"
done
echo "test program: build/ps3/image-ps3.self ($(wc -c < "$B/ps3/image-ps3.self" | tr -d ' ') bytes): the platform, the module, no warning; the Makefile's module objects without floating point too"
if [ "${1:-}" = program ]; then echo "IMAGE PS3 PROGRAM OK"; exit 0; fi

# 4. the whole app
rm -rf "$B/app-ps3"
if make -C "$P/ps3" -j8 BUILD=../tests/image/build/app-ps3 elf > "$B/app-ps3-build.txt" 2>&1; then
  if grep -i 'warning' "$B/app-ps3-build.txt"; then fail "the app's build printed warnings"; fi
  syms=$("$NM" "$B/app-ps3/tee-media-player.elf" 2> /dev/null)
  for s in mp_image_info mp_image_load mp_image_free mp_image_thumb; do
    grep -Eq " T \.?$s$" <<< "$syms" || fail "the app's ELF has no $s from src/image"
  done
  for o in image img_decode img_mem img_probe img_read img_scale img_thumb img_sys_ps3; do
    grep -q "src/image/$o\.o" "$B/app-ps3/tee-media-player.map" 2> /dev/null || fail "the app's map has no src/image/$o.o"
  done
  echo "app: build/app-ps3/tee-media-player.elf links with the module (mp_image_info, mp_image_load, mp_image_thumb), no warning"
else
  if grep -E 'error|undefined|multiple definition' "$B/app-ps3-build.txt" | grep -q 'src/image\|mp_image_\|img_'; then
    grep -E 'error|undefined|multiple definition' "$B/app-ps3-build.txt" | head -10
    fail "the whole app does not build because of src/image (log: $B/app-ps3-build.txt)"
  fi
  echo "NOTE: the whole app did not build, not because of src/image (another part's files; log: $B/app-ps3-build.txt):"
  grep -E 'error|undefined' "$B/app-ps3-build.txt" | head -3 | sed 's/^/  /'
fi
echo "IMAGE PS3 BUILD OK"
