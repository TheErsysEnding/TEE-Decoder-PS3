#!/usr/bin/env bash
# opus_files.sh <opus-1.5.2 folder> : the libopus source files the decoder is built from, one line - libopus's own
# lists (celt_sources.mk, silk_sources.mk) without the x86 / ARM files, and of src/ what a mono / stereo decoder needs.
set -euo pipefail
O="$1"
list() { sed -n "/^$2 *=/,/^\$/p" "$O/$1" | grep -o '[a-z_/0-9A-Z]*\.c' | grep -v -e '/x86/' -e '/arm/' -e '/mips/' -e '/tests/'; }
for f in $(list celt_sources.mk CELT_SOURCES) $(list silk_sources.mk SILK_SOURCES) src/opus.c src/opus_decoder.c src/extensions.c; do
	printf '%s ' "$O/$f"
done
echo
