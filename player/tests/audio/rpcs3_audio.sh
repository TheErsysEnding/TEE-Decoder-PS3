#!/bin/bash
# rpcs3_audio.sh - G6: the sound part on the PS3's real audio port, in RPCS3 (never on the console). Runs the test
# program of ps3_build.sh (tests/audio/ps3/main.c: 10 s of a 44.1 kHz stream resampled to 48 kHz plus the UI sounds
# through the mixer and src/plat/ps3/audio_out.c, then the embedded Opus / AAC packets decoded on the PPU) and checks:
#   - its log ends with "AUDIO RUN END: OK";
#   - the RESULT line: at least 1800 blocks filled in the 10 s (48 kHz / 256 = 187.5 a second), no underrun, the
#     stream clock's rate against mp_time_us 1.000 within 0.2 % (a least-squares line through 150+ readings, one every
#     50 ms after the first second), the UI sounds started;
#   - RPCS3's log: its audio backend (the line is shown) and no cellAudio error;
#   - the PPU's decode equals the Mac's within the 16-bit conformance limits (ppu_compare: same frames, rate,
#     channels, skipped frames, RMS / max difference).
# Leaf 2.5 G7: then an MP3, a FLAC and an Ogg Vorbis file (ppu_play.h; mkaudio.sh's, copied to the PS3's
# /dev_hdd0/teempaudio_in) are read by the demuxer and decoded by mp_adec on the PPU into the audio port, each in
# real time through a stream of its own: their PLAY lines must show no underrun of the device and no block the stream
# could not fill while sound was to come, no broken packet, the decode time a second of sound (RPCS3's PPU - the
# console's comes later); ppu_compare: the same frames, rate and channels as the Mac's decode of the file, FLAC's
# samples equal, MP3's and Vorbis' within the 16-bit conformance limits.
# Prints "AUDIO RPCS3 OK" last only when all of it holds, else "AUDIO RPCS3 FAILED: <why>" (exit 1).
#
# RPCS3: ~/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app (RPCS3_APP overrides) with a HOME of its own,
# ~/Library/Caches/tee-rpcs3-tests/player-audio-home - cloned once from cabac-test-home (firmware installed) - and its
# own config audio-test-config.yml made from that home's test-config.yml: audio renderer "Null" and master volume 0
# (silent, as all of TEE's RPCS3 tests; buffering off - the Null backend has none and says so as an error), video
# renderer "Null" (no window), RPCS3 ends with the app. The user's RPCS3
# settings stay untouched. One RPCS3 at a time on this Mac: the lock ~/Library/Caches/tee-player-rpcs3.lock is
# waited for and always given back (trap). RPCS3's times say nothing about the console's.

# (the checks run it as "sh rpcs3_audio.sh": go on under bash, once)
if [ -z "${TPA_BASH:-}" ]; then export TPA_BASH=1; exec /bin/bash "$0" "$@"; fi
unset TPA_BASH
set -uo pipefail

here=$(cd "$(dirname "$0")" && pwd)
APP=${RPCS3_APP:-$HOME/Desktop/CLAUDE-CODE/PS3/RPCS3/RPCS3.app/Contents/MacOS/rpcs3}
BASE=$HOME/Library/Caches/tee-rpcs3-tests
H=$BASE/player-audio-home
R="$H/Library/Application Support/rpcs3"
C="$H/Library/Caches/rpcs3"
OUT="$R/dev_hdd0/tmp/teempaudio"
LOCK=$HOME/Library/Caches/tee-player-rpcs3.lock
SELF=$here/build/ps3/audio_test.self
RES=$here/build/rpcs3
LIMIT=160
fail() { echo "AUDIO RPCS3 FAILED: $*"; exit 1; }

mkdir -p "$RES"
if ! sh "$here/ps3_build.sh" > "$RES/build.txt" 2>&1 || ! tail -1 "$RES/build.txt" | grep -q '^AUDIO PS3 BUILD OK$'; then
	tail -8 "$RES/build.txt"
	fail "the PS3 build (ps3_build.sh)"
