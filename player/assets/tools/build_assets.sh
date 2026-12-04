#!/bin/sh
# build_assets.sh - TEE Media Player PS3: makes every asset the player compiles in, with the Mac tools of
# player/assets/tools, into player/assets/gen:
#   mp_font_regular.c mp_font_light.c mp_font_bold.c mp_font_mono.c mp_fonts.c   (mkfont: SDF font atlases)
#   mp_icons.c mp_icons_more.h                                                    (mkicons: SDF icon atlas; the
#                                                                                  V0.0.2 icons beyond mp_assets.h)
#   mp_sounds.c wav/*.wav                                                         (mksounds.py: UI sounds; a sound
#                                                                                  mp_assets.h does not name yet: WAV)
#   ICON0.PNG PIC1.PNG                                                            (mkimages: the pkg's XMB images)
#   preview.png                                                                   (mkpreview: the review sheet)
#
#   sh player/assets/tools/build_assets.sh           build, then install into player/assets/gen
#   sh player/assets/tools/build_assets.sh --twice   build twice in separate folders, compare every byte of the two,
#                                                     install the first; prints ASSETS OK when all matched
#
# Needs: clang, Homebrew's FreeType (/opt/homebrew), zlib, python3 (standard library only). The outputs are the same
# bytes on every run (no time stamps, no absolute paths, fixed seeds).
set -eu

TOOLS=$(cd "$(dirname "$0")" && pwd)
ASSETS=$(dirname "$TOOLS")
CORE=$(cd "$ASSETS/../src/core" && pwd)
GEN=$ASSETS/gen
FONTS=$ASSETS/fonts

TWICE=0
case "${1:-}" in
	--twice) TWICE=1 ;;
	"") ;;
	*) echo "usage: build_assets.sh [--twice]" >&2; exit 2 ;;
esac

CC=${CC:-clang}
BREW=${HOMEBREW_PREFIX:-/opt/homebrew}
CFLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror"
FT_CFLAGS="-I$BREW/include/freetype2"
FT_LIBS="-L$BREW/lib -lfreetype"

WORK=$(mktemp -d "${TMPDIR:-/tmp}/tee-assets.XXXXXX")
trap 'rm -rf "$WORK"' EXIT INT TERM
BIN=$WORK/bin
mkdir -p "$BIN"

# ---- the tools ----
$CC $CFLAGS $FT_CFLAGS -o "$BIN/mkfont" "$TOOLS/mkfont.c" "$TOOLS/common.c" $FT_LIBS -lz
$CC $CFLAGS -I"$CORE" -o "$BIN/mkicons" "$TOOLS/mkicons.c" "$TOOLS/common.c" -lz
$CC $CFLAGS $FT_CFLAGS -o "$BIN/mkimages" "$TOOLS/mkimages.c" "$TOOLS/common.c" $FT_LIBS -lz
$CC $CFLAGS -c -o "$BIN/common.o" "$TOOLS/common.c"

# runs the jobs given as arguments in the background and fails if any of them failed
run_all() {
	pids=""
	for job in "$@"; do
		sh -c "$job" &
		pids="$pids $!"
	done
	status=0
	for p in $pids; do
		wait "$p" || status=1
	done
	return $status
}

