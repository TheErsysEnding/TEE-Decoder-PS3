#!/bin/bash
# ps3_build.sh - G2: the renderer's PS3 side builds and its RSX programs are what they should be.
#   1. the RSX programs of player/ps3/shaders assemble (cgcomp -a, as the player's build does it) and read back right:
#      out/rsxsim decodes every .fpo / .vpo, compares it instruction by instruction with its source and runs every
#      fragment program on 200000 random inputs against src/render/rshade.h (the Mac backend's arithmetic), the vertex
#      program on 10000 vertices;
#   2. negative control: programs with a planted fault (an instruction cgcomp silently drops, a changed constant, two
#      input registers in one instruction, a wrong write mask) must each fail that check;
#   3. the PS3 test program (render_rsx.c, the portable renderer, the scenes) builds with ~/ps3dev's ppu-gcc 13 and
#      -Wall -Werror without a warning: out/ps3/render-test.self (RPCS3) and out/ps3/EBOOT.BIN (the console).
# Prints "RENDER PS3 BUILD OK" last when all of that holds, else "RENDER PS3 BUILD FAILED: why" (exit 1).

# (the gate runs it as "sh ps3_build.sh": go on under bash, once)
if [ -z "${MP_RENDER_BASH:-}" ]; then export MP_RENDER_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_RENDER_BASH
set -uo pipefail
cd "$(dirname "$0")" || exit 1
T=$(pwd)
SRC_SHADERS="$T/../../ps3/shaders"
fail() { echo "RENDER PS3 BUILD FAILED: $*"; exit 1; }
case "$T" in *' '*) fail "the path must not contain spaces (PSL1GHT's make rules): $T" ;; esac

PS3DEV="$HOME/ps3dev"
CGCOMP="$PS3DEV/bin/cgcomp"
PPUGCC="$PS3DEV/ppu/bin/ppu-gcc"
[ -x "$CGCOMP" ] || fail "no $CGCOMP"
[ -x "$PPUGCC" ] || fail "no $PPUGCC"
v=$("$PPUGCC" -dumpversion)
case "$v" in 13.*) ;; *) fail "ppu-gcc $v, expected GCC 13 (~/ps3dev)" ;; esac
echo "ppu-gcc $v, cgcomp $CGCOMP"

# the Mac tools: the tests' fonts (FreeType) and the program checker
mkdir -p "$T/out/ps3"
make -s -C "$T" fonts out/rsxsim > "$T/out/ps3/tools.txt" 2>&1 || { cat "$T/out/ps3/tools.txt"; fail "the Mac tools did not build"; }

# 1. the programs
SHD="$T/out/ps3/shaders"
make -s -C "$T/ps3" shaders || fail "a program did not assemble"
echo "programs: $(cd "$SHD" && ls *.fpo *.vpo | tr '\n' ' ')"
"$T/out/rsxsim" "$SHD" "$SRC_SHADERS" > "$T/out/ps3/rsxsim.txt" 2>&1
cat "$T/out/ps3/rsxsim.txt"
tail -1 "$T/out/ps3/rsxsim.txt" | grep -qx "RSXSIM OK" || fail "the programs do not read back as written / as rshade.h"

# 2. negative control: planted faults must be caught (a copy of the programs in out/ps3/negative)
NEG="$T/out/ps3/negative"
mkdir -p "$NEG/src" "$NEG/bin"
cp -f "$SRC_SHADERS"/*.fpasm "$SRC_SHADERS"/*.vpasm "$NEG/src/" || fail "no copy of the programs"
cp -f "$SHD"/*.fpo "$SHD"/*.vpo "$NEG/bin/" || fail "no copy of the assembled programs"
planted() {   # name sed-expression: the fault in shape.fpasm must make rsxsim fail
  cp -f "$SRC_SHADERS/shape.fpasm" "$NEG/src/shape.fpasm"
  sed -i '' "$2" "$NEG/src/shape.fpasm"
  if cmp -s "$SRC_SHADERS/shape.fpasm" "$NEG/src/shape.fpasm"; then fail "planted fault '$1' changed nothing"; fi
  : > "$NEG/bin/shape.fpo"
  "$CGCOMP" -a -f "$NEG/src/shape.fpasm" "$NEG/bin/shape.fpo" > /dev/null 2>&1
  if "$T/out/rsxsim" "$NEG/bin" "$NEG/src" > "$NEG/$1.txt" 2>&1; then
    fail "planted fault '$1' was not caught by rsxsim"
  fi
  echo "planted fault caught: $1: $(grep -m1 -v ': [0-9]* random\|instructions as the source' "$NEG/$1.txt" | sed 's/^ *//' | cut -c1-110)"
}
# SUBR: cgcomp parses it, assembles nothing for it and reports success
planted subr-dropped 's/^ADDR R4.y, -R2.w, -R4.w;/SUBR R4.y, -R2.w, R4.w;/'
planted const-0.45 's/^#const c\[1\] = 0.5 0 0 0/#const c[1] = 0.45 0 0 0/'
planted two-inputs 's/^ADDR R2, f\[TEX4\], -R4;/ADDR R2, f[TEX4], -f[TEX3];/'
planted mask-x 's/^MAXR R3.xy, R2, c\[0\].x;/MAXR R3.x, R2, c[0].x;/'
cp -f "$SRC_SHADERS/shape.fpasm" "$NEG/src/shape.fpasm"

# 3. the test program
make -C "$T/ps3" -j8 > "$T/out/ps3/build.txt" 2>&1 || { tail -40 "$T/out/ps3/build.txt"; fail "the PS3 test program did not build"; }
if grep -Ei 'warning|error' "$T/out/ps3/build.txt"; then fail "the build printed warnings"; fi
for f in render-test.elf render-test.self render-test.fake.self EBOOT.BIN; do
  [ -s "$T/out/ps3/$f" ] || fail "out/ps3/$f is missing"
done
echo "built: out/ps3/render-test.self ($(wc -c < "$T/out/ps3/render-test.self" | tr -d ' ') bytes), out/ps3/EBOOT.BIN"
echo "RENDER PS3 BUILD OK"
