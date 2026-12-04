#!/bin/sh
# mkaudio.sh - the sound files of the TEE Media Player PS3's music player (leaf 2.2): every sound container and codec
# case of V0.0.2 at the bit rates people use (TEE, 3 Dec 2026), short (5 - 8 s each), every file with its tags. Made
# with ffmpeg 9 (never downloaded) into $PLAYER_MEDIA/audio (default ~/Library/Caches/tee-player-media/audio) beside
# the sound tests' own files (player/tests/audio/mkmedia.sh: names without the snd_ prefix - neither script touches
# the other's files).
#   sound: synthesized as tools/media/mkmedia.sh does it - a slowly breathing A major chord over soft pink noise (the
#          noise's seed fixed: the same bytes every run), at 44.1, 48 or 96 kHz, mono / stereo / 5.1.
#   AAC (ADTS .aac and MP4 .m4a): 32, 64, 128, 256, 320 kbit/s, mono / stereo, 44.1 / 48 kHz - ffmpeg's encoder (PNS
#          off, except one stream with it: no two decoders give PNS's noise the same waveform), Apple's (aac_at, as
#          iTunes files); ADTS with ID3v2.4 tags, one with only ID3v1, one with CRC (protection_absent 0); an M4A
#          with a cover picture (covr: not a track).
#   Opus (Ogg .opus, WebM, Matroska .mka): 32, 64, 128, 256, 320 kbit/s, mono / stereo, from 44.1 / 48 kHz sound.
#          libopus takes at most 256 kbit/s a channel: mono stops at 256 (its 320 slot is mono 256 or stereo 320),
#          stereo 320 is there. One Ogg file paginated by hand (packets over pages, pages without a granule), one 5.1
#          (mapping family 1), one Matroska file with tags at the tagging levels (album 50, song 30, a track's, a
#          chapter's), one with a cover attachment.
#   Vorbis (Ogg, ffmpeg's encoder): one stream with block sizes 256 / 2048 and short / long blocks set by hand: the
#          packets' sample counts against libvorbis' rule (its sound no longer the encoder's: ffmpeg's decoder refuses
#          many of its packets; libvorbis decodes it as the specification says - its .lvref is the only reference).
#   WAV: PCM unsigned 8, signed 16 / 24 / 32, float 32 / 64 bit at 44.1 / 48 / 96 kHz, mono / stereo / 5.1, RIFF,
#          WAVE_FORMAT_EXTENSIBLE, RF64, LIST INFO tags, one with an ID3v2.3 tag (UTF-16, unsynchronised) as well.
#   PCM in Matroska: big-endian 16 bit, 24 bit at 96 kHz (blocks of 8192 frames), float 32, unsigned 8.
#   MP3 / FLAC: an .mp3 (ffmpeg's libmp3lame), a .flac (ffmpeg's encoder), MP3 in Matroska.
#   The review's cases (leaf 2.2 G7, audiotools.py makes them): ADTS with 4 raw data blocks a frame and CRC (one
#          packet a block) and 2 without CRC (refused), ADTS 2.1 with channel configuration 0 and its PCE, ADTS behind
#          two ID3v2.4 tags (unsynchronisation by the header's flag and with grouping / data length indicator, iTunes'
#          plain frame sizes); Ogg Opus with a lost middle page of a packet over three pages (beside it its intact
#          twin .intact and .json: the lost packet), two links of the same serial (cat a a), audio packets on the
#          OpusTags page, a 3 MB cover picture first in the comments over 700 header pages (Opus and Vorbis);
#          Matroska PCM without SamplingFrequency / Channels (RFC 9559's defaults 8000 Hz / 1).
#   Leaf 2.5 (MP3 / FLAC / Vorbis played; lame, flac and libvorbis from Homebrew, never downloaded):
#   MP3:   CBR 32 (MPEG-2 mono 22.05 kHz: frames too small for LAME's tag), 64 (mono), 256, 320 kbit/s and VBR (LAME
#          -V 2: Xing with its TOC; ffmpeg's libmp3lame -q 4), LAME's Info / Xing tags with encoder delay and padding;
#          ID3v2 only, ID3v2 and ID3v1, ID3v1 only; one without any Xing / LAME tag (192 kbit/s, over 128 KB: its
#          duration estimated); a VBR file with Fraunhofer's VBRI header in place of the Xing tag (audiotools.py
#          vbri; over 128 KB); junk between the ID3v2 tag and the first frame (audiotools.py junk); MP2 (layer II).
#   FLAC:  16 / 24 bit, 44.1 / 48 / 96 kHz, mono / stereo / 5.1, with a seek table (a point a second) and without
#          one, Vorbis comments, a PICTURE block, padding (the flac tool); ID3v2 in front and ID3v1 behind (taggers'
#          habit: audiotools.py id3wrap); 96 kHz from ffmpeg's encoder (blocks of 8192 samples: within mp_adec's
#          MP_ADEC_MAX_FRAMES since that is 16384 - refused before, at 5760); FLAC in Matroska.
#   Vorbis (libvorbis, tests/demux/media/vorbisenc.c): 32 / 64 / 128 / 256 / 320 kbit/s (ABR; 32 kbit/s mono),
#          5.1, comments; Vorbis in WebM.
# References (for the sound tests): <name>.ref, raw - Opus decoded by ffmpeg's libopus decoder to s16, AAC by
# ffmpeg's aac decoder to f32, PCM converted by ffmpeg to f32, MP3 / MP2 by ffmpeg's float decoders, FLAC and Vorbis
# by ffmpeg's decoders, to f32 (ffmpeg's trimming applied: LAME's delay and padding, Ogg's granules) - and
# <name>.info (sample_rate, channels, layout, format), as player/tests/audio/mkmedia.sh writes them; Ogg Vorbis also
# by libvorbis, the reference decoder (tests/demux/media/vorbisdec.c: <name>.lvref, f32, ffmpeg's channel order, the
# granules' trimming, sample 0 at the stream's time 0) - ffmpeg's native decoder does not decode its native encoder's
# streams as libvorbis does, nor the stream whose modes were set by hand (that one: .lvref and .info only).
# Output: the files, their references and mkaudio.tsv (name, bytes, what it tests). A file already there is kept
# while this script and audiotools.py are unchanged (stamp .mkaudio.stamp); any change makes all of its files anew.
# Prints the list and AUDIO MEDIA OK; exits non-zero when anything is missing or broken.
set -eu

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
TOOLS="$ROOT/player/tests/demux/media/audiotools.py"
VENC="$ROOT/player/tests/demux/media/vorbisenc.c"
VDEC="$ROOT/player/tests/demux/media/vorbisdec.c"
OUT=${PLAYER_MEDIA:-$HOME/Library/Caches/tee-player-media}/audio
TMP="$OUT/.mkaudio.tmp"
N=86                                    # the files this script makes

