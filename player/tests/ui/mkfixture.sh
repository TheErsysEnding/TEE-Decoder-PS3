#!/bin/sh
# mkfixture.sh - the UI tests' volumes (leaves 1.7 and 2.4): a "USB stick" and an "internal disk" with folders,
# playable and unplayable media, a long name, umlauts, numbers in names (natural order), an empty folder, a text file
# and hidden files - and (V0.0.2) on the internal disk the media library TEE_mediaplayer/{video,audio,bilder} the way
# the console has it at /dev_hdd0/TEE_mediaplayer: videos (folders, series, a folder of 500 clips), music (an album,
# singles in every sound format, two the player cannot decode yet), pictures; plus an empty library for the empty
# states; (leaf 2.7) a library of pictures of every kind for the viewer and the thumbnails (hdd-pics), one with a
# folder of 500 pictures (hdd-perf) and one for the test playlist's VIEW (hdd-view). Made in
# player/tests/ui/build/fixture from the test media of leaf 1.3
# (~/Library/Caches/tee-player-media: mkmedia.sh, the pictures of player/tools/media's mkimages.sh in images/) and the
# UI's own music and pictures, made here with ffmpeg into
# ~/Library/Caches/tee-player-media/ui (once). The media are APFS clones (cp -c: no copy, no space) where the file
# system allows, else copies; every file gets the same time stamp, so that the screenshots show the same dates every
# run - but the files a test "puts in" later (late/), a day later.
#
# Writes beside the volumes:
#   info.tsv   the probe fields of the music and the 500 clips for the library's test double (FAKE_LIBRARY_INFO):
#              the sound files' tags and formats the same every run, whatever state the demuxer of leaf 2.2 is in
#   late.txt   the FAKE_LIBRARY_LATE value of the shots' run: two videos and a title that appear while it runs
#
#   sh player/tests/ui/mkfixture.sh [out-dir]       prints the MP_SIM_VOLUMES value for it
set -eu

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
OUT=${1:-$ROOT/player/tests/ui/build/fixture}
MEDIA=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
UIM=$MEDIA/ui
STAMP=202611281930
STAMP_LATE=202611291045

need() {
  [ -s "$MEDIA/$1" ] || { echo "mkfixture: $MEDIA/$1 is missing (sh player/tools/media/mkmedia.sh makes it)" >&2; exit 1; }
}
put() {   # put SOURCE DEST (SOURCE relative to the media folder)
  need "$1"
  mkdir -p "$(dirname "$OUT/$2")"
  cp -c "$MEDIA/$1" "$OUT/$2" 2>/dev/null || cp "$MEDIA/$1" "$OUT/$2"
}

