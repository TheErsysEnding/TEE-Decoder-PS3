#!/bin/sh
# mkmedia.sh - the test media of the TEE Media Player PS3's containers (leaf 1.3): every container and codec case the
# demuxer (player/src/demux) must handle, made from the project's own test streams with ffmpeg (never downloaded):
#   VP9:  ~/Library/Caches/tee-vp9-streams/youtube/yt_*.webm / *.ivf (YouTube clips of the VP9 project)
#   HEVC: ~/Library/Caches/tee-hevc-streams/*.hevc (x265 / VideoToolbox streams of the HEVC project, bit-exact
#         references: their .framemd5 next to them)
#   sound: synthesized (ffmpeg lavfi: a slowly breathing A major chord over soft pink noise - the noise's seed fixed,
#         so that the sound comes out the same every run) and encoded with libopus, aac (ffmpeg's own) or ac3.
# HEVC streams go into containers unchanged: player/tests/demux/media/mediatools.py hevc2mkv times them in the output
# order (ffprobe -show_frames) and ffmpeg -c:v copy remuxes that. Hand-made Matroska (lacing, header stripping, live)
# and the 64-bit MP4 come from mediatools.py too. Re-encoded from the VP9 clips (short, small): the files with many key
# frames (x265 / libvpx) and the ones the player must name as not playable (H.264, AV1, VP9 profile 2, MPEG-2, AVI).
# 32 files, about 330 MB; the first run takes 1 - 2 minutes.
# Output: $PLAYER_MEDIA (default ~/Library/Caches/tee-player-media) with media.tsv (name, bytes, what it tests).
# A file already there is kept while this script and mediatools.py are unchanged (stamp .mkmedia.stamp); any change
# makes everything anew. Prints MEDIA OK and the list; exits non-zero when anything is missing or broken.
set -eu

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
TOOLS="$ROOT/player/tests/demux/media/mediatools.py"
OUT=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
VP9=${VP9_STREAMS:-$HOME/Library/Caches/tee-vp9-streams}/youtube
HEVC=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams}
TMP="$OUT/.tmp"

for t in ffmpeg ffprobe python3; do
  command -v $t >/dev/null 2>&1 || { echo "mkmedia: $t is missing" >&2; exit 1; }
done
for f in "$VP9/yt_confetti.webm" "$VP9/yt_elden.webm" "$VP9/yt_costarica.webm" "$VP9/yt_blizzard.ivf" \
         "$VP9/yt_elden.ivf" "$VP9/yt_costa4k_s.ivf" "$HEVC/costa_1080p60_8M.hevc" "$HEVC/elden_1440p30_10M.hevc" \
         "$HEVC/elden_1440p60_15M.hevc" "$HEVC/elden_1080p60_8M.hevc" "$HEVC/costa_4k60_30M.hevc" \
         "$HEVC/blizzard_1440p60_15M.hevc" "$HEVC/costa_1440p30_10M.hevc" "$HEVC/f30_vt.hevc" \
         "$HEVC/elden_1080p60_20M.hevc" "$HEVC/costa_1080p60_20M.hevc" "$HEVC/elden_1440p30_25M.hevc" \
         "$HEVC/f12_slices.hevc" "$HEVC/f31_main10.hevc" "$HEVC/f32_422.hevc"; do
  [ -s "$f" ] || { echo "mkmedia: source $f is missing (the VP9 / HEVC projects' test streams)" >&2; exit 1; }
done

