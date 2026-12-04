#!/bin/sh
# mklong.sh - the console runs' long music (V0.0.2, run "pictures": the slideshow with music beside it). The test
# albums' titles last 6 - 7 s; this one 3 minutes: two calm tones (220 and 330 Hz, one a side) swelling slowly, Opus
# 128 kbit/s stereo 48 kHz in Ogg with its tags, made by ffmpeg's libopus into <media>/console/ (PLAYER_MEDIA, default
# ~/Library/Caches/tee-player-media - a folder of its own, which the tests that read every file of the media folder
# and its audio/ do not look into). Made once; prints "LONG MUSIC OK (<file>, <seconds> s)".
set -eu
MEDIA=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}
OUT=$MEDIA/console/long_opus_128k_st48.opus
mkdir -p "$MEDIA/console"
if [ ! -s "$OUT" ]; then
  ffmpeg -v error -y -f lavfi \
    -i "aevalsrc=0.25*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.1*t))|0.25*sin(2*PI*330*t)*(0.6+0.4*sin(2*PI*0.1*t+1)):s=48000:d=180" \
    -c:a libopus -b:a 128k -metadata title="Lang (Diashow)" -metadata artist="TEE Klangwerk" -metadata album="Testalbum" \
    "$OUT.tmp.opus"
  mv "$OUT.tmp.opus" "$OUT"
fi
d=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$OUT")
echo "LONG MUSIC OK ($OUT, $d s)"
