#!/bin/bash
# rpcs3_play.sh - gate G4 of leaf 1.6 and of V0.0.2's leaf 2.3: the playback engine on the PS3's PPU and SPEs, in RPCS3
# (never on the console). Runs the test program of ps3_build.sh (ps3/play_ps3.c: the engine with TEE VP9 and TEE HEVC
# on the SPEs, the sound decoded on the PPU into the audio port, no renderer) on short test media cut from mkmedia.sh's
# and G1's (stream copy, ffmpeg, into ~/Library/Caches/tee-player-media/playback), played in this order (V0.0.2; the
# program's list says why - newlib's heap, a fresh one for the largest VP9 set-up, VP9 before HEVC):
#   short_vp9_1440.webm   (V0.0.2) VP9 2560 x 1440 + Opus, 3 s, from webm_vp9_opus.webm   (the VP9 set-up up to 1440p;
#                         3 s: RPCS3 shows about 20 of its 60 pictures a second, and 2 s showed 39, one short of the
#                         40 before the seek)
#   short_vp9_opus.webm   VP9 854 x 480 + Opus, 3 s, from fmp4_dense.mp4        (the VP9 set-up up to 1080p)
#   short_hevc_1440.mkv   (V0.0.2) HEVC 2560 x 1440 + AAC 5.1, 4 s, from mkv_hevc_aac51.mkv (the HEVC set-up up to 1440p;
#                         4 s: the first HEVC file waits about 1 s for RPCS3's SPU recompiler, and 2 s showed 30 of
#                         its 60 pictures, too few for the seek after 40 - the program seeks at 3/5 of a file then)
#   short_hevc_aac.mkv    HEVC 1280 x 720 + AAC, 3 s, from mkv_dense.mkv        (the HEVC set-up up to 1080p)
#   late_vp9_1440.webm    (V0.0.2) a copy of short_vp9_1440.webm, after the HEVC files (VP9's largest set-up on a heap
#                         other decoders have split)
#   short_snd.webm        (V0.0.2) sound only: Opus in WebM, 3 s (webm_audio_only.webm)
#   short_opus.opus       (V0.0.2) sound only: Ogg Opus, 3 s, from G1's pbsnd_opus_st.webm, with a title
# The media go into RPCS3's /dev_hdd0/tmp/teemp/media of this test's HOME, and (RPCS3 may empty /dev_hdd0/tmp at boot)
# also into /dev_hdd0/game/TEEM00001/USRDIR/media, which the program takes when the first is empty. Checked in its log
# (/dev_hdd0/tmp/teemp/log.txt):
#   - every file ended (END <name> ENDED, order=ok, at most 3 pictures held then), "PLAYPS3 DONE files=7 ended=7",
#     every one closed with no picture held (no "still held" from the decoder layer), the last line "TEEMP RUN END: OK";
#   - the files with a picture: pictures in order, and every PIC line's MD5 (the first 40 pictures and the first 10
#     after the seek) equal to ffmpeg's for that pts (refs.sh); at least 30 of them per file; the seek to the middle
#     landed on the reference's first picture at or after the target; sound_only=0, a decoder;
#   - (V0.0.2) the decoders' set-ups (vdec.c's plan) took their first step - the more picture buffers fit in the PS3's
#     memory: VP9 13 up to 1440p (on the fresh heap) and 16 up to 1080p, HEVC 20 up to 1440p and 24 up to 1080p, each
#     with the 16 MB reserve free beside it; their memory logged ("vdec: ... set-up ... MB = pictures ... MB + ... MB
#     beside them"); late_vp9_1440.webm its first step too, or V0.0.1's set-up (10 pictures, the plan's last step)
#     when every step before it was refused for memory ("... with the reserve held): no memory ...", "not even 16 MB
#     free", "no picture block") - never for a test's refusal; the program's MEM lines printed with each file;
#   - (V0.0.2) the sound-only files: sound_only=1, no picture from mp_player_frame (pictures=0), no decoder (decoder=0,
#     no "vdec:" line between their open and close but the one that gives the picture block back: short_snd.webm, the
#     first after the files with a picture, must give it back); the seek after 1 s landed at its target (the position
#     heard then at most 100 ms after it); the title (refs.sh's .tags);
#   - the sound decoded and played in every file: the sound's clock (SOUND lines) went on by at least 1 s per file with
#     the stream let out (gate=1), and it led the clock (lead=2) at some point.
# The checker first refuses planted faults in a copy of the log (an MD5 changed, a landing one picture late, a file not
# ended, the sound's clock standing, a sound-only file with a picture, the fresh heap's 1440p set-up and the 1080p HEVC
# set-up fallen back, late_vp9_1440.webm's set-up fallen back with no reason for it, a sound-only seek landing late,
# a decoder in a sound-only file, the picture block kept for a sound-only file).
# One RPCS3 at a time on this Mac: ~/Library/Caches/tee-player-rpcs3.lock (always given back: a trap).
# RPCS3 that freezes its emulation (its SPU recompiler's own fault - "Emulation has been frozen" in its log) is
# stopped at once and the run made once more, the whole of it; a second freeze fails.
# RPCS3 (~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app or $RPCS3_APP) runs with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/player-playback-home (cloned once from cabac-test-home), and a config made from its
# test-config.yml: sound renderer Null and master volume 0 (silent; the audio port still runs at 48 kHz), video renderer
# Null, RPCS3 ends with the program. Verdict: "PLAYBACK RPCS3 OK", else "PLAYBACK RPCS3 FAILED: <why>" (exit 1).
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE="$HOME/Library/Caches/tee-rpcs3-tests"
H="$BASE/player-playback-home"
R="$H/Library/Application Support/rpcs3"
C="$H/Library/Caches/rpcs3"
LOGF="$R/dev_hdd0/tmp/teemp/log.txt"
LOCK="$HOME/Library/Caches/tee-player-rpcs3.lock"
M="$HOME/Library/Caches/tee-player-media"
MS="$M/playback"
B="$HERE/build"
O="$B/rpcs3"
SELF="$B/ps3/play-ps3.self"
LIMIT=${RPCS3_LIMIT:-1200}
FILES="short_vp9_1440.webm short_vp9_opus.webm short_hevc_1440.mkv short_hevc_aac.mkv late_vp9_1440.webm short_snd.webm
short_opus.opus"
VFILES="short_vp9_1440.webm short_vp9_opus.webm short_hevc_1440.mkv short_hevc_aac.mkv late_vp9_1440.webm"
SFILES="short_snd.webm short_opus.opus"
fail() { echo "PLAYBACK RPCS3 FAILED: $*"; exit 1; }

