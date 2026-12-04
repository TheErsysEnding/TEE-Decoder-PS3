#!/bin/bash
# run_g1.sh - gate G1 of leaf 1.6 and of V0.0.2's leaf 2.3 (make -s -C player/tests/playback check): every test medium
# through the playback engine on the Mac simulator (play_test.c says what each run checks). A medium's class comes
# from ffmpeg's view of it (refs.sh), never from the player's:
#   - a picture the player decodes (VP9 / HEVC, 8-bit 4:2:0 - refs.sh's <name>.vref): "full" (from the start to the
#     end, a pause in the middle) and "seeks" (20 seeks forward and back; a file without an index: the seeks must be
#     ignored);
#   - (V0.0.2) no picture the player decodes but a sound it decodes (Opus, AAC, PCM - refs.sh's <name>.sound: no video
#     track, H.264, AV1, VP9 profile 2, MPEG-2, a cover picture): sound only, "sound" (from the start to the end, a
#     pause in the middle) and "sndseeks" (10 seeks);
#   - neither: "refuse" (mp_player_open says why, the probe's reason);
#   - on the real clock: "realtime" for two media with a picture (VP9 + Opus, HEVC + Opus), "sndreal" for one sound;
#   - the negative controls (--negative: every checker on planted faults) in a full, a seeks, four sound runs (one of
#     them an Ogg medium's: its length to the sample), two sound runs with seeks (the resampled 44.1 kHz AAC: the
#     stretches after a seek lie a fraction of a frame off; the HE-AAC: after a seek its band below SBR's crossover)
#     and the queue;
#   - the tags of every medium (title / artist / album: ffmpeg's) in every run.
# The media: mkmedia.sh's (~/Library/Caches/tee-player-media), mkaudio.sh's sound files (its folder .../audio: every
# file there with a media extension - before mkaudio.sh exists, leaf 1.4's sound test files that are there), and this
# leaf's own, made here with ffmpeg into .../playback when missing or older than this script:
#   V0.0.1 (the review of 2026-12-02, findings 1 and 2: a sound that stops long before its picture must hand the clock
#   to the system within about a second and come back after a gap, and the state must never say BUFFERING while the
#   sound plays):
#       sound_ends_early.mkv       HEVC + Opus, the picture 10 s, the sound its first 2 s: "full" and "seeks";
#       sound_ends_early_vp9.webm  VP9 + Opus, the picture 16.2 s, the sound 2.5 s: "full" and "seeks";
#       sound_gap_vp9.webm         VP9 + Opus, 16.2 s, no sound from 2.5 to 12 s (its packets dropped: the reader cannot
#                                  reach the sound after the gap before the stream runs dry): "full" and "seeks" - the
#                                  system clock takes over, the sound starts anew and leads again at 12 s;
#       sound_starts_late.mkv      HEVC + Opus, 8 s, the sound from 2 s on: "full", "lag" (the frames wait for the
#                                  sound only: the HEVC model, below real time, lets the pictures fall behind) and
#                                  "late" (the sound comes after the clock passed its start, while the system clock
#                                  stands for a late picture: the gate opens with the clock standing);
#   V0.0.2, sound only, from containers the V0.0.1 demuxers read (synthetic sources: music-like stereo - chords with
#   tremolo, vibrato, a sweep, noise bursts - and speech-like mono; tags with umlauts):
#       pbsnd_opus_st.webm      Opus stereo 128k, 10 s (also "sound --negative" and "sndreal")
#       pbsnd_opus_mono.mka     Opus mono (voip) 24k, speech, 8 s
#       pbsnd_aac_st44.m4a      AAC LC stereo 44.1 kHz 128k (the resampler; also "sndseeks --negative"), 10 s
#       pbsnd_aac_adts.aac      AAC LC stereo 44.1 kHz 128k in ADTS with an ID3v2 tag, 6 s ("sound --negative": the
#                               first sound a frame later than ffmpeg's is ADTS's - faad2 gives none for the first
#                               frame, no container says it is the encoder's delay - and a frame more is caught)
#       pbsnd_aac_he44.m4a      HE-AAC v1 stereo 44.1 kHz 64k (AudioToolbox), 8 s (also "sndseeks --negative": after a
#                               seek the band below SBR's crossover is compared - play_test.c's eq_low - and a gap
#                               or swapped channels there are caught)
#       pbsnd_aac_he2.m4a       HE-AAC v2 stereo 48 kHz 32k (AudioToolbox: parametric stereo - the equal check's
#                               lower bound, so its own "sound --negative"), 8 s
#       pbsnd_aac51.m4a         AAC LC 5.1 48 kHz 384k (the down-mix), 6 s
#       pbsnd_aac_st48.mka      AAC LC stereo 48 kHz in Matroska, 6 s
#       pbsnd_aac_cover.m4a     AAC LC stereo 48 kHz with a cover picture (an attached PNG: a video track that is no
#                             film), 5 s
#       pbsnd_opus_short.webm   Opus stereo, 0.12 s - shorter than the stream's start (the gate opens at its end)
#       pbsnd_opus_trim.opus    Ogg Opus stereo 96k, 20 ms frames, 3.3337 s: its last granule 10 samples into the last
#                               frame (RFC 7845 4.4: the player plays 10 of its 960) - "sound --negative": the length
#                               to the sample, as in every Ogg medium's "sound" run (play_test.c's "length"; not
#                               where ffmpeg's time line has a gap - a page lost: "its length not checked")
#       pbsnd_opus_trim2.opus   Ogg Opus mono 32k, 60 ms frames, 2.2222 s: its last granule 418 samples into the last
#                               frame (of 2880)
#   and the UI's music queue (play_test.c's "queue"): pbsnd_opus_trim.opus to its end, closed, then pbsnd_opus_trim2.opus
#   opened and played to its end - each title's length and its sound heard ffmpeg's decode to the sample, nothing of
#   the first heard after its last sample ("queue --negative").
# Three runs at a time. Their output and logs: build/g1. The last line: "PLAYBACK MAC OK" or "PLAYBACK MAC FAILED: <why>".
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
M=${MEDIA:-$HOME/Library/Caches/tee-player-media}
A="$M/audio"
B="$HERE/build"
O="$B/g1"
fail() { echo "PLAYBACK MAC FAILED: $*"; exit 1; }
FF="ffmpeg -nostdin -hide_banner -loglevel error -y"

