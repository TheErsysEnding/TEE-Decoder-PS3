/* test_resample.c - G2: the resampler (src/audio/resample.c), 44.1 / 32 / 22.05 / 96 kHz -> 48 kHz (and 8, 11.025,
   16, 37.8, 88.2 kHz and 44.056 kHz, a rate that needs the interpolated table), fed in chunks of random length:
     tones in the pass band (997 Hz, half and 0.95 of the pass band's edge): THD+N <= -90 dB (everything but the
       tone, by a least-squares fit of the tone), gain within 0.001 dB (a flat pass band), images (upsampling: the
       input's spectrum mirrored at multiples of its rate, folded into 0 - 24 kHz) <= -90 dB re the tone, the tone's
       phase giving the delay the resampler states (taps / 2 input frames) within 1 us;
     96 / 88.2 kHz: tones above 24 kHz (which would alias) <= -90 dB re their own level at the output;
     a linear sweep 50 Hz -> 0.85 x the lower Nyquist frequency: the output against the sweep evaluated at the output
       instants minus the delay, SNR >= 90 dB (pass band, phase and delay together);
     an impulse: its peak where the delay says (within 0.1 output frame);
     streaming: random chunks give the same bits as one call; mp_rs_in_for / mp_rs_out_for exact.
   Negative controls: a delay stated one input frame wrong, an image of -70 dB and noise of -80 dB added to an output,
   and a plain linear interpolator must each fail. Last line "RESAMPLE OK" only when all holds. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/audio/audio_int.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define OUT 48000.0
#define THDN_DB   (-90.0)
#define GAIN_DB   0.001
#define IMAGE_DB  (-90.0)
#define DELAY_US  1.0
#define SWEEP_DB  90.0

static int failures;
static uint32_t rng = 7;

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

static int rnd(int n)
{
	rng = rng * 1103515245u + 12345u;
	return 1 + (int)((rng >> 8) % (uint32_t)n);
}

/* the input through a new resampler in random chunks; output stereo interleaved */
static float *resample(int rate, int ch, const float *in, long n, long *nout, int one_call)
{
	mp_rs *r = mp_rs_new(rate, ch);
	long cap, pos = 0, no = 0;
	float *out;

	if (!r)
		return NULL;
	cap = mp_rs_out_for(r, (int)n) + 16;
	out = malloc((size_t)cap * 2 * sizeof(float));
	while (pos < n) {
		const long k = one_call ? n - pos : rnd(3000);
		const int kk = (int)(k < n - pos ? k : n - pos);
		const int want = mp_rs_out_for(r, kk), got = mp_rs_process(r, in + pos * ch, kk, out + no * 2);

		if (got != want) {
			printf("  mp_rs_process gave %d frames, mp_rs_out_for said %d\n", got, want);
			free(out);
			mp_rs_free(r);
			return NULL;
		}
		pos += kk;
		no += got;
	}
	mp_rs_free(r);
	*nout = no;
	return out;
}

/* least squares: y[k] ~ a sin(w k) + b cos(w k) + c over k0..k1 (channel 0 of stereo) */
typedef struct { double a, b, c; } fit3;

static fit3 fit(const float *y, long k0, long k1, double w)
{
	double S[3][4] = { { 0 } };
	fit3 f;
	long k;
	int i, j, r;

	for (k = k0; k < k1; k++) {
		const double v[3] = { sin(w * k), cos(w * k), 1.0 }, t = y[2 * k];

		for (i = 0; i < 3; i++) {
			for (j = 0; j < 3; j++)
				S[i][j] += v[i] * v[j];
			S[i][3] += v[i] * t;
		}
	}
	for (i = 0; i < 3; i++) {             /* Gauss-Jordan on the 3 x 3 */
		const double p = S[i][i];

		for (j = 0; j < 4; j++)
			S[i][j] /= p;
		for (r = 0; r < 3; r++)
			if (r != i) {
				const double q = S[r][i];
				for (j = 0; j < 4; j++)
					S[r][j] -= q * S[i][j];
			}
	}
	f.a = S[0][3];
	f.b = S[1][3];
	f.c = S[2][3];
	return f;
}

static double amp(fit3 f)
{
	return sqrt(f.a * f.a + f.b * f.b);
}

/* residual power / tone power (dB) */
static double thdn_db(const float *y, long k0, long k1, double w, fit3 f)
{
	double e = 0, s = 0;
	long k;

	for (k = k0; k < k1; k++) {
		const double t = f.a * sin(w * k) + f.b * cos(w * k);
		const double d = y[2 * k] - t - f.c;

		e += d * d;
		s += t * t;
	}
	return 10.0 * log10(e / s);
}

static double fold(double f)
{
	f = fmod(f, OUT);
	if (f < 0)
		f += OUT;
	return f > OUT / 2 ? OUT - f : f;
}