fi
[ -x "$APP" ] || fail "no RPCS3 at $APP"

# one RPCS3 at a time on this Mac
PID=''
locked=0
cleanup() {
	if [ -n "$PID" ]; then
		pkill -P "$PID" 2> /dev/null || true
		kill "$PID" 2> /dev/null || true
		for _ in 1 2 3 4 5; do kill -0 "$PID" 2> /dev/null || break; sleep 1; done
		kill -9 "$PID" 2> /dev/null || true
		wait "$PID" 2> /dev/null || true
		PID=''
	fi
	[ $locked -eq 1 ] && rmdir "$LOCK" 2> /dev/null
	locked=0
}
trap cleanup EXIT
trap 'exit 130' INT TERM
until mkdir "$LOCK" 2> /dev/null; do sleep 5; done
locked=1

# RPCS3's home and config for this test
if [ ! -d "$R/dev_flash" ]; then
	[ -d "$BASE/cabac-test-home" ] || fail "no $BASE/cabac-test-home to clone"
	rm -rf "$H"
	cp -cR "$BASE/cabac-test-home" "$H" 2> /dev/null || cp -R "$BASE/cabac-test-home" "$H" || fail "cloning the RPCS3 home"
fi
SRC_CFG="$R/test-config.yml"
CFG="$R/audio-test-config.yml"
[ -f "$SRC_CFG" ] || fail "no $SRC_CFG"
awk '
	/^[A-Za-z]/ { sect = $0 }
	sect == "Audio:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
	sect == "Audio:" && /^  Master Volume:/ { print "  Master Volume: 0"; next }
	sect == "Audio:" && /^  Enable Buffering:/ { print "  Enable Buffering: false"; next }
	sect == "Video:" && /^  Renderer:/ { print "  Renderer: \"Null\""; next }
	{ print }' "$SRC_CFG" > "$CFG"
grep -q 'Exit RPCS3 when process finishes: true' "$CFG" || fail "$CFG does not end RPCS3 with the app"
[ "$(awk '/^Audio:/ { a = 1; next } /^[A-Za-z]/ { a = 0 } a && /^  Renderer: "Null"$/' "$CFG" | wc -l | tr -d ' ')" = 1 ] &&
[ "$(awk '/^Audio:/ { a = 1; next } /^[A-Za-z]/ { a = 0 } a && /^  Master Volume: 0$/' "$CFG" | wc -l | tr -d ' ')" = 1 ] ||
	fail "$CFG is not silent (audio renderer Null, master volume 0)"
rm -rf "$OUT"
: > "$C/TTY.log" 2> /dev/null || true
# leaf 2.5: the sound files the PPU reads and plays (mkaudio.sh's; made when missing)
MEDIA=$(sh "$here/mkmedia.sh")
sh "$here/../../tools/media/mkaudio.sh" > "$RES/mkaudio.txt" 2>&1 || { tail -5 "$RES/mkaudio.txt"; fail "mkaudio.sh"; }
# (not under /dev_hdd0/tmp: RPCS3 empties it when the app boots)
IN="$R/dev_hdd0/teempaudio_in"
rm -rf "$IN"
mkdir -p "$IN"
for f in $(grep -o '"snd_[^"]*"' "$here/ppu_play.h" | tr -d '"'); do
	cp "$MEDIA/$f" "$IN/" || fail "copying $f into RPCS3's /dev_hdd0"
done

T0=$(date +%s)
HOME="$H" "$APP" --no-gui --config "$CFG" "$SELF" > "$RES/rpcs3-stdout.txt" 2>&1 &
PID=$!
LOG="$OUT/audio.log"
ended=0
while [ $(( $(date +%s) - T0 )) -lt $LIMIT ]; do
	kill -0 "$PID" 2> /dev/null || break
	if [ -f "$LOG" ] && grep -q 'AUDIO RUN END' "$LOG"; then
		ended=1
		sleep 2                        # (the app ends by itself; RPCS3 may hang in its teardown)
		break
	fi
	sleep 1