for t in ffmpeg ffprobe python3 lame flac cc; do
	command -v $t > /dev/null 2>&1 || { echo "mkaudio: $t is missing" >&2; exit 1; }
done
mkdir -p "$OUT"
STAMP=$(cat "$0" "$TOOLS" "$VENC" "$VDEC" | shasum | cut -c1-16)
if [ "$(cat "$OUT/.mkaudio.stamp" 2> /dev/null || true)" != "$STAMP" ]; then
	echo "mkaudio: new or changed script: making every file anew"
	rm -f "$OUT"/snd_* "$OUT/mkaudio.tsv" "$OUT/.mkaudio.stamp"
fi
rm -rf "$TMP"
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
: > "$TMP/list.tsv"
FF="ffmpeg -nostdin -hide_banner -loglevel error -y"

# the sound: snd RATE CHANNELS(1, 2, 6) DURATION -> $TMP/src_RATE_CH_DUR.wav (float), made once
snd() {
	r=$1; c=$2; d=$3; f="$TMP/src_${r}_${c}_${d}.wav"
	if [ ! -s "$f" ]; then
		L='0.10*sin(2*PI*220*t)*(0.6+0.4*sin(2*PI*0.21*t))+0.075*sin(2*PI*277.18*t)*(0.6+0.4*sin(2*PI*0.27*t+1.1))+0.065*sin(2*PI*329.63*t)*(0.6+0.4*sin(2*PI*0.33*t+2.3))+0.04*sin(2*PI*440*t)*(0.5+0.5*sin(2*PI*0.45*t+0.7))+0.02*sin(2*PI*3520*t)*(0.5+0.5*sin(2*PI*1.3*t))'
		R='0.10*sin(2*PI*220.4*t)*(0.6+0.4*sin(2*PI*0.23*t+0.5))+0.075*sin(2*PI*277.6*t)*(0.6+0.4*sin(2*PI*0.29*t+1.7))+0.065*sin(2*PI*330.1*t)*(0.6+0.4*sin(2*PI*0.31*t+2.9))+0.04*sin(2*PI*440.5*t)*(0.5+0.5*sin(2*PI*0.41*t+1.9))+0.02*sin(2*PI*5274*t)*(0.5+0.5*sin(2*PI*0.9*t))'
		fo=$(awk -v d="$d" 'BEGIN { print d - 0.8 }')
		g="aevalsrc=exprs='$L|$R':s=$r:d=$d[tones];anoisesrc=c=pink:a=0.05:r=$r:d=$d:s=20261202,lowpass=f=6000,volume='0.5+0.5*sin(2*PI*0.07*t)':eval=frame,aformat=channel_layouts=stereo[noise];[tones][noise]amix=inputs=2:normalize=0,afade=t=in:d=0.6,afade=t=out:st=$fo:d=0.8"
		case $c in
		1) g="$g,pan=mono|c0=0.5*c0+0.5*c1" ;;
		6) g="$g,pan=5.1|FL=c0|FR=c1|FC=0.5*c0+0.5*c1|LFE=0.2*c0+0.2*c1|BL=0.7*c0|BR=0.7*c1" ;;
		esac
		$FF -filter_complex "$g[a]" -map '[a]' -c:a pcm_f32le "$f"
	fi
	echo "$f"
}

TOTAL=$N
k=0                                     # the files so far: the track number of the file being made
ALBUM='Testalbum Äöü ß – 🎵'
tags() {   # TITLE -> the metadata options of file k (one a line)
	printf '%s\n' -metadata "title=$1" -metadata "artist=TEE Klangwerk" -metadata "album=$ALBUM" \
		-metadata "date=2026-12-03" -metadata "track=$k/$TOTAL"
}
title_of() { echo "$1" | sed 's/^snd_//; s/\.[a-z0-9]*$//; s/_/ /g'; }
have() { [ -s "$OUT/$1" ]; }
note() { printf '%s\t%s\t%s\n' "$1" "$(wc -c < "$OUT/$1" | tr -d ' ')" "$2" >> "$TMP/list.tsv"; }
done_() { mv "$TMP/$1" "$OUT/$1"; note "$1" "$2"; }
# mk NAME DESCRIPTION -- ffmpeg arguments (the output is $TMP/NAME, the tags added)
mk() {
	n=$1; what=$2; shift 3
	k=$((k + 1))
	if have "$n"; then
		note "$n" "$what"
		return
	fi
	ifs=$IFS
	IFS='
'
	set -- "$@" $(tags "$(title_of "$n")")
	IFS=$ifs
	$FF "$@" "$TMP/$n"
	done_ "$n" "$what"
}
# by hand: hand NAME DESCRIPTION -> 0 when the file must be made (k counted; the caller makes $TMP/NAME, then done_)
hand() {
	k=$((k + 1))
	if have "$1"; then
		note "$1" "$2"
		return 1
	fi
	return 0
}
ff_tags() {   # ffmpeg ARGS... OUT with file k's tags (title from the name of the file being made: $n)
	ifs=$IFS
	IFS='
'
	set -- "$@" $(tags "$(title_of "$n")")
	IFS=$ifs
	out=$1; shift
	$FF "$@" "$out"
}

# ---- AAC: ADTS ----
mk snd_aac_adts_032k_mono44.aac "ADTS AAC LC 32k mono 44.1 kHz, ID3v2.4" -- -i "$(snd 44100 1 6)" -c:a aac -aac_pns 0 -b:a 32k -write_id3v2 1 -f adts
mk snd_aac_adts_064k_st48_pns.aac "ADTS AAC LC 64k stereo 48 kHz with PNS, ID3v2.4" -- -i "$(snd 48000 2 6)" -c:a aac -b:a 64k -write_id3v2 1 -f adts
mk snd_aac_adts_128k_st44.aac "ADTS AAC LC 128k stereo 44.1 kHz, ID3v2.4" -- -i "$(snd 44100 2 7)" -c:a aac -aac_pns 0 -b:a 128k -write_id3v2 1 -f adts
n=snd_aac_adts_256k_st48.aac
if hand $n "ADTS AAC LC 256k stereo 48 kHz, ID3v1.1 at the end only"; then
	$FF -i "$(snd 48000 2 6)" -c:a aac -aac_pns 0 -b:a 256k -f adts "$TMP/$n"
	python3 "$TOOLS" id3v1 "$TMP/$n" "aac adts 256k st48" "TEE Klangwerk" "Testalbum Aeoeue" 2026 $k
	done_ $n "ADTS AAC LC 256k stereo 48 kHz, ID3v1.1 at the end only"
