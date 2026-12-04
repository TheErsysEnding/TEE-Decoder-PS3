/* ppu_play.h - leaf 2.5 G7: the sound files the RPCS3 test program (ps3/main.c) reads with the demuxer on the PPU and
   plays through mp_adec into the audio port - the most demanding of each codec in mkaudio.sh's set: MP3 at 320 kbit/s,
   FLAC 24 bit at 96 kHz (resampled to 48 kHz by the stream), Vorbis at 320 kbit/s. rpcs3_audio.sh copies them from
   mkaudio.sh's folder to /dev_hdd0/teempaudio_in; ppu_compare.c compares the PPU's decode (<name>.f32) with the
   Mac's of the same file. */
#ifndef PPU_PLAY_H
#define PPU_PLAY_H
static const struct {
	const char *file;                    /* in mkaudio.sh's folder (MEDIA/audio) */
	const char *name;                    /* the PPU's output <name>.f32 and its PLAY log line */
	int exact;                           /* 1: the PPU's samples must equal the Mac's (FLAC: integers to float) */
} ppu_play[] = {
	{ "snd_mp3_320k_st44.mp3", "play_mp3", 0 },
	{ "snd_flac_24_st96.flac", "play_flac", 1 },
	{ "snd_vorbis_ogg_320k_st48.ogg", "play_vorbis", 0 },
};
#define PPU_PLAY_N ((int)(sizeof(ppu_play) / sizeof(ppu_play[0])))
#endif