mkdir -p "$OUT"
STAMP=$(cat "$0" "$TOOLS" | shasum | cut -c1-16)
if [ "$(cat "$OUT/.mkmedia.stamp" 2>/dev/null || true)" != "$STAMP" ]; then
  echo "mkmedia: new or changed script: making every file anew"
  rm -f "$OUT"/*.webm "$OUT"/*.mkv "$OUT"/*.mp4 "$OUT"/*.mov "$OUT"/*.avi "$OUT"/*.ivf "$OUT"/*.hevc "$OUT"/*.h265 \
    "$OUT/media.tsv"
fi
rm -rf "$TMP"
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
: > "$TMP/list.tsv"

FF="ffmpeg -nostdin -hide_banner -loglevel error -y"

# the sound: graph DURATION [5.1] -> a filter graph whose output is [a] (48 kHz)
graph() {
  d=$1
  L='0.10*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.21*t))+0.075*sin(2*PI*277.18*t)*(0.6+0.4*sin(2*PI*0.27*t+1.1))+0.065*sin(2*PI*329.63*t)*(0.6+0.4*sin(2*PI*0.33*t+2.3))+0.04*sin(2*PI*440*t)*(0.5+0.5*sin(2*PI*0.45*t+0.7))'
  R='0.10*sin(2*PI*220.4*t)*(0.6+0.4*sin(2*PI*0.23*t+0.5))+0.075*sin(2*PI*277.6*t)*(0.6+0.4*sin(2*PI*0.29*t+1.7))+0.065*sin(2*PI*330.1*t)*(0.6+0.4*sin(2*PI*0.31*t+2.9))+0.04*sin(2*PI*440.5*t)*(0.5+0.5*sin(2*PI*0.41*t+1.9))'
  fo=$(awk -v d="$d" 'BEGIN { x = d - 0.8; if (x < 0) x = 0; print x }')
  g="aevalsrc=exprs='$L|$R':s=48000:d=$d[tones];anoisesrc=c=pink:a=0.05:r=48000:d=$d:s=20261202,lowpass=f=1500,volume='0.5+0.5*sin(2*PI*0.07*t)':eval=frame,aformat=channel_layouts=stereo[noise];[tones][noise]amix=inputs=2:normalize=0,afade=t=in:d=0.6,afade=t=out:st=$fo:d=0.8"
  if [ "${2:-}" = 5.1 ]; then
    g="$g,pan=5.1|FL=c0|FR=c1|FC=0.5*c0+0.5*c1|LFE=0.2*c0+0.2*c1|BL=0.7*c0|BR=0.7*c1"
  fi
  printf '%s[a]' "$g"
}

# the duration of a source in seconds (container duration)
dur() { ffprobe -v error -show_entries format=duration -of csv=p=0 "$1"; }
# frames / rate -> seconds
fdur() { awk -v n="$1" -v r="$2" 'BEGIN { split(r, a, "/"); printf "%.6f", n * a[2] / a[1] }'; }
rate() { ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 "$1"; }

have() { [ -s "$OUT/$1" ]; }
done_() {   # NAME DESCRIPTION: moves the made file in and lists it
  mv "$TMP/$1" "$OUT/$1"
  note "$1" "$2"
}
note() { printf '%s\t%s\t%s\n' "$1" "$(wc -c < "$OUT/$1" | tr -d ' ')" "$2" >> "$TMP/list.tsv"; }
# hevc NAME FRAMES -> $TMP/NAME.mkv (the intermediate) and sets HDUR, HRATE
hevc() {
  HRATE=$(rate "$HEVC/$1.hevc")
  num=${HRATE%/*}; den=${HRATE#*/}
  python3 "$TOOLS" hevc2mkv "$HEVC/$1.hevc" "$TMP/$1.mkv" "$num" "$den" "$2"
  HDUR=$(fdur "$2" "$HRATE")
}

# 1 WebM VP9 + Opus (ffmpeg's WebM muxer: SeekHead, Cues at the end)
n=webm_vp9_opus.webm
if ! have $n; then
  s="$VP9/yt_confetti.webm"; d=$(dur "$s")
  $FF -i "$s" -filter_complex "$(graph "$d")" -map 0:v:0 -map '[a]' -c:v copy -c:a libopus -b:a 160k -t "$d" \
    -metadata title="Konfetti (VP9 + Opus)" -metadata:s:a:0 language=deu -metadata:s:a:0 title="Klangteppich" "$TMP/$n"
  done_ $n "WebM: VP9 1440p60 (YouTube) + Opus stereo, Cues, title, track name / language"
else note $n "WebM: VP9 1440p60 (YouTube) + Opus stereo, Cues, title, track name / language"; fi

# 2 WebM VP9 only: the YouTube clip as it is
n=webm_vp9_only.webm
if ! have $n; then
  cp "$VP9/yt_elden.webm" "$TMP/$n"
  done_ $n "WebM: VP9 1440p60 38 Mbit/s only (yt_elden as it is), DefaultDuration, Colour"
else note $n "WebM: VP9 1440p60 38 Mbit/s only (yt_elden as it is), DefaultDuration, Colour"; fi