fi
mk snd_aac_adts_320k_st44.aac "ADTS AAC LC 320k stereo 44.1 kHz, ID3v2.4 (over 128 KB: duration estimated)" -- -i "$(snd 44100 2 8)" -c:a aac -aac_pns 0 -b:a 320k -write_id3v2 1 -f adts
n=snd_aac_adts_crc_mono48.aac
if hand $n "ADTS AAC LC 96k mono 48 kHz with CRC (protection_absent 0), ID3v2.4"; then
	ff_tags "$TMP/plain.aac" -i "$(snd 48000 1 5)" -c:a aac -aac_pns 0 -b:a 96k -write_id3v2 1 -f adts
	python3 "$TOOLS" adtscrc "$TMP/plain.aac" "$TMP/$n"
	done_ $n "ADTS AAC LC 96k mono 48 kHz with CRC (protection_absent 0), ID3v2.4"
fi

# ---- AAC: MP4 ----
mk snd_aac_m4a_032k_mono48.m4a "M4A AAC LC 32k mono 48 kHz (ffmpeg), ilst" -- -i "$(snd 48000 1 6)" -c:a aac -aac_pns 0 -b:a 32k
mk snd_aac_m4a_064k_st44.m4a "M4A AAC LC 64k stereo 44.1 kHz (ffmpeg), ilst" -- -i "$(snd 44100 2 6)" -c:a aac -aac_pns 0 -b:a 64k
mk snd_aac_m4a_128k_st48_at.m4a "M4A AAC LC 128k stereo 48 kHz (Apple AudioToolbox), ilst" -- -i "$(snd 48000 2 7)" -c:a aac_at -b:a 128k
n=snd_aac_m4a_256k_st44_at.m4a
if ! have $n; then
	$FF -f lavfi -i "color=c=0x2DD4BF:s=96x96:d=1,drawbox=x=24:y=24:w=48:h=48:color=0x7C6CFF:t=fill" -frames:v 1 "$TMP/cover.png"
	mk $n "M4A AAC LC 256k stereo 44.1 kHz (Apple), ilst, cover picture (covr)" -- -i "$(snd 44100 2 6)" -i "$TMP/cover.png" \
		-map 0:a -map 1:v -c:a aac_at -b:a 256k -c:v copy -disposition:v attached_pic
else mk $n "M4A AAC LC 256k stereo 44.1 kHz (Apple), ilst, cover picture (covr)" --; fi
mk snd_aac_m4a_320k_st48.m4a "M4A AAC LC 320k stereo 48 kHz (ffmpeg), ilst" -- -i "$(snd 48000 2 8)" -c:a aac -aac_pns 0 -b:a 320k

# ---- Opus: Ogg ----
mk snd_opus_ogg_032k_mono48.opus "Ogg Opus 32k mono 48 kHz (voip), OpusTags" -- -i "$(snd 48000 1 6)" -c:a libopus -b:a 32k -application voip
mk snd_opus_ogg_064k_st44.opus "Ogg Opus 64k stereo from 44.1 kHz, OpusTags" -- -i "$(snd 44100 2 6)" -c:a libopus -b:a 64k
mk snd_opus_ogg_128k_st48.opus "Ogg Opus 128k stereo 48 kHz, OpusTags" -- -i "$(snd 48000 2 7)" -c:a libopus -b:a 128k
mk snd_opus_ogg_256k_mono44.opus "Ogg Opus 256k mono from 44.1 kHz (libopus' most for one channel), OpusTags" -- -i "$(snd 44100 1 6)" -c:a libopus -b:a 256k
mk snd_opus_ogg_320k_st48.opus "Ogg Opus 320k stereo 48 kHz, OpusTags" -- -i "$(snd 48000 2 8)" -c:a libopus -b:a 320k
n=snd_opus_ogg_pages_st48.opus
if hand $n "Ogg Opus 160k stereo, paginated by hand: packets over pages, pages without a granule"; then
	ff_tags "$TMP/plain.opus" -i "$(snd 48000 2 6)" -c:a libopus -b:a 160k -frame_duration 60
	python3 "$TOOLS" repage "$TMP/plain.opus" "$TMP/$n" 17
	done_ $n "Ogg Opus 160k stereo, paginated by hand: packets over pages, pages without a granule"
fi
mk snd_opus_ogg_51_48.opus "Ogg Opus 5.1 256k (channel mapping family 1), OpusTags" -- -i "$(snd 48000 6 6)" -c:a libopus -b:a 256k -mapping_family 1

# ---- Opus: WebM / Matroska ----
mk snd_opus_webm_032k_mono44.webm "WebM Opus 32k mono from 44.1 kHz, Tags" -- -i "$(snd 44100 1 6)" -c:a libopus -b:a 32k
mk snd_opus_webm_064k_st48.webm "WebM Opus 64k stereo 48 kHz, Tags" -- -i "$(snd 48000 2 6)" -c:a libopus -b:a 64k
mk snd_opus_webm_128k_st44.webm "WebM Opus 128k stereo from 44.1 kHz, Tags" -- -i "$(snd 44100 2 7)" -c:a libopus -b:a 128k
mk snd_opus_webm_256k_st48.webm "WebM Opus 256k stereo 48 kHz, Tags" -- -i "$(snd 48000 2 6)" -c:a libopus -b:a 256k
mk snd_opus_webm_320k_st44.webm "WebM Opus 320k stereo from 44.1 kHz, Tags" -- -i "$(snd 44100 2 8)" -c:a libopus -b:a 320k
mk snd_opus_mka_032k_mono48.mka "Matroska Opus 32k mono 48 kHz, Tags" -- -i "$(snd 48000 1 6)" -c:a libopus -b:a 32k
mk snd_opus_mka_064k_st44.mka "Matroska Opus 64k stereo from 44.1 kHz, Tags" -- -i "$(snd 44100 2 6)" -c:a libopus -b:a 64k
mk snd_opus_mka_128k_st48.mka "Matroska Opus 128k stereo 48 kHz, Tags" -- -i "$(snd 48000 2 7)" -c:a libopus -b:a 128k
mk snd_opus_mka_256k_mono44.mka "Matroska Opus 256k mono from 44.1 kHz (libopus' most for one channel), Tags" -- -i "$(snd 44100 1 6)" -c:a libopus -b:a 256k
n=snd_opus_mka_320k_st48.mka
if ! have $n; then
	[ -s "$TMP/cover.png" ] || $FF -f lavfi -i "color=c=0x2DD4BF:s=96x96:d=1,drawbox=x=24:y=24:w=48:h=48:color=0x7C6CFF:t=fill" -frames:v 1 "$TMP/cover.png"
	mk $n "Matroska Opus 320k stereo 48 kHz, Tags, a cover attachment (not a track)" -- -i "$(snd 48000 2 8)" -c:a libopus -b:a 320k \
		-attach "$TMP/cover.png" -metadata:s:t mimetype=image/png -metadata:s:t filename=cover.png
