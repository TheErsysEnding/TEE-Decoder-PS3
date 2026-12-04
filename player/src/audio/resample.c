/* resample.c - TEE Media Player PS3: any rate 8 .. 96 kHz -> 48 kHz (see audio_int.h).

   Design. 48000 / rate = L / M reduced. The kernel is a Kaiser-windowed sinc g(t) of T taps (input frames), its cut-off
   in the middle of the transition band [0.9, 1.0] x the lower Nyquist frequency (the input's when it is the lower,
   else 24 kHz), its stop band attenuation A = 105 dB (beta = 0.1102 (A - 8.7), T from Kaiser's formula
   T - 1 = (A - 7.95) / (14.36 dF), dF the transition width in cycles per input frame, rounded up to a multiple of 8).
   Upsampling (rate < 48 kHz): images of the input spectrum lie at and above the input's Nyquist frequency - the stop
   band. Downsampling: everything above 24 kHz, which would alias, lies in the stop band. Kaiser's window has the
   same ripple in pass and stop band: about 1e-5 (0.0001 dB) - the pass band is flat.

   Output frame k is the band-limited input at position t = k M / L - T/2: with i = floor(k M / L) and the phase
   f = (k M mod L) / L, y[k] = sum_{m<T} x[i - T + 1 + m] c_f[m], c_f[m] = g(f + T/2 - 1 - m) (each phase's
   coefficients scaled to sum 1: an exact unit gain at 0 Hz). The newest frame output k needs is x[i]: it is made as
   soon as that frame arrives, and the fixed delay is T/2 input frames. Exact phases (a table of L rows) when
   L <= MP_RS_MAX_PHASES (8, 11.025, 12, 16, 22.05, 24, 32, 37.8, 44.1, 64, 88.2, 96 kHz and every other rate with
   gcd(rate, 48000) >= 47); otherwise MP_RS_TABLE + 1 rows at f = q / MP_RS_TABLE, interpolated linearly (error of
   the coefficients below -100 dB).

   The tail: the outputs of the last T/2 input frames need input that has not come yet; mp_rs_tail makes them as if
   silence followed, from a copy of the history (the resampler itself unchanged) - the stream plays them when no more
   input comes (astream.c: a stream's end must not lose its last T/2 frames).
   Cost: T multiply-adds per output frame and channel (T = 144 below 48 kHz, 272 at 96 kHz); memory: the table, at
   most (MP_RS_TABLE + 1) x T floats, T - 1 + CHUNK frames of history and T - 1 + T/2 for the tail - all from
   mp_rs_new. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "audio_int.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define OUT_RATE  48000
#define CHUNK     1024                  /* input frames appended at a time */
#define ATTEN_DB  105.0

struct mp_rs {
	int rate, ch;
	int L, M;                           /* OUT_RATE / rate = L / M */
	int taps;                           /* T: a multiple of 8 */
	int exact;                          /* 1: L rows (phase p); 0: MP_RS_TABLE + 1 rows, interpolated */
	int rows;
	float *coef;                        /* rows x taps */
	float *row;                         /* taps: an interpolated row */
	float *buf[2];                      /* per channel: taps - 1 history frames, then up to CHUNK new ones */
	float *tbuf[2];                     /* per channel: the history, then taps / 2 frames of silence (mp_rs_tail) */
	int fill;                           /* new frames in buf after the history */
	int64_t in_total;                   /* input frames taken since reset */
	int64_t k;                          /* the next output frame */
	int64_t ipos;                       /* floor(k M / L): the newest input frame output k needs */
	int64_t phase;                      /* k M mod L */
};

static int gcd_int(int a, int b)
{
	while (b) {
		const int t = a % b;
		a = b;
		b = t;
	}
	return a;
}

/* the modified Bessel function of the first kind, order 0 (its power series) */
static double bessel_i0(double x)
{
	double sum = 1.0, term = 1.0;
	const double q = x * x / 4.0;
	int k;

	for (k = 1; k < 500; k++) {
		term *= q / ((double)k * k);
		sum += term;
		if (term < sum * 1e-17)
			break;
	}
	return sum;
}

/* one row: c[m] = g(f + T/2 - 1 - m), scaled to sum 1 */
static void make_row(float *c, int taps, double f, double fc, double beta, double i0_beta)
{
	const double half = taps / 2.0;
	double sum = 0.0, v[1024];        /* (taps <= 1024: checked by mp_rs_new) */
	int m;

	for (m = 0; m < taps; m++) {
		const double tau = f + half - 1.0 - m, u = tau / half;
		double s, w;

		if (u <= -1.0 || u >= 1.0)
			w = 1.0 / i0_beta;      /* (the window's edge; |u| never exceeds 1) */
		else
			w = bessel_i0(beta * sqrt(1.0 - u * u)) / i0_beta;
		s = tau == 0.0 ? 1.0 : sin(M_PI * 2.0 * fc * tau) / (M_PI * 2.0 * fc * tau);
		v[m] = 2.0 * fc * s * w;
		sum += v[m];
	}
	for (m = 0; m < taps; m++)
		c[m] = (float)(v[m] / sum);
}

