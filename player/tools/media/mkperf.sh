#!/bin/sh
# mkperf.sh - the performance media of TEE Media Player PS3: the targets 1080p60, 1440p60 and 4K30 for VP9 and HEVC,
# each with sound, for the console runs (player/docs/TESTING.md). Made from the VP9 / HEVC projects' own test streams
# with ffmpeg (never downloaded), the picture stream unchanged (-c:v copy), the sound synthesized as in mkmedia.sh
# (the breathing A major chord over soft pink noise, quiet) and encoded with libopus (WebM) or ffmpeg's aac (MKV / MP4):
#   VP9:  YouTube's own VP9 (formats 303 / 313) from ~/Library/Caches/tee-vp9-streams/youtube (blizzard, elden_1705,
#         forest4k, london4k, fireworks4k) and libvpx's hard_1080p60_12M.ivf (../hard_1080p60_12M.ivf);
#   HEVC: x265 streams from ~/Library/Caches/tee-hevc-streams (costa / elden 1080p60, blizzard 1440p60, forest /
#         london 4K30 at 20 Mbit/s; forest 4K30 50 Mbit/s and blizzard 35 Mbit/s as stress cases), put into Matroska /
#         MP4 by player/tests/demux/media/mediatools.py hevc2mkv (timed in the output order) and ffmpeg.
# Output: $PLAYER_MEDIA/perf (default ~/Library/Caches/tee-player-media/perf) with perf.tsv (name, bytes, frames,
# rate, Mbit/s, what it is). A file already there is kept while this script and mediatools.py are unchanged
# (.mkperf.stamp). About 600 MB; the first run takes a minute or two. Prints PERF MEDIA OK; non-zero on any failure.
set -eu

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
TOOLS="$ROOT/player/tests/demux/media/mediatools.py"
OUT=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/perf
YT=${VP9_STREAMS:-$HOME/Library/Caches/tee-vp9-streams}/youtube
VP9=${VP9_STREAMS:-$HOME/Library/Caches/tee-vp9-streams}
HEVC=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams}
TMP="$OUT/.tmp"

for t in ffmpeg ffprobe python3; do
  command -v $t >/dev/null 2>&1 || { echo "mkperf: $t is missing" >&2; exit 1; }
done
for f in "$YT/yt_blizzard.webm" "$YT/elden-dl/elden_1705.webm" "$YT/4k-dl/forest4k_313.webm" \
         "$YT/4k-dl/london4k_313.webm" "$YT/4k-dl/fireworks4k_313.webm" "$VP9/hard_1080p60_12M.ivf" \
         "$HEVC/costa_1080p60_8M.hevc" "$HEVC/elden_1080p60_20M.hevc" "$HEVC/blizzard_1440p60_15M.hevc" \
         "$HEVC/blizzard_1440p60_35M.hevc" "$HEVC/forest_4k30_20M.hevc" "$HEVC/london_4k30_20M.hevc" \
         "$HEVC/forest_4k30_50M.hevc"; do
  [ -s "$f" ] || { echo "mkperf: source $f is missing (the VP9 / HEVC projects' test streams)" >&2; exit 1; }
done