# 3 Matroska HEVC + Opus
n=mkv_hevc_opus.mkv
if ! have $n; then
  hevc costa_1080p60_8M 600
  $FF -i "$TMP/costa_1080p60_8M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy \
    -c:a libopus -b:a 128k -t "$HDUR" -metadata title="Costa Rica (HEVC + Opus)" -metadata:s:v:0 title="Bild" \
    -metadata:s:a:0 language=eng "$TMP/$n"
  done_ $n "Matroska: HEVC Main 1080p59.94 (x265, B-frames, CRA) + Opus, CodecDelay"
else note $n "Matroska: HEVC Main 1080p59.94 (x265, B-frames, CRA) + Opus, CodecDelay"; fi

# 4 Matroska HEVC + AAC 5.1
n=mkv_hevc_aac51.mkv
if ! have $n; then
  hevc elden_1440p30_10M 240
  $FF -i "$TMP/elden_1440p30_10M.mkv" -filter_complex "$(graph "$HDUR" 5.1)" -map 0:v:0 -map '[a]' -c:v copy \
    -c:a aac -b:a 256k -t "$HDUR" "$TMP/$n"
  done_ $n "Matroska: HEVC Main 1440p30 + AAC LC 5.1 48 kHz"
else note $n "Matroska: HEVC Main 1440p30 + AAC LC 5.1 48 kHz"; fi

# 5 MP4 HEVC hvc1 + AAC (moov in front, ctts version 0 with an edit list)
n=mp4_hevc_hvc1_aac.mp4
if ! have $n; then
  hevc elden_1440p60_15M 480
  $FF -i "$TMP/elden_1440p60_15M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -ar 44100 -b:a 160k -t "$HDUR" -video_track_timescale 15360 -movflags +faststart \
    -metadata title="Elden (HEVC + AAC)" "$TMP/$n"
  done_ $n "MP4: HEVC hvc1 1440p60 B-frames (ctts v0, edit lists) + AAC 44.1 kHz, moov in front"
else note $n "MP4: HEVC hvc1 1440p60 B-frames (ctts v0, edit lists) + AAC 44.1 kHz, moov in front"; fi

# 6 MP4 HEVC hev1 + AAC with signed composition offsets (ctts version 1)
n=mp4_hevc_hev1_aac.mp4
if ! have $n; then
  hevc elden_1080p60_8M 480
  $FF -i "$TMP/elden_1080p60_8M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hev1 \
    -c:a aac -b:a 128k -t "$HDUR" -video_track_timescale 90000 -movflags +faststart+negative_cts_offsets "$TMP/$n"
  done_ $n "MP4: HEVC hev1 1080p60, ctts version 1 (negative offsets) + AAC 48 kHz"
else note $n "MP4: HEVC hev1 1080p60, ctts version 1 (negative offsets) + AAC 48 kHz"; fi

# 7 MP4 VP9 (vp09) + Opus (dOps)
n=mp4_vp9_opus.mp4
if ! have $n; then
  s="$VP9/yt_costarica.webm"; d=$(dur "$s")
  $FF -i "$s" -filter_complex "$(graph "$d")" -map 0:v:0 -map '[a]' -c:v copy -c:a libopus -b:a 128k -t "$d" \
    -video_track_timescale 60000 -movflags +faststart "$TMP/$n"
  done_ $n "MP4: VP9 vp09 1440p59.94 + Opus (dOps -> OpusHead)"
else note $n "MP4: VP9 vp09 1440p59.94 + Opus (dOps -> OpusHead)"; fi

# 8 fragmented MP4, 4K HEVC + AAC, fragments of 1 s and at key frames, mfra at the end (seek by tfra)
n=fmp4_hevc4k_aac.mp4
if ! have $n; then
  hevc costa_4k60_30M 600
  $FF -i "$TMP/costa_4k60_30M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -b:a 128k -t "$HDUR" -movflags +frag_keyframe+empty_moov+default_base_moof -frag_duration 1000000 "$TMP/$n"
  done_ $n "fragmented MP4: HEVC 2160p59.94 + AAC, moof / traf / tfdt / trun, mfra (tfra) index"
else note $n "fragmented MP4: HEVC 2160p59.94 + AAC, moof / traf / tfdt / trun, mfra (tfra) index"; fi

