#!/bin/bash
# ps3_build.sh - gate G2 of leaf 1.5: the PS3 build (player/ps3/Makefile) makes the player's EBOOT.BIN and its
# packages TEEM00001 from the sources there are - every part's folder as it is now, the building blocks, the third
# party's PPU libraries, the RSX programs - with the parts still missing filled by the test's weak stand-ins
# (stubs/stubs_weak.c: a real definition replaces its stand-in; the ones still needed are listed), without a warning.
# Into player/ps3/build/g2 (ignored by git), never into the player's own build folder.
# Checks:
#   - make succeeds, its whole output has no "warning" (-Wall -Werror besides);
#   - the products: the ELF, the CEX and fake SELF, pkg/USRDIR/EBOOT.BIN an NPDRM SELF ("SCE\0", its NPD header with
#     the content id UP0001-TEEM00001_00-0000000000000000), PARAM.SFO with TITLE "TEE Media Player PS3 V0.0.2", TITLE_ID
#     TEEM00001, APP_VER 00.02, CATEGORY HG, BOOTABLE 1, ICON0.PNG 320 x 176 and PIC1.PNG 1920 x 1080 (assets/gen's when
#     there), USRDIR/OFL.txt equal to player/assets/fonts/OFL.txt (the fonts' licence goes with every copy), the
#     packages tee-media-player.pkg (debug, revision 0000) and .gnpdrm.pkg (finalized, 8000) with the content id in
#     their headers and as many items as the staged folder has files and folders;
#   - planted faults it must catch: a source with a warning makes the build fail; PARAM.SFO files with another title id
#     or another APP_VER are refused by the SFO check.
# Verdict: "PS3 PKG OK" (exit 0), else "PS3 PKG FAILED: <why>" (exit 1).

if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
P="$ROOT/player"
BUILD=build/g2
OUT="$P/ps3/$BUILD"
STUBS="$P/tests/plat/stubs/stubs_weak.c"
WORK=$(mktemp -d "${TMPDIR:-/tmp}/ps3_build.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
NM="$HOME/ps3dev/ppu/bin/ppu-nm"
SFO="$HOME/ps3dev/bin/sfo"
CID="UP0001-TEEM00001_00-0000000000000000"

fail() { echo "PS3 PKG FAILED: $*"; exit 1; }

check_sfo() {     # check_sfo FILE: prints what is wrong, returns 1
  local l
  l=$("$SFO" --list "$1" 2> /dev/null) || { echo "sfo cannot read it"; return 1; }
  for kv in "'TITLE': 'TEE Media Player PS3 V0.0.2'" "'TITLE_ID': 'TEEM00001'" "'APP_VER': '00.02'" "'CATEGORY': 'HG'" "'BOOTABLE': 1"; do
    case "$l" in *"$kv"*) ;; *) echo "PARAM.SFO lacks $kv"; return 1 ;; esac
  done
  return 0
}

png_size() {      # png_size FILE: "W H" of a PNG, nothing if it is not one
  python3 -I -c '
import struct, sys
d = open(sys.argv[1], "rb").read(32)
if d[:8] == b"\x89PNG\r\n\x1a\n" and d[12:16] == b"IHDR":
    print(*struct.unpack(">II", d[16:24]))' "$1" 2> /dev/null
}

# ---- the build ------------------------------------------------------------------------------------------------------
echo "sources: $(make -s -C "$P/ps3" BUILD=$BUILD EXTRA_SRCS="$STUBS" sources | wc -l | tr -d ' ') files (make -C player/ps3 sources)"
make -s -C "$P/ps3" BUILD=$BUILD clean > /dev/null 2>&1
if ! make -k -C "$P/ps3" -j8 BUILD=$BUILD EXTRA_SRCS="$STUBS" pkg > "$WORK/build.txt" 2>&1; then
  grep -E 'error|Error' "$WORK/build.txt" | head -20
  files=$(grep -oE '^/[^:]+\.(c|h|fpasm|vpasm):[0-9]+' "$WORK/build.txt" | cut -d: -f1 | sort -u | sed "s#^$ROOT/##" | tr '\n' ' ')
  fail "the build failed${files:+ in: $files}"
