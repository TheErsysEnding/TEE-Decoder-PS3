#!/bin/sh
# mkimages.sh - the test pictures of the TEE Media Player PS3's picture module (leaf 2.6, gate G1), made on the Mac and
# never downloaded:
#   - test charts (player/tests/image/mkcharts.py, python3 -I, standard library only: PNG and BMP written by the script
#     itself) drawn so that a wrong display shows at a glance - colour bars, a gray ramp 0..255, a 1-pixel checkerboard
#     and grid, a 1-pixel border in its own colour on every edge, big corner markers, arrows with OBEN / UNTEN / LINKS
#     / RECHTS, circles - at sizes from 16 x 16 to 9000 x 9000; the upright RGB chart of every size is the truth the
#     tests compute the expected scaled result from (chart_<W>x<H>.png, with its markers in chart_<W>x<H>.png.chart);
#   - from the charts: PNG (RGB, RGBA, gray, gray + alpha, palette, palette + tRNS, 16 bits, 1 / 2 / 4 bits, Adam7
#     interlaced, every filter type, many small IDAT chunks, a large zTXt before IDAT), BMP (24, top-down 24, 32 with
#     alpha, 8 with palette, 16 as 565), GIF (ffmpeg's palette; with transparency; animated - its first frame counts),
#     JPEG (ffmpeg's mjpeg: 4:2:0, 4:2:2, 4:4:4 - its 4:4:4 has every component sampled 1 x 2; libjpeg-turbo's
#     cjpeg / jpegtran: gray with one component, 4:4:0, 4:4:4 sampled 1 x 1, 4:1:1, RGB without colour transform,
#     progressive, restart markers, a 200 KB APP2 before the frame header - ffmpeg's encoder makes neither gray nor
#     4:4:0: it turns them into 4:4:4);
#   - every EXIF orientation 1 - 8, in both byte orders (II with a minimal IFD0, MM with a camera-like one), one with
#     the APP1 after JFIF's APP0, and six broken EXIF blocks that must read as orientation 1: the chart stored turned
#     the other way round, so that a viewer that applies the orientation shows it upright;
#   - a 12-megapixel photo (a 4:3 crop of a frame of the VP9 project's 4K Costa Rica clip, scaled to 4000 x 3000 with
#     lanczos, a sensor's grain, about 4 MB like a camera's JPEG, camera-like EXIF) and a 3:4 crop taken upright
#     (3000 x 4000) stored landscape with orientation 6;
#   - broken files (empty, text, cut, damaged, headers claiming 16000 / 20000 pixels a side, a PNG whose zlib data
#     inflate to 400 MB, a PNG whose IDAT claims 500 MB) and formats the player does not read (arithmetic, lossless
#     and 12-bit JPEG, TIFF, WebP / HEIC / AVIF headers).
# Output: $PLAYER_MEDIA/images (default ~/Library/Caches/tee-player-media/images) and its list images.tsv:
#   name, bytes, format, width, height (as displayed), EXIF orientation, truth (the upright chart / photo or -),
#   expect (ok: decodes; big: decodes when the limits allow it, else "Bild zu groß"; refuse: "Bild zu groß"; broken:
#   refused with a reason; any: either, never a crash; empty / nopic / unsupported: those reasons), lossless (1: the
#   decode must equal ffmpeg's exactly), what it tests.
# Files already there are kept while this script and mkcharts.py are unchanged (stamp .mkimages.stamp); a change
# makes everything anew. Checks every listed file with ffprobe (format and stored size), prints the list and
# "IMAGE MEDIA OK"; exits non-zero when anything is missing or not what it claims.
set -eu

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
PY="$ROOT/player/tests/image/mkcharts.py"
OUT=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/images
VP9=${VP9_STREAMS:-$HOME/Library/Caches/tee-vp9-streams}/youtube
TMP="$OUT/.tmp"

for t in ffmpeg ffprobe python3 jpegtran cjpeg; do
  command -v $t >/dev/null 2>&1 || { echo "mkimages: $t is missing (jpegtran / cjpeg: Homebrew's jpeg-turbo)" >&2; exit 1; }
done
[ -s "$VP9/yt_costarica4k.ivf" ] || { echo "mkimages: $VP9/yt_costarica4k.ivf is missing (the VP9 project's clips)" >&2; exit 1; }

