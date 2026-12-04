/* test_mixer.c - G4: the mixer (src/audio/mixer.c) on a simulated device:
     silence when nothing plays (exact zeros);
     every UI sound alone at volume 1 bit-exact (each output float == its 16-bit sample / 32768) and then zeros;
     eight sounds at once (volume 0.1, so that the limiter stays out): the sum within float rounding, 8 voices;
     a ninth steals the oldest voice: it fades out over that block, the other eight go on exactly;
     volumes: a change ramps linearly over one block, then holds (UI and stream); volume 0 is exact silence;
     never clipping: eight sounds at volume 1 on a full-scale stream - every sample within the ceiling (0.97), the
       limiter's gain recovers afterwards and a sound is bit-exact again; NaN / infinity from a stream become 0;
     64 commands at most a block: more are counted lost, nothing breaks.
   Negative controls: one sample off by one LSB must fail the bit-exact check; a block with a sample at 1.0 must fail
   the ceiling check. Built with the synthetic sounds (test_sounds.c) and, with -DREAL_ASSETS, on leaf 1.1's
   generated sounds. Last line "MIXER SIM OK" / "MIXER ASSETS OK" only when all holds. */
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
#include "plat_stub.h"
#include "test_sounds.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define B        MP_MIX_BLOCK
#define CEILING  0.97f

static int failures;
static int64_t t_play = 1000000;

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

/* n blocks through the mixer into out (n x B stereo frames) */
static void play(float *out, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		stub_dev_play(out + (size_t)i * 2 * B, B, t_play);
		t_play += B * 1000000 / MP_AUDIO_RATE;
	}
}

static int blocks_for(int frames)
{
	return (frames + B - 1) / B + 1;
}

/* the first index where out differs from the sound (as float / 32768), or -1; checks zeros after it too */
static long bit_exact(const float *out, long nout, const mp_sound_data *d)
{
	long i;

	for (i = 0; i < nout; i++) {
		const float want = i < 2L * d->frames ? (float)d->pcm[i] / 32768.0f : 0.0f;

		if (out[i] != want)
			return i;
	}
	return -1;
}

/* the largest |sample| of a buffer, and whether any is not finite */
static float peak_of(const float *x, long n, int *bad)
{
	float p = 0;
	long i;

	*bad = 0;
	for (i = 0; i < n; i++) {
		if (!(x[i] > -1e30f && x[i] < 1e30f))
			*bad = 1;
		else if (fabsf(x[i]) > p)
			p = fabsf(x[i]);
	}
	return p;
}

