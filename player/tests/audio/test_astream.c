/* test_astream.c - G3: the stream's clock (src/audio/astream.c) against a simulated 48 kHz device.

   The oracle does not repeat the clock's arithmetic: every frame written carries its own time stamp in its waveform
   (stereo: left = A sin(2 pi t / P), right = A cos(2 pi t / P), t its time stamp, P = 4 s - atan2 gives t back to a
   fraction of a microsecond, and such slow sines pass the resampler unchanged; mono: a triangle of period P, its
   half told by the slope). A frame is read only when the frame after it continues the time line (one frame later,
   the triangle's exact slope): fades, silence and the few frames around a jump of the content - which the
   resampler blends over its filter length - say nothing. The simulated device plays block after block (256 frames, 5.33 ms) at exact times and keeps
   what it played; every 997 us of simulated time (so that the probes fall anywhere within a frame) the test asks
   mp_astream_clock_us(now) and reads the time stamp of the frame that is actually at the speaker at `now` (plus the
   part of a frame `now` lies into it). They must agree within 1 ms - through a gap of 100 ms
   (silence inserted), a gap of 20 ms (absorbed), overlaps of 60 and 10 ms (dropped), time stamps with 0.4 ms of
   jitter, a pause of 300 ms (the clock must stand), the ring running dry (the clock must stand), and a flush with a
   jump to a new time (the clock -1 until the new sound is heard). While nothing time-stamped is heard: the clock
   stands or is -1 as the case demands, and it never runs backwards within an epoch.
   Rates 48 / 44.1 / 32 / 96 / 22.05 kHz stereo and 22.05 / 44.1 / 48 kHz mono. Besides the 1 ms of the gate, the
   error must stay within 50 us: the arithmetic is exact (measured within 2 us), so anything more is a fault even if
   small. Negative control: a device that reports its blocks 2 ms late must fail.
   The end of a stream (leaf 2.5's fix): one segment written and played out whole - the clock must end at the end of
   its last frame (within half an input frame), and every frame must have sounded: the device took the resampler's
   output of all of them, its tail too (at least (frames + taps / 2) x 48000 / rate - 1 output frames; before the
   fix the stream ended taps / 2 input frames early - 72 below 48 kHz, 1.6 ms at 44.1 kHz - and the clock with it).
   At 48 kHz (no resampler) exactly the frames written. Last line "ASTREAM OK" only when all holds. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/audio/audio_int.h"
#include "plat_stub.h"
#include "test_sounds.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define A         0.5
#define PERIOD    4000000.0              /* us */
#define LIMIT_US  1000.0
#define TIGHT_US  50.0                   /* the arithmetic is exact: about a frame (20.8 us) is all that should be off */
#define BLOCK     256
#define LEAD      3                      /* blocks the device fills ahead */
#define NHIST     64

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

/* ---- the content: a time stamp in every frame ---- */
static int g_ch;

static void sig(double t_us, float *out)
{
	const double ph = 2 * M_PI * t_us / PERIOD;

	if (g_ch == 2) {
		out[0] = (float)(A * sin(ph));
		out[1] = (float)(A * cos(ph));
	} else {
		const double u = t_us / PERIOD - floor(t_us / PERIOD);

		out[0] = (float)(A * (1.0 - 4.0 * fabs(u - 0.5)));
	}
}

/* the time stamp of a heard frame (lr, and the frame after it: nx) nearest to `near`; 0 if the frames say nothing
   (silent, faded) */
