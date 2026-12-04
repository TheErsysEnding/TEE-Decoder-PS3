/* TEE HEVC SPU Test - the module test (th_test.h): HEVC through the building block tee_hevc on its SPEs.

   Per stream, with the set-up the flags give (th_test.h):
     timed pass   the stream fed as the player would (Annex B in pieces of 1 MB read from the disk, or with LENGTH
                  MP4-like samples), every picture fetched and released at once - no check: pictures a second from the
                  first piece fed to the last picture out, the decoder's statistics (thevc_stats); with PACED the
                  pictures go to a display thread that shows them at the stream's frame rate (the paced pass below);
     exact pass   the same again, every output picture's MD5 (the cropped picture as ffmpeg's rawvideo yuv420p frame,
                  as hevcdec -md5) against the reference's line of its output index; with HASHSEI the decoder also
                  checks every decoded picture hash SEI (an MD5 of the picture on the PPU: slower).
   The decoder is opened and closed for each pass. Streams are read piece by piece (a 4K stream of 125 MB needs no
   more memory than a short one).

   The summary line of a stream (one line, key=value; analyze_module.mjs reads it):
     MODULE <name> pictures=<decoded> output=<n> equal=<n> want=<the reference's count, or the limit> fps=<timed pass:
     output pictures a second> exact_fps=<the exact pass's> size=<w>x<h> rate=<n>/<d> mbps=<input Mbit/s at the
     stream's rate> mode=<annexb|length> split=<e>x<p at the start> auto=<1: the split follows the load> bands=<b>
     rows=<r> flight=<f> pics=<n> queue=<q> refwait=<0|1> colwait=<0|1> entropy_ms=<mean SPE time of a picture's
     entropy jobs> pixel_ms=<... pixel jobs> busy=<% per SPE> work=<% per SPE, the programs' own count> kinds=<each
     SPE's program at the end: E entropy, P pixel> final=<e>x<p at the end> ent=<entropy SPEs on average>
     switches=<n> switch_ms=<their stops and starts> follows=<entropy jobs that followed a collocated picture's rows>
     eretries=<... that ran again after such a wait gave up> ewait=<ms the entropy SPEs waited for collocated rows>
     recgrow=<slice segments run again with more room for their records>
     wait_input=<ms> wait_buffers=<ms> wait_flight=<ms> wait_pools=<ms> busy_ms=<ms> ppu_ms=<ms> px_refs=<ms>
     px_rows=<ms> px_rec=<ms> retries=<n> skipped=<n> hash_checked=<n> hash_mismatch=<n> memory=<bytes>
     trials=<splits tried> kept=<of them kept> swings=<switches of a swinging SPE> [PACED: paced=<start buffer ms>
     shown=<n> late=<n> late_max=<ms>
     late_mean=<ms> latency=<ms> start=<ms>] status=<OK|FAILED> [why]
   (the waits and times: the timed pass's, see thevc_stats; pics: the picture buffers the decoder was set up with, 0
   the decoder's default)

   THP_COMMON: hevc_bits.c hevc_ps.c hevc_sh.c hevc_sei.c hevc_dpb.c hevc_dec.c md5.c hevc_avail.c hevc_cabac.c
   THP_COMMON: hevc_ctu.c hevc_mv.c hevc_bs.c hevc_recon.c hevc_intra.c hevc_tr.c hevc_inter.c hevc_dbk.c hevc_sao.c */
#include "th_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/file.h>

#include "hevc.h"
#include "hevc_bits.h"
#include "log.h"
#include "md5.h"
#include "tee_hevc.h"
#include "thp_plat.h"

#define MAX_STREAMS   64
#define READ_CHUNK    (1u << 20)             /* Annex B: the pieces fed */
#define BUF_CAP       (8u << 20)             /* LENGTH: the read buffer (a NAL unit at most this) */
#define AU_CAP        (3u << 20)             /* LENGTH: an access unit at most this (half the input of 4K) */
#define HVCC_CAP      (64u << 10)
#define TIMEOUT_MS    60000                  /* RPCS3 compiles a program's code on first use: be patient */
#define STALL_US      180000000              /* no picture for this long (and the decoder says nothing): give up */

typedef struct {
	char name[96];
	char ref[120];
	char (*md5)[33];
	int n_ref;
	int fps_num, fps_den;
} stream_t;

static struct {
	const volatile int *cancel;
	char dir[160];
	int e, p, fixed, switch_n, colwait, bands, rows, flight, pics, queue1, pqueue2, refwait, fit, length;
	uint32_t limit;
	int hashsei, notimed, noexact;
	int pics_auto;                           /* (leaf 1.5.5) the 4K set-up's picture buffers from the free memory */
	uint64_t mem_auto, mem_free;
	int split_try, noswing;
	/* (leaf 1.5.5) PACED: the timed pass with a player's display (see the paced pass) */
	int paced_ms;                            /* the start buffer, ms (-1: no paced pass) */
	int paced;                               /* this pass is paced: the display thread takes the pictures */
	volatile int disp_stop, disp_end;
	thevc_picture q[3];                      /* held: q[0] on screen once shown, then those taken ahead */
	uint64_t q_ready[3];
	int qn, q_shown, q_end;
	uint64_t t_start, t_first_shown;
	uint32_t shown, late, lat_n;
	uint64_t late_max, late_sum;
	double lat_sum;
	volatile uint64_t *fed_t;                /* when the piece / sample of each pts was taken (FED_CAP of them) */
	/* the current pass */
	stream_t *st;
	int exact;
	uint32_t outputs, equal;
	uint64_t t_first, t_last, t_wait;
	uint64_t bytes;
	int hung, stalled;
	uint8_t *buf, *au, *hvcc;
	size_t hvcc_size;
} T;

static void dec_log(const char *line)
{
	log_line("%s", line);
}

/* ---- the reference --------------------------------------------------------------------------------------------- */
static void stream_free(stream_t *st)
{
	free(st->md5);
	st->md5 = NULL;
}