mkdir -p "$OUT"
STAMP=$(cat "$0" "$PY" | shasum | cut -c1-16)
if [ "$(cat "$OUT/.mkimages.stamp" 2>/dev/null || true)" != "$STAMP" ]; then
  echo "mkimages: new or changed script: making every picture anew"
  find "$OUT" -maxdepth 1 -type f ! -name '.mkimages.stamp' -delete
fi
rm -rf "$TMP"
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
: > "$TMP/list.tsv"

FF="ffmpeg -nostdin -hide_banner -loglevel error -y"
py() { python3 -I "$PY" "$@"; }
have() { [ -e "$OUT/$1" ]; }
# add NAME FORMAT W H ORIENT TRUTH EXPECT LOSSLESS NOTE: lists a made file
add() {
  [ -e "$OUT/$1" ] || { echo "mkimages: $1 was not made" >&2; exit 1; }
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$1" "$(wc -c < "$OUT/$1" | tr -d ' ')" "$2" "$3" "$4" "$5" "$6" \
    "$7" "$8" "$9" >> "$TMP/list.tsv"
}
# chart W H: the upright RGB chart, the truth of its size
chart() {
  n="chart_$1x$2.png"
  have "$n" || { py chart "$1" "$2" "$TMP/$n"; mv "$TMP/$n.chart" "$OUT/$n.chart"; mv "$TMP/$n" "$OUT/$n"; }
}
# jpeg NAME SRC PIXFMT [QUALITY]: ffmpeg's mjpeg of a PNG
jpeg() {
  have "$1" || { $FF -i "$OUT/$2" -pix_fmt "$3" -q:v "${4:-2}" "$TMP/$1"; mv "$TMP/$1" "$OUT/$1"; }
}

# ---- the charts (truths and PNG RGB pictures) --------------------------------------------------------------------
for s in 16x16 17x13 64x48 333x201 320x240 640x480 480x640 1920x1080 4000x3000 6000x4000 8000x8000; do
  chart "${s%x*}" "${s#*x}"
done
add chart_16x16.png PNG 16 16 1 chart_16x16.png ok 1 "chart 16 x 16 PNG RGB (the smallest)"
add chart_17x13.png PNG 17 13 1 chart_17x13.png ok 1 "chart 17 x 13 PNG RGB (odd sizes)"
add chart_64x48.png PNG 64 48 1 chart_64x48.png ok 1 "chart 64 x 48 PNG RGB"
add chart_333x201.png PNG 333 201 1 chart_333x201.png ok 1 "chart 333 x 201 PNG RGB (odd sizes)"
add chart_320x240.png PNG 320 240 1 chart_320x240.png ok 1 "chart 320 x 240 PNG RGB"
add chart_640x480.png PNG 640 480 1 chart_640x480.png ok 1 "chart 640 x 480 PNG RGB"
add chart_480x640.png PNG 480 640 1 chart_480x640.png ok 1 "chart 480 x 640 PNG RGB (portrait)"
add chart_1920x1080.png PNG 1920 1080 1 chart_1920x1080.png ok 1 "chart 1920 x 1080 PNG RGB"
add chart_4000x3000.png PNG 4000 3000 1 chart_4000x3000.png big 1 "chart 12 MP PNG RGB"
add chart_6000x4000.png PNG 6000 4000 1 chart_6000x4000.png big 1 "chart 24 MP PNG RGB (more than the budget)"
add chart_8000x8000.png PNG 8000 8000 1 chart_8000x8000.png refuse 1 "chart 64 MP PNG RGB (more than the budget)"