typedef struct {
	double thdn, gain_db, image_db, delay_err_us;
} tone_result;

/* a tone through the resampler; `delay_fault` input frames added to the stated delay (a negative control),
   `image_add` / `noise_add` a component added to the output first (dB re the tone; 0 = none) */
static int tone(int rate, int ch, double f, double delay_fault, double image_add, double noise_add, tone_result *res)
{
	const long n = (long)rate * 2;        /* 2 s */
	const double A = 0.5, ph0 = 0.3, w = 2 * M_PI * f / OUT;
	float *in = malloc((size_t)n * ch * sizeof(float)), *y;
	long nout, k0, k1, i;
	mp_rs *probe = mp_rs_new(rate, ch);
	double D, worst_img = -300.0, phi, exp_phi, dphi;
	fit3 fr;
	int m;

	if (!probe || !in)
		return -1;
	D = mp_rs_delay_in(probe) + delay_fault;
	k0 = (long)(4.0 * mp_rs_taps(probe) * OUT / rate) + 200;
	mp_rs_free(probe);
	for (i = 0; i < n; i++) {
		const double v = A * sin(2 * M_PI * f * i / rate + ph0);
		in[i * ch] = (float)v;
		if (ch == 2)
			in[i * ch + 1] = (float)(0.5 * v);
	}
	y = resample(rate, ch, in, n, &nout, 0);
	free(in);
	if (!y)
		return -1;
	k1 = nout - k0;
	if (image_add != 0.0) {
		const double fi = fold(rate - f), wi = 2 * M_PI * fi / OUT, a = A * pow(10.0, image_add / 20.0);
		for (i = 0; i < nout; i++)
			y[2 * i] += (float)(a * sin(wi * i));
	}
	if (noise_add != 0.0) {
		const double a = A / sqrt(2.0) * pow(10.0, noise_add / 20.0) * sqrt(3.0);   /* uniform: RMS a / sqrt 3 */
		for (i = 0; i < nout; i++)
			y[2 * i] += (float)(a * (2.0 * rnd(1 << 20) / (1 << 20) - 1.0));
	}
	fr = fit(y, k0, k1, w);
	res->thdn = thdn_db(y, k0, k1, w, fr);
	res->gain_db = 20.0 * log10(amp(fr) / A);
	/* the phase: y = amp sin(w k + phi), expected phi = ph0 - 2 pi f D / rate */
	phi = atan2(fr.b, fr.a);
	exp_phi = ph0 - 2 * M_PI * f * D / rate;
	dphi = remainder(phi - exp_phi, 2 * M_PI);
	res->delay_err_us = -dphi / (2 * M_PI * f) * 1e6;
	/* images (upsampling): m x rate +- f folded into the output band, away from the tone and the band's ends */
	if (rate < OUT) {
		double *resid = malloc((size_t)nout * sizeof(double));
		float *rf = malloc((size_t)nout * 2 * sizeof(float));

		for (i = 0; i < nout; i++) {
			resid[i] = y[2 * i] - (fr.a * sin(w * i) + fr.b * cos(w * i) + fr.c);
			rf[2 * i] = (float)resid[i];
			rf[2 * i + 1] = 0;
		}
		for (m = 1; m <= 12; m++) {
			const double cand[2] = { m * (double)rate - f, m * (double)rate + f };
			int s;

			for (s = 0; s < 2; s++) {
				const double fi = fold(cand[s]);
				fit3 g;
				double db;

				if (fabs(fi - f) < 50 || fi < 50 || fi > OUT / 2 - 50)
					continue;
				g = fit(rf, k0, k1, 2 * M_PI * fi / OUT);
				db = 20.0 * log10(amp(g) / amp(fr) + 1e-30);
				if (db > worst_img)
					worst_img = db;
			}
		}
		free(resid);
		free(rf);
	}
	res->image_db = worst_img;
	free(y);
	return 0;
}

/* 96 / 88.2 kHz: a tone above 24 kHz must not come through (its alias at 48 kHz - f) */
static double alias_db(int rate, double f)
{
	const long n = (long)rate * 2;
	const double A = 0.5;
	float *in = malloc((size_t)n * sizeof(float)), *y;
	long nout, k0, k1, i;
	double e = 0;
	fit3 g;

	for (i = 0; i < n; i++)
		in[i] = (float)(A * sin(2 * M_PI * f * i / rate));
	y = resample(rate, 1, in, n, &nout, 0);
	free(in);
	if (!y)
		return 0;
	k0 = 4000;
	k1 = nout - 4000;
	g = fit(y, k0, k1, 2 * M_PI * fold(f) / OUT);
	for (i = k0; i < k1; i++)
		e += (double)y[2 * i] * y[2 * i];
	free(y);
	/* the larger of the alias tone's level and the output's whole power, re the input's */
	{
		const double tone_db = 20.0 * log10(amp(g) / A + 1e-30), all_db = 10.0 * log10(e / (k1 - k0) / (A * A / 2) + 1e-30);
		return tone_db > all_db ? tone_db : all_db;
	}
}

