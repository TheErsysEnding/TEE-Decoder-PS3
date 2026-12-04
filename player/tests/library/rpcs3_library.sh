#!/bin/bash
# rpcs3_library.sh - gate G3 of leaf 2.1: the media library on the PS3's PPU and lv2 file system, in RPCS3 (never on
# the console). Runs the test program of ps3_build.sh (ps3/lib_ps3.c: the library at its own pace, a look every
# MP_LIB_SCAN_MS, on RPCS3's virtual dev_hdd0) - the program writes media into the library while it runs, as an FTP
# upload does, opens, holds, changes, stops and starts it again (lib_ps3.c says how). Before the boot the library's
# root /dev_hdd0/TEE_mediaplayer (not under /dev_hdd0/tmp, which RPCS3 empties at its boot) and library.seen are taken
# away, and the media the program copies go to /dev_hdd0/game/TEEM00001/USRDIR/libsrc - small test media made once
# from ~/Library/Caches/tee-player-media (stream copies, ffmpeg) into ~/Library/Caches/tee-player-media/library:
#   vp9.webm   VP9 854 x 480 + Opus, 3 s, from fmp4_dense.mp4     song.opus  Opus in Ogg, from webm_audio_only.webm
#   hevc.mkv   HEVC 1280 x 720 + AAC, 3 s, from mkv_dense.mkv     snd.webm   webm_audio_only.webm (sound only)
#   h264.mp4   mp4_h264_aac.mp4 (H.264: probed, not playable)     bild.png   a 16 x 16 PNG (python3)
# Checked in the program's log (/dev_hdd0/tmp/teemp/log.txt; every LIBPS3 line again, whatever the program decided):
#   - the folders made (the root and video/, audio/, bilder/), the first start's library.seen (header, no path);
#   - every file copied in while the library runs listed by the first look after its last piece and probed after the
#     second, its probe equal to mp_demux_probe's; a growing file listed, not probed while it grows; a picture listed,
#     not probed; a text file left out; natural order, folders first; news and counts;
#   - an opened file no longer new (its folder still new for the other file in it), its path in library.seen; after
#     the restart still not new, the file copied while the library was stopped new;
#   - no look and no probe while held, listed and probed within two looks of the release; a changed file probed again;
#   - an unchanged tree: one listing a folder, nothing compared again, looks MP_LIB_SCAN_MS apart;
#   - the thread stopped cleanly twice ("library: stopped", nothing held, the getters empty), no "LIBPS3 FAULT",
#     "LIBPS3 DONE ... failed=0", the last line "TEEMP RUN END: OK";
# and from the Mac's side: library.seen holds exactly its header and the two opened paths; the library's root holds
# exactly the program's files with the bytes it wrote (the library made the folders and wrote nothing else).
# The checker first refuses planted faults (copies of the log, the seen file and the tree, each with one fault).
# One RPCS3 at a time on this Mac: ~/Library/Caches/tee-player-rpcs3.lock (always given back: a trap). RPCS3
# (~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app or $RPCS3_APP) runs with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/player-library-home (cloned once from cabac-test-home), and a config made from its
# test-config.yml with the sound and video renderers Null; RPCS3 ends with the program.
# Verdict: "LIBRARY RPCS3 OK", else "LIBRARY RPCS3 FAILED: <why>" (exit 1).
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-library-home"
R="$H/Library/Application Support/rpcs3"
C="$H/Library/Caches/rpcs3"
LOGF="$R/dev_hdd0/tmp/teemp/log.txt"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
M="$HOME/Library/Caches/tee-player-media"
ML="$M/library"
B="$HERE/build"
O="$B/rpcs3"
SELF="$B/ps3/lib-ps3.self"
LIBROOT="$R/dev_hdd0/TEE_mediaplayer"
USR="$R/dev_hdd0/game/TEEM00001/USRDIR"
LIMIT=${RPCS3_LIMIT:-900}
SOURCES="vp9.webm hevc.mkv h264.mp4 snd.webm song.opus bild.png"
fail() { echo "LIBRARY RPCS3 FAILED: $*"; exit 1; }