# ---- PNG kinds -----------------------------------------------------------------------------------------------------
pngk() {   # NAME W H KIND [options...]
  n=$1; w=$2; h=$3; k=$4; shift 4
  have "$n" || { py chart "$w" "$h" "$TMP/$n" --kind "$k" "$@"; rm -f "$TMP/$n.chart"; mv "$TMP/$n" "$OUT/$n"; }
}
pngk png_rgb_filters_640x480.png 640 480 rgb --filters
pngk png_rgba_640x480.png 640 480 rgba --filters
pngk png_rgba_1920x1080.png 1920 1080 rgba
pngk png_rgba_4000x3000.png 4000 3000 rgba
pngk png_gray_640x480.png 640 480 gray --filters
pngk png_graya_333x201.png 333 201 graya --filters
pngk png_pal_640x480.png 640 480 pal --filters
pngk png_paltrns_640x480.png 640 480 paltrns
pngk png_rgb16_333x201.png 333 201 rgb16 --filters
pngk png_rgba16_333x201.png 333 201 rgba16
pngk png_gray16_333x201.png 333 201 gray16
pngk png_gray1_333x201.png 333 201 gray1 --filters
pngk png_gray2_333x201.png 333 201 gray2
pngk png_gray4_333x201.png 333 201 gray4 --filters
pngk png_interlace_rgb_640x480.png 640 480 rgb --interlace --filters
pngk png_interlace_rgba_333x201.png 333 201 rgba --interlace
pngk png_interlace_pal_333x201.png 333 201 pal --interlace
pngk png_idat4k_640x480.png 640 480 rgb --idat 4096
have png_ztxt_640x480.png || { py pngchunk "$OUT/chart_640x480.png" "$TMP/z.png" 100; mv "$TMP/z.png" "$OUT/png_ztxt_640x480.png"; }
have png_mixed_1920x1080.png || { $FF -i "$OUT/chart_1920x1080.png" -pred mixed "$TMP/m.png"; mv "$TMP/m.png" "$OUT/png_mixed_1920x1080.png"; }
add png_rgb_filters_640x480.png PNG 640 480 1 chart_640x480.png ok 1 "PNG RGB, filters None / Sub / Up / Average / Paeth"
add png_rgba_640x480.png PNG 640 480 1 - ok 1 "PNG RGBA (gradient, half and fully transparent areas), all filters"
add png_rgba_1920x1080.png PNG 1920 1080 1 - ok 1 "PNG RGBA 1920 x 1080"
add png_rgba_4000x3000.png PNG 4000 3000 1 - big 1 "PNG RGBA 12 MP (near the budget)"
add png_gray_640x480.png PNG 640 480 1 - ok 1 "PNG gray 8 bits"
add png_graya_333x201.png PNG 333 201 1 - ok 1 "PNG gray + alpha"
add png_pal_640x480.png PNG 640 480 1 - ok 1 "PNG palette"
add png_paltrns_640x480.png PNG 640 480 1 - ok 1 "PNG palette with tRNS (8 alpha levels)"
add png_rgb16_333x201.png PNG 333 201 1 - ok 1 "PNG RGB 16 bits (low bytes vary)"
add png_rgba16_333x201.png PNG 333 201 1 - ok 1 "PNG RGBA 16 bits"
add png_gray16_333x201.png PNG 333 201 1 - ok 1 "PNG gray 16 bits"
add png_gray1_333x201.png PNG 333 201 1 - ok 1 "PNG gray 1 bit"
add png_gray2_333x201.png PNG 333 201 1 - ok 1 "PNG gray 2 bits"
add png_gray4_333x201.png PNG 333 201 1 - ok 1 "PNG gray 4 bits"
add png_interlace_rgb_640x480.png PNG 640 480 1 chart_640x480.png ok 1 "PNG RGB Adam7 interlaced, all filters"
add png_interlace_rgba_333x201.png PNG 333 201 1 - ok 1 "PNG RGBA Adam7 interlaced"
add png_interlace_pal_333x201.png PNG 333 201 1 - ok 1 "PNG palette Adam7 interlaced"
add png_idat4k_640x480.png PNG 640 480 1 chart_640x480.png ok 1 "PNG RGB in 4 KB IDAT chunks"
add png_ztxt_640x480.png PNG 640 480 1 chart_640x480.png ok 1 "PNG RGB with a 100 KB zTXt before IDAT"
add png_mixed_1920x1080.png PNG 1920 1080 1 chart_1920x1080.png ok 1 "PNG RGB from ffmpeg (pred mixed)"

# ---- BMP --------------------------------------------------------------------------------------------------------
for k in "bmp24 640 480" "bmp24 1920 1080" "bmp24td 333 201" "bmp32 640 480" "bmp8 640 480" "bmp16 333 201"; do
  set -- $k
  n="$1_$2x$3.bmp"
  have "$n" || { py chart "$2" "$3" "$TMP/$n" --kind "$1"; rm -f "$TMP/$n.chart"; mv "$TMP/$n" "$OUT/$n"; }