fi
if grep -qi 'warning' "$WORK/build.txt"; then
  grep -i 'warning' "$WORK/build.txt" | head -10
  fail "the build printed warnings"
fi
echo "build: $(grep -c '' "$WORK/build.txt") lines of make output, no warning"

# ---- the products ---------------------------------------------------------------------------------------------------
E="$OUT/pkg/USRDIR/EBOOT.BIN"
for f in "$OUT/tee-media-player.elf" "$OUT/tee-media-player.self" "$OUT/tee-media-player.fake.self" "$E" \
         "$OUT/pkg/PARAM.SFO" "$OUT/pkg/ICON0.PNG" "$OUT/pkg/PIC1.PNG" "$OUT/pkg/USRDIR/OFL.txt" \
         "$OUT/tee-media-player.pkg" "$OUT/tee-media-player.gnpdrm.pkg"; do
  [ -s "$f" ] || fail "${f#$P/} is missing"
done
check_ofl() {     # check_ofl STAGED-FOLDER: the fonts' licence in its USRDIR
  cmp -s "$1/USRDIR/OFL.txt" "$P/assets/fonts/OFL.txt" || { echo "USRDIR/OFL.txt is not player/assets/fonts/OFL.txt"; return 1; }
}
why=$(check_ofl "$OUT/pkg") || fail "$why"
items=$(find "$OUT/pkg" -mindepth 1 | wc -l | tr -d ' ')
python3 -I -c '
import sys
d = open(sys.argv[1], "rb").read()
cid = sys.argv[2].encode()
assert d[:4] == b"SCE\0", "no SCE header"
i = d.find(b"NPD\0")
assert i > 0, "no NPD header"
assert d[i + 16:i + 16 + len(cid)] == cid, "the NPD header has another content id"
' "$E" "$CID" 2> "$WORK/eboot.txt" || fail "EBOOT.BIN is not the NPDRM SELF of $CID ($(tail -1 "$WORK/eboot.txt"))"
why=$(check_sfo "$OUT/pkg/PARAM.SFO") || fail "$why"
[ "$(png_size "$OUT/pkg/ICON0.PNG")" = "320 176" ] || fail "ICON0.PNG is not a PNG of 320 x 176 ($(png_size "$OUT/pkg/ICON0.PNG"))"
[ "$(png_size "$OUT/pkg/PIC1.PNG")" = "1920 1080" ] || fail "PIC1.PNG is not a PNG of 1920 x 1080 ($(png_size "$OUT/pkg/PIC1.PNG"))"
for k in "tee-media-player.pkg 0000" "tee-media-player.gnpdrm.pkg 8000"; do
  set -- $k
  python3 -I -c '
import struct, sys
d = open(sys.argv[1], "rb").read(0x60)
assert d[:4] == b"\x7fPKG", "no PKG magic"
assert d[4:6].hex() == sys.argv[2], "revision %s" % d[4:6].hex()
assert d[0x30:0x30 + 36] == sys.argv[3].encode(), "content id %r" % d[0x30:0x30 + 36]
n = struct.unpack(">I", d[0x14:0x18])[0]
assert n == int(sys.argv[4]), "%d items, the staged folder has %s" % (n, sys.argv[4])
' "$OUT/$1" "$2" "$CID" "$items" 2> "$WORK/pkg.txt" || fail "$1: $(tail -1 "$WORK/pkg.txt")"
done
icon_from=player/ps3/pkg
[ -f "$P/assets/gen/ICON0.PNG" ] && cmp -s "$P/assets/gen/ICON0.PNG" "$OUT/pkg/ICON0.PNG" && icon_from=player/assets/gen
echo "products: EBOOT.BIN $(wc -c < "$E" | tr -d ' ') bytes (NPDRM, $CID), PARAM.SFO ok, ICON0 / PIC1 from $icon_from, USRDIR/OFL.txt, packages of $items items, $(wc -c < "$OUT/tee-media-player.pkg" | tr -d ' ') bytes"

