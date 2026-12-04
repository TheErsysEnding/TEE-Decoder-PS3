#!/bin/bash
# check_mac.sh - gate G1 of leaf 1.5 (run by "make -s -C player/tests/plat check"): builds test_plat_mac.c with the
# Mac platform (src/plat/mac/plat_mac.c, clang -Wall -Wextra -Werror) and runs it - every check must pass; then builds
# it again against copies of plat_mac.c with one planted fault each, and every one of them must fail the test (a test
# that passes a broken platform proves nothing). Prints "PLAT MAC OK" only when both hold; else "PLAT MAC FAILED: ..."
# and exit 1. Work files: player/tests/plat/build/mac (ignored by git).

if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
P="$ROOT/player"
B="$HERE/build/mac"
PLAT="$P/src/plat/mac/plat_mac.c"
CFLAGS=(-std=gnu99 -O1 -g -Wall -Wextra -Werror -I"$P/src/core" -I"$P/src/plat/mac")

fail() { echo "PLAT MAC FAILED: $*"; exit 1; }

rm -rf "$B"
mkdir -p "$B" || fail "no folder $B"

build() {         # build OUT PLAT-SOURCE
  clang "${CFLAGS[@]}" -o "$1" "$HERE/test_plat_mac.c" "$2" > "$1.build.txt" 2>&1
}

# ---- the platform as it is ---------------------------------------------------------------------------------------
build "$B/test_plat_mac" "$PLAT" || { cat "$B/test_plat_mac.build.txt"; fail "test_plat_mac does not build"; }
if ! "$B/test_plat_mac" "$B/scratch" > "$B/run.txt" 2>&1; then
  grep -E '^FAIL|test_plat_mac:' "$B/run.txt" | head -30
  fail "the platform does not pass its checks"
fi
tail -1 "$B/run.txt"

# ---- planted faults -----------------------------------------------------------------------------------------------
#   name @ the line in plat_mac.c (a fixed string, there once) @ what it becomes
FAULTS='
the refresh period 1/60 s instead of 1001/60000 s@#define FRAME_DEN        1001@#define FRAME_DEN        1000
the release of "hold" at the press@bad |= act_key(t + ms, key, 0) != 0;@bad |= act_key(t, key, 0) != 0;
"." and ".." in a listing@if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))@if (0)
a time limit reported as a signal@return rc == ETIMEDOUT ? 1 : 0;@return 0;
no dead zone of the stick@#define DEAD_ZONE        0.24f@#define DEAD_ZONE        0.0f
every thread'"'"'s mp_sleep_us moving the virtual clock@if (!realtime && us > 0 && pthread_equal(pthread_self(), ui_thread)) {@if (!realtime && us > 0) {
a volume name matched as a prefix (/dev_usb0000)@(path[l] == 0 || path[l] == '"'"'/'"'"')@(1)
the script'"'"'s end before its screenshots@d = end_reached && shot_count == 0;@d = end_reached;
'
n=0
while IFS='@' read -r name from to; do
  [ -n "$name" ] || continue
  n=$((n + 1))
  src="$B/fault$n.c"
  FROM="$from" TO="$to" perl -e '
    local $/; my $s = <STDIN>; my ($f, $t) = ($ENV{FROM}, $ENV{TO});
    my $c = () = $s =~ /\Q$f\E/g;
    die "found $c times\n" if $c != 1;
    $s =~ s/\Q$f\E/$t/; print $s;' < "$PLAT" > "$src" 2> "$B/fault$n.err" ||
    fail "the planted fault \"$name\" cannot be made ($(cat "$B/fault$n.err")): plat_mac.c changed"
  build "$B/fault$n" "$src" || { head -5 "$B/fault$n.build.txt"; fail "the planted fault \"$name\" does not compile"; }
  if "$B/fault$n" "$B/scratch$n" > "$B/fault$n.txt" 2>&1; then
    fail "the planted fault \"$name\" was not caught"
  fi
  echo "planted fault caught: $name ($(grep -c '^FAIL' "$B/fault$n.txt") checks failed)"
done <<< "$FAULTS"
[ $n -eq 8 ] || fail "$n planted faults ran, 8 expected"
echo "PLAT MAC OK"