done
add bmp24_640x480.bmp BMP 640 480 1 chart_640x480.png ok 1 "BMP 24 bits, bottom-up"
add bmp24_1920x1080.bmp BMP 1920 1080 1 chart_1920x1080.png ok 1 "BMP 24 bits 1920 x 1080"
add bmp24td_333x201.bmp BMP 333 201 1 chart_333x201.png ok 1 "BMP 24 bits, top-down rows, odd width (row padding)"
add bmp32_640x480.bmp BMP 640 480 1 - ok 1 "BMP 32 bits with alpha (V5 header, bit fields)"
add bmp8_640x480.bmp BMP 640 480 1 - ok 1 "BMP 8 bits, palette"
add bmp16_333x201.bmp BMP 333 201 1 - ok 1 "BMP 16 bits 565"

# ---- GIF --------------------------------------------------------------------------------------------------------
have gif_640x480.gif || { $FF -i "$OUT/chart_640x480.png" -vf "split[a][b];[a]palettegen=reserve_transparent=0[p];[b][p]paletteuse=dither=none" "$TMP/g.gif"; mv "$TMP/g.gif" "$OUT/gif_640x480.gif"; }
have gif_alpha_333x201.gif || { py chart 333 201 "$TMP/a.png" --kind rgba; $FF -i "$TMP/a.png" -vf "split[a][b];[a]palettegen=reserve_transparent=1[p];[b][p]paletteuse=dither=none:alpha_threshold=128" "$TMP/g.gif"; mv "$TMP/g.gif" "$OUT/gif_alpha_333x201.gif"; }
have gif_anim_320x240.gif || { $FF -i "$OUT/chart_320x240.png" -filter_complex "[0]split[a][b];[b]negate[n];[a][n]concat=n=2,split[c][d];[c]palettegen=reserve_transparent=0[p];[d][p]paletteuse=dither=none" -r 2 "$TMP/g.gif"; mv "$TMP/g.gif" "$OUT/gif_anim_320x240.gif"; }
add gif_640x480.gif GIF 640 480 1 chart_640x480.png ok 1 "GIF (ffmpeg's palette of the chart)"
add gif_alpha_333x201.gif GIF 333 201 1 - ok 1 "GIF with transparency"
add gif_anim_320x240.gif GIF 320 240 1 chart_320x240.png ok 1 "GIF with two frames (the first counts)"

# ---- JPEG ---------------------------------------------------------------------------------------------------------
for s in 16x16 17x13 64x48 333x201 640x480 1920x1080 4000x3000 6000x4000 8000x8000; do
  jpeg "jpeg420_$s.jpg" "chart_$s.png" yuvj420p
done
jpeg jpeg444_640x480.jpg chart_640x480.png yuvj444p
jpeg jpeg444_1920x1080.jpg chart_1920x1080.png yuvj444p
jpeg jpeg444_4000x3000.jpg chart_4000x3000.png yuvj444p
jpeg jpeg444_8000x8000.jpg chart_8000x8000.png yuvj444p
jpeg jpeg422_640x480.jpg chart_640x480.png yuvj422p
for s in 333x201 640x480 1920x1080; do
  have "chart_$s.ppm" || $FF -i "$OUT/chart_$s.png" -pix_fmt rgb24 "$OUT/chart_$s.ppm"
