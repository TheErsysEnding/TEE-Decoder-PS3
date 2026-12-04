#!/bin/sh
# ps3_build.sh - G5: the sound part builds with PSL1GHT (~/ps3dev, ppu-gcc 13) without a warning:
#   1. the PPU libraries (player/third_party/build_libs.sh ppu: libopus 1.5.2, faad2 2.11.2 - their compilers'
#      messages must hold no warning);
#   2. every source of player/src/audio, player/third_party/tee_opus/tee_opus.c and player/src/plat/ps3/audio_out.c
#      with -std=gnu99 -O2 -Wall -Wextra -Werror (PSL1GHT's headers as system headers), and since leaf 2.5 the
#      demuxer (player/src/demux: the test program reads MP3, FLAC and Ogg Vorbis files with it on the PPU);
#   3. the RPCS3 test program (tests/audio/ps3: main.c, its lv2 stand-in for mp_plat.h, the UI sounds - leaf 1.1's
#      player/assets/gen/mp_sounds.c when it is there, else the synthetic ones - and the embedded test packets made by
#      embed_media from mkmedia.sh's media), linked with the libraries and PSL1GHT's libaudio: no message from the
#      compiler or the linker, then stripped, sprxlinker, make_self -> build/ps3/audio_test.self.
# Negative control: a file with a planted warning (an unused variable) must fail the same compile.
# Prints "AUDIO PS3 BUILD OK" last only when all of it holds; else "AUDIO PS3 BUILD FAILED: <why>" (exit 1).
# The toolchain must be ~/ps3dev's (GCC 13): the older GCC 7 one in Desktop/CLAUDE-CODE/PS3/ps3dev is refused.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
PS3DEV=$HOME/ps3dev
export PS3DEV PSL1GHT=$PS3DEV PATH="$PS3DEV/bin:$PS3DEV/ppu/bin:$PATH"
CC=$PS3DEV/ppu/bin/ppu-gcc
B=$here/build/ps3
fail() { echo "AUDIO PS3 BUILD FAILED: $*"; exit 1; }

[ -x "$CC" ] || fail "no ppu-gcc in $PS3DEV"
v=$("$CC" -dumpversion)
case "$v" in 13.*) ;; *) fail "ppu-gcc $v, expected GCC 13 ($PS3DEV)" ;; esac
for t in sprxlinker make_self ppu-strip; do command -v $t > /dev/null || fail "no $t in $PS3DEV"; done
mkdir -p "$B/obj"

# 1. the libraries
if ! sh "$P/third_party/build_libs.sh" ppu > "$B/libs.txt" 2>&1; then cat "$B/libs.txt"; fail "the PPU libraries"; fi
grep -q 'LIBS ppu OK (.*, 0 compiler warnings' "$B/libs.txt" || { cat "$B/libs.txt"; fail "the PPU libraries had warnings"; }
sed -n 's/^LIBS ppu OK/libraries: OK/p' "$B/libs.txt"

MACHDEP="-mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections"
CFLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror $MACHDEP -isystem $PS3DEV/ppu/include -I$P/src/core -I$P/src/audio \
-I$P/third_party/tee_opus -I$P/third_party/build/ppu/include"
objs=""
compile() {   # source object
	if ! "$CC" $CFLAGS -c "$1" -o "$2" > "$2.txt" 2>&1 || [ -s "$2.txt" ]; then
		cat "$2.txt"
		fail "$(basename "$1") does not compile cleanly"
	fi
	objs="$objs $2"
}

# (negative control: a planted warning must stop the same compile)
printf 'int planted(void)\n{\n\tint unused;\n\treturn 0;\n}\n' > "$B/planted.c"
if "$CC" $CFLAGS -c "$B/planted.c" -o "$B/planted.o" > "$B/planted.txt" 2>&1; then
	fail "the flags let a planted warning (an unused variable) through"
fi
echo "negative control: a planted warning stops the compile"

# 2. the sound sources, the Opus block and the PS3 output
n=0
for f in "$P"/src/audio/*.c "$P/third_party/tee_opus/tee_opus.c" "$P/src/plat/ps3/audio_out.c" "$P"/src/demux/*.c; do
	compile "$f" "$B/obj/$(basename "$f" .c).o"
	n=$((n + 1))
done
echo "sources: $n files compiled with -Wall -Wextra -Werror, no message (the sound part, the Opus block, the port, the demuxer)"

# 3. the test program
media=$(sh "$here/mkmedia.sh")
make -s -C "$here" build/embed_media > /dev/null || fail "embed_media"
"$here/build/embed_media" "$media" "$B/embed.c" 2> "$B/embed.txt" || { cat "$B/embed.txt"; fail "embedding the test packets"; }
CFLAGS="$CFLAGS -I$here/ps3"
compile "$here/ps3/main.c" "$B/obj/main.o"
compile "$here/ps3/plat_ps3_stub.c" "$B/obj/plat_ps3_stub.o"
compile "$B/embed.c" "$B/obj/embed.o"
# the UI sounds: leaf 1.1's generated ones when they are there and compile (-Wall -Werror as the rules ask for
# ppu-gcc; -Wno-comment for mp_assets.h's slash-star in a comment, reported to the driver) - their file is not this
# leaf's, so a broken or half-written one falls back to the synthetic sounds with a note instead of failing here
sounds="the synthetic test sounds"
if [ -f "$P/assets/gen/mp_sounds.c" ] &&
   "$CC" $(echo "$CFLAGS" | sed 's/ -Wextra//') -Wno-comment -c "$P/assets/gen/mp_sounds.c" -o "$B/obj/mp_sounds.o" \
         > "$B/obj/mp_sounds.o.txt" 2>&1 && [ ! -s "$B/obj/mp_sounds.o.txt" ]; then
	CFLAGS="$CFLAGS -DTEST_SOUNDS_ONLY_HELPERS"
	objs="$objs $B/obj/mp_sounds.o"
	sounds="leaf 1.1's player/assets/gen/mp_sounds.c"
elif [ -f "$P/assets/gen/mp_sounds.c" ]; then
	sounds="the synthetic test sounds (leaf 1.1's mp_sounds.c did not compile cleanly: $B/obj/mp_sounds.o.txt)"
fi
compile "$here/test_sounds.c" "$B/obj/test_sounds.o"
TPL="$P/third_party/build/ppu/lib"
if ! "$CC" $MACHDEP $objs "$TPL/libopus.a" "$TPL/libfaad2.a" "$TPL/libminimp3.a" "$TPL/libdrflac.a" "$TPL/libstbvorbis.a" \
     -L"$PS3DEV/ppu/lib" -laudio -lsysmodule -lrt -llv2 -lm -Wl,-Map,"$B/audio_test.map" -o "$B/audio_test.elf" \
     > "$B/link.txt" 2>&1 || [ -s "$B/link.txt" ]; then
	cat "$B/link.txt"
	fail "the test program does not link cleanly"
fi
ppu-strip "$B/audio_test.elf" -o "$B/audio_test.stripped.elf"
sprxlinker "$B/audio_test.stripped.elf" > "$B/self.txt" 2>&1 || { cat "$B/self.txt"; fail "sprxlinker"; }
make_self "$B/audio_test.stripped.elf" "$B/audio_test.self" >> "$B/self.txt" 2>&1 || { cat "$B/self.txt"; fail "make_self"; }
[ -s "$B/audio_test.self" ] || fail "no audio_test.self"
echo "test program: $(wc -c < "$B/audio_test.self" | tr -d ' ') bytes ($B/audio_test.self), UI sounds: $sounds"
echo "AUDIO PS3 BUILD OK"