# 9 fragmented MP4 with a sidx index (no mfra) and an empty moov, as DASH / YouTube's MP4s. default-base-is-moof:
#   with +global_sidx alone ffmpeg 9.0.2 writes every tfhd base_data_offset as if the two sidx boxes were not there
#   (272 bytes too small - every reader then reads the wrong bytes after the first fragment); moof-relative offsets
#   are right whatever comes before the moof. empty_moov: with the first fragment's samples in the moov ffmpeg's own
#   demuxer marks the sound of every later fragment as padding to discard (the track's duration in the moov ends
#   there), so ffmpeg could not be the sound's reference
n=fmp4_hevc_sidx.mp4
if ! have $n; then
  hevc costa_1080p60_20M 360
  $FF -i "$TMP/costa_1080p60_20M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -b:a 128k -t "$HDUR" -movflags +frag_keyframe+empty_moov+global_sidx+skip_trailer+default_base_moof \
    -frag_duration 700000 "$TMP/$n"
  done_ $n "fragmented MP4: HEVC 1080p59.94 + AAC, empty moov, sidx index, no mfra"
else note $n "fragmented MP4: HEVC 1080p59.94 + AAC, empty moov, sidx index, no mfra"; fi

# 10 fragmented MP4 without any index: played in order, not seekable
n=fmp4_hevc_noidx.mp4
if ! have $n; then
  hevc blizzard_1440p60_15M 300
  $FF -i "$TMP/blizzard_1440p60_15M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -b:a 128k -t "$HDUR" -movflags +frag_keyframe+empty_moov+default_base_moof+skip_trailer \
    -frag_duration 500000 "$TMP/$n"
  done_ $n "fragmented MP4: HEVC 1440p59.94 + AAC without sidx / mfra (no seeking)"
else note $n "fragmented MP4: HEVC 1440p59.94 + AAC without sidx / mfra (no seeking)"; fi

# 11 MP4 with the moov at the end and 64-bit sizes (mdat, moov), co64, stz2
n=mp4_moov_end_64.mp4
if ! have $n; then
  hevc blizzard_1440p60_15M 600
  $FF -i "$TMP/blizzard_1440p60_15M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -b:a 128k -t "$HDUR" -video_track_timescale 60000 "$TMP/end.mp4"
  python3 "$TOOLS" mp4big "$TMP/end.mp4" "$TMP/$n"
  a=$(ffprobe -v error -show_entries packet=stream_index,pts,dts,size,pos,flags -show_data_hash CRC32 -of csv "$TMP/end.mp4" | shasum)
  b=$(ffprobe -v error -show_entries packet=stream_index,pts,dts,size,pos,flags -show_data_hash CRC32 -of csv "$TMP/$n" | shasum)
  [ "$a" = "$b" ] || { echo "mkmedia: $n: the 64-bit rewrite changed the packets" >&2; exit 1; }
  rm -f "$TMP/end.mp4"
  done_ $n "MP4: HEVC 1440p59.94 + AAC, moov after the mdat, 64-bit mdat / moov sizes, co64, stz2"
else note $n "MP4: HEVC 1440p59.94 + AAC, moov after the mdat, 64-bit mdat / moov sizes, co64, stz2"; fi

# 12 IVF VP9: the YouTube clip as the VP9 project keeps it
n=ivf_vp9.ivf
if ! have $n; then
  cp "$VP9/yt_blizzard.ivf" "$TMP/$n"
  done_ $n "IVF: VP9 1440p59.94 (time base 1/1000), superframes"
else note $n "IVF: VP9 1440p59.94 (time base 1/1000), superframes"; fi

# 13 HEVC Annex B (x265: IDR, then CRA with RASL pictures, B-frames, parameter sets once)
n=annexb_hevc.hevc
if ! have $n; then
  cp "$HEVC/costa_1440p30_10M.hevc" "$TMP/$n"
  done_ $n "HEVC Annex B: x265 1440p29.97 (VUI timing), IDR + open-GOP CRA / RASL, suffix SEI"
else note $n "HEVC Annex B: x265 1440p29.97 (VUI timing), IDR + open-GOP CRA / RASL, suffix SEI"; fi

# 14 HEVC Annex B from VideoToolbox (no timing info: 30000/1001; IDR every 12 pictures, parameter sets repeated)
n=annexb_vt.h265
if ! have $n; then
  cp "$HEVC/f30_vt.hevc" "$TMP/$n"
  done_ $n "HEVC Annex B: VideoToolbox 832x480, no VUI timing, IDR every 12 (POC resets)"
else note $n "HEVC Annex B: VideoToolbox 832x480, no VUI timing, IDR every 12 (POC resets)"; fi