done
[ -f "$LOG" ] && grep -q 'AUDIO RUN END' "$LOG" && ended=1
cleanup_rpcs3_ran=$(( $(date +%s) - T0 ))
if [ -n "$PID" ]; then
	pkill -P "$PID" 2> /dev/null || true
	kill "$PID" 2> /dev/null || true
	for _ in 1 2 3 4 5; do kill -0 "$PID" 2> /dev/null || break; sleep 1; done
	kill -9 "$PID" 2> /dev/null || true
	wait "$PID" 2> /dev/null || true
	PID=''
fi
rmdir "$LOCK" 2> /dev/null
locked=0
echo "RPCS3 ran ${cleanup_rpcs3_ran} s"
cp "$C/RPCS3.log" "$RES/RPCS3.log" 2> /dev/null || true
[ -f "$LOG" ] && cp "$LOG" "$RES/audio.log"
if [ $ended -ne 1 ]; then
	[ -f "$LOG" ] && tail -5 "$LOG"
	grep -aE '^·[EF] ' "$RES/RPCS3.log" 2> /dev/null | tail -10
	fail "no \"AUDIO RUN END\" within $LIMIT s"
fi
grep -E '^AUDIO (START|device|RESULT|t=(1|5|10)\.)|^DECODE|^PLAY|^AUDIO RUN END' "$RES/audio.log"

# RPCS3's audio backend and cellAudio's errors
backend=$(awk '/^Audio:/ { a = 1; next } /^[A-Za-z]/ { a = 0 } a && /Renderer|Provider|Master Volume|Buffering/' "$RES/RPCS3.log" | tr -s ' ' | tr '\n' ';')
echo "RPCS3's audio (its log's settings): $backend $(grep -acE 'cellAudio' "$RES/RPCS3.log") cellAudio lines"
aerr=$(grep -aE '^·[EF] .*cellAudio' "$RES/RPCS3.log" 2> /dev/null | head -3)
[ -z "$aerr" ] || { echo "$aerr"; fail "cellAudio errors in RPCS3's log"; }

# the RESULT line
result_ok() {
	printf '%s\n' "$1" | awk '{ for (i = 3; i <= NF; i++) { split($i, kv, "="); f[kv[1]] = kv[2] } }
		END { s = f["slope"] - 1; if (s < 0) s = -s
		      exit !(f["blocks"] >= 1800 && f["underruns"] == 0 && f["points"] >= 150 && s <= 0.002 && f["sounds"] >= 7) }'
}
line=$(grep -E '^AUDIO RESULT ' "$RES/audio.log" | tail -1)
[ -n "$line" ] || fail "no AUDIO RESULT line"
# (negative controls: the criteria must refuse an underrun, a clock 0.3 % fast, too few blocks)
for planted in "$(echo "$line" | sed 's/underruns=[0-9]*/underruns=1/')" "$(echo "$line" | sed 's/slope=[0-9.]*/slope=1.003000/')" \
               "$(echo "$line" | sed 's/blocks=[0-9]*/blocks=1700/')"; do
	if result_ok "$planted"; then fail "the criteria let a planted fault through: $planted"; fi
done
echo "negative controls: an underrun, a clock 0.3 % fast and 1700 blocks are refused"
result_ok "$line" || fail "the run: $line"
tail -1 "$RES/audio.log" | grep -q '^AUDIO RUN END: OK$' || fail "the log does not end with \"AUDIO RUN END: OK\""

# the PPU's decode against the Mac's
make -s -C "$here" build/ppu_compare > /dev/null || fail "ppu_compare"
"$here/build/ppu_compare" "$(sh "$here/mkmedia.sh")" "$OUT" "$RES/audio.log" > "$RES/ppu_compare.txt" 2>&1
r=$?
cat "$RES/ppu_compare.txt"
[ $r -eq 0 ] && tail -1 "$RES/ppu_compare.txt" | grep -q '^PPU DECODE OK$' || fail "the PPU's decode differs from the Mac's"
echo "AUDIO RPCS3 OK"
