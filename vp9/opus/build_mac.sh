#!/usr/bin/env bash
# build_mac.sh : tee_opus with libopus's decoder for this machine - build/libtee_opus.a (the same source files and
# options as the PS3 builds: tee_opus.o and libopus's objects; a program that links it takes the decoder's only) and
# the test program build/test_tee_opus. libopus 1.5.2 from ~/Library/Caches/tee-audio-src (tools/get_audio_src.sh).
set -euo pipefail
cd "$(dirname "$0")"
OPUS="${OPUS_SRC:-$HOME/Library/Caches/tee-audio-src/opus/opus-1.5.2}"
DEF="-DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1 -I$OPUS/include -I$OPUS/celt -I$OPUS/silk -I$OPUS/silk/float -I$OPUS -I."
rm -rf build && mkdir -p build/o
n=0
for f in $(bash ./opus_files.sh "$OPUS"); do
	o=build/o/$(echo "${f#$OPUS/}" | tr '/' '_' | sed 's/\.c$/.o/')
	cc -O2 -w $DEF -c "$f" -o "$o"
	n=$((n + 1))
done
cc -O2 -Wall $DEF -c tee_opus.c -o build/o/tee_opus.o
ar rcs build/libtee_opus.a build/o/*.o
cc -O2 -Wall -I. -o build/test_tee_opus test_tee_opus.c build/libtee_opus.a -lm
echo "build/libtee_opus.a: tee_opus + $n libopus files; build/test_tee_opus"