# 15 H.264 in MP4: listed as not supported yet
n=mp4_h264_aac.mp4
if ! have $n; then
  $FF -i "$VP9/yt_elden.ivf" -filter_complex "$(graph 3)" -map 0:v:0 -map '[a]' -t 3 -vf scale=1280:720 \
    -c:v libx264 -preset veryfast -crf 26 -bf 2 -c:a aac -b:a 96k -movflags +faststart "$TMP/$n"
  done_ $n "MP4: H.264 720p60 (x264) + AAC - not supported yet"
else note $n "MP4: H.264 720p60 (x264) + AAC - not supported yet"; fi

# 16 AV1 in WebM: listed as not supported yet
n=webm_av1_opus.webm
if ! have $n; then
  $FF -i "$VP9/yt_confetti.webm" -filter_complex "$(graph 2)" -map 0:v:0 -map '[a]' -t 2 -vf scale=1280:720 \
    -c:v libsvtav1 -preset 12 -crf 40 -svtav1-params log-level=1 -c:a libopus -b:a 96k "$TMP/$n" 2> "$TMP/svt.log" ||
    { cat "$TMP/svt.log" >&2; exit 1; }
  done_ $n "WebM: AV1 720p60 (SVT-AV1) + Opus - not supported yet"
else note $n "WebM: AV1 720p60 (SVT-AV1) + Opus - not supported yet"; fi

# 17 AV1 + AC-3 in MP4 (av01 + av1C, ac-3 + dac3): neither supported yet (the AV1 stream of 16, copied)
n=mp4_av1_ac3.mp4
if ! have $n; then
  $FF -i "$OUT/webm_av1_opus.webm" -filter_complex "$(graph 2 5.1)" -map 0:v:0 -map '[a]' -c:v copy -c:a ac3 \
    -b:a 384k -t 2 -movflags +faststart "$TMP/$n"
  done_ $n "MP4: AV1 720p60 (av01 + av1C) + AC-3 5.1 (ac-3 + dac3) - not supported yet"
else note $n "MP4: AV1 720p60 (av01 + av1C) + AC-3 5.1 (ac-3 + dac3) - not supported yet"; fi

# 18 Matroska HEVC + AC-3 5.1: the picture plays, the sound is not supported
n=mkv_hevc_ac3.mkv
if ! have $n; then
  hevc elden_1080p60_20M 240
  $FF -i "$TMP/elden_1080p60_20M.mkv" -filter_complex "$(graph "$HDUR" 5.1)" -map 0:v:0 -map '[a]' -c:v copy \
    -c:a ac3 -b:a 384k -t "$HDUR" "$TMP/$n"
  done_ $n "Matroska: HEVC 1080p60 + AC-3 5.1 (sound not supported)"
else note $n "Matroska: HEVC 1080p60 + AC-3 5.1 (sound not supported)"; fi

# 19 Matroska without Cues (written to a pipe: Segment of unknown size, no Cues): seeking by scanning the clusters
n=mkv_nocues.mkv
if ! have $n; then
  hevc costa_1080p60_20M 600
  $FF -i "$TMP/costa_1080p60_20M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy \
    -c:a libopus -b:a 96k -t "$HDUR" -f matroska - | cat > "$TMP/$n"
  done_ $n "Matroska: HEVC 1080p59.94 + Opus without Cues, Segment of unknown size (seek by scanning)"
else note $n "Matroska: HEVC 1080p59.94 + Opus without Cues, Segment of unknown size (seek by scanning)"; fi

# 20 hand-made Matroska: Xiph / EBML / fixed lacing, BlockGroups, CRC-32, Void
n=mkv_lacing.mkv
if ! have $n; then
  $FF -filter_complex "$(graph 3)" -map '[a]' -c:a libopus -b:a 96k -frame_duration 20 "$TMP/snd.opus"
  $FF -filter_complex "$(graph 3)" -map '[a]' -f s16le -c:a pcm_s16le "$TMP/snd.s16"
  python3 "$TOOLS" lacing "$TMP/$n" "$VP9/yt_elden.ivf" "$TMP/snd.opus" "$TMP/snd.s16"
  done_ $n "Matroska by hand: VP9 in BlockGroups (ReferenceBlock), Opus Xiph / EBML lacing, PCM fixed lacing, header stripping"
else note $n "Matroska by hand: VP9 in BlockGroups (ReferenceBlock), Opus Xiph / EBML lacing, PCM fixed lacing, header stripping"; fi

