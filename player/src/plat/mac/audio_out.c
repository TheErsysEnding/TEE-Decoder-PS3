/* audio_out.c (Mac) - TEE Media Player PS3, the simulator's sound device (mp_audio.h): nothing reaches a speaker; a
   thread "plays" 48 kHz stereo on mp_time_us()'s clock. Block n (256 frames) plays at t0 + n x 256 / 48000 s; the
   thread fills it once mp_time_us() + the latency (LEAD blocks) reaches that time, so the consumption follows
   whatever clock mp_time_us runs on - real time with MP_SIM_REALTIME=1, else the simulator's virtual clock (which
   advances in mp_r_end and mp_sleep_us; this thread waits on the real clock with nanosleep and never calls
   mp_sleep_us, so it does not move the virtual clock itself). When the clock jumps, the blocks due are filled one
   after the other.
   MP_SIM_WAV=path: every block filled is written to that WAV file (IEEE float, 2 channels, 48 kHz), its header
   completed at mp_audio_device_close - what the console would have played, for tests. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../core/mp_audio.h"
#include "../../core/mp_plat.h"
#include "../../audio/audio_int.h"

#define BLOCK     256
#define LEAD      2                      /* blocks filled ahead of the one playing */
#define POLL_NS   1000000L               /* how often the thread looks at the clock: 1 ms */

static struct {
	int open;
	volatile int quit;
	pthread_t th;
	mp_audio_fill_fn fill;
	void *user;
	int64_t t0;                          /* when block 0 plays */
	int64_t blocks;
	FILE *wav;
	int64_t wav_frames;
	float buf[2 * BLOCK];
} D;

static int64_t block_time(int64_t n)
{
	return D.t0 + n * BLOCK * 1000000 / MP_AUDIO_RATE;
}

static void put_le32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

/* the header of an IEEE float WAV with `frames` stereo frames: RIFF, fmt (18 bytes, format 3), fact, data */
static void wav_header(unsigned char h[58], int64_t frames)
{
	const uint32_t data = (uint32_t)(frames * 8);

	memcpy(h, "RIFF", 4);
	put_le32(h + 4, 50 + data);
	memcpy(h + 8, "WAVEfmt ", 8);
	put_le32(h + 16, 18);
	h[20] = 3; h[21] = 0;                /* WAVE_FORMAT_IEEE_FLOAT */
	h[22] = 2; h[23] = 0;                /* channels */
	put_le32(h + 24, MP_AUDIO_RATE);
	put_le32(h + 28, MP_AUDIO_RATE * 8);
	h[32] = 8; h[33] = 0;                /* block align */
	h[34] = 32; h[35] = 0;               /* bits */
	h[36] = 0; h[37] = 0;                /* cbSize */
	memcpy(h + 38, "fact", 4);
	put_le32(h + 42, 4);
	put_le32(h + 46, (uint32_t)frames);
	memcpy(h + 50, "data", 4);
	put_le32(h + 54, data);
}

static void wav_write(const float *x, int frames)
{
	unsigned char b[2 * BLOCK * 4];
	int i;

	for (i = 0; i < 2 * frames; i++) {  /* little-endian whatever the host */
		uint32_t v;

		memcpy(&v, &x[i], 4);
		put_le32(b + 4 * i, v);
	}
	if (fwrite(b, 4, (size_t)(2 * frames), D.wav) == (size_t)(2 * frames))
		D.wav_frames += frames;
}

static void *device_thread(void *arg)
{
	(void)arg;
	while (!D.quit) {
		const int64_t t = block_time(D.blocks);

		if (t <= mp_time_us() + LEAD * (int64_t)BLOCK * 1000000 / MP_AUDIO_RATE) {
			D.fill(D.buf, BLOCK, t, D.user);
			if (D.wav)
				wav_write(D.buf, BLOCK);
			D.blocks++;
		} else {
			struct timespec ts = { 0, POLL_NS };

			nanosleep(&ts, NULL);
		}
	}
	return NULL;
}

int mp_audio_device_open(mp_audio_fill_fn fill, void *user)
{
	const char *wav = getenv("MP_SIM_WAV");

	if (D.open || !fill)
		return -1;
	memset(&D, 0, sizeof(D));
	D.fill = fill;
	D.user = user;
	if (wav && *wav) {
		unsigned char h[58];

		D.wav = fopen(wav, "wb");
		if (!D.wav)
			mp_log("audio: MP_SIM_WAV: cannot write %s", wav);
		else {
			static char wavbuf[1 << 16];     /* (stdio's own buffer would be allocated in the audio thread) */

			setvbuf(D.wav, wavbuf, _IOFBF, sizeof(wavbuf));
			wav_header(h, 0);
			fwrite(h, 1, sizeof(h), D.wav);
		}
	}
	D.t0 = mp_time_us() + LEAD * (int64_t)BLOCK * 1000000 / MP_AUDIO_RATE;
	if (pthread_create(&D.th, NULL, device_thread, NULL) != 0) {
		if (D.wav)
			fclose(D.wav);
		memset(&D, 0, sizeof(D));
		return -1;
	}
	D.open = 1;
	mp_log("audio: simulated device, 48 kHz stereo on the app's clock%s%s", D.wav ? ", writing " : "",
	       D.wav ? wav : "");
	return 0;
}

void mp_audio_device_close(void)
{
	if (!D.open)
		return;
	D.quit = 1;
	pthread_join(D.th, NULL);
	if (D.wav) {
		unsigned char h[58];

		wav_header(h, D.wav_frames);
		if (fseek(D.wav, 0, SEEK_SET) == 0)
			fwrite(h, 1, sizeof(h), D.wav);
		fclose(D.wav);
	}
	D.open = 0;
}

int mp_audio_device_latency_us(void)
{
	return LEAD * BLOCK * 1000000 / MP_AUDIO_RATE;
}

void mp_audio_device_stats(mp_audio_dev_stats *st)
{
	if (!st)
		return;
	memset(st, 0, sizeof(*st));
	st->blocks = D.blocks;
	st->lead_blocks = LEAD;
	st->block_frames = BLOCK;
}
