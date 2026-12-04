/* astream.c - TEE Media Player PS3: the film's sound between the decoder and the mixer (mp_audio.h).

   The ring holds 2 s of 48 kHz stereo float, preallocated. mp_astream_write (the decoder's thread) resamples into it
   (resample.c) and keeps the time line; the mixer (the audio thread) takes one block at a time
   (mp_astream_mix_) and notes when each block plays. Two locks: `wm` orders the writer's calls (write, flush) and is
   held while resampling; `m` guards the few shared fields (positions, anchors, block notes, pause) and is held only
   for a handful of assignments or one block's copy (2 KB) - the audio thread never waits for the writer's work.

   The time line. Input frames are counted from the start of the epoch (open or flush): in_total. Anchors (n0, pts)
   tie input frame n0 to a time stamp; frame n plays pts(n) = pts of the last anchor at or before n plus
   (n - n0) / rate. A write whose time stamp deviates from the time line's prediction:
     by less than 1 ms   - jitter (e.g. Matroska's 1 ms rounding): ignored, the samples count;
     later by 1 - 40 ms  - absorbed: a new anchor, no silence (the clock steps forward over the gap);
     later by > 40 ms    - the gap is filled with silence, then an anchor at the data's exact time stamp;
     earlier by >= 1 ms  - an overlap: that many frames of the new data are dropped (rounded up to whole frames),
                           and an anchor at the first kept frame's own time stamp (the clock stays exact and
                           monotonic).
   The clock. Output frame j (counted from open) is input position x = (j - epoch start) rate / 48000 - D, D the
   resampler's fixed delay (0 at 48 kHz). The mixer notes for every block its play time t (from the device) and the
   ring frames it took (j0, n). mp_astream_clock_us(now): the newest note with t <= now; the frame heard is
   j0 + min((now - t) 48000, n) - so the clock stands while paused or starved - continued past the newest note by the
   frames queued in the ring (a time a little ahead of the device's notes); then x and the anchors give the time
   stamp, never past the last input frame written (the clock at the end is the end of the sound, not a fraction of
   an output frame beyond it). -1 until the epoch's first frame is heard.
   The tail. The resampler's last D input frames come out only with input after them (its filter reaches D frames
   ahead): after every write the writer also puts their output as if silence followed (mp_rs_tail) into the ring
   behind wpos - a provisional tail the mixer plays only when the real frames run out (the stream's end, or a writer
   too late). Played, its frames are the stream's (wpos moves over them; the next write drops its own frames for those
   places); unplayed, the next write overwrites them. So a stream's end keeps its last D frames - before, the clock
   ended D frames early (72 input frames below 48 kHz) and those frames never sounded. The ring keeps room for it. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "audio_int.h"
#include "../core/mp_plat.h"

#define RING          (2 * MP_AUDIO_RATE)   /* frames: 2 s */
#define NANCHOR       256
#define NBLOCK        64                    /* notes of played blocks: 341 ms at 256 frames */
#define GAP_SILENCE   40000                 /* us: a larger gap is filled with silence */
#define JITTER        1000                  /* us: smaller deviations of the time stamps are ignored */
#define TMP_OUT       2048                  /* output frames a resampling step */

typedef struct { int64_t n0, pts; } anchor;
typedef struct { int64_t t, j0; int n; } blocknote;

struct mp_astream {
	int rate, ch;
	mp_rs *rs;                          /* NULL at 48 kHz */
	double delay_in;                    /* the resampler's delay in input frames */
	int tail_reserve;                   /* output frames the ring keeps free for the tail (0 at 48 kHz) */
	float *ring;                        /* RING x 2 */
	float *tmp;                         /* TMP_OUT x 2 */
	mp_mutex *wm, *m;
	/* the writer's (wm) */
	int timeline;                       /* the epoch has its first anchor */
	int64_t in_total;                   /* input frames of the epoch's time line */
	int64_t last_n0, last_pts;          /* the newest anchor */
	int gap_on;
	int64_t gap_to;                     /* while filling a gap: the time stamp the silence reaches */
	int64_t wpos_w;                     /* the writer's copy of wpos */
	/* shared (m) */
	int64_t wpos, rpos;                 /* output frames written / taken by the mixer, since open */
	int tail_n;                         /* the provisional tail: frames at wpos .. wpos + tail_n of the ring */
	int64_t in_pub;                     /* input frames of the epoch written (the clock goes no further) */
	int64_t epoch_pos;                  /* wpos when the epoch began */
	anchor anc[NANCHOR];
	int anc_first, anc_n;
	blocknote blk[NBLOCK];
	int blk_next, blk_n;
	int paused;                         /* asked for (mp_astream_pause) */
	int quiet;                          /* the mixer's state: 1 = not sounding (start, paused, starved) */
	mp_astream_stats st;
};