static double sweep_db(int rate)
{
	const long n = (long)rate * 2;
	const double A = 0.5, f0 = 50.0, f1 = 0.85 * (rate < OUT ? rate : OUT) / 2.0, kk = (f1 - f0) / 2.0;
	float *in = malloc((size_t)n * 2 * sizeof(float)), *y;
	mp_rs *probe = mp_rs_new(rate, 2);
	long nout, i;
	double D, e = 0, s = 0;

	D = mp_rs_delay_in(probe);
	mp_rs_free(probe);
	for (i = 0; i < n; i++) {
		const double t = (double)i / rate, v = A * sin(2 * M_PI * (f0 * t + 0.5 * kk * t * t));
		in[2 * i] = (float)v;
		in[2 * i + 1] = (float)-v;
	}
	y = resample(rate, 2, in, n, &nout, 0);
	free(in);
	for (i = 0; i < nout; i++) {
		const double t = i / OUT - D / rate;
		double v, d;

		if (t < 0.1 || t > 1.9)
			continue;
		v = A * sin(2 * M_PI * (f0 * t + 0.5 * kk * t * t));
		d = y[2 * i] - v;
		e += d * d;
		d = y[2 * i + 1] + v;
		e += d * d;
		s += 2 * v * v;
	}
	free(y);
	return 10.0 * log10(s / e);
}

static double impulse_err(int rate)
{
	const long n = rate / 2, n0 = 1000;
	float *in = calloc((size_t)n, sizeof(float)), *y;
	mp_rs *probe = mp_rs_new(rate, 1);
	long nout, i, best = 0;
	double D, pos, a, b, c;

	D = mp_rs_delay_in(probe);
	mp_rs_free(probe);
	in[n0] = 1.0f;
	y = resample(rate, 1, in, n, &nout, 0);
	free(in);
	for (i = 1; i < nout - 1; i++)
		if (fabs(y[2 * i]) > fabs(y[2 * best]))
			best = i;
	a = y[2 * (best - 1)];
	b = y[2 * best];
	c = y[2 * (best + 1)];
	pos = best + 0.5 * (a - c) / (a - 2 * b + c);   /* (a parabola through the three around the peak) */
	free(y);
	return pos - (n0 + D) * OUT / rate;
}

static int streaming_same(int rate)
{
	const long n = rate;
	float *in = malloc((size_t)n * 2 * sizeof(float)), *a, *b;
	long na, nb, i;
	int same;

	for (i = 0; i < 2 * n; i++)
		in[i] = (float)sin(i * 0.0123) * (float)((i * 7919) % 1000) / 1000.0f;
	a = resample(rate, 2, in, n, &na, 1);
	b = resample(rate, 2, in, n, &nb, 0);
	same = a && b && na == nb && !memcmp(a, b, (size_t)na * 2 * sizeof(float));
	free(in);
	free(a);
	free(b);
	return same;
}

static int counts_exact(int rate)
{
	mp_rs *r = mp_rs_new(rate, 1);
	static float in[8192], out[2 * 64000];
	int t, ok = 1;

	for (t = 0; t < 300 && ok; t++) {
		const int m = rnd(4000), n = mp_rs_in_for(r, m);

		ok &= mp_rs_out_for(r, n) <= m && mp_rs_out_for(r, n + 1) > m;
		{
			const int k = rnd(5000), want = mp_rs_out_for(r, k);
			ok &= mp_rs_process(r, in, k, out) == want;
		}
	}
	mp_rs_free(r);
	return ok;
}

/* a plain linear interpolator (the negative control): its worst image / THD+N for a high tone at 44.1 kHz */
static void linear_control(void)
{
	const int rate = 44100;
	const long n = rate * 2;
	const double f = 15000.0, w = 2 * M_PI * f / OUT;
	float *y = malloc((size_t)(n * OUT / rate + 16) * 2 * sizeof(float));
	long k, nout = (long)((n - 2) * OUT / rate);
	double thd;
	fit3 fr;

	for (k = 0; k < nout; k++) {
		const double x = k * (double)rate / OUT, fx = floor(x), u = x - fx;
		const double v0 = 0.5 * sin(2 * M_PI * f * fx / rate), v1 = 0.5 * sin(2 * M_PI * f * (fx + 1) / rate);
		y[2 * k] = (float)(v0 + u * (v1 - v0));
		y[2 * k + 1] = 0;
	}
	fr = fit(y, 1000, nout - 1000, w);
	thd = thdn_db(y, 1000, nout - 1000, w, fr);
	check(thd > THDN_DB, "negative control: a linear interpolator 44.1 -> 48 kHz, 15 kHz: THD+N %.1f dB (must miss %.0f)",
	      thd, THDN_DB);
	free(y);
}