mkdir -p "$OUT"
STAMP=$(cat "$0" "$TOOLS" | shasum | cut -c1-16)
if [ "$(cat "$OUT/.mkperf.stamp" 2>/dev/null || true)" != "$STAMP" ]; then
  echo "mkperf: new or changed script: making every file anew"
  rm -f "$OUT"/*.webm "$OUT"/*.mkv "$OUT"/*.mp4 "$OUT/perf.tsv"
fi
rm -rf "$TMP"
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
: > "$TMP/list.tsv"

FF="ffmpeg -nostdin -hide_banner -loglevel error -y"

# the sound (as mkmedia.sh): graph DURATION -> a filter graph whose output is [a] (48 kHz stereo)
graph() {
  d=$1
  L='0.10*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.21*t))+0.075*sin(2*PI*277.18*t)*(0.6+0.4*sin(2*PI*0.27*t+1.1))+0.065*sin(2*PI*329.63*t)*(0.6+0.4*sin(2*PI*0.33*t+2.3))+0.04*sin(2*PI*440*t)*(0.5+0.5*sin(2*PI*0.45*t+0.7))'
  R='0.10*sin(2*PI*220.4*t)*(0.6+0.4*sin(2*PI*0.23*t+0.5))+0.075*sin(2*PI*277.6*t)*(0.6+0.4*sin(2*PI*0.29*t+1.7))+0.065*sin(2*PI*330.1*t)*(0.6+0.4*sin(2*PI*0.31*t+2.9))+0.04*sin(2*PI*440.5*t)*(0.5+0.5*sin(2*PI*0.41*t+1.9))'
  fo=$(awk -v d="$d" 'BEGIN { x = d - 0.8; if (x < 0) x = 0; print x }')
  printf '%s[a]' "aevalsrc=exprs='$L|$R':s=48000:d=$d[tones];anoisesrc=c=pink:a=0.05:r=48000:d=$d:s=20261202,lowpass=f=1500,volume='0.5+0.5*sin(2*PI*0.07*t)':eval=frame,aformat=channel_layouts=stereo[noise];[tones][noise]amix=inputs=2:normalize=0,afade=t=in:d=0.6,afade=t=out:st=$fo:d=0.8"
}
dur() { ffprobe -v error -show_entries format=duration -of csv=p=0 "$1"; }
rate() { ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 "$1"; }
frames() { ffprobe -v error -select_streams v:0 -count_packets -show_entries stream=nb_read_packets -of csv=p=0 "$1"; }
fdur() { awk -v n="$1" -v r="$2" 'BEGIN { split(r, a, "/"); printf "%.6f", n * a[2] / a[1] }'; }
have() { [ -s "$OUT/$1" ]; }
# note NAME TEXT: the list's line with the made file's frames, rate and video bit rate
note() {
  f="$OUT/$1"
  n=$(frames "$f"); r=$(rate "$f")
  vb=$(ffprobe -v error -select_streams v:0 -show_entries packet=size -of csv=p=0 "$f" |
       awk -v n="$n" -v r="$r" '{ s += $1 } END { split(r, a, "/"); printf "%.1f", s * 8 / (n * a[2] / a[1]) / 1e6 }')
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$1" "$(wc -c < "$f" | tr -d ' ')" "$n" "$r" "$vb" "$2" >> "$TMP/list.tsv"
}
done_() { mv "$TMP/$1" "$OUT/$1"; note "$1" "$2"; }

# vp9 NAME SOURCE TEXT: a VP9 stream (WebM / IVF) + Opus into WebM
vp9() {
  if ! have "$1"; then
    d=$(dur "$2")
    $FF -i "$2" -filter_complex "$(graph "$d")" -map 0:v:0 -map '[a]' -c:v copy -c:a libopus -b:a 128k -t "$d" \
      -metadata title="$3" "$TMP/$1"
    done_ "$1" "$3"
  else note "$1" "$3"; fi
}
# hevc NAME STREAM FRAMES AUDIO(aac|opus) TEXT: an x265 stream + sound into Matroska (.mkv) or MP4 (.mp4, hvc1)
hevc() {
  if ! have "$1"; then
    r=$(rate "$HEVC/$2.hevc")
    python3 "$TOOLS" hevc2mkv "$HEVC/$2.hevc" "$TMP/$2.mkv" "${r%/*}" "${r#*/}" "$3"
    d=$(fdur "$3" "$r")
    case "$4" in opus) ac="-c:a libopus -b:a 128k" ;; *) ac="-c:a aac -b:a 160k" ;; esac
    case "$1" in
      *.mp4) $FF -i "$TMP/$2.mkv" -filter_complex "$(graph "$d")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 $ac \
               -t "$d" -movflags +faststart -metadata title="$5" "$TMP/$1" ;;
      *)     $FF -i "$TMP/$2.mkv" -filter_complex "$(graph "$d")" -map 0:v:0 -map '[a]' -c:v copy $ac -t "$d" \
               -metadata title="$5" "$TMP/$1" ;;
    esac
    rm -f "$TMP/$2.mkv"
    done_ "$1" "$5"
  else note "$1" "$5"; fi
}

vp9 vp9_1080p60_hard12.webm "$VP9/hard_1080p60_12M.ivf" "VP9 1080p60 12 Mbit/s (libvpx, hard content) + Opus"
vp9 vp9_1440p60_blizzard.webm "$YT/yt_blizzard.webm" "VP9 1440p59.94 YouTube Blizzard + Opus"
vp9 vp9_1440p60_elden.webm "$YT/elden-dl/elden_1705.webm" "VP9 1440p60 YouTube Elden Ring (44 s) + Opus"
vp9 vp9_4k30_forest.webm "$YT/4k-dl/forest4k_313.webm" "VP9 2160p30 YouTube forest (313) + Opus"
vp9 vp9_4k30_london.webm "$YT/4k-dl/london4k_313.webm" "VP9 2160p29.97 YouTube London (313) + Opus"
vp9 vp9_4k30_fireworks.webm "$YT/4k-dl/fireworks4k_313.webm" "VP9 2160p29.97 YouTube fireworks (313, stress) + Opus"
hevc hevc_1080p60_costa8.mp4 costa_1080p60_8M 600 aac "HEVC 1080p59.94 8 Mbit/s (x265) + AAC, MP4"
hevc hevc_1080p60_elden20.mkv elden_1080p60_20M 480 aac "HEVC 1080p60 20 Mbit/s (x265) + AAC, Matroska"
hevc hevc_1440p60_blizzard15.mkv blizzard_1440p60_15M 600 opus "HEVC 1440p59.94 15 Mbit/s (x265) + Opus, Matroska"
hevc hevc_1440p60_blizzard35.mkv blizzard_1440p60_35M 600 aac "HEVC 1440p59.94 35 Mbit/s (x265, stress) + AAC"
hevc hevc_4k30_forest20.mkv forest_4k30_20M 450 aac "HEVC 2160p30 20 Mbit/s (x265) forest + AAC, Matroska"
hevc hevc_4k30_london20.mp4 london_4k30_20M 601 aac "HEVC 2160p29.97 20 Mbit/s (x265) London + AAC, MP4"
hevc hevc_4k30_forest50.mkv forest_4k30_50M 450 aac "HEVC 2160p30 50 Mbit/s (x265, stress) forest + AAC"

mv "$TMP/list.tsv" "$OUT/perf.tsv"
echo "$STAMP" > "$OUT/.mkperf.stamp"
n=$(grep -c '' "$OUT/perf.tsv")
[ "$n" -eq 13 ] || { echo "mkperf: $n files instead of 13" >&2; exit 1; }
column -t -s "$(printf '\t')" "$OUT/perf.tsv"
echo "PERF MEDIA OK ($n files, $(du -sh "$OUT" | cut -f1) in $OUT)"