int main(void)
{
	const char *tag =
#ifdef REAL_ASSETS
		"MIXER ASSETS";
#else
		"MIXER SIM";
#endif
	static float out[2 * B * 1200];
	mp_mixer_stats ms;
	int id, i, bad;
	long at;

	stub_log_quiet = 1;
	test_sounds_make();
	if (mp_audio_init() != 0) {
		printf("%s FAILED: mp_audio_init\n", tag);
		return 1;
	}
	printf("%s: the mixer on a simulated device (%d-frame blocks)\n", tag, B);
	for (id = 0; id < MP_SND_COUNT; id++) {
		int16_t pk = 0;
		long k;

		for (k = 0; k < 2L * mp_sounds[id].frames; k++)
			if (abs(mp_sounds[id].pcm[k]) > pk)
				pk = (int16_t)abs(mp_sounds[id].pcm[k]);
		printf("  sound %d %-8s %6d frames (%5.0f ms), peak %.2f dBFS\n", id, mp_sounds[id].name, mp_sounds[id].frames,
		       mp_sounds[id].frames / 48.0, 20 * log10(pk / 32768.0 + 1e-12));
	}

	/* silence */
	play(out, 4);
	for (i = 0, bad = 0; i < 4 * 2 * B; i++)
		bad |= out[i] != 0.0f;
	check(!bad, "nothing playing: exact zeros");

	/* each sound alone, volume 1: bit-exact */
	for (id = 0; id < MP_SND_COUNT; id++) {
		const int n = blocks_for(mp_sounds[id].frames);

		mp_sound_play(id);
		play(out, n);
		at = bit_exact(out, (long)n * 2 * B, &mp_sounds[id]);
		check(at < 0, "%-8s alone at volume 1: %d frames bit-exact, then zeros%s", mp_sounds[id].name,
		      mp_sounds[id].frames, at < 0 ? "" : " - NOT");
		if (at >= 0)
			printf("         (first difference at sample %ld: %.9g, want %.9g)\n", at, out[at],
			       at < 2L * mp_sounds[id].frames ? mp_sounds[id].pcm[at] / 32768.0 : 0.0);
	}

	/* eight at once at volume 0.1 (no limiting): the sum within float rounding; then a ninth */
	{
		static const int ids[8] = { MP_SND_STARTUP, MP_SND_PLAY, MP_SND_ERROR, MP_SND_SELECT, MP_SND_BACK, MP_SND_TOGGLE,
		                            MP_SND_MOVE, MP_SND_PLAY };
		const float k = 0.1f / 32768.0f;
		double worst = 0, worst9 = 0;
		int active, j, v;
		int64_t stolen0;

		mp_sound_volume(0.1f);
		play(out, 1);                        /* (the ramp from 1 to 0.1, with nothing playing) */
		for (i = 0; i < 8; i++)
			mp_sound_play(ids[i]);
		play(out, 1);                        /* block 0: all eight from their first frame */
		mp_mixer_stats_get(&ms);
		active = ms.voices_active;
		stolen0 = ms.sounds_stolen;
		for (i = 0; i < B; i++) {
			double l = 0, r = 0;

			for (v = 0; v < 8; v++) {
				l += k * (float)mp_sounds[ids[v]].pcm[2 * i];
				r += k * (float)mp_sounds[ids[v]].pcm[2 * i + 1];
			}
			if (fabs(out[2 * i] - l) > worst)
				worst = fabs(out[2 * i] - l);
			if (fabs(out[2 * i + 1] - r) > worst)
				worst = fabs(out[2 * i + 1] - r);
		}
		check(active == 8 && worst < 1e-6, "eight sounds at once (volume 0.1): %d voices, largest difference to their "
		      "sum %.2e", active, worst);

		/* a ninth: the oldest (the startup chord) fades out over the next block; the seven others and the new one go on */
		mp_sound_play(MP_SND_MOVE);
		play(out, 7);                        /* blocks 1 .. 7; the new sound from out[0] */
		mp_mixer_stats_get(&ms);
		for (j = B; j < 7 * B; j++) {        /* blocks 2 .. 7 */
			double l = 0;

			for (v = 1; v < 8; v++)
				l += k * (float)mp_sounds[ids[v]].pcm[2 * (B + j)];
			l += k * (float)mp_sounds[MP_SND_MOVE].pcm[2 * j];
			if (fabs(out[2 * j] - l) > worst9)
				worst9 = fabs(out[2 * j] - l);
		}
		check(ms.sounds_stolen == stolen0 + 1 && worst9 < 1e-6,
		      "a ninth sound takes the oldest voice (stolen %lld): after its fade-out block the rest goes on, "
		      "largest difference %.2e", (long long)(ms.sounds_stolen - stolen0), worst9);
		play(out, 600);                      /* (everything ends) */
	}

	/* volumes: a change ramps over one block, then holds */
	{
		const mp_sound_data *d = &mp_sounds[MP_SND_STARTUP];
		double worst_ramp = 0, worst_hold = 0;
		int k;

		mp_sound_volume(1.0f);
		play(out, 1);
		mp_sound_play(MP_SND_STARTUP);
		play(out, 2);                        /* frames 0 .. 2B at volume 1 */
		mp_sound_volume(0.5f);
		play(out, 3);                        /* block 0: ramp 1 -> 0.5, blocks 1, 2: 0.5 */
		for (k = 0; k < 3 * B; k++) {
			const long f = 2L * B + k;
			const double g = k < B ? 1.0 + (0.5 - 1.0) * k / B : 0.5;
			const double want = g * d->pcm[2 * f] / 32768.0, e = fabs(out[2 * k] - want);

			if (k < B) {
				if (e > worst_ramp)
					worst_ramp = e;
			} else if (e > worst_hold)
				worst_hold = e;
		}
		mp_sound_volume(0.0f);
		play(out, 3);                        /* block 0: 0.5 -> 0; blocks 1, 2: silence */
		for (k = 2 * B, bad = 0; k < 6 * B; k++)
			bad |= out[k] != 0.0f;
		check(worst_ramp < 1e-6 && worst_hold < 1e-7 && !bad, "UI volume 1 -> 0.5: linear over one block (largest "
		      "difference %.1e), then 0.5 (%.1e); volume 0: exact silence after its block", worst_ramp, worst_hold);
		mp_sound_volume(1.0f);
		play(out, 500);
	}

	/* the stream's volume, and the limiter on everything at full scale */
	{
		mp_astream *s = mp_astream_open(48000, 2);
		static float pcm[2 * 48000];
		float pk;
		int k, w;
		double worst = 0;

		for (k = 0; k < 48000; k++) {
			pcm[2 * k] = (float)(0.6 * sin(2 * M_PI * 440.0 * k / 48000));
			pcm[2 * k + 1] = (float)(0.6 * sin(2 * M_PI * 660.0 * k / 48000));
		}
		w = mp_astream_write(s, pcm, 48000, 0);
		play(out, 2);                        /* (the stream fades in over its first block) */
		mp_stream_volume(0.25f);
		play(out, 3);
		for (k = 2 * B; k < 3 * B; k++) {   /* frames 4B .. 5B of the stream at 0.25 */
			const double want = 0.25 * pcm[2 * (2 * B + k)], e = fabs(out[2 * k] - want);
			if (e > worst)
				worst = e;
		}
		check(s && w == 48000 && worst < 1e-7, "stream at volume 0.25 after its ramp: largest difference %.1e", worst);
		mp_stream_volume(1.0f);

		/* full scale: the stream at 0.99 and eight sounds at volume 1 */
		for (k = 0; k < 48000; k++) {
			pcm[2 * k] = (float)(0.99 * (sin(2 * M_PI * 110.0 * k / 48000) > 0 ? 1 : -1));
			pcm[2 * k + 1] = (float)(0.99 * sin(2 * M_PI * 220.0 * k / 48000));
		}
		mp_astream_flush(s);
		mp_astream_write(s, pcm, 48000, 0);
		mp_astream_write(s, pcm, 48000, 1000000);
		for (k = 0; k < 8; k++)
			mp_sound_play(k % MP_SND_COUNT);
		play(out, 300);
		pk = peak_of(out, 300L * 2 * B, &bad);
		mp_mixer_stats_get(&ms);
		check(pk <= CEILING + 1e-6f && !bad && ms.limited_blocks > 0 && ms.min_gain < 0.6f,
		      "full scale: a 0.99 stream and eight sounds at volume 1 - peak %.4f (ceiling %.2f), %lld blocks limited, "
		      "lowest gain %.3f, nothing beyond", pk, CEILING, (long long)ms.limited_blocks, ms.min_gain);

		/* NaN and infinity from the stream: silence there, not noise or a stuck speaker */
		mp_astream_flush(s);
		for (k = 0; k < 1000; k++) {
			pcm[2 * k] = k % 3 ? NAN : INFINITY;
			pcm[2 * k + 1] = -INFINITY;
		}
		mp_astream_write(s, pcm, 1000, 5000000);
		play(out, 6);
		pk = peak_of(out, 6L * 2 * B, &bad);
		check(!bad && pk <= CEILING, "NaN / infinity from the stream: output finite (peak %.3f)", pk);
		mp_astream_close(s);
	}

	/* after the limiting: the gain recovers and a sound is bit-exact again */
	{
		const mp_sound_data *d = &mp_sounds[MP_SND_SELECT];
		const int n = blocks_for(d->frames);

		play(out, 400);                      /* (2 s of silence: the gain back at 1) */
		mp_sound_play(MP_SND_SELECT);
		play(out, n);
		at = bit_exact(out, (long)n * 2 * B, d);
		check(at < 0, "after the limiting: select bit-exact again");
		if (at >= 0)
			printf("         (first difference at sample %ld: %.9g, want %.9g)\n", at, out[at],
			       at < 2L * d->frames ? d->pcm[at] / 32768.0 : 0.0);
		/* negative control: one LSB off in one sample must fail */
		out[2 * 1000] += 1.0f / 32768.0f;
		check(bit_exact(out, (long)n * 2 * B, d) == 2000, "negative control: one sample one LSB off is found (at 2000)");
		/* negative control: the ceiling check on a block with a sample at 1.0 */
		out[77] = 1.0f;
		{
			const float pk = peak_of(out, (long)n * 2 * B, &bad);

			check(pk > CEILING + 1e-6f, "negative control: a sample at 1.0 fails the ceiling check (peak %.3f)", pk);
		}
	}

	/* too many commands in one block */
	{
		int64_t lost0;
		float pk0;

		mp_mixer_stats_get(&ms);
		lost0 = ms.commands_lost;
		for (i = 0; i < 100; i++)
			mp_sound_play(MP_SND_MOVE);
		play(out, 1);
		mp_mixer_stats_get(&ms);
		pk0 = peak_of(out, 2L * B, &bad);
		check(ms.commands_lost - lost0 == 100 - 64 && ms.voices_active == 8 && pk0 <= CEILING + 1e-6f && !bad,
		      "100 sounds asked within one block: %lld lost (64 commands a block), %d voices, peak %.3f",
		      (long long)(ms.commands_lost - lost0), ms.voices_active, pk0);
		play(out, 20);
	}
	mp_audio_shutdown();
	mp_sound_play(MP_SND_MOVE);              /* (after shutdown: ignored) */
	if (failures) {
		printf("%s FAILED (%d checks)\n", tag, failures);
		return 1;
	}
	printf("%s OK\n", tag);
	return 0;
}