/* the framemd5 file: "#tb 0: <num>/<den>" gives the rate, every other line's last comma-separated field is an MD5 */
static int ref_read(stream_t *st)
{
	char path[300], line[256];
	FILE *f;
	int cap = 0;

	snprintf(path, sizeof(path), "%.159s/%.119s", T.dir, st->ref);
	f = fopen(path, "r");
	if (!f)
		return -1;
	st->n_ref = 0;
	st->fps_num = 30;
	st->fps_den = 1;
	while (fgets(line, sizeof(line), f)) {
		char *p = strrchr(line, ',');
		int num, den;

		if (line[0] == '#') {
			if (sscanf(line, "#tb 0: %d/%d", &num, &den) == 2 && num > 0 && den > 0) {
				st->fps_num = den;
				st->fps_den = num;
			}
			continue;
		}
		if (!p)
			continue;
		p++;
		while (*p == ' ')
			p++;
		if (strlen(p) < 32)
			continue;
		if (st->n_ref == cap) {
			char (*nm)[33];

			cap = cap ? cap * 2 : 1024;
			nm = realloc(st->md5, sizeof(*nm) * (size_t)cap);
			if (!nm) {
				fclose(f);
				return -1;
			}
			st->md5 = nm;
		}
		memcpy(st->md5[st->n_ref], p, 32);
		st->md5[st->n_ref][32] = 0;
		st->n_ref++;
	}
	fclose(f);
	return st->n_ref > 0 ? 0 : -1;
}

/* ---- the pictures ---------------------------------------------------------------------------------------------- */
static void picture(const thevc_picture *p)
{
	stream_t *st = T.st;

	T.outputs++;
	T.t_last = thp_time_us();
	if (T.exact) {
		hevc_md5 m;
		uint8_t dig[16];
		char hex[33];
		const uint32_t i = (uint32_t)p->index;
		int eq;

		hevc_md5_init(&m);
		for (int y = 0; y < p->height; y++)
			hevc_md5_update(&m, p->y + (size_t)y * p->stride_y, (size_t)p->width);
		for (int y = 0; y < (p->height + 1) / 2; y++)
			hevc_md5_update(&m, p->u + (size_t)y * p->stride_c, (size_t)(p->width + 1) / 2);
		for (int y = 0; y < (p->height + 1) / 2; y++)
			hevc_md5_update(&m, p->v + (size_t)y * p->stride_c, (size_t)(p->width + 1) / 2);
		hevc_md5_final(&m, dig);
		for (int k = 0; k < 16; k++)
			snprintf(hex + 2 * k, 3, "%02x", dig[k]);
		eq = (int)i < st->n_ref && !memcmp(hex, st->md5[i], 32);
		T.equal += (uint32_t)eq;
		if (!eq)
			log_line("PIC %s %u dec=%u poc=%d md5=BAD %s, the reference's %s", st->name, i, (unsigned)p->decode_index,
			         p->poc, hex, (int)i < st->n_ref ? st->md5[i] : "(none)");
	}
}

/* the pictures ready now: 0, or -1 when the decoder says the end or an error */
static int drain(thevc *d)
{
	thevc_picture p;
	int r;

	while ((r = thevc_get_picture(d, &p)) == 1) {
		picture(&p);
		thevc_release_picture(d, &p);
	}
	return r < 0 ? -1 : 0;
}

/* ---- (leaf 1.5.5) the paced pass (PACED): a player's display -------------------------------------------------------
   The timed pass with a display of its own thread, as a player has one (the feeding thread reads the disk and feeds
   as fast as the decoder takes the bytes; Annex B in pieces of PACE_PIECE then, so that a picture's feed time is
   known within 64 KB). The display takes every picture as soon as it comes out of the decoder while it holds fewer
   than 3 (the one on the screen and two ahead - tee_hevc.h's limit), shows picture k at its deadline
   t_start + k / fps (the stream's frame rate from its reference) - or when it comes, if that is later - and releases
   the one on the screen when it shows the next. It looks every millisecond (every deadline when it holds 3).
     start buffer   PACED<ms> (PACED alone: PACED_MS): t_start is the moment the first picture came out plus this;
                    the decoder fills its buffers meanwhile. The schedule never moves after that: a late picture does
                    not shift the deadlines after it (a player without dropping shows it at once and catches up).
     late           a picture that came out more than 1 ms (the display's step) after its deadline; lateness = the
                    moment it came out - its deadline.
     counted        shown=<pictures shown> late=<late pictures> late_max=<the longest lateness, ms>
                    late_mean=<the lateness summed over all shown pictures / shown, ms> latency=<the mean time from
                    the moment thevc_feed took the piece or sample a picture's first slice segment began in to the
                    moment the picture was shown, ms> start=<from the first piece taken to the first picture shown,
                    ms: the decoder's first picture plus the start buffer>. The pass's fps is then the display's. */
#define PACED_MS      500
#define PACE_PIECE    (64u << 10)
#define FED_CAP       (1u << 16)             /* pieces / samples whose feed time is kept (beyond: no latency) */

static uint64_t deadline(uint32_t k)
{
	return T.t_start + (uint64_t)k * (uint64_t)T.st->fps_den * 1000000ull / (uint64_t)T.st->fps_num;
}

/* (the display thread) 0, or -1 when the decoder said the end (or stopped) and every picture it gave is shown;
   *wake: when to look again */