# ---- the program and the media ------------------------------------------------------------------------------------
sh "$HERE/ps3_build.sh" > "$B/rpcs3-build.txt" 2>&1
tail -1 "$B/rpcs3-build.txt" | grep -qx 'PLAYBACK PS3 BUILD OK' || { tail -5 "$B/rpcs3-build.txt"; fail "the PS3 build (ps3_build.sh)"; }
[ -s "$SELF" ] || fail "no $SELF"
[ -x "$APP" ] || fail "no RPCS3 at $APP"
mkdir -p "$MS" "$O"
FF="ffmpeg -nostdin -hide_banner -loglevel error -y"
if [ ! -s "$MS/short_vp9_opus.webm" ] || [ "$M/fmp4_dense.mp4" -nt "$MS/short_vp9_opus.webm" ]; then
  $FF -i "$M/fmp4_dense.mp4" -map 0:v:0 -map 0:a:0 -c copy -t 3 "$MS/short_vp9_opus.webm" || fail "cutting short_vp9_opus.webm"
fi
if [ ! -s "$MS/short_hevc_aac.mkv" ] || [ "$M/mkv_dense.mkv" -nt "$MS/short_hevc_aac.mkv" ]; then
  $FF -i "$M/mkv_dense.mkv" -map 0:v:0 -map 0:a:0 -c copy -t 3 "$MS/short_hevc_aac.mkv" || fail "cutting short_hevc_aac.mkv"