make -s -C "$HERE" bins || fail "the test programs did not build"
P="$M/playback"
mkdir -p "$P"
mk() {                                     # mk NAME SOURCE ffmpeg-arguments (the output last)
  local n=$1 src=$2; shift 2
  [ -f "$src" ] || fail "no $src (mkmedia.sh)"
  [ -s "$P/$n" ] && [ "$P/$n" -nt "$src" ] && return 0
  echo "media: $n"
  $FF "$@" "$P/.tmp-$n" && mv "$P/.tmp-$n" "$P/$n" || fail "ffmpeg did not make $P/$n"
}
mk sound_ends_early.mkv "$M/mkv_hevc_opus.mkv" -t 2 -i "$M/mkv_hevc_opus.mkv" -i "$M/mkv_hevc_opus.mkv" \
  -map 1:v:0 -map 0:a:0 -c copy
mk sound_ends_early_vp9.webm "$M/webm_vp9_opus.webm" -t 2.5 -i "$M/webm_vp9_opus.webm" -i "$M/webm_vp9_opus.webm" \
  -map 1:v:0 -map 0:a:0 -c copy
mk sound_gap_vp9.webm "$M/webm_vp9_opus.webm" -i "$M/webm_vp9_opus.webm" -map 0:v:0 -map 0:a:0 -c copy \
  -bsf:a "noise=drop=between(pts\,2500\,11999)"
mk sound_starts_late.mkv "$M/mkv_hevc_opus.mkv" -i "$M/mkv_hevc_opus.mkv" -itsoffset 2 -i "$M/mkv_hevc_opus.mkv" \
  -map 0:v:0 -map 1:a:0 -c copy -t 8

