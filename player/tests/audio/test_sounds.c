/* test_sounds.c - synthetic UI sounds with mp_assets.h's structure, for the sound tests until (and besides) leaf
   1.1's player/assets/gen/mp_sounds.c: each within its length, peak -1.4 dBFS, starting and ending at zero, the two
   channels a little different (so that a swapped channel shows). Made by test_sounds_make() before mp_audio_init.
   Compiled with -DTEST_SOUNDS_ONLY_HELPERS it gives only the generator (for a test that links the real assets). */
#include <math.h>
#include <string.h>
/* (mp_assets.h has a slash-star inside its first comment: -Wcomment, an error with -Werror - reported to the driver) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "../../src/core/mp_assets.h"
#pragma GCC diagnostic pop
#include "test_sounds.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R 48000
static int16_t s_move[2 * 2400], s_select[2 * 8640], s_back[2 * 8640], s_error[2 * 13440], s_play[2 * 18240],
               s_toggle[2 * 3360], s_startup[2 * 115200];

#ifndef TEST_SOUNDS_ONLY_HELPERS
const mp_sound_data mp_sounds[MP_SND_COUNT] = {
	{ "move", 2400, s_move },
	{ "select", 8640, s_select },
	{ "back", 8640, s_back },
	{ "error", 13440, s_error },
	{ "play", 18240, s_play },
	{ "toggle", 3360, s_toggle },
	{ "startup", 115200, s_startup },
};
#endif

/* attack 3 ms (sin^2), then an exponential decay with time constant tau, then a 5 ms fade to exactly 0 */
static double env(int i, int n, double tau)
{
	const double t = (double)i / R, a = 0.003, f = 0.005, len = (double)n / R;
	double e = exp(-t / tau);

	if (t < a)
		e *= sin(M_PI / 2 * t / a) * sin(M_PI / 2 * t / a);
	if (t > len - f)
		e *= (len - t) / f;
	return e;
}

typedef double (*wave_fn)(int i, int ch);

static double w_move(int i, int ch) { return sin(2 * M_PI * 2000.0 * i / R + ch * 0.3); }
static double w_select(int i, int ch)
{
	const double f = i < 3840 ? 659.26 : 987.77;
	return 0.8 * sin(2 * M_PI * f * i / R + ch * 0.2) + 0.2 * sin(4 * M_PI * f * i / R);
}
static double w_back(int i, int ch)
{
	const double f = i < 3840 ? 987.77 : 659.26;
	return 0.8 * sin(2 * M_PI * f * i / R - ch * 0.2) + 0.2 * sin(4 * M_PI * f * i / R);
}
static double w_error(int i, int ch)
{
	const double gate = (i % 6720) < 4800 ? 1.0 : 0.0;
	return gate * (0.6 * sin(2 * M_PI * 220.0 * i / R) + 0.4 * sin(2 * M_PI * 233.08 * i / R + ch));
}
static double w_play(int i, int ch)
{
	const double t = (double)i / R, f0 = 400.0, k = 2000.0;   /* 400 Hz rising 2000 Hz/s */
	return sin(2 * M_PI * (f0 * t + 0.5 * k * t * t) + ch * 0.1);
}
static double w_toggle(int i, int ch) { return 0.6 * sin(2 * M_PI * 3000.0 * i / R) + 0.4 * sin(2 * M_PI * 1500.0 * i / R + ch); }
static double w_startup(int i, int ch)
{
	const double t = (double)i / R;
	return (sin(2 * M_PI * 261.63 * t) + 0.8 * sin(2 * M_PI * 329.63 * t + ch * 0.5) + 0.7 * sin(2 * M_PI * 392.0 * t)) / 2.5;
}

static void make(int16_t *dst, int n, wave_fn w, double tau)
{
	double peak = 0.0, k;
	int i, c;

	for (i = 0; i < n; i++)
		for (c = 0; c < 2; c++) {
			const double v = fabs(w(i, c) * env(i, n, tau));
			if (v > peak)
				peak = v;
		}
	k = peak > 0 ? 0.85 * 32767.0 / peak : 0.0;
	for (i = 0; i < n; i++)
		for (c = 0; c < 2; c++)
			dst[2 * i + c] = (int16_t)lrint(w(i, c) * env(i, n, tau) * k);
	dst[0] = dst[1] = 0;                 /* (exactly zero at both ends) */
	dst[2 * n - 2] = dst[2 * n - 1] = 0;
}

void test_sounds_make(void)
{
	make(s_move, 2400, w_move, 0.012);
	make(s_select, 8640, w_select, 0.08);
	make(s_back, 8640, w_back, 0.08);
	make(s_error, 13440, w_error, 0.2);
	make(s_play, 18240, w_play, 0.2);
	make(s_toggle, 3360, w_toggle, 0.01);
	make(s_startup, 115200, w_startup, 0.8);
}