static int paced_step(thevc *d, uint64_t *wake)
{
	const uint64_t now = thp_time_us();
	thevc_picture p;

	while (!T.q_end && T.qn < 3) {
		const int r = thevc_get_picture(d, &p);

		if (r < 0)
			T.q_end = 1;
		if (r != 1)
			break;
		T.q[T.qn] = p;
		T.q_ready[T.qn] = now;
		T.qn++;
		T.outputs++;
		if (!T.t_start)
			T.t_start = now + (uint64_t)T.paced_ms * 1000u;
	}
	for (;;) {
		const int nx = T.q_shown ? 1 : 0;
		uint64_t dl, at, fed;

		if (nx >= T.qn)
			break;
		dl = deadline(T.shown);
		if (now < dl)
			break;
		at = T.q_ready[nx] > dl ? T.q_ready[nx] : dl;
		if (T.q_ready[nx] > dl + 1000)
			T.late++;
		if (T.q_ready[nx] > dl) {
			T.late_sum += T.q_ready[nx] - dl;
			if (T.q_ready[nx] - dl > T.late_max)
				T.late_max = T.q_ready[nx] - dl;
		}
		fed = T.fed_t && T.q[nx].pts >= 0 && T.q[nx].pts < FED_CAP ? T.fed_t[T.q[nx].pts] : 0;
		if (fed && at > fed) {
			T.lat_sum += (double)(at - fed);
			T.lat_n++;
		}
		if (!T.t_first_shown)
			T.t_first_shown = at;
		T.t_last = at;
		if (T.q_shown) {
			thevc_release_picture(d, &T.q[0]);
			memmove(&T.q[0], &T.q[1], sizeof(T.q[0]) * (size_t)(T.qn - 1));
			memmove(&T.q_ready[0], &T.q_ready[1], sizeof(T.q_ready[0]) * (size_t)(T.qn - 1));
			T.qn--;
		}
		T.q_shown = 1;
		T.shown++;
	}
	if (T.q_end && T.qn <= (T.q_shown ? 1 : 0))
		return -1;
	*wake = now + 1000;
	if (T.qn == 3 && T.t_start) {
		const uint64_t dl = deadline(T.shown);

		if (dl > *wake)
			*wake = dl;                      /* (it holds 3: nothing to take before the next one is shown) */
	}
	return 0;
}

static void display_main(void *arg)
{
	thevc *d = arg;

	for (;;) {
		uint64_t wake = 0, now;

		if (T.disp_stop || *T.cancel || paced_step(d, &wake) < 0)
			break;
		now = thp_time_us();
		thp_sleep_us(wake <= now + 1000 ? 1000 : wake - now > 50000 ? 50000 : (int)(wake - now));
	}
	for (int i = 0; i < T.qn; i++)
		thevc_release_picture(d, &T.q[i]);
	T.qn = 0;
	thp_sync();
	T.disp_end = 1;
}

/* the pictures for the pass (the feeding thread): all ready now - or, with the paced display running, nothing to do
   (-1 once the display saw the end) */
static int take(thevc *d)
{
	if (T.paced)
		return T.disp_end ? -1 : 0;
	return drain(d);
}

/* the watchdog: nothing came out for STALL_US although the decoder neither ended nor stopped (a decoder bug: the
   test goes on with the next stream instead of hanging) */
static int stalled(void)
{
	const uint64_t now = thp_time_us(), last = T.t_last > T.t_wait ? T.t_last : T.t_wait;

	if (now - last < STALL_US)
		return 0;
	T.stalled = 1;
	return 1;
}

/* data to the decoder, fetching pictures while its input is full: 0, or -1 (the decoder stopped / cancelled) */
static int feed(thevc *d, const void *data, size_t n, int64_t pts)
{
	int r;

	if (!T.t_first)
		T.t_first = thp_time_us();
	T.t_wait = thp_time_us();
	for (;;) {
		if (T.paced && T.fed_t && pts >= 0 && pts < FED_CAP)
			T.fed_t[pts] = thp_time_us();    /* (the display reads it once a picture of this pts came out) */
		if ((r = thevc_feed(d, data, n, pts)) != 0)
			break;
		if (take(d) < 0 || *T.cancel || stalled())
			return -1;
		thp_sleep_us(1000);
	}
	T.bytes += n;
	return r < 0 ? -1 : take(d);
}

/* ---- the stream as MP4 would give it (LENGTH) ------------------------------------------------------------------ */
static int nal_type(const uint8_t *p, size_t n)
{
	return n >= 2 ? (p[0] >> 1) & 63 : -1;
}

static int is_vcl(int t)
{
	return t >= 0 && t <= 31;
}

static int au_start(int t)
{
	return (t >= HEVC_NAL_VPS && t <= HEVC_NAL_AUD) || t == HEVC_NAL_SEI_PREFIX || (t >= 41 && t <= 44) ||
	       (t >= 48 && t <= 55);
}

/* the hvcC record of the parameter sets before the first picture (head: the stream's first bytes); how many NAL units
   from the start it holds (the samples leave those out), -1 when there is no picture in head */
static int hvcc_build(const uint8_t *head, size_t n)
{
	static const int types[3] = { HEVC_NAL_VPS, HEVC_NAL_SPS, HEVC_NAL_PPS };
	size_t len = 23;
	int arrays = 0, before = -1;

	memset(T.hvcc, 0, 23);
	T.hvcc[0] = 1;
	T.hvcc[1] = 1;
	T.hvcc[2] = 0x60;
	T.hvcc[12] = 0x5D;
	T.hvcc[13] = 0xF0;
	T.hvcc[15] = 0xFC;
	T.hvcc[16] = 0xFD;
	T.hvcc[17] = 0xF8;
	T.hvcc[18] = 0xF8;
	T.hvcc[21] = 0x0F;                       /* lengthSizeMinusOne 3 */
	for (int t = 0; t < 3; t++) {
		size_t pos = 0, at = len;
		int count = 0, k = 0;

		len += 3;
		for (;; k++) {
			size_t s, e, next;
			int ty;

			if (!hevc_annexb_next(head + pos, n - pos, 0, &s, &e, &next))
				return -1;
			ty = nal_type(head + pos + s, e - s);
			if (is_vcl(ty)) {
				before = k;
				break;
			}
			if (ty == types[t] && e - s <= 0xFFFF && len + 2 + (e - s) <= HVCC_CAP) {
				T.hvcc[len] = (uint8_t)((e - s) >> 8);
				T.hvcc[len + 1] = (uint8_t)(e - s);
				memcpy(T.hvcc + len + 2, head + pos + s, e - s);
				len += 2 + (e - s);
				count++;
			}
			pos += next;
		}
		if (!count) {
			len = at;
			continue;
		}
		T.hvcc[at] = (uint8_t)(0x80 | types[t]);
		T.hvcc[at + 1] = (uint8_t)(count >> 8);
		T.hvcc[at + 2] = (uint8_t)count;
		arrays++;
	}
	T.hvcc[22] = (uint8_t)arrays;
	T.hvcc_size = len;
	return before;
}

