#!/bin/bash
# Copies the TEE Decoder building block into an app, or brings it up to date there:
#   ./install.sh <the app's folder for it>        e.g. ./install.sh $HOME/Desktop/CLAUDE-CODE/<APP>/ps3/source
# Copies baustein/source/tee_decoder -> <target>/tee_decoder (only that folder is replaced). It does not touch the
# app's Makefile or code - TEE-DECODER-INTEGRATION.md (in the project folder) says what to change there.
# The folder is made by tools/make_baustein.sh from the project's sources; never edit the copy in an app.
set -euo pipefail

B="$(cd "$(dirname "$0")" && pwd)"
if [ $# -lt 1 ]; then
	echo "usage: ./install.sh <the app's source folder, where tee_decoder/ goes>" >&2
	exit 1
fi
Z="$1"
[ -d "$Z" ] || { echo "No folder $Z" >&2; exit 1; }
Z="$(cd "$Z" && pwd)"
[ -f "$B/source/tee_decoder/tee_decoder.h" ] || { echo "No building block in $B/source/tee_decoder - run tools/make_baustein.sh" >&2; exit 1; }
case "$Z" in "$B"*) echo "That is the building block itself" >&2; exit 1 ;; esac
case "$Z" in *" "*) echo "Note: the path has spaces - PSL1GHT makefiles cannot cope with that (the Cell SDK can): $Z" >&2 ;; esac

rsync -a --delete "$B/source/tee_decoder/" "$Z/tee_decoder/"
V=$(sed -n 's/^#define TEE_DECODER_VERSION *"\(.*\)"/\1/p' "$B/source/tee_decoder/tee_decoder.h")
echo "TEE Decoder $V -> $Z/tee_decoder ($(ls "$Z/tee_decoder" | wc -l | tr -d ' ') files)"
echo "  PSL1GHT app:   compile every .c there but td_plat_cell.c"
echo "  Cell SDK app:  compile every .c there but td_plat_ps3.c"