/* ---- the writer's side ------------------------------------------------------------------------------------------ */

static int64_t predicted_pts(const mp_astream *s)
{
	return s->last_pts + (int64_t)llround((double)(s->in_total - s->last_n0) * 1e6 / s->rate);
}

static void add_anchor(mp_astream *s, int64_t n0, int64_t pts)
{
	mp_mutex_lock(s->m);
	if (s->anc_n == NANCHOR) {          /* (only with time stamps that jump at almost every packet) */
		s->anc_first = (s->anc_first + 1) % NANCHOR;
		s->anc_n--;
	}
	s->anc[(s->anc_first + s->anc_n) % NANCHOR].n0 = n0;
	s->anc[(s->anc_first + s->anc_n) % NANCHOR].pts = pts;
	s->anc_n++;
	s->st.anchors++;
	mp_mutex_unlock(s->m);
	s->last_n0 = n0;
	s->last_pts = pts;
}

/* input frames that surely fit now */
static int room_in(mp_astream *s)
{
	int64_t freef;

	mp_mutex_lock(s->m);
	freef = RING - (s->wpos - s->rpos) - s->tail_reserve;
	mp_mutex_unlock(s->m);
	if (freef <= 0)
		return 0;
	if (!s->rs)
		return (int)freef;
	return mp_rs_in_for(s->rs, (int)freef);
}

/* n output frames into the ring at output frame pos */
static void ring_put(mp_astream *s, int64_t pos, const float *src, int n)
{
	const int at = (int)(pos % RING), first = RING - at < n ? RING - at : n;

	if (n <= 0)
		return;
	memcpy(s->ring + 2 * at, src, (size_t)first * 2 * sizeof(float));
	if (n > first)
		memcpy(s->ring, src + 2 * first, (size_t)(n - first) * 2 * sizeof(float));
}

/* n input frames (NULL: silence) into the ring, then the provisional tail behind them; the caller checked the room
   (room_in) */
static void push(mp_astream *s, const float *pcm, int n)
{
	int64_t played, w;

	/* the tail is withdrawn while real frames come (the mixer takes none of it from here on); the frames of it the
	   mixer played took the places of this data's first frames (their output indices): those are dropped */
	mp_mutex_lock(s->m);
	s->tail_n = 0;
	played = s->wpos - s->wpos_w;
	mp_mutex_unlock(s->m);
	while (n > 0) {
		int chunk, out, i, skip;

		if (s->rs) {
			chunk = mp_rs_in_for(s->rs, TMP_OUT);
			if (chunk > n)
				chunk = n;
			if (chunk <= 0)
				chunk = 1;              /* (cannot happen: TMP_OUT outputs need at least one input frame) */
			out = mp_rs_process(s->rs, pcm, chunk, s->tmp);
		} else {
			chunk = n < TMP_OUT ? n : TMP_OUT;
			if (!pcm)
				memset(s->tmp, 0, (size_t)chunk * 2 * sizeof(float));
			else if (s->ch == 2)
				memcpy(s->tmp, pcm, (size_t)chunk * 2 * sizeof(float));
			else
				for (i = 0; i < chunk; i++)
					s->tmp[2 * i] = s->tmp[2 * i + 1] = pcm[i];
			out = chunk;
		}
		/* into the ring after wpos (the mixer reads only below wpos) */
		skip = played < out ? (int)played : out;
		played -= skip;
		ring_put(s, s->wpos_w + skip, s->tmp + 2 * skip, out - skip);
		s->wpos_w += out;
		if (pcm)
			pcm += (size_t)chunk * s->ch;
		n -= chunk;
		s->in_total += chunk;
		mp_mutex_lock(s->m);
		if (s->wpos < s->wpos_w)
			s->wpos = s->wpos_w;
		s->in_pub = s->in_total;
		s->st.frames_in += chunk;
		mp_mutex_unlock(s->m);
	}
	if (!s->rs)
		return;
	/* the tail: output indices wpos_w .. wpos_w + t (those the mixer played already left out), its room kept free */
	{
		const int t = mp_rs_tail(s->rs, s->tmp);
		int k0;

		mp_mutex_lock(s->m);
		w = s->wpos;
		mp_mutex_unlock(s->m);
		k0 = w > s->wpos_w ? (int)(w - s->wpos_w) : 0;
		if (t > k0) {
			ring_put(s, w, s->tmp + 2 * k0, t - k0);
			mp_mutex_lock(s->m);
			s->tail_n = t - k0;
			mp_mutex_unlock(s->m);
		}
	}
}