# ---- the UI's own music and pictures (once) -----------------------------------------------------------------------
# a title: NAME SECONDS ENCODER-ARGS EXT TITLE ARTIST ALBUM - a calm two-tone melody (a different key each), faded
mkmusic() {
  name=$1 secs=$2 enc=$3 ext=$4 title=$5 artist=$6 album=$7 f=$8
  [ -s "$UIM/$name.$ext" ] && return 0
  set -- -hide_banner -loglevel error -y -f lavfi -i "sine=frequency=$f:sample_rate=48000:duration=$secs" \
    -f lavfi -i "sine=frequency=$(echo "$f * 1.5" | bc):sample_rate=48000:duration=$secs" \
    -filter_complex "[0][1]amix=inputs=2:normalize=0,volume=0.25,aformat=channel_layouts=stereo,afade=t=in:d=0.5,afade=t=out:st=$(echo "$secs - 1" | bc):d=1"
  [ -n "$title" ] && set -- "$@" -metadata "title=$title"
  [ -n "$artist" ] && set -- "$@" -metadata "artist=$artist"
  [ -n "$album" ] && set -- "$@" -metadata "album=$album"
  # shellcheck disable=SC2086
  ffmpeg "$@" $enc "$UIM/$name.$ext.tmp.$ext" && mv "$UIM/$name.$ext.tmp.$ext" "$UIM/$name.$ext"
}
mkpicture() {   # NAME EXT SIZE SOURCE
  [ -s "$UIM/$1.$2" ] && return 0
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i "$4=s=$3" -frames:v 1 "$UIM/$1.tmp.$2" && mv "$UIM/$1.tmp.$2" "$UIM/$1.$2"
}
mkdir -p "$UIM"
OPUS="-c:a libopus -b:a 96k"
mkmusic n01 192 "$OPUS" opus "Lichter der Stadt" "Neon Wellen" "Nachtfahrt" 220
mkmusic n02 167 "$OPUS" opus "Mitternacht" "Neon Wellen" "Nachtfahrt" 247
mkmusic n03 9 "$OPUS" opus "Interlude" "Neon Wellen" "Nachtfahrt" 262
mkmusic n04 221 "$OPUS" opus "Neonregen" "Neon Wellen" "Nachtfahrt" 294
mkmusic n05 178 "$OPUS" opus "Kilometer" "Neon Wellen" "Nachtfahrt" 330
mkmusic n06 12 "$OPUS" opus "Outro" "Neon Wellen" "Nachtfahrt" 196
mkmusic intro 10 "$OPUS" opus "Intro" "Neon Wellen" "" 349
mkmusic regen 185 "-c:a aac -b:a 128k -ar 44100" m4a "Sommerregen" "Mira Hall" "Sommerregen – Single" 233
mkmusic morgen 15 "-c:a pcm_s16le" wav "Morgenrot" "Lena Brook" "" 277
mkmusic fern 20 "-c:a aac -b:a 128k -f adts" aac "Fernweh" "Die Reisenden" "" 311
mkmusic polar 150 "$OPUS" mka "Polarlicht" "Nord" "Polar" 185
mkmusic club 64 "$OPUS -f webm" webm "" "" "" 208
mkmusic liebe 30 "-c:a libmp3lame -b:a 128k" mp3 "Alte Liebe" "Kapelle Süd" "" 262
mkmusic studio 30 "-c:a flac" flac "Studio Session" "Das Trio" "" 294
mkmusic neu 140 "$OPUS" opus "Neuer Morgen" "Mira Hall" "Neuer Morgen" 247
mkpicture p1 jpg 1600x1200 testsrc2
mkpicture p2 png 1280x720 smptehdbars
mkpicture p3 gif 480x320 rgbtestsrc
mkpicture p4 bmp 640x480 testsrc
# (leaf 2.7, G8: a white picture larger than the display - the viewer's text over the brightest there is)
[ -s "$UIM/weiss.png" ] || { ffmpeg -hide_banner -loglevel error -y -f lavfi -i "color=c=white:s=2560x1440" -frames:v 1 \
  "$UIM/weiss.tmp.png" && mv "$UIM/weiss.tmp.png" "$UIM/weiss.png"; }

rm -rf "$OUT"
mkdir -p "$OUT/usb1" "$OUT/hdd"
put webm_vp9_opus.webm      "usb1/Filme/Elden Ring – 1440p60.webm"
put fmp4_hevc4k_aac.mp4     "usb1/Filme/Costa Rica 4K.mp4"
put mkv_hevc_opus.mkv       "usb1/Filme/Konzert im Park (HEVC).mkv"
put mp4_h264_aac.mp4        "usb1/Filme/Urlaub 2019 (H.264).mp4"
put webm_av1_opus.webm      "usb1/Filme/Weltraum (AV1).webm"
put mkv_hevc_ac3.mkv        "usb1/Filme/Kinoabend (AC-3).mkv"
put mp4_hevc_hvc1_aac.mp4   "usb1/Filme/Grüße aus Köln.mp4"
put mp4_hevc_hev1_aac.mp4   "usb1/Filme/Elden Ring 1080p60.mp4"
put fmp4_dense.mp4          "usb1/Filme/Kurzfilm (VP9).mp4"
put mkv_nocues.mkv          "usb1/Filme/Ohne Index.mkv"
put webm_live.webm          "usb1/Filme/Live-Mitschnitt 4K.webm"
put mp4_moov_end_64.mp4     "usb1/Filme/Moov am Ende.mp4"
put annexb_vt.h265          "usb1/Filme/VideoToolbox.h265"
put ivf_vp9.ivf             "usb1/Blizzard 1440p60.ivf"
put annexb_hevc.hevc        "usb1/Annex B Test.hevc"
put mkv_dense.mkv           "usb1/Serien/Staffel 1/Folge 1.mkv"
put mkv_dense.mkv           "usb1/Serien/Staffel 1/Folge 2.mkv"
put mkv_dense.mkv           "usb1/Serien/Staffel 1/Folge 10.mkv"
put mkv_hevc_opus.mkv       "usb1/Mein Urlaub mit einem sehr langen Dateinamen, der nicht in eine Zeile passt – Teil 2.mkv"
put mp4_vp9_opus.mp4        "hdd/Videos/Elden Ring (MP4).mp4"
put mov_hevc_aac.mov        "hdd/Videos/Costa Rica (QuickTime).mov"
mkdir -p "$OUT/usb1/Musik" "$OUT/usb1/System Volume Information"
printf 'Einkaufsliste\n' > "$OUT/usb1/Notizen.txt"
printf 'x' > "$OUT/usb1/.DS_Store"
printf 'x' > "$OUT/usb1/Filme/._Elden Ring – 1440p60.webm"