else mk $n "Matroska Opus 320k stereo 48 kHz, Tags, a cover attachment (not a track)" --; fi
n=snd_opus_mka_levels.mka
if hand $n "Matroska by hand: Opus, Tags at the levels album 50 / song 30 / a track's / a chapter's"; then
	$FF -i "$(snd 48000 2 6)" -c:a libopus -b:a 96k "$TMP/levels.opus"
	python3 "$TOOLS" mkalevels "$TMP/levels.opus" "$TMP/$n"
	done_ $n "Matroska by hand: Opus, Tags at the levels album 50 / song 30 / a track's / a chapter's"
fi
mk snd_aac_mka_128k_st44.mka "Matroska AAC LC 128k stereo 44.1 kHz (A_AAC + CodecPrivate), Tags" -- -i "$(snd 44100 2 6)" -c:a aac -aac_pns 0 -b:a 128k

# ---- Vorbis (named) ----
mk snd_vorbis_ogg_st44.ogg "Ogg Vorbis stereo 44.1 kHz (ffmpeg's encoder), comments - decoded in wave 2" -- -i "$(snd 44100 2 6)" -c:a vorbis -strict -2 -b:a 128k
n=snd_vorbis_ogg_modes.ogg
[ -s "$OUT/$n.json" ] || rm -f "$OUT/$n"
if hand $n "Ogg Vorbis by hand: block sizes 256 / 2048, short and long blocks (the sample counts' rule; its sound: libvorbis's decode - ffmpeg's decoder refuses many of its packets)"; then
	ff_tags "$TMP/plain.ogg" -i "$(snd 44100 2 5)" -c:a vorbis -strict -2 -b:a 128k
	python3 "$TOOLS" vmodes "$TMP/plain.ogg" "$TMP/$n" "$OUT/$n.json"
	done_ $n "Ogg Vorbis by hand: block sizes 256 / 2048, short and long blocks (the sample counts' rule; its sound: libvorbis's decode - ffmpeg's decoder refuses many of its packets)"
fi

# ---- WAV ----
mk snd_wav_u8_mono44.wav "WAV PCM unsigned 8 bit mono 44.1 kHz, LIST INFO" -- -i "$(snd 44100 1 5)" -c:a pcm_u8
mk snd_wav_s16_st44.wav "WAV PCM 16 bit stereo 44.1 kHz (CD), LIST INFO" -- -i "$(snd 44100 2 6)" -c:a pcm_s16le
mk snd_wav_s16_mono48.wav "WAV PCM 16 bit mono 48 kHz, LIST INFO" -- -i "$(snd 48000 1 5)" -c:a pcm_s16le
mk snd_wav_s24_st48.wav "WAV PCM 24 bit stereo 48 kHz (WAVE_FORMAT_EXTENSIBLE), LIST INFO" -- -i "$(snd 48000 2 6)" -c:a pcm_s24le
mk snd_wav_s24_st96.wav "WAV PCM 24 bit stereo 96 kHz (EXTENSIBLE; ffmpeg's packets of 8192 frames, the player's 4096), LIST INFO" -- -i "$(snd 96000 2 5)" -c:a pcm_s24le
mk snd_wav_s32_mono96.wav "WAV PCM 32 bit mono 96 kHz (EXTENSIBLE), LIST INFO" -- -i "$(snd 96000 1 5)" -c:a pcm_s32le
mk snd_wav_f32_st44.wav "WAV IEEE float 32 bit stereo 44.1 kHz, LIST INFO" -- -i "$(snd 44100 2 6)" -c:a pcm_f32le
mk snd_wav_f32_st96.wav "WAV IEEE float 32 bit stereo 96 kHz, LIST INFO" -- -i "$(snd 96000 2 5)" -c:a pcm_f32le
mk snd_wav_f64_mono48.wav "WAV IEEE float 64 bit mono 48 kHz, LIST INFO" -- -i "$(snd 48000 1 5)" -c:a pcm_f64le
mk snd_wav_s16_rf64_st48.wav "RF64 (ds64) PCM 16 bit stereo 48 kHz, LIST INFO" -- -i "$(snd 48000 2 6)" -c:a pcm_s16le -rf64 always
mk snd_wav_s24_51_48.wav "WAV PCM 24 bit 5.1 48 kHz (EXTENSIBLE, channel mask 0x3F: down-mixed), LIST INFO" -- -i "$(snd 48000 6 5)" -c:a pcm_s24le
n=snd_wav_s16_id3_st44.wav
if hand $n "WAV PCM 16 bit stereo 44.1 kHz, LIST INFO and an id3 chunk (ID3v2.3, UTF-16, unsynchronised: it wins)"; then
	$FF -i "$(snd 44100 2 5)" -c:a pcm_s16le -metadata "title=INFO-Titel (verliert)" -metadata "artist=INFO-Künstler" \
		-metadata "album=INFO-Album" -metadata "date=1999" -metadata "track=1" "$TMP/plain.wav"
	python3 "$TOOLS" wavid3 "$TMP/plain.wav" "$TMP/$n" "wav s16 id3 st44 – ID3-Titel ÿ€" "TEE Klangwerk" "$ALBUM" \
		2026 "$k/$TOTAL"
	done_ $n "WAV PCM 16 bit stereo 44.1 kHz, LIST INFO and an id3 chunk (ID3v2.3, UTF-16, unsynchronised: it wins)"
fi

