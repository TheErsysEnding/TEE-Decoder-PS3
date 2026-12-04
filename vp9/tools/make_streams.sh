#!/usr/bin/env bash
# TEE VP9 SPU Test: the test streams. VP9 profile 0 (8 bit 4:2:0) at 2560x1440, encoded YouTube-like with libvpx:
# 2-pass VBR, 4 tile columns, hidden alt-ref frames (packed into superframes), lag 25, a keyframe every 4 s,
# backward probability adaptation on (frame-parallel 0, the harder case for a decoder). Raw VP9 in IVF (one packet
# = one superframe): no container to parse. karts and synth are made on the fly in both passes (deterministic);
# only the slow mandelbrot zoom is made once as a lossless intermediate.
#   karts  - TEE-Karts intro v2 (TEE's own game), 1080p60 scaled up to 1440p (softer than native), 15 s from 24 s
#   synth  - testsrc2 with temporal noise (fixed seed), native 1440p, 10 s
#   mandel - mandelbrot zoom, native 1440p, 10 s
# Each source as 1440p60 at 12 Mbit/s (YouTube's 1440p60 VP9 is roughly 9-13) and 1440p30 at 8 Mbit/s.
# Usage: tools/make_streams.sh [outdir]   (default ~/Library/Caches/tee-vp9-streams; big files stay out of the project)
set -euo pipefail
OUT="${1:-$HOME/Library/Caches/tee-vp9-streams}"
mkdir -p "$OUT/log"
KARTS=${KARTS:?the path of the TEE Karts intro video (1080p60) - not part of this repository}
FF="ffmpeg -hide_banner -loglevel error -y"

src() {   # src <name> <fps>: the input options for ffmpeg
	case $1 in
	karts)  echo "-ss 24 -t 15 -i $KARTS -vf fps=$2,scale=2560:1440:flags=lanczos,format=yuv420p" ;;
	synth)  echo "-f lavfi -i testsrc2=s=2560x1440:r=60:d=10 -vf noise=alls=14:allf=t+u:all_seed=1234,fps=$2,format=yuv420p" ;;
	mandel) echo "-i $OUT/work/mandel.mkv -vf fps=$2,format=yuv420p" ;;
	esac
}

enc() {   # enc <name> <fps> <Mbit/s>
	local name=$1 fps=$2 br=$3 out="$OUT/${1}_1440p${2}_${3}M.ivf" g=$(( $2 * 4 ))
	[ -s "$out" ] && return 0
	local common=(-an -c:v libvpx-vp9 -profile:v 0 -pix_fmt yuv420p -b:v ${br}M -g $g -tile-columns 2 -frame-parallel 0
	              -auto-alt-ref 1 -lag-in-frames 25 -arnr-maxframes 7 -arnr-strength 3 -row-mt 1 -threads 4
	              -passlogfile "$OUT/log/${name}_${fps}_${br}")
	# shellcheck disable=SC2046
	$FF $(src "$name" "$fps") "${common[@]}" -deadline good -speed 4 -pass 1 -f null -
	# shellcheck disable=SC2046
	$FF $(src "$name" "$fps") "${common[@]}" -deadline good -speed 1 -pass 2 -f ivf "$out"
	echo "$out: $(stat -f %z "$out") bytes"
}

# the mandelbrot zoom is slow to compute (one thread): made once, in 5 parts at the same time, kept lossless
mkdir -p "$OUT/work"
if [ ! -s "$OUT/work/mandel.mkv" ]; then
	pids=()
	for k in 0 1 2 3 4; do
		read -r s0 s1 < <(awk -v k=$k 'BEGIN { printf "%.6f %.6f\n", 3 * 0.1 ^ (2 * k / 10), 3 * 0.1 ^ (2 * (k + 1) / 10) }')
		$FF -f lavfi -i "mandelbrot=s=2560x1440:r=60:maxiter=1000:start_scale=$s0:end_scale=$s1:end_pts=120" -t 2 \
			-vf format=yuv420p -c:v libx264 -preset ultrafast -qp 0 -pix_fmt yuv420p "$OUT/work/mandel_$k.mkv" &
		pids+=($!)
	done
	for p in "${pids[@]}"; do wait "$p"; done
	printf "file '%s'\n" "$OUT"/work/mandel_[0-4].mkv > "$OUT/work/mandel_list.txt"
	$FF -f concat -safe 0 -i "$OUT/work/mandel_list.txt" -c copy "$OUT/work/mandel.mkv"
fi

for name in karts synth mandel; do
	( enc "$name" 60 12; enc "$name" 30 8 ) &
done
wait
ls -la "$OUT"/*.ivf