# ---- the media library on the internal disk (/dev_hdd0/TEE_mediaplayer) ----------------------------------------------
L=hdd/TEE_mediaplayer
put webm_vp9_opus.webm      "$L/video/Elden Ring – 1440p60.webm"
put fmp4_hevc4k_aac.mp4     "$L/video/Costa Rica 4K.mp4"
put mkv_hevc_opus.mkv       "$L/video/Open Air (HEVC).mkv"
put ivf_vp9.ivf             "$L/video/Blizzard 1440p60.ivf"
put mp4_h264_aac.mp4        "$L/video/Urlaub 2019 (H.264).mp4"
put mp4_hevc_hvc1_aac.mp4   "$L/video/Grüße aus Köln.mp4"
put fmp4_dense.mp4          "$L/video/Kurzfilm (VP9).mp4"
put mov_hevc_aac.mov        "$L/video/Costa Rica (QuickTime).mov"
put mkv_dense.mkv           "$L/video/Serien/Staffel 1/Folge 1.mkv"
put mkv_dense.mkv           "$L/video/Serien/Staffel 1/Folge 2.mkv"
put mkv_dense.mkv           "$L/video/Serien/Staffel 1/Folge 10.mkv"
put mkv_dense.mkv           "$L/video/Serien/Staffel 2/Folge 1.mkv"
put mp4_hevc_hev1_aac.mp4   "$L/video/Spiele/Elden Ring 1080p60.mp4"
put webm_live.webm          "$L/video/Spiele/Live-Mitschnitt 4K.webm"
i=1
mkdir -p "$OUT/$L/video/Viele Clips"
while [ $i -le 500 ]; do
  n=$(printf '%03d' $i)
  cp -c "$MEDIA/fmp4_dense.mp4" "$OUT/$L/video/Viele Clips/Clip $n.mp4" 2>/dev/null || cp "$MEDIA/fmp4_dense.mp4" "$OUT/$L/video/Viele Clips/Clip $n.mp4"
  i=$((i + 1))
