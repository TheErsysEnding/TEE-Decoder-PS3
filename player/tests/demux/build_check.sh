#!/bin/sh
# build_check.sh - leaf 1.3 G6 and leaf 2.2 G6: every source of player/src/demux and player/src/audio/adec.c compiles
# without a warning on the Mac (clang -Wall -Wextra -Werror, at -O0 and -O2) and with PSL1GHT's ppu-gcc with the flags
# the app ships with (player/ps3/Makefile's CFLAGS as make expands them: -O2 -Wall -Werror -std=gnu99 -mcpu=cell
# -DMP_PLAT_PS3=1, MACHDEP and the include path) and with -Wextra on top; the demuxers use no system header beyond the
# C library and the player's own mp_*.h (ARCHITECTURE.md: portable code uses only mp_plat.h for the system); the Mac
# test program builds.
# No floating-point access the PPU stops on (an alignment interrupt on a floating-point load or store at an address
# that is not word-aligned): in ppu-gcc's listing (-S, the shipped flags) of every demuxer and of all of adec.c every
# floating-point load and store has an address that ppu_floats.mjs proves a multiple of 4.
# Negative controls: a file with an unused variable must fail both compilers' flags; the listing check must flag
# every function of ppu_controls/planted.c (floats / doubles straight off a byte buffer, int64 <-> double through
# memory, float stores through pointers the code does not show aligned), both of the G7 reviewer's
# ppu_controls/miss.c (an odd stack offset; r1 plus a variable index) and every bad_ function of ppu_controls/forms.s
# (hand-written assembly: every floating-point access form, misaligned in each way the check must see), and pass
# ppu_controls/helpers.c (planted.c's accesses through dmx_int.h's helpers) and forms.s's good_ functions.
# Prints DEMUX BUILD OK; exits 1 otherwise.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
P="$ROOT/player"
SRC="$P/src/demux"
CTL="$HERE/ppu_controls"
INC="-I$P/src/core -I$SRC"
PS3DEV=${PS3DEV:-$HOME/ps3dev}
PSL1GHT=${PSL1GHT:-$PS3DEV}
export PS3DEV PSL1GHT
PPU=${PPU_GCC:-$PS3DEV/ppu/bin/ppu-gcc}
ACFLAGS="-I$P/src/core -I$P/src/audio -I$P/third_party/tee_opus"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/demux_build.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
fail=0
n=0
acc_dmx=0

[ -x "$PPU" ] || { echo "ppu-gcc not found at $PPU"; exit 1; }
[ -d "$P/third_party/build/mac/include" ] && [ -d "$P/third_party/build/ppu/include" ] ||
  { echo "the libraries' headers are missing (player/third_party/build_libs.sh mac / ppu)"; exit 1; }

# the shipped flags: player/ps3/Makefile's CFLAGS as make expands them (EXTRA_CFLAGS, a test build's, left out)
printf 'print-cflags:\n\t@echo $(CFLAGS)\n' > "$TMP/print.mk"
SHIP=$(make -s -C "$P/ps3" -f Makefile -f "$TMP/print.mk" print-cflags EXTRA_CFLAGS= 2> "$TMP/err") || SHIP=
for want in -O2 -mcpu=cell -DMP_PLAT_PS3=1; do
  case " $SHIP " in
    *" $want "*) ;;
    *) echo "player/ps3/Makefile's CFLAGS not read (no $want): $SHIP"; head -5 "$TMP/err"; exit 1 ;;
  esac
done
echo "shipped flags: $(echo "$SHIP" | sed 's| -I[^ ]*||g') and the Makefile's include path"

# a compile with the shipped flags must print nothing (-Werror makes warnings errors; a note would show too)
ship_cc() {   # ship_cc OUT SRC [more flags]
  out=$1; src=$2; shift 2
  "$PPU" $SHIP "$@" "$src" -o "$out" > "$TMP/err" 2>&1 && [ ! -s "$TMP/err" ]
}
# the functions a listing check's output flags
flagged() { sed -n 's/^[^:]*: \([A-Za-z_][A-Za-z0-9_.$]*\): line [0-9]*: .*not provably a multiple of 4)$/\1/p' "$1" | sort -u; }