# ---- PCM in Matroska ----
mk snd_pcm_mka_s16be_st48.mka "Matroska PCM 16 bit big-endian (A_PCM/INT/BIG) stereo 48 kHz, Tags" -- -i "$(snd 48000 2 5)" -c:a pcm_s16be
n=snd_pcm_mka_s24_st96.mka
if ! have $n; then
	$FF -i "$(snd 96000 2 5)" -c:a pcm_s24le "$TMP/hires.wav"
	mk $n "Matroska PCM 24 bit stereo 96 kHz in blocks of 8192 frames (returned as 4096), Tags" -- -i "$TMP/hires.wav" -c:a copy
else mk $n "Matroska PCM 24 bit stereo 96 kHz in blocks of 8192 frames (returned as 4096), Tags" --; fi
mk snd_pcm_mka_f32_st44.mka "Matroska PCM float 32 bit (A_PCM/FLOAT/IEEE) stereo 44.1 kHz, Tags" -- -i "$(snd 44100 2 5)" -c:a pcm_f32le
mk snd_pcm_mka_u8_mono48.mka "Matroska PCM unsigned 8 bit mono 48 kHz, Tags" -- -i "$(snd 48000 1 5)" -c:a pcm_u8

# ---- MP3 / FLAC ----
mk snd_mp3_128k_st44.mp3 "MP3 128k stereo 44.1 kHz (ffmpeg's libmp3lame: Info tag, LAME delays), ID3v2.3" -- -i "$(snd 44100 2 5)" -c:a libmp3lame -b:a 128k -id3v2_version 3
mk snd_flac_st44.flac "FLAC 16 bit stereo 44.1 kHz (ffmpeg's encoder, blocks of 4608), Vorbis comments" -- -i "$(snd 44100 2 5)" -c:a flac -sample_fmt s16
mk snd_mp3_mka_128k_st44.mka "Matroska MP3 128k stereo 44.1 kHz (A_MPEG/L3)" -- -i "$(snd 44100 2 5)" -c:a libmp3lame -b:a 128k

# ---- the review's cases ----
n=snd_aac_adts_blocks_crc_st44.aac
if hand $n "ADTS AAC LC 128k stereo 44.1 kHz (the frames of snd_aac_adts_128k_st44.aac): 4 raw data blocks a frame, CRC"; then
	python3 "$TOOLS" adtsblocks "$OUT/snd_aac_adts_128k_st44.aac" "$TMP/$n" 4 1
	done_ $n "ADTS AAC LC 128k stereo 44.1 kHz (the frames of snd_aac_adts_128k_st44.aac): 4 raw data blocks a frame, CRC"
fi
n=snd_aac_adts_blocks_st44.aac
if hand $n "ADTS AAC LC 128k stereo 44.1 kHz: 2 raw data blocks a frame without CRC (no positions: refused)"; then
	python3 "$TOOLS" adtsblocks "$OUT/snd_aac_adts_128k_st44.aac" "$TMP/$n" 2 0
	done_ $n "ADTS AAC LC 128k stereo 44.1 kHz: 2 raw data blocks a frame without CRC (no positions: refused)"
fi
mk snd_aac_adts_pce_21_48.aac "ADTS AAC LC 128k 2.1 48 kHz: channel configuration 0, the PCE in the first frame, ID3v2.4" -- \
	-i "$(snd 48000 2 6)" -af "pan=2.1|FL=c0|FR=c1|LFE=0.2*c0+0.2*c1" -c:a aac -aac_pns 0 -b:a 128k -write_id3v2 1 -f adts
n=snd_aac_adts_id3v24_st48.aac
if hand $n "ADTS AAC LC 96k stereo 48 kHz behind two ID3v2.4 tags: unsynchronisation (header flag; grouping + length), iTunes' sizes"; then
	$FF -i "$(snd 48000 2 5)" -c:a aac -aac_pns 0 -b:a 96k -f adts "$TMP/plain.aac"
	python3 "$TOOLS" id3v24 "$TMP/plain.aac" "$TMP/$n" "$k/$TOTAL"
	done_ $n "ADTS AAC LC 96k stereo 48 kHz behind two ID3v2.4 tags: unsynchronisation (header flag; grouping + length), iTunes' sizes"
fi
n=snd_opus_ogg_lost_st48.opus
{ [ -s "$OUT/$n.json" ] && [ -s "$OUT/$n.intact" ]; } || rm -f "$OUT/$n"
if hand $n "Ogg Opus 256k stereo 60 ms: a packet over three pages, the middle one's CRC broken (that packet lost, not joined)"; then
	ff_tags "$TMP/plain.opus" -i "$(snd 48000 2 6)" -c:a libopus -b:a 256k -frame_duration 60
	python3 "$TOOLS" ogglost "$TMP/plain.opus" "$TMP/$n" "$OUT/$n.intact" "$OUT/$n.json"
	done_ $n "Ogg Opus 256k stereo 60 ms: a packet over three pages, the middle one's CRC broken (that packet lost, not joined)"
fi
n=snd_opus_ogg_chain_same.opus
if hand $n "Ogg Opus: snd_opus_ogg_032k_mono48.opus twice (cat a a: a second link of the same serial - not read)"; then
	cat "$OUT/snd_opus_ogg_032k_mono48.opus" "$OUT/snd_opus_ogg_032k_mono48.opus" > "$TMP/$n"
	done_ $n "Ogg Opus: snd_opus_ogg_032k_mono48.opus twice (cat a a: a second link of the same serial - not read)"
fi
n=snd_opus_ogg_shared_st48.opus
if hand $n "Ogg Opus 96k stereo: the first two audio packets on the OpusTags page (kept, as ffmpeg keeps them)"; then
	ff_tags "$TMP/plain.opus" -i "$(snd 48000 2 5)" -c:a libopus -b:a 96k
	python3 "$TOOLS" oggshare "$TMP/plain.opus" "$TMP/$n"
	done_ $n "Ogg Opus 96k stereo: the first two audio packets on the OpusTags page (kept, as ffmpeg keeps them)"