/* ---- one pass of a stream ---------------------------------------------------------------------------------------- */
static void config_of(thevc_config *c, const thevc_info *in)
{
	thevc_default(c);
	c->entropy_spes = T.e;
	c->pixel_spes = T.p;
	c->fixed_split = T.fixed;
	c->switch_every = T.switch_n;
	c->col_wait = T.colwait;
	c->max_width = T.fit ? in->coded_width : 3840;
	c->max_height = T.fit ? in->coded_height : 2160;
	if (c->max_width < in->coded_width)
		c->max_width = in->coded_width;
	if (c->max_height < in->coded_height)
		c->max_height = in->coded_height;
	c->bands = T.bands;
	c->band_rows = T.rows;
	c->flight = T.flight;
	c->pictures = T.pics ? T.pics : T.fit ? 0 : T.pics_auto;
	c->split_try = T.split_try;
	c->swing = T.noswing ? -1 : 0;
	c->queue = T.queue1 ? 1 : 0;
	c->pixel_queue = T.pqueue2 ? 2 : 0;
	c->ref_wait = T.refwait;
	c->max_pictures = (int)T.limit;
	c->timeout_ms = TIMEOUT_MS;
	c->log = dec_log;
	if (T.length) {
		c->hvcc = T.hvcc;
		c->hvcc_size = T.hvcc_size;
	}
}

/* returns 0, or -1 with why set (it could not run to its end) */
static int run_pass(stream_t *st, const thevc_info *in, int skip_head, thevc_stats *ss, uint64_t *mem, char *why,
                    size_t why_n)
{
	char path[300], err[200];
	thevc_config c;
	thevc *d;
	s32 fd = -1;
	int ret = 0, eof = 0;
	int64_t au_index = 0;
	void *display = NULL;

	T.outputs = T.equal = 0;
	T.t_first = T.t_last = T.t_wait = 0;
	T.stalled = 0;
	T.paced = T.paced_ms >= 0 && !T.exact;
	T.disp_stop = T.disp_end = 0;
	T.qn = T.q_shown = T.q_end = 0;
	T.t_start = T.t_first_shown = 0;
	T.shown = T.late = T.lat_n = 0;
	T.late_max = T.late_sum = 0;
	T.lat_sum = 0;
	if (T.fed_t)
		memset((void *)T.fed_t, 0, FED_CAP * sizeof(uint64_t));
	T.bytes = 0;
	config_of(&c, in);
	c.check_hash = T.exact && T.hashsei;
	d = thevc_open(&c, err, sizeof(err));
	if (!d) {
		snprintf(why, why_n, "open: %.180s", err);
		return -1;
	}
	*mem = thevc_memory_size(&c);
	snprintf(path, sizeof(path), "%.159s/%.95s.hevc", T.dir, st->name);
	if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0) {
		snprintf(why, why_n, "cannot open %.200s", path);
		thevc_close(d);
		return -1;
	}
	if (T.paced) {
		/* (the display: a thread of its own, above the feeding one as a player's) */
		thp_sync();
		display = thp_thread_start(display_main, d, 900, 0, "th_display");
		if (!display) {
			snprintf(why, why_n, "no display thread for PACED");
			sysLv2FsClose(fd);
			thevc_close(d);
			return -1;
		}
	}
	if (!T.length) {
		/* Annex B in pieces of READ_CHUNK (PACED: each fed in pieces of PACE_PIECE) */
		int64_t piece = 0;

		while (!eof && !*T.cancel) {
			u64 got = 0;
			size_t at = 0, step;

			if (sysLv2FsRead(fd, T.buf, READ_CHUNK, &got) != 0) {
				snprintf(why, why_n, "read error on %.200s", path);
				ret = -1;
				break;
			}
			if (got == 0) {
				eof = 1;
				break;
			}
			step = T.paced ? PACE_PIECE : (size_t)got;
			for (; at < (size_t)got; at += step)
				if (feed(d, T.buf + at, (size_t)got - at < step ? (size_t)got - at : step, piece++) < 0)
					break;
			if (at < (size_t)got)
				break;
		}
	} else {
		/* access units of length-prefixed NAL units (the first skip_head NAL units are in the hvcC record) */
		size_t len = 0, pos = 0, au_len = 0;
		int au_vcl = 0, k = 0;

		for (;;) {
			size_t s, e, next;

			if (*T.cancel)
				break;
			if (hevc_annexb_next(T.buf + pos, len - pos, eof, &s, &e, &next)) {
				const uint8_t *nal = T.buf + pos + s;
				const size_t n = e - s;
				const int t = nal_type(nal, n);

				pos += next;
				if (k++ < skip_head)
					continue;
				if (au_vcl && (au_start(t) || (is_vcl(t) && n > 2 && (nal[2] & 0x80)))) {
					if (feed(d, T.au, au_len, au_index++) < 0)
						break;
					au_len = 0;
					au_vcl = 0;
				}
				if (au_len + 4 + n > AU_CAP) {
					snprintf(why, why_n, "an access unit larger than %u bytes", AU_CAP);
					ret = -1;
					break;
				}
				T.au[au_len] = (uint8_t)(n >> 24);
				T.au[au_len + 1] = (uint8_t)(n >> 16);
				T.au[au_len + 2] = (uint8_t)(n >> 8);
				T.au[au_len + 3] = (uint8_t)n;
				memcpy(T.au + au_len + 4, nal, n);
				au_len += 4 + n;
				au_vcl |= is_vcl(t);
				if (t == HEVC_NAL_EOS || t == HEVC_NAL_EOB) {
					if (feed(d, T.au, au_len, au_vcl ? au_index++ : -1) < 0)
						break;
					au_len = 0;
					au_vcl = 0;
				}
				continue;
			}
			pos += next;
			if (eof) {
				if (au_len && feed(d, T.au, au_len, au_vcl ? au_index++ : -1) < 0)
					break;
				break;
			}
			memmove(T.buf, T.buf + pos, len - pos);
			len -= pos;
			pos = 0;
			if (len == BUF_CAP) {
				snprintf(why, why_n, "a NAL unit larger than %u bytes", BUF_CAP);
				ret = -1;
				break;
			}
			{
				const size_t ask = BUF_CAP - len < READ_CHUNK ? BUF_CAP - len : READ_CHUNK;
				u64 got = 0;

				if (sysLv2FsRead(fd, T.buf + len, ask, &got) != 0) {
					snprintf(why, why_n, "read error on %.200s", path);
					ret = -1;
					break;
				}
				len += (size_t)got;
				if (got == 0)
					eof = 1;
			}
		}
	}
	sysLv2FsClose(fd);
	thevc_end_of_stream(d);
	T.t_wait = thp_time_us();
	while (!*T.cancel && take(d) == 0 && !stalled())
		thp_sleep_us(1000);
	if (display) {
		T.disp_stop = 1;                     /* (it gives back what it holds before it ends) */
		thp_sync();
		thp_thread_join(display);
	}
	thevc_get_stats(d, ss);
	if (T.stalled && !thevc_error(d)) {
		snprintf(why, why_n, "no picture for %d s, the decoder neither ended nor stopped", STALL_US / 1000000);
		ret = -1;
	} else if (thevc_error(d)) {
		snprintf(why, why_n, "%.200s", thevc_error(d));
		if (strstr(thevc_error(d), "did not answer"))
			T.hung = 1;
		ret = -1;
	}
	thevc_close(d);
	return ret;
}