done
printf 'x' > "$OUT/$L/video/Notiz.txt"
printf 'x' > "$OUT/$L/video/.versteckt.mp4"
M=$OUT/$L/audio
mkdir -p "$M/Nachtfahrt" "$M/Singles"
cpu() { cp -c "$UIM/$1" "$2" 2>/dev/null || cp "$UIM/$1" "$2"; }
cpu n01.opus "$M/Nachtfahrt/01 Lichter der Stadt.opus"
cpu n02.opus "$M/Nachtfahrt/02 Mitternacht.opus"
cpu n03.opus "$M/Nachtfahrt/03 Interlude.opus"
cpu n04.opus "$M/Nachtfahrt/04 Neonregen.opus"
cpu n05.opus "$M/Nachtfahrt/05 Kilometer.opus"
cpu n06.opus "$M/Nachtfahrt/06 Outro.opus"
cpu regen.m4a "$M/Singles/Sommerregen.m4a"
cpu morgen.wav "$M/Singles/Morgenrot.wav"
cpu fern.aac "$M/Singles/Fernweh.aac"
cpu polar.mka "$M/Singles/Polarlicht.mka"
cpu club.webm "$M/Singles/Club Mix.webm"
cpu liebe.mp3 "$M/Singles/Alte Liebe.mp3"
cpu studio.flac "$M/Singles/Studio Session.flac"
cpu intro.opus "$M/Intro.opus"
P=$OUT/$L/bilder
mkdir -p "$P/Urlaub Kroatien" "$P/Screenshots"
for k in 0412 0413 0414 0415 0416 0417; do cpu p1.jpg "$P/Urlaub Kroatien/IMG_$k.jpg"; done
cpu p2.png "$P/Screenshots/Bildschirmfoto 1.png"
cpu p2.png "$P/Screenshots/Bildschirmfoto 2.png"
cpu p1.jpg "$P/Sonnenuntergang.jpg"
cpu p2.png "$P/Familie.png"
cpu p3.gif "$P/Katze.gif"
cpu p4.bmp "$P/Skizze.bmp"
# the files the shots' run "puts in" while it runs (FAKE_LIBRARY_LATE, late.txt) - there from the start, invisible
# to the library until their time
put fmp4_dense.mp4          "$L/video/Neu im Dezember.mp4"
put webm_vp9_opus.webm      "$L/video/Trailer.webm"
cpu neu.opus "$M/Neuer Morgen.opus"
# the empty library
mkdir -p "$OUT/hdd-empty/TEE_mediaplayer/video" "$OUT/hdd-empty/TEE_mediaplayer/audio" "$OUT/hdd-empty/TEE_mediaplayer/bilder"

# ---- leaf 2.7: the pictures' libraries ----------------------------------------------------------------------------------
# hdd-pics: the viewer's and the thumbnails' screens - a 12-megapixel photo, the same photo turned by its EXIF
# orientation (3000 x 4000 as displayed), a portrait chart, a BMP, a GIF, a PNG with transparency, a 64-megapixel chart
# (the zoom, the long decode), a JPEG that breaks while it is decoded, a text named .jpg and one too large to show
Q=hdd-pics/TEE_mediaplayer
put images/photo_12mp.jpg         "$Q/bilder/Costa Rica.jpg"
put images/chart_480x640.png      "$Q/bilder/Diagramm.png"
put images/photo_12mp_o6.jpg      "$Q/bilder/Hochformat.jpg"
put images/trunc50.jpg            "$Q/bilder/Kaputt.jpg"
put images/text.jpg               "$Q/bilder/Notiz.jpg"
put images/bmp24_640x480.bmp      "$Q/bilder/Skizze.bmp"
put images/gif_640x480.gif        "$Q/bilder/Testbild.gif"
put images/jpeg420_8000x8000.jpg  "$Q/bilder/Testchart 64 MP.jpg"
put images/png_rgba_640x480.png   "$Q/bilder/Transparenz.png"
put images/jpeg420_9000x9000.jpg  "$Q/bilder/Zu groß.jpg"
mkdir -p "$OUT/$Q/video" "$OUT/$Q/audio"
# hdd-perf: the gallery with 500 thumbnails (one picture's clones) and the viewer on the photo, for G3
Z=hdd-perf/TEE_mediaplayer
put images/photo_12mp.jpg         "$Z/bilder/Costa Rica.jpg"
need images/jpeg420_640x480.jpg
mkdir -p "$OUT/$Z/bilder/Viele Bilder" "$OUT/$Z/video" "$OUT/$Z/audio"
i=1
while [ $i -le 500 ]; do
  n=$(printf '%03d' $i)
  cp -c "$MEDIA/images/jpeg420_640x480.jpg" "$OUT/$Z/bilder/Viele Bilder/Bild $n.jpg" 2>/dev/null ||
    cp "$MEDIA/images/jpeg420_640x480.jpg" "$OUT/$Z/bilder/Viele Bilder/Bild $n.jpg"
  i=$((i + 1))