done
# cj NAME PPM OPTIONS...: libjpeg-turbo's encoder
cj() {
  n=$1; src=$2; shift 2
  have "$n" || { cjpeg "$@" -outfile "$TMP/$n" "$OUT/$src"; mv "$TMP/$n" "$OUT/$n"; }
}
cj jpeg440_333x201.jpg chart_333x201.ppm -quality 95 -sample 1x2,1x1,1x1
cj jpeg444c_640x480.jpg chart_640x480.ppm -quality 95 -sample 1x1,1x1,1x1
cj jpeggray_640x480.jpg chart_640x480.ppm -quality 92 -grayscale
cj jpeggray_1920x1080.jpg chart_1920x1080.ppm -quality 92 -grayscale
have jpeg420_9000x9000.jpg || { py chart 9000 9000 "$TMP/c9.png"; $FF -i "$TMP/c9.png" -pix_fmt yuvj420p -q:v 2 "$TMP/j9.jpg"; rm -f "$TMP/c9.png" "$TMP/c9.png.chart"; mv "$TMP/j9.jpg" "$OUT/jpeg420_9000x9000.jpg"; }
prog() {   # NAME SRC.jpg
  have "$1" || { jpegtran -progressive -copy all -outfile "$TMP/$1" "$OUT/$2"; mv "$TMP/$1" "$OUT/$1"; }
}
prog jpegprog420_640x480.jpg jpeg420_640x480.jpg
prog jpegprog444_640x480.jpg jpeg444_640x480.jpg
prog jpegprog420_4000x3000.jpg jpeg420_4000x3000.jpg
prog jpegprog420_6000x4000.jpg jpeg420_6000x4000.jpg
prog jpegprog420_8000x8000.jpg jpeg420_8000x8000.jpg
have jpegrst_640x480.jpg || { jpegtran -restart 1 -copy all -outfile "$TMP/r.jpg" "$OUT/jpeg420_640x480.jpg"; mv "$TMP/r.jpg" "$OUT/jpegrst_640x480.jpg"; }
have jpeg_bigapp_640x480.jpg || { py bigapp "$OUT/jpeg420_640x480.jpg" "$TMP/b.jpg" 200; mv "$TMP/b.jpg" "$OUT/jpeg_bigapp_640x480.jpg"; }
have jpeg411_333x201.jpg || { cjpeg -quality 95 -sample 4x1,1x1,1x1 -outfile "$TMP/q.jpg" "$OUT/chart_333x201.ppm"; mv "$TMP/q.jpg" "$OUT/jpeg411_333x201.jpg"; }
have jpegrgb_333x201.jpg || { cjpeg -quality 95 -rgb -outfile "$TMP/q.jpg" "$OUT/chart_333x201.ppm"; mv "$TMP/q.jpg" "$OUT/jpegrgb_333x201.jpg"; }
for s in 16x16 17x13 64x48 333x201 640x480 1920x1080; do
  add "jpeg420_$s.jpg" JPEG "${s%x*}" "${s#*x}" 1 "chart_$s.png" ok 0 "JPEG 4:2:0 baseline $s"
done
add jpeg420_4000x3000.jpg JPEG 4000 3000 1 chart_4000x3000.png big 0 "JPEG 4:2:0 12 MP"
add jpeg420_6000x4000.jpg JPEG 6000 4000 1 chart_6000x4000.png big 0 "JPEG 4:2:0 24 MP"
add jpeg420_8000x8000.jpg JPEG 8000 8000 1 chart_8000x8000.png big 0 "JPEG 4:2:0 64 MP (TEE's 8000 x 8000)"
add jpeg420_9000x9000.jpg JPEG 9000 9000 1 - refuse 0 "JPEG 4:2:0 81 MP (more than the budget)"
add jpeg444_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG 4:4:4"
add jpeg444_1920x1080.jpg JPEG 1920 1080 1 chart_1920x1080.png ok 0 "JPEG 4:4:4 1920 x 1080"
add jpeg444_4000x3000.jpg JPEG 4000 3000 1 chart_4000x3000.png big 0 "JPEG 4:4:4 12 MP"
add jpeg444_8000x8000.jpg JPEG 8000 8000 1 - refuse 0 "JPEG 4:4:4 64 MP (more than the budget)"
add jpeg422_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG 4:2:2"
add jpeg440_333x201.jpg JPEG 333 201 1 chart_333x201.png ok 0 "JPEG 4:4:0 (vertical chroma halving, cjpeg)"
add jpeg444c_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG 4:4:4 sampled 1 x 1 (cjpeg)"
add jpeggray_640x480.jpg JPEG 640 480 1 - ok 0 "JPEG gray (one component, cjpeg)"
add jpeggray_1920x1080.jpg JPEG 1920 1080 1 - ok 0 "JPEG gray 1920 x 1080 (one component, cjpeg)"
add jpegprog420_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG progressive 4:2:0 (jpegtran)"
add jpegprog444_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG progressive 4:4:4 (jpegtran)"
add jpegprog420_4000x3000.jpg JPEG 4000 3000 1 chart_4000x3000.png big 0 "JPEG progressive 4:2:0 12 MP"
add jpegprog420_6000x4000.jpg JPEG 6000 4000 1 chart_6000x4000.png big 0 "JPEG progressive 4:2:0 24 MP"
add jpegprog420_8000x8000.jpg JPEG 8000 8000 1 - refuse 0 "JPEG progressive 4:2:0 64 MP (more than the budget)"
add jpegrst_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG with restart markers every MCU row"
add jpeg_bigapp_640x480.jpg JPEG 640 480 1 chart_640x480.png ok 0 "JPEG with a 200 KB APP2 before the frame header"
add jpeg411_333x201.jpg JPEG 333 201 1 chart_333x201.png ok 0 "JPEG 4:1:1 (cjpeg)"
add jpegrgb_333x201.jpg JPEG 333 201 1 chart_333x201.png ok 0 "JPEG RGB without colour transform (cjpeg -rgb)"

