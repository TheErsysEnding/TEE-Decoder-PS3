#!/bin/bash
# make_streams.sh [feat|real|stress|all] : HEVC test streams for the TEE HEVC decoder.
#   feat   - small feature streams (832x480 unless named otherwise, 30 fps): each switches on one HEVC tool or a tool
#            combination, from the lossless 1080p60 clip of the VP9 project (hard_1080p60_ffv1.mkv)
#   real   - real-content clips in the five targets (1080p60, 1440p30, 1440p60, 4K30, 4K60), two rates each,
#            re-encoded from the YouTube sources of the VP9 test clips (2-pass, VBV)
#   stress - real clips with heavier encoder settings (preset slower, zerolatency, no WPP)
# Every x265 stream carries the MD5 decoded-picture-hash SEI (--hash 1); ffmpeg's framemd5 is the reference.
# The streams stay outside the repository: $HEVC_STREAMS (default ~/Library/Caches/tee-hevc-streams); the sources
# come from $VP9_STREAMS (default ~/Library/Caches/tee-vp9-streams). streams.tsv lists what was made.
set -euo pipefail
OUT=${HEVC_STREAMS:-$HOME/Library/Caches/tee-hevc-streams}
SRC=${VP9_STREAMS:-$HOME/Library/Caches/tee-vp9-streams}
mkdir -p "$OUT/log"
what=${1:-all}

y4m() {   # SRCFILE VF FRAMES : y4m on stdout
  ffmpeg -hide_banner -loglevel error -nostdin -i "$1" -vf "$2" -frames:v "$3" -pix_fmt yuv420p -f yuv4mpegpipe -strict -1 -
}
ref() {   # NAME : ffmpeg's framemd5 of NAME.hevc
  ffmpeg -hide_banner -loglevel error -nostdin -i "$OUT/$1.hevc" -f framemd5 -pix_fmt yuv420p "$OUT/$1.framemd5.tmp"
  mv "$OUT/$1.framemd5.tmp" "$OUT/$1.framemd5"
}
note() {  # NAME KIND FRAMES FPS KBPS OPTIONS : one line in streams.tsv (replacing an older line of NAME)
  local t="$OUT/streams.tsv"
  touch "$t"
  awk -F '\t' -v n="$1" '$1 != n' "$t" > "$t.tmp"
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$1" "$2" "$3" "$4" "$5" "$6" >> "$t.tmp"
  sort "$t.tmp" > "$t"; rm -f "$t.tmp"
}
have() { [[ -s "$OUT/$1.hevc" && -s "$OUT/$1.framemd5" ]]; }

feat() {  # NAME W H FRAMES [x265 options...]
  local n=$1 w=$2 h=$3 fr=$4; shift 4
  if have "$n"; then echo "skip $n"; note "$n" feat "$fr" 30 0 "$*"; return; fi
  y4m "$SRC/hard_1080p60_ffv1.mkv" "scale=$w:$h:flags=bicubic,fps=30" "$fr" |
    x265 --input - --y4m --fps 30 --hash 1 --csv "$OUT/log/$n.csv" --csv-log-level 2 "$@" -o "$OUT/$n.hevc.tmp" 2> "$OUT/log/$n.log"
  mv "$OUT/$n.hevc.tmp" "$OUT/$n.hevc"; ref "$n"; note "$n" feat "$fr" 30 0 "$*"; echo "made $n"
}
vt() {    # NAME W H FRAMES KBPS : Apple's hardware encoder (other encoder decisions, no hash SEI)
  local n=$1 w=$2 h=$3 fr=$4 kb=$5
  if have "$n"; then echo "skip $n"; note "$n" vt "$fr" 30 "$kb" videotoolbox; return; fi
  ffmpeg -hide_banner -loglevel error -nostdin -i "$SRC/hard_1080p60_ffv1.mkv" -vf "scale=$w:$h:flags=bicubic,fps=30" \
    -frames:v "$fr" -pix_fmt yuv420p -c:v hevc_videotoolbox -b:v "${kb}k" -f hevc "$OUT/$n.hevc.tmp"
  mv "$OUT/$n.hevc.tmp" "$OUT/$n.hevc"; ref "$n"; note "$n" vt "$fr" 30 "$kb" videotoolbox; echo "made $n"
}
real() {  # NAME SRC VF FRAMES FPS KBPS [x265 options...]
  local n=$1 s=$2 vf=$3 fr=$4 fps=$5 kb=$6; shift 6
  if have "$n"; then echo "skip $n"; note "$n" real "$fr" "$fps" "$kb" "$*"; return; fi
  local st="$OUT/log/$n" rc=(--bitrate "$kb" --vbv-maxrate $((kb * 3 / 2)) --vbv-bufsize $((kb * 2)))
  y4m "$SRC/$s" "$vf" "$fr" | x265 --input - --y4m --fps "$fps" "${rc[@]}" --pass 1 --stats "$st.stats" --hash 1 "$@" \
    -o /dev/null 2> "$st.pass1.log"
  y4m "$SRC/$s" "$vf" "$fr" | x265 --input - --y4m --fps "$fps" "${rc[@]}" --pass 2 --stats "$st.stats" --hash 1 \
    --csv "$st.csv" --csv-log-level 2 "$@" -o "$OUT/$n.hevc.tmp" 2> "$st.pass2.log"
  mv "$OUT/$n.hevc.tmp" "$OUT/$n.hevc"; ref "$n"; note "$n" real "$fr" "$fps" "$kb" "$*"; echo "made $n"
}