void mp_rs_free(mp_rs *r)
{
	if (!r)
		return;
	free(r->coef);
	free(r->row);
	free(r->buf[0]);
	free(r->buf[1]);
	free(r->tbuf[0]);
	free(r->tbuf[1]);
	free(r);
}

void mp_rs_reset(mp_rs *r)
{
	int c;

	if (!r)
		return;
	for (c = 0; c < r->ch; c++)
		memset(r->buf[c], 0, (size_t)(r->taps - 1 + CHUNK) * sizeof(float));
	r->fill = 0;
	r->in_total = 0;
	r->k = 0;
	r->ipos = 0;
	r->phase = 0;
}

mp_rs *mp_rs_new(int in_rate, int channels)
{
	mp_rs *r;
	double nyq, dF, fc, beta, i0b;
	int g, taps, p, c;

	if (in_rate < 8000 || in_rate > 96000 || channels < 1 || channels > 2)
		return NULL;
	r = calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->rate = in_rate;
	r->ch = channels;
	g = gcd_int(OUT_RATE, in_rate);
	r->L = OUT_RATE / g;
	r->M = in_rate / g;
	/* the filter, in cycles per input frame */
	nyq = (in_rate < OUT_RATE ? in_rate : OUT_RATE) / 2.0 / in_rate;
	dF = 0.1 * nyq;
	fc = 0.95 * nyq;
	taps = (int)ceil((ATTEN_DB - 7.95) / (14.36 * dF)) + 1;
	taps = (taps + 7) & ~7;
	if (taps > 1024) {
		free(r);
		return NULL;
	}
	r->taps = taps;
	beta = 0.1102 * (ATTEN_DB - 8.7);
	i0b = bessel_i0(beta);
	r->exact = r->L <= MP_RS_MAX_PHASES;
	r->rows = r->exact ? r->L : MP_RS_TABLE + 1;
	r->coef = malloc((size_t)r->rows * taps * sizeof(float));
	r->row = malloc((size_t)taps * sizeof(float));
	for (c = 0; c < channels; c++) {
		r->buf[c] = malloc((size_t)(taps - 1 + CHUNK) * sizeof(float));
		r->tbuf[c] = malloc((size_t)(taps - 1 + taps / 2) * sizeof(float));
	}
	if (!r->coef || !r->row || !r->buf[0] || !r->tbuf[0] || (channels == 2 && (!r->buf[1] || !r->tbuf[1]))) {
		mp_rs_free(r);
		return NULL;
	}
	for (p = 0; p < r->rows; p++)
		make_row(r->coef + (size_t)p * taps, taps, r->exact ? (double)p / r->L : (double)p / MP_RS_TABLE, fc, beta,
		         i0b);
	mp_rs_reset(r);
	return r;
}

int mp_rs_taps(const mp_rs *r)
{
	return r ? r->taps : 0;
}

double mp_rs_delay_in(const mp_rs *r)
{
	return r ? r->taps / 2.0 : 0.0;
}

int mp_rs_out_for(const mp_rs *r, int n_in)
{
	int64_t kmax;

	if (!r || n_in <= 0)
		return 0;
	/* the last output whose newest input frame is below in_total + n_in: k M < (in_total + n_in) L */
	kmax = ((r->in_total + n_in) * r->L - 1) / r->M;
	return kmax >= r->k ? (int)(kmax - r->k + 1) : 0;
}

int mp_rs_in_for(const mp_rs *r, int max_out)
{
	int64_t n;

	if (!r || max_out <= 0)
		return 0;
	/* the most frames that complete no output beyond k + max_out - 1 */
	n = (r->k + max_out) * r->M / r->L - r->in_total;
	if (n < 0)
		return 0;
	return n > 0x3FFFFFFF ? 0x3FFFFFFF : (int)n;
}

/* sum x[m] c[m], m < n (n a multiple of 8): eight partial sums keep the PPU's floating-point pipeline full */
static float dot(const float *x, const float *c, int n)
{
	float a0 = 0, a1 = 0, a2 = 0, a3 = 0, a4 = 0, a5 = 0, a6 = 0, a7 = 0;
	int m;

	for (m = 0; m < n; m += 8) {
		a0 += x[m] * c[m];
		a1 += x[m + 1] * c[m + 1];
		a2 += x[m + 2] * c[m + 2];
		a3 += x[m + 3] * c[m + 3];
		a4 += x[m + 4] * c[m + 4];
		a5 += x[m + 5] * c[m + 5];
		a6 += x[m + 6] * c[m + 6];
		a7 += x[m + 7] * c[m + 7];
	}
	return ((a0 + a1) + (a2 + a3)) + ((a4 + a5) + (a6 + a7));
}