fi
dur_ms() { ffprobe -v error -show_entries format=duration -of csv=p=0 "$1" 2> /dev/null | awk '{ printf "%d", $1 * 1000 }'; }
if [ ! -s "$MS/short_vp9_1440.webm" ] || [ "$M/webm_vp9_opus.webm" -nt "$MS/short_vp9_1440.webm" ] ||
   [ "$(dur_ms "$MS/short_vp9_1440.webm")" -lt 2900 ]; then
  $FF -i "$M/webm_vp9_opus.webm" -map 0:v:0 -map 0:a:0 -c copy -t 3 "$MS/short_vp9_1440.webm" || fail "cutting short_vp9_1440.webm"
fi
if [ ! -s "$MS/late_vp9_1440.webm" ] || [ "$MS/short_vp9_1440.webm" -nt "$MS/late_vp9_1440.webm" ]; then
  cp -f "$MS/short_vp9_1440.webm" "$MS/late_vp9_1440.webm" || fail "copying late_vp9_1440.webm"
fi
if [ ! -s "$MS/short_hevc_1440.mkv" ] || [ "$M/mkv_hevc_aac51.mkv" -nt "$MS/short_hevc_1440.mkv" ] ||
   [ "$(dur_ms "$MS/short_hevc_1440.mkv")" -lt 3900 ]; then
  $FF -i "$M/mkv_hevc_aac51.mkv" -map 0:v:0 -map 0:a:0 -c copy -t 4 "$MS/short_hevc_1440.mkv" || fail "cutting short_hevc_1440.mkv"
fi
if [ ! -s "$MS/short_snd.webm" ] || [ "$M/webm_audio_only.webm" -nt "$MS/short_snd.webm" ]; then
  cp -f "$M/webm_audio_only.webm" "$MS/short_snd.webm" || fail "copying short_snd.webm"
fi
[ -s "$MS/pbsnd_opus_st.webm" ] || fail "no $MS/pbsnd_opus_st.webm (G1: make -s -C player/tests/playback check makes it)"
if [ ! -s "$MS/short_opus.opus" ] || [ "$MS/pbsnd_opus_st.webm" -nt "$MS/short_opus.opus" ]; then
  $FF -i "$MS/pbsnd_opus_st.webm" -map 0:a:0 -c copy -t 3 -metadata title="Ogg Opus im RPCS3" -f ogg "$MS/short_opus.opus" ||
    fail "making short_opus.opus"
fi
REFS=$(sh "$HERE/refs.sh" "$MS" 2> "$B/rpcs3-refs.txt" | tail -1)
for f in $VFILES; do [ -s "$REFS/$f.vref" ] || fail "no reference for $f (refs.sh)"; done
for f in $SFILES; do [ -s "$REFS/$f.sound" ] && [ -s "$REFS/$f.tags" ] || fail "no sound reference for $f (refs.sh)"; done