static int decode(const float *lr, const float *nx, double near, double *t)
{
	double base;

	if (g_ch == 2) {
		const double l = lr[0], r = lr[1];
		double step;

		if (!nx || sqrt(l * l + r * r) < 0.45 || sqrt((double)nx[0] * nx[0] + (double)nx[1] * nx[1]) < 0.45)
			return 0;                    /* (fades and silence) */
		base = atan2(l, r) / (2 * M_PI) * PERIOD;
		/* the next frame must be one frame's time later: near a jump of the content (a gap absorbed, the edge of
		   inserted silence) the resampler blends both sides over its length, and such frames encode no one time */
		step = atan2(nx[0], nx[1]) / (2 * M_PI) * PERIOD - base;
		step -= floor(step / PERIOD + 0.5) * PERIOD;
		if (fabs(step - 1e6 / MP_AUDIO_RATE) > 2.0)
			return 0;
	} else {
		/* mono: the triangle's slope tells its half (rising / falling) and that the frame is neither faded nor
		   silent: exactly 4 A / P a microsecond */
		const double want = 4.0 * A / PERIOD * 1e6 / MP_AUDIO_RATE, v = lr[0] / A;
		double dv;

		if (!nx)
			return 0;
		dv = (double)nx[0] - lr[0];
		if (fabs(fabs(dv) - want) > 0.1 * want || v < -0.99 || v > 0.99)
			return 0;
		base = (dv > 0 ? (v + 1.0) / 4.0 : 1.0 - (v + 1.0) / 4.0) * PERIOD;
	}
	{
		const double k = floor((near - base) / PERIOD + 0.5);

		*t = base + k * PERIOD;
	}
	return 1;
}

/* ---- the simulated device ---- */
typedef struct {
	int64_t t;                           /* when its first frame is heard (true) */
	float pcm[2 * BLOCK];
} played;

static played hist[NHIST];
static int64_t blocks_done;
static int64_t T0;
static int64_t report_offset;            /* the negative control: the device reports its times this late */

static int64_t block_time(int64_t b)
{
	return T0 + b * BLOCK * 1000000 / MP_AUDIO_RATE;
}

static void device_run(int64_t now)
{
	while (block_time(blocks_done) <= now + LEAD * (int64_t)BLOCK * 1000000 / MP_AUDIO_RATE) {
		played *p = &hist[blocks_done % NHIST];

		p->t = block_time(blocks_done);
		stub_dev_play(p->pcm, BLOCK, p->t + report_offset);
		blocks_done++;
	}
}

/* the frame heard at `now` (and *next the one after it in the same block, or NULL; *frac how far `now` is into the
   frame, 0 .. 1), or NULL */
static const float *heard(int64_t now, const float **next, double *frac)
{
	int64_t b;

	*next = NULL;
	*frac = 0;
	for (b = blocks_done - 1; b >= 0 && b >= blocks_done - NHIST; b--) {
		const played *p = &hist[b % NHIST];

		if (p->t <= now) {
			const int i = (int)((now - p->t) * MP_AUDIO_RATE / 1000000);

			if (i >= BLOCK)
				return NULL;
			*frac = (double)(now - p->t) * MP_AUDIO_RATE / 1e6 - i;
			if (i + 1 < BLOCK)
				*next = p->pcm + 2 * (i + 1);
			return p->pcm + 2 * i;
		}
	}
	return NULL;
}

/* ---- the writer: segments of content, cut into 20 ms packets ---- */
typedef struct {
	double start;                        /* the content's time stamp at its first frame (us) */
	long frames;
	double jitter;                       /* +- us on each packet's time stamp */
} segment;

typedef struct {
	const segment *seg;
	int nseg, si;
	long done;                           /* frames of segment si taken */
	float *buf;
	int rate;
	uint32_t rng;
	double pkt_jit;                      /* the current packet's jitter */
	long pkt_start;                      /* its first frame in the segment */
} writer;

static double jitter(writer *w)
{
	w->rng = w->rng * 1103515245u + 12345u;
	return ((double)(w->rng >> 8) / 16777216.0 * 2.0 - 1.0);
}

/* writes while the stream holds less than `ahead_us`; returns 1 when all segments are written */
static int writer_run(writer *w, mp_astream *s, int64_t ahead_us)
{
	const long pkt = w->rate / 50;

	while (w->si < w->nseg && mp_astream_queued_us(s) < ahead_us) {
		const segment *g = &w->seg[w->si];
		long left, n, i;
		double pts;
		int got;

		if (w->done == w->pkt_start + pkt || w->done == 0) {   /* a new packet */
			w->pkt_start = w->done;
			w->pkt_jit = g->jitter * jitter(w);
		}
		left = w->pkt_start + pkt - w->done;
		if (left > g->frames - w->done)
			left = g->frames - w->done;
		for (i = 0; i < left; i++)
			sig(g->start + (w->done + i) * 1e6 / w->rate, w->buf + i * g_ch);
		/* (a retried rest of a packet: its own time stamp, the packet's plus what was taken of it) */
		pts = g->start + w->done * 1e6 / w->rate + w->pkt_jit;
		n = left;
		got = mp_astream_write(s, w->buf, (int)n, (int64_t)llround(pts));
		w->done += got;
		if (w->done >= g->frames) {
			w->si++;
			w->done = 0;
			w->pkt_start = 0;
		}
		if (got < n)
			break;                       /* the ring is full: later */
	}
	return w->si >= w->nseg;
}