/* ---- one stream ---------------------------------------------------------------------------------------------- */
static int pct(double v)
{
	return (int)(v * 100.0 + 0.5);
}

/* returns the stream's mismatches; *error set when it could not run to its end */
static uint32_t run_stream(stream_t *st, int *error)
{
	char path[300], why[260] = "", busy[64], work[64], kinds[8];
	thevc_info in;
	thevc_stats ts, es;
	uint64_t mem = 0;
	double fps = 0, efps = 0, mbps = 0;
	uint32_t timed_out = 0;
	int skip_head = 0, ok_timed = 1;
	char paced[200] = "";
	s32 fd = -1;
	u64 got = 0;

	*error = 0;
	memset(&ts, 0, sizeof(ts));
	memset(&es, 0, sizeof(es));
	T.st = st;
	/* the stream's head: its size, its parameter sets */
	snprintf(path, sizeof(path), "%.159s/%.95s.hevc", T.dir, st->name);
	if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0 || sysLv2FsRead(fd, T.buf, READ_CHUNK, &got) != 0) {
		snprintf(why, sizeof(why), "cannot read %.200s", path);
		if (fd >= 0)
			sysLv2FsClose(fd);
		*error = 1;
		goto out;
	}
	sysLv2FsClose(fd);
	if (thevc_probe(T.buf, (size_t)got, 0, &in) != 1) {
		snprintf(why, sizeof(why), "no SPS in its first MB");
		*error = 1;
		goto out;
	}
	if (T.length && (skip_head = hvcc_build(T.buf, (size_t)got)) < 0) {
		snprintf(why, sizeof(why), "no picture in its first MB");
		*error = 1;
		goto out;
	}
	if (!T.notimed && !*T.cancel) {
		T.exact = 0;
		if (run_pass(st, &in, skip_head, &ts, &mem, why, sizeof(why)) != 0)
			*error = 1, ok_timed = 0;
		if (T.t_last > T.t_first && T.t_first)
			fps = T.outputs / ((double)(T.t_last - T.t_first) / 1e6);
		timed_out = T.outputs;
		if (T.paced_ms >= 0) {
			/* (leaf 1.5.5) the paced display's count (see the paced pass) */
			const double n = T.shown ? (double)T.shown : 1.0;

			snprintf(paced, sizeof(paced), " paced=%d shown=%u late=%u late_max=%.1f late_mean=%.2f latency=%.0f "
			         "start=%.0f", T.paced_ms, T.shown, T.late, (double)T.late_max / 1000.0,
			         (double)T.late_sum / 1000.0 / n, T.lat_n ? T.lat_sum / 1000.0 / T.lat_n : 0.0,
			         T.t_first_shown > T.t_first && T.t_first ? (double)(T.t_first_shown - T.t_first) / 1000.0 : 0.0);
		}
	}
	if (!T.noexact && !*T.cancel && !T.hung && ok_timed) {
		T.exact = 1;
		if (run_pass(st, &in, skip_head, &es, &mem, why, sizeof(why)) != 0)
			*error = 1;
		if (T.t_last > T.t_first && T.t_first)
			efps = T.outputs / ((double)(T.t_last - T.t_first) / 1e6);
	}
	if (T.notimed)
		ts = es;
	{
		/* the stream's rate: its file's bits over its pictures (also with LIMIT) */
		sysFSStat fs;

		if (sysLv2FsStat(path, &fs) == 0 && st->n_ref > 0)
			mbps = (double)fs.st_size * 8.0 * st->fps_num / st->fps_den / st->n_ref / 1e6;
	}