if [[ $what == feat || $what == all ]]; then
  W=832; H=480; F=48; Q=(--qp 27)
  feat f01_intra_nolf   $W $H 16 --keyint 1 --no-sao --no-deblock "${Q[@]}"
  feat f02_intra        $W $H 16 --keyint 1 "${Q[@]}"
  feat f03_p1_nolf      $W $H $F --bframes 0 --ref 1 --no-weightp --no-temporal-mvp --no-sao --no-deblock "${Q[@]}"
  feat f04_p            $W $H $F --bframes 0 --ref 3 "${Q[@]}"
  feat f05_b            $W $H $F "${Q[@]}"
  feat f06_tools        $W $H $F --rect --amp --tskip --weightb --max-merge 5 --ref 5 --rd 6 --rdoq-level 2 \
                                 --tu-intra-depth 4 --tu-inter-depth 4 --limit-refs 0 "${Q[@]}"
  feat f07_ctu32        $W $H $F --ctu 32 "${Q[@]}"
  feat f08_ctu16        $W $H $F --ctu 16 --min-cu-size 8 "${Q[@]}"
  feat f09_scaling      $W $H $F --scaling-list default "${Q[@]}"
  feat f10_lossless     $W $H 12 --lossless
  feat f11_culossless   $W $H 24 --cu-lossless --qp 18
  feat f12_slices       $W $H $F --slices 4 "${Q[@]}"
  feat f13_nowpp        $W $H $F --no-wpp "${Q[@]}"
  feat f14_cip          $W $H $F --constrained-intra "${Q[@]}"
  feat f15_qp4          $W $H 12 --qp 4
  feat f16_qp51         $W $H $F --qp 51
  feat f17_qg           $W $H $F --aq-mode 2 --qg-size 8 --cbqpoffs 3 --crqpoffs -2 --crf 24
  feat f18_dbkoffs      $W $H $F --deblock 6:-6 --qp 32
  feat f19_odd          1000 562 $F "${Q[@]}"
  feat f20_cra          $W $H 72 --keyint 24 --open-gop "${Q[@]}"
  feat f21_nostrong     $W $H $F --no-strong-intra-smoothing "${Q[@]}"
  feat f22_nosignhide   $W $H $F --no-signhide "${Q[@]}"
  feat f23_refs         $W $H $F --ref 8 --bframes 8 "${Q[@]}"
  feat f24_tiny         200 120 $F "${Q[@]}"
  feat f25_maxtu8       $W $H $F --max-tu-size 8 "${Q[@]}"
  feat f26_maxtu4       $W $H 24 --max-tu-size 4 --keyint 12 "${Q[@]}"
  feat f27_zerolat      $W $H $F --tune zerolatency "${Q[@]}"
  feat f28_mincu16      $W $H $F --min-cu-size 16 "${Q[@]}"
  feat f29_crf_slow     $W $H $F --preset slower --crf 20
  vt   f30_vt           $W $H $F 3000
fi

if [[ $what == real || $what == all ]]; then
  YT=youtube; S1080="scale=1920:1080:flags=lanczos"
  real costa_1080p60_8M     $YT/yt_costarica.ivf   "$S1080"            600 60000/1001  8000
  real costa_1080p60_20M    $YT/yt_costarica.ivf   "$S1080"            600 60000/1001 20000
  real elden_1080p60_8M     $YT/yt_elden.ivf       "$S1080"            480 60          8000
  real elden_1080p60_20M    $YT/yt_elden.ivf       "$S1080"            480 60         20000
  real elden_1440p30_10M    $YT/yt_elden.ivf       "fps=30"            240 30         10000
  real elden_1440p30_25M    $YT/yt_elden.ivf       "fps=30"            240 30         25000
  real costa_1440p30_10M    $YT/yt_costarica.ivf   "fps=30000/1001"    552 30000/1001 10000
  real costa_1440p30_25M    $YT/yt_costarica.ivf   "fps=30000/1001"    552 30000/1001 25000
  real elden_1440p60_15M    $YT/yt_elden.ivf       "null"              480 60         15000
  real elden_1440p60_35M    $YT/yt_elden.ivf       "null"              480 60         35000
  real blizzard_1440p60_15M $YT/yt_blizzard.ivf    "null"              600 60000/1001 15000
  real blizzard_1440p60_35M $YT/yt_blizzard.ivf    "null"              600 60000/1001 35000
  real london_4k30_20M      $YT/yt_london4k.ivf    "null"              601 30000/1001 20000
  real london_4k30_50M      $YT/yt_london4k.ivf    "null"              601 30000/1001 50000
  real forest_4k30_20M      $YT/yt_forest4k.ivf    "null"              450 30         20000
  real forest_4k30_50M      $YT/yt_forest4k.ivf    "null"              450 30         50000
  real fireworks_4k30_20M   $YT/yt_fireworks4k.ivf "null"              618 30000/1001 20000
  real fireworks_4k30_50M   $YT/yt_fireworks4k.ivf "null"              618 30000/1001 50000
  real costa_4k60_30M       $YT/yt_costarica4k.ivf "null"              600 60000/1001 30000
  real costa_4k60_50M       $YT/yt_costarica4k.ivf "null"              600 60000/1001 50000
fi

if [[ $what == stress || $what == all ]]; then
  YT=youtube; S1080="scale=1920:1080:flags=lanczos"
  real elden_1080p60_20M_nowpp  $YT/yt_elden.ivf    "$S1080" 480 60         20000 --no-wpp
  real elden_1080p60_20M_zl     $YT/yt_elden.ivf    "$S1080" 480 60         20000 --tune zerolatency
  real elden_1080p60_20M_slower $YT/yt_elden.ivf    "$S1080" 240 60         20000 --preset slower
  real london_4k30_50M_slower   $YT/yt_london4k.ivf "null"   300 30000/1001 50000 --preset slower
fi
echo "STREAMS DONE $what"