# ---- V0.0.2: the sound-only clips (made again when this script is newer) ------------------------------------------
ML='0.16*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.5*t))+0.11*sin(2*PI*277.18*t)+0.05*sin(2*PI*880*t+3*sin(2*PI*5*t))+0.12*(2*random(0)-1)*exp(-mod(t,0.5)*30)+0.07*sin(2*PI*(100*t+750*t*t))'
MR='0.14*sin(2*PI*246.94*t+1)*(0.6+0.4*sin(2*PI*0.4*t))+0.1*sin(2*PI*369.99*t+0.5)+0.05*sin(2*PI*1318.5*t+2*sin(2*PI*4*t))+0.1*(2*random(1)-1)*exp(-mod(t+0.25,0.5)*25)+0.06*sin(2*PI*(100*t+750*t*t)+0.7)'
F0='(2*PI*120*t-(20/0.7)*cos(2*PI*0.7*t))'
SP="(0.30*sin(1*$F0)+0.45*sin(2*$F0)+0.55*sin(3*$F0)+0.70*sin(4*$F0)+0.40*sin(5*$F0)+0.15*sin(6*$F0)+0.10*sin(8*$F0)+0.25*sin(12*$F0))*0.25*(0.15+0.85*pow(sin(PI*2.5*t),2))"
SU="0.25*sin(2*PI*300*t)+0.2*(2*random(0)-1)*exp(-mod(t,0.5)*20)|0.3*sin(2*PI*450*t)|$SP|0.4*sin(2*PI*50*t)|0.25*sin(2*PI*800*t)*(0.5+0.5*sin(2*PI*0.3*t))|0.2*sin(2*PI*(200*t+300*t*t))"
pbsnd() {                                  # pbsnd NAME lavfi-source ffmpeg-arguments (the output last)
  local n=$1 src=$2; shift 2
  [ -s "$P/$n" ] && [ "$P/$n" -nt "$0" ] && return 0
  echo "media: $n"
  $FF -f lavfi -i "$src" "$@" "$P/.tmp-$n" && mv "$P/.tmp-$n" "$P/$n" || fail "ffmpeg did not make $P/$n"
}
pbsnd pbsnd_opus_st.webm "aevalsrc=exprs='$ML|$MR':s=48000:d=10" -c:a libopus -b:a 128k \
  -metadata title="Klänge für den Test" -metadata artist="TEE" -metadata album="Musik Ö1" -f webm
pbsnd pbsnd_opus_mono.mka "aevalsrc=exprs='$SP':s=48000:d=8" -c:a libopus -b:a 24k -application voip \
  -metadata title="Sprache" -metadata artist="TEE Player" -metadata album="Tests" -f matroska
pbsnd pbsnd_aac_st44.m4a "aevalsrc=exprs='$ML|$MR':s=44100:d=10" -c:a aac -b:a 128k -aac_pns 0 \
  -metadata title="Elf Sekunden weniger eine" -metadata artist="TEE" -metadata album="Musik 44,1 kHz" -f ipod
pbsnd pbsnd_aac_adts.aac "aevalsrc=exprs='$ML|$MR':s=44100:d=6" -c:a aac -b:a 128k -aac_pns 0 -write_id3v2 1 \
  -metadata title="Rohe Rahmen" -metadata artist="TEE" -metadata album="ADTS 44,1 kHz" -f adts
pbsnd pbsnd_aac_he44.m4a "aevalsrc=exprs='$ML|$MR':s=44100:d=8" -c:a aac_at -profile:a 4 -b:a 64k \
  -metadata title="HE-AAC" -metadata artist="AudioToolbox" -metadata album="" -f ipod
pbsnd pbsnd_aac_he2.m4a "aevalsrc=exprs='$ML|$MR':s=48000:d=8" -c:a aac_at -profile:a 28 -b:a 32k \
  -metadata title="Parametrisches Stereo" -metadata artist="AudioToolbox" -metadata album="HE-AAC v2" -f ipod
pbsnd pbsnd_aac51.m4a "aevalsrc=exprs='$SU':s=48000:d=6:c=5.1" -c:a aac -b:a 384k -aac_pns 0 \
  -metadata title="Raumklang 5.1" -metadata artist="TEE" -f ipod
pbsnd pbsnd_aac_st48.mka "aevalsrc=exprs='$ML|$MR':s=48000:d=6" -c:a aac -b:a 160k -aac_pns 0 \
  -metadata title="AAC in Matroska" -metadata artist="TEE" -metadata album="Matroska" -f matroska
if ! { [ -s "$P/pbsnd_aac_cover.m4a" ] && [ "$P/pbsnd_aac_cover.m4a" -nt "$0" ]; }; then
  echo "media: pbsnd_aac_cover.m4a"               # (in two steps: the sound whole, then the picture beside it)
  $FF -f lavfi -i "aevalsrc=exprs='$ML|$MR':s=48000:d=5" -c:a aac -b:a 128k -aac_pns 0 -f ipod "$P/.tmp-cover-a.m4a" &&
    $FF -f lavfi -i "testsrc2=s=320x320" -frames:v 1 -f image2 -c:v png "$P/.tmp-cover.png" &&
    $FF -i "$P/.tmp-cover-a.m4a" -i "$P/.tmp-cover.png" -map 0:a -map 1:v -c copy -disposition:v:0 attached_pic \
      -metadata title="Mit Bild" -metadata artist="TEE" -metadata album="Hülle" -f ipod "$P/.tmp-pbsnd_aac_cover.m4a" &&
    mv "$P/.tmp-pbsnd_aac_cover.m4a" "$P/pbsnd_aac_cover.m4a" || fail "ffmpeg did not make $P/pbsnd_aac_cover.m4a"
  rm -f "$P/.tmp-cover-a.m4a" "$P/.tmp-cover.png"