# ---- EXIF orientations ------------------------------------------------------------------------------------------
oriented() {   # NAME ORIENT PIXFMT ORDER STYLE
  have "$1" || {
    py chart 320 240 "$TMP/o.png" --orient "$2"
    $FF -i "$TMP/o.png" -pix_fmt "$3" -q:v 2 "$TMP/o.jpg"
    py exif "$TMP/o.jpg" "$TMP/e.jpg" "$2" --order "$4" --style "$5"
    rm -f "$TMP/o.png" "$TMP/o.png.chart" "$TMP/o.jpg"
    mv "$TMP/e.jpg" "$OUT/$1"
  }
}
for o in 1 2 3 4 5 6 7 8; do
  oriented "exif_o${o}_II.jpg" $o yuvj444p II min
  oriented "exif_o${o}_MM.jpg" $o yuvj420p MM full
  add "exif_o${o}_II.jpg" JPEG 320 240 $o chart_320x240.png ok 0 "EXIF orientation $o, II, minimal IFD0, 4:4:4"
  add "exif_o${o}_MM.jpg" JPEG 320 240 $o chart_320x240.png ok 0 "EXIF orientation $o, MM, camera-like IFD0, 4:2:0"
done
oriented exif_o6_afterjfif.jpg 6 yuvj444p II afterjfif
add exif_o6_afterjfif.jpg JPEG 320 240 6 chart_320x240.png ok 0 "EXIF orientation 6 after the JFIF APP0"
for st in badorder badmagic badifd cut badvalue badtype; do
  have "exif_bad_$st.jpg" || { py exif "$OUT/jpeg420_333x201.jpg" "$TMP/e.jpg" 6 --order MM --style "$st"; mv "$TMP/e.jpg" "$OUT/exif_bad_$st.jpg"; }
  add "exif_bad_$st.jpg" JPEG 333 201 1 chart_333x201.png ok 0 "broken EXIF ($st) claiming 6: read as orientation 1"
done

# ---- the photo ----------------------------------------------------------------------------------------------------
# (a 4:3 crop scaled up with lanczos, a sensor's grain added, encoded at the finest quantizer: about 4 MB like a camera's)
GRAIN="format=yuv444p,noise=alls=10:allf=t+u,format=rgb24"
have photo_12mp_src.png || { $FF -ss 6 -i "$VP9/yt_costarica4k.ivf" -frames:v 1 -vf "crop=2880:2160,scale=4000:3000:flags=lanczos,$GRAIN" "$TMP/p.png"; mv "$TMP/p.png" "$OUT/photo_12mp_src.png"; }
have photo_12mp.jpg || { $FF -i "$OUT/photo_12mp_src.png" -pix_fmt yuvj420p -qmin 1 -q:v 1 "$TMP/p.jpg"; py exif "$TMP/p.jpg" "$TMP/e.jpg" 1 --order II --style full; mv "$TMP/e.jpg" "$OUT/photo_12mp.jpg"; }
have photo_12mp_o6_src.png || { $FF -ss 6 -i "$VP9/yt_costarica4k.ivf" -frames:v 1 -vf "crop=1620:2160:1250:0,scale=3000:4000:flags=lanczos,$GRAIN" "$TMP/p.png"; mv "$TMP/p.png" "$OUT/photo_12mp_o6_src.png"; }
have photo_12mp_o6.jpg || { $FF -i "$OUT/photo_12mp_o6_src.png" -vf transpose=cclock -pix_fmt yuvj420p -qmin 1 -q:v 1 "$TMP/p.jpg"; py exif "$TMP/p.jpg" "$TMP/e.jpg" 6 --order MM --style full; mv "$TMP/e.jpg" "$OUT/photo_12mp_o6.jpg"; }
add photo_12mp.jpg JPEG 4000 3000 1 photo_12mp_src.png big 0 "12 MP photo (Costa Rica 4K frame, grain), camera EXIF"
add photo_12mp_o6.jpg JPEG 3000 4000 6 photo_12mp_o6_src.png big 0 "12 MP photo taken upright: stored 4000 x 3000, EXIF 6"