int mp_astream_write(mp_astream *s, const float *pcm, int frames, int64_t pts_us)
{
	int taken = 0, n;

	if (!s || !pcm || frames <= 0)
		return 0;
	mp_mutex_lock(s->wm);
	if (!s->timeline) {
		add_anchor(s, s->in_total, pts_us);
		s->timeline = 1;
	} else if (!s->gap_on) {
		const int64_t dev = pts_us - predicted_pts(s);

		if (dev > GAP_SILENCE) {
			s->gap_on = 1;
			s->gap_to = pts_us;
		} else if (dev >= JITTER) {
			add_anchor(s, s->in_total, pts_us);
		} else if (dev <= -JITTER) {
			/* the overlap in whole frames, rounded up (an overlap need not be a whole number of frames: 10 ms at
			   22.05 kHz is 220.5); the frames kept then get an anchor at their own time stamp, which is at or after
			   the prediction - the clock stays exact and never steps back */
			const int64_t drop = (int64_t)ceil((double)-dev * s->rate / 1e6 - 1e-6);

			mp_mutex_lock(s->m);
			s->st.dropped_frames += drop < frames ? drop : frames;
			mp_mutex_unlock(s->m);
			if (drop >= frames) {
				mp_mutex_unlock(s->wm);
				return frames;          /* all of it was heard already: taken */
			}
			pcm += (size_t)drop * s->ch;
			frames -= (int)drop;
			taken = (int)drop;
			add_anchor(s, s->in_total, pts_us + (int64_t)llround((double)drop * 1e6 / s->rate));
		}
	}
	if (s->gap_on) {
		int64_t need = (int64_t)llround((double)(s->gap_to - predicted_pts(s)) * s->rate / 1e6);

		while (need > 0) {
			n = room_in(s);
			if (n > need)
				n = (int)need;
			if (n <= 0) {
				mp_mutex_unlock(s->wm);
				return taken;           /* the rest of the silence on the next call */
			}
			push(s, NULL, n);
			mp_mutex_lock(s->m);
			s->st.silence_frames += n;
			mp_mutex_unlock(s->m);
			need -= n;
		}
		s->gap_on = 0;
		add_anchor(s, s->in_total, s->gap_to);   /* the data plays at its own time stamp exactly */
	}
	n = room_in(s);
	if (n > frames)
		n = frames;
	if (n > 0) {
		push(s, pcm, n);
		taken += n;
	}
	mp_mutex_unlock(s->wm);
	return taken;
}

int mp_astream_room(const mp_astream *s)
{
	mp_astream *w = (mp_astream *)s;    /* (the locks are not part of the stream's visible state) */
	int64_t freef;

	if (!s)
		return 0;
	mp_mutex_lock(w->m);
	freef = RING - (s->wpos - s->rpos) - s->tail_reserve;
	mp_mutex_unlock(w->m);
	/* the resampler takes at least floor(free x rate / 48000) frames for free output frames (audio_int.h) */
	return freef > 0 ? (int)(freef * s->rate / MP_AUDIO_RATE) : 0;
}

/* ---- the mixer's side ------------------------------------------------------------------------------------------- */