typedef struct {
	double max_err;
	long checked;
	int ok_pause, ok_starve, ok_flush, ok_mono, ok_start;
	mp_astream_stats st;
} result;

static void run(int rate, int ch, result *res)
{
	const double F = rate;
	/* content: 1 s; gap 100 ms; 0.5 s; gap 20 ms; 0.5 s; overlap 60 ms; 0.3 s; overlap 10 ms; 0.4 s; 0.5 s whose
	   packets' time stamps have +-0.4 ms of jitter; 0.6 s (the pause happens in it); 0.6 s (the ring runs dry in it) -
	   then a flush and 1 s at 30 s */
	segment seg[8], seg2[1];
	writer w, w2;
	mp_astream *s;
	int64_t now, t_end, pause_at = 0, starve_from = 0, flush_at = 0;
	double prev = -1, pause_clock = -2, starve_clock = -2;
	int phase = 0, written_all = 0, epoch2 = 0, seen2 = 0;
	double t;

	memset(res, 0, sizeof(*res));
	res->ok_pause = res->ok_starve = res->ok_flush = res->ok_mono = res->ok_start = 1;
	g_ch = ch;
	t = 1000000.0;
	seg[0] = (segment){ t, (long)(1.0 * F), 0 };
	t += 1.0e6 + 100000.0;
	seg[1] = (segment){ t, (long)(0.5 * F), 0 };
	t += 0.5e6 + 20000.0;
	seg[2] = (segment){ t, (long)(0.5 * F), 0 };
	t += 0.5e6 - 60000.0;
	seg[3] = (segment){ t, (long)(0.3 * F), 0 };
	t += 0.3e6 - 10000.0;
	seg[4] = (segment){ t, (long)(0.4 * F), 0 };
	t += 0.4e6;
	seg[5] = (segment){ t, (long)(0.5 * F), 400.0 };
	t += 0.5e6;
	seg[6] = (segment){ t, (long)(0.6 * F), 0 };
	t += 0.6e6;
	seg[7] = (segment){ t, (long)(0.6 * F), 0 };
	seg2[0] = (segment){ 30000000.0, (long)(1.0 * F), 0 };
	memset(&w, 0, sizeof(w));
	w.seg = seg;
	w.nseg = 8;
	w.rate = rate;
	w.rng = 99;
	w.buf = malloc((size_t)rate * 2 * sizeof(float));
	w2 = w;
	w2.seg = seg2;
	w2.nseg = 1;

	s = mp_astream_open(rate, ch);
	if (!s) {
		check(0, "%d Hz %d ch: mp_astream_open failed", rate, ch);
		return;
	}
	now = 50000000;
	stub_time_set(now);
	T0 = now + 3000;
	blocks_done = 0;
	t_end = now + 9000000;
	for (; now < t_end; now += 997, stub_time_set(now)) {   /* (997 us: the probes fall anywhere in a frame) */
		const float *f, *fn;
		double c, tt, frac;

		/* the writer keeps 300 ms queued; it stalls 600 ms (the ring runs dry) and stops for the flush */
		if (phase == 0) {
			if (writer_run(&w, s, 300000) && !written_all)
				written_all = 1;
			if (w.si == 6 && w.done > (long)(0.3 * F) && !pause_at) {
				pause_at = now;
				mp_astream_pause(s, 1);
				phase = 1;
			}
		} else if (phase == 1 && now >= pause_at + 300000) {
			mp_astream_pause(s, 0);
			phase = 2;
		} else if (phase == 2) {
			writer_run(&w, s, 300000);
			if (w.si == 7 && w.done > (long)(0.2 * F)) {
				phase = 3;                   /* the writer stalls: the ring runs dry */
				starve_from = now;
			}
		} else if (phase == 3 && now >= starve_from + 600000) {
			phase = 4;
		} else if (phase == 4) {
			if (writer_run(&w, s, 300000)) {
				phase = 5;
				flush_at = now + 400000;
			}
		} else if (phase == 5 && now >= flush_at) {
			mp_astream_flush(s);
			epoch2 = 1;
			prev = -1;
			phase = 6;
		} else if (phase == 6)
			writer_run(&w2, s, 300000);
		device_run(now);
		c = (double)mp_astream_clock_us(s, now);
		f = heard(now, &fn, &frac);
		/* the frame at the speaker, if its waveform says when it belongs */
		if (f && c >= 0 && decode(f, fn, c, &tt)) {
			const double e = c - (tt + frac * 1e6 / MP_AUDIO_RATE);   /* (the clock is between two frames) */

			if (epoch2 && tt < 20000000.0)
				continue;                    /* (the old epoch's last blocks, still in the device) */
			if (fabs(e) > res->max_err)
				res->max_err = fabs(e);
			if (getenv("ASTREAM_DEBUG") && fabs(e) > 5.0)   /* (ASTREAM_DEBUG=1: every error above 5 us) */
				printf("    dbg %d Hz now %lld clock %.1f content %.1f err %.1f phase %d seg %d\n", rate, (long long)now, c,
				       tt, e, phase, w.si);
			res->checked++;
			if (epoch2)
				seen2 = 1;
		} else if (f && c < 0 && !epoch2 && res->checked > 0) {
			res->ok_start = 0;                /* (-1 after the first sound only after a flush) */
		}
		/* the epoch after the flush: -1 until its sound is heard, then its own times (its first frames fade in) */
		if (epoch2 && !seen2 && c >= 0) {
			double t2;

			if (c < 29990000.0 || (f && decode(f, fn, c, &t2) && t2 < 20000000.0))
				res->ok_flush = 0;
		}
		/* paused: once the fade-out block has played, the clock stands */
		if (phase == 1 && now >= pause_at + 30000) {
			if (pause_clock == -2)
				pause_clock = c;
			else if (c != pause_clock)
				res->ok_pause = 0;
		}
		/* dry: once the queued sound has played out, the clock stands */
		if (phase == 3 && now >= starve_from + 400000) {
			if (starve_clock == -2)
				starve_clock = c;
			else if (c != starve_clock)
				res->ok_starve = 0;
		}
		/* never backwards within an epoch */
		if (c >= 0 && prev >= 0 && c < prev - 1)
			res->ok_mono = 0;
		if (c >= 0)
			prev = c;
	}
	if (!seen2)
		res->ok_flush = 0;
	mp_astream_stats_get(s, &res->st);
	mp_astream_close(s);
	free(w.buf);
}

