#!/bin/bash
# run_g2.sh - gate G2 of leaf 1.6 and of V0.0.2's leaf 2.3 (make -s -C player/tests/playback vdec_hevc): the first 60
# pictures of every HEVC test medium - Annex B (.hevc / .h265), MKV and MP4 / MOV samples with hvcC - through the HEVC
# adapter of mp_video.h (src/playback/vdec_hevc.c over tee_hevc with its Mac platform) equal ffmpeg's framemd5 in
# output order, with the pts; the media with fewer pictures whole, to the end of stream; a seek back to 0 (flush,
# skip_before) gives the first 10 again (vdec_test.c). Also: the Annex B media once more fed in pieces of 4 KB (the
# adapter's piece path), and the negative controls - a changed reference MD5 and a flipped byte in a packet must each
# be caught.
# V0.0.2: with the new set-ups (vdec.c's plan: 24 picture buffers up to 1080p, 20 up to 1600 lines, the default 10
# at 4K): every run's log must show the plan's first step taken ("vdec: HEVC set-up for <class>: <n> pictures (step 1
# of ..."); and the step down - the first step refused (vdec_test_refuse, as if its memory were not there) on a 1080p
# medium (24 -> 16 pictures), the first two on a 1440p medium (20 -> 16 -> 12, V0.0.1's set-up) - decodes the same
# pictures.
# A medium ffmpeg cannot decode whole (#partial in its reference, see refs.sh; none since mkmedia.sh's fix) is compared
# as far as ffmpeg's pictures go. The last line: "VDEC HEVC MAC OK" or "VDEC HEVC MAC FAILED: <why>".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
M=${MEDIA:-$HOME/Library/Caches/tee-player-media}
B="$HERE/build"
O="$B/g2"
fail() { echo "VDEC HEVC MAC FAILED: $*"; exit 1; }

make -s -C "$HERE" bins || fail "the test programs did not build"
REFS=$(sh "$HERE/refs.sh" "$M" 2> "$B/refs.log" | tail -1)
[ -d "$REFS" ] || { tail -5 "$B/refs.log"; fail "no references (refs.sh)"; }
rm -rf "$O"
mkdir -p "$O"
list=()
for f in "$M"/*; do
  n=$(basename "$f")
  [ -f "$REFS/$n.vref" ] || continue
  c=$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name -of csv=p=0 "$f" | tr -d ',')
  [ "$c" = hevc ] && list+=("$n")
done
[ ${#list[@]} -ge 10 ] || fail "only ${#list[@]} HEVC media with references in $M"
echo "HEVC media: ${#list[@]}"
run() {                                    # run NAME ARGS... -> $O/NAME.<tag>.txt
  local n=$1 tag=$2; shift 2
  "$B/mac/vdec_test" "$M/$n" "$REFS" "$@" > "$O/$n.$tag.txt" 2>&1
}
export -f run 2> /dev/null
jobs_max=3
for n in "${list[@]}"; do
  while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
  run "$n" plain 60 &
done
for n in "${list[@]}"; do
  case "$n" in *.hevc|*.h265)
    while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
    run "$n" pieces 60 --piece 4096 & ;;
  esac
done
while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
run mkv_hevc_opus.mkv neg-md5 60 --negative md5 &
while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
run annexb_hevc.hevc neg-packet 60 --negative packet &
while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
run mkv_hevc_opus.mkv stepdown 60 --refuse 1 &
while [ "$(jobs -rp | wc -l)" -ge $jobs_max ]; do sleep 0.2; done
run mp4_hevc_hvc1_aac.mp4 stepdown2 60 --refuse 2 &
wait
bad=0
for t in "$O"/*.txt; do
  line=$(grep -E '^VDECTEST ' "$t" | tail -1)
  echo "${line:-$(basename "$t"): no result line}"
  case "$t" in
    *.neg-*.txt) echo "$line" | grep -q ' NEGATIVE OK: ' || bad=$((bad + 1)) ;;
    *) echo "$line" | grep -q ' OK: ' || bad=$((bad + 1)) ;;
  esac
done
# the set-ups: every run the plan's first step (24 pictures up to 1920 x 1080, 20 up to 2560 x 1600, 10 above), the
# step-down runs the step they were left with
setup_bad=0
for t in "$O"/*.txt; do
  l=$(grep -E 'vdec: HEVC set-up for [0-9]+ x [0-9]+: [0-9]+ pictures \(step [0-9]+ of [0-9]+' "$t" | head -1)
  w=$(echo "$l" | sed -nE 's/.*set-up for ([0-9]+) x ([0-9]+): ([0-9]+) pictures \(step ([0-9]+) of ([0-9]+).*/\1 \2 \3 \4 \5/p')
  if [ -z "$w" ]; then
    case "$t" in *.neg-*) continue ;; esac
    echo "$(basename "$t"): no set-up line"; setup_bad=$((setup_bad + 1)); continue
  fi
  set -- $w
  area=$(( $1 * $2 )); want=10; steps=1
  [ $area -le $((2560 * 1600)) ] && { want=20; steps=3; }
  [ $area -le $((1920 * 1088)) ] && { want=24; steps=2; }
  case "$t" in
    *.stepdown.txt) want=16; step=2 ;;
    *.stepdown2.txt) want=12; step=3 ;;
    *) step=1 ;;
  esac
  if [ "$3" != "$want" ] || [ "$4" != "$step" ] || [ "$5" != "$steps" ]; then
    echo "$(basename "$t"): the set-up $1 x $2 took $3 pictures (step $4 of $5), the plan's: $want (step $step of $steps)"
    setup_bad=$((setup_bad + 1))
  fi
done
grep -q 'refused (a test)' "$O/mkv_hevc_opus.mkv.stepdown.txt" || { echo "the step-down run refused no step"; setup_bad=$((setup_bad + 1)); }
[ "$(grep -c 'refused (a test)' "$O/mp4_hevc_hvc1_aac.mp4.stepdown2.txt")" = 2 ] || { echo "the 1440p step-down run did not refuse 2 steps"; setup_bad=$((setup_bad + 1)); }
echo "set-ups: $(grep -h 'vdec: HEVC set-up for ' "$O"/*.txt | sed -E 's/.*set-up for ([0-9]+ x [0-9]+): ([0-9]+) pictures \(step ([0-9]+) of ([0-9]+).*= pictures ([0-9.]+) MB \+ ([0-9.]+) MB.*/\1: \2 pictures (step \3), \5 + \6 MB/' | sort | uniq -c | tr '\n' ';') steps refused (the step-down runs): $(cat "$O"/*.txt | grep -c 'set-up with .* refused (a test)')"
n=$(ls "$O"/*.txt | wc -l | tr -d ' ')
[ $setup_bad -eq 0 ] || fail "$setup_bad runs without the plan's set-up"
[ $bad -eq 0 ] || fail "$bad of $n runs failed (their output: $O)"
pieces=$(ls "$O"/*.pieces.txt 2> /dev/null | wc -l | tr -d ' ')
[ "$pieces" -ge 4 ] || fail "only $pieces Annex B media fed in pieces"
echo "VDEC HEVC MAC OK"
