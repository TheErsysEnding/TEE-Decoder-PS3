#!/bin/bash
# rpcs3_image.sh - gate G4 of leaf 2.6: the picture module on the PS3's PPU, in RPCS3 (never on the console). Runs the
# test program of ps3_build.sh (ps3/image_ps3.c says what it does) on mkimages.sh's pictures, copied before the boot to
# /dev_hdd0/TEE_mediaplayer/bilder/imgtest (not /dev_hdd0/tmp, which RPCS3 empties at its boot); the thumbnail cache
# (<USRDIR>/thumbs) is taken away first. The same decodes run on the Mac (img_test md5: img_jobs.h, one list for both).
# Checked:
#   - the MD5 code on both sides against RFC 1321's values, and the Mac's against python's hashlib on a decode's RGBA;
#   - every header (INFO) and every decode (JOB: outcome, size, source size, format, the MD5 of the RGBA, the reason)
#     the same on the PPU as on the Mac - the lossless pictures and the JPEGs (the module is integer code);
#   - every decode's peak at most its estimate (MEM; the program checks it as well), the big ones' memory as lv2 saw it;
#   - the 12-megapixel photo's times (TIME); four thumbnails made and then served from the cache with the same pixels,
#     the same as the decode into 256 x 256 (THUMB); three threads under a budget for two (SHARES); nothing held at the
#     end (LEAK); no "IMGPS3 FAULT", "IMGPS3 DONE ... failed=0", the log's last line "TEEMP RUN END: OK".
# The checker first refuses planted faults (copies of the PPU's lines, each with one fault).
# One RPCS3 at a time on this Mac: ~/Library/Caches/tee-player-rpcs3.lock (always given back: a trap). RPCS3
# (~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app or $RPCS3_APP) runs with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/player-image-home (cloned once from cabac-test-home), and a config made from its
# test-config.yml with the sound and video renderers Null; RPCS3 ends with the program.
# Verdict: "IMAGE RPCS3 OK", else "IMAGE RPCS3 FAILED: <why>" (exit 1). RPCS3's PPU times are not the console's.
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
P="$ROOT/player"
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-image-home"
R="$H/Library/Application Support/rpcs3"
C="$H/Library/Caches/rpcs3"
LOGF="$R/dev_hdd0/tmp/teemp/log.txt"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
IMAGES=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
B="$HERE/build"
O="$B/rpcs3"
SELF="$B/ps3/image-ps3.self"
PICS="$R/dev_hdd0/TEE_mediaplayer/bilder/imgtest"
USR="$R/dev_hdd0/game/TEEM00001/USRDIR"
LIMIT=${RPCS3_LIMIT:-1500}
fail() { echo "IMAGE RPCS3 FAILED: $*"; exit 1; }

# ---- the program, the pictures, the Mac's side ---------------------------------------------------------------------
mkdir -p "$B" "$O"
sh "$HERE/ps3_build.sh" program > "$B/rpcs3-build.txt" 2>&1
tail -1 "$B/rpcs3-build.txt" | grep -qx 'IMAGE PS3 PROGRAM OK' || { tail -5 "$B/rpcs3-build.txt"; fail "the PS3 test program (ps3_build.sh program)"; }
[ -s "$SELF" ] || fail "no $SELF"
[ -x "$APP" ] || fail "no RPCS3 at $APP"
sh "$P/tools/media/mkimages.sh" > "$B/mkimages.txt" 2>&1
tail -1 "$B/mkimages.txt" | grep -qx 'IMAGE MEDIA OK' || { tail -5 "$B/mkimages.txt"; fail "the test pictures (mkimages.sh)"; }
SRCS="$(ls "$P"/src/image/*.c | grep -v '_ps3\.c$' | tr '\n' ' ') $P/src/plat/mac/plat_mac.c $HERE/img_md5.c $HERE/img_test.c"
clang -std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1 -I"$P/src/core" -I"$P/src/image" \
  -I"$P/src/plat/mac" -I"$P/third_party/build/mac/include" $SRCS -o "$B/img_md5" -lm -lpthread > "$O/mac-build.txt" 2>&1 ||
  { cat "$O/mac-build.txt"; fail "the Mac's side (img_test) does not build"; }
rm -rf "$O/macdata"
mkdir -p "$O/macdata"
MP_SIM_DATA="$O/macdata" "$B/img_md5" md5 "$IMAGES" "$O/md5check.rgba" > "$O/mac.txt" 2> "$O/mac-stderr.txt" ||
  { tail -5 "$O/mac.txt"; fail "the Mac's decodes of the list (img_test md5)"; }
