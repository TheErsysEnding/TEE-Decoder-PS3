/* player.c - TEE Media Player PS3: playback of one file (mp_player.h), leaf 1.6.

   Threads:
     reader (MP_PRIO_READER)   opens the video decoder (mp_vdec_open takes a while: the SPEs start, the picture memory
                               is allocated), then reads the file: video packets into the decoder (mp_vdec_feed; "not
                               now" - the decoder's input is full - keeps the packet and waits a few ms, doubling up to
                               16 ms, 50 ms while paused), sound packets into the sound queue (about 1 s, 512 KB at
                               most; a full queue keeps the packet the same way). It also does the work of a seek.
     sound (MP_PRIO_READER)    takes the queue's packets, decodes them (mp_adec) and writes the PCM into the stream
                               (mp_astream) with its time stamp: pkt pts + mp_adec_skipped * 1e6 / rate (the demuxer
                               has the codec delay off the pts already; the samples skipped are Opus's pre-skip and its
                               80 ms run-in after a seek, AAC's first frame); samples before the epoch's start (0 after
                               the open: the priming; the target after a seek) are dropped, and so are those after a
                               packet's duration where it is shorter than what the packet decoded to (the end trim:
                               Ogg Opus's last granule, MP3's padding - where the stream's durations prove exact, see
                               audio_main); a partial write goes on with
                               pts + taken * 1e6 / rate once there is room. A jump of the time stamps by more than 2 s
                               starts the stream anew (flush) instead of filling the gap with silence.
     UI (the caller)           mp_player_frame once a display frame: the pictures (mp_vdec_get / release - the only
                               thread that takes and gives them back), the clock, the renderer's memory registration.
   One mutex (m) guards the shared state, two conds wait on it: rc (the reader) and ac (the sound thread). No thread
   waits without a time limit except for an event that is always signalled (quit, a seek, a packet, room).

   The clock. Three modes: none (before the first picture after the open or a seek), system (sys_pts at sys_t, running
   with mp_time_us; standing while paused) and audio (mp_astream_clock_us: the sample heard). The first picture after
   the open or a seek is shown at once and the system clock starts at its pts; the sound stream stays paused (a gate)
   until the clock reaches its first sample (minus the output's latency), then it is let out and, once its clock says
   something, it leads; the system clock follows it every frame so that it can take over without a jump. The system
   clock leads again when the sound is over (the video goes on to its end), and when the sound stalls for a second while
   a picture waits for it (a file whose sound lies far behind its video, or whose sound ends or pauses long before its
   picture: the stream starts anew at the clock with the next sound packet - better a gap than a standstill; until then
   the gate stays shut). Without sound the system clock waits (stands) when the next picture is late and not there:
   no picture is dropped for a slow decoder then (BUFFERING - only while the system clock leads).

   The pictures. The player holds at most three decoder pictures: `prev` (on screen until the frame after the next -
   mp_render.h: a picture stays unchanged until the frame that drew it is on screen; it is given back at the next call),
   `shown` (what mp_player_frame returns) and `next` (the next one in presentation order, taken to see its pts). Each
   frame the picture due when the frame reaches the screen is shown: the latest with pts <= clock(display time) + half a
   refresh period, with a hysteresis of 2 ms that keeps the cadence (a picture shown for the frames its duration asks
   advances a little early, one shown for fewer a little late) - so the clock jitter of a matched frame rate cannot make
   a picture stand twice and the next one fall out. A picture whose successor is due as well is released without being
   shown and counted (dropped). TEE VP9 gets the clock every frame (it leaves out frames no other frame refers to that
   would come too late: tvp9_skip_before(clock + 100 ms)); those count as dropped too.

   A seek (any thread; a seek that comes while one is under way only moves its target): the reader stops and copies
   the picture on screen into a still (at most 1280 x 720, a buffer of its own registered with the renderer); the UI
   thread shows the still and gives every decoder picture back (the one on screen one frame later); then the reader
   flushes the decoder and the stream, resets the sound decoder, empties the queue, mp_demux_seek(target) (the key
   frame at or before it) and mp_vdec_skip_before(target) (the pictures before the target are decoded, not shown),
   and reads on; the state is SEEKING until the first picture at or after the target is on screen.

   The end: after the reader's end of file the decoder gives its last pictures; the state is ENDED once the last
   picture has had its time and the sound is over (at most 1 s more). Errors (no decoder, a decoder that stops, a file
   that cannot be read from the start): FAILED with mp_player_error, silent at once; a read error later ends the file
   there. Pause and close silence the stream in every state; close waits for the renderer to be done with the picture
   memory (unregister) before it gives the pictures back to the decoder.

   "dropped" counts since the open and never goes down: the player's pictures released unseen plus TEE VP9's skipped
   frames (counted from each stretch's first picture on, banked before a seek's flush resets the decoder's count).

   V0.0.2 (leaf 2.3): sound only (music). A file without a video track the player can decode - none, or one of a codec,
   profile or size it does not decode - but with a sound it decodes (Opus, AAC, PCM) plays as sound only: no video
   decoder, no SPE, no picture memory (the picture block kept from a video before goes back to the system), no still;
   mp_player_frame always returns NULL. The reader feeds the sound queue alone (no time limit on it then - the bytes and
   entries bound it: the more read ahead, the less a slow disk is heard), the sound thread decodes into the stream. The
   stream is let out (the gate) once SND_START_US of it are queued or all of it is written, never while paused or
   seeking; the clock is the sound heard (mp_astream_clock_us), the position the last sample heard. The state comes
   from the stream, worked out whenever the UI asks (mp_player_status_get as well as mp_player_frame - a music player
   that shows no picture may ask for none): OPENING until the first sample is heard (or, paused, until it is ready),
   BUFFERING while the stream has run dry before the end, ENDED once the file is read, every packet decoded and the
   last sample heard. A seek: the reader alone (no pictures to give back) - the stream stopped and flushed, the
   demuxer SND_PREROLL_US before the target (Opus's 80 ms run-in after a reset, AAC's dropped first frame and a packet
   that spans the target lie before it), the samples before the target dropped, so that the first sample heard is the
   target's; a target that brings the demuxer to the file's start opens the sound decoder anew instead of resetting it
   (the stream's own start - pre-skip, priming - as at the open). A jump of the time stamps restarts the stream as
   with video, dropping nothing. The tags (mp_demux_tag: TITLE, ARTIST, ALBUM; the title else the container's) are
   read at the open, for every file. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_audio.h"
#include "mp_demux.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "mp_video.h"
#include "playback_int.h"

#define AQ_BYTES      (1024 * 1024)       /* the sound packet queue: bytes, packets, time (the time: with a picture) */
#define AQ_N          512
#define AQ_SPAN_US    1000000
#define APKT_MAX      (256 * 1024)        /* the largest sound packet taken (PCM: the demuxers cut 4096 frames a
                                             packet - 8 channels of 64 bits are 256 KB; FLAC's blocks are smaller) */
#define SND_START_US  250000              /* sound only: queued before the stream is let out */
#define SND_PREROLL_US 200000             /* sound only: a seek reads from this long before its target */
#define STILL_W       1280                /* the still of a seek */
#define STILL_H       720
#define STILL_BYTES   (STILL_W * STILL_H + 2 * (STILL_W / 2) * (STILL_H / 2))
#define PERIOD_DEF    16683               /* 59.94 Hz until the display times say */
#define HYST_US       2000                /* the cadence's hysteresis (at most 1/8 of a refresh period) */
#define STALL_US      1000000             /* the sound's clock stood this long while a picture waited for it */
#define JUMP_US       2000000             /* a jump of the sound's time stamps that restarts its stream */
#define RESYNC_US     100000              /* the sound restarted that far ahead of the clock */
#define END_EXTRA_US  1000000             /* the sound may go on this long after the last picture */
#define READY_SOUND_US 250000             /* (test hook) the sound queued that counts as "well ahead" */
#define GETS          128
#define WAIT_MAX_US   16000
#define WAIT_PAUSED_US 50000

typedef struct {
	int64_t pts, dur;
	uint32_t off;
	int len;
} aq_ent;

typedef struct {
	mp_vframe f;
	int valid;
	int still;                            /* the seek's still (not a decoder picture) */
	int64_t since;                        /* prev: the call at which it left the screen */
} pslot;

enum { SK_NONE = 0, SK_STOP, SK_RELEASE, SK_WORK };