# build <folder>: every asset into the folder (the layout of gen)
build() {
	out=$1
	mkdir -p "$out/wav" "$out/obj"
	run_all \
		"'$BIN/mkfont' '$FONTS/Lato-Regular.ttf' regular 'Lato Regular' 48 8 0 0 '$out/mp_font_regular.c'" \
		"'$BIN/mkfont' '$FONTS/Lato-Light.ttf' light 'Lato Light' 56 8 0 0 '$out/mp_font_light.c'" \
		"'$BIN/mkfont' '$FONTS/Lato-Regular.ttf' bold 'Lato Regular (emboldened)' 48 8 22 16 '$out/mp_font_bold.c'" \
		"'$BIN/mkfont' '$FONTS/SourceCodePro-Regular.ttf' mono 'Source Code Pro Regular' 48 8 0 0 '$out/mp_font_mono.c'" \
		"'$BIN/mkfont' --table '$out/mp_fonts.c'" \
		"'$BIN/mkicons' '$out/mp_icons.c' '$out/mp_icons_more.h'" \
		"python3 -I '$TOOLS/mksounds.py' '$out/mp_sounds.c' '$out/wav'" \
		"'$BIN/mkimages' '$FONTS' '$out'"
	# the preview sheet, drawn from this build's own data (compiled through mp_font.h / mp_assets.h and this build's
	# mp_icons_more.h)
	$CC $CFLAGS -I"$CORE" -I"$out" -c -o "$out/obj/mkpreview.o" "$TOOLS/mkpreview.c"
	objs=""
	pids=""
	for c in mp_font_regular mp_font_light mp_font_bold mp_font_mono mp_fonts mp_icons mp_sounds; do
		$CC -std=gnu99 -O0 -Wall -Wextra -Werror -I"$CORE" -I"$out" -c -o "$out/obj/$c.o" "$out/$c.c" &
		pids="$pids $!"
		objs="$objs $out/obj/$c.o"
	done
	for p in $pids; do
		wait "$p" || { echo "build_assets: a generated file does not compile" >&2; exit 1; }
	done
	# shellcheck disable=SC2086
	$CC -o "$out/obj/mkpreview" "$out/obj/mkpreview.o" "$BIN/common.o" $objs -lz
	"$out/obj/mkpreview" "$out/ICON0.PNG" "$out/PIC1.PNG" "$out/preview.png"
	rm -rf "$out/obj"
}

FILES="mp_font_regular.c mp_font_light.c mp_font_bold.c mp_font_mono.c mp_fonts.c mp_icons.c mp_icons_more.h mp_sounds.c
ICON0.PNG PIC1.PNG preview.png wav/move.wav wav/select.wav wav/back.wav wav/error.wav wav/play.wav wav/toggle.wav
wav/startup.wav wav/notify.wav"

build "$WORK/a"
if [ $TWICE = 1 ]; then
	build "$WORK/b"
	# the two builds must hold the same files, byte for byte
	(cd "$WORK/a" && find . -type f | LC_ALL=C sort) > "$WORK/list_a"
	(cd "$WORK/b" && find . -type f | LC_ALL=C sort) > "$WORK/list_b"
	if ! cmp -s "$WORK/list_a" "$WORK/list_b"; then
		echo "build_assets: the two builds made different files" >&2
		diff "$WORK/list_a" "$WORK/list_b" >&2 || true
		exit 1
	fi
	n=0
	while read -r f; do
		if ! cmp -s "$WORK/a/$f" "$WORK/b/$f"; then
			echo "build_assets: $f differs between the two builds" >&2
			exit 1
		fi
		n=$((n + 1))
	done < "$WORK/list_a"
	echo "build_assets: two builds, $n files, every byte the same"
fi
for f in $FILES; do
	[ -f "$WORK/a/$f" ] || { echo "build_assets: $f was not made" >&2; exit 1; }
done

# install: a file that is already the same is left alone, a changed one replaced in one step (rename), so that a
# check reading gen/ at the same time never sees a half-written file
mkdir -p "$GEN/wav"
changed=0
for f in $FILES; do
	if ! cmp -s "$WORK/a/$f" "$GEN/$f"; then
		cp "$WORK/a/$f" "$GEN/$f.new.$$"
		mv -f "$GEN/$f.new.$$" "$GEN/$f"
		changed=$((changed + 1))
	fi
done
total=0
for f in mp_font_regular.c mp_font_light.c mp_font_bold.c mp_font_mono.c mp_fonts.c mp_icons.c mp_icons_more.h mp_sounds.c; do
	total=$((total + $(wc -c < "$GEN/$f")))
done
echo "build_assets: player/assets/gen up to date ($changed files changed; $total bytes of C source)"
if [ $TWICE = 1 ]; then
	echo "ASSETS OK"
fi
