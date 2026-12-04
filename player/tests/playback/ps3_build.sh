#!/bin/bash
# ps3_build.sh - gate G3 of leaf 1.6: the playback engine and both decoder adapters build with PSL1GHT (~/ps3dev,
# ppu-gcc 13) together with the building blocks, without a warning:
#   1. every source of player/src/playback compiled on its own with the player's flags and -Wextra besides
#      (-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell -DMP_PLAT_PS3=1, the source folders and the blocks on the include
#      path): no message at all; vdec_vp9_mac.c is the Mac's and is left out, as player/ps3/Makefile leaves out *_mac.c;
#   2. the G4 test program (ps3/play_ps3.c as mp_main) linked by player/ps3/Makefile from the PS3 platform, the
#      containers, the sound, the engine, the UI sounds and the building blocks (TEE VP9 as its guide says for PSL1GHT
#      without -DTV9_RSX, TEE HEVC with its PSL1GHT platform) into build/ps3/play-ps3.self: no "warning" in make's
#      output, the symbols of both blocks in the ELF;
#   3. the whole app (player/ps3/Makefile, every part's folder as it is) links with the engine into build/app-ps3:
#      no "warning", mp_player_open from src/playback (not a stand-in) in the ELF.
# Negative control: a copy of player.c with a planted warning (an unused variable) must fail the same compile.
# Prints "PLAYBACK PS3 BUILD OK" last, else "PLAYBACK PS3 BUILD FAILED: <why>" (exit 1).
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
fail() { echo "PLAYBACK PS3 BUILD FAILED: $*"; exit 1; }

[ -x "$CC" ] || fail "no $CC"
v=$("$CC" -dumpversion)
case "$v" in 13.*) ;; *) fail "ppu-gcc $v, expected GCC 13 (~/ps3dev)" ;; esac
case "$ROOT" in *' '*) fail "the path must not contain spaces (PSL1GHT's make rules): $ROOT" ;; esac
mkdir -p "$B/ps3-objs"

# 1. the sources alone
INC="-I$P/src/core -I$P/src/render -I$P/src/demux -I$P/src/audio -I$P/src/playback -I$P/src/plat/ps3"
INC="$INC -I$ROOT/vp9/baustein/tee_vp9 -I$ROOT/hevc/baustein/tee_hevc -isystem $PS3DEV/ppu/include"
FLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections"
FLAGS="$FLAGS -DMP_PLAT_PS3=1"
n=0
for f in "$P"/src/playback/*.c; do
  case "$f" in *_mac.c) continue ;; esac
  o="$B/ps3-objs/$(basename "$f" .c).o"
  if ! "$CC" $FLAGS $INC -c "$f" -o "$o" > "$o.txt" 2>&1 || [ -s "$o.txt" ]; then
    cat "$o.txt"
    fail "$(basename "$f") does not compile cleanly with ppu-gcc"
  fi
  n=$((n + 1))
done
[ $n -ge 4 ] || fail "only $n sources in player/src/playback (player.c, vdec.c, vdec_hevc.c, vdec_vp9.c)"
echo "sources: $n files of player/src/playback compiled with ppu-gcc $v -Wall -Wextra -Werror, no message"
# (negative control)
{ cat "$P/src/playback/player.c"; printf 'int planted_fn(void);\nint planted_fn(void)\n{\n\tint planted_unused;\n\treturn 0;\n}\n'; } \
  > "$B/ps3-objs/planted.c"
if "$CC" $FLAGS $INC -I"$P/src/playback" -c "$B/ps3-objs/planted.c" -o "$B/ps3-objs/planted.o" > "$B/ps3-objs/planted.txt" 2>&1; then
  fail "a planted warning went through the flags"
fi
echo "negative control: a planted warning stops the compile"

# 2. the test program of G4
ENGINE="$P/src/plat/ps3/plat_ps3.c $P/src/plat/ps3/main.c $P/src/plat/ps3/audio_out.c"
ENGINE="$ENGINE $(ls "$P"/src/demux/*.c "$P"/src/audio/*.c | tr '\n' ' ')"
ENGINE="$ENGINE $(ls "$P"/src/playback/*.c | grep -v '_mac\.c$' | tr '\n' ' ') $P/assets/gen/mp_sounds.c"
if ! make -C "$P/ps3" -j8 BUILD=../tests/playback/build/ps3 TARGET=play-ps3 FPASM= VPASM= "PLAYER_SRCS=$ENGINE" \
     EXTRA_SRCS="$HERE/ps3/play_ps3.c" self > "$B/ps3-build.txt" 2>&1; then
  grep -E 'error|Error' "$B/ps3-build.txt" | head -20
  fail "the PS3 test program did not build"
fi
if grep -i 'warning' "$B/ps3-build.txt"; then fail "the PS3 test program's build printed warnings"; fi
[ -s "$B/ps3/play-ps3.self" ] || fail "no build/ps3/play-ps3.self"
syms=$("$NM" "$B/ps3/play-ps3.elf" 2> /dev/null)
for s in mp_player_open mp_vdec_open tvp9_open thevc_open vdec_vp9_ops vdec_hevc_ops mp_adec_open mp_astream_open; do
  grep -Eq " [TDRB] \.?$s$" <<< "$syms" || fail "the test program has no $s"
done
echo "test program: build/ps3/play-ps3.self ($(wc -c < "$B/ps3/play-ps3.self" | tr -d ' ') bytes): the engine, TEE VP9 $(sed -n 's/#define TEE_VP9_VERSION "\(.*\)"/\1/p' "$ROOT/vp9/baustein/tee_vp9/tee_vp9.h") (SPEs alone), TEE HEVC $(sed -n 's/#define TEE_HEVC_VERSION "\(.*\)"/\1/p' "$ROOT/hevc/baustein/tee_hevc/tee_hevc.h"), the sound, no warning"

# 3. the whole app with the engine
if ! make -C "$P/ps3" -j8 BUILD=../tests/playback/build/app-ps3 elf > "$B/app-ps3-build.txt" 2>&1; then
  grep -E 'error|Error' "$B/app-ps3-build.txt" | head -20
  fail "the whole app did not link with the engine"
fi
if grep -i 'warning' "$B/app-ps3-build.txt"; then fail "the app's build printed warnings"; fi
syms=$("$NM" "$B/app-ps3/tee-media-player.elf" 2> /dev/null)
for s in mp_player_open mp_player_frame mp_vdec_open; do
  grep -Eq " T \.?$s$" <<< "$syms" || fail "the app's ELF has no $s from src/playback"
done
grep -q 'src/playback/player.c' "$B/app-ps3/tee-media-player.map" 2> /dev/null || grep -q 'playback/player.o' "$B/app-ps3/tee-media-player.map" ||
  fail "the app's map has no src/playback/player"
echo "app: build/app-ps3/tee-media-player.elf links with the engine (mp_player_open, mp_player_frame, mp_vdec_open), no warning"
echo "PLAYBACK PS3 BUILD OK"