# ---- broken files -------------------------------------------------------------------------------------------------
have zero.jpg || : > "$OUT/zero.jpg"
have text.jpg || py fake "$OUT/text.jpg" text
have trunc50.jpg || py truncate "$OUT/jpeg420_640x480.jpg" "$OUT/trunc50.jpg" 0.5
have trunc_hdr.jpg || py truncate "$OUT/jpeg420_640x480.jpg" "$OUT/trunc_hdr.jpg" 0.004
have corrupt.jpg || py corrupt "$OUT/jpeg420_640x480.jpg" "$OUT/corrupt.jpg" 7 40
have trunc60.png || py truncate "$OUT/png_rgb_filters_640x480.png" "$OUT/trunc60.png" 0.6
have corrupt.png || py corrupt "$OUT/png_rgb_filters_640x480.png" "$OUT/corrupt.png" 11 40
have trunc50.gif || py truncate "$OUT/gif_640x480.gif" "$OUT/trunc50.gif" 0.5
have trunc50.bmp || py truncate "$OUT/bmp24_640x480.bmp" "$OUT/trunc50.bmp" 0.5
have huge20000.jpg || py patchsof "$OUT/jpeg420_640x480.jpg" "$OUT/huge20000.jpg" 20000 20000
have big16000.jpg || py patchsof "$OUT/jpeg420_640x480.jpg" "$OUT/big16000.jpg" 16000 16000
have pngbig16000.png || py pngbig "$OUT/pngbig16000.png" 16000 16000
have pngbomb.png || py pngbomb "$OUT/pngbomb.png" 1000 1000 400
have pngidatlie.png || py pngidatlie "$OUT/pngidatlie.png" 640 480 500
add zero.jpg - 0 0 1 - empty 0 "an empty file"
add text.jpg - 0 0 1 - nopic 0 "a text file named .jpg"
add trunc50.jpg JPEG 640 480 1 - broken 0 "a JPEG cut in half"
add trunc_hdr.jpg JPEG 640 480 1 - broken 0 "a JPEG cut in its headers"
add corrupt.jpg JPEG 640 480 1 - any 0 "a JPEG with 40 damaged bytes"
add trunc60.png PNG 640 480 1 - broken 0 "a PNG cut in its IDAT"
add corrupt.png PNG 640 480 1 - any 0 "a PNG with 40 damaged bytes"
add trunc50.gif GIF 640 480 1 - any 0 "a GIF cut in half"
add trunc50.bmp BMP 640 480 1 - any 0 "a BMP cut in half"
add huge20000.jpg JPEG 20000 20000 1 - refuse 0 "a JPEG header claiming 20000 x 20000 (beyond 16384 a side)"
add big16000.jpg JPEG 16000 16000 1 - refuse 0 "a JPEG header claiming 16000 x 16000"
add pngbig16000.png PNG 16000 16000 1 - refuse 0 "a small PNG claiming 16000 x 16000"
add pngbomb.png PNG 1000 1000 1 - broken 0 "a PNG of 1000 x 1000 whose zlib data inflate to 400 MB"
add pngidatlie.png PNG 640 480 1 - broken 0 "a PNG of 640 x 480 whose IDAT chunk claims 500 MB (the file is 1 KB)"

# ---- formats not read -----------------------------------------------------------------------------------------------
have arith.jpg || jpegtran -arithmetic -outfile "$OUT/arith.jpg" "$OUT/jpeg420_333x201.jpg"
have lossless.jpg || cjpeg -lossless 1 -outfile "$OUT/lossless.jpg" "$OUT/chart_333x201.ppm"
have jpeg12.jpg || cjpeg -precision 12 -outfile "$OUT/jpeg12.jpg" "$OUT/chart_333x201.ppm"
have tiff.tif || $FF -i "$OUT/chart_333x201.png" "$OUT/tiff.tif"
for k in webp heic avif; do have "fake.$k" || py fake "$OUT/fake.$k" $k; done
add arith.jpg JPEG 333 201 1 - unsupported 0 "arithmetic-coded JPEG"
add lossless.jpg JPEG 333 201 1 - unsupported 0 "lossless JPEG"
add jpeg12.jpg JPEG 333 201 1 - unsupported 0 "12-bit JPEG"
add tiff.tif - 333 201 1 - unsupported 0 "TIFF"
add fake.webp - 0 0 1 - unsupported 0 "a WebP header"
add fake.heic - 0 0 1 - unsupported 0 "a HEIC header"
add fake.avif - 0 0 1 - unsupported 0 "an AVIF header"

