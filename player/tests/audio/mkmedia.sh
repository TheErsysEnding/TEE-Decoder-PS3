#!/bin/sh
# mkmedia.sh - the sound tests' media, made with ffmpeg 9 into ~/Library/Caches/tee-player-media/audio (never into the
# repository; TEE_PLAYER_MEDIA overrides the folder). Made again when this script changes (its sha256 is kept in
# .stamp). Prints the folder.
#
# Sources (synthetic, the same bytes every run; 8 s each):
#   music*.wav     stereo: chords with tremolo, a vibrato line, percussive noise bursts, a 100 Hz - 12 kHz sweep
#   speech*.wav    mono: a voice-like tone (f0 120 Hz with vibrato, formant-weighted harmonics, syllables)
#   loud.wav       stereo: a full-scale square-like wave - its decoded Opus goes beyond full scale (soft clipping)
#   surround*.wav  5.1: a different signal in every channel (a channel taken for another shows in the down-mix)
# Opus (libopus, Ogg): stereo 128k/20 ms, 256k/10 ms, 64k/60 ms, 48k/40 ms, loud 96k/20 ms; mono (voip) 24k/20 ms,
#   32k/60 ms, mono 64k/10 ms (CELT only); 5.1 256k/20 ms (mapping family 1).
# AAC (ffmpeg's encoder, LC, PNS off): stereo 44.1k ADTS 128k, 48k MP4 192k; mono 44.1k MP4 64k, 48k ADTS 48k; 5.1
#   48k MP4 384k, 44.1k ADTS 320k; with PNS (the encoder's default): stereo 48k MP4 160k. HE-AAC (AudioToolbox): v1
#   stereo 44.1k MP4 64k, v2 (parametric stereo) 48k MP4 32k.
# References: <name>.ref (raw, the decoder's native channels and rate): Opus decoded by ffmpeg's libopus decoder to
#   s16 (as TEE's Opus block was verified); AAC by ffmpeg's own aac decoder to float. <name>.info: rate, channels,
#   layout, format of the reference.
set -eu
D=${TEE_PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/audio
here=$(cd "$(dirname "$0")" && pwd)
stamp=$(shasum -a 256 "$here/mkmedia.sh" | cut -c1-64)
if [ -f "$D/.stamp" ] && [ "$(cat "$D/.stamp")" = "$stamp" ]; then echo "$D"; exit 0; fi
command -v ffmpeg > /dev/null || { echo "mkmedia.sh: no ffmpeg" >&2; exit 1; }
mkdir -p "$D"
rm -f "$D"/*.wav "$D"/*.opus "$D"/*.aac "$D"/*.m4a "$D"/*.ref "$D"/*.info "$D/.stamp"
ff() { ffmpeg -hide_banner -loglevel error -nostdin -y "$@"; }

# ---- sources ----
ML='0.16*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.5*t))+0.11*sin(2*PI*277.18*t)+0.09*sin(2*PI*329.63*t)+0.06*sin(2*PI*440*t)*sin(2*PI*3*t)+0.05*sin(2*PI*880*t+3*sin(2*PI*5*t))+0.13*(2*random(0)-1)*exp(-mod(t,0.5)*30)+0.07*sin(2*PI*(100*t+750*t*t))+0.03*sin(2*PI*6000*t)*lt(mod(t,0.25),0.04)'
MR='0.14*sin(2*PI*246.94*t+1)*(0.6+0.4*sin(2*PI*0.4*t))+0.11*sin(2*PI*311.13*t)+0.1*sin(2*PI*369.99*t+0.5)+0.05*sin(2*PI*554.37*t)*sin(2*PI*2*t)+0.05*sin(2*PI*1318.5*t+2*sin(2*PI*4*t))+0.11*(2*random(1)-1)*exp(-mod(t+0.25,0.5)*25)+0.07*sin(2*PI*(100*t+750*t*t)+0.7)+0.02*sin(2*PI*9000*t)'
# a voice-like tone: f0 = 120 + 20 sin(2 pi 0.7 t), harmonics 1 - 10 weighted by formants near 500, 1500, 2500 Hz
F0='(2*PI*120*t-(20/0.7)*cos(2*PI*0.7*t))'
SP="(0.30*sin(1*$F0)+0.45*sin(2*$F0)+0.55*sin(3*$F0)+0.70*sin(4*$F0)+0.40*sin(5*$F0)+0.15*sin(6*$F0)+0.10*sin(8*$F0)+0.25*sin(12*$F0)+0.20*sin(13*$F0)+0.12*sin(20*$F0))*0.22*pow(sin(PI*2.5*t),2)"
LD='0.98*tanh(30*sin(2*PI*110*t))|0.98*tanh(30*sin(2*PI*165*t+1))'
SU='0.25*sin(2*PI*300*t)+0.2*(2*random(0)-1)*exp(-mod(t,0.5)*20)|0.3*sin(2*PI*450*t)|'"$SP"'|0.4*sin(2*PI*50*t)|0.25*sin(2*PI*800*t)*(0.5+0.5*sin(2*PI*0.3*t))|0.2*sin(2*PI*(200*t+300*t*t))'
for r in 48000 44100; do
	sfx=; [ $r = 44100 ] && sfx=44
	ff -f lavfi -i "aevalsrc=exprs='$ML|$MR':s=$r:d=8" -c:a pcm_f32le "$D/music$sfx.wav"
	ff -f lavfi -i "aevalsrc=exprs='$SP':s=$r:d=8" -c:a pcm_f32le "$D/speech$sfx.wav"
	ff -f lavfi -i "aevalsrc=exprs='$SU':s=$r:d=8:c=5.1" -c:a pcm_f32le "$D/surround$sfx.wav"
done
ff -f lavfi -i "aevalsrc=exprs='$LD':s=48000:d=8" -c:a pcm_f32le "$D/loud.wav"

# ---- Opus ----
opus() {   # name source bitrate frame-ms [extra encoder options]
	n=$1; src=$2; b=$3; fd=$4; shift 4
	ff -i "$D/$src.wav" -c:a libopus -b:a "$b" -frame_duration "$fd" "$@" "$D/$n.opus"
}
opus op_st128_20 music 128k 20
opus op_st256_10 music 256k 10
opus op_st64_60 music 64k 60
opus op_st48_40 music 48k 40
opus op_st96_20_loud loud 96k 20
opus op_mo24_20 speech 24k 20 -application voip
opus op_mo32_60 speech 32k 60 -application voip
opus op_mo64_10 music 64k 10 -ac 1
opus op_51_256_20 surround 256k 20 -mapping_family 1

# ---- AAC ----
# (PNS off: perceptual noise substitution is random noise by design - no two decoders give the same waveform; the
#  one stream with it, aac_st48_160_pns, is compared by band energies)
ff -i "$D/music44.wav" -c:a aac -aac_pns 0 -b:a 128k -f adts "$D/aac_st44_128.aac"
ff -i "$D/music.wav" -c:a aac -aac_pns 0 -b:a 192k "$D/aac_st48_192.m4a"
ff -i "$D/speech44.wav" -c:a aac -aac_pns 0 -b:a 64k "$D/aac_mo44_64.m4a"
ff -i "$D/speech.wav" -c:a aac -aac_pns 0 -b:a 48k -f adts "$D/aac_mo48_48.aac"
ff -i "$D/surround.wav" -c:a aac -aac_pns 0 -b:a 384k "$D/aac_51_48_384.m4a"
ff -i "$D/surround44.wav" -c:a aac -aac_pns 0 -b:a 320k -f adts "$D/aac_51_44_320.aac"
ff -i "$D/music.wav" -c:a aac -b:a 160k "$D/aac_st48_160_pns.m4a"
ff -i "$D/music44.wav" -c:a aac_at -profile:a 4 -b:a 64k "$D/he_st44_64.m4a"
ff -i "$D/music.wav" -c:a aac_at -profile:a 28 -b:a 32k "$D/he2_st48_32.m4a"

# ---- references ----
for f in "$D"/*.opus "$D"/*.aac "$D"/*.m4a; do
	n=${f%.*}
	case "$f" in
	*.opus) ff -c:a libopus -i "$f" -f s16le "$n.ref"; fmt=s16 ;;
	*)      ff -c:a aac -i "$f" -f f32le "$n.ref"; fmt=f32 ;;
	esac
	info=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate,channels,channel_layout -of default=nw=1 "$f" | tr '\n' ' ')
	echo "$info format=$fmt" > "$n.info"
done
echo "$stamp" > "$D/.stamp"
echo "$D"
