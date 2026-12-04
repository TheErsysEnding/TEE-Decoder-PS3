/* The sound test: can the PPU decode YouTube's audio (AAC-LC 128k 44.1 kHz like itag 140 with FAAD2, Opus 160k 48 kHz
   like itag 251 with libopus) on its own, with one or two threads, so all 6 SPEs are free for the picture? Runs before
   the VP9 test; the files karts_aac128.aac / karts_opus160.opk and their .aref come with the streams. */
#ifndef AUDIO_TEST_H
#define AUDIO_TEST_H

typedef struct {
	void (*start)(void);                /* all 6 SPEs stream memory until stop() */
	void (*stop)(void);
} audio_spu_load;

/* returns the number of files that differ from the Mac or failed, -1 if no file was there */
int audio_test(const char *dir, int first_line, const audio_spu_load *load, double timebase_mhz);

/* (3.58) the sound beside the picture decoder: while the VP9 pipeline runs, two threads decode the two files frame
   by frame at a player's pace - every frame when its time has come (23.2 ms of AAC, 20 ms of Opus a frame) - and the
   files over again until audio_bg_stop. Per decoder: its own time, and how long after its time a frame was done (the
   thread waited for the PPU, or the frame took long) - a player's buffer has to be longer than that */
typedef struct {
	int frames, loops, error;
	double audio_s, ms_total, ms_max;       /* seconds of audio decoded; the decoder's time for them, its slowest frame */
	double late_max, late_sum;              /* ms from a frame's time to its samples */
	int late2, late5, late20, late100;      /* frames done more than 2 / 5 / 20 / 100 ms after their time */
} audio_bg_stats;

/* starts both decoders (thread priority prio; the app's other threads have 1000, a smaller number goes first);
   returns 0, -1 without the files in dir */
int audio_bg_start(const char *dir, int prio, double timebase_mhz);
void audio_bg_stop(audio_bg_stats st[2]);  /* [0] AAC, [1] Opus */

#endif