# ---- the program and the media ------------------------------------------------------------------------------------
mkdir -p "$B" "$O" "$ML"
sh "$HERE/ps3_build.sh" program > "$B/rpcs3-build.txt" 2>&1
tail -1 "$B/rpcs3-build.txt" | grep -qx 'LIBRARY PS3 PROGRAM OK' || { tail -5 "$B/rpcs3-build.txt"; fail "the PS3 test program (ps3_build.sh program)"; }
[ -s "$SELF" ] || fail "no $SELF"
[ -x "$APP" ] || fail "no RPCS3 at $APP"
FF="ffmpeg -nostdin -hide_banner -loglevel error -y"
fresh() { [ -s "$ML/$1" ] && [ ! "$2" -nt "$ML/$1" ]; }   # fresh NAME SOURCE: made and not older than its source
for s in fmp4_dense.mp4 mkv_dense.mkv mp4_h264_aac.mp4 webm_audio_only.webm; do
  [ -s "$M/$s" ] || fail "no $M/$s (the player's test media: player/tests/demux/media.mjs)"
done
fresh vp9.webm "$M/fmp4_dense.mp4" || $FF -i "$M/fmp4_dense.mp4" -map 0:v:0 -map 0:a:0 -c copy -t 3 "$ML/vp9.webm" || fail "making vp9.webm"
fresh hevc.mkv "$M/mkv_dense.mkv" || $FF -i "$M/mkv_dense.mkv" -map 0:v:0 -map 0:a:0 -c copy -t 3 "$ML/hevc.mkv" || fail "making hevc.mkv"
fresh h264.mp4 "$M/mp4_h264_aac.mp4" || cp -f "$M/mp4_h264_aac.mp4" "$ML/h264.mp4" || fail "copying h264.mp4"
fresh snd.webm "$M/webm_audio_only.webm" || cp -f "$M/webm_audio_only.webm" "$ML/snd.webm" || fail "copying snd.webm"
fresh song.opus "$M/webm_audio_only.webm" || $FF -i "$M/webm_audio_only.webm" -map 0:a:0 -c copy -metadata title="Lied" -f ogg "$ML/song.opus" ||
  fail "making song.opus"
if [ ! -s "$ML/bild.png" ]; then
  python3 -I - "$ML/bild.png" <<'EOF' || fail "making bild.png"
import struct, sys, zlib
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
rows = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, 128)) for x in range(16)) for y in range(16))
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 2, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png)
EOF
fi
for f in $SOURCES; do [ -s "$ML/$f" ] || fail "no $ML/$f"; done

