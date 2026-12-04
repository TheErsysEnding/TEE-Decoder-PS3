#!/bin/sh
# build_all.sh - G4 of leaf 1.7: the whole app builds for the PS3 (player/ps3/Makefile: EBOOT.BIN and the packages)
# and as the Mac simulator (player/mac/Makefile: mp_sim) without a warning - every part's folder as it is, the UI
# (src/ui, src/app) among them. Into player/tests/ui/build/app-ps3 and app-mac (never the player's own build folders).
# While player/src/playback has no mp_player_open yet (leaf 1.6), the UI's test double fake_player.c stands in for it
# (EXTRA_SRCS) - said in the output; once the engine is there it builds without the double. V0.0.2 (leaf 2.4): the same
# for the media library - fake_library.c while player/src/library has no mp_library_start (leaf 2.1). Leaf 2.7: the
# picture viewer and the thumbnails (src/ui/scr_viewer.c, ui_pics.c) and the picture module (src/image) in both.
# Checks: both builds succeed and print no "warning"; the products are there (the ELF, EBOOT.BIN an NPDRM SELF, the
# pkg; mp_sim); the UI's sources are in both builds' lists; a planted fault (a source with a warning) makes each build
# fail - so a warning cannot pass unseen.
# Verdict: "UI BUILD OK" (exit 0), else "UI BUILD FAILED: <why>".
set -u
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
P="$ROOT/player"
B="$P/tests/ui/build"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ui_build.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
fail() { echo "UI BUILD FAILED: $*"; exit 1; }

EXTRA=""
NOTE="the playback engine of src/playback"
if ! grep -qs 'mp_player_open' "$P"/src/playback/*.c; then
  EXTRA="$P/tests/ui/fake_player.c"
  NOTE="the UI's test double for mp_player.h (src/playback has no engine yet)"
fi
if grep -qs '^int mp_library_start' "$P"/src/library/*.c; then
  NOTE="$NOTE and the media library of src/library"
else
  EXTRA="${EXTRA:+$EXTRA }$P/tests/ui/fake_library.c"
  NOTE="$NOTE and the UI's test double for mp_library.h (src/library has no library yet)"
fi

# ---- the UI is in both builds ------------------------------------------------------------------------------------------
for m in ps3 mac; do
  make -s -C "$P/$m" EXTRA_SRCS="$EXTRA" sources > "$WORK/src-$m.txt" 2>&1 || fail "make -C player/$m sources failed"
  for f in player/src/app/app_main.c player/src/ui/ui_nav.c player/src/ui/scr_home.c player/src/ui/scr_player.c \
           player/src/ui/scr_gallery.c player/src/ui/scr_music.c player/src/ui/ui_lib.c player/src/ui/ui_music.c \
           player/src/ui/scr_viewer.c player/src/ui/ui_pics.c player/src/image/image.c player/src/image/img_thumb.c; do
    grep -qx "$f" "$WORK/src-$m.txt" || fail "$f is not in player/$m's build"
  done
done
echo "sources: PS3 $(grep -c '' "$WORK/src-ps3.txt"), Mac $(grep -c '' "$WORK/src-mac.txt") (UI: $(grep -c 'player/src/ui/\|player/src/app/' "$WORK/src-mac.txt") files); with $NOTE"

# ---- the PS3 ---------------------------------------------------------------------------------------------------------------
make -s -C "$P/ps3" BUILD=../tests/ui/build/app-ps3 clean > /dev/null 2>&1
if ! make -C "$P/ps3" -j8 BUILD=../tests/ui/build/app-ps3 EXTRA_SRCS="$EXTRA" pkg > "$WORK/ps3.txt" 2>&1; then
  grep -E 'error|Error' "$WORK/ps3.txt" | head -20
  fail "the PS3 build failed"
fi
if grep -qi 'warning' "$WORK/ps3.txt"; then grep -i 'warning' "$WORK/ps3.txt" | head; fail "the PS3 build printed warnings"; fi
O="$B/app-ps3"
for f in tee-media-player.elf tee-media-player.self tee-media-player.pkg tee-media-player.gnpdrm.pkg pkg/USRDIR/EBOOT.BIN pkg/PARAM.SFO; do
  [ -s "$O/$f" ] || fail "the PS3 build made no $f"
done
python3 -I -c 'import sys; d=open(sys.argv[1],"rb").read(4); sys.exit(0 if d==b"SCE\0" else 1)' "$O/pkg/USRDIR/EBOOT.BIN" || \
  fail "EBOOT.BIN is not a SELF"
"$HOME/ps3dev/ppu/bin/ppu-nm" "$O/tee-media-player.elf" 2> /dev/null | grep -q ' T \.\{0,1\}mp_main$' || fail "the PS3 ELF has no mp_main"
echo "PS3: $(grep -c '' "$WORK/ps3.txt") lines of make output, no warning; EBOOT.BIN $(wc -c < "$O/pkg/USRDIR/EBOOT.BIN" | tr -d ' ') bytes, $(basename "$O/tee-media-player.pkg") $(wc -c < "$O/tee-media-player.pkg" | tr -d ' ') bytes"

# ---- the Mac simulator ------------------------------------------------------------------------------------------------------
make -s -C "$P/mac" BUILD=../tests/ui/build/app-mac clean > /dev/null 2>&1
if ! make -C "$P/mac" -j8 BUILD=../tests/ui/build/app-mac EXTRA_SRCS="$EXTRA" > "$WORK/mac.txt" 2>&1; then
  grep -E 'error|Error' "$WORK/mac.txt" | head -20
  fail "the simulator build failed"
fi
if grep -qi 'warning' "$WORK/mac.txt"; then grep -i 'warning' "$WORK/mac.txt" | head; fail "the simulator build printed warnings"; fi
[ -x "$B/app-mac/mp_sim" ] || fail "the simulator build made no mp_sim"
nm "$B/app-mac/mp_sim" | grep -q ' T _mp_main$' || fail "mp_sim has no mp_main"
echo "Mac: $(grep -c '' "$WORK/mac.txt") lines of make output, no warning; mp_sim $(wc -c < "$B/app-mac/mp_sim" | tr -d ' ') bytes"

# ---- planted faults: a warning must break each build --------------------------------------------------------------------------
printf '/* planted fault of build_all.sh */\nint ui_planted_fault(void)\n{\n\tint unused;\n\treturn 0;\n}\n' > "$WORK/planted.c"
caught=0
if make -C "$P/mac" -j8 BUILD=../tests/ui/build/app-mac EXTRA_SRCS="$EXTRA $WORK/planted.c" > "$WORK/p-mac.txt" 2>&1; then
  fail "planted fault: the simulator built with a warning in a source"
fi
grep -q 'unused' "$WORK/p-mac.txt" && caught=$((caught + 1))
if make -C "$P/ps3" -j8 BUILD=../tests/ui/build/app-ps3 EXTRA_SRCS="$EXTRA $WORK/planted.c" elf > "$WORK/p-ps3.txt" 2>&1; then
  fail "planted fault: the PS3 build succeeded with a warning in a source"
fi
grep -q 'unused' "$WORK/p-ps3.txt" && caught=$((caught + 1))
[ $caught -eq 2 ] || fail "a planted fault failed the build for another reason"
rm -f "$B"/app-mac/obj/extra/planted.* "$B"/app-ps3/obj/extra/planted.*
echo "UI BUILD OK (the PS3 app and the simulator without a warning; with $NOTE; 2 planted faults caught)"
