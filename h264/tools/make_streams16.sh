#!/usr/bin/env bash
# The stress test's three test videos at 16 Mbit/s (YouTube's 1080p60 H.264 stays below that, says TEE), made
# exactly like TEE CABAC SPU Test's streams/make_streams.sh (that folder stays unchanged): lossless 1080p60
# intermediates, then x264 preset medium, 2-pass ABR with a YouTube-like VBV (maxrate 1.5x, bufsize 2x),
# keyint 120, one slice per picture.
#   karts  - TEE-Karts intro v2 (TEE's own game), 15 s from 24 s on
#   synth  - testsrc2 with temporal noise, 10 s
#   mandel - mandelbrot zoom, 10 s
# Usage: tools/make_streams16.sh [outdir]   (default ~/Library/Caches/tee-decoder-streams; big files stay out
# of the project folder)
set -euo pipefail
OUT="${1:-$HOME/Library/Caches/tee-decoder-streams}"
WORK="$OUT/work"
mkdir -p "$WORK"
KARTS=${KARTS:?the path of the TEE Karts intro video (1080p60) - not part of this repository}
FF="ffmpeg -hide_banner -loglevel error -y"
LOSSLESS="-c:v libx264 -preset ultrafast -qp 0 -pix_fmt yuv420p"
[ -s "$WORK/karts.mkv" ] || $FF -ss 24 -t 15 -i "$KARTS" -an -vf "fps=60,format=yuv420p" $LOSSLESS "$WORK/karts.mkv"
[ -s "$WORK/synth.mkv" ] || $FF -f lavfi -i "testsrc2=s=1920x1080:r=60:d=10" -vf "noise=alls=14:allf=t+u,format=yuv420p" $LOSSLESS "$WORK/synth.mkv"
if [ ! -s "$WORK/mandel.mkv" ]; then
	pids=()
	for k in 0 1 2 3 4; do
		read s0 s1 < <(awk -v k=$k 'BEGIN { printf "%.6f %.6f\n", 3 * 0.1 ^ (2 * k / 10), 3 * 0.1 ^ (2 * (k + 1) / 10) }')
		$FF -f lavfi -i "mandelbrot=s=1920x1080:r=60:maxiter=1000:start_scale=$s0:end_scale=$s1:end_pts=120" -t 2 \
			-vf format=yuv420p -c:v libx264 -preset ultrafast -qp 0 -pix_fmt yuv420p "$WORK/mandel_$k.mkv" &
		pids+=($!)
	done
	for p in "${pids[@]}"; do wait "$p"; done
	printf "file '%s'\n" "$WORK"/mandel_[0-4].mkv > "$WORK/mandel_list.txt"
	$FF -f concat -safe 0 -i "$WORK/mandel_list.txt" -c copy "$WORK/mandel.mkv"
fi
X264="keyint=120:min-keyint=12:slices=1:cabac=1:8x8dct=1"
for src in karts synth mandel; do
	r=16
	out="$OUT/${src}_${r}M.264"
	[ -s "$out" ] && continue
	max=$(( r * 3 / 2 )); buf=$(( r * 2 ))
	common=(-i "$WORK/$src.mkv" -an -c:v libx264 -preset medium -profile:v high -level:v 4.2
	        -b:v ${r}M -maxrate ${max}M -bufsize ${buf}M -x264-params "$X264" -passlogfile "$WORK/${src}_${r}")
	$FF "${common[@]}" -pass 1 -f null -
	$FF "${common[@]}" -pass 2 -f h264 "$out"
	echo "$out: $(stat -f %z "$out") bytes"
done