void mp_astream_mix_(mp_astream *s, float *acc, int frames, int64_t play_time_us, float g0, float g1)
{
	int64_t avail;
	int n = 0, fade = 0, i, at, part, done;
	blocknote *b;

	mp_mutex_lock(s->m);
	avail = s->wpos - s->rpos;
	if (s->paused) {
		if (!s->quiet) {                /* the first block after pause: what is queued fades out */
			n = avail < frames ? (int)avail : frames;
			fade = -1;
			s->quiet = 1;
		}
	} else {
		/* the real frames run out: the provisional tail (the resampler's last frames as if silence followed), whose
		   frames are the stream's once played */
		if (avail < frames && s->tail_n > 0) {
			const int more = frames - avail < s->tail_n ? frames - (int)avail : s->tail_n;

			s->wpos += more;
			s->tail_n -= more;
			avail += more;
		}
		n = avail < frames ? (int)avail : frames;
		if (n > 0 && s->quiet) {        /* (re)starting: fade in */
			fade = 1;
			s->quiet = 0;
		}
		if (n < frames && !s->quiet) {  /* ran dry while sounding */
			s->st.starved_blocks++;
			s->quiet = 1;
		}
	}
	/* add n frames from rpos, gain ramped from g0 to g1 over the block and faded where it (re)starts or stops */
	at = (int)(s->rpos % RING);
	done = 0;
	while (done < n) {
		const float *src = s->ring + 2 * at;

		part = RING - at < n - done ? RING - at : n - done;
		if (!fade && g0 == g1) {
			if (g0 == 1.0f)
				for (i = 0; i < part; i++) {
					acc[2 * (done + i)] += src[2 * i];
					acc[2 * (done + i) + 1] += src[2 * i + 1];
				}
			else
				for (i = 0; i < part; i++) {
					acc[2 * (done + i)] += src[2 * i] * g0;
					acc[2 * (done + i) + 1] += src[2 * i + 1] * g0;
				}
		} else {
			for (i = 0; i < part; i++) {
				const int k = done + i;
				float g = g0 + (g1 - g0) * ((float)k / frames);

				if (fade > 0)
					g *= (float)(k + 1) / n;
				else if (fade < 0)
					g *= (float)(n - 1 - k) / n;
				acc[2 * k] += src[2 * i] * g;
				acc[2 * k + 1] += src[2 * i + 1] * g;
			}
		}
		done += part;
		at = 0;
	}
	b = &s->blk[s->blk_next];
	b->t = play_time_us;
	b->j0 = s->rpos;
	b->n = n;
	s->blk_next = (s->blk_next + 1) % NBLOCK;
	if (s->blk_n < NBLOCK)
		s->blk_n++;
	s->rpos += n;
	s->st.frames_out += n;
	mp_mutex_unlock(s->m);
}

/* ---- the clock -------------------------------------------------------------------------------------------------- */

/* the output frame heard at `now` (fractional), or -1 when no note says; m held */
static double heard_frame(const mp_astream *s, int64_t now)
{
	int i;

	for (i = 0; i < s->blk_n; i++) {
		const int idx = (s->blk_next - 1 - i + 2 * NBLOCK) % NBLOCK;
		const blocknote *b = &s->blk[idx];
		double e;

		if (b->t > now)
			continue;
		e = (double)(now - b->t) * MP_AUDIO_RATE / 1e6;
		if (e < b->n)
			return (double)b->j0 + e;
		if (i == 0 && b->n > 0 && !s->paused) {
			/* past the newest note while sounding: the device goes on with what the ring holds */
			double more = e - b->n;
			const double avail = (double)(s->wpos - s->rpos + s->tail_n);

			if (more > avail)
				more = avail;
			return (double)b->j0 + b->n + more;
		}
		return (double)(b->j0 + b->n);
	}
	return -1.0;
}

int64_t mp_astream_clock_us(const mp_astream *s, int64_t now)
{
	mp_astream *w = (mp_astream *)s;
	double j, x, pts;
	int i;

	if (!s)
		return -1;
	mp_mutex_lock(w->m);
	j = heard_frame(s, now);
	if (j < 0 || j <= (double)s->epoch_pos || s->anc_n == 0) {
		mp_mutex_unlock(w->m);
		return -1;
	}
	x = (j - (double)s->epoch_pos) * s->rate / MP_AUDIO_RATE - s->delay_in;
	if (x < 0) {
		mp_mutex_unlock(w->m);
		return -1;                      /* the resampler's run-in before the first frame */
	}
	if (x > (double)s->in_pub)
		x = (double)s->in_pub;          /* (the tail's last output frame reaches up to a frame past the end) */
	/* the newest anchor at or before x (the oldest kept one if x lies before all of them) */
	for (i = s->anc_n - 1; i > 0; i--)
		if ((double)s->anc[(s->anc_first + i) % NANCHOR].n0 <= x)
			break;
	{
		const anchor *a = &s->anc[(s->anc_first + i) % NANCHOR];

		pts = (double)a->pts + (x - (double)a->n0) * 1e6 / s->rate;
	}
	mp_mutex_unlock(w->m);
	return (int64_t)llround(pts);
}