# negative control: the flags must turn a warning into a failure
printf 'int f(void) { int unused; return 0; }\n' > "$TMP/warn.c"
if clang -std=gnu99 -Wall -Wextra -Werror -c "$TMP/warn.c" -o "$TMP/w.o" 2>/dev/null; then
  echo "negative control: clang accepted a warning"; fail=1
fi
if "$PPU" $SHIP -c "$TMP/warn.c" -o "$TMP/w.o" 2>/dev/null; then
  echo "negative control: ppu-gcc with the shipped flags accepted a warning"; fail=1
fi

# negative controls of the listing check
# planted.c: every function flagged
want=$(grep -o '^[a-z][a-z0-9_ ]* planted_[a-z0-9_]*(' "$CTL/planted.c" | sed 's/.* \(planted_[a-z0-9_]*\)(/\1/' | sort -u)
if ! ship_cc "$TMP/planted.s" "$CTL/planted.c" -S; then
  echo "negative control: planted.c does not compile:"; head -5 "$TMP/err"; fail=1
else
  node "$HERE/ppu_floats.mjs" "$TMP/planted.s" > "$TMP/planted.txt"
  got=$(flagged "$TMP/planted.txt")
  if [ -z "$want" ] || [ "$got" != "$want" ]; then
    echo "negative control: the listing check did not flag every function of planted.c:"; cat "$TMP/planted.txt"; fail=1
  else
    echo "negative control: planted.c's $(echo "$want" | wc -l | tr -d ' ') functions flagged (loads and stores off pointers the code does not show aligned)"
  fi
fi
# miss.c (the G7 reviewer's): miss_stack and miss_stack_d flagged
if ! ship_cc "$TMP/miss.s" "$CTL/miss.c" -S; then
  echo "negative control: miss.c does not compile:"; head -5 "$TMP/err"; fail=1
else
  node "$HERE/ppu_floats.mjs" "$TMP/miss.s" > "$TMP/miss.txt"
  got=$(flagged "$TMP/miss.txt" | tr '\n' ' ')
  case " $got" in
    *" miss_stack miss_stack_d "*) echo "negative control: miss.c's miss_stack and miss_stack_d flagged" ;;
    *) echo "negative control: the listing check let the reviewer's miss.c pass:"; cat "$TMP/miss.txt"; fail=1 ;;
  esac
fi
# forms.s: real PPU assembly; exactly its bad_ functions flagged, and every access form among them
if ! "$PPU" -c "$CTL/forms.s" -o "$TMP/forms.o" > "$TMP/err" 2>&1; then
  echo "negative control: forms.s does not assemble:"; head -5 "$TMP/err"; fail=1
fi
node "$HERE/ppu_floats.mjs" "$CTL/forms.s" > "$TMP/forms.txt"
want=$(sed -n 's/^\.L\.\(bad_[a-z0-9_]*\):$/\1/p' "$CTL/forms.s" | sort -u)
good=$(sed -n 's/^\.L\.\(good_[a-z0-9_]*\):$/\1/p' "$CTL/forms.s" | wc -l | tr -d ' ')
got=$(flagged "$TMP/forms.txt")
missing=
for form in lfs lfsu lfsx lfsux lfd lfdu lfdx lfdux stfs stfsu stfsx stfsux stfd stfdu stfdx stfdux stfiwx; do
  grep -q ": line [0-9]*: $form " "$TMP/forms.txt" || missing="$missing $form"
done
if [ -z "$want" ] || [ "$got" != "$want" ] || [ -n "$missing" ] || [ "$good" -lt 1 ]; then
  echo "negative control: forms.s - the flagged functions are not exactly the bad_ ones${missing:+ (forms never flagged:$missing)}:"
  cat "$TMP/forms.txt"; fail=1
else
  echo "negative control: forms.s's $(echo "$want" | wc -l | tr -d ' ') bad_ functions flagged (all 17 access forms), its $good good_ ones not"
fi
# helpers.c: passes, with its accesses seen
if ! ship_cc "$TMP/helpers.s" "$CTL/helpers.c" -S $INC; then
  echo "negative control: helpers.c does not compile:"; head -5 "$TMP/err"; fail=1
else
  node "$HERE/ppu_floats.mjs" "$TMP/helpers.s" > "$TMP/helpers.txt"
  k=$(sed -n 's/^PPU FLOATS OK \([0-9]*\) accesses.*/\1/p' "$TMP/helpers.txt")
  if [ "${k:-0}" -lt 4 ]; then
    echo "negative control: the listing check refused the helpers (or saw fewer than 4 accesses):"; cat "$TMP/helpers.txt"; fail=1
  fi
