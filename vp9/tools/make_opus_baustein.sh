#!/bin/bash
# make_opus_baustein.sh : the building block tee_opus as a folder an app can take - baustein-opus/tee_opus/: the
# block's two files (opus/tee_opus.h, .c), libopus 1.5.2's decoder sources and headers (libopus/, from
# ~/Library/Caches/tee-audio-src, the files opus/opus_files.sh lists; its COPYING goes along), libopus_files.txt and
# build_cell.bat, which builds libtee_opus.a with Sony's SDK. The library itself (lib/libtee_opus.a) is built on the
# build machine from exactly this folder and copied back by hand - this script keeps one that is there only if the
# sources it was built from are these (lib/built-from.sha256).
set -euo pipefail
cd "$(dirname "$0")/.."
O="${OPUS_SRC:-$HOME/Library/Caches/tee-audio-src/opus/opus-1.5.2}"
B=baustein-opus/tee_opus
KEEP=$(mktemp -d /tmp/tee-opus-lib.XXXX)
[ -d "$B/lib" ] && cp -R "$B/lib" "$KEEP/"
rm -rf "$B" && mkdir -p "$B/libopus"
cp opus/tee_opus.h opus/tee_opus.c "$B/"
for f in $(bash opus/opus_files.sh "$O"); do
  r=${f#$O/}
  mkdir -p "$B/libopus/$(dirname "$r")"
  cp "$f" "$B/libopus/$r"
done
for d in include celt silk silk/float src; do
  mkdir -p "$B/libopus/$d"
  cp "$O/$d"/*.h "$B/libopus/$d/"
done
cp "$O/COPYING" "$O/AUTHORS" "$B/libopus/"
( cd "$B" && find libopus -name '*.c' | sort > libopus_files.txt )
python3 - "$B" <<'PY'
import os, sys
p = sys.argv[1]
files = [l.strip() for l in open(os.path.join(p, 'libopus_files.txt')) if l.strip()]
flags = ('-O2 -std=gnu99 -w -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1 -Ilibopus/include -Ilibopus/celt '
         '-Ilibopus/silk -Ilibopus/silk/float -Ilibopus -I.')
lines = ['@echo off',
         'rem build_cell.bat : lib\\libtee_opus.a with Sony\'s SDK (ppu-lv2-gcc on the PATH, or under C:\\usr\\local\\cell):',
         'rem tee_opus.c and libopus 1.5.2\'s decoder (the files of libopus_files.txt). Made by tools/make_opus_baustein.sh.',
         'setlocal',
         'set PATH=C:\\usr\\local\\cell\\host-win32\\ppu\\bin;C:\\usr\\local\\cell\\host-win32\\bin;%PATH%',
         'if exist obj rmdir /s /q obj',
         'mkdir obj',
         'if not exist lib mkdir lib',
         'set F=' + flags]
for f in files:
    o = 'obj\\' + f[len('libopus/'):].replace('/', '_')[:-2] + '.o'
    lines.append('ppu-lv2-gcc %%F%% -c %s -o %s || goto :fail' % (f.replace('/', '\\'), o))
lines += ['ppu-lv2-gcc -O2 -std=gnu99 -Wall -Werror -Ilibopus/include -I. -c tee_opus.c -o obj\\tee_opus.o || goto :fail',
          'if exist lib\\libtee_opus.a del lib\\libtee_opus.a',
          'ppu-lv2-ar rcs lib\\libtee_opus.a obj\\*.o || goto :fail',
          'rmdir /s /q obj',
          'echo lib\\libtee_opus.a built',
          'exit /b 0',
          ':fail',
          'echo BUILD FAILED',
          'exit /b 1', '']
open(os.path.join(p, 'build_cell.bat'), 'w', newline='\r\n').write('\n'.join(lines))
PY
cat > "$B/tee_opus.NOTICE" <<'TXT'
TEE Opus building block

libopus/ holds the decoder part of libopus 1.5.2 (https://opus-codec.org), unchanged: Copyright 2001-2023 Xiph.Org,
Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de
Castro Lopo, Mozilla, Amazon - under the three-clause BSD licence in libopus/COPYING, which also names the patent
licences that come with Opus. A program that ships the library built from it has to reproduce that copyright
notice, the conditions and the disclaimer in its documentation or other materials.

tee_opus.h and tee_opus.c are the TEE VP9 project's own. They have no licence file of their own yet.
TXT
# the checksum of everything the library is built from; a library kept from before must have been built from it
( cd "$B" && find . -type f ! -path './lib/*' | sort | xargs shasum -a 256 | shasum -a 256 | cut -c1-64 ) > "$KEEP/now.sha256"
if [ -f "$KEEP/lib/libtee_opus.a" ] && [ -f "$KEEP/lib/built-from.sha256" ] && cmp -s "$KEEP/now.sha256" "$KEEP/lib/built-from.sha256"; then
  cp -R "$KEEP/lib" "$B/"
  echo "lib/libtee_opus.a kept (built from these sources)"
else
  echo "no lib/libtee_opus.a for these sources yet: build it on the build machine (build_cell.bat) and copy it into $B/lib,"
  echo "with the line below as $B/lib/built-from.sha256"
fi
cat "$KEEP/now.sha256"
rm -rf "$KEEP"
if LC_ALL=C grep -r -l -e '/Users/' -e '/private/' "$B" --include='*.c' --include='*.h' --include='*.bat' --include='*.txt'; then echo "ERROR: a path of this machine"; exit 1; fi
find "$B" -type f | wc -l | tr -d ' '; du -sh "$B" | cut -f1