# ---- the check: every decodable file is what it claims (ffprobe: codec and stored size) -------------------------------
bad=0
while IFS="$(printf '\t')" read -r name bytes fmt w h o truth expect lossless note; do
  case "$expect" in ok|big|refuse) ;; *) continue ;; esac
  case "$name" in huge20000.jpg|big16000.jpg|pngbig16000.png|pngbomb.png|pngidatlie.png) continue ;; esac
  case "$fmt" in JPEG) codec=mjpeg ;; PNG) codec=png ;; GIF) codec=gif ;; BMP) codec=bmp ;; *) continue ;; esac
  got=$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height -of csv=p=0 "$OUT/$name" 2>/dev/null | head -1)
  if [ "$o" -ge 5 ]; then want="$codec,$h,$w"; else want="$codec,$w,$h"; fi
  if [ "$got" != "$want" ]; then echo "mkimages: $name is \"$got\", expected \"$want\"" >&2; bad=1; fi
  if [ "$truth" != "-" ] && [ ! -s "$OUT/$truth" ]; then echo "mkimages: $name: no truth $truth" >&2; bad=1; fi
done < "$TMP/list.tsv"
[ $bad -eq 0 ] || exit 1
for t in jpegprog420_640x480.jpg jpegprog420_8000x8000.jpg; do
  python3 -I -c 'import sys; d=open(sys.argv[1],"rb").read(); sys.exit(0 if b"\xff\xc2" in d[:4096] else 1)' "$OUT/$t" ||
    { echo "mkimages: $t is not progressive" >&2; exit 1; }
done
python3 -I -c 'import sys; d=open(sys.argv[1],"rb").read(); sys.exit(0 if b"\xff\xc9" in d[:4096] or b"\xff\xca" in d[:4096] else 1)' "$OUT/arith.jpg" ||
  { echo "mkimages: arith.jpg is not arithmetic-coded" >&2; exit 1; }
# the sampling each JPEG claims, from its frame header: H x V of every component
sof() {
  python3 -I -c '
import sys
d = open(sys.argv[1], "rb").read()
i = 2
while i + 4 <= len(d) and d[i] == 0xFF:
    m = d[i + 1]
    if m in (0xC0, 0xC1, 0xC2):
        n = d[i + 9]
        print(" ".join("%dx%d" % (d[i + 11 + 3 * k] >> 4, d[i + 11 + 3 * k] & 15) for k in range(n)))
        sys.exit(0)
    i += 2 + (d[i + 2] << 8 | d[i + 3])
sys.exit(1)' "$1"
}
for t in "jpeg420_640x480.jpg:2x2 1x1 1x1" "jpeg422_640x480.jpg:2x2 1x2 1x2" "jpeg440_333x201.jpg:1x2 1x1 1x1" \
         "jpeg444_640x480.jpg:1x2 1x2 1x2" "jpeg444c_640x480.jpg:1x1 1x1 1x1" "jpeg411_333x201.jpg:4x1 1x1 1x1" \
         "jpeggray_640x480.jpg:1x1" "jpeggray_1920x1080.jpg:1x1" "jpegrgb_333x201.jpg:1x1 1x1 1x1"; do
  got=$(sof "$OUT/${t%%:*}") || got="no frame header"
  [ "$got" = "${t#*:}" ] || { echo "mkimages: ${t%%:*} is sampled \"$got\", expected \"${t#*:}\"" >&2; exit 1; }
done

mv "$TMP/list.tsv" "$OUT/images.tsv"
echo "$STAMP" > "$OUT/.mkimages.stamp"
n=$(wc -l < "$OUT/images.tsv" | tr -d ' ')
mb=$(awk -F'\t' '{ s += $2 } END { printf "%.0f", s / 1048576 }' "$OUT/images.tsv")
awk -F'\t' '{ printf "  %-32s %10s  %-5s %5s x %-5s o%s  %-11s %s\n", $1, $2, $3, $4, $5, $6, $8, $10 }' "$OUT/images.tsv"
echo "$n pictures, $mb MB in $OUT"
echo "IMAGE MEDIA OK"