# 21 hand-made live WebM: unknown-size Segment and Clusters, no SeekHead / Cues / Duration
n=webm_live.webm
if ! have $n; then
  $FF -filter_complex "$(graph 5)" -map '[a]' -c:a libopus -b:a 128k -frame_duration 20 "$TMP/live.opus"
  python3 "$TOOLS" live "$TMP/$n" "$VP9/yt_costa4k_s.ivf" "$TMP/live.opus" 4.5
  done_ $n "WebM by hand as a live stream: VP9 2160p59.94 + Opus, Segment / Clusters of unknown size, no Cues"
else note $n "WebM by hand as a live stream: VP9 2160p59.94 + Opus, Segment / Clusters of unknown size, no Cues"; fi

# 22-24: many key frames (the x265 / YouTube streams have a key frame every 4 - 8 s: few landing places for seeks)
# 22 Matroska HEVC 720p re-encoded from the blizzard clip: x265 open GOP, a CRA (with RASL pictures) every 20 pictures
n=mkv_dense.mkv
if ! have $n; then
  $FF -i "$VP9/yt_blizzard.ivf" -filter_complex "$(graph 12)" -map 0:v:0 -map '[a]' -t 12 -vf scale=1280:720 \
    -c:v libx265 -preset fast -x265-params keyint=20:min-keyint=20:open-gop=1:bframes=4:scenecut=0:log-level=error \
    -c:a aac -b:a 128k "$TMP/$n"
  done_ $n "Matroska: HEVC 720p59.94 (x265), open GOP: a CRA every 20 pictures, Cues for each + AAC"
else note $n "Matroska: HEVC 720p59.94 (x265), open GOP: a CRA every 20 pictures, Cues for each + AAC"; fi

# 23 fragmented MP4, VP9 480p re-encoded from the Costa Rica clip, a key frame (and a fragment) every 30 pictures
n=fmp4_dense.mp4
if ! have $n; then
  $FF -i "$VP9/yt_costarica.webm" -filter_complex "$(graph 10)" -map 0:v:0 -map '[a]' -t 10 -vf scale=854:480 \
    -c:v libvpx-vp9 -g 30 -deadline realtime -cpu-used 8 -row-mt 1 -b:v 1500k -c:a libopus -b:a 96k \
    -movflags +frag_keyframe+empty_moov+default_base_moof "$TMP/$n"
  done_ $n "fragmented MP4: VP9 480p59.94 (libvpx), a key frame and a fragment every 30 pictures, mfra + Opus"
else note $n "fragmented MP4: VP9 480p59.94 (libvpx), a key frame and a fragment every 30 pictures, mfra + Opus"; fi

# 24 HEVC Annex B 540p re-encoded from the Elden clip: open GOP, a CRA every 24 pictures, B-frames
n=annexb_dense.h265
if ! have $n; then
  $FF -i "$VP9/yt_elden.ivf" -t 8 -vf scale=960:540 -c:v libx265 -preset fast \
    -x265-params keyint=24:min-keyint=24:open-gop=1:bframes=3:scenecut=0:log-level=error -f hevc "$TMP/$n"
  done_ $n "HEVC Annex B: x265 540p60, open GOP: a CRA with RASL pictures every 24 pictures"
else note $n "HEVC Annex B: x265 540p60, open GOP: a CRA with RASL pictures every 24 pictures"; fi

# 25 QuickTime .mov (ffmpeg -f mov: 'qt' brand, wide + mdat in front, the moov at the end, sound description
#    version 1 with esds inside a wave box) HEVC 1440p30 + AAC
n=mov_hevc_aac.mov
if ! have $n; then
  hevc elden_1440p30_25M 120
  $FF -i "$TMP/elden_1440p30_25M.mkv" -filter_complex "$(graph "$HDUR")" -map 0:v:0 -map '[a]' -c:v copy -tag:v hvc1 \
    -c:a aac -b:a 128k -t "$HDUR" -f mov "$TMP/$n"
  done_ $n "QuickTime: HEVC 1440p30 + AAC (sound description v1, esds in wave), moov at the end"
else note $n "QuickTime: HEVC 1440p30 + AAC (sound description v1, esds in wave), moov at the end"; fi

# 26 HEVC Annex B with 4 slices a picture (an access unit is one picture of several slice segments)
n=annexb_slices.hevc
if ! have $n; then
  cp "$HEVC/f12_slices.hevc" "$TMP/$n"
  done_ $n "HEVC Annex B: x265 832x480, 4 slices a picture"