# ---- the checker ---------------------------------------------------------------------------------------------------
check_log() {     # check_log LOG -> prints its findings; returns 1 on a fault
  python3 -I - "$1" "$REFS" "$VFILES" "$SFILES" <<'EOF'
import re, sys
log, refs = sys.argv[1], sys.argv[2]
vfiles, sfiles = sys.argv[3].split(), sys.argv[4].split()
files = vfiles + sfiles
body = []
for line in open(log, errors="replace"):
    m = re.match(r"^[0-9:]{8} \+ *[0-9]+\.[0-9]{3}  (.*)$", line.rstrip("\n"))
    body.append(m.group(1) if m else line.rstrip("\n"))
bad = []
def ref_of(name):
    r = []
    for l in open("%s/%s.vref" % (refs, name)):
        if l.startswith("#"):
            continue
        a, b = l.split()
        r.append((int(a), b))
    return r
def lines_of(name):
    """the log lines from the file's open to its CLOSE"""
    out, on = [], False
    for l in body:
        if l.startswith("player: open ") and l.split(" ")[2].rstrip(":").endswith("/" + name):
            on = True
        if on:
            out.append(l)
        if l == "CLOSE %s" % name:
            on = False
    return out
want_done = "PLAYPS3 DONE files=%d ended=%d" % (len(files), len(files))
if not any(l.startswith(want_done) for l in body):
    bad.append("no \"%s\"" % want_done)
last = [l for l in body if l.strip()][-1] if body else ""
if not last.startswith("TEEMP RUN END: OK"):
    bad.append("the last line is not \"TEEMP RUN END: OK\": %s" % last[:100])
# the set-ups each medium with a picture must take: codec, size class, the pictures of vdec.c's first step, V0.0.1's
# pictures (the plan's last step) where a refusal for memory may lead to it (late_vp9_1440.webm), else None
setups = {"short_vp9_1440.webm": ("VP9", "2560 x 1440", 13, None), "short_vp9_opus.webm": ("VP9", "1920 x 1080", 16, None),
          "short_hevc_1440.mkv": ("HEVC", "2560 x 1440", 20, None), "short_hevc_aac.mkv": ("HEVC", "1920 x 1080", 24, None),
          "late_vp9_1440.webm": ("VP9", "2560 x 1440", 13, 10)}
# a step refused for memory (vdec_vp9.c / vdec_hevc.c), and one refused by the step-down test's hook (never on the PS3)
memory_refusal = re.compile(r"vdec: (?:(VP9|HEVC) set-up with ([0-9]+) pictures(?: \([0-9.]+ \+ [0-9.]+ MB\): not even "
                            r"16 MB free|: no picture block of [0-9.]+ MB beside 16 MB free) - the next|(?:tvp9|thevc)_open "
                            r"\([0-9]+ x [0-9]+, ([0-9]+) pictures, [0-9.]+ \+ [0-9.]+ MB, with the reserve held\): no memory)")
for name in files:
    snd = name in sfiles
    mine = lines_of(name)
    end = [l for l in body if l.startswith("END %s " % name)]
    held = re.search(r" held=([0-9]+) ", end[-1]) if end else None
    if not end or " ENDED " not in end[-1] or "order=ok" not in end[-1] or not held or int(held.group(1)) > 3:
        bad.append("%s: not ended in order with at most 3 pictures held: %s" % (name, end[-1] if end else "no END line"))
    fields = dict(kv.split("=", 1) for kv in end[-1].split()[2:] if "=" in kv) if end else {}
    if not any(l == "CLOSE %s" % name for l in body):
        bad.append("%s: not closed" % name)
    seek = [l.split() for l in body if l.startswith("SEEK %s " % name)]
    pics = [l.split() for l in body if l.startswith("PIC %s " % name)]
    eq = 0
    setup = "-"
    if not snd:
        ref = ref_of(name)
        def near(p):
            best = min(ref, key=lambda r: abs(r[0] - p))
            return best if abs(best[0] - p) <= 500 else None
        for f in pics:
            r = near(int(f[3]))
            if r is None:
                bad.append("%s: picture %s us is none of the reference's" % (name, f[3]))
            elif r[1] != f[4]:
                bad.append("%s: picture %s us has MD5 %s, ffmpeg %s" % (name, f[3], f[4], r[1]))
            else:
                eq += 1
        if eq < 30:
            bad.append("%s: only %d pictures with ffmpeg's MD5" % (name, eq))
        if not seek:
            bad.append("%s: no seek" % name)
        else:
            target, landed = int(seek[-1][2]), int(seek[-1][3])
            want = [p for p, m in ref if p >= target]
            if not want or abs(landed - want[0]) > 500:
                bad.append("%s: the seek to %d us landed at %d us, the reference's first picture at or after it is %s" %
                           (name, target, landed, want[0] if want else "none"))
        if fields.get("sound_only") != "0" or fields.get("decoder") != "1":
            bad.append("%s: sound_only=%s decoder=%s - a file with a picture plays it with a decoder" %
                       (name, fields.get("sound_only"), fields.get("decoder")))
        codec, size, pictures, v001 = setups[name]
        su = [l for l in mine if l.startswith("vdec: %s set-up for %s: " % (codec, size))]
        m = re.match(r"vdec: \S+ set-up for [0-9]+ x [0-9]+: ([0-9]+) pictures \(step ([0-9]+) of ([0-9]+);.*: "
                     r"([0-9.]+) MB = pictures ([0-9.]+) MB \+ ([0-9.]+) MB beside them; 16 MB (stayed free beside it|"
                     r"not held \(V0.0.1's set-up\))$", su[-1]) if su else None
        # the steps refused before the one taken: (the line, the pictures it names when refused for memory, else None)
        refused = []
        for r in mine:
            if (r.startswith("vdec: ") and r.endswith(" - the next")) or re.match(r"vdec: (tvp9|thevc)_open ", r):
                x = memory_refusal.match(r)
                refused.append((r, int(x.group(2) or x.group(3)) if x else None))
        tests = [r for r in mine if "refused (a test)" in r]
        step = int(m.group(2)) if m else 0
        first = bool(m) and int(m.group(1)) == pictures and step == 1 and m.group(7).startswith("stayed")
        # V0.0.1's set-up (the plan's last step, the reserve not held) after every step before it was refused for
        # memory, the first of them the first step's pictures
        fallback = (bool(m) and v001 is not None and int(m.group(1)) == v001 and step > 1 and step == int(m.group(3))
                    and m.group(7).startswith("not held") and len(refused) == step - 1
                    and all(n is not None for _, n in refused) and refused[0][1] == pictures)
        if tests:
            bad.append("%s: a step refused by the test hook on the PS3: %s" % (name, tests[0][:120]))
        if not su or len(su) != 1:
            bad.append("%s: %d %s set-up lines for %s (want one)" % (name, len(su), codec, size))
        if not first and not fallback:
            bad.append("%s: the %s set-up for %s did not take %d pictures with the reserve free%s (its line: %s; "
                       "refused before it: %s)" % (name, codec, size, pictures,
                       " nor V0.0.1's %d after refusals for memory" % v001 if v001 else "",
                       su[-1][:160] if su else "none", " | ".join(r[:120] for r, _ in refused) or "none"))
        elif first and refused:
            bad.append("%s: the first step taken, yet refusals logged: %s" % (name, refused[0][0][:120]))
        else:
            setup = "%s %s pictures (step %d of %s), %s MB (%s + %s)%s" % (
                codec, m.group(1), step, m.group(3), m.group(4), m.group(5), m.group(6),
                "" if first else "; refused for memory before: " + " | ".join(r[6:110] for r, _ in refused))
        mem = [l.split(" ", 3) for l in body if l.startswith("MEM ") and len(l.split(" ", 3)) == 4 and
               l.split(" ", 3)[2] == name]
        setup += "".join("; MEM %s %s" % (x[1], x[3]) for x in mem)
    else:
        if pics:
            bad.append("%s: %d PIC lines - sound only shows no picture" % (name, len(pics)))
        if fields.get("sound_only") != "1" or fields.get("pictures") != "0" or fields.get("decoder") != "0":
            bad.append("%s: sound_only=%s pictures=%s decoder=%s - sound only: 1, 0, 0" %
                       (name, fields.get("sound_only"), fields.get("pictures"), fields.get("decoder")))
        # (the picture block a decoder before kept goes back to the system: vdec_picture_block_trim, no decoder)
        give_back = "goes back to the system (a sound-only file needs none)"
        vd = [l for l in mine if (l.startswith("vdec:") and give_back not in l) or l.startswith("tee_vp9") or
              l.startswith("tee_hevc")]
        if vd:
            bad.append("%s: a video decoder in a sound-only file: %s" % (name, vd[0][:100]))
        if name == sfiles[0] and not any(give_back in l for l in mine):
            bad.append("%s: the picture block the files with a picture kept did not go back to the system" % name)
        if not seek:
            bad.append("%s: no seek" % name)
        else:
            target, heard = int(seek[-1][2]), int(seek[-1][3])
            if not (target <= heard <= target + 100000):
                bad.append("%s: the seek to %d us: the sound heard from %d us (%+d us)" % (name, target, heard,
                                                                                            heard - target))
        want_title = "-"
        for l in open("%s/%s.tags" % (refs, name), errors="replace"):
            if l.startswith("title="):
                want_title = l[6:].strip() or "-"
        want_title = want_title.replace(" ", "_")[:63]
        if fields.get("title") != want_title:
            bad.append("%s: the title %s, ffmpeg's %s" % (name, fields.get("title"), want_title))
    sl = [dict(kv.split("=") for kv in l.split()[2:]) for l in body if l.startswith("SOUND %s " % name)]
    clocks = [int(x["clock"]) for x in sl if int(x["clock"]) >= 0 and x.get("gate") == "1"]
    if len(clocks) < 2 or max(clocks) - min(clocks) < 1000000:
        bad.append("%s: the sound's clock went on by %s (want >= 1 s with the stream let out)" %
                   (name, "%.2f s" % ((max(clocks) - min(clocks)) / 1e6) if clocks else "nothing"))
    if not any(x.get("lead") == "2" for x in sl):
        bad.append("%s: the sound never led the clock" % name)
    print("%s: %s, %s, seek %s, sound clock %s%s" % (
        name, "sound only" if snd else "%d pictures with ffmpeg's MD5" % eq, end[-1].split(" ", 2)[2] if end else "-",
        "%s -> %s us" % (seek[-1][2], seek[-1][3]) if seek else "-",
        "%.2f .. %.2f s" % (min(clocks) / 1e6, max(clocks) / 1e6) if clocks else "-",
        "" if snd else "; set-up: " + setup))
if any("still held" in l for l in body):
    bad.append("a decoder was closed with pictures held: " + [l for l in body if "still held" in l][0][:100])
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
CFG="$R/playback-test-config.yml"
[ -f "$SRC_CFG" ] || fail "no $SRC_CFG"
awk '
  /^[A-Za-z]/ { sect = $0 }
  sect == "Audio:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  sect == "Audio:" && /^  Master Volume:/ { print "  Master Volume: 0"; next }
  sect == "Audio:" && /^  Enable Buffering:/ { print "  Enable Buffering: false"; next }
  sect == "Video:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
  { print }' "$SRC_CFG" > "$CFG"
grep -q 'Exit RPCS3 when process finishes: true' "$CFG" || fail "$CFG does not end RPCS3 with the program"
for d in "$R/dev_hdd0/tmp/teemp/media" "$R/dev_hdd0/game/TEEM00001/USRDIR/media"; do
  mkdir -p "$d"
  for f in $FILES; do cp -f "$MS/$f" "$d/$f" || fail "copying $f into $d"; done
done
# One run of the program in RPCS3: ended (the log's end line), exited (RPCS3 ended by itself), frozen (RPCS3 froze its
# emulation - "Emulation has been frozen" in its own log: on 3 Dec 2026 its SPU recompiler built one function on two
# SPU threads at once and the host ran an illegal instruction in the code it made; the program had played 2 files)
run_rpcs3() {
  [ -f "$LOGF" ] && mv "$LOGF" "$LOGF.before"
  : > "$C/TTY.log" 2> /dev/null || true
  rm -f "$C/RPCS3.log"
  T0=$(date +%s)
  HOME="$H" "$APP" --no-gui --config "$CFG" "$SELF" > "$O/rpcs3-stdout.txt" 2>&1 &
  PID=$!
  echo "RPCS3 pid $PID ($(basename "$SELF")), up to $LIMIT s"
  ended=0 exited=0 frozen=0
  while [ $(( $(date +%s) - T0 )) -lt "$LIMIT" ]; do
    if ! kill -0 "$PID" 2> /dev/null; then exited=1; break; fi
    if [ -f "$LOGF" ] && grep -q 'TEEMP RUN END' "$LOGF"; then
      ended=1
      for _ in $(seq 1 20); do kill -0 "$PID" 2> /dev/null || { exited=1; break; }; sleep 1; done
      break
    fi
    if grep -aq 'Emulation has been frozen' "$C/RPCS3.log" 2> /dev/null; then frozen=1; break; fi
    sleep 2
  done
  [ -f "$LOGF" ] && grep -q 'TEEMP RUN END' "$LOGF" && ended=1
  [ $exited -eq 1 ] || stop_rpcs3
  wait "$PID" 2> /dev/null
  PID=''
}
# A frozen emulation is RPCS3's own fault (the program's log stops mid-file, RPCS3's says why): the run is made once
# more (the whole of it, every check as before) - a second freeze fails the gate; RPCS3_RETRY=0: no second run
run_rpcs3
if [ $frozen -eq 1 ] && [ $ended -eq 0 ] && [ "${RPCS3_RETRY:-1}" != 0 ]; then
  echo "RPCS3 froze its emulation after $(( $(date +%s) - T0 )) s - once more; its fatal lines:"
  grep -aE '^·F ' "$C/RPCS3.log" 2> /dev/null | head -3 | cut -c1-200
  grep -aE '^Illegal|^Emu Thread' "$C/RPCS3.log" 2> /dev/null | head -2 | cut -c1-200
  cp "$C/RPCS3.log" "$O/RPCS3-frozen.log" 2> /dev/null || true
  run_rpcs3
fi
rmdir "$LOCK" 2> /dev/null
locked=0
echo "RPCS3 ran $(( $(date +%s) - T0 )) s; the end line: $([ $ended -eq 1 ] && echo yes || echo no); RPCS3 ended by itself: $([ $exited -eq 1 ] && echo yes || echo no)$([ $frozen -eq 1 ] && echo "; RPCS3 FROZE its emulation")"
cp "$C/RPCS3.log" "$O/RPCS3.log" 2> /dev/null || true
[ -f "$LOGF" ] || { grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10; fail "no log $LOGF"; }
cp "$LOGF" "$O/play-log.txt"
grep -E 'PLAYPS3|^.{20}(END|SEEK|CLOSE) |vdec: TEE|player: (open|seek|the end|failed)|TEEMP RUN END' "$O/play-log.txt" | cut -c1-200
[ $ended -eq 1 ] || { grep -aE '^·[EF] ' "$O/RPCS3.log" 2> /dev/null | tail -10
  [ $frozen -eq 1 ] && fail "RPCS3 froze its emulation (its log: $O/RPCS3.log)"; fail "no \"TEEMP RUN END\" within $LIMIT s"; }

# ---- the verdict, after the planted faults ----------------------------------------------------------------------------
G="$O/play-log.txt"
planted() {       # planted NAME PERL: the fault in a copy must be refused
  perl -pe "$2" "$G" > "$O/planted.txt"
  cmp -s "$G" "$O/planted.txt" && fail "planted fault '$1' changed nothing"
  if check_log "$O/planted.txt" > /dev/null 2>&1; then fail "the checker let a planted fault through: $1"; fi
  echo "planted fault refused: $1"
}
planted "an MD5 changed" 's/(PIC short_hevc_aac\.mkv 3 [0-9]+ )([0-9a-f])/$1 . ($2 eq "0" ? "1" : "0")/e'
planted "the landing one picture late" 's/^(.*SEEK short_vp9_opus\.webm [0-9]+ )([0-9]+)$/$1 . ($2 + 16683)/e'
planted "a file not ended" 's/(END short_hevc_aac\.mkv )ENDED/$1STOPPED/'
planted "the sound's clock standing" 's/(SOUND short_vp9_opus\.webm clock=)[0-9]+/${1}1000000/'
planted "a sound-only file with a picture" 's/(END short_opus\.opus .* pictures=)0/${1}1/'
planted "the fresh heap's 1440p VP9 set-up fell back" \
  'if (!$d && s/(VP9 set-up for 2560 x 1440: 13 pictures \(step )1 of/${1}2 of/) { $d = 1 }'
planted "the 1080p HEVC set-up fell back" 's/(HEVC set-up for 1920 x 1080: 24 pictures \(step )1 of/${1}2 of/'
# late_vp9_1440.webm's set-up as V0.0.1's with no refusal for memory before it: its refusal lines gone when it fell
# back, else its line (the second 1440p VP9 one) made V0.0.1's
planted "late_vp9_1440.webm's set-up fallen back with no reason" \
  'if (/vdec: (tvp9_open \(2560 x 1440, 13 pictures|VP9 set-up with 13 pictures)/) { $_ = "" }
   elsif (/VP9 set-up for 2560 x 1440: 13 pictures \(step 1 of/ && ++$k == 2) {
     s/13 pictures \(step 1 of/10 pictures (step 2 of/; s/16 MB stayed free beside it/16 MB not held (V0.0.1\x27s set-up)/ }'
planted "a sound-only seek landing late" 's/^(.*SEEK short_snd\.webm [0-9]+ )([0-9]+)$/$1 . ($2 + 200000)/e'
planted "a decoder in a sound-only file" 's/(END short_snd\.webm .* decoder=)0/${1}1/'
planted "the picture block kept for a sound-only file" '$_ = "" if /goes back to the system \(a sound-only file needs none\)/'
check_log "$G" || fail "the run (log: $G)"
echo "PLAYBACK RPCS3 OK"