int64_t mp_astream_queued_us(const mp_astream *s)
{
	mp_astream *w = (mp_astream *)s;
	const int64_t now = mp_time_us();
	double frames;
	int i;

	if (!s)
		return 0;
	mp_mutex_lock(w->m);
	frames = (double)(s->wpos - s->rpos + s->tail_n);
	for (i = 0; i < s->blk_n; i++) {   /* frames handed to the device and not heard yet */
		const blocknote *b = &s->blk[(s->blk_next - 1 - i + 2 * NBLOCK) % NBLOCK];
		const double e = (double)(now - b->t) * MP_AUDIO_RATE / 1e6;

		if (e >= b->n)
			break;                      /* (older notes are heard too) */
		frames += e <= 0 ? b->n : b->n - e;
	}
	mp_mutex_unlock(w->m);
	return (int64_t)(frames * 1e6 / MP_AUDIO_RATE);
}

void mp_astream_pause(mp_astream *s, int on)
{
	if (!s)
		return;
	mp_mutex_lock(s->m);
	s->paused = on != 0;
	mp_mutex_unlock(s->m);
}

void mp_astream_flush(mp_astream *s)
{
	if (!s)
		return;
	mp_mutex_lock(s->wm);
	mp_mutex_lock(s->m);
	s->rpos = s->wpos;
	s->epoch_pos = s->wpos;
	s->anc_first = s->anc_n = 0;
	s->quiet = 1;
	s->tail_n = 0;
	s->in_pub = 0;
	mp_mutex_unlock(s->m);
	s->wpos_w = s->wpos;                /* (the mixer may have played a tail past the writer's own count) */
	s->timeline = 0;
	s->in_total = 0;
	s->gap_on = 0;
	s->last_n0 = s->last_pts = 0;
	if (s->rs)
		mp_rs_reset(s->rs);
	mp_mutex_unlock(s->wm);
}

void mp_astream_stats_get(const mp_astream *s, mp_astream_stats *st)
{
	mp_astream *w = (mp_astream *)s;

	if (!st)
		return;
	memset(st, 0, sizeof(*st));
	if (!s)
		return;
	mp_mutex_lock(w->m);
	*st = s->st;
	mp_mutex_unlock(w->m);
}

/* ---- open / close ----------------------------------------------------------------------------------------------- */

static void free_stream(mp_astream *s)
{
	if (!s)
		return;
	mp_rs_free(s->rs);
	free(s->ring);
	free(s->tmp);
	if (s->wm)
		mp_mutex_free(s->wm);
	if (s->m)
		mp_mutex_free(s->m);
	free(s);
}

mp_astream *mp_astream_open(int rate, int channels)
{
	mp_astream *s;

	if (rate < 8000 || rate > 96000 || channels < 1 || channels > 2) {
		mp_log("audio: stream of %d Hz, %d channels refused (8000 - 96000 Hz, 1 or 2 channels)", rate, channels);
		return NULL;
	}
	if (!mp_mixer_running_()) {
		mp_log("audio: no sound device (mp_audio_init): the stream is not opened");
		return NULL;
	}
	s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->rate = rate;
	s->ch = channels;
	s->ring = calloc((size_t)RING * 2, sizeof(float));
	s->tmp = malloc((size_t)TMP_OUT * 2 * sizeof(float));
	s->wm = mp_mutex_new();
	s->m = mp_mutex_new();
	if (rate != MP_AUDIO_RATE) {
		s->rs = mp_rs_new(rate, channels);
		s->delay_in = mp_rs_delay_in(s->rs);
		s->tail_reserve = mp_rs_tail_max(s->rs) + 1;
	}
	if (!s->ring || !s->tmp || !s->wm || !s->m || (rate != MP_AUDIO_RATE && !s->rs)) {
		mp_log("audio: no memory for a stream");
		free_stream(s);
		return NULL;
	}
	s->quiet = 1;
	if (mp_mixer_attach_(s) != 0) {
		mp_log("audio: a stream is open already");
		free_stream(s);
		return NULL;
	}
	return s;
}

void mp_astream_close(mp_astream *s)
{
	if (!s)
		return;
	mp_mixer_detach_(s);                /* (the audio thread does not touch it after this) */
	free_stream(s);
}