fi
pbsnd pbsnd_opus_short.webm "aevalsrc=exprs='$ML|$MR':s=48000:d=0.12" -c:a libopus -b:a 96k -metadata title="Kurz" -f webm
pbsnd pbsnd_opus_trim.opus "aevalsrc=exprs='$ML|$MR':s=48000:d=3.3337" -c:a libopus -b:a 96k \
  -metadata title="Bis zum letzten Sample" -metadata artist="TEE" -metadata album="Lückenlos" -f opus
pbsnd pbsnd_opus_trim2.opus "aevalsrc=exprs='$SP':s=48000:d=2.2222" -c:a libopus -b:a 32k -frame_duration 60 \
  -metadata title="Der zweite Titel" -metadata artist="TEE" -metadata album="Lückenlos" -f opus
# (the end trim must be there to be checked: each clip's last granule lies inside its last frame, not at its end)
for e in pbsnd_opus_trim.opus:960 pbsnd_opus_trim2.opus:2880; do
  python3 -I - "$P/${e%%:*}" "${e##*:}" <<'EOF' || fail "${e%%:*}: its last granule lies at a frame's end - no end trim to check"
import struct, sys
b, fs = open(sys.argv[1], "rb").read(), int(sys.argv[2])
i, gp = 0, -1
while True:
    j = b.find(b"OggS", i)
    if j < 0:
        break
    n = b[j + 26]
    gp = struct.unpack("<q", b[j + 6:j + 14])[0]
    i = j + 27 + n + sum(b[j + 27:j + 27 + n])
sys.exit(0 if gp > 0 and gp % fs else 1)
EOF
done

# ---- the references, every medium's class ------------------------------------------------------------------------
REFS=$(sh "$HERE/refs.sh" "$M" 2> "$B/refs.log" | tail -1)
[ -d "$REFS" ] || { tail -5 "$B/refs.log"; fail "no references (refs.sh)"; }
sh "$HERE/refs.sh" "$P" "$REFS" 2>> "$B/refs.log" > /dev/null || { tail -5 "$B/refs.log"; fail "refs.sh $P"; }
if [ -d "$A" ]; then
  sh "$HERE/refs.sh" "$A" "$REFS" 2>> "$B/refs.log" > /dev/null || { tail -5 "$B/refs.log"; fail "refs.sh $A"; }
fi
own=(sound_ends_early.mkv:full sound_ends_early.mkv:seeks sound_ends_early_vp9.webm:full
     sound_ends_early_vp9.webm:seeks sound_gap_vp9.webm:full sound_gap_vp9.webm:seeks sound_starts_late.mkv:full
     sound_starts_late.mkv:lag sound_starts_late.mkv:late)
for e in ${own[@]+"${own[@]}"}; do
  [ -f "$REFS/${e%%:*}.vref" ] && [ -f "$REFS/${e%%:*}.aref" ] || { tail -5 "$B/refs.log"; fail "no references of ${e%%:*}"; }
done
ownsnd=(pbsnd_opus_st.webm pbsnd_opus_mono.mka pbsnd_aac_st44.m4a pbsnd_aac_adts.aac pbsnd_aac_he44.m4a pbsnd_aac_he2.m4a
        pbsnd_aac51.m4a pbsnd_aac_st48.mka pbsnd_aac_cover.m4a pbsnd_opus_short.webm pbsnd_opus_trim.opus
        pbsnd_opus_trim2.opus)
for n in ${ownsnd[@]+"${ownsnd[@]}"}; do
  [ -f "$REFS/$n.sound" ] && [ -f "$REFS/$n.aref" ] && [ -s "$REFS/$n.alen" ] ||
    { tail -5 "$B/refs.log"; fail "no sound references of $n"; }
