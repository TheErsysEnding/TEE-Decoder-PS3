#!/bin/bash
# ps3_build.sh - gate G2 of leaf 2.1: the media library builds with PSL1GHT (~/ps3dev, ppu-gcc 13) without a warning
# and links into the app:
#   1. every source of player/src/library, and G3's test program (ps3/lib_ps3.c), compiled on its own with the
#      player's flags and -Wextra besides (-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell -DMP_PLAT_PS3=1, PSL1GHT's
#      headers as system headers): no message at all;
#   2. G3's test program linked by player/ps3/Makefile from the PS3 platform (plat_ps3.c, main.c), the containers
#      (src/demux), the picture module (src/image: leaf 2.7, the library looks at pictures' headers through it), the
#      library and ps3/lib_ps3.c into build/ps3/lib-ps3.self: no "warning" in make's output, the library's interface,
#      its test hooks, the demuxer's probe and the picture module's look in the ELF;
#   3. the whole app (player/ps3/Makefile, every part's folder as it is) into build/app-ps3: no "warning", the
#      library's interface in the ELF and src/library's objects in its map.
# Negative control: a copy of library.c with a planted warning (an unused variable) must fail the same compile.
# Prints "LIBRARY PS3 BUILD OK" last, else "LIBRARY PS3 BUILD FAILED: <why>" (exit 1).
# "ps3_build.sh program" (rpcs3_library.sh) does 1 and 2 only and ends with "LIBRARY PS3 PROGRAM OK".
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
fail() { echo "LIBRARY PS3 BUILD FAILED: $*"; exit 1; }

[ -x "$CC" ] || fail "no $CC"
v=$("$CC" -dumpversion)
case "$v" in 13.*) ;; *) fail "ppu-gcc $v, expected GCC 13 (~/ps3dev)" ;; esac
case "$ROOT" in *' '*) fail "the path must not contain spaces (PSL1GHT's make rules): $ROOT" ;; esac
O="$B/ps3-objs"
rm -rf "$O"
mkdir -p "$O"

# 1. the sources alone
INC="-I$P/src/core -I$P/src/library -I$P/src/demux -I$P/src/image -I$P/src/plat/ps3 -isystem $PS3DEV/ppu/include"
FLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections"
FLAGS="$FLAGS -DMP_PLAT_PS3=1"
n=0
for f in "$P"/src/library/*.c "$HERE/ps3/lib_ps3.c"; do
  o="$O/$(basename "$f" .c).o"
  if ! "$CC" $FLAGS $INC -c "$f" -o "$o" > "$o.txt" 2>&1 || [ -s "$o.txt" ]; then
    cat "$o.txt"
    fail "$(basename "$f") does not compile cleanly with ppu-gcc"
  fi
  n=$((n + 1))
done
[ $n -ge 3 ] || fail "only $n sources (player/src/library: library.c, lib_util.c; tests/library/ps3/lib_ps3.c)"
echo "sources: $n files (player/src/library, tests/library/ps3/lib_ps3.c) compiled with ppu-gcc $v -Wall -Wextra -Werror, no message"
# (negative control)
{ cat "$P/src/library/library.c"; printf 'int planted_fn(void);\nint planted_fn(void)\n{\n\tint planted_unused;\n\treturn 0;\n}\n'; } \
  > "$O/planted.c"
if "$CC" $FLAGS $INC -c "$O/planted.c" -o "$O/planted.o" > "$O/planted.txt" 2>&1; then
  fail "a planted warning went through the flags"
fi
grep -q 'planted_unused' "$O/planted.txt" || { cat "$O/planted.txt"; fail "the planted warning failed for another reason"; }
echo "negative control: a planted warning stops the compile"

# 2. G3's test program
SRCS="$P/src/plat/ps3/plat_ps3.c $P/src/plat/ps3/main.c $(ls "$P"/src/demux/*.c "$P"/src/library/*.c | tr '\n' ' ')"
SRCS="$SRCS $(ls "$P"/src/image/*.c | grep -v '_mac\.c$' | tr '\n' ' ')"
rm -rf "$B/ps3"                         # (built anew: make's output must show every file's compile)
if ! make -C "$P/ps3" -j8 BUILD=../tests/library/build/ps3 TARGET=lib-ps3 FPASM= VPASM= BLOCK_SRCS= TP_SRCS= TP_LIBS= \
     "PLAYER_SRCS=$SRCS" EXTRA_SRCS="$HERE/ps3/lib_ps3.c" self > "$B/ps3-build.txt" 2>&1; then
  grep -E 'error|Error|undefined' "$B/ps3-build.txt" | head -20
  fail "the PS3 test program did not build (log: $B/ps3-build.txt)"
fi
if grep -i 'warning' "$B/ps3-build.txt"; then fail "the PS3 test program's build printed warnings"; fi
[ -s "$B/ps3/lib-ps3.self" ] || fail "no build/ps3/lib-ps3.self"
syms=$("$NM" "$B/ps3/lib-ps3.elf" 2> /dev/null)
for s in mp_main mp_library_start mp_library_stop mp_library_hold mp_library_list mp_library_find mp_library_opened \
         mp_library_take_news lib_test_get lib_name_cmp mp_demux_probe mp_image_info_why; do
  grep -Eq " [TD] \.?$s$" <<< "$syms" || fail "the test program has no $s"
done
echo "test program: build/ps3/lib-ps3.self ($(wc -c < "$B/ps3/lib-ps3.self" | tr -d ' ') bytes): the platform, the containers, the library, no warning"
if [ "${1:-}" = program ]; then echo "LIBRARY PS3 PROGRAM OK"; exit 0; fi

# 3. the whole app
rm -rf "$B/app-ps3"
if ! make -C "$P/ps3" -j8 BUILD=../tests/library/build/app-ps3 elf > "$B/app-ps3-build.txt" 2>&1; then
  grep -E 'error|Error|undefined' "$B/app-ps3-build.txt" | head -20
  fail "the whole app did not link (log: $B/app-ps3-build.txt)"
fi
if grep -i 'warning' "$B/app-ps3-build.txt"; then fail "the app's build printed warnings"; fi
syms=$("$NM" "$B/app-ps3/tee-media-player.elf" 2> /dev/null)
for s in mp_library_start mp_library_stop mp_library_list mp_library_generation mp_library_kind_of; do
  grep -Eq " T \.?$s$" <<< "$syms" || fail "the app's ELF has no $s from src/library"
done
for o in library lib_util; do
  grep -q "src/library/$o\.o" "$B/app-ps3/tee-media-player.map" 2> /dev/null || fail "the app's map has no src/library/$o.o"
done
echo "app: build/app-ps3/tee-media-player.elf links with the library (mp_library_start, mp_library_list, mp_library_generation), no warning"
echo "LIBRARY PS3 BUILD OK"
