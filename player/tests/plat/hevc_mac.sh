#!/bin/bash
# hevc_mac.sh - leaf 1.5: the Mac simulator's build (player/mac/Makefile) runs TEE HEVC's building block with its Mac
# platform: builds mac/hevc_smoke.c with the Mac platform (plat_mac.c, main.c) and stubs/stubs_min.c through
# player/mac/Makefile into player/mac/build/plat-hevc (the program and the SPE workers th_worker_entropy /
# th_worker_pixel beside it), runs it on the feature streams f02_intra (intra, deblocking, SAO) and f05_b (B pictures,
# TMVP) of ~/Library/Caches/tee-hevc-streams (or $HEVC_STREAMS) and wants every picture equal to the reference (ffmpeg's
# framemd5, VideoToolbox's where they differ - the HEVC project's rule) and the log's end line. "HEVC MAC OK" or "HEVC
# MAC FAILED: <why>". (Not a gate of the ledger: it shows that mp_sim's build of the block works.)

if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
P="$ROOT/player"
S=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams}
OUT="$P/mac/build/plat-hevc"
mkdir -p "$P/mac/build"
fail() { echo "HEVC MAC FAILED: $*"; exit 1; }

make -C "$P/mac" -j8 BUILD=build/plat-hevc TARGET=hevc_smoke PLAYER_SRCS="$P/src/plat/mac/plat_mac.c $P/src/plat/mac/main.c" \
  TP_SRCS= TP_LIBS= EXTRA_SRCS="$P/tests/plat/stubs/stubs_min.c $P/tests/plat/mac/hevc_smoke.c" > "$OUT.build.txt" 2>&1 ||
  { tail -20 "$OUT.build.txt"; fail "the build failed"; }
for f in hevc_smoke th_worker_entropy th_worker_pixel; do [ -x "$OUT/$f" ] || fail "no $OUT/$f"; done
for n in f02_intra f05_b; do
  [ -f "$S/$n.hevc" ] || fail "no stream $S/$n.hevc"
  ref="$S/$n.framemd5"
  if [ -f "$S/$n.vt.framemd5" ] && ! cmp -s <(grep -v '^#' "$S/$n.framemd5" | awk -F, '{ print $NF }') \
       <(grep -v '^#' "$S/$n.vt.framemd5" | awk -F, '{ print $NF }'); then
    ref="$S/$n.vt.framemd5"
  fi
  MP_SIM_REALTIME=1 MP_SIM_LOG="$OUT/$n.log" HEVC_SMOKE_STREAM="$S/$n.hevc" HEVC_SMOKE_REF="$ref" \
    "$OUT/hevc_smoke" > /dev/null 2>&1
  r=$?
  line=$(grep -o 'HEVC SMOKE pictures=.*' "$OUT/$n.log" | tail -1)
  echo "$n: ${line:-no result line} (exit $r)"
  [ $r -eq 0 ] || fail "$n: $(grep -E 'HEVC SMOKE|TEE HEVC stops' "$OUT/$n.log" | head -3 | tr '\n' ';')"
  tail -1 "$OUT/$n.log" | grep -q 'TEEMP RUN END: OK (version 0.0.2, mp_main 0' || fail "$n: no end line"
done
echo "HEVC MAC OK"
