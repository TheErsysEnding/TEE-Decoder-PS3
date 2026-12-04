#!/bin/bash
# nacht_bau.sh VERSION : builds test app VERSION in a clone of the tree (APFS cp -c) with the three chains' accepted
# snapshots (results/fps-umsetzung/stand/kette-*.tar, written by nacht_stand.sh) laid over it, so a running agent's
# half-done edits never reach a console build. The live tree's test.c must already say VERSION (TEST_VERSION).
# Result: results/fps-umsetzung/baum/VERSION/ps3/build/pkg/USRDIR/EBOOT.BIN and ps3/tee-vp9-spu-test.self.
set -euo pipefail
P=$(cd "$(dirname "$0")/.." && pwd); V=${1:?version}
B="$P/results/fps-umsetzung/baum/$V"; S="$P/results/fps-umsetzung/stand"
[[ -e "$B" ]] && { echo "BAU FEHLER: $B gibt es schon"; exit 1; }
grep -q "^#define TEST_VERSION  \"$V\"" "$P/ps3/source/test.c" || { echo "BAU FEHLER: test.c nennt nicht $V"; exit 1; }
mkdir -p "$B"
for d in ps3 common tools baustein refs mac opus; do cp -cR "$P/$d" "$B/$d"; done
# (tools/make_baustein.sh packs the PSL1GHT licence from results/)
mkdir -p "$B/results/rsx-recherche/quellen/PSL1GHT" && cp "$P/results/rsx-recherche/quellen/PSL1GHT/LICENSE" "$B/results/rsx-recherche/quellen/PSL1GHT/LICENSE"
for k in entropie pixel ablauf; do
  [[ -f "$S/kette-$k.tar" ]] || { echo "BAU FEHLER: Stand der Kette $k fehlt"; exit 1; }
  tar -xf "$S/kette-$k.tar" -C "$B"; echo "Kette $k: $(shasum -a 256 "$S/kette-$k.tar" | cut -c1-16)"
done
# no stale objects from the live tree: build the SPU programs and the app from scratch
(cd "$B/ps3" && ./build.sh clean > /dev/null 2>&1 || true)
if (cd "$B/ps3" && ./build.sh) > "$B/bau.log" 2>&1; then :; else echo "BAU FEHLER: build.sh, siehe $B/bau.log"; tail -15 "$B/bau.log"; exit 2; fi
E="$B/ps3/build/pkg/USRDIR/EBOOT.BIN"
[[ -f "$E" ]] || { echo "BAU FEHLER: keine EBOOT.BIN"; exit 2; }
grep -a -q "TEE VP9 SPU Test %s" "$E" || true
echo "BAU OK $V eboot $(shasum -a 256 "$E" | cut -c1-16) ($(wc -c < "$E" | tr -d ' ') Byte); $(grep -c -i 'warning' "$B/bau.log" || true) Warnungen im bau.log"