/* the coefficients of a phase (the current one: r->phase) */
static const float *phase_row_at(mp_rs *r, int64_t phase)
{
	const int T = r->taps;
	int64_t num;
	int q, m;
	float a;
	const float *c0, *c1;

	if (r->exact)
		return r->coef + (size_t)phase * T;
	num = phase * MP_RS_TABLE;
	q = (int)(num / r->L);
	a = (float)((double)(num % r->L) / r->L);
	c0 = r->coef + (size_t)q * T;
	c1 = c0 + T;
	for (m = 0; m < T; m++)
		r->row[m] = c0[m] + a * (c1[m] - c0[m]);
	return r->row;
}

static const float *phase_row(mp_rs *r)
{
	return phase_row_at(r, r->phase);
}

int mp_rs_tail_max(const mp_rs *r)
{
	/* outputs whose newest input frame lies in the next taps / 2: at most (taps / 2) L / M + 1 */
	return r ? (int)(((int64_t)(r->taps / 2) * r->L + r->M - 1) / r->M) + 1 : 0;
}

int mp_rs_tail(mp_rs *r, float *out)
{
	const int T = r ? r->taps : 0, H = T / 2;
	int64_t ipos, phase;
	int written = 0, c;

	if (!r || !out)
		return 0;
	/* the newest T - 1 input frames (the history: r->fill is 0 between calls) and H frames of silence behind them;
	   tbuf[x] holds input frame in_total - (T - 1) + x */
	for (c = 0; c < r->ch; c++) {
		memcpy(r->tbuf[c], r->buf[c], (size_t)(T - 1) * sizeof(float));
		memset(r->tbuf[c] + T - 1, 0, (size_t)H * sizeof(float));
	}
	ipos = r->ipos;
	phase = r->phase;
	while (ipos < r->in_total + H) {
		const float *co = phase_row_at(r, phase);
		const size_t at = (size_t)(ipos - r->in_total);        /* (the window: frames ipos - T + 1 .. ipos) */
		const float y0 = dot(r->tbuf[0] + at, co, T);

		out[2 * written] = y0;
		out[2 * written + 1] = r->ch == 2 ? dot(r->tbuf[1] + at, co, T) : y0;
		written++;
		phase += r->M;
		ipos += phase / r->L;
		phase %= r->L;
	}
	return written;
}

int mp_rs_process(mp_rs *r, const float *in, int n_in, float *out)
{
	const int T = r ? r->taps : 0;
	int written = 0;

	if (!r || n_in <= 0 || !out)
		return 0;
	while (n_in > 0) {
		const int take = n_in < CHUNK ? n_in : CHUNK;
		float *b0 = r->buf[0] + T - 1, *b1 = r->ch == 2 ? r->buf[1] + T - 1 : NULL;
		int64_t base;
		int i;

		/* append (r->fill is 0 here: every call ends with the history moved down) */
		if (!in) {
			memset(b0, 0, (size_t)take * sizeof(float));
			if (b1)
				memset(b1, 0, (size_t)take * sizeof(float));
		} else if (r->ch == 1) {
			memcpy(b0, in, (size_t)take * sizeof(float));
			in += take;
		} else {
			for (i = 0; i < take; i++) {
				b0[i] = in[2 * i];
				b1[i] = in[2 * i + 1];
			}
			in += 2 * take;
		}
		r->fill = take;
		r->in_total += take;
		n_in -= take;
		/* every output these frames complete; buf[T - 1] holds input frame `base` */
		base = r->in_total - r->fill;
		while (r->ipos < r->in_total) {
			const float *c = phase_row(r);
			const size_t at = (size_t)(r->ipos - base);
			const float y0 = dot(r->buf[0] + at, c, T);

			out[2 * written] = y0;
			out[2 * written + 1] = r->ch == 2 ? dot(r->buf[1] + at, c, T) : y0;
			written++;
			r->k++;
			r->phase += r->M;
			r->ipos += r->phase / r->L;
			r->phase %= r->L;
		}
		/* keep the newest T - 1 frames: the next output's window starts at or after them (ipos >= in_total) */
		memmove(r->buf[0], r->buf[0] + r->fill, (size_t)(T - 1) * sizeof(float));
		if (r->ch == 2)
			memmove(r->buf[1], r->buf[1] + r->fill, (size_t)(T - 1) * sizeof(float));
		r->fill = 0;
	}
	return written;
}