# ---- the stand-ins still needed ---------------------------------------------------------------------------------------
SO="$OUT/obj/player/tests/plat/stubs/stubs_weak.o"
[ -s "$SO" ] || fail "no $SO"
"$NM" --defined-only "$SO" | awk '$2 == "W" || $2 == "V" { print $3 }' | sed 's/^\.//' | sort -u > "$WORK/weak.txt"
[ -s "$WORK/weak.txt" ] || fail "the stand-ins are not weak"
find "$OUT/obj" -name '*.o' ! -path "$SO" -print0 | xargs -0 "$NM" --defined-only 2> /dev/null |
  awk 'NF == 3 && $2 ~ /^[TDRBGS]$/ { print $3 }' | sed 's/^\.//' | sort -u > "$WORK/strong.txt"
needed=$(comm -23 "$WORK/weak.txt" "$WORK/strong.txt" | tr '\n' ' ')
replaced=$(comm -12 "$WORK/weak.txt" "$WORK/strong.txt" | wc -l | tr -d ' ')
echo "stand-ins: $replaced replaced by the parts, still needed: ${needed:-none}"

# ---- planted faults ----------------------------------------------------------------------------------------------------
printf '/* planted fault of ps3_build.sh */\nint planted_fault(void)\n{\n\tint unused;\n\treturn 0;\n}\n' > "$WORK/planted_warning.c"
if make -C "$P/ps3" -j8 BUILD=$BUILD EXTRA_SRCS="$STUBS $WORK/planted_warning.c" elf > "$WORK/planted.txt" 2>&1; then
  fail "a source with a warning (an unused variable) did not stop the build"
fi
grep -q 'unused variable' "$WORK/planted.txt" || fail "the planted warning's build failed for another reason: $(grep -m1 -i error "$WORK/planted.txt")"
echo "planted fault caught: a source with a warning stops the build"
"$SFO" --title "TEE Media Player PS3 V0.0.2" --appid "TEEM00002" -f "$P/ps3/pkg/sfo.xml" "$WORK/bad1.sfo" > /dev/null 2>&1
# bad2: APP_VER 99.99 (the value on the line after APP_VER, whatever the version is)
awk 'f { sub(/[0-9][0-9]\.[0-9][0-9]/, "99.99"); f = 0 } /name="APP_VER"/ { f = 1 } { print }' "$P/ps3/pkg/sfo.xml" > "$WORK/bad2.xml"
cmp -s "$P/ps3/pkg/sfo.xml" "$WORK/bad2.xml" && fail "the planted bad2.xml is the same as sfo.xml (APP_VER not found)"
"$SFO" --title "TEE Media Player PS3 V0.0.2" --appid "TEEM00001" -f "$WORK/bad2.xml" "$WORK/bad2.sfo" > /dev/null 2>&1
for b in bad1 bad2; do
  [ -s "$WORK/$b.sfo" ] || fail "the planted PARAM.SFO $b was not made"
  if why=$(check_sfo "$WORK/$b.sfo"); then fail "the SFO check took the planted $b"; fi
  echo "planted fault caught: $b.sfo ($why)"
done
mkdir -p "$WORK/staged/USRDIR"
printf 'not the licence\n' > "$WORK/staged/USRDIR/OFL.txt"
if why=$(check_ofl "$WORK/staged"); then fail "the OFL check took a wrong licence file"; fi
echo "planted fault caught: a wrong USRDIR/OFL.txt ($why)"
echo "PS3 PKG OK"