python3 -I - "$O/mac.txt" "$O/md5check.rgba" <<'EOF' || fail "the Mac's MD5 code"
import hashlib, sys
lines = open(sys.argv[1], errors="replace").read().splitlines()
assert "MD5SELF ok" in lines, "no MD5SELF ok"
chk = [l for l in lines if l.startswith("MD5CHECK ")]
assert chk, "no MD5CHECK line"
got = chk[0].split()[2]
want = hashlib.md5(open(sys.argv[2], "rb").read()).hexdigest()
assert got == want, "img_md5 %s, hashlib %s" % (got, want)
print("MD5: the test's code gives RFC 1321's values and hashlib's sum of a decode (%s)" % chk[0].split()[1])
EOF
echo "Mac: $(grep -c '^JOB ' "$O/mac.txt") decodes, $(grep -c '^INFO ' "$O/mac.txt") headers of img_jobs.h (build/rpcs3/mac.txt)"

# ---- the checker ---------------------------------------------------------------------------------------------------
check_all() {     # check_all PPU-LINES MAC-LINES LOG -> prints its findings; returns 1 on a fault
  python3 -I - "$1" "$2" "$3" <<'EOF'
import re, sys
ppu_f, mac_f, log_f = sys.argv[1:4]
bad = []
def want(c, why):
    if not c:
        bad.append(why)
ppu = [l for l in open(ppu_f, errors="replace").read().splitlines() if l.strip()]
mac = [l for l in open(mac_f, errors="replace").read().splitlines() if l.strip()]
def kv(l):
    return dict(x.split("=", 1) for x in l.split(" why=")[0].split() if "=" in x)
for l in ppu:
    if l.startswith("FAULT"):
        bad.append("the program found a fault: " + l[6:160])
want("MD5SELF ok" in ppu, "the PPU's MD5 is not RFC 1321's")
# the headers and the decodes, line for line
for kind in ("INFO ", "JOB "):
    a = [l for l in ppu if l.startswith(kind)]
    b = [l for l in mac if l.startswith(kind)]
    want(len(a) == len(b) and len(b) > 0, "%s lines: %d on the PPU, %d on the Mac" % (kind.strip(), len(a), len(b)))
    for x, y in zip(a, b):
        if x != y:
            bad.append("PPU %s / Mac %s" % (x[:150], y[:150]))
jobs = [l for l in ppu if l.startswith("JOB ")]
ok = [l for l in jobs if " rc=0 " in l]
want(len(ok) >= 190, "only %d decodes succeeded" % len(ok))
# memory: the peak at most the estimate
mems = [l for l in ppu if l.startswith("MEM ")]
want(len(mems) == len(jobs), "%d MEM lines for %d decodes" % (len(mems), len(jobs)))
for l in mems:
    d = kv(l)
    try:
        peak, need = int(d["peak"]), int(d["need"])
    except (KeyError, ValueError):
        bad.append("a MEM line: " + l[:120])
        continue
    name, box = l.split()[1], d.get("box")
    job = [j for j in jobs if j.startswith("JOB %s box=%s " % (name, box))]
    if job and " rc=0 " in job[0]:
        want(peak <= need, "peak above the estimate: " + l)
# the photo's times
times = [l for l in ppu if l.startswith("TIME ")]
want(len(times) == 5 and all(int(kv(t).get("ms", "-1")) >= 0 for t in times), "%d TIME lines" % len(times))
# thumbnails: four, the same pixels as the decode into 256 x 256
th = [l for l in ppu if l.startswith("THUMB ")]
want(len(th) == 4, "%d THUMB lines, want 4" % len(th))
for l in th:
    d = kv(l)
    name = l.split()[1]
    j = [x for x in jobs if x.startswith("JOB %s box=256x256 rc=0 " % name)]
    want(bool(j) and kv(j[0]).get("md5") == d.get("md5") and int(d.get("file", "0")) > 0,
         "a thumbnail unlike the decode into 256 x 256 or without its cache file: " + l[:150])
l = [x for x in ppu if x.startswith("SHARES ")]
want(bool(l) and kv(l[0]).get("bad") == "0", "the shares: %s" % (l[0] if l else "no line"))
l = [x for x in ppu if x.startswith("LEAK ")]
want(bool(l) and kv(l[0]).get("live") == "0", "the module's memory at the end: %s" % (l[0] if l else "no line"))
l = [x for x in ppu if x.startswith("DONE ")]
want(bool(l) and kv(l[0]).get("failed") == "0" and int(kv(l[0]).get("checks", "0")) >= 300,
     "the end: %s" % (l[0] if l else "no DONE line"))
# the log: the program's end and the platform's
body = []
for line in open(log_f, errors="replace"):
    m = re.match(r"^[0-9:]{8} \+ *[0-9]+\.[0-9]{3}  (.*)$", line.rstrip("\n"))
    body.append(m.group(1) if m else line.rstrip("\n"))
want(any(x.startswith("IMGPS3 DONE ") for x in body), "no IMGPS3 DONE in the log")
last = [x for x in body if x.strip()]
want(bool(last) and last[-1].startswith("TEEMP RUN END: OK"), "the log's last line: %s" % (last[-1][:100] if last else "none"))
for b in bad[:12]:
    print("FAULT " + b)
sys.exit(1 if bad else 0)
EOF
}