fi
bigpng() { [ -s "$TMP/big.png" ] || $FF -f lavfi -i "color=c=gray:s=1024x768,noise=alls=100:allf=t+u" -frames:v 1 "$TMP/big.png"; }
n=snd_opus_ogg_bigtags_st48.opus
if hand $n "Ogg Opus 64k stereo: a 3 MB cover picture first in OpusTags, the tags behind it, header pages of 4 KB (over 700)"; then
	bigpng
	ff_tags "$TMP/plain.opus" -i "$(snd 48000 2 5)" -c:a libopus -b:a 64k
	python3 "$TOOLS" oggbig "$TMP/plain.opus" "$TMP/$n" "$TMP/big.png"
	done_ $n "Ogg Opus 64k stereo: a 3 MB cover picture first in OpusTags, the tags behind it, header pages of 4 KB (over 700)"
fi
n=snd_vorbis_ogg_bigtags_st44.ogg
if hand $n "Ogg Vorbis stereo 44.1 kHz: a 3 MB cover picture first in the comments, the setup header behind it (over 700 pages)"; then
	bigpng
	ff_tags "$TMP/plain.ogg" -i "$(snd 44100 2 5)" -c:a vorbis -strict -2 -b:a 128k
	python3 "$TOOLS" oggbig "$TMP/plain.ogg" "$TMP/$n" "$TMP/big.png"
	done_ $n "Ogg Vorbis stereo 44.1 kHz: a 3 MB cover picture first in the comments, the setup header behind it (over 700 pages)"
fi
n=snd_pcm_mka_nodef_mono8.mka
if hand $n "Matroska PCM 16 bit mono 8 kHz without SamplingFrequency and Channels (RFC 9559's defaults: 8000 Hz, 1)"; then
	ff_tags "$TMP/plain.mka" -i "$(snd 16000 1 5)" -ar 8000 -c:a pcm_s16le
	python3 "$TOOLS" mkanodef "$TMP/plain.mka" "$TMP/$n"
	done_ $n "Matroska PCM 16 bit mono 8 kHz without SamplingFrequency and Channels (RFC 9559's defaults: 8000 Hz, 1)"
fi

# ---- leaf 2.5: MP3 (lame, ffmpeg), FLAC (flac, ffmpeg), Vorbis (libvorbis) ----
# pcm FORMAT RATE CHANNELS DURATION -> $TMP/pcm_...wav (integer PCM for lame and flac, from the same sound)
pcm() {
	f="$TMP/pcm_$1_$2_$3_$4.wav"
	[ -s "$f" ] || $FF -i "$(snd "$2" "$3" "$4")" -c:a "pcm_$1" "$f"
	echo "$f"
}
# lame_tags TAGS-KIND -> lame's tag options of file k (ASCII: lame's front end writes the bytes as Latin-1)
lame_tags() {
	printf '%s\n' --tt "$(title_of "$n")" --ta "TEE Klangwerk" --tl "Testalbum Aeoeue" --ty 2026 --tn "$k/$TOTAL" "$1"
}
# lame_mk NAME DESCRIPTION TAGS-KIND (--id3v2-only / --add-id3v2 / --id3v1-only) LAME-OPTIONS... -- INPUT
lame_mk() {
	n=$1; what=$2; kind=$3; shift 3
	if hand "$n" "$what"; then
		opts=''
		while [ "$1" != -- ]; do opts="$opts $1"; shift; done
		shift
		ifs=$IFS
		IFS='
'
		# shellcheck disable=SC2086
		set -- $(lame_tags "$kind") "$1" "$TMP/$n"
		IFS=$ifs
		# shellcheck disable=SC2086
		lame --quiet --noreplaygain $opts "$@"
		done_ "$n" "$what"
	fi
}
lame_mk snd_mp3_032k_mono22.mp3 "MP3 CBR 32k mono 22.05 kHz (MPEG-2, 576 samples a frame; frames of 104 bytes hold no LAME Info tag: none), ID3v2 only (lame)" \
	--id3v2-only -b 32 -m m --resample 22.05 -- "$(pcm s16le 44100 1 6)"
mk snd_mp3_064k_mono44.mp3 "MP3 CBR 64k mono 44.1 kHz (ffmpeg's libmp3lame: Info tag at 17 bytes), ID3v2.4" -- -i "$(snd 44100 1 6)" -c:a libmp3lame -b:a 64k
lame_mk snd_mp3_256k_st48.mp3 "MP3 CBR 256k stereo 48 kHz, LAME Info tag, ID3v2 and ID3v1 (lame)" \
	--add-id3v2 -b 256 -- "$(pcm s16le 48000 2 6)"
lame_mk snd_mp3_320k_st44.mp3 "MP3 CBR 320k stereo 44.1 kHz, LAME Info tag (duration: its frames), ID3v1 only (lame)" \
	--id3v1-only -b 320 -- "$(pcm s16le 44100 2 7)"
lame_mk snd_mp3_vbr_v2_st44.mp3 "MP3 VBR -V 2 stereo 44.1 kHz, Xing with TOC and LAME delays, ID3v2 and ID3v1 (lame)" \
	--add-id3v2 -V 2 -- "$(pcm s16le 44100 2 8)"
mk snd_mp3_vbr_q4_st48.mp3 "MP3 VBR -q 4 stereo 48 kHz (ffmpeg's libmp3lame: Xing with TOC), ID3v2.4" -- -i "$(snd 48000 2 6)" -c:a libmp3lame -q:a 4
lame_mk snd_mp3_notag_st44.mp3 "MP3 CBR 192k stereo 44.1 kHz without any Xing / LAME tag (lame -t): no delay known, over 128 KB (duration estimated, seeks jump by the average frame), ID3v2" \
	--id3v2-only -t -b 192 -- "$(pcm s16le 44100 2 6)"
n=snd_mp3_vbri_st44.mp3
if hand $n "MP3 VBR -V 0 stereo 44.1 kHz with Fraunhofer's VBRI header (TOC of 2-byte entries, 8 frames each) in place of Xing, over 128 KB (seeks jump by the TOC), ID3v2 and ID3v1"; then
	lame --quiet --noreplaygain --add-id3v2 --tt "$(title_of $n)" --ta "TEE Klangwerk" --tl "Testalbum Aeoeue" --ty 2026 \
		--tn "$k/$TOTAL" -V 0 "$(pcm s16le 44100 2 6)" "$TMP/xing.mp3"
	python3 "$TOOLS" vbri "$TMP/xing.mp3" "$TMP/$n" 8
	done_ $n "MP3 VBR -V 0 stereo 44.1 kHz with Fraunhofer's VBRI header (TOC of 2-byte entries, 8 frames each) in place of Xing, over 128 KB (seeks jump by the TOC), ID3v2 and ID3v1"