fi

# the demuxers
for f in "$SRC"/*.c; do
  b=$(basename "$f" .c)
  n=$((n + 1))
  for opt in -O0 -O2; do
    if ! clang -std=gnu99 -Wall -Wextra -Werror $opt $INC -c "$f" -o "$TMP/$b.o" 2> "$TMP/err"; then
      echo "clang $opt $b.c:"; head -20 "$TMP/err"; fail=1
    fi
  done
  if ! ship_cc "$TMP/$b.ppu.o" "$f" -c -Wextra; then
    echo "ppu-gcc $b.c:"; head -20 "$TMP/err"; fail=1
  fi
  if ! ship_cc "$TMP/$b.s" "$f" -S; then
    echo "ppu-gcc -S $b.c:"; head -20 "$TMP/err"; fail=1
  elif ! node "$HERE/ppu_floats.mjs" "$TMP/$b.s" > "$TMP/$b.txt"; then
    echo "floating-point accesses in $b.c not provably word-aligned:"; sed "s|$TMP/||" "$TMP/$b.txt"; fail=1
  else
    acc_dmx=$((acc_dmx + $(sed -n 's/^PPU FLOATS OK \([0-9]*\) accesses.*/\1/p' "$TMP/$b.txt")))
  fi
done

# adec.c: the Mac (as tests/audio builds it) and the PPU (the shipped flags), and its whole listing
for opt in -O0 -O2; do
  if ! clang -std=gnu99 -Wall -Wextra -Werror $opt $ACFLAGS -I"$P/third_party/build/mac/include" -c "$P/src/audio/adec.c" \
       -o "$TMP/adec.o" 2> "$TMP/err"; then
    echo "clang $opt adec.c:"; head -20 "$TMP/err"; fail=1
  fi
done
if ! ship_cc "$TMP/adec.ppu.o" "$P/src/audio/adec.c" -c -Wextra; then
  echo "ppu-gcc adec.c:"; head -20 "$TMP/err"; fail=1
fi
if ! ship_cc "$TMP/adec.s" "$P/src/audio/adec.c" -S; then
  echo "ppu-gcc -S adec.c:"; head -20 "$TMP/err"; fail=1
elif ! node "$HERE/ppu_floats.mjs" "$TMP/adec.s" > "$TMP/adec.txt"; then
  echo "floating-point accesses in adec.c not provably word-aligned:"; sed "s|$TMP/||" "$TMP/adec.txt"; fail=1
else
  acc_adec=$(sed -n 's/^PPU FLOATS OK \([0-9]*\) accesses.*/\1/p' "$TMP/adec.txt")
  fn_adec=$(sed -n 's/^PPU FLOATS OK .* in \([0-9]*\) functions$/\1/p' "$TMP/adec.txt")
fi

# system headers: the C library only, and the player's own interfaces
bad=$(grep -h '^[[:space:]]*#[[:space:]]*include' "$SRC"/*.c "$SRC"/*.h |
      grep -v -E '<(stdint|stddef|string|stdio|stdlib|stdarg|limits|inttypes)\.h>|"(mp_[a-z]+|dmx_int)\.h"' || true)
if [ -n "$bad" ]; then
  echo "headers outside the C library / mp_*.h:"; echo "$bad"; fail=1
fi
# the Mac test program (and its sanitizer build)
if ! sh "$HERE/build.sh" > "$TMP/err" 2>&1; then
  echo "test program:"; head -20 "$TMP/err"; fail=1
fi
[ "$n" -ge 11 ] || { echo "only $n sources in $SRC"; fail=1; }
if [ $fail != 0 ]; then
  echo "DEMUX BUILD FAILED"
  exit 1
fi
echo "$n demux sources and adec.c: clang -O0 / -O2 and ppu-gcc (the shipped flags, and with -Wextra) without a warning; headers: C library and mp_*.h only"
echo "PPU listings with the shipped flags: $acc_dmx floating-point loads and stores in the demuxers, $acc_adec in adec.c ($fn_adec functions), every address provably word-aligned"
echo "DEMUX BUILD OK"