struct mp_player {
	char path[1024];
	mp_demux *dmx;
	const mp_track *vt, *at;              /* (vt NULL when sound only) */
	int vi, ai;
	int max_w, max_h, can_seek;
	int64_t frame_us;
	char audio_note[96];
	/* V0.0.2 */
	int sound_only;                       /* no video track it decodes: the sound alone (no decoder, no SPE) */
	char video_note[96];                  /* sound only: why the file's video track is not played ("" without one) */
	char title[128], artist[128], album[128];   /* the tags, read at the open */
	int64_t snd_pos;                      /* sound only: the position - the last sample heard, the start, a seek's target */
	int64_t a_fed_end;                    /* sound only: the end of the last sound packet queued (buffered_us) */
	/* sound */
	mp_adec *adec;
	mp_astream *as;
	int a_rate, a_ch;
	int64_t a_lat;
	float *pcm;
	uint8_t *apkt;
	uint8_t *aq;
	aq_ent aqe[AQ_N];
	int aq_first, aq_n;
	uint32_t aq_w;
	/* threads */
	mp_mutex *m;
	mp_cond *rc, *ac;
	mp_thread *reader, *audio;
	int quit;
	mp_vdec *vdec;                        /* set by the reader once open */
	/* the renderer (UI thread) */
	int mem_reg, mem_id, still_reg, still_id;
	uint8_t *still_raw, *still_buf;
	mp_vframe still_f;
	int still_have;
	int64_t still_free_call;              /* the still may be written again from this call on (the RSX is done) */
	/* pictures (UI thread, under m; the reader reads `shown` while sk == SK_STOP) */
	pslot prev, shown, next;
	int64_t calls, last_t, period;
	int shown_calls;
	int64_t last_dur;
	/* state */
	int failed;
	char err[256];
	int paused, first_shown, video_eos, ended, reader_eof, audio_done;
	int audio_park, audio_parked, reader_parked;
	int reader_stuck;                     /* the reader waits for room in the decoder (3 tries and more in a row) */
	int test_hold_v, test_hold_a;         /* (tests) no picture taken / no sound decoded: mp_player_test_hold */
	/* seek */
	int sk, sk_new;
	int64_t sk_target, sk_wait;
	/* clock */
	int clk;
	int64_t sys_pts, sys_t;
	int sys_stand, buffering;
	int gate, a_epoch, a_resync, resyncs;
	int64_t a_first, a_drop, a_last_clock, a_last_move;
	int64_t a_written;                    /* (tests) frames the sound thread wrote into the stream since the open */
	int64_t select_clock;                 /* (tests) the clock the last frame's pictures were chosen by */
	/* statistics: pictures not shown since the open - the player's own (dropped), the decoder's (TEE VP9's skipped
	   frames: its count since its open or flush - skip_base at the stretch's first picture, -1 while none is on screen;
	   skip_acc the stretches before the last seek) */
	int dropped, skip_acc, skip_base;
	int64_t av_offset, fed_max, taken, shown_n;
	int64_t gets[GETS];
	int gets_i;
};