int main(void)
{
	static const int rates[] = { 44100, 32000, 22050, 96000, 8000, 11025, 16000, 37800, 88200, 44056 };
	size_t i;

	printf("resampler -> 48 kHz: thresholds THD+N %.0f dB, gain %.3f dB, images %.0f dB, delay %.1f us, sweep %.0f dB\n",
	       THDN_DB, GAIN_DB, IMAGE_DB, DELAY_US, SWEEP_DB);
	for (i = 0; i < sizeof(rates) / sizeof(*rates); i++) {
		const int rate = rates[i];
		const double nyq = (rate < OUT ? rate : OUT) / 2.0, fp = 0.9 * nyq;
		const double tones[3] = { 997.0, 0.5 * fp, 0.95 * fp };
		mp_rs *r = mp_rs_new(rate, 2);
		double worst_thd = -300, worst_gain = 0, worst_img = -300, worst_delay = 0, sw, imp;
		int t, ok_tones = 1;

		if (!r) {
			check(0, "%d Hz: no resampler", rate);
			continue;
		}
		printf("%6d Hz: %d taps, delay %.1f input frames (%.3f ms)\n", rate, mp_rs_taps(r), mp_rs_delay_in(r),
		       mp_rs_delay_in(r) * 1000.0 / rate);
		mp_rs_free(r);
		for (t = 0; t < 3; t++) {
			tone_result res;
			int ch;

			for (ch = 1; ch <= 2; ch++) {
				if (tone(rate, ch, tones[t], 0, 0, 0, &res) != 0) {
					ok_tones = 0;
					continue;
				}
				if (res.thdn > worst_thd)
					worst_thd = res.thdn;
				if (fabs(res.gain_db) > fabs(worst_gain))
					worst_gain = res.gain_db;
				if (res.image_db > worst_img)
					worst_img = res.image_db;
				if (fabs(res.delay_err_us) > fabs(worst_delay))
					worst_delay = res.delay_err_us;
			}
		}
		check(ok_tones && worst_thd <= THDN_DB && fabs(worst_gain) <= GAIN_DB && worst_img <= IMAGE_DB &&
		      fabs(worst_delay) <= DELAY_US,
		      "%6d Hz tones %.0f / %.0f / %.0f Hz, mono and stereo: THD+N %.1f dB, gain %+.5f dB, images %.1f dB, "
		      "delay error %+.4f us", rate, tones[0], tones[1], tones[2], worst_thd, worst_gain,
		      rate < OUT ? worst_img : -300.0, worst_delay);
		if (rate > OUT) {
			const double fa[4] = { 24500.0, 30000.0, 40000.0, 0.49 * rate };
			double worst = -300;
			int a;

			for (a = 0; a < 4; a++) {
				const double db = alias_db(rate, fa[a]);
				if (db > worst)
					worst = db;
			}
			check(worst <= IMAGE_DB, "%6d Hz tones at 24.5 / 30 / 40 / %.1f kHz (would alias): %.1f dB at the output",
			      rate, fa[3] / 1000.0, worst);
		}
		sw = sweep_db(rate);
		check(sw >= SWEEP_DB, "%6d Hz sweep 50 Hz - %.0f Hz against the ideal output: SNR %.1f dB", rate,
		      0.85 * nyq, sw);
		imp = impulse_err(rate);
		check(fabs(imp) <= 0.1, "%6d Hz impulse: peak %+.4f output frames from where the delay puts it", rate, imp);
		check(streaming_same(rate) && counts_exact(rate),
		      "%6d Hz streaming: random chunks = one call (bit-exact), mp_rs_in_for / mp_rs_out_for exact", rate);
	}
	printf("negative controls (the analysis must catch these):\n");
	{
		tone_result res;

		tone(44100, 2, 10000.0, 1.0, 0, 0, &res);
		check(fabs(res.delay_err_us) > DELAY_US, "negative control: the delay stated one input frame long: error %.2f us "
		      "(must exceed %.1f)", res.delay_err_us, DELAY_US);
		tone(44100, 2, 10000.0, 0, -70.0, 0, &res);
		check(res.image_db > IMAGE_DB, "negative control: an image of -70 dB added: measured %.1f dB (must exceed %.0f)",
		      res.image_db, IMAGE_DB);
		tone(32000, 1, 997.0, 0, 0, -80.0, &res);
		check(res.thdn > THDN_DB, "negative control: noise of -80 dB added: THD+N %.1f dB (must exceed %.0f)", res.thdn,
		      THDN_DB);
		linear_control();
	}
	if (failures) {
		printf("RESAMPLE FAILED (%d checks)\n", failures);
		return 1;
	}
	printf("RESAMPLE OK\n");
	return 0;
}