out:
	{
		const int want = T.limit && T.limit < (uint32_t)st->n_ref ? (int)T.limit : st->n_ref;
		const uint32_t out_n = T.noexact ? timed_out : T.outputs;
		int n = 0, m = 0;

		for (int k = 0; k < ts.spes && k < 6; k++) {
			n += snprintf(busy + n, sizeof(busy) - (size_t)n, "%s%d", k ? "," : "", pct(ts.spe_busy[k]));
			m += snprintf(work + m, sizeof(work) - (size_t)m, "%s%d", k ? "," : "", pct(ts.spe_work[k]));
			kinds[k] = ts.spe_kind[k] == 0 ? 'E' : ts.spe_kind[k] == 1 ? 'P' : '-';
		}
		kinds[ts.spes > 0 && ts.spes <= 6 ? ts.spes : 0] = 0;
		if (!n)
			busy[0] = work[0] = 0;
		if (!why[0] && !*error) {
			if (!T.noexact && (T.limit ? out_n == 0 || out_n > (uint32_t)want : out_n != (uint32_t)st->n_ref))
				snprintf(why, sizeof(why), "%u pictures out, the reference has %d", out_n, st->n_ref);
			else if (!T.noexact && T.equal != out_n)
				snprintf(why, sizeof(why), "%u of %u output pictures differ from the reference", out_n - T.equal,
				         out_n);
			else if (es.hash_mismatch)
				snprintf(why, sizeof(why), "%d pictures differ from their picture hash SEI", es.hash_mismatch);
			else if (!T.notimed && !T.limit && timed_out != (uint32_t)st->n_ref)
				snprintf(why, sizeof(why), "the timed pass gave %u pictures, the reference has %d", timed_out,
				         st->n_ref);
		}
		log_line("MODULE %s pictures=%d output=%u equal=%u want=%d fps=%.2f exact_fps=%.2f size=%dx%d rate=%d/%d "
		         "mbps=%.2f mode=%s split=%dx%d auto=%d bands=%d rows=%d flight=%d pics=%d queue=%d pqueue=%d refwait=%d "
		         "colwait=%d "
		         "entropy_ms=%.3f pixel_ms=%.3f busy=%s work=%s kinds=%s final=%dx%d ent=%.2f switches=%d switch_ms=%.1f "
		         "follows=%d eretries=%d ewait=%.0f recgrow=%d wait_input=%.0f wait_buffers=%.0f wait_flight=%.0f "
		         "wait_pools=%.0f "
		         "busy_ms=%.0f ppu_ms=%.0f px_refs=%.0f px_rows=%.0f px_rec=%.0f retries=%d skipped=%d "
		         "hash_checked=%d hash_mismatch=%d memory=%llu trials=%d kept=%d swings=%d%s status=%s%s%s", st->name,
		         T.noexact ? ts.decoded : es.decoded, out_n, T.noexact ? 0 : T.equal, want, fps, efps, in.width,
		         in.height, st->fps_num, st->fps_den, mbps, T.length ? "length" : "annexb", T.e, T.p, !T.fixed, T.bands,
		         T.rows ? T.rows : 1, T.flight, T.pics ? T.pics : T.fit ? 0 : T.pics_auto, T.queue1 ? 1 : 2,
		         T.pqueue2 ? 2 : 1, T.refwait, T.colwait,
		         ts.entropy_ms, ts.pixel_ms,
		         busy[0] ? busy : "-", work[0] ? work : "-", kinds[0] ? kinds : "-", ts.entropy_spes,
		         ts.spes - ts.entropy_spes, ts.entropy_spes_mean, ts.switches + es.switches, ts.switch_ms,
		         ts.entropy_follows, ts.entropy_retries + es.entropy_retries, ts.e_wait_col_ms,
		         ts.rec_grows + es.rec_grows, ts.wait_input_ms,
		         ts.wait_buffers_ms, ts.wait_flight_ms, ts.wait_pools_ms, ts.busy_ms, ts.ppu_ms, ts.px_wait_refs_ms,
		         ts.px_wait_rows_ms, ts.px_wait_rec_ms, ts.retries + es.retries, es.skipped, es.hash_checked,
		         es.hash_mismatch, (unsigned long long)mem, ts.split_trials + es.split_trials,
		         ts.split_kept + es.split_kept, ts.swing_switches + es.swing_switches, paced,
		         why[0] || *error ? "FAILED" : "OK", why[0] ? " " : "", why);
		if (T.noexact)
			return why[0] || *error ? 1 : 0;
		{
			uint32_t mm = out_n - T.equal;

			if (!T.limit && out_n < (uint32_t)st->n_ref)
				mm += (uint32_t)st->n_ref - out_n;
			if ((why[0] || *error) && mm == 0)
				mm = 1;
			return mm;
		}
	}
}

/* ---- the run ------------------------------------------------------------------------------------------------- */
static int cmp_name(const void *a, const void *b)
{
	return strcmp(((const stream_t *)a)->name, ((const stream_t *)b)->name);
}

static int exists(const char *name)
{
	char path[300];
	sysFSStat st;

	snprintf(path, sizeof(path), "%.159s/%.120s", T.dir, name);
	return sysLv2FsStat(path, &st) == 0;
}

static const char *mb_of(char buf[24], uint64_t bytes)
{
	snprintf(buf, 24, "%.1f", (double)bytes / 1048576.0);
	return buf;
}

/* the decoder's memory set up for 3840x2160 with n picture buffers (the flags' other settings) */
static uint64_t mem_for(int n)
{
	thevc_info in;
	thevc_config c;
	const int keep = T.pics_auto;

	memset(&in, 0, sizeof(in));
	in.coded_width = 3840;
	in.coded_height = 2160;
	T.pics_auto = n;
	config_of(&c, &in);
	T.pics_auto = keep;
	return thevc_memory_size(&c);
}

/* (leaf 1.5.5) the 4K set-up's picture buffers from the memory left after the test's own buffers: as many as fit
   (PICS_AUTO_MIN .. PICS_AUTO_MAX: at 4K more pictures in flight beside a DPB of 6) with MEM_KEEP still free - for
   the SPEs' thread groups (lv2 takes a 256 KB context for each from the user memory: six at thevc_open, one at every
   switch of a program), the threads' stacks, the streams' references and the heap's growth in its steps: newlib
   never gives memory back, and a decoder that takes the last of it leaves the next SPU thread group none
   (0x80010004, TEE VP9's trap with 1 MB left). The console's 211 MB app: 12 with Annex B, 11 with LENGTH (its 11 MB
   of sample buffers). Fewer than PICS_AUTO_MIN fit: 0, the decoder's default (10 at 4K) */