fi
n=snd_mp3_junk_st48.mp3
if hand $n "MP3 CBR 160k stereo 48 kHz without a Xing tag: 3000 bytes of junk (false syncs) between the ID3v2 tag and the first frame"; then
	lame --quiet --noreplaygain --id3v2-only --tt "$(title_of $n)" --ta "TEE Klangwerk" --tl "Testalbum Aeoeue" --ty 2026 \
		--tn "$k/$TOTAL" -t -b 160 "$(pcm s16le 48000 2 5)" "$TMP/clean.mp3"
	python3 "$TOOLS" junk "$TMP/clean.mp3" "$TMP/$n" 3000
	done_ $n "MP3 CBR 160k stereo 48 kHz without a Xing tag: 3000 bytes of junk (false syncs) between the ID3v2 tag and the first frame"
fi
n=snd_mp2_192k_st48.mp2
if hand $n "MPEG-1 layer II 192k stereo 48 kHz (ffmpeg's mp2 encoder), ID3v2.3 in front and ID3v1 behind"; then
	$FF -i "$(snd 48000 2 5)" -c:a mp2 -b:a 192k -f mp2 "$TMP/plain.mp2"
	python3 "$TOOLS" id3wrap "$TMP/plain.mp2" "$TMP/$n" "$(title_of $n)" "TEE Klangwerk" "$ALBUM" 2026 "$k/$TOTAL"
	done_ $n "MPEG-1 layer II 192k stereo 48 kHz (ffmpeg's mp2 encoder), ID3v2.3 in front and ID3v1 behind"
fi
# FLAC by the reference encoder: flac_mk NAME DESCRIPTION FLAC-OPTIONS... -- INPUT
flac_mk() {
	n=$1; what=$2; shift 2
	if hand "$n" "$what"; then
		opts=''
		while [ "$1" != -- ]; do opts="$opts $1"; shift; done
		# shellcheck disable=SC2086
		flac --silent --force --no-utf8-convert $opts --tag="TITLE=$(title_of "$n")" --tag="ARTIST=TEE Klangwerk" --tag="ALBUM=$ALBUM" \
			--tag="DATE=2026-12-03" --tag="TRACKNUMBER=$k/$TOTAL" -o "$TMP/$n" "$2"
		done_ "$n" "$what"
	fi
}
[ -s "$TMP/cover.png" ] || $FF -f lavfi -i "color=c=0x2DD4BF:s=96x96:d=1,drawbox=x=24:y=24:w=48:h=48:color=0x7C6CFF:t=fill" -frames:v 1 "$TMP/cover.png"
flac_mk snd_flac_16_st48_seek.flac "FLAC 16 bit stereo 48 kHz (flac -5, blocks of 4096), a seek table (a point a second), comments, a PICTURE" \
	-5 -S 1s "--picture=$TMP/cover.png" -- "$(pcm s16le 48000 2 7)"
flac_mk snd_flac_24_st96.flac "FLAC 24 bit stereo 96 kHz (flac -8), no seek table, comments" -8 -S- -- "$(pcm s24le 96000 2 5)"
flac_mk snd_flac_24_st48_seek.flac "FLAC 24 bit stereo 48 kHz (flac -5), a seek table (a point a second), comments" \
	-5 -S 1s -- "$(pcm s24le 48000 2 8)"
flac_mk snd_flac_16_mono44.flac "FLAC 16 bit mono 44.1 kHz (flac -0, blocks of 1152), no seek table, comments" -0 -S- -- "$(pcm s16le 44100 1 5)"
flac_mk snd_flac_16_51_48.flac "FLAC 16 bit 5.1 48 kHz (flac -5: channel mask 0x3F), a seek table, comments" -5 -S 1s -- "$(pcm s16le 48000 6 5)"
n=snd_flac_16_st44_id3.flac
if hand $n "FLAC 16 bit stereo 44.1 kHz behind an ID3v2.3 tag (UTF-16, unsynchronised) and with ID3v1 appended (taggers)"; then
	flac --silent --force --no-utf8-convert -5 --tag="TITLE=$(title_of $n)" --tag="ARTIST=TEE Klangwerk" --tag="ALBUM=$ALBUM" --tag="DATE=2026-12-03" \
		--tag="TRACKNUMBER=$k/$TOTAL" -o "$TMP/plain.flac" "$(pcm s16le 44100 2 5)"
	python3 "$TOOLS" id3wrap "$TMP/plain.flac" "$TMP/$n" "$(title_of $n)" "TEE Klangwerk" "$ALBUM" 2026 "$k/$TOTAL"
	done_ $n "FLAC 16 bit stereo 44.1 kHz behind an ID3v2.3 tag (UTF-16, unsynchronised) and with ID3v1 appended (taggers)"