/* one segment of 1 s written (300 ms kept queued) and played out: the clock when all of it has sounded, the frames
   handed to the device */
static void run_end(int rate, int ch, double *clock_end, double *want_end, mp_astream_stats *st, int *mono)
{
	const segment seg = { 2000000.0, (long)rate, 0 };
	writer w;
	mp_astream *s;
	int64_t now, done_at = 0;
	double prev = -1;

	g_ch = ch;
	memset(&w, 0, sizeof(w));
	w.seg = &seg;
	w.nseg = 1;
	w.rate = rate;
	w.rng = 7;
	w.buf = malloc((size_t)rate * 2 * sizeof(float));
	*mono = 1;
	*clock_end = -1;
	*want_end = seg.start + (double)seg.frames * 1e6 / rate;
	s = mp_astream_open(rate, ch);
	if (!s) {
		check(0, "%d Hz %d ch: mp_astream_open failed", rate, ch);
		free(w.buf);
		return;
	}
	now = 80000000;
	stub_time_set(now);
	T0 = now + 3000;
	blocks_done = 0;
	for (; !done_at || now < done_at + 600000; now += 997, stub_time_set(now)) {
		double c;

		if (writer_run(&w, s, 300000) && !done_at)
			done_at = now;
		device_run(now);
		c = (double)mp_astream_clock_us(s, now);
		if (c >= 0 && prev >= 0 && c < prev - 1)
			*mono = 0;
		if (c >= 0)
			prev = c;
		*clock_end = c;
	}
	mp_astream_stats_get(s, st);
	mp_astream_close(s);
	free(w.buf);
}