done
# hdd-view: the test playlist's VIEW entries (G1: scripts/shots-view.txt) - a folder the way the console run has it
# (player/tests/console/library-pictures.txt: "TEE Test/Bilder-Lauf"): the photo, a white picture (the scrims under
# the viewer's text), one too large to show; and a picture outside that folder, which the VIEW's list must leave out
V=hdd-view/TEE_mediaplayer
put images/photo_12mp.jpg         "$V/bilder/TEE Test/Bilder-Lauf/01 Foto 12 MP.jpg"
cpu weiss.png                     "$OUT/$V/bilder/TEE Test/Bilder-Lauf/02 Weiß.png"
put images/jpeg420_9000x9000.jpg  "$V/bilder/TEE Test/Bilder-Lauf/03 Zu groß 9000x9000.jpg"
put images/jpeg420_640x480.jpg    "$V/bilder/Urlaub.jpg"
mkdir -p "$OUT/$V/video" "$OUT/$V/audio"

# ---- the probe overlay: the music (and the 500 clips, so that they need no probe) -------------------------------------
T="$(printf '\t')"
{
  echo "# the probe fields of the UI fixture's music for fake_library.c (FAKE_LIBRARY_INFO) - made by mkfixture.sh"
  ogg() {   # REL TITLE ALBUM SECONDS
    echo "audio/$1${T}format=Ogg${T}acodec=Opus${T}duration=$4${T}title=$2${T}artist=Neon Wellen${T}album=$3${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  }
  ogg "Nachtfahrt/01 Lichter der Stadt.opus" "Lichter der Stadt" Nachtfahrt 192
  ogg "Nachtfahrt/02 Mitternacht.opus" "Mitternacht" Nachtfahrt 167
  ogg "Nachtfahrt/03 Interlude.opus" "Interlude" Nachtfahrt 9
  ogg "Nachtfahrt/04 Neonregen.opus" "Neonregen" Nachtfahrt 221
  ogg "Nachtfahrt/05 Kilometer.opus" "Kilometer" Nachtfahrt 178
  ogg "Nachtfahrt/06 Outro.opus" "Outro" Nachtfahrt 12
  echo "audio/Intro.opus${T}format=Ogg${T}acodec=Opus${T}duration=10${T}title=Intro${T}artist=Neon Wellen${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Neuer Morgen.opus${T}format=Ogg${T}acodec=Opus${T}duration=140${T}title=Neuer Morgen${T}artist=Mira Hall${T}album=Neuer Morgen${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Sommerregen.m4a${T}format=MP4${T}acodec=AAC${T}duration=185${T}title=Sommerregen${T}artist=Mira Hall${T}album=Sommerregen – Single${T}rate=44100${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Morgenrot.wav${T}format=WAV${T}acodec=PCM${T}duration=15${T}title=Morgenrot${T}artist=Lena Brook${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Fernweh.aac${T}format=ADTS${T}acodec=AAC${T}duration=20${T}title=Fernweh${T}artist=Die Reisenden${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Polarlicht.mka${T}format=Matroska${T}acodec=Opus${T}duration=150${T}title=Polarlicht${T}artist=Nord${T}album=Polar${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Club Mix.webm${T}format=WebM${T}acodec=Opus${T}duration=64${T}rate=48000${T}channels=2${T}playable=1${T}has_video=0"
  echo "audio/Singles/Alte Liebe.mp3${T}format=MP3${T}acodec=MP3${T}duration=30${T}title=Alte Liebe${T}artist=Kapelle Süd${T}rate=48000${T}channels=2${T}playable=0${T}has_video=0${T}reason=MP3 wird noch nicht unterstützt"
  echo "audio/Singles/Studio Session.flac${T}format=FLAC${T}acodec=FLAC${T}duration=30${T}title=Studio Session${T}artist=Das Trio${T}rate=48000${T}channels=2${T}playable=0${T}has_video=0${T}reason=FLAC wird noch nicht unterstützt"
  echo "video/Viele Clips/*${T}format=MP4${T}vcodec=VP9${T}acodec=Opus${T}width=854${T}height=480${T}fps=60000/1001${T}duration=10${T}playable=1${T}has_video=1"
} > "$OUT/info.tsv"
printf '8:video/Neu im Dezember.mp4;8:video/Trailer.webm;16:audio/Neuer Morgen.opus' > "$OUT/late.txt"

find "$OUT" -exec touch -h -t "$STAMP" {} +
touch -t "$STAMP_LATE" "$OUT/$L/video/Neu im Dezember.mp4" "$OUT/$L/video/Trailer.webm" "$M/Neuer Morgen.opus"
echo "$OUT/usb1=USB 1:usb;$OUT/hdd=:hdd"
