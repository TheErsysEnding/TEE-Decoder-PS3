/* test_macdev.c - the Mac's sound device (src/plat/mac/audio_out.c) with the mixer, on the real clock (the stand-in's
   mp_time_us), capturing into a WAV file (MP_SIM_WAV): a 44.1 kHz stream for 0.4 s, then a UI sound alone.
     the WAV: a valid IEEE-float stereo 48 kHz file whose frames are the blocks filled (256 each);
     consumption in real time: the frames written match the time that passed (within the device's lead and 30 ms);
     the stream's clock runs at the rate of mp_time_us (1.000 within 1 %, from two readings 250 ms apart);
     the UI sound is in the file bit-exact (each float == its 16-bit sample / 32768).
   Usage: test_macdev <wav path>. Last line "MACDEV OK" only when all holds. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/audio/audio_int.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "../../src/core/mp_assets.h"
#pragma GCC diagnostic pop
#include "../../src/core/mp_plat.h"
#include "plat_stub.h"
#include "test_sounds.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int failures;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("%s ", ok ? "  ok  " : "  FAIL");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
	if (!ok)
		failures++;
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(int argc, char **argv)
{
	static float pcm[2 * 44100];
	const mp_sound_data *snd;
	mp_astream *s;
	mp_audio_dev_stats ds;
	int64_t t0, t1, c0, c1, n0, n1, elapsed;
	uint8_t *w;
	FILE *f;
	long size, frames, i, start = -1;
	int k, taken;
	double slope;

	if (argc != 2) {
		fprintf(stderr, "usage: test_macdev <wav path>\n");
		return 2;
	}
	stub_log_quiet = 1;
	setenv("MP_SIM_WAV", argv[1], 1);
	test_sounds_make();
	snd = &mp_sounds[MP_SND_SELECT];
	t0 = mp_time_us();
	if (mp_audio_init() != 0) {
		printf("MACDEV FAILED: mp_audio_init\n");
		return 1;
	}
	s = mp_astream_open(44100, 2);
	for (k = 0; k < 44100; k++) {
		pcm[2 * k] = (float)(0.3 * sin(2 * M_PI * 1000.0 * k / 44100));
		pcm[2 * k + 1] = pcm[2 * k];
	}
	taken = mp_astream_write(s, pcm, 17640, 0);  /* 0.4 s */
	mp_sleep_us(100000);
	n0 = mp_time_us();
	c0 = mp_astream_clock_us(s, n0);
	mp_sleep_us(250000);
	n1 = mp_time_us();
	c1 = mp_astream_clock_us(s, n1);
	slope = c0 >= 0 && c1 >= 0 ? (double)(c1 - c0) / (double)(n1 - n0) : 0;
	check(s && taken == 17640 && slope > 0.99 && slope < 1.01, "the stream's clock: %lld -> %lld us over %lld us of "
	      "mp_time_us: rate %.4f", (long long)c0, (long long)c1, (long long)(n1 - n0), slope);
	mp_sleep_us(300000);                 /* (the stream has ended: the sound alone) */
	mp_sound_play(MP_SND_SELECT);
	mp_sleep_us(400000);
	mp_astream_close(s);
	mp_audio_shutdown();
	t1 = mp_time_us();
	mp_audio_device_stats(&ds);

	w = NULL;
	f = fopen(argv[1], "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		size = ftell(f);
		fseek(f, 0, SEEK_SET);
		w = malloc((size_t)size);
		if (fread(w, 1, (size_t)size, f) != (size_t)size) {
			free(w);
			w = NULL;
		}
		fclose(f);
	}
	if (!w || size < 58 || memcmp(w, "RIFF", 4) || memcmp(w + 8, "WAVEfmt ", 8) || w[20] != 3 || w[22] != 2 ||
	    le32(w + 24) != 48000 || w[34] != 32 || memcmp(w + 50, "data", 4) || le32(w + 54) != (uint32_t)(size - 58) ||
	    le32(w + 4) != (uint32_t)(size - 8)) {
		check(0, "the WAV file %s: not a complete IEEE-float stereo 48 kHz file", argv[1]);
		printf("MACDEV FAILED (%d checks)\n", failures);
		return 1;
	}
	frames = (long)(le32(w + 54) / 8);
	elapsed = t1 - t0;
	check(frames == ds.blocks * ds.block_frames && labs(frames - (long)(elapsed * 48 / 1000)) <=
	      (ds.lead_blocks + 2) * ds.block_frames + 1440,
	      "WAV: IEEE float, 2 channels, 48 kHz, %ld frames = %lld blocks of %d; %lld us passed = %lld frames at 48 kHz "
	      "(the device %d blocks ahead)", frames, (long long)ds.blocks, ds.block_frames, (long long)elapsed,
	      (long long)(elapsed * 48 / 1000), ds.lead_blocks);
	/* the UI sound: where its first non-zero sample is (after the stream's end), then every frame */
	{
		const float *x = (const float *)(w + 58);   /* (little-endian floats: the Mac's own order) */
		long first_nz = 0;

		while (first_nz < 2L * snd->frames && snd->pcm[first_nz] == 0)
			first_nz++;
		for (i = (long)(0.65 * 48000) * 2; i + 2L * snd->frames <= frames * 2; i += 2)
			if (x[i + first_nz] == snd->pcm[first_nz] / 32768.0f && x[i + first_nz + 2] == snd->pcm[first_nz + 2] / 32768.0f) {
				start = i;
				break;
			}
		if (start >= 0)
			for (i = 0; i < 2L * snd->frames; i++)
				if (x[start + i] != snd->pcm[i] / 32768.0f) {
					start = -2 - i;
					break;
				}
		check(start >= 0, "the select sound in the WAV at frame %ld: %d frames bit-exact", start / 2, snd->frames);
	}
	free(w);
	if (failures) {
		printf("MACDEV FAILED (%d checks)\n", failures);
		return 1;
	}
	printf("MACDEV OK\n");
	return 0;
}