int main(void)
{
	static const int cases[][2] = { { 48000, 2 }, { 44100, 2 }, { 32000, 2 }, { 96000, 2 }, { 22050, 1 }, { 22050, 2 }, { 44100, 1 }, { 48000, 1 } };
	size_t i;
	result r;

	stub_log_quiet = 1;
	stub_time_manual(1);
	test_sounds_make();
	if (mp_audio_init() != 0) {
		printf("ASTREAM FAILED: mp_audio_init\n");
		return 1;
	}
	{
		mp_astream *a = mp_astream_open(48000, 2), *b = mp_astream_open(44100, 2);
		mp_astream *c = mp_astream_open(7000, 2), *d = mp_astream_open(48000, 3);

		check(a && !b && !c && !d, "one stream at a time; 7 kHz and 3 channels refused");
		mp_astream_close(a);
		mp_astream_close(b);
	}
	printf("the clock against the frame at the speaker (limit %.0f us; the arithmetic held to %.0f us), simulated device "
	       "of %d-frame blocks:\n", LIMIT_US, TIGHT_US, BLOCK);
	for (i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		run(cases[i][0], cases[i][1], &r);
		check(r.checked > 3000 && r.max_err <= LIMIT_US && r.max_err <= TIGHT_US && r.ok_pause && r.ok_starve && r.ok_flush && r.ok_mono &&
		      r.ok_start && r.st.silence_frames > 0 && r.st.dropped_frames > 0 && r.st.anchors >= 3 &&
		      r.st.starved_blocks > 0,
		      "%5d Hz %d ch: %ld frames checked, largest error %.1f us; gap filled with %lld frames of silence, "
		      "%lld frames dropped for overlaps, %lld anchors, starved %lld time(s); pause %s, dry %s, flush %s, "
		      "monotonic %s", cases[i][0], cases[i][1], r.checked, r.max_err, (long long)r.st.silence_frames,
		      (long long)r.st.dropped_frames, (long long)r.st.anchors, (long long)r.st.starved_blocks,
		      r.ok_pause ? "stands" : "MOVES", r.ok_starve ? "stands" : "MOVES", r.ok_flush ? "-1 until heard" : "WRONG",
		      r.ok_mono && r.ok_start ? "yes" : "NO");
	}
	printf("the end of a stream (played out whole: the clock at its last frame's end, every frame sounded - the "
	       "resampler's last taps / 2 frames too):\n");
	{
		static const int ends[][3] = { { 44100, 2, 144 }, { 22050, 1, 144 }, { 32000, 2, 144 }, { 96000, 2, 272 },
		                               { 48000, 2, 0 } };

		for (i = 0; i < sizeof(ends) / sizeof(*ends); i++) {
			const int rate = ends[i][0], ch = ends[i][1], h = ends[i][2] / 2;
			const double tol = 0.5e6 / rate;
			const int64_t want_out = rate == MP_AUDIO_RATE ? rate :
			                         (int64_t)ceil((double)(rate + h) * MP_AUDIO_RATE / rate) - 1;
			double c_end, want_end;
			mp_astream_stats st;
			int mono;

			memset(&st, 0, sizeof(st));
			run_end(rate, ch, &c_end, &want_end, &st, &mono);
			check(fabs(c_end - want_end) <= tol && mono && st.frames_in == rate && st.frames_out >= want_out &&
			      (rate != MP_AUDIO_RATE || st.frames_out == rate),
			      "%5d Hz %d ch: 1 s written; the clock at the end %.1f us, its last frame's end %.1f (%+.1f us, limit "
			      "%.1f); %lld frames handed to the device (at least %lld: the resampler's last %d input frames "
			      "too)%s", rate, ch, c_end, want_end, c_end - want_end, tol, (long long)st.frames_out,
			      (long long)want_out, h, mono ? "" : "; the clock ran BACKWARDS");
		}
	}
	printf("negative control (a device reporting its blocks 2 ms late must fail):\n");
	report_offset = 2000;
	run(44100, 2, &r);
	check(r.max_err > LIMIT_US, "44100 Hz with the device 2 ms off: largest error %.1f us (must exceed %.0f)", r.max_err,
	      LIMIT_US);
	report_offset = 0;
	mp_audio_shutdown();
	if (failures) {
		printf("ASTREAM FAILED (%d checks)\n", failures);
		return 1;
	}
	printf("ASTREAM OK\n");
	return 0;
}
