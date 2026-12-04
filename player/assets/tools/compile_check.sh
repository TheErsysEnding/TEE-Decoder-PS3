#!/bin/sh
# compile_check.sh - TEE Media Player PS3, gate G3 of leaf 1.1: every generated C file of player/assets/gen compiles
# without a warning with clang and with PSL1GHT's ppu-gcc (the PS3 build's flags - ppu_rules' MACHDEP, -mcpu=cell,
# -O2 - plus -Wall -Wextra -Werror), and its data lands in read-only sections of the PPU object (.rodata*, or
# .data.rel.ro* where GCC's ELFv1 rules put a const table of pointers to other files' symbols); prints the sizes the
# PS3 build carries and ASSETS COMPILE OK.
#
#   sh player/assets/tools/compile_check.sh
#
# Negative control: a planted file with a warning must fail both compilers, and a planted non-const table must fail
# the read-only check - otherwise this check is broken and fails.
set -eu

TOOLS=$(cd "$(dirname "$0")" && pwd)
ASSETS=$(dirname "$TOOLS")
CORE=$(cd "$ASSETS/../src/core" && pwd)
GEN=$ASSETS/gen
PPU=${PPU_GCC:-$HOME/ps3dev/ppu/bin/ppu-gcc}
PPUBIN=$(dirname "$PPU")
CLANG=${CC:-clang}
CLANG_FLAGS="-std=gnu99 -O2 -Wall -Wextra -Werror"
PPU_FLAGS="-std=gnu99 -O2 -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections -Wall -Wextra -Werror"
FILES="mp_font_regular.c mp_font_light.c mp_font_bold.c mp_font_mono.c mp_fonts.c mp_icons.c mp_sounds.c"

[ -x "$PPU" ] || { echo "compile_check: no ppu-gcc at $PPU"; exit 1; }
WORK=$(mktemp -d "${TMPDIR:-/tmp}/tee-compile-check.XXXXXX")
trap 'rm -rf "$WORK"' EXIT INT TERM

# compile <file.c> <name>: both compilers; 0 if both are silent
compile() {
	ok=0
	# shellcheck disable=SC2086
	if ! $CLANG $CLANG_FLAGS -I"$CORE" -c "$1" -o "$WORK/$2.clang.o" 2> "$WORK/$2.clang.err"; then
		ok=1
	fi
	# shellcheck disable=SC2086
	if ! "$PPU" $PPU_FLAGS -I"$CORE" -c "$1" -o "$WORK/$2.ppu.o" 2> "$WORK/$2.ppu.err"; then
		ok=1
	fi
	# a warning without -Werror's failure (a note) still counts
	if [ -s "$WORK/$2.clang.err" ] || [ -s "$WORK/$2.ppu.err" ]; then
		ok=1
	fi
	return $ok
}

# readonly <obj>: every allocated, non-empty section is read-only (or .data.rel.ro*); prints the offenders
readonly_sections() {
	"$PPUBIN/ppu-objdump" -h "$1" | awk '
		/^ *[0-9]+ / { name = $2; nonempty = ($3 !~ /^0+$/); next }
		/ALLOC/ {
			if (nonempty && $0 !~ /READONLY/ && name !~ /^\.data\.rel\.ro/) { print name; bad = 1 }
		}
		END { exit bad }'
}

status=0
total=0
for f in $FILES; do
	src=$GEN/$f
	name=${f%.c}
	if [ ! -f "$src" ]; then
		echo "compile_check: $f is missing"
		status=1
		continue
	fi
	if ! compile "$src" "$name"; then
		echo "compile_check: $f does not compile cleanly:"
		cat "$WORK/$name.clang.err" "$WORK/$name.ppu.err"
		status=1
		continue
	fi
	if ! bad=$(readonly_sections "$WORK/$name.ppu.o"); then
		echo "compile_check: $f has writable data in:" $bad
		status=1
		continue
	fi
	size=$("$PPUBIN/ppu-size" "$WORK/$name.ppu.o" | awk 'NR == 2 { print $4 }')
	total=$((total + size))
	printf 'compile_check: %-18s clang ok, ppu-gcc ok, read-only, %8d bytes on the PS3\n' "$f" "$size"
done

# ---- negative control ----
printf '#include <stdint.h>\nint planted_warning(void)\n{\n\tint unused;\n\treturn 0;\n}\n' > "$WORK/planted_warn.c"
printf '#include <stdint.h>\nuint8_t planted_table[4] = { 1, 2, 3, 4 };\n' > "$WORK/planted_rw.c"
if compile "$WORK/planted_warn.c" planted_warn; then
	echo "compile_check: NEGATIVE CONTROL NOT CAUGHT: a file with an unused variable compiled silently"
	status=1
fi
if ! $CLANG $CLANG_FLAGS -c "$WORK/planted_rw.c" -o "$WORK/planted_rw.clang.o" ||
	! "$PPU" $PPU_FLAGS -c "$WORK/planted_rw.c" -o "$WORK/planted_rw.ppu.o"; then
	echo "compile_check: the planted table does not compile"
	status=1
elif readonly_sections "$WORK/planted_rw.ppu.o" > /dev/null; then
	echo "compile_check: NEGATIVE CONTROL NOT CAUGHT: a non-const table passed as read-only"
	status=1
fi

if [ $status -ne 0 ]; then
	exit 1
fi
echo "compile_check: $total bytes of generated data in the PS3 build; planted warning and writable table caught"
echo "ASSETS COMPILE OK"
