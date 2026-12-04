#!/bin/sh
# build.sh - builds the demuxer's Mac test programs from player/src/demux + this folder (run from anywhere):
#   build/dmx_dump        clang -O2 (the oracles' runs)
#   build/dmx_dump_asan   clang -O1 -g -fsanitize=address,undefined (the fuzz runs)
# Both count the demuxer's allocations (DMX_ALLOC_HOOK) to find leaks. Prints the binaries' paths.
#   sh build.sh adec      only build/adec_fuzz_asan: the demuxer and the sound decoders (src/audio/adec.c; minimp3,
#                         dr_flac and stb_vorbis from third_party/build/mac/gen - build_libs.sh's sources - built with
#                         the sanitizers too; libopus and faad2 as built) for fuzz_demux.mjs's decoder stage. Prints
#                         its path.
# DMX_SRC=<folder>: the demuxer's sources from there instead (a copy with a planted fault: the checks' own tests);
# the binaries then go to build/planted.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
SRC="${DMX_SRC:-$ROOT/player/src/demux}"
OUT="$HERE/build"
[ -n "${DMX_SRC:-}" ] && OUT="$HERE/build/planted"
mkdir -p "$OUT"
FILES="$(ls "$SRC"/*.c | tr '\n' ' ') $HERE/plat_file.c"
INC="-I$ROOT/player/src/core -I$SRC"
W="-std=gnu99 -Wall -Wextra -Werror"
SAN="-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined"
if [ "${1:-}" = adec ]; then
	TP="$ROOT/player/third_party"
	LIB="$TP/build/mac"
	[ -s "$LIB/gen/tp_minimp3.c" ] && [ -s "$LIB/lib/libopus.a" ] || sh "$TP/build_libs.sh" mac > /dev/null
	clang $W $SAN $INC -I$ROOT/player/src/audio -I$TP/tee_opus -I$LIB/include $FILES "$HERE/adec_fuzz.c" \
	  "$ROOT/player/src/audio/adec.c" "$TP/tee_opus/tee_opus.c" "$LIB/gen/tp_minimp3.c" "$LIB/gen/tp_dr_flac.c" \
	  "$LIB/gen/tp_stb_vorbis.c" "$LIB/lib/libopus.a" "$LIB/lib/libfaad2.a" -lm -o "$OUT/adec_fuzz_asan"
	echo "$OUT/adec_fuzz_asan"
	exit 0
fi
clang $W -DDMX_ALLOC_HOOK -O2 $INC $FILES "$HERE/dmx_dump.c" -o "$OUT/dmx_dump"
clang $W -DDMX_ALLOC_HOOK $SAN $INC $FILES "$HERE/dmx_dump.c" -o "$OUT/dmx_dump_asan"
echo "$OUT/dmx_dump"
echo "$OUT/dmx_dump_asan"