static void fail(mp_player *p, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* with m held */
static void fail(mp_player *p, const char *fmt, ...)
{
	va_list ap;

	if (p->failed)
		return;
	va_start(ap, fmt);
	vsnprintf(p->err, sizeof(p->err), fmt, ap);
	va_end(ap);
	p->failed = 1;
	if (p->as)
		mp_astream_pause(p->as, 1);      /* (a failed player is silent: no picture goes on with the sound) */
	mp_log("player: failed: %s", p->err);
	mp_cond_broadcast(p->rc);
	mp_cond_broadcast(p->ac);
}

static int64_t us_of_frames(int64_t frames, int rate)
{
	return (int64_t)llround((double)frames * 1e6 / (double)rate);
}

/* "-12.345": a time in seconds with milliseconds, integers only - for the log lines of the player's own threads (the
   reader, the sound thread): newlib keeps a thread's state of a %f conversion after the thread ends (TEE VP9's lesson,
   TEE-VP9-INTEGRATION.md 0.4.0), and these threads end with every file. buf: SECS bytes */
#define SECS 32
static const char *secs(char *buf, int64_t us)
{
	const unsigned long long a = us == INT64_MIN ? 0 : us < 0 ? (unsigned long long)-(us + 1) + 1 : (unsigned long long)us;
	const unsigned long long ms = (a + 500) / 1000;

	snprintf(buf, SECS, "%s%llu.%03llu", us < 0 && ms ? "-" : "", ms / 1000, ms % 1000);
	return buf;
}

/* ---- the sound packet queue (m) --------------------------------------------------------------------------------- */
static void aq_clear(mp_player *p)
{
	p->aq_first = p->aq_n = 0;
	p->aq_w = 0;
}

/* where n bytes fit contiguously, or -1 */
static int64_t aq_room(const mp_player *p, uint32_t n)
{
	uint32_t r;

	if (p->aq_n == 0)
		return n <= AQ_BYTES ? 0 : -1;
	if (p->aq_n >= AQ_N)
		return -1;
	r = p->aqe[p->aq_first].off;
	if (p->aq_w >= r) {
		if (AQ_BYTES - p->aq_w >= n)
			return p->aq_w;
		return r > n ? 0 : -1;
	}
	return r - p->aq_w > n ? (int64_t)p->aq_w : -1;
}

/* 1 taken (or dropped: too large), 0 full */
static int aq_push(mp_player *p, const mp_packet *pk)
{
	aq_ent *e;
	int64_t at;

	if (pk->size <= 0 || pk->size > APKT_MAX) {
		mp_log("player: a sound packet of %d bytes - dropped", pk->size);
		return 1;
	}
	if (p->aq_n > 0 && p->first_shown && !p->sound_only) {   /* (before the first picture only the bytes limit: a
	                                             file whose sound lies far ahead of its video must still reach that
	                                             picture; sound only: the bytes and entries alone - read ahead) */
		const aq_ent *f = &p->aqe[p->aq_first], *l = &p->aqe[(p->aq_first + p->aq_n - 1) % AQ_N];

		if (f->pts != INT64_MIN && l->pts != INT64_MIN && l->pts + l->dur - f->pts >= AQ_SPAN_US)
			return 0;
	}
	at = aq_room(p, (uint32_t)pk->size);
	if (at < 0)
		return 0;
	if (p->aq_n == 0)
		p->aq_first = 0;
	e = &p->aqe[(p->aq_first + p->aq_n) % AQ_N];
	memcpy(p->aq + at, pk->data, (size_t)pk->size);
	e->off = (uint32_t)at;
	e->len = pk->size;
	e->pts = pk->pts_us;
	e->dur = pk->duration_us > 0 ? pk->duration_us : 0;
	p->aq_w = (uint32_t)at + (uint32_t)pk->size;
	p->aq_n++;
	return 1;
}

/* the first packet out: its bytes into dst, its pts and duration (0: unknown); *next_pts the pts of the packet after
   it in the queue (INT64_MIN: none queued, or none known) */
static int aq_pop(mp_player *p, uint8_t *dst, int64_t *pts, int64_t *dur, int64_t *next_pts)
{
	const aq_ent *e = &p->aqe[p->aq_first];
	const int len = e->len;

	memcpy(dst, p->aq + e->off, (size_t)len);
	*pts = e->pts;
	*dur = e->dur;
	*next_pts = p->aq_n > 1 ? p->aqe[(p->aq_first + 1) % AQ_N].pts : INT64_MIN;
	p->aq_first = (p->aq_first + 1) % AQ_N;
	if (--p->aq_n == 0)
		aq_clear(p);
	return len;
}

static int64_t aq_span(const mp_player *p)
{
	const aq_ent *f, *l;

	if (p->aq_n == 0)
		return 0;
	f = &p->aqe[p->aq_first];
	l = &p->aqe[(p->aq_first + p->aq_n - 1) % AQ_N];
	return f->pts != INT64_MIN && l->pts != INT64_MIN ? l->pts + l->dur - f->pts : 0;
}

/* ---- the clock (m) ---------------------------------------------------------------------------------------------- */
static int64_t clock_at(mp_player *p, int64_t t)
{
	if (p->sound_only) {                 /* the sound heard; while its stream says nothing (a restart) the last heard */
		const int64_t c = p->clk == MP_CLK_AUDIO ? mp_astream_clock_us(p->as, t) : -1;

		return c >= 0 ? c : p->clk == MP_CLK_NONE ? INT64_MIN : p->snd_pos;
	}
	if (p->paused && p->clk != MP_CLK_NONE)
		return p->sys_pts;               /* (stands where it was at the pause: the sound's clock read at a display time
		                                    ahead falls back when its stream stops - the picture must not move) */
	if (p->clk == MP_CLK_AUDIO) {
		const int64_t c = mp_astream_clock_us(p->as, t);

		if (c >= 0)
			return c;
	}
	if (p->clk == MP_CLK_NONE)
		return INT64_MIN;
	return p->paused || p->sys_stand ? p->sys_pts : p->sys_pts + (t - p->sys_t);
}

/* ---- pictures (UI thread, m held) ---------------------------------------------------------------------------------- */
static void release_slot(mp_player *p, pslot *s)
{
	if (s->valid && !s->still) {
		mp_vdec_release(p->vdec, &s->f);
		if (!p->reader_eof)
			mp_cond_signal(p->rc);       /* (the decoder may take input again: the reader tries at once) */
	}
	s->valid = 0;
	s->still = 0;
}

static int decoder_held(const mp_player *p)
{
	return (p->prev.valid && !p->prev.still) || (p->shown.valid && !p->shown.still) || p->next.valid;
}

/* the picture on screen leaves it: kept as `prev` until the next call */
static void retire_shown(mp_player *p)
{
	if (p->prev.valid)
		release_slot(p, &p->prev);       /* (left the screen at an earlier call) */
	if (p->shown.valid && !p->shown.still) {
		p->prev = p->shown;
		p->prev.since = p->calls;
	} else if (p->shown.valid)
		p->still_free_call = p->calls + 1;   /* (the still's last frame is on screen at the next call) */
	p->shown.valid = 0;
	p->shown.still = 0;
}

/* `next` from the decoder: 1 there, 0 not yet, -1 the end, -2 failed */
static int take_next(mp_player *p)
{
	int r;

	if (p->next.valid)
		return 1;
	if (p->video_eos)
		return -1;
	if (!p->vdec || p->failed)
		return -2;
	if (p->test_hold_v)
		return 0;
	r = mp_vdec_get(p->vdec, &p->next.f);
	if (r == 1) {
		p->next.valid = 1;
		p->next.still = 0;
		p->taken++;
		p->gets[p->gets_i++ % GETS] = mp_time_us();
		if (p->next.f.pts_us == INT64_MIN)   /* (a stream without time stamps here: one frame after the last) */
			p->next.f.pts_us = (p->shown.valid ? p->shown.f.pts_us : 0) + p->frame_us;
		return 1;
	}
	if (r == -1) {
		p->video_eos = 1;
		return -1;
	}
	if (r < -1) {
		const char *e = mp_vdec_error(p->vdec);

		fail(p, "Decoder: %s", e ? e : "Fehler");
		return -2;
	}
	return 0;
}

/* `next` goes on screen */
static void show_next(mp_player *p, int replace_unseen)
{
	if (replace_unseen) {                 /* shown never reached the screen: dropped */
		release_slot(p, &p->shown);
		p->dropped++;
	} else
		retire_shown(p);
	if (p->prev.valid && !p->prev.still && p->next.valid && p->prev.f.pts_us < p->next.f.pts_us &&
	    p->next.f.pts_us - p->prev.f.pts_us < 1000000)
		p->last_dur = p->next.f.pts_us - p->prev.f.pts_us;
	p->shown = p->next;
	p->next.valid = 0;
	p->shown_calls = 0;
	p->shown_n++;
}

/* the still of a seek: the picture on screen, scaled down to at most STILL_W x STILL_H by point sampling (the reader
   thread, while the UI thread holds the picture) */
static int still_copy(mp_player *p, const mp_vframe *src)
{
	const mp_video_planes *s = &src->planes;
	int k = 1, w, h, cw, ch, x, y, sy, sc;
	uint8_t *dy, *du, *dv;

	if (!p->still_buf || !s->y || !s->u || !s->v || s->width <= 0 || s->height <= 0)
		return -1;
	while ((s->width + k - 1) / k > STILL_W || (s->height + k - 1) / k > STILL_H)
		k++;
	w = s->width / k;
	h = s->height / k;
	if (w < 1 || h < 1)
		return -1;
	cw = (w + 1) / 2;
	ch = (h + 1) / 2;
	sy = (w + 15) & ~15;
	sc = (cw + 15) & ~15;
	dy = p->still_buf;
	du = dy + (size_t)sy * (size_t)h;
	dv = du + (size_t)sc * (size_t)ch;
	for (y = 0; y < h; y++) {
		const uint8_t *r = s->y + (size_t)y * (size_t)k * (size_t)s->stride_y;
		uint8_t *d = dy + (size_t)y * (size_t)sy;

		if (k == 1)
			memcpy(d, r, (size_t)w);
		else
			for (x = 0; x < w; x++)
				d[x] = r[(size_t)x * (size_t)k];
	}
	for (y = 0; y < ch; y++) {
		const size_t ro = (size_t)y * (size_t)k * (size_t)s->stride_c;
		uint8_t *a = du + (size_t)y * (size_t)sc, *b = dv + (size_t)y * (size_t)sc;

		if (k == 1) {
			memcpy(a, s->u + ro, (size_t)cw);
			memcpy(b, s->v + ro, (size_t)cw);
		} else
			for (x = 0; x < cw; x++) {
				a[x] = s->u[ro + (size_t)x * (size_t)k];
				b[x] = s->v[ro + (size_t)x * (size_t)k];
			}
	}
	memset(&p->still_f, 0, sizeof(p->still_f));
	p->still_f.planes.y = dy;
	p->still_f.planes.u = du;
	p->still_f.planes.v = dv;
	p->still_f.planes.stride_y = sy;
	p->still_f.planes.stride_c = sc;
	p->still_f.planes.width = w;
	p->still_f.planes.height = h;
	p->still_f.planes.full_range = s->full_range;
	p->still_f.planes.bt601 = s->bt601;
	p->still_f.pts_us = src->pts_us;
	p->still_f.key = src->key;
	p->still_f.index = src->index;
	return 0;
}

/* ---- statistics (m) ---------------------------------------------------------------------------------------------- */
/* the decoder's drops since the stretch's first picture (none before it: the frames before a seek's target are
   skipped by design) */
static int skip_now(mp_player *p)
{
	int n;

	if (!p->vdec || p->skip_base < 0)
		return 0;
	n = vdec_decoder_skipped(p->vdec) - p->skip_base;
	return n > 0 ? n : 0;
}

/* every picture not shown since the open, the player's and the decoder's: it never goes down */
static int dropped_total(mp_player *p)
{
	return p->dropped + p->skip_acc + skip_now(p);
}

/* ---- the reader -------------------------------------------------------------------------------------------------- */
/* sound only, a seek that reads from the file's start: the sound decoder opened anew, so that the stream's own start
   (Opus's pre-skip, AAC's priming) is handled as at the open - after mp_adec_reset Opus would drop its 80 ms run-in
   of the first packets, the file's first 80 ms. The sound thread is parked (a seek's work). 0, or -1: the old decoder
   stays (then reset) */
static int adec_restart(mp_player *p)
{
	mp_adec *n = mp_adec_open(p->at->codec, p->at->extradata, p->at->extradata_len, p->at->sample_rate,
	                          p->at->channels);

	if (!n || mp_adec_rate(n) != p->a_rate || mp_adec_channels(n) != p->a_ch) {
		mp_adec_close(n);
		return -1;
	}
	mp_adec_close(p->adec);
	p->adec = n;
	return 0;
}

static int do_seek(mp_player *p, int64_t target)
{
	int64_t at = target;
	int r, fresh = 0;
	char s1[SECS], s2[SECS];

	secs(s2, target);

	/* the state first: the gate shut and the clock stopped before the stream is stopped - an un-pause meanwhile
	   (mp_player_pause lets out a stream whose gate is open) cannot start the flushed stream again, however long
	   mp_demux_seek takes; the decoder's drops so far go into the total before mp_vdec_flush resets its count */
	mp_mutex_lock(p->m);
	p->skip_acc += skip_now(p);
	p->skip_base = -1;
	aq_clear(p);
	p->a_epoch++;
	p->a_first = INT64_MIN;
	p->a_drop = target;
	p->a_resync = 0;
	p->gate = 0;
	p->clk = MP_CLK_NONE;
	p->sys_stand = p->buffering = 0;
	p->first_shown = p->video_eos = p->ended = p->reader_eof = p->audio_done = 0;
	p->fed_max = INT64_MIN;
	p->a_fed_end = INT64_MIN;
	p->snd_pos = target;
	mp_mutex_unlock(p->m);
	if (p->vdec && mp_vdec_flush(p->vdec) < 0) {
		const char *e = mp_vdec_error(p->vdec);

		mp_mutex_lock(p->m);
		fail(p, "Decoder: %s", e ? e : "Neustart nach dem Springen misslang");
		mp_mutex_unlock(p->m);
		return -1;
	}
	if (p->as) {
		mp_astream_pause(p->as, 1);
		mp_astream_flush(p->as);
	}
	/* sound only: read from SND_PREROLL_US before the target (the run-in and a packet that spans the target lie before
	   it). Near the start that is a time before 0: the demuxers then go to the file's first packet - the priming one
	   (AAC's first packet lies a frame before 0, and the decoder drops what it decodes from its first packet) - and the
	   decoder starts as at the open */
	if (p->sound_only)
		at = target - SND_PREROLL_US;
	if (p->sound_only && at <= 0)
		fresh = adec_restart(p) == 0;
	if (p->adec && !fresh)
		mp_adec_reset(p->adec);
	r = mp_demux_seek(p->dmx, at);
	if (r < 0 && at < 0)                  /* (a demuxer that takes no time before the start: its start) */
		r = mp_demux_seek(p->dmx, 0);
	if (r < 0) {
		mp_mutex_lock(p->m);
		fail(p, "Springen nicht möglich: %s", mp_demux_error(p->dmx)[0] ? mp_demux_error(p->dmx) : "Lesefehler");
		mp_mutex_unlock(p->m);
	}
	if (r == 0)
		mp_vdec_skip_before(p->vdec, target);
	if (p->sound_only)
		mp_log("player: seek to %s s: %s (read from %s s)", s2, r != 0 ? "failed" : fresh ?
		       "the sound starts anew from the file's start, its decoder opened again" : "the sound starts anew",
		       secs(s1, at));
	else
		mp_log("player: seek to %s s: %s", s2, r == 0 ? "the decoder and the sound start anew" : "failed");
	return r;
}

static void reader_main(void *arg)
{
	mp_player *p = arg;
	char err[256];
	mp_packet pk;
	mp_vdec *v = NULL;
	int have = 0, eof = 0, fed = 0, refused = 0;
	int64_t wait_us = 1000;

	err[0] = 0;
	if (!p->sound_only) {                 /* (sound only: no decoder, no SPE) */
		v = mp_vdec_open(p->vt, p->max_w, p->max_h, err, (int)sizeof(err));
		mp_mutex_lock(p->m);
		if (!v)
			fail(p, "%s", err[0] ? err : "Decoder startet nicht");
		p->vdec = v;
		mp_mutex_unlock(p->m);
		if (!v)
			return;
	}
	memset(&pk, 0, sizeof(pk));
	for (;;) {
		int progress = 0;

		mp_mutex_lock(p->m);
		if (p->quit) {
			mp_mutex_unlock(p->m);
			break;
		}
		if (p->sk == SK_STOP) {          /* a seek: stop, the still for the UI */
			mp_vframe src;
			const int copy = p->shown.valid && !p->shown.still;
			int ok = 0;

			have = 0;
			if (copy && p->calls < p->still_free_call) {
				mp_cond_wait(p->rc, p->m, 5000);   /* (the still is on screen still: one frame) */
				mp_mutex_unlock(p->m);
				continue;
			}
			if (copy)
				src = p->shown.f;
			p->reader_parked = 1;
			mp_mutex_unlock(p->m);
			if (copy)
				ok = still_copy(p, &src) == 0;
			mp_mutex_lock(p->m);
			if (copy)
				p->still_have = ok;
			if (p->sk == SK_STOP)
				p->sk = SK_RELEASE;
			mp_mutex_unlock(p->m);
			continue;
		}
		if (p->sk == SK_RELEASE) {       /* the UI thread gives the pictures back */
			mp_cond_wait(p->rc, p->m, 50000);
			mp_mutex_unlock(p->m);
			continue;
		}
		if (p->sk == SK_WORK) {
			int64_t target;

			if (p->audio && !p->audio_parked) {
				mp_cond_wait(p->rc, p->m, 20000);
				mp_mutex_unlock(p->m);
				continue;
			}
			target = p->sk_target;
			p->sk_new = 0;
			mp_mutex_unlock(p->m);
			do_seek(p, target);
			have = eof = fed = 0;
			wait_us = 1000;
			mp_mutex_lock(p->m);
			if (!p->sk_new || p->failed) {   /* (else: a newer target came meanwhile - again) */
				p->sk = SK_NONE;
				p->sk_new = 0;
				p->reader_parked = 0;
				p->audio_park = 0;
				p->sk_wait = p->failed ? INT64_MIN : target;
				mp_cond_broadcast(p->ac);
			}
			mp_mutex_unlock(p->m);
			continue;
		}
		if (p->failed) {
			mp_cond_wait(p->rc, p->m, -1);
			mp_mutex_unlock(p->m);
			continue;
		}
		mp_mutex_unlock(p->m);

		if (!have && !eof) {
			const int r = mp_demux_read(p->dmx, &pk);

			if (r > 0) {
				have = 1;
				progress = 1;
			} else {
				eof = 1;
				progress = 1;
				mp_mutex_lock(p->m);
				if (r < 0 && !fed) {
					fail(p, "%s", mp_demux_error(p->dmx)[0] ? mp_demux_error(p->dmx) : "Datei kann nicht gelesen werden");
					mp_mutex_unlock(p->m);
					continue;
				}
				if (r < 0)
					mp_log("player: the file ends early here: %s", mp_demux_error(p->dmx));
				p->reader_eof = 1;
				mp_cond_broadcast(p->ac);
				mp_mutex_unlock(p->m);
				mp_vdec_end_of_stream(v);
			}
		}
		if (have) {
			if (pk.track == p->vi) {
				const int r = mp_vdec_feed(v, &pk);

				if (r == 0) {
					have = 0;
					progress = 1;
					fed = 1;
					if (pk.pts_us != INT64_MIN) {
						mp_mutex_lock(p->m);
						if (p->fed_max == INT64_MIN || pk.pts_us > p->fed_max)
							p->fed_max = pk.pts_us;
						mp_mutex_unlock(p->m);
					}
				} else if (r < 0) {
					const char *e = mp_vdec_error(v);

					mp_mutex_lock(p->m);
					fail(p, "Decoder: %s", e ? e : "Fehler");
					mp_mutex_unlock(p->m);
					have = 0;
				} else
					refused++;
			} else if (pk.track == p->ai && p->adec) {
				mp_mutex_lock(p->m);
				if (aq_push(p, &pk)) {
					have = 0;
					progress = 1;
					if (p->sound_only) {
						fed = 1;             /* (sound only: a read error after this ends the file there) */
						if (pk.pts_us != INT64_MIN) {
							const int64_t end = pk.pts_us + (pk.duration_us > 0 ? pk.duration_us : 0);

							if (p->a_fed_end == INT64_MIN || end > p->a_fed_end)
								p->a_fed_end = end;
						}
					}
					mp_cond_signal(p->ac);
				}
				mp_mutex_unlock(p->m);
			} else
				have = 0;
		}
		if (progress) {
			wait_us = 1000;
			if (refused) {
				refused = 0;
				mp_mutex_lock(p->m);
				p->reader_stuck = 0;
				mp_mutex_unlock(p->m);
			}
			continue;
		}
		mp_mutex_lock(p->m);
		p->reader_stuck = refused >= 3;
		if (!p->quit && p->sk == SK_NONE && !p->failed)    /* (after the end of the file only a seek or the close
		                                                         can change anything - both signal rc) */
			mp_cond_wait(p->rc, p->m, eof && !have ? -1 : wait_us);
		wait_us = wait_us * 2 > (p->paused ? WAIT_PAUSED_US : WAIT_MAX_US) ? (p->paused ? WAIT_PAUSED_US : WAIT_MAX_US)
		                                                                    : wait_us * 2;
		mp_mutex_unlock(p->m);
	}
}

/* ---- sound only (m held) ---------------------------------------------------------------------------------------- */
/* the gate: the stream is let out once SND_START_US of it are queued or all of it is written - not while paused, while
   the reader seeks or the sound thread restarts the stream. Called by the sound thread after its writes and by the
   UI's calls (snd_update, an un-pause) */
static void snd_gate(mp_player *p)
{
	if (!p->sound_only || p->gate || p->paused || p->failed || p->quit || p->sk != SK_NONE || p->audio_park ||
	    p->a_resync)
		return;
	if (!p->audio_done && (p->a_first == INT64_MIN || mp_astream_queued_us(p->as) < SND_START_US))
		return;
	p->gate = 1;
	mp_astream_pause(p->as, 0);
}

/* the state of a sound-only player from its stream, at `now`: the first sample heard (OPENING ends; a seek lands),
   the position, BUFFERING, ENDED. Whoever asks first works it out: mp_player_frame, mp_player_status_get, a pause,
   a seek, the test hooks */
static void snd_update(mp_player *p, int64_t now)
{
	int64_t c, q;
	char s1[SECS];

	if (!p->sound_only || p->failed)
		return;
	snd_gate(p);
	if (p->sk != SK_NONE)
		return;                          /* (the reader seeks: the stream is flushed, its clock says nothing) */
	c = p->gate && !p->a_resync ? mp_astream_clock_us(p->as, now) : -1;
	q = mp_astream_queued_us(p->as);
	if (c >= 0) {
		if (!p->first_shown || p->clk != MP_CLK_AUDIO)
			mp_log("player: sound only: the sound is heard from %s s%s", secs(s1, c),
			       p->sk_wait != INT64_MIN ? " (the seek landed)" : "");
		p->clk = MP_CLK_AUDIO;
		p->snd_pos = c;
		p->first_shown = 1;
		p->sk_wait = INT64_MIN;
	} else if (p->paused && !p->first_shown && (p->audio_done || (p->a_first != INT64_MIN && q >= SND_START_US))) {
		p->first_shown = 1;              /* (paused before the first sample: ready, it stands at the start / target) */
		p->sk_wait = INT64_MIN;
	}
	if (!p->ended && p->reader_eof && p->audio_done && p->aq_n == 0 && q <= 0) {
		p->ended = 1;
		p->first_shown = 1;
		p->sk_wait = INT64_MIN;
		mp_log("player: the end at %s s (sound only: the last sample heard)", secs(s1, p->snd_pos));
	}
	p->buffering = !p->ended && p->gate && !p->paused && p->first_shown && !p->audio_done && q <= 0;
}

/* ---- the sound thread -------------------------------------------------------------------------------------------- */
static void audio_main(void *arg)
{
	mp_player *p = arg;
	const int ch = p->a_ch, rate = p->a_rate;
	int64_t next_pts = INT64_MIN;
	int epoch = -1, exact = 0, trims = 0;

	for (;;) {
		int64_t pkt_pts, pkt_dur, queued_next, pts, drop;
		int len, n, skipped, end, off = 0, done = 0;

		mp_mutex_lock(p->m);
		for (;;) {
			if (p->quit)
				break;
			if (p->audio_park) {
				if (!p->audio_parked) {
					p->audio_parked = 1;
					mp_cond_broadcast(p->rc);
				}
				mp_cond_wait(p->ac, p->m, -1);
				continue;
			}
			p->audio_parked = 0;
			if (p->aq_n > 0 && !p->test_hold_a && !p->failed)   /* (a failed player is silent: nothing to write) */
				break;
			if (p->aq_n == 0 && p->reader_eof && !p->audio_done) {
				p->audio_done = 1;
				mp_log("player: the sound is all written");
				snd_gate(p);                 /* (sound only: a file shorter than SND_START_US plays now) */
			}
			mp_cond_wait(p->ac, p->m, -1);
		}
		if (p->quit) {
			mp_mutex_unlock(p->m);
			break;
		}
		len = aq_pop(p, p->apkt, &pkt_pts, &pkt_dur, &queued_next);
		mp_cond_signal(p->rc);
		if (p->a_epoch != epoch) {
			epoch = p->a_epoch;
			next_pts = INT64_MIN;
		}
		mp_mutex_unlock(p->m);

		n = mp_adec_decode(p->adec, p->apkt, len, p->pcm, MP_ADEC_MAX_FRAMES);
		if (n <= 0)
			continue;                    /* (a broken packet, or the decoder's run-in) */
		skipped = mp_adec_skipped(p->adec);
		pts = pkt_pts != INT64_MIN ? pkt_pts + us_of_frames(skipped, rate) : next_pts;
		if (pts == INT64_MIN)
			pts = 0;
		/* the end trim (Ogg Opus's last granule - RFC 7845 4.4 -, Ogg's short last page, MP3's padding: the demuxer
		   shortens the last packet's duration): a packet whose duration is shorter than what it decoded to plays
		   only round(duration x rate / 1e6) frames from its first - the frames the decoder skipped at its start
		   among them. Only where the durations are exact: the last packet that was not shorter decoded to exactly
		   its duration (a container's rounded durations - Matroska's BlockDuration in whole milliseconds, a time
		   scale of 1 ms - or a wrong default duration never shorten a packet; packets of the same length as their
		   duration are never touched), and the packet queued after it, if any, starts where the shorter duration
		   ends rather than where the frames decoded do */
		end = n;
		if (pkt_dur > 0) {
			const int64_t full = (int64_t)n + skipped;
			const int64_t want = (int64_t)llround((double)pkt_dur * rate / 1e6);

			if (want >= full)
				exact = want == full;
			else if (exact && (queued_next == INT64_MIN || pkt_pts == INT64_MIN ||
			                   queued_next - pkt_pts < (pkt_dur + us_of_frames(full, rate)) / 2)) {
				end = want > skipped ? (int)(want - skipped) : 0;
				if (++trims <= 3) {
					char s1[SECS];

					mp_log("player: the sound packet at %s s plays %d of its %d frames (its duration)",
					       secs(s1, pts), end, n);
				}
			}
		}

		mp_mutex_lock(p->m);
		if (next_pts != INT64_MIN && (pts > next_pts + JUMP_US || pts < next_pts - JUMP_US) && !p->a_resync) {
			char s1[SECS], s2[SECS];

			mp_log("player: the sound's time stamps jump from %s to %s s - its stream starts anew",
			       secs(s1, next_pts), secs(s2, pts));
			p->a_resync = 1;
		}
		if (p->a_resync && p->a_epoch == epoch && !p->audio_park && !p->quit) {
			const int64_t c = clock_at(p, mp_time_us());
			char s1[SECS];

			p->a_resync = 0;
			p->a_epoch++;
			epoch = p->a_epoch;
			p->a_first = INT64_MIN;
			/* (with a picture: from a little after the clock on - sound behind the picture is late; sound only:
			   all of it, from this packet on - the position follows the new time stamps) */
			p->a_drop = p->sound_only ? pts : c != INT64_MIN ? c + RESYNC_US : pts;
			p->gate = 0;
			if (p->clk == MP_CLK_AUDIO && !p->sound_only)
				p->clk = MP_CLK_SYSTEM;
			mp_astream_pause(p->as, 1);
			mp_astream_flush(p->as);
			p->resyncs++;
			mp_log("player: the sound starts anew at %s s", secs(s1, p->a_drop));
		}
		drop = p->a_drop;
		if (p->a_epoch != epoch || p->audio_park || p->quit) {
			mp_mutex_unlock(p->m);
			continue;                    /* (a seek came: this packet is from before it) */
		}
		mp_mutex_unlock(p->m);

		next_pts = pts + us_of_frames(end, rate);
		if (drop != INT64_MIN && pts < drop) {
			/* the frames before drop; a pts rounded up to the microsecond (up to half a microsecond's frames) must not
			   make it one more: LAME's 1105 frames of priming at -25057 us would drop 1106 (leaf 2.5) */
			const int64_t k = (int64_t)ceil((double)(drop - pts) * rate / 1e6 - rate * 0.5e-6 - 1e-9);

			if (k >= end)
				continue;                /* (all before the start: priming, or before the seek target) */
			off = (int)k;
		}
		if (end <= off)
			continue;                    /* (nothing of it within its duration) */
		while (done < end - off) {
			const int64_t t0 = pts + us_of_frames(off + done, rate);
			int taken, stop;

			mp_mutex_lock(p->m);
			stop = p->quit || p->audio_park || p->a_epoch != epoch || p->a_resync || p->failed;
			mp_mutex_unlock(p->m);
			if (stop)
				break;
			taken = mp_astream_write(p->as, p->pcm + (size_t)(off + done) * (size_t)ch, end - off - done, t0);
			mp_mutex_lock(p->m);
			if (taken > 0 && p->a_first == INT64_MIN && p->a_epoch == epoch && !p->a_resync)
				p->a_first = t0;
			if (taken > 0 && p->a_epoch == epoch)
				snd_gate(p);                 /* (sound only: enough queued - let it out) */
			done += taken > 0 ? taken : 0;
			p->a_written += taken > 0 ? taken : 0;
			if (done < end - off && !p->quit && !p->audio_park && p->a_epoch == epoch && !p->failed) {
				/* the ring is full (about 2 s ahead): wait for the room the rest needs, 5 .. 50 ms */
				int64_t w = us_of_frames(end - off - done - mp_astream_room(p->as), rate);

				w = w < 5000 ? 5000 : w > 50000 ? 50000 : w;
				mp_cond_wait(p->ac, p->m, w);
			}
			mp_mutex_unlock(p->m);
		}
	}
}

/* ---- open ------------------------------------------------------------------------------------------------------- */
static void set_err(char *err, int errlen, const char *msg)
{
	if (err && errlen > 0)
		snprintf(err, (size_t)errlen, "%s", msg);
}

static void free_player(mp_player *p)
{
	if (p->as)
		mp_astream_close(p->as);
	if (p->adec)
		mp_adec_close(p->adec);
	if (p->dmx)
		mp_demux_close(p->dmx);
	if (p->rc)
		mp_cond_free(p->rc);
	if (p->ac)
		mp_cond_free(p->ac);
	if (p->m)
		mp_mutex_free(p->m);
	free(p->pcm);
	free(p->apkt);
	free(p->aq);
	free(p->still_raw);
	free(p);
}

/* a tag into dst (n bytes): cut at a character's start (UTF-8), control characters as spaces */
static void tag_copy(char *dst, size_t n, const char *src)
{
	size_t k = 0, i;

	if (!src)
		src = "";
	while (src[k] && k + 1 < n)
		k++;
	if (src[k])                           /* (cut: not inside a character) */
		while (k > 0 && ((unsigned char)src[k] & 0xC0) == 0x80)
			k--;
	memcpy(dst, src, k);
	dst[k] = 0;
	for (i = 0; i < k; i++)
		if ((unsigned char)dst[i] < 0x20 || dst[i] == 0x7F)
			dst[i] = ' ';
}

mp_player *mp_player_open(const char *path, char *err, int errlen)
{
	char e[256], why[96];
	mp_player *p;
	mp_demux *d;
	const mp_track *vt = NULL;
	int v, a, i, max_w = 0, max_h = 0, has_video = -1;

	int64_t t0;

	if (!path || !path[0]) {
		set_err(err, errlen, "kein Pfad");
		return NULL;
	}
	e[0] = why[0] = 0;
	t0 = mp_time_us();
	mp_log("player: open %s ...", path);
	vdec_picture_block_ready();           /* (its lock, before any reader thread of a player) */
	d = mp_demux_open(path, e, (int)sizeof(e));
	if (!d) {
		set_err(err, errlen, e[0] ? e : "Datei kann nicht gelesen werden");
		mp_log("player: %s: %s", path, e);
		return NULL;
	}
	mp_log("player: open: the container read (%s, %d tracks) in %lld ms", mp_demux_format(d), mp_demux_ntracks(d),
	       (long long)((mp_time_us() - t0) / 1000));
	for (i = 0; i < mp_demux_ntracks(d) && has_video < 0; i++)
		if (mp_demux_track(d, i)->type == MP_TRACK_VIDEO)
			has_video = i;                /* (the first video track, played or not) */
	/* the picture: a video track the demuxer calls playable (VP9 profile 0, HEVC Main 8-bit) of a size a decoder
	   takes - else (V0.0.2) the sound alone, when there is one it decodes */
	v = mp_demux_best(d, MP_TRACK_VIDEO);
	if (v >= 0) {
		vt = mp_demux_track(d, v);
		if (vt->codec != MP_VCODEC_VP9 && vt->codec != MP_VCODEC_HEVC) {
			snprintf(why, sizeof(why), "%s wird noch nicht unterstützt", vt->codec_name[0] ? vt->codec_name :
			         "Dieses Format");
			vt = NULL;
		} else if (vdec_max_size(vt, &max_w, &max_h) < 0) {
			snprintf(why, sizeof(why), "Bildgröße %d x %d wird nicht unterstützt", vt->width, vt->height);
			vt = NULL;
		}
	}
	p = calloc(1, sizeof(*p));
	if (!p) {
		set_err(err, errlen, "zu wenig Speicher");
		mp_demux_close(d);
		return NULL;
	}
	snprintf(p->path, sizeof(p->path), "%s", path);
	p->dmx = d;
	p->vi = vt ? v : -1;
	p->vt = vt;
	p->ai = -1;
	p->can_seek = mp_demux_can_seek(d);
	p->max_w = max_w;
	p->max_h = max_h;
	p->frame_us = vt && vt->fps_num > 0 && vt->fps_den > 0 ? (int64_t)llround(1e6 * vt->fps_den / vt->fps_num) : 33367;
	if (p->frame_us < 1000 || p->frame_us > 1000000)
		p->frame_us = 33367;
	p->last_dur = p->frame_us;
	p->period = PERIOD_DEF;
	p->sk_wait = INT64_MIN;
	p->fed_max = INT64_MIN;
	p->a_fed_end = INT64_MIN;
	p->a_first = INT64_MIN;
	p->a_drop = 0;                        /* sound before 0 is priming */
	p->a_last_clock = INT64_MIN;
	p->mem_id = p->still_id = -1;
	p->skip_base = -1;
	/* the tags, now: the demuxer is the reader's from the threads' start on */
	tag_copy(p->title, sizeof(p->title), mp_demux_tag(d, "TITLE"));
	if (!p->title[0])
		tag_copy(p->title, sizeof(p->title), mp_demux_title(d));
	tag_copy(p->artist, sizeof(p->artist), mp_demux_tag(d, "ARTIST"));
	tag_copy(p->album, sizeof(p->album), mp_demux_tag(d, "ALBUM"));

	/* the sound */
	a = mp_demux_best(d, MP_TRACK_AUDIO);
	if (a >= 0) {
		const mp_track *at = mp_demux_track(d, a);

		p->adec = mp_adec_open(at->codec, at->extradata, at->extradata_len, at->sample_rate, at->channels);
		if (!p->adec)
			snprintf(p->audio_note, sizeof(p->audio_note), "Ton: %s kann nicht dekodiert werden", at->codec_name);
		else {
			p->a_rate = mp_adec_rate(p->adec);
			p->a_ch = mp_adec_channels(p->adec);
			p->as = mp_astream_open(p->a_rate, p->a_ch);
			if (!p->as) {
				mp_adec_close(p->adec);
				p->adec = NULL;
				snprintf(p->audio_note, sizeof(p->audio_note), "Ton: kein Audiogerät");
			} else {
				mp_astream_pause(p->as, 1);   /* (the gate: let out at its time after the first picture) */
				p->at = at;
				p->ai = a;
				p->a_lat = mp_audio_device_latency_us();
			}
		}
		if (!p->adec)
			mp_demux_enable(d, a, 0);
	} else if (vt) {
		for (i = 0; i < mp_demux_ntracks(d); i++)
			if (mp_demux_track(d, i)->type == MP_TRACK_AUDIO)
				break;
		if (i < mp_demux_ntracks(d)) {   /* sound the player cannot play: the browser's note */
			mp_probe_info info;

			if (mp_demux_probe(path, &info) == 0 && info.reason[0])
				snprintf(p->audio_note, sizeof(p->audio_note), "%s", info.reason);
			else
				snprintf(p->audio_note, sizeof(p->audio_note), "Ton: %s wird noch nicht unterstützt",
				         mp_demux_track(d, i)->codec_name);
		}
	}
	if (!vt) {
		if (!p->as) {                     /* neither a picture nor a sound it plays: the reason as the browser says it */
			mp_probe_info info;

			if (why[0])
				set_err(err, errlen, why);
			else if (mp_demux_probe(path, &info) == 0 && !info.playable && info.reason[0])
				set_err(err, errlen, info.reason);
			else if (p->audio_note[0])
				set_err(err, errlen, p->audio_note);
			else
				set_err(err, errlen, "keine Videospur");
			mp_log("player: %s: neither a picture nor a sound to play: %s", path, err && errlen > 0 ? err : "-");
			free_player(p);
			return NULL;
		}
		/* sound only (music): no decoder, no SPE, no picture memory - nor the picture block kept from a video */
		p->sound_only = 1;
		if (why[0])
			snprintf(p->video_note, sizeof(p->video_note), "Bild: %s", why);
		else if (has_video >= 0)
			snprintf(p->video_note, sizeof(p->video_note), "Bild: %s wird noch nicht unterstützt",
			         mp_demux_track(d, has_video)->codec_name[0] ? mp_demux_track(d, has_video)->codec_name : "das Format");
		for (i = 0; i < mp_demux_ntracks(d); i++)
			if (i != p->ai)
				mp_demux_enable(d, i, 0);
		vdec_picture_block_trim("a sound-only file needs none");
	}

	mp_log("player: open: the sound set up (%s) at %lld ms", p->as ? "a stream" : p->audio_note[0] ? p->audio_note :
	       "none", (long long)((mp_time_us() - t0) / 1000));
	p->m = mp_mutex_new();
	p->rc = mp_cond_new();
	p->ac = mp_cond_new();
	if (!p->sound_only)
		p->still_raw = malloc(STILL_BYTES + 128);
	if (p->as) {
		p->aq = malloc(AQ_BYTES);
		p->apkt = malloc(APKT_MAX);
		p->pcm = malloc((size_t)MP_ADEC_MAX_FRAMES * 2 * sizeof(float));
	}
	if (!p->m || !p->rc || !p->ac || (!p->sound_only && !p->still_raw) ||
	    (p->as && (!p->aq || !p->apkt || !p->pcm))) {
		set_err(err, errlen, "zu wenig Speicher");
		free_player(p);
		return NULL;
	}
	/* the still: 128-byte aligned planes for the RSX. It is what keeps the picture on screen during a seek (the UI
	   draws the last picture returned until the next one: mp_player.h) - so it is not optional with a picture */
	if (p->still_raw)
		p->still_buf = p->still_raw + ((128 - ((uintptr_t)p->still_raw & 127)) & 127);
	if (p->as)                            /* (the sound thread first: the reader looks at p->audio) */
		p->audio = mp_thread_start(audio_main, p, MP_PRIO_READER, 256 * 1024, "player-sound");
	if (!p->as || p->audio)
		p->reader = mp_thread_start(reader_main, p, MP_PRIO_READER, 256 * 1024, "player-reader");
	if (!p->reader || (p->as && !p->audio)) {
		mp_mutex_lock(p->m);
		p->quit = 1;
		mp_cond_broadcast(p->rc);
		mp_cond_broadcast(p->ac);
		mp_mutex_unlock(p->m);
		if (p->reader)
			mp_thread_join(p->reader);
		if (p->audio)
			mp_thread_join(p->audio);
		mp_mutex_lock(p->m);
		if (p->vdec) {
			mp_vdec_close(p->vdec);
			p->vdec = NULL;
		}
		mp_mutex_unlock(p->m);
		set_err(err, errlen, "zu wenig Speicher");
		free_player(p);
		return NULL;
	}
	if (p->sound_only)
		mp_log("player: open %s: %s, sound only: %s %d Hz %d ch (played as %d Hz %d ch)%s%s, %s; title \"%s\", artist "
		       "\"%s\", album \"%s\"", path, mp_demux_format(d), p->at->codec_name, p->at->sample_rate, p->at->channels,
		       p->a_rate, p->a_ch, p->video_note[0] ? " - " : "", p->video_note, p->can_seek ? "seekable" : "not seekable",
		       p->title, p->artist, p->album);
	else
		mp_log("player: open %s: %s, %s %d x %d (decoder set up for %d x %d), %.3f fps, %s%s%s, %s; title \"%s\"", path,
		       mp_demux_format(d), vt->codec_name, vt->width, vt->height, p->max_w, p->max_h,
		       vt->fps_num > 0 && vt->fps_den > 0 ? (double)vt->fps_num / vt->fps_den : 0.0,
		       p->as ? p->at->codec_name : "no sound", p->audio_note[0] ? " - " : "", p->audio_note,
		       p->can_seek ? "seekable" : "not seekable", p->title);
	return p;
}

/* ---- the frame (UI thread) --------------------------------------------------------------------------------------- */
static void register_memory(mp_player *p)
{
	if (p->vdec && !p->mem_reg) {
		void *b = NULL;
		size_t s = 0;

		mp_vdec_picture_memory(p->vdec, &b, &s);
		if (b && s) {
			p->mem_id = mp_r_register_memory(b, (uint32_t)s);
			p->mem_reg = 1;
			mp_log("player: the decoder's pictures (%u MB at %p) %s", (unsigned)(s >> 20), b,
			       p->mem_id >= 0 ? "registered with the renderer" : "not registered: the renderer copies them");
		}
	}
	if (p->still_buf && !p->still_reg) {
		p->still_id = mp_r_register_memory(p->still_buf, STILL_BYTES);
		p->still_reg = 1;
	}
}

/* the seek's handshake: the still on screen, every decoder picture back, then the reader's work. The UI keeps
   drawing the picture returned last until the next one comes (mp_player.h): the decoder picture on screen is replaced
   by its still (returned now), and given back one call later, when the frame that drew it last is on screen */
static void seek_release(mp_player *p)
{
	if (p->shown.valid && !p->shown.still) {
		retire_shown(p);
		if (p->still_have) {
			p->shown.f = p->still_f;
			p->shown.valid = 1;
			p->shown.still = 1;
			p->shown_calls = 0;
		} else                           /* (a picture without planes: cannot happen - better than a seek that hangs) */
			mp_log("player: no still for the seek - the picture on screen goes back to the decoder");
	}
	if (p->next.valid)
		release_slot(p, &p->next);
	if (!decoder_held(p)) {
		p->sk = SK_WORK;
		mp_cond_broadcast(p->rc);
	}
}

static void sound_step(mp_player *p, int64_t t, int64_t now);

static void first_picture(mp_player *p, int64_t t)
{
	const int r = take_next(p);

	if (r == 1) {
		show_next(p, 0);
		p->clk = MP_CLK_SYSTEM;
		p->sys_pts = p->shown.f.pts_us;
		p->sys_t = t;
		p->sys_stand = p->buffering = 0;
		p->first_shown = 1;
		p->sk_wait = INT64_MIN;
		p->skip_base = vdec_decoder_skipped(p->vdec);
		p->a_last_clock = INT64_MIN;
		p->a_last_move = mp_time_us();
		p->av_offset = 0;
		mp_log("player: the first picture (pts %.3f s, %d x %d) on screen at %.3f s", (double)p->shown.f.pts_us / 1e6,
		       p->shown.f.planes.width, p->shown.f.planes.height, (double)t / 1e6);
		if (p->as)                        /* (the sound may have to start with this very picture) */
			sound_step(p, t, mp_time_us());
	} else if (r == -1) {                 /* nothing at or after the target: the end */
		p->first_shown = 1;
		p->ended = 1;
		p->sk_wait = INT64_MIN;
		mp_log("player: no picture at or after the position - the end");
	}
}

/* the gate: the stream is let out at the call nearest to the moment its first sample is due - let out now, it is
   heard after the output's latency and on average half a block (2.7 ms) more */
static void gate_check(mp_player *p, int64_t now)
{
	if (p->as && !p->gate && !p->paused && !p->failed && !p->a_resync && p->clk != MP_CLK_NONE &&
	    p->a_first != INT64_MIN) {
		const int64_t cn = clock_at(p, now + p->a_lat + 2667);

		if (cn != INT64_MIN && cn >= p->a_first - p->period / 2) {
			p->gate = 1;
			mp_astream_pause(p->as, 0);
		}
	}
}

static void sound_step(mp_player *p, int64_t t, int64_t now)
{
	int64_t a;

	if (p->paused || p->clk == MP_CLK_NONE)
		return;
	gate_check(p, now);
	if (p->clk == MP_CLK_SYSTEM && p->gate && !p->a_resync && !(p->audio_done && mp_astream_queued_us(p->as) <= 0)) {
		/* (the sound leads while any of it is to be heard - "all written" comes long before "all heard" near the
		   end of a file, after a seek there even before the first picture) */
		a = mp_astream_clock_us(p->as, t);
		if (a >= 0) {
			p->clk = MP_CLK_AUDIO;
			p->sys_stand = p->buffering = 0;   /* (the system clock's wait for a late picture ends with its lead) */
			p->a_last_clock = a;
			p->a_last_move = now;
			mp_log("player: the sound leads (its clock %.3f s, the system's %.3f s)", (double)a / 1e6,
			       (double)(p->sys_pts + (t - p->sys_t)) / 1e6);
		}
	}
	if (p->clk != MP_CLK_AUDIO)
		return;
	a = mp_astream_clock_us(p->as, t);
	if (a < 0) {
		p->clk = MP_CLK_SYSTEM;          /* (the stream lost its time line: the system clock goes on from the last) */
		return;
	}
	p->sys_pts = a;
	p->sys_t = t;
	if (a != p->a_last_clock) {
		p->a_last_clock = a;
		p->a_last_move = now;
		p->buffering = 0;
	} else if (now - p->a_last_move > 3 * p->period)
		p->buffering = 1;                /* the stream runs dry: the clock stands */
	if (p->audio_done && mp_astream_queued_us(p->as) <= 0) {
		p->clk = MP_CLK_SYSTEM;
		p->buffering = 0;
		mp_log("player: the sound is over at %.3f s - the system clock leads", (double)a / 1e6);
	} else if (now - p->a_last_move > STALL_US && p->next.valid && p->next.f.pts_us > a + p->period) {
		/* the stream's old start must not open the gate again (the system clock goes on from the sound's last
		   sample, beyond it): it stays shut until the sound thread restarts the stream with the next packet - a
		   sound that ended long before the picture never does */
		p->clk = MP_CLK_SYSTEM;
		p->buffering = 0;
		p->gate = 0;
		p->a_first = INT64_MIN;
		p->a_resync = 1;
		mp_astream_pause(p->as, 1);
		mp_cond_broadcast(p->ac);
		mp_log("player: the sound stands at %.3f s while the pictures wait - the system clock leads, the sound "
		       "starts anew", (double)a / 1e6);
	}
}

static void play(mp_player *p, int64_t t)
{
	const int64_t now = mp_time_us(), per = p->period;
	const int64_t hyst = per / 8 < HYST_US ? per / 8 : HYST_US;
	int64_t c;
	int adv = 0;

	if (p->as)
		sound_step(p, t, now);
	if (p->clk != MP_CLK_SYSTEM)
		p->sys_stand = 0;                /* (the system clock's wait: only while it leads) */
	c = clock_at(p, t);
	p->select_clock = c;
	if (c == INT64_MIN || p->paused)
		return;                          /* (paused: the picture stands - the cadence's hysteresis must not move it) */
	for (;;) {
		int64_t bias;
		int expect = 1;

		if (take_next(p) != 1)
			break;
		if (p->shown.valid && !p->shown.still && p->next.f.pts_us > p->shown.f.pts_us)
			expect = (int)((p->next.f.pts_us - p->shown.f.pts_us + per / 2) / per);
		if (expect < 1)
			expect = 1;
		bias = p->shown_calls >= expect ? hyst : -hyst;
		if (p->next.f.pts_us - c > per / 2 + bias)
			break;                       /* not due yet */
		show_next(p, adv);
		p->av_offset = p->shown.f.pts_us - c;
		adv = 1;
	}
	if (!p->paused)
		vdec_clock_hint(p->vdec, c);
	/* the system clock waits for a late picture when no sound leads */
	if (p->clk == MP_CLK_SYSTEM && !p->paused) {
		if (p->sys_stand && (p->next.valid || p->video_eos)) {
			p->sys_stand = 0;
			p->sys_t = t;
		} else if (!p->sys_stand && !p->next.valid && !p->video_eos && p->shown.valid &&
		           c > p->shown.f.pts_us + p->last_dur + per) {
			p->sys_pts = c;
			p->sys_t = t;
			p->sys_stand = 1;
		}
	}
	/* the end: the last picture has had its time, the sound is over */
	if (p->video_eos && !p->next.valid) {
		const int64_t end = (p->shown.valid ? p->shown.f.pts_us : c) + p->last_dur;
		const int sound_over = !p->as || !p->gate || p->a_first == INT64_MIN ||
		                       (p->audio_done && mp_astream_queued_us(p->as) <= 0);

		c = clock_at(p, t);
		if (c >= end - per / 2 && (sound_over || c >= end + END_EXTRA_US)) {
			p->ended = 1;
			p->buffering = p->sys_stand = 0;
			mp_log("player: the end at %.3f s (%lld pictures shown, %d dropped)", (double)c / 1e6,
			       (long long)p->shown_n, dropped_total(p));
		}
	}
}

const mp_vframe *mp_player_frame(mp_player *p, int64_t display_time_us)
{
	const mp_vframe *out;
	const int64_t t = display_time_us;

	if (!p)
		return NULL;
	mp_mutex_lock(p->m);
	p->calls++;
	if (p->last_t && t - p->last_t >= 8000 && t - p->last_t <= 25000)
		p->period = t - p->last_t;       /* (59.94 / 60 / 50 Hz; a longer step is a frame the display dropped) */
	p->last_t = t;
	if (p->sound_only) {                  /* (no picture ever: the state from the sound) */
		snd_update(p, mp_time_us());
		p->select_clock = clock_at(p, t);
		mp_mutex_unlock(p->m);
		return NULL;
	}
	register_memory(p);
	if (p->prev.valid && p->prev.since < p->calls)
		release_slot(p, &p->prev);       /* (its last frame is on screen now) */
	if (p->sk == SK_RELEASE)
		seek_release(p);
	else if (p->sk == SK_NONE && !p->failed && p->vdec) {
		if (!p->first_shown)
			first_picture(p, t);
		else if (!p->ended)
			play(p, t);
	}
	out = p->shown.valid ? &p->shown.f : NULL;
	if (out)
		p->shown_calls++;
	mp_mutex_unlock(p->m);
	return out;
}

/* ---- control ------------------------------------------------------------------------------------------------------ */
static int64_t position(const mp_player *p)
{
	if (p->sk != SK_NONE || p->sk_wait != INT64_MIN)
		return p->sk_target;
	if (p->sound_only)
		return p->snd_pos;                /* (snd_update: the last sample heard) */
	if (p->shown.valid && !p->shown.still)
		return p->shown.f.pts_us;
	return 0;
}

void mp_player_pause(mp_player *p, int on)
{
	int64_t now;

	if (!p)
		return;
	on = on != 0;
	mp_mutex_lock(p->m);
	if (on == p->paused) {
		mp_mutex_unlock(p->m);
		return;
	}
	now = mp_time_us();
	if (on) {
		snd_update(p, now);              /* (sound only: the position at the pause) */
		if (p->clk != MP_CLK_NONE) {
			p->sys_pts = clock_at(p, now);
			p->sys_t = now;
		}
		p->paused = 1;
		if (p->as)
			mp_astream_pause(p->as, 1);
	} else {
		p->paused = 0;
		p->sys_t = now;
		p->a_last_move = now;
		if (p->failed)
			;                            /* (a failed player stays silent: fail) */
		else if (p->as && p->gate)
			mp_astream_pause(p->as, 0);
		else if (p->sound_only)
			snd_gate(p);                 /* (paused before the stream was let out: now, if enough is queued) */
		else
			gate_check(p, now);          /* (a stream not let out yet - after a seek that landed while paused) */
	}
	mp_cond_broadcast(p->rc);
	mp_log("player: %s at %.3f s", on ? "paused" : "goes on", (double)position(p) / 1e6);
	mp_mutex_unlock(p->m);
}

void mp_player_toggle_pause(mp_player *p)
{
	int on;

	if (!p)
		return;
	mp_mutex_lock(p->m);
	on = !p->paused;
	mp_mutex_unlock(p->m);
	mp_player_pause(p, on);
}

void mp_player_seek(mp_player *p, int64_t us, int relative)
{
	int64_t target, dur;

	if (!p)
		return;
	mp_mutex_lock(p->m);
	if (p->failed || !p->can_seek) {
		mp_log("player: seek ignored (%s)", p->failed ? "failed" : "the file has no index to seek with");
		mp_mutex_unlock(p->m);
		return;
	}
	snd_update(p, mp_time_us());         /* (sound only: relative to the sample heard now) */
	target = relative ? position(p) + us : us;
	dur = mp_demux_duration_us(p->dmx);
	if (target < 0)
		target = 0;
	if (dur > 0 && target > dur)
		target = dur;
	p->sk_target = target;
	if (p->sk == SK_NONE) {
		p->sk = p->sound_only ? SK_WORK : SK_STOP;   /* (sound only: no still, no picture to give back) */
		p->reader_parked = 0;
		p->audio_park = 1;
	} else
		p->sk_new = 1;
	p->sk_wait = target;                  /* (SEEKING until the first picture at or after it) */
	mp_cond_broadcast(p->rc);
	mp_cond_broadcast(p->ac);
	mp_log("player: seek to %.3f s asked", (double)target / 1e6);
	mp_mutex_unlock(p->m);
}

const char *mp_player_error(const mp_player *p)
{
	if (!p)
		return "kein Player";
	return p->failed ? p->err : "";
}

void mp_player_status_get(mp_player *p, mp_player_status *s)
{
	int64_t now, pos;
	int i, n = 0;

	if (!s)
		return;
	memset(s, 0, sizeof(*s));
	if (!p) {
		s->state = MP_PLAYER_FAILED;
		return;
	}
	now = mp_time_us();
	mp_mutex_lock(p->m);
	snd_update(p, now);                  /* (sound only: the state from the stream - a music player may draw no frame) */
	s->state = p->failed ? MP_PLAYER_FAILED :
	           p->sk != SK_NONE || p->sk_wait != INT64_MIN ? MP_PLAYER_SEEKING :
	           !p->first_shown ? MP_PLAYER_OPENING :
	           p->ended ? MP_PLAYER_ENDED :
	           p->paused ? MP_PLAYER_PAUSED :
	           p->buffering || (p->sys_stand && p->clk == MP_CLK_SYSTEM) ? MP_PLAYER_BUFFERING : MP_PLAYER_PLAYING;
	pos = position(p);
	s->position_us = pos;
	s->duration_us = mp_demux_duration_us(p->dmx);
	s->audio = p->as ? p->at : NULL;
	s->format = mp_demux_format(p->dmx);
	if (p->sound_only) {                 /* video NULL, no size, no pictures */
		s->buffered_us = p->a_fed_end != INT64_MIN && p->a_fed_end > pos ? p->a_fed_end - pos : 0;
		s->sound_only = 1;
	} else {
		s->buffered_us = p->fed_max != INT64_MIN && p->fed_max > pos ? p->fed_max - pos : 0;
		s->video = p->vt;
		s->width = p->shown.valid && !p->shown.still ? p->shown.f.planes.width : p->vt->width;
		s->height = p->shown.valid && !p->shown.still ? p->shown.f.planes.height : p->vt->height;
		s->fps = p->vt->fps_num > 0 && p->vt->fps_den > 0 ? (double)p->vt->fps_num / p->vt->fps_den : 0.0;
		for (i = 0; i < GETS && i < p->gets_i; i++)
			if (now - p->gets[i] <= 2000000)
				n++;
		s->decode_fps = n / 2.0;
		s->dropped = dropped_total(p);
		s->av_offset_us = p->av_offset;
	}
	snprintf(s->audio_note, sizeof(s->audio_note), "%s", p->audio_note);
	snprintf(s->title, sizeof(s->title), "%s", p->title);
	snprintf(s->artist, sizeof(s->artist), "%s", p->artist);
	snprintf(s->album, sizeof(s->album), "%s", p->album);
	mp_mutex_unlock(p->m);
}

void mp_player_stats(mp_player *p, char *buf, int len)
{
	char line[160], snd[96];

	if (!buf || len <= 0)
		return;
	buf[0] = 0;
	if (!p)
		return;
	mp_mutex_lock(p->m);
	if (p->sound_only)
		snprintf(line, sizeof(line), "Nur Ton - kein Decoder, keine SPE%s%s", p->video_note[0] ? " | " : "",
		         p->video_note);
	else if (p->vdec)
		mp_vdec_stats_line(p->vdec, line, (int)sizeof(line));
	else
		snprintf(line, sizeof(line), "%s | %s", p->vt->codec_name, p->failed ? "Fehler" : "startet");
	if (p->as)
		snprintf(snd, sizeof(snd), "%s %d Hz %d ch, %.1f s im Puffer", p->at->codec_name, p->a_rate, p->a_ch,
		         (double)(mp_astream_queued_us(p->as) + aq_span(p)) / 1e6);
	else
		snprintf(snd, sizeof(snd), "ohne Ton");
	if (p->sound_only)
		snprintf(buf, (size_t)len, "%s\n%s | %s | Uhr %s | %d Neustarts des Tons", line, mp_demux_format(p->dmx), snd,
		         p->clk == MP_CLK_AUDIO ? "Ton" : "-", p->resyncs);
	else
		snprintf(buf, (size_t)len, "%s\n%s | %s | Uhr %s | %d Bilder fallen gelassen", line, mp_demux_format(p->dmx),
		         snd, p->clk == MP_CLK_AUDIO ? "Ton" : p->clk == MP_CLK_SYSTEM ? "System" : "-", dropped_total(p));
	mp_mutex_unlock(p->m);
}

void mp_player_give_back_memory(void)
{
	vdec_picture_block_trim("something else needs the memory: a picture");
}

void mp_player_close(mp_player *p)
{
	if (!p)
		return;
	mp_mutex_lock(p->m);
	p->quit = 1;
	if (p->as)
		mp_astream_pause(p->as, 1);      /* (silent at once, in every state: the threads take a moment to stop) */
	mp_cond_broadcast(p->rc);
	mp_cond_broadcast(p->ac);
	mp_mutex_unlock(p->m);
	if (p->reader)
		mp_thread_join(p->reader);
	if (p->audio)
		mp_thread_join(p->audio);
	/* the renderer done with the memory (mp_r_unregister_memory waits for the last frame that drew from it), then
	   every picture back - the decoder may write into a buffer as soon as it has it - then the decoder */
	if (p->mem_reg && p->mem_id >= 0)
		mp_r_unregister_memory(p->mem_id);
	if (p->still_reg && p->still_id >= 0)
		mp_r_unregister_memory(p->still_id);
	mp_mutex_lock(p->m);
	release_slot(p, &p->prev);
	release_slot(p, &p->shown);
	release_slot(p, &p->next);
	if (p->sound_only)
		mp_log("player: close %s (sound only): heard up to %.3f s, %d sound restarts", p->path, (double)p->snd_pos / 1e6,
		       p->resyncs);
	else
		mp_log("player: close %s: %lld pictures shown, %d dropped by the player, %d by the decoder, %lld taken, %d "
		       "sound restarts", p->path, (long long)p->shown_n, p->dropped, p->skip_acc + skip_now(p),
		       (long long)p->taken, p->resyncs);
	mp_mutex_unlock(p->m);
	if (p->vdec)
		mp_vdec_close(p->vdec);
	free_player(p);
}

/* ---- test hooks ---------------------------------------------------------------------------------------------------- */
/* (m held) the sound is queued well ahead, over, or cannot come by waiting: the reader waits for room in a full
   decoder and no sound packet is queued - the next sound lies behind video that only playing on lets in */
static int sound_ready(mp_player *p)
{
	return !p->as || p->audio_done || p->a_resync || p->test_hold_a || mp_astream_queued_us(p->as) >= READY_SOUND_US ||
	       (p->aq_n == 0 && p->reader_stuck);
}

void mp_player_test_hold(mp_player *p, int pictures, int sound)
{
	if (!p)
		return;
	mp_mutex_lock(p->m);
	p->test_hold_v = pictures != 0;
	p->test_hold_a = sound != 0;
	mp_cond_broadcast(p->ac);
	mp_mutex_unlock(p->m);
}

int mp_player_test_ready(mp_player *p, int64_t display_time_us)
{
	int ready = 0;

	(void)display_time_us;
	if (!p)
		return 1;
	mp_mutex_lock(p->m);
	if (p->failed || p->quit)
		ready = 1;
	else if (p->sk == SK_STOP)
		ready = p->calls < p->still_free_call;   /* (the reader waits for a frame: the still is on screen still) */
	else if (p->sk == SK_WORK)
		ready = 0;                        /* (the reader works) */
	else if (p->sk == SK_RELEASE)
		ready = 1;                        /* (frames move the handshake on) */
	else if (p->sound_only) {             /* (no picture: the sound queued well ahead, over, paused, at the end) */
		snd_update(p, mp_time_us());
		ready = p->ended || p->paused || sound_ready(p);
	} else if (!p->vdec)
		ready = 0;
	else if (p->ended || p->paused)
		ready = 1;
	else {
		const int r = take_next(p);
		const int video = r == 1 || r == -1 || r == -2;

		ready = video && (sound_ready(p) || !p->first_shown);
	}
	mp_mutex_unlock(p->m);
	return ready;
}

int mp_player_test_sound_ready(mp_player *p)
{
	int ready;

	if (!p)
		return 1;
	mp_mutex_lock(p->m);
	ready = p->failed || p->quit || p->ended || p->paused || p->sk != SK_NONE || sound_ready(p);
	mp_mutex_unlock(p->m);
	return ready;
}

void mp_player_test_view_get(mp_player *p, int64_t t, mp_player_test_view *v)
{
	memset(v, 0, sizeof(*v));
	if (!p)
		return;
	mp_mutex_lock(p->m);
	v->sound_only = p->sound_only;
	v->has_decoder = p->vdec != NULL;
	v->clock = p->clk;
	v->clock_us = clock_at(p, t);
	v->select_clock_us = p->select_clock;
	v->audio_clock_us = p->as ? mp_astream_clock_us(p->as, t) : INT64_MIN;
	if (v->audio_clock_us < 0)
		v->audio_clock_us = INT64_MIN;
	v->audio_queued_us = p->as ? mp_astream_queued_us(p->as) : 0;
	v->has_audio = p->as != NULL;
	v->gate_open = p->gate;
	v->sys_stand = p->sys_stand;
	v->buffering = p->buffering;
	v->held = (p->prev.valid && !p->prev.still) + (p->shown.valid && !p->shown.still) + p->next.valid;
	v->still = p->shown.valid && p->shown.still;
	v->seek_phase = p->sk;
	v->video_eos = p->video_eos;
	v->audio_done = p->audio_done;
	v->reader_eof = p->reader_eof;
	v->dropped_own = p->dropped;
	v->dropped_decoder = p->skip_acc + skip_now(p);
	v->seek_skipped = vdec_seek_skipped(p->vdec);
	v->mem_registered = p->mem_reg && p->mem_id >= 0;
	v->still_registered = p->still_reg && p->still_id >= 0;
	v->resyncs = p->resyncs;
	v->pictures_taken = p->taken;
	v->audio_written = p->a_written;
	v->stream = p->as;
	mp_mutex_unlock(p->m);
}