done
rm -rf "$O"
mkdir -p "$O"
media_ext() { case "$1" in *.webm|*.mkv|*.mka|*.mp4|*.m4a|*.mov|*.ivf|*.hevc|*.h265|*.avi|*.opus|*.ogg|*.oga|*.wav|*.aac|*.flac|*.mp3|*.mp2) return 0 ;; esac; return 1; }
play=() refuse=() sound=() arefuse=() asound=()
for f in "$M"/*; do
  [ -f "$f" ] || continue
  n=$(basename "$f")
  media_ext "$n" || continue
  if [ -f "$REFS/$n.vref" ]; then play+=("$n"); elif [ -f "$REFS/$n.sound" ]; then sound+=("$n"); else refuse+=("$n"); fi
done
if [ -d "$A" ]; then
  for f in "$A"/*; do
    [ -f "$f" ] || continue
    n=$(basename "$f")
    media_ext "$n" || continue
    # (not here: snd_vorbis_ogg_modes.ogg - Vorbis's block types set by hand, kHz bursts in every 10 ms window that a
    #  comparison at 48 kHz cannot judge: libvorbis's own decode, resampled two ways, correlates 0.99 at best; its
    #  decode is checked against libvorbis in tests/audio (137.6 dB), its packets in check_demux - leaf 2.5)
    [ "$n" = snd_vorbis_ogg_modes.ogg ] && continue
    if [ -f "$REFS/$n.sound" ]; then asound+=("$n"); elif [ -f "$REFS/$n.vref" ]; then fail "$A/$n has a picture"; else arefuse+=("$n"); fi
  done
fi
echo "media: ${#play[@]} with a picture, ${#sound[@]} sound only, ${#refuse[@]} to refuse; own: ${#own[@]} runs, ${#ownsnd[@]} sound only; $A: ${#asound[@]} sound only, ${#arefuse[@]} to refuse"
[ ${#play[@]} -ge 20 ] && [ ${#refuse[@]} -ge 3 ] && [ ${#sound[@]} -ge 4 ] || fail "too few media in $M (mkmedia.sh)"
[ -d "$A" ] || echo "note: no $A (mkaudio.sh) - its sound files are not in this run"
T0=$(date +%s)
slot() { while [ "$(jobs -rp | wc -l)" -ge 3 ]; do sleep 0.2; done; }
go() {                                     # go NAME MODE [--negative] (the medium in $D)
  local n=$1 m=$2; shift 2
  slot
  ( timeout 1800 "$B/mac/play_test" "$D/$n" "$REFS" "$O" "$m" "$@" > "$O/$n.$m.txt" 2>&1
    echo "exit $?" >> "$O/$n.$m.txt" ) &
}
D=$M
for n in ${refuse[@]+"${refuse[@]}"}; do go "$n" refuse; done
for n in ${play[@]+"${play[@]}"}; do
  if [ "$n" = mkv_hevc_opus.mkv ]; then go "$n" full --negative; else go "$n" full; fi
done
for n in ${play[@]+"${play[@]}"}; do
  if [ "$n" = webm_vp9_opus.webm ]; then go "$n" seeks --negative; else go "$n" seeks; fi
done
for n in ${sound[@]+"${sound[@]}"}; do go "$n" sound; go "$n" sndseeks; done
D=$P
for e in ${own[@]+"${own[@]}"}; do go "${e%%:*}" "${e##*:}"; done
for n in ${ownsnd[@]+"${ownsnd[@]}"}; do
  case "$n" in
    pbsnd_opus_st.webm|pbsnd_aac_he2.m4a|pbsnd_aac_adts.aac|pbsnd_opus_trim.opus) go "$n" sound --negative ;;
    *) go "$n" sound ;;
  esac
  case "$n" in pbsnd_aac_st44.m4a|pbsnd_aac_he44.m4a) go "$n" sndseeks --negative ;; *) go "$n" sndseeks ;; esac
done
go pbsnd_opus_trim.opus queue "$P/pbsnd_opus_trim2.opus" --negative
D=$A
for n in ${arefuse[@]+"${arefuse[@]}"}; do go "$n" refuse; done
for n in ${asound[@]+"${asound[@]}"}; do go "$n" sound; go "$n" sndseeks; done
wait
# the real clock: one at a time (the Mac's speed matters here)
for n in webm_vp9_opus.webm mkv_hevc_opus.mkv; do
  timeout 600 "$B/mac/play_test" "$M/$n" "$REFS" "$O" realtime > "$O/$n.realtime.txt" 2>&1
  echo "exit $?" >> "$O/$n.realtime.txt"
done
timeout 600 "$B/mac/play_test" "$P/pbsnd_opus_st.webm" "$REFS" "$O" sndreal > "$O/pbsnd_opus_st.webm.sndreal.txt" 2>&1
echo "exit $?" >> "$O/pbsnd_opus_st.webm.sndreal.txt"
bad=0 runs=0 seeks_ok=0 snd_ok=0 len_ok=0 len_gap=0 gaps=
for t in "$O"/*.txt; do
  line=$(grep -E '^PLAYTEST ' "$t" | tail -1)
  runs=$((runs + 1))
  echo "${line:-$(basename "$t"): no result line ($(tail -1 "$t"))}"
  echo "$line" | grep -Eq '^PLAYTEST [^ ]+ [a-z]+ OK' || { bad=$((bad + 1)); grep -E '^  FAIL' "$t" | head -3; }
  case "$t" in
    *.seeks.txt) echo "$line" | grep -q ' OK: .* 21 stretches' && seeks_ok=$((seeks_ok + 1)) ;;
    *.sound.txt|*.sndseeks.txt) echo "$line" | grep -q ' OK: sound only, ' && snd_ok=$((snd_ok + 1)) ;;
  esac
  case "$t" in      # (every Ogg medium's "sound" run: its length checked to the sample - or a gap in ffmpeg's time line)
    *.opus.sound.txt|*.ogg.sound.txt|*.oga.sound.txt)
      if echo "$line" | grep -q ' OK: sound only, .* its length ffmpeg.s decode to the sample'; then
        len_ok=$((len_ok + 1))
      elif echo "$line" | grep -q ' OK: sound only, .* its length not checked (a gap in ffmpeg.s time line)'; then
        len_gap=$((len_gap + 1)) gaps="$gaps $(basename "$t" .sound.txt)"
      fi ;;
  esac
done
for neg in "$O/mkv_hevc_opus.mkv.full.txt" "$O/webm_vp9_opus.webm.seeks.txt" "$O/pbsnd_opus_st.webm.sound.txt" \
           "$O/pbsnd_aac_he2.m4a.sound.txt" "$O/pbsnd_aac_adts.aac.sound.txt" "$O/pbsnd_aac_st44.m4a.sndseeks.txt" \
           "$O/pbsnd_aac_he44.m4a.sndseeks.txt" "$O/pbsnd_opus_trim.opus.sound.txt" "$O/pbsnd_opus_trim.opus.queue.txt"; do
  grep -Eq '^  negative control: ([0-9]+) of \1 planted faults caught' "$neg" || { echo "no negative control in $neg"; bad=$((bad + 1)); }
done
nsnd=$(( ${#sound[@]} + ${#ownsnd[@]} + ${#asound[@]} ))
nogg=0
for n in ${sound[@]+"${sound[@]}"} ${ownsnd[@]+"${ownsnd[@]}"} ${asound[@]+"${asound[@]}"}; do
  case "$n" in *.opus|*.ogg|*.oga) nogg=$((nogg + 1)) ;; esac
done
echo "runs: $runs, failed: $bad, seek runs with 20 seeks landed: $seeks_ok, sound-only runs: $snd_ok of $((2 * nsnd)), Ogg lengths to the sample: $len_ok of $nogg (a gap in ffmpeg's time line, not checked:${gaps:- none}), $(( $(date +%s) - T0 )) s"
[ $bad -eq 0 ] || fail "$bad of $runs runs failed (their output: $O)"
want=$(( ${#refuse[@]} + ${#arefuse[@]} + 2 * ${#play[@]} + 2 + ${#own[@]} + 2 * nsnd + 1 + 1 ))
[ $runs -eq $want ] || fail "$runs runs, $want expected"
[ $seeks_ok -ge 15 ] || fail "only $seeks_ok media had their 20 seeks"
[ $snd_ok -eq $((2 * nsnd)) ] || fail "only $snd_ok of $((2 * nsnd)) sound-only runs passed as sound only"
[ $nogg -ge 2 ] && [ $((len_ok + len_gap)) -eq $nogg ] ||
  fail "the length to the sample checked in $len_ok of $nogg Ogg media's sound runs ($len_gap with a gap)"
for n in pbsnd_opus_trim.opus pbsnd_opus_trim2.opus; do
  grep -q '^PLAYTEST .* OK: sound only, .* its length ffmpeg.s decode to the sample' "$O/$n.sound.txt" ||
    fail "$n: its length not checked to the sample"
done
echo "PLAYBACK MAC OK"