else note $n "HEVC Annex B: x265 832x480, 4 slices a picture"; fi

# 27-32: what the browser must name as not playable (mp_demux_probe's reasons)
# 27 HEVC Main 10 in Matroska (the feature stream f31: 832x480, 10 bit)
n=mkv_hevc_main10.mkv
if ! have $n; then
  hevc f31_main10 8
  $FF -i "$TMP/f31_main10.mkv" -c:v copy "$TMP/$n"
  done_ $n "Matroska: HEVC Main 10 (10 bit) - not supported yet"
else note $n "Matroska: HEVC Main 10 (10 bit) - not supported yet"; fi

# 28 HEVC 4:2:2 as Annex B (the feature stream f32, Rext 8 bit)
n=annexb_422.hevc
if ! have $n; then
  cp "$HEVC/f32_422.hevc" "$TMP/$n"
  done_ $n "HEVC Annex B: Rext 4:2:2 8 bit - not supported yet"
else note $n "HEVC Annex B: Rext 4:2:2 8 bit - not supported yet"; fi

# 29 VP9 profile 2 (10 bit) in WebM, re-encoded from the Elden clip
n=webm_vp9_profile2.webm
if ! have $n; then
  $FF -i "$VP9/yt_elden.ivf" -filter_complex "$(graph 1)" -map 0:v:0 -map '[a]' -t 1 -vf scale=640:360 \
    -pix_fmt yuv420p10le -c:v libvpx-vp9 -deadline realtime -cpu-used 8 -b:v 800k -c:a libopus -b:a 64k "$TMP/$n"
  done_ $n "WebM: VP9 profile 2 (10 bit) 360p + Opus - not supported yet"
else note $n "WebM: VP9 profile 2 (10 bit) 360p + Opus - not supported yet"; fi

# 30 MPEG-2 video in Matroska
n=mkv_mpeg2.mkv
if ! have $n; then
  $FF -i "$VP9/yt_elden.ivf" -filter_complex "$(graph 1)" -map 0:v:0 -map '[a]' -t 1 -vf scale=720:576 \
    -c:v mpeg2video -b:v 4M -c:a aac -b:a 96k "$TMP/$n"
  done_ $n "Matroska: MPEG-2 video 576p + AAC - not supported yet"
else note $n "Matroska: MPEG-2 video 576p + AAC - not supported yet"; fi

# 31 sound only
n=webm_audio_only.webm
if ! have $n; then
  $FF -filter_complex "$(graph 3)" -map '[a]' -c:a libopus -b:a 96k "$TMP/$n"
  done_ $n "WebM: Opus only - no picture"
else note $n "WebM: Opus only - no picture"; fi

# 32 AVI (a container the player does not read yet)
n=avi_mpeg4.avi
if ! have $n; then
  $FF -i "$VP9/yt_elden.ivf" -filter_complex "$(graph 1)" -map 0:v:0 -map '[a]' -t 1 -vf scale=640:360 \
    -c:v mpeg4 -q:v 5 -c:a mp2 -b:a 128k "$TMP/$n"
  done_ $n "AVI: MPEG-4 part 2 + MP2 - the container is not supported yet"
else note $n "AVI: MPEG-4 part 2 + MP2 - the container is not supported yet"; fi

# check: every file there, parsed by ffprobe without an error, with the expected streams
bad=0
while IFS="$(printf '\t')" read -r name size what; do
  if ! ffprobe -v error -show_entries stream=codec_name -of csv=p=0 "$OUT/$name" > "$TMP/streams" 2> "$TMP/err" ||
     [ -s "$TMP/err" ] || [ ! -s "$TMP/streams" ]; then
    echo "mkmedia: $name: ffprobe: $(head -c 300 "$TMP/err")" >&2
    bad=1
  fi
done < "$TMP/list.tsv"
[ "$(wc -l < "$TMP/list.tsv" | tr -d ' ')" = 32 ] || { echo "mkmedia: not all 32 files listed" >&2; bad=1; }
[ $bad = 0 ] || exit 1
mv "$TMP/list.tsv" "$OUT/media.tsv"
echo "$STAMP" > "$OUT/.mkmedia.stamp"
echo "media in $OUT:"
awk -F '\t' '{ printf "  %-22s %10.1f MB  %s\n", $1, $2 / 1048576, $3 }' "$OUT/media.tsv"
echo "MEDIA OK"