#define PICS_AUTO_MIN 10
#define PICS_AUTO_MAX 13
#define MEM_KEEP      (8u << 20)

static void pictures_auto(void)
{
	uint32_t tot = 0, av = 0;

	T.pics_auto = 0;
	T.mem_auto = 0;
	if (thp_mem_info(&tot, &av) != 0)
		return;
	T.mem_free = av;
	for (int k = PICS_AUTO_MIN; k <= PICS_AUTO_MAX; k++) {
		const uint64_t m = mem_for(k);

		if (m + MEM_KEEP > av)
			break;
		T.pics_auto = k;
		T.mem_auto = m;
	}
}

static int num_flag(const char *name, const char *key, int *v)
{
	const size_t k = strlen(key);

	if (strncmp(name, key, k) || name[k] < '0' || name[k] > '9' || strchr(name, '.'))
		return 0;
	*v = atoi(name + k);
	return 1;
}

int module_run(const char *dir, const volatile int *cancel)
{
	static stream_t streams[MAX_STREAMS];
	sysFSDirent e;
	u64 nread = 0;
	s32 dfd;
	int n = 0, skipped = 0, outcome = RUN_OK, errors = 0;
	uint32_t pictures = 0, mismatches = 0, done = 0, tot = 0, av = 0;
	char list[512];
	size_t ll = 0;

	memset(&T, 0, sizeof(T));
	T.cancel = cancel;
	T.e = 1;                                 /* (the decoder's default: 1 + 5, the split following the load) */
	T.p = 5;
	T.paced_ms = -1;
	snprintf(T.dir, sizeof(T.dir), "%s", dir);
	if (sysLv2FsOpenDir(dir, &dfd) != 0) {
		log_line("MODULE FAILED: no folder %s", dir);
		return RUN_INCOMPLETE;
	}
	while (sysLv2FsReadDir(dfd, &e, &nread) == 0 && nread > 0) {
		const size_t l = strlen(e.d_name);
		int v;

		if (num_flag(e.d_name, "LIMIT", &v)) {
			T.limit = (uint32_t)v;
			continue;
		}
		if ((!strncmp(e.d_name, "SPLIT", 5) || !strncmp(e.d_name, "AUTO", 4)) && !strchr(e.d_name, '.')) {
			const int fixed = e.d_name[0] == 'S';
			int a = 0, b = 0;

			if (sscanf(e.d_name + (fixed ? 5 : 4), "%dx%d", &a, &b) == 2 && a >= 1 && b >= 1 && a + b <= THP_MAX_SPES) {
				T.e = a;
				T.p = b;
				T.fixed = fixed;
			}
			continue;
		}
		if (num_flag(e.d_name, "SWITCH", &T.switch_n))
			continue;
		if (!strcmp(e.d_name, "PACED")) {
			T.paced_ms = PACED_MS;
			continue;
		}
		if (num_flag(e.d_name, "PACED", &T.paced_ms))
			continue;
		if (!strcmp(e.d_name, "TRY") || !strcmp(e.d_name, "TRYSWING")) {
			T.split_try = e.d_name[3] ? 2 : 1;
			continue;
		}
		if (!strcmp(e.d_name, "NOSWING")) {
			T.noswing = 1;
			continue;
		}
		if (!strcmp(e.d_name, "COLWAIT")) {
			T.colwait = 1;
			continue;
		}
		if (num_flag(e.d_name, "BANDS", &T.bands) || num_flag(e.d_name, "ROWS", &T.rows) ||
		    num_flag(e.d_name, "FLIGHT", &T.flight) || num_flag(e.d_name, "PICS", &T.pics))
			continue;
		if (!strcmp(e.d_name, "QUEUE1")) {
			T.queue1 = 1;
			continue;
		}
		if (!strcmp(e.d_name, "PQUEUE2")) {
			T.pqueue2 = 1;
			continue;
		}
		if (!strcmp(e.d_name, "REFWAIT")) {
			T.refwait = 1;
			continue;
		}
		if (!strcmp(e.d_name, "FIT")) {
			T.fit = 1;
			continue;
		}
		if (!strcmp(e.d_name, "LENGTH")) {
			T.length = 1;
			continue;
		}
		if (!strcmp(e.d_name, "HASHSEI")) {
			T.hashsei = 1;
			continue;
		}
		if (!strcmp(e.d_name, "NOTIMED")) {
			T.notimed = 1;
			continue;
		}
		if (!strcmp(e.d_name, "NOEXACT")) {
			T.noexact = 1;
			continue;
		}
		if (l > 5 && !strcmp(e.d_name + l - 5, ".hevc") && l - 5 < sizeof(streams[0].name)) {
			char vt[120], fm[120];

			snprintf(vt, sizeof(vt), "%.*s.vt.framemd5", (int)(l - 5), e.d_name);
			snprintf(fm, sizeof(fm), "%.*s.framemd5", (int)(l - 5), e.d_name);
			if (!exists(vt) && !exists(fm)) {
				log_line("MODULE %s: no %s - skipped", e.d_name, fm);
				skipped++;
				continue;
			}
			if (n < MAX_STREAMS) {
				memset(&streams[n], 0, sizeof(streams[n]));
				snprintf(streams[n].name, sizeof(streams[n].name), "%.*s", (int)(l - 5), e.d_name);
				snprintf(streams[n].ref, sizeof(streams[n].ref), "%s", exists(vt) ? vt : fm);
				n++;
			}
		}
	}
	sysLv2FsCloseDir(dfd);
	if (T.bands < 0 || T.bands > 2)
		T.bands = 0;
	if (T.notimed && T.noexact)
		T.notimed = 0;
	qsort(streams, (size_t)n, sizeof(streams[0]), cmp_name);
	for (int i = 0; i < n && ll < sizeof(list) - 100; i++)
		ll += (size_t)snprintf(list + ll, sizeof(list) - ll, "%s%s", i ? " " : "", streams[i].name);
	list[ll] = 0;
	thp_mem_info(&tot, &av);
	log_line("MODULE start: tee_hevc %s, %d entropy + %d pixel SPEs %s%s, bands %d (rows %d), flight %d, pictures %d, "
	         "queue %d, references %s, collocated pictures %s, %s, %s; %d streams with a reference (%s)%s; "
	         "LIMIT %u%s%s%s%s%s%s%s; user memory %u of %u bytes free", TEE_HEVC_VERSION, T.e, T.p,
	         T.fixed ? "for good (SPLIT)" : "at the start, the split following the load", T.switch_n ? " (SWITCH: an SPE "
	         "switches its program every few pictures)" : "", T.bands, T.rows ? T.rows : 1, T.flight, T.pics,
	         T.queue1 ? 1 : 2, T.refwait ? "complete (REFWAIT)" : "followed",
	         T.colwait ? "complete (COLWAIT)" : "followed", T.length ? "LENGTH (hvcC samples)" : "Annex B",
	         T.fit ? "FIT" : "set up for 3840x2160", n, n ? list : "none", skipped ? ", some skipped" : "", T.limit,
	         T.limit ? " pictures per stream" : " (none: whole streams)", T.hashsei ? "; HASHSEI" : "",
	         T.notimed ? "; NOTIMED" : "", T.noexact ? "; NOEXACT" : "", T.paced_ms >= 0 ? "; PACED" : "",
	         T.split_try == 2 ? "; TRYSWING (every look at the split tries a swinging SPE)" :
	         T.split_try ? "; TRY (every look at the split tries one)" : "", T.noswing ? "; NOSWING" : "", (unsigned)av,
	         (unsigned)tot);
	if (n == 0) {
		log_line("MODULE DONE streams=0 pictures=0 mismatches=0 (no streams)");
		return RUN_INCOMPLETE;
	}
	thp_set_log(dec_log);
	/* (Annex B reads pieces of READ_CHUNK; LENGTH puts NAL units together in BUF_CAP and access units in AU_CAP) */
	T.buf = malloc(T.length ? BUF_CAP : READ_CHUNK);
	T.au = malloc(T.length ? AU_CAP : 16);
	T.hvcc = malloc(HVCC_CAP);
	if (T.paced_ms >= 0 && !T.notimed)
		T.fed_t = calloc(FED_CAP, sizeof(uint64_t));
	if (!T.buf || !T.au || !T.hvcc || (T.paced_ms >= 0 && !T.notimed && !T.fed_t)) {
		log_line("MODULE FAILED: no memory for the test's buffers");
		free(T.buf);
		free(T.au);
		free(T.hvcc);
		free((void *)T.fed_t);
		return RUN_INCOMPLETE;
	}
	if (T.paced_ms >= 0)
		log_line("MODULE paced: the timed pass with a display thread - pictures shown at the stream's frame rate from "
		         "%d ms after the first one came out (the start buffer), at most 3 held; late: out more than 1 ms after "
		         "its deadline%s", T.paced_ms, T.notimed ? " (NOTIMED: no timed pass, nothing paced)" : "");
	{
		/* (leaf 1.5.5) the memory budget */
		char a[24], b[24], k[24], f[24];

		if (!T.pics && !T.fit)
			pictures_auto();
		thp_mem_info(&tot, &av);
		if (T.pics || T.fit)
			log_line("MODULE memory: %s MB free after the test's buffers; picture buffers %s", mb_of(f, av),
			         T.pics ? "PICS (as the flag says)" : "FIT (each stream set up for its own size)");
		else if (T.pics_auto)
			log_line("MODULE memory: %s MB free after the test's buffers; the decoder set up for 3840x2160 with %d "
			         "picture buffers takes %s MB (%d: %s MB), %s MB kept free (SPU thread groups, threads, the "
			         "heap) - PICS<n> sets the count", mb_of(f, T.mem_free), T.pics_auto, mb_of(a, T.mem_auto),
			         PICS_AUTO_MIN, mb_of(b, mem_for(PICS_AUTO_MIN)), mb_of(k, MEM_KEEP));
		else
			log_line("MODULE memory: %s MB free after the test's buffers: %d picture buffers at 3840x2160 (%s MB) do "
			         "not fit with %s MB kept free - the decoder's default", mb_of(f, T.mem_free), PICS_AUTO_MIN,
			         mb_of(b, mem_for(PICS_AUTO_MIN)), mb_of(k, MEM_KEEP));
	}
	for (int i = 0; i < n && !*cancel && !T.hung; i++) {
		int error;

		if (ref_read(&streams[i]) != 0) {
			log_line("MODULE %s pictures=0 output=0 equal=0 status=FAILED its reference %s has no picture",
			         streams[i].name, streams[i].ref);
			errors++;
			stream_free(&streams[i]);
			continue;
		}
		mismatches += run_stream(&streams[i], &error);
		pictures += T.outputs;
		errors += error;
		done++;
		stream_free(&streams[i]);
	}
	log_line("MODULE DONE streams=%u pictures=%u mismatches=%u%s", done, pictures, mismatches,
	         *cancel ? " (cancelled)" : T.hung ? " (an SPE hung)" : errors ? " (streams with errors)" : "");
	if (*cancel)
		outcome = RUN_CANCELLED;
	else if (T.hung)
		outcome = RUN_INCOMPLETE;
	else if (mismatches || errors)
		outcome = RUN_CHECKS_FAILED;
	free(T.buf);
	free(T.au);
	free(T.hvcc);
	free((void *)T.fed_t);
	T.fed_t = NULL;
	return outcome;
}