# ---- RPCS3 -----------------------------------------------------------------------------------------------------------
PID=''
locked=0
stop_rpcs3() {
  if [ -n "$PID" ]; then
    pkill -P "$PID" 2> /dev/null || true
    kill "$PID" 2> /dev/null || true
    for _ in 1 2 3 4 5; do kill -0 "$PID" 2> /dev/null || break; sleep 1; done
    kill -9 "$PID" 2> /dev/null || true
    wait "$PID" 2> /dev/null || true
    PID=''
  fi
}
cleanup() { stop_rpcs3; [ $locked -eq 1 ] && rmdir "$LOCK" 2> /dev/null; locked=0; }
trap cleanup EXIT
trap 'exit 130' INT TERM
waited=0
until mkdir "$LOCK" 2> /dev/null; do
  [ $waited -eq 0 ] && echo "waiting for the RPCS3 lock $LOCK ..."
  sleep 5
  waited=$((waited + 5))
  [ $waited -ge 3600 ] && fail "the RPCS3 lock was not free within an hour"
done
locked=1
if [ ! -d "$R/dev_flash" ]; then
  [ -d "$BASE/cabac-test-home" ] || fail "no $BASE/cabac-test-home to clone"
  rm -rf "$H"
  cp -cR "$BASE/cabac-test-home" "$H" 2> /dev/null || cp -R "$BASE/cabac-test-home" "$H" || fail "cloning the RPCS3 home"
fi
SRC_CFG="$R/test-config.yml"
CFG="$R/image-test-config.yml"
[ -f "$SRC_CFG" ] || fail "no $SRC_CFG"
awk '
  /^[A-Za-z]/ { sect = $0 }
  sect == "Audio:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  sect == "Audio:" && /^  Master Volume:/ { print "  Master Volume: 0"; next }
  sect == "Video:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  { print }' "$SRC_CFG" > "$CFG"
grep -q 'Exit RPCS3 when process finishes: true' "$CFG" || fail "$CFG does not end RPCS3 with the program"
# the pictures (the list's), no thumbnail cache, no results of a run before
rm -rf "$PICS" "$USR/thumbs"
rm -f "$USR/imgtest.txt"
mkdir -p "$PICS" "$USR" "$R/dev_hdd0/tmp/teemp"
cut -f1 "$IMAGES/images.tsv" | while read -r n; do
  cp -c "$IMAGES/$n" "$PICS/$n" 2> /dev/null || cp "$IMAGES/$n" "$PICS/$n" || exit 1
done || fail "copying the pictures into $PICS"
echo "pictures: $(ls "$PICS" | wc -l | tr -d ' ') in RPCS3's /dev_hdd0/TEE_mediaplayer/bilder/imgtest ($(du -sh "$PICS" | cut -f1))"
[ -f "$LOGF" ] && mv "$LOGF" "$LOGF.before"

T0=$(date +%s)
HOME="$H" "$APP" --no-gui --config "$CFG" "$SELF" > "$O/rpcs3-stdout.txt" 2>&1 &
PID=$!
echo "RPCS3 pid $PID ($(basename "$SELF")), up to $LIMIT s"
ended=0 exited=0
while [ $(( $(date +%s) - T0 )) -lt "$LIMIT" ]; do
  if ! kill -0 "$PID" 2> /dev/null; then exited=1; break; fi
  if [ -f "$LOGF" ] && grep -q 'TEEMP RUN END' "$LOGF"; then
    ended=1
    for _ in $(seq 1 20); do kill -0 "$PID" 2> /dev/null || { exited=1; break; }; sleep 1; done
    break
  fi
  sleep 2