fi
mk snd_flac_24_st96_ff.flac "FLAC 24 bit stereo 96 kHz (ffmpeg's encoder: blocks of 8192 - MP_ADEC_MAX_FRAMES 16384 takes them), comments" -- -i "$(snd 96000 2 5)" -c:a flac -sample_fmt s32
mk snd_flac_mka_st48.mka "Matroska FLAC 16 bit stereo 48 kHz (A_FLAC: fLaC and STREAMINFO as CodecPrivate), Tags" -- -i "$(snd 48000 2 5)" -c:a flac -sample_fmt s16
# Vorbis by libvorbis (tests/demux/media/vorbisenc.c, built here once): venc NAME DESCRIPTION RATE CHANNELS KBPS
# DURATION
venc_bin() {
	if [ ! -x "$TMP/vorbisenc" ]; then
		vflags=$(pkg-config --cflags --libs vorbisenc vorbis ogg 2> /dev/null || echo "-I/opt/homebrew/include -L/opt/homebrew/lib -lvorbisenc -lvorbis -logg")
		# shellcheck disable=SC2086
		cc -std=gnu99 -O2 -Wall -Wextra -Werror "$VENC" $vflags -lm -o "$TMP/vorbisenc"
	fi
}
# libvorbis's decode (vorbisdec.c, built here once): vdec IN.ogg OUT.lvref
vdec() {
	if [ ! -x "$TMP/vorbisdec" ]; then
		vflags=$(pkg-config --cflags --libs vorbisfile vorbis ogg 2> /dev/null || echo "-I/opt/homebrew/include -L/opt/homebrew/lib -lvorbisfile -lvorbis -logg")
		# shellcheck disable=SC2086
		cc -std=gnu99 -O2 -Wall -Wextra -Werror "$VDEC" $vflags -lm -o "$TMP/vorbisdec"
	fi
	"$TMP/vorbisdec" "$1" "$2"
}
venc() {
	n=$1; what=$2
	if hand "$n" "$what"; then
		venc_bin
		case $4 in
		6) $FF -i "$(snd "$3" 6 "$6")" -af "pan=6c|c0=c0|c1=c2|c2=c1|c3=c4|c4=c5|c5=c3" -f f32le "$TMP/venc.f32" ;;   # (Vorbis' order)
		*) $FF -i "$(snd "$3" "$4" "$6")" -f f32le "$TMP/venc.f32" ;;
		esac
		"$TMP/vorbisenc" "$3" "$4" "$5" "$TMP/venc.f32" "$TMP/$n" "TITLE=$(title_of "$n")" "ARTIST=TEE Klangwerk" "ALBUM=$ALBUM" \
			"DATE=2026-12-03" "TRACKNUMBER=$k/$TOTAL" 2> "$TMP/venc.txt" || { cat "$TMP/venc.txt" >&2; exit 1; }
		done_ "$n" "$what"
	fi
}
venc snd_vorbis_ogg_032k_mono44.ogg "Ogg Vorbis ABR 32k mono 44.1 kHz (libvorbis: block sizes 512 / 4096), comments" 44100 1 32 6
venc snd_vorbis_ogg_064k_st44.ogg "Ogg Vorbis ABR 64k stereo 44.1 kHz (libvorbis), comments" 44100 2 64 6
venc snd_vorbis_ogg_128k_st48.ogg "Ogg Vorbis ABR 128k stereo 48 kHz (libvorbis), comments" 48000 2 128 7
venc snd_vorbis_ogg_256k_st44.ogg "Ogg Vorbis ABR 256k stereo 44.1 kHz (libvorbis), comments" 44100 2 256 6
venc snd_vorbis_ogg_320k_st48.ogg "Ogg Vorbis ABR 320k stereo 48 kHz (libvorbis), comments" 48000 2 320 8
venc snd_vorbis_ogg_51_48.ogg "Ogg Vorbis ABR 256k 5.1 48 kHz (libvorbis; Vorbis' channel order: down-mixed), comments" 48000 6 256 5
n=snd_vorbis_webm_128k_st44.webm
if hand $n "WebM Vorbis 128k stereo 44.1 kHz (libvorbis' packets; A_VORBIS: the three headers in Xiph lacing), Tags"; then
	venc_bin
	$FF -i "$(snd 44100 2 6)" -f f32le "$TMP/venc.f32"
	"$TMP/vorbisenc" 44100 2 128 "$TMP/venc.f32" "$TMP/vw.ogg" 2> /dev/null
	ff_tags "$TMP/$n" -i "$TMP/vw.ogg" -c:a copy
	# (no .lvref: its Ogg twin's decode starts at the twin's sample 0, the WebM's first sound 128 samples later - its
	#  first block, which decodes to nothing, has a time of its own; ffmpeg decodes libvorbis's packets as libvorbis)
	done_ $n "WebM Vorbis 128k stereo 44.1 kHz (libvorbis' packets; A_VORBIS: the three headers in Xiph lacing), Tags"
fi

# ---- references ----
for f in "$OUT"/snd_*; do
	case "$f" in *.ref|*.lvref|*.info|*.json|*.intact) continue ;; esac
	b=${f%.*}
	[ -s "$b.ref" ] && [ -s "$b.info" ] && continue
	src=$f
	case "$f" in
	*_blocks_*) src="$OUT/snd_aac_adts_128k_st44.aac" ;;   # (that file's frames regrouped: its sound)
	*_lost_*|*_chain_*) continue ;;                          # (not decoded whole by the tests: see test_adec.c)
	*_modes*)
		# the Vorbis stream with its modes set by hand: ffmpeg's decoder refuses many of its packets ("Insufficient
		# output buffer") - no reference; libvorbis decodes it as the specification says: .lvref and .info only
		[ -s "$b.lvref" ] && [ -s "$b.info" ] && continue
		vdec "$f" "$b.lvref"
		info=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate,channels,channel_layout -of default=nw=1 "$f" | tr '\n' ' ')
		echo "$info format=f32" > "$b.info"
		continue ;;
	esac
	c=$(ffprobe -v error -select_streams a:0 -show_entries stream=codec_name -of csv=p=0 "$src")
	case "$c" in
	opus) $FF -c:a libopus -i "$src" -map 0:a:0 -f s16le "$b.ref"; fmt=s16 ;;
	aac) $FF -c:a aac -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32 ;;
	pcm_*) $FF -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32 ;;
	mp3) $FF -c:a mp3float -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32 ;;
	mp2) $FF -c:a mp2float -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32 ;;
	flac) $FF -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32 ;;
	vorbis)
		$FF -i "$src" -map 0:a:0 -f f32le "$b.ref"; fmt=f32
		case "$src" in *.ogg) vdec "$src" "$b.lvref" ;; esac ;;
	*) continue ;;
	esac
	info=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate,channels,channel_layout -of default=nw=1 "$src" | tr '\n' ' ')
	echo "$info format=$fmt" > "$b.info"
done

# check: every file there and read by ffprobe without an error, with a sound stream
bad=0
while IFS="$(printf '\t')" read -r name size what; do
	if ! ffprobe -v error -show_entries stream=codec_type -of csv=p=0 "$OUT/$name" > "$TMP/streams" 2> "$TMP/err" ||
	   ! grep -q audio "$TMP/streams"; then
		echo "mkaudio: $name: ffprobe: $(head -c 300 "$TMP/err")" >&2
		bad=1
	fi
done < "$TMP/list.tsv"
[ "$(wc -l < "$TMP/list.tsv" | tr -d ' ')" = $N ] || { echo "mkaudio: $(wc -l < "$TMP/list.tsv" | tr -d ' ') files listed, not $N" >&2; bad=1; }
[ "$k" = $N ] || { echo "mkaudio: $k track numbers, not $N" >&2; bad=1; }
[ $bad = 0 ] || exit 1
mv "$TMP/list.tsv" "$OUT/mkaudio.tsv"
echo "$STAMP" > "$OUT/.mkaudio.stamp"
echo "sound files in $OUT:"
awk -F '\t' '{ printf "  %-32s %8.1f KB  %s\n", $1, $2 / 1024, $3 }' "$OUT/mkaudio.tsv"
echo "AUDIO MEDIA OK"