# ---- the checker ---------------------------------------------------------------------------------------------------
TEXT='TEE Media Player PS3 - not a medium'
check_all() {     # check_all LOG SEEN TREE -> prints its findings; returns 1 on a fault
  python3 -I - "$1" "$2" "$3" "$ML" "$TEXT" <<'EOF'
import hashlib, re, sys
log, seen, tree, src, text = sys.argv[1:6]
bad = []
body = []
for line in open(log, errors="replace"):
    m = re.match(r"^[0-9:]{8} \+ *[0-9]+\.[0-9]{3}  (.*)$", line.rstrip("\n"))
    body.append(m.group(1) if m else line.rstrip("\n"))
lines = [l for l in body if l.startswith("LIBPS3 ")]
def kv(l):
    return dict(x.split("=", 1) for x in l.split() if "=" in x)
def one(prefix, what):
    got = [l for l in lines if l.startswith("LIBPS3 " + prefix)]
    if not got:
        bad.append("no line \"LIBPS3 %s\" (%s)" % (prefix, what))
        return None
    return got[0]
def want(cond, why):
    if not cond:
        bad.append(why)
def num(d, k, default=-999999):
    try:
        return int(d.get(k, default))
    except ValueError:
        return default

for l in lines:
    if l.startswith("LIBPS3 FAULT"):
        bad.append("the program found a fault: " + l[13:150])
l = one("FOLDERS ", "the folders made")
if l:
    d = kv(l)
    want(all(d.get(k) == v for k, v in (("before", "0"), ("root", "1"), ("video", "1"), ("audio", "1"), ("bilder", "1"),
                                          ("files", "0,0,0"))), "the folders: " + l)
made = [x for x in body if x.startswith("library: /dev_hdd0/TEE_mediaplayer with video/, audio/, bilder/")]
want(len(made) == 2 and not any("NOT every folder" in x for x in made), "the library's folder lines: %d" % len(made))
want(any(x.startswith("library: ") and "library.seen is not there - the first start" in x for x in body),
     "the library did not take the first start as such")
want(any(re.match(r"library: \S+library\.seen: 1 paths opened or there before$", x) for x in body),
     "the restart did not read the one opened path from library.seen")
l = one("SEEN ", "the first start's library.seen")
if l:
    d = kv(l)
    want(d.get("written") == "1" and d.get("header") == "1" and d.get("paths") == "0", "library.seen at the first start: " + l)
# growing files: one line per piece but the last, listed and not probed, at the size written so far
grow = {"video/Serie/Folge 10.webm": 4, "video/Serie/Folge 2.mkv": 3, "video/Clip.mp4": 2}
for name, pieces in grow.items():
    gl = [x for x in lines if x.startswith("LIBPS3 GROWING %s piece=" % name)]
    want(len(gl) == pieces - 1, "%s: %d GROWING lines, want %d" % (name, len(gl), pieces - 1))
    for x in gl:
        d = kv(x)
        want(d.get("listed") == "1" and d.get("probed") == "0" and d.get("size") == d.get("listed_size") and
             num(d, "size") > 0, "a growing file: " + x)
probed = {"video/Serie/Folge 10.webm": "1", "video/Serie/Folge 2.mkv": "1", "video/Clip.mp4": "0",
          "audio/Musik.webm": "1", "audio/Lied.opus": "1"}
for name, playable in probed.items():
    l = one("PROBED %s " % name, "probed")
    if l:
        d = kv(l)
        want(0 <= num(d, "after") <= 2 and d.get("new") == "1" and d.get("same") == "1" and
             d.get("playable") == playable and d.get("format", "-") != "-", "probed: " + l)
        if playable == "0":
            want(not l.endswith("reason=-"), "not playable without a reason: " + l)
l = one("LISTED bilder/Bild.png ", "the picture")
if l:
    d = kv(l)
    # (since leaf 2.7 a picture is probed by the picture module's look at its header, as a medium by the demuxer's)
    want(0 <= num(d, "after") <= 1 and 0 <= num(d, "probed_after") <= 2 and d.get("new") == "1" and
         d.get("probed") == "1" and d.get("playable") == "1", "the picture: " + l)
l = one("LEFTOUT video/liesmich.txt ", "the text file")
if l:
    want(kv(l).get("listed") == "0", "the text file: " + l)
l = one("ORDER video/Serie: ", "natural order")
if l:
    want(l.endswith(": 2 items: Folge 2.mkv, Folge 10.webm"), "the order: " + l)
l = one("FOLDER video: ", "folders first")
if l:
    d = kv(l)
    want(": 2 items: Serie/, Clip.mp4;" in l and d.get("files") == "2" and d.get("new") == "1", "video/: " + l)
l = one("ORDER audio: ", "audio/")
if l:
    want(l.endswith(": 2 items: Lied.opus, Musik.webm"), "audio/: " + l)
l = one("NEWS ", "the news")
if l:
    want(re.match(r"LIBPS3 NEWS video=3 audio=2 pictures=1; files 3,2,1 new 3,2,1 folders 1,0,0$", l) is not None,
         "news and counts: " + l)
l = one("OPENED video/Serie/Folge 2.mkv ", "opened")
if l:
    d = kv(l)
    want(d.get("new_before") == "1" and d.get("new_after") == "0" and d.get("folder_new") == "1" and
         d.get("video_new") == "2" and d.get("seen_line") == "1", "opened: " + l)
l = one("HOLD ", "hold")
if l:
    d = kv(l)
    want(d.get("held") == "1" and d.get("looks_during") == "0" and d.get("probes_during") == "0" and
         d.get("listed_during") == "0" and 0 <= num(d, "after") <= 2 and d.get("probed") == "1", "hold: " + l)
l = one("CHANGED video/Clip.mp4 ", "a changed file")
if l:
    d = kv(l)
    want(d.get("reprobed") == "1" and 0 <= num(d, "after") <= 2, "changed: " + l)
l = one("QUIET ", "an unchanged tree")
if l:
    d = kv(l)
    apart = [int(x) for x in d.get("apart_ms", "0").split(",") if x.isdigit()]
    want(d.get("listings") == "4" and d.get("changed") == "0", "an unchanged look: " + l)
    want(len(apart) == 3 and all(1400 <= a <= 3000 for a in apart), "the looks' pace: " + l)
stops = [x for x in lines if x.startswith("LIBPS3 STOP ")]
want(len(stops) == 2, "%d STOP lines, want 2" % len(stops))
for x in stops:
    d = kv(x)
    want(num(d, "ms", 99999) < 3000 and d.get("nodes") == "0" and d.get("live") == "0" and d.get("list_after") == "0"
         and d.get("find_after") == "0" and d.get("files_after") == "0", "a stop: " + x)
want(sum(1 for x in body if x == "library: stopped") == 2, "\"library: stopped\" %d times, want 2" %
     sum(1 for x in body if x == "library: stopped"))
l = one("TREE entries=", "the tree before the restart")
if l:
    d = kv(l)
    want(d.get("entries") == "12" and d.get("expected") == "12" and d.get("foreign") == "0" and d.get("missing") == "0",
         "the tree: " + l)
l = one("RESTART ", "the restart")
if l:
    d = kv(l)
    want(d.get("opened_new") == "0" and d.get("other_new") == "1" and d.get("later_new") == "1" and
         d.get("music_new") == "1" and d.get("video_new") == "4", "the restart: " + l)
l = one("OPENED audio/Musik.webm ", "opened after the restart")
if l:
    d = kv(l)
    want(d.get("new_after") == "0" and d.get("seen_line") == "1", "opened after the restart: " + l)
want_seen = "# TEE Media Player PS3 library.seen\naudio/Musik.webm\nvideo/Serie/Folge 2.mkv\n"
l = one("SEENFILE ", "library.seen at the end")
if l:
    want(l == "LIBPS3 SEENFILE " + want_seen.replace("\n", "|"), "the program's library.seen: " + l)
l = one("DONE ", "the end")
if l:
    d = kv(l)
    want(d.get("failed") == "0" and num(d, "checks") >= 40 and "cut short" not in l, "the end: " + l)
last = [x for x in body if x.strip()]
want(bool(last) and last[-1].startswith("TEEMP RUN END: OK"), "the last line: %s" % (last[-1][:100] if last else "none"))
# the Mac's side: library.seen and the tree
try:
    s = open(seen, errors="replace").read()
except OSError:
    s = None
want(s == want_seen, "library.seen on the Mac's side: %r" % (s[:200] if s is not None else None))
def md5(b):
    return hashlib.md5(b).hexdigest()
def srcb(n):
    return open("%s/%s" % (src, n), "rb").read()
files = {"video/Serie/Folge 10.webm": srcb("vp9.webm"), "video/Serie/Folge 2.mkv": srcb("hevc.mkv"),
         "video/Clip.mp4": srcb("h264.mp4") + bytes(4096), "video/liesmich.txt": (text + "\n").encode(),
         "video/Waehrend.webm": srcb("vp9.webm"), "video/Spaeter.webm": srcb("vp9.webm"),
         "audio/Musik.webm": srcb("snd.webm"), "audio/Lied.opus": srcb("song.opus"), "bilder/Bild.png": srcb("bild.png")}
exp = set("d " + x for x in ("video", "audio", "bilder", "video/Serie"))
exp |= set("f %s %d %s" % (k, len(v), md5(v)) for k, v in files.items())
got = set(x.rstrip("\n") for x in open(tree, errors="replace") if x.strip())
for x in sorted(got - exp)[:5]:
    bad.append("in the library's root, not the program's (or not its bytes): " + x)
for x in sorted(exp - got)[:5]:
    bad.append("missing in the library's root: " + x)
for name in list(probed) + ["bilder/Bild.png"]:
    l = [x for x in lines if x.startswith("LIBPS3 PROBED %s " % name) or x.startswith("LIBPS3 LISTED %s " % name)]
    if l:
        d = kv(l[0])
        print("%s: %s after %s looks, %s bytes, playable %s%s" % (name, "probed" if "PROBED" in l[0] else "listed",
              d.get("after"), d.get("size"), d.get("playable"), (", " + l[0].split(" format=")[1][:60]) if " format=" in l[0] else ""))
for x in ("HOLD ", "CHANGED ", "QUIET ", "OPENED video", "RESTART ", "DONE "):
    l = [y for y in lines if y.startswith("LIBPS3 " + x)]
    if l:
        print(l[0][7:170])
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
CFG="$R/library-test-config.yml"
[ -f "$SRC_CFG" ] || fail "no $SRC_CFG"
awk '
  /^[A-Za-z]/ { sect = $0 }
  sect == "Audio:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  sect == "Audio:" && /^  Master Volume:/ { print "  Master Volume: 0"; next }
  sect == "Video:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  { print }' "$SRC_CFG" > "$CFG"
grep -q 'Exit RPCS3 when process finishes: true' "$CFG" || fail "$CFG does not end RPCS3 with the program"
# the library from nothing: no root, no seen file (this home's own files); the media to copy in
rm -rf "$LIBROOT"
rm -f "$USR/library.seen" "$USR/library.seen.tmp"
rm -rf "$USR/libsrc"
mkdir -p "$USR/libsrc" "$R/dev_hdd0/tmp/teemp"
for f in $SOURCES; do cp -f "$ML/$f" "$USR/libsrc/$f" || fail "copying $f into $USR/libsrc"; done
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
cp "$LOGF" "$O/lib-log.txt"
[ $ended -eq 1 ] || { grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10; tail -5 "$O/lib-log.txt"; fail "no \"TEEMP RUN END\" within $LIMIT s"; }

# the Mac's side: library.seen (in the data folder the program named) and the library's tree
data=$(sed -n 's/.*LIBPS3 START root=[^ ]* data=\([^ ]*\) .*/\1/p' "$O/lib-log.txt" | head -1)
case "$data" in /dev_hdd0/*) ;; *) fail "the program's data folder is not on dev_hdd0: \"$data\"" ;; esac
rm -f "$O/seen.txt"
cp "$R$data/library.seen" "$O/seen.txt" 2> /dev/null || : > "$O/seen.txt"
python3 -I - "$LIBROOT" > "$O/tree.txt" <<'EOF' || fail "listing the library's root"
import hashlib, os, sys
root = sys.argv[1]
out = []
for d, dirs, files in os.walk(root):
    rel = os.path.relpath(d, root)
    for n in dirs:
        out.append("d " + os.path.normpath(os.path.join(rel, n)))
    for n in files:
        p = os.path.join(d, n)
        b = open(p, "rb").read()
        out.append("f %s %d %s" % (os.path.normpath(os.path.join(rel, n)), len(b), hashlib.md5(b).hexdigest()))
print("\n".join(sorted(out)))
EOF
grep -E 'LIBPS3 (FOLDERS|SEEN|PROBED|LISTED|LEFTOUT|ORDER|NEWS|OPENED|HOLD|CHANGED|QUIET|STOP|TREE|RESTART|FAULT|DONE)|library: (first look|stopped)|TEEMP RUN END' \
  "$O/lib-log.txt" | cut -c1-200

# ---- the verdict, after the planted faults ----------------------------------------------------------------------------
G="$O/lib-log.txt"
planted() {       # planted NAME WHAT PERL: the fault in a copy of the log, the seen file or the tree must be refused
  local log="$G" seen="$O/seen.txt" tree="$O/tree.txt" src
  case "$2" in log) src=$G ;; seen) src=$seen ;; tree) src=$tree ;; esac
  perl -pe "$3" "$src" > "$O/planted.txt"
  cmp -s "$src" "$O/planted.txt" && fail "planted fault '$1' changed nothing"
  case "$2" in log) log="$O/planted.txt" ;; seen) seen="$O/planted.txt" ;; tree) tree="$O/planted.txt" ;; esac
  if check_all "$log" "$seen" "$tree" > /dev/null 2>&1; then fail "the checker let a planted fault through: $1"; fi
  echo "planted fault refused: $1"
}
planted "a growing file probed" log 's/(GROWING video\/Serie\/Folge 10\.webm piece=2\/4 .* probed=)0/${1}1/'
planted "probed a look late" log 's/(PROBED video\/Serie\/Folge 2\.mkv after=)[0-9]+/${1}3/'
planted "a probe unlike the demuxer's" log 's/(PROBED audio\/Lied\.opus .* same=)1/${1}0/'
planted "an opened file still new" log 's/(OPENED video\/Serie\/Folge 2\.mkv new_before=1 new_after=)0/${1}1/'
planted "a look while held" log 's/looks_during=0/looks_during=1/'
planted "a folder not made" log 's/(FOLDERS .* audio=)1/${1}0/'
planted "the thread not stopped" log '$_ = "" if /library: stopped$/'
planted "the restart forgot the opened file" log 's/opened_new=0/opened_new=1/'
planted "the order of numbers as text" log 's/2 items: Folge 2\.mkv, Folge 10\.webm/2 items: Folge 10.webm, Folge 2.mkv/'
planted "a fault the program found" log 's/^(.*)LIBPS3 DONE/$1LIBPS3 FAULT planted\n$1LIBPS3 DONE/'
planted "the opened path not in library.seen" seen '$_ = "" if /^video\/Serie\/Folge 2\.mkv$/'
planted "a file of the library's own in the root" tree 's/^(d audio)$/$1\nf video\/.library.tmp 12 0123456789abcdef0123456789abcdef/'
planted "a file's bytes changed" tree 's/^(f audio\/Lied\.opus [0-9]+ )[0-9a-f]/${1}x/'
check_all "$G" "$O/seen.txt" "$O/tree.txt" || fail "the run (log: $G)"
echo "LIBRARY RPCS3 OK"