done
[ -f "$LOGF" ] && grep -q 'TEEMP RUN END' "$LOGF" && ended=1
[ $exited -eq 1 ] || stop_rpcs3
wait "$PID" 2> /dev/null
PID=''
rmdir "$LOCK" 2> /dev/null
locked=0
echo "RPCS3 ran $(( $(date +%s) - T0 )) s; the end line: $([ $ended -eq 1 ] && echo yes || echo no); RPCS3 ended by itself: $([ $exited -eq 1 ] && echo yes || echo no)"
cp "$C/RPCS3.log" "$O/RPCS3.log" 2> /dev/null || true
[ -f "$LOGF" ] || { grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10; fail "no log $LOGF"; }
cp "$LOGF" "$O/img-log.txt"
[ $ended -eq 1 ] || { grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10; tail -5 "$O/img-log.txt"; fail "no \"TEEMP RUN END\" within $LIMIT s"; }
data=$(sed -n 's/.*IMGPS3 START pics=[^ ]* data=\([^ ]*\) .*/\1/p' "$O/img-log.txt" | head -1)
case "$data" in /dev_hdd0/*) ;; *) fail "the program's data folder is not on dev_hdd0: \"$data\"" ;; esac
cp "$R$data/imgtest.txt" "$O/ppu.txt" 2> /dev/null || fail "no $data/imgtest.txt from the program"
[ -d "$R$data/thumbs" ] && echo "thumbnail cache: $(ls "$R$data/thumbs" | grep -c '\.tmb$') files in $data/thumbs"

# ---- the report -------------------------------------------------------------------------------------------------------
grep -E '^(MD5SELF|SHARES|LEAK|DONE)' "$O/ppu.txt"
grep -E '^TIME ' "$O/ppu.txt" | awk '{ split($0, a, " ms="); split(a[2], b, " "); printf "  %s %s run %s: %s ms\n", $2, $3, substr($4, 5), b[1] }'
grep -E '^THUMB ' "$O/ppu.txt" | awk '{ printf "  thumbnail %s: %s, %s, %s bytes in the cache\n", $2, $4, $5, substr($6, 6) }'
echo "memory on the PPU (the module's peak, its estimate, what lv2 saw the process take; decodes into 1920 x 1080):"
grep -E '^MEM .* box=1920x1080 ' "$O/ppu.txt" | awk '{ for (i = 3; i <= NF; i++) { split($i, kv, "="); v[kv[1]] = kv[2] }
  if (v["px"] > 0) printf "  %-28s %5.1f MP  peak %6.1f MB  need %6.1f MB  lv2 %6.1f MB  %4.2f bytes a pixel  %6d ms\n", $2, v["px"] / 1e6, v["peak"] / 1048576, v["need"] / 1048576, v["lv2"] / 1048576, v["peak"] / v["px"], v["ms"] }'

# ---- the verdict, after the planted faults ----------------------------------------------------------------------------
planted() {       # planted NAME PERL: the fault in a copy of the PPU's lines must be refused
  perl -pe "$2" "$O/ppu.txt" > "$O/planted.txt"
  cmp -s "$O/ppu.txt" "$O/planted.txt" && fail "planted fault '$1' changed nothing"
  if check_all "$O/planted.txt" "$O/mac.txt" "$O/img-log.txt" > /dev/null 2>&1; then fail "the checker let a planted fault through: $1"; fi
  echo "planted fault refused: $1"
}
planted "a lossless decode's MD5 one digit off" 's/^(JOB png_rgba_640x480\.png box=256x256 rc=0 .* md5=)([0-9a-f])/$1 . ($2 eq "0" ? "1" : "0")/e'
planted "a JPEG's MD5 one digit off" 's/^(JOB jpeg420_640x480\.jpg box=0x0 rc=0 .* md5=)([0-9a-f])/$1 . ($2 eq "0" ? "1" : "0")/e'
planted "another reason for a refusal" 's/^(JOB pngbomb\.png .* why=).*/${1}zu wenig Speicher/'
planted "a header's size" 's/^(INFO bmp24td_333x201\.bmp rc=0 size=)333x201/${1}333x-201/'
planted "a peak above its estimate" 's/^(MEM photo_12mp\.jpg box=1920x1080 ms=[0-9]+ peak=)[0-9]+( need=)([0-9]+)/$1 . ($3 + 1) . $2 . $3/e'
planted "a thumbnail unlike the decode" 's/^(THUMB exif_o6_II\.jpg .* md5=)([0-9a-f])/$1 . ($2 eq "0" ? "1" : "0")/e'
planted "a share decode wrong" 's/^(SHARES .* bad=)0/${1}1/'
planted "memory left" 's/^LEAK live=0/LEAK live=16/'
planted "a fault the program found" 's/^(DONE .*)$/FAULT planted\n$1/'
planted "a decode missing" '$_ = "" if /^JOB gif_alpha_333x201\.gif box=97x333 /'
check_all "$O/ppu.txt" "$O/mac.txt" "$O/img-log.txt" || fail "the run (lines: $O/ppu.txt, log: $O/img-log.txt)"
echo "PPU = Mac: $(grep -c '^JOB ' "$O/ppu.txt") decodes and $(grep -c '^INFO ' "$O/ppu.txt") headers the same (MD5 of the RGBA, sizes, reasons)"
echo "IMAGE RPCS3 OK"
