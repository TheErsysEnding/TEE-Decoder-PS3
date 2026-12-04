/* The building block's test - see tv9_test.h. Per stream (an IVF file, read into memory first, with ffmpeg's MD5 of
   every picture in <stream>.framemd5):
     check     every picture's MD5 against ffmpeg's (the default configuration)
     flush     the first blocks, a flush, then the stream again from its start: the pictures must be the same
     timing    no checks, the pictures released at once: pictures a second of wall time, for several configurations
   The test application's SPU threads must not run meanwhile: the building block starts its own. */
#include "tv9_test.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <sys/systime.h>
#include <lv2/systime.h>

#include "log.h"
#include "md5.h"
#include "screen.h"
#include "tee_vp9.h"
#include "tv9_plat.h"
#include "vshow.h"
#include "rsx_mc.h"

static void mod_log(const char *line)
{
	log_line("  [tee_vp9] %s", line);
}

static uint8_t *read_all(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n > 0 && (buf = malloc((size_t)n + 16)) != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	if (buf) {
		buf[n] = 0;
		*size = (size_t)n;
	}
	return buf;
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ffmpeg's framemd5: lines "stream, dts, pts, duration, size, md5"; returns the pictures */
static int load_md5(const char *path, char (**out)[33])
{
	size_t size = 0;
	char *text = (char *)read_all(path, &size), *p;
	char (*m)[33];
	int n = 0, cap = 0;

	*out = NULL;
	if (!text)
		return 0;
	for (p = text; *p; p++)
		cap += *p == '\n';
	m = malloc((size_t)(cap + 1) * 33);
	for (p = text; m && *p;) {
		char *end = strchr(p, '\n'), *q;

		if (end)
			*end = 0;
		q = strrchr(p, ',');
		if (*p != '#' && q) {
			while (*++q == ' ')
				;
			if (strlen(q) >= 32) {
				memcpy(m[n], q, 32);
				m[n][32] = 0;
				n++;
			}
		}
		if (!end)
			break;
		p = end + 1;
	}
	free(text);
	*out = m;
	return m ? n : 0;
}

static void picture_md5(const tvp9_picture *pic, char hex[33])
{
	md5_ctx c;

	md5_init(&c);
	for (int r = 0; r < pic->height; r++)
		md5_update(&c, pic->y + (size_t)r * (size_t)pic->stride_y, (size_t)pic->width);
	for (int r = 0; r < (pic->height + 1) / 2; r++)
		md5_update(&c, pic->u + (size_t)r * (size_t)pic->stride_c, (size_t)(pic->width + 1) / 2);
	for (int r = 0; r < (pic->height + 1) / 2; r++)
		md5_update(&c, pic->v + (size_t)r * (size_t)pic->stride_c, (size_t)(pic->width + 1) / 2);
	md5_final(&c, hex);
}

typedef struct {
	int pictures, equal, differ, first_bad;
	double seconds;
	tvp9_stats st;
	char err[200];
	int gap_at, last_index;         /* (check 2) the first picture number that did not come; the last that came */
	double gap_max_ms;              /* (0.2.2) the longest time between two pictures coming out, and after which one */
	int gap_max_after;
	uint64_t t_last;
} pass_result;

/* the stream's first `blocks` blocks (0: all) through decoder d; pictures compared with md5[] when check. end_stream
   1: the stream's end is told and every picture fetched; 0: until no picture comes for 200 ms; -1: back as soon as
   the last block is fed (pictures fetched meanwhile are released). Returns 0, or -1 on an error */
static int play_inner(tvp9 *d, const uint8_t *ivf, size_t size, int blocks, int end_stream, int check, char (*md5)[33], int nmd5,
                      pass_result *r, int show)
{
	size_t pos = 32;
	int fed = 0, eos = 0, idle = 0;
	const uint64_t t0 = sysGetSystemTime();

	memset(r, 0, sizeof(*r));
	r->first_bad = -1;
	r->gap_at = -1;
	r->last_index = -1;
	for (;;) {
		tvp9_picture pic;
		int moved = 0, g;

		if (pos + 12 <= size && (blocks <= 0 || fed < blocks)) {
			const uint32_t len = le32(ivf + pos);
			const int64_t pts = (int64_t)le32(ivf + pos + 4) | (int64_t)le32(ivf + pos + 8) << 32;
			int f;

			if (len > size - pos - 12) {
				snprintf(r->err, sizeof(r->err), "the IVF file ends inside a block");
				return -1;
			}
			f = tvp9_feed(d, ivf + pos + 12, len, pts);
			if (f < 0) {
				snprintf(r->err, sizeof(r->err), "block %d was refused: %s", fed, tvp9_error(d) ? tvp9_error(d) : "too large");
				return -1;
			}
			if (f == 1) {
				pos += 12 + len;
				fed++;
				moved = 1;
			}
		} else if (!eos) {
			if (end_stream < 0) {               /* (a seek: the blocks are fed, their frames are in the SPEs - stop here) */
				r->seconds = (double)(sysGetSystemTime() - t0) / 1e6;
				return 0;
			}
			if (end_stream)
				tvp9_end_of_stream(d);
			eos = 1;
		}
		/* (show 2: every picture is shown, in order - none is fetched while two are waiting for their vertical blank) */
		while ((g = show >= 2 && !vshow_room() ? 0 : tvp9_get_picture(d, &pic)) == 1) {
			/* (check 2: pictures may be missing - each is compared with ffmpeg's of its own number) */
			const int ix = check == 2 ? pic.index : r->pictures;

			if (check && ix >= 0 && ix < nmd5) {
				char hex[33];

				picture_md5(&pic, hex);
				if (!strcmp(hex, md5[ix]))
					r->equal++;
				else {
					if (r->first_bad < 0)
						r->first_bad = ix;
					r->differ++;
				}
			}
			if (check != 2 && pic.index != r->pictures && r->first_bad < 0)
				r->first_bad = r->pictures;     /* (the pictures count from 0) */
			if (check == 2 && pic.index != r->last_index + 1 && r->gap_at < 0)
				r->gap_at = r->last_index + 1;  /* (the first picture that did not come) */
			r->last_index = pic.index;
			{                               /* (0.2.2) the longest wait for a picture */
				const uint64_t t = sysGetSystemTime();

				if (r->pictures > 0 && (double)(t - r->t_last) / 1e3 > r->gap_max_ms) {
					r->gap_max_ms = (double)(t - r->t_last) / 1e3;
					r->gap_max_after = r->pictures - 1;
				}
				r->t_last = t;
			}
			r->pictures++;
			if (!show || !vshow_offer(&pic))    /* (shown: vshow keeps it until the RSX has drawn it) */
				tvp9_release_picture(d, &pic);
			if (show) {
				tvp9_picture old;

				while (vshow_poll(&old))
					tvp9_release_picture(d, &old);
			}
			moved = 1;
		}
		if (show) {
			tvp9_picture old;

			while (vshow_poll(&old))
				tvp9_release_picture(d, &old);
		}
		if (g < 0) {
			if (tvp9_error(d)) {
				snprintf(r->err, sizeof(r->err), "%s", tvp9_error(d));
				return -1;
			}
			break;                              /* the end: every picture is out */
		}
		if (moved)
			idle = 0;
		else {
			usleep(500);
			if (eos && !end_stream && ++idle > 400)
				break;                          /* (no end of stream asked for: 200 ms without a picture) */
			if (++idle > 40000) {
				snprintf(r->err, sizeof(r->err), "no picture and no room for 20 s");
				return -1;
			}
		}
	}
	r->seconds = (double)(sysGetSystemTime() - t0) / 1e6;
	tvp9_get_stats(d, &r->st);
	return 0;
}

/* ... show: every picture is offered to vshow (the caller has called vshow_begin); none is held when this returns */
static int play_show(tvp9 *d, const uint8_t *ivf, size_t size, int blocks, int end_stream, int check, char (*md5)[33], int nmd5,
                     pass_result *r, int show)
{
	const int rc = play_inner(d, ivf, size, blocks, end_stream, check, md5, nmd5, r, show);

	if (show) {
		tvp9_picture old;

		while (vshow_drain(&old))
			tvp9_release_picture(d, &old);
	}
	return rc;
}

static int play(tvp9 *d, const uint8_t *ivf, size_t size, int blocks, int end_stream, int check, char (*md5)[33], int nmd5,
                pass_result *r)
{
	return play_show(d, ivf, size, blocks, end_stream, check, md5, nmd5, r, 0);
}

/* (3.76) the stream being tested is larger than 2560 x 1440 (4K): the decoder is opened for its size, with fewer
   frames in the pixel stage and fewer picture buffers by default (a 4K picture buffer is 13.5 MB) */
static int big_w, big_h;
int tv9_test_norsx, tv9_test_nostrips, tv9_test_onlyrsx, tv9_test_vanced;
static uint32_t o_epool, o_rpool;       /* (3.77) the next open's pools of records and RSX slots (0: the block's default) */
static uint32_t o_input;                /* (3.92) the next open's input bytes (0: open_cfg's / the block's default) */
static int o_slots;

static tvp9 *open_cfg(int ent, int pix, int tasks, int pictures, int rsx, char *err, int errlen)
{
	tvp9_config c;

	tvp9_default(&c);
	c.rsx = rsx;
	c.entropy_spes = ent;
	c.pixel_spes = pix;
	if (big_w) {                        /* (with the RSX its 38 MB of prediction surfaces come on top) */
		c.max_width = big_w;
		c.max_height = big_h;
		c.tasks = rsx ? 3 : 4;
		c.pictures = rsx ? 6 : 7;
		if (rsx)
			c.input_bytes = 3u << 20;       /* (a 4K block is at most 1.1 MB; every MB counts with the RSX) */
	}
	if (tasks)
		c.tasks = tasks;
	if (pictures)
		c.pictures = pictures;
	c.entropy_pool = o_epool;
	c.records_pool = o_rpool;
	c.rsx_slots = o_slots;
	if (o_input)
		c.input_bytes = o_input;       /* (3.92) TEE Vanced's input sizes */
	c.log = mod_log;
	{
		tvp9 *d = tvp9_open(&c, err, errlen);

		if (d && rsx && tv9_test_nostrips)
			rsx_mc_strips(0);               /* (3.76) the frame-shaped prediction surface (the RSX part sets up at the first key frame) */
		return d;
	}
}

/* (0.2.2) the records of an IVF file's packets [from, to) appended to out (12-byte header + data each); returns the
   new length, or 0 when the file has fewer packets */
static size_t ivf_take(const uint8_t *ivf, size_t size, int from, int to, uint8_t *out, size_t at)
{
	size_t pos = 32;
	int k = 0;

	while (pos + 12 <= size && k < to) {
		const uint32_t len = le32(ivf + pos);

		if (len > size - pos - 12)
			return 0;
		if (k >= from) {
			memcpy(out + at, ivf + pos, 12 + len);
			at += 12 + len;
		}
		pos += 12 + len;
		k++;
	}
	return k == to ? at : 0;
}

/* (0.2.2) a change of size without a flush, as a player that switches quality makes it: one stream made of YouTube's
   1440p blizzard (pictures 0 - 119), a 1080p encode of the same clip (120 - 299, from its key frame at 120) and the
   1440p clip again from its key frame at 400 (400 - 599). Every picture against ffmpeg's, with and without the RSX;
   then the same for time, with the longest wait for a picture */
static int switch_test(const char *dir)
{
	static const struct {
		const char *file, *md5;
		int from, to;
	} part[3] = { { "sonder_hard_yt_blizzard.ivf", "sonder_hard_yt_blizzard.framemd5", 0, 120 },
		          { "switch_b1080.ivs", "switch_b1080.framemd5", 120, 300 },
		          { "sonder_hard_yt_blizzard.ivf", "sonder_hard_yt_blizzard.framemd5", 400, 600 } };
	uint8_t *ivf = NULL;
	char (*md5)[33] = NULL;
	size_t at = 32;
	int nmd5 = 0, bad = 0;

	/* one part after the other: its file read, its packets copied, the file freed - the decoder needs the memory */
	log_line("SWITCH: the building block tee_vp9 %s - a key frame of another size without a flush", TEE_VP9_VERSION);
	ivf = malloc(16u << 20);                /* (the three parts: about 12 MB) */
	md5 = malloc((size_t)(120 + 180 + 200) * 33);
	if (!ivf || !md5) {
		log_line("SWITCH: no memory for the test stream");
		bad = 1;
		goto out;
	}
	for (int k = 0; k < 3; k++) {
		char path[200];
		size_t size = 0, need = 32;
		uint8_t *src;
		char (*m)[33] = NULL;
		int nm;

		snprintf(path, sizeof(path), "%s/%s", dir, part[k].file);
		src = read_all(path, &size);
		snprintf(path, sizeof(path), "%s/%s", dir, part[k].md5);
		nm = load_md5(path, &m);
		if (src && nm >= part[k].to) {
			if (k == 0)
				memcpy(ivf, src, 32);
			need = 0;                       /* (the bytes of this part's packets, against the buffer) */
			for (size_t pos = 32, n = 0; pos + 12 <= size && n < (size_t)part[k].to; n++) {
				const size_t len = 12 + le32(src + pos);

				if (n >= (size_t)part[k].from)
					need += len;
				pos += len;
			}
			if (!need || at + need > (16u << 20))
				need = 0;
			else
				at = ivf_take(src, size, part[k].from, part[k].to, ivf, at);
			for (int i = part[k].from; i < part[k].to && need && at; i++)
				memcpy(md5[nmd5++], m[i], 33);
		}
		free(src);
		free(m);
		if (!src || nm < part[k].to || !need || !at) {
			log_line("SWITCH: %s or its %s missing, too short, or too big", part[k].file, part[k].md5);
			bad = 1;
			goto out;
		}
	}
	log_line("SWITCH: the test stream holds %d packets, %u KB", nmd5, (unsigned)(at >> 10));
	for (int pass = 0; pass < 4; pass++) {
		const int rsx = pass & 1, check = pass < 2;
		char err[200];
		pass_result r;
		tvp9 *d = open_cfg(2, 4, 0, 0, rsx, err, sizeof(err));

		if (!d) {
			log_line("SWITCH %s: the decoder did not open: %s", rsx ? "with the RSX" : "on the SPEs alone", err);
			bad = 1;
			continue;
		}
		if (play(d, ivf, at, 0, 1, check, md5, nmd5, &r) != 0) {
			log_line("SWITCH %s: ERROR after %d pictures: %s", rsx ? "with the RSX" : "on the SPEs alone", r.pictures, r.err);
			bad = 1;
		} else if (check) {
			const int wrong = r.differ || r.pictures != nmd5 || r.first_bad >= 0;

			log_line("SWITCH %s, every picture checked: %d pictures (1440p 0 - 119, 1080p 120 - 299, 1440p 400 - 599: %d): %d equal, "
			         "%d differ%s; %d frames (%d with the RSX)", rsx ? "with the RSX" : "on the SPEs alone", r.pictures, nmd5, r.equal,
			         r.differ, wrong ? "  <== DIFFERS" : "", r.st.frames, r.st.rsx_frames);
			if (r.first_bad >= 0)
				log_line("SWITCH: the first picture that differs or is out of order: %d", r.first_bad);
			bad |= wrong;
		} else {
			log_line("SWITCH %s, timing: %d pictures in %.2f s = %.1f pictures/s; the longest wait for a picture %.1f ms (after "
			         "picture %d)%s", rsx ? "with the RSX" : "on the SPEs alone", r.pictures, r.seconds,
			         r.seconds > 0 ? r.pictures / r.seconds : 0, r.gap_max_ms, r.gap_max_after,
			         r.pictures != nmd5 ? "  <== PICTURES MISSING" : "");
			bad |= r.pictures != nmd5;
		}
		tvp9_close(d);
	}
out:
	free(ivf);
	free(md5);
	log_line("SWITCH done: %s", bad ? "DIFFERENCES OR ERRORS" : "every picture equal, no error");
	return bad;
}

/* ---- (3.78) a player's pace and tvp9_skip_before (a file SKIPTEST) ------------------------------------------------ */

/* one thread feeds the stream block by block from its file, as a player gets it from the network */
typedef struct {
	tvp9 *d;
	FILE *f;
	volatile int stop, done, blocks;
	char err[120];
} rt_feed;

static void rt_feeder(void *arg)
{
	rt_feed *F = arg;
	uint8_t hd[12], *buf = malloc(2u << 20);

	if (!buf || fseek(F->f, 32, SEEK_SET) != 0)
		snprintf(F->err, sizeof(F->err), "no memory for a block, or the file does not seek");
	while (buf && !F->err[0] && !F->stop && fread(hd, 1, 12, F->f) == 12) {
		const uint32_t len = le32(hd);
		const int64_t pts = (int64_t)le32(hd + 4) | (int64_t)le32(hd + 8) << 32;
		int r;

		if (len == 0 || len > (2u << 20) || fread(buf, 1, len, F->f) != len) {
			snprintf(F->err, sizeof(F->err), "block %d: %u bytes, the file ends inside it or it is too large", F->blocks, (unsigned)len);
			break;
		}
		while ((r = tvp9_feed(F->d, buf, len, pts)) == 0 && !F->stop)
			usleep(1000);
		if (r < 0) {
			snprintf(F->err, sizeof(F->err), "block %d was refused", F->blocks);
			break;
		}
		F->blocks++;
	}
	tvp9_end_of_stream(F->d);
	free(buf);
	F->done = 1;
}

typedef struct {
	int shown, skipped, late17, late50, late100;
	int blocks, tail;               /* blocks fed (one picture each in these streams); skipped behind the last picture shown */
	double late_max_ms, late_last_ms, seconds, span_ms;
	tvp9_stats st;
	char err[200];
	char trace[1200];               /* a character a picture: . on time, l more than 17 ms late, L more than 50, x skipped */
	/* (3.79) with the pictures on the screen (vshow): */
	int screen, passed, refused;    /* flipped onto it; left out (the next was due as well); vshow had no room */
	int unshown;                    /* given back by the display without a flip (it failed, or the end came first) */
	int vb1, vb2, vbe, held1, held2;    /* its flip a vertical blank or more after its own, two or more, a blank or more
	                                       before it; a picture on the screen a blank or more longer than its time, two or more */
	double vb_max_ms, held_max_ms, first_flip_ms;
	int64_t prev_flip, prev_pts;    /* (the picture flipped last) */
	char strace[1200];              /* a character a picture number: . on its blank, v one late, V more, e early, - not shown,
	                                   x skipped */
} rt_result;

#define RT_LEAD_US 12000            /* (3.79) a picture goes to the display this long before the blank it is meant for */

/* (3.79) a picture the display gives back: when its flip came (t_flip; 0: it was not shown), against its own blank -
   the clock's time for it plus RT_LEAD_US */
static void rt_flipped(rt_result *r, const tvp9_picture *p, int64_t t_flip, uint64_t T0, int64_t P0)
{
	const int at = p->index >= 0 && p->index < (int)sizeof(r->strace) - 1 ? p->index : -1;
	double vb, held;
	char c = '.';

	if (t_flip <= 0) {
		r->unshown++;
		if (at >= 0)
			r->strace[at] = '-';
		return;
	}
	vb = (double)(t_flip - ((int64_t)T0 + (p->pts - P0) * 1000 + RT_LEAD_US)) / 1000.0;
	r->screen++;
	if (vb > 8.4) {
		r->vb1++;
		c = 'v';
	}
	if (vb > 25) {
		r->vb2++;
		c = 'V';
	}
	if (vb < -8.4) {
		r->vbe++;
		c = 'e';
	}
	if (vb > r->vb_max_ms)
		r->vb_max_ms = vb;
	if (r->screen > 1) {                /* the one before stood on the screen from its flip to this one's */
		held = (double)((t_flip - r->prev_flip) - (p->pts - r->prev_pts) * 1000) / 1000.0;
		r->held1 += held > 8.4;
		r->held2 += held > 25;
		if (held > r->held_max_ms)
			r->held_max_ms = held;
	}
	r->prev_flip = t_flip;
	r->prev_pts = p->pts;
	if (at >= 0)
		r->strace[at] = c;
}

/* the stream from its file at its own pace: every picture is taken at its time stamp (milliseconds, as in WebM and in
   these IVF files) on a clock that starts with the first picture, and held - as a screen holds it - until the next one
   is due. The decoder is told that clock plus margin_ms (tvp9_skip_before; margin_ms < 0: never). Late: a picture
   that came after its time.
   (3.79) show: the pictures go onto the screen (vshow_begin has been called; vshow gives each back after its flip).
   The clock is then set by the first picture's flip: a picture is due RT_LEAD_US before the vertical blank it is
   meant for, and goes to the display then (when the next one is due as well, it is left out - a player shows the
   newest). On the screen: when each picture's flip came, against its own blank */
static int play_rt(tvp9 *d, const char *path, int margin_ms, int show, rt_result *r)
{
	rt_feed F;
	void *th;
	tvp9_picture cur, nxt, old;
	int have_cur = 0, have_nxt = 0, started = 0, last_index = -1, idle = 0, nt = 0, rc = 0, cur_due = 0;
	uint64_t T0 = 0, now = 0;
	int64_t P0 = 0, Plast = 0, t_flip = 0;

	memset(r, 0, sizeof(*r));
	memset(r->strace, '?', sizeof(r->strace) - 1);
	memset(&F, 0, sizeof(F));
	F.d = d;
	F.f = fopen(path, "rb");
	if (!F.f) {
		snprintf(r->err, sizeof(r->err), "%.150s does not open", path);
		return -1;
	}
	th = tv9p_thread_start(rt_feeder, &F, 1100, "tv9rtfeed");
	if (!th) {
		fclose(F.f);
		snprintf(r->err, sizeof(r->err), "the feeding thread did not start");
		return -1;
	}
	for (;;) {
		now = sysGetSystemTime();
		if (show && started)            /* the pictures the display is through with */
			while (vshow_poll_at(&old, &t_flip)) {
				rt_flipped(r, &old, t_flip, T0, P0);
				tvp9_release_picture(d, &old);
			}
		if (started && margin_ms >= 0)
			tvp9_skip_before(d, P0 + (int64_t)((now - T0) / 1000) + margin_ms);
		if (!have_nxt) {
			const int g = tvp9_get_picture(d, &nxt);

			if (g == 1) {
				have_nxt = 1;
				idle = 0;
			} else if (g < 0) {
				if (tvp9_error(d)) {
					snprintf(r->err, sizeof(r->err), "%s", tvp9_error(d));
					rc = -1;
				}
				break;
			}
		}
		if (have_nxt && !started && show) {     /* the first picture onto the screen: its flip sets the clock */
			const uint64_t w0 = sysGetSystemTime();
			const int offered = vshow_offer(&nxt);
			int got = 0;

			while (offered && !got && sysGetSystemTime() - w0 < 500000) {
				usleep(200);
				got = vshow_poll_at(&old, &t_flip);
			}
			if (!offered || (got && t_flip <= 0))
				tvp9_release_picture(d, &nxt);  /* (not shown; when offered and not back, the drain below gives it back) */
			if (!got || t_flip <= 0) {
				snprintf(r->err, sizeof(r->err), "the first picture did not reach the screen within 0.5 s");
				have_nxt = 0;
				rc = -2;
				break;
			}
			started = 1;
			T0 = (uint64_t)(t_flip - RT_LEAD_US);
			P0 = nxt.pts;
			r->first_flip_ms = (double)(t_flip - (int64_t)w0) / 1000.0;
			rt_flipped(r, &nxt, t_flip, T0, P0);
			for (int k = 0; k < nxt.index; k++, r->skipped++)
				if (nt + 1 < (int)sizeof(r->trace))
					r->trace[nt++] = 'x';
			if (nt + 1 < (int)sizeof(r->trace))
				r->trace[nt++] = '.';
			last_index = nxt.index;
			Plast = nxt.pts;
			tvp9_release_picture(d, &nxt);
			have_nxt = 0;
			r->shown++;
			continue;
		}
		if (have_nxt) {
			int64_t due;

			if (!started) {
				started = 1;
				T0 = now;
				P0 = nxt.pts;
			}
			due = (int64_t)T0 + (nxt.pts - P0) * 1000;
			if ((int64_t)now >= due) {
				const double late = (double)((int64_t)now - due) / 1000.0;
				char c = '.';

				for (int k = last_index + 1; k < nxt.index; k++, r->skipped++)
					if (nt + 1 < (int)sizeof(r->trace))
						r->trace[nt++] = 'x';
				if (late > 17) {
					r->late17++;
					c = 'l';
				}
				if (late > 50) {
					r->late50++;
					c = 'L';
				}
				r->late100 += late > 100;
				if (late > r->late_max_ms)
					r->late_max_ms = late;
				r->late_last_ms = late;
				if (nt + 1 < (int)sizeof(r->trace))
					r->trace[nt++] = c;
				last_index = nxt.index;
				Plast = nxt.pts;
				if (have_cur) {
					if (show) {         /* (it was not offered yet: this one is due as well) */
						r->passed++;
						if (cur.index >= 0 && cur.index < (int)sizeof(r->strace) - 1)
							r->strace[cur.index] = '-';
					}
					tvp9_release_picture(d, &cur);
				}
				cur = nxt;
				have_cur = 1;
				cur_due = 1;
				have_nxt = 0;
				r->shown++;
				continue;
			}
		}
		if (show && have_cur && cur_due) {  /* the newest picture that is due goes to the display */
			if (!vshow_offer(&cur)) {
				r->refused++;
				if (cur.index >= 0 && cur.index < (int)sizeof(r->strace) - 1)
					r->strace[cur.index] = '-';
				tvp9_release_picture(d, &cur);
			}
			have_cur = 0;
			cur_due = 0;
			continue;
		}
		if (have_nxt) {
			const int64_t due = (int64_t)T0 + (nxt.pts - P0) * 1000;

			usleep(due - (int64_t)now > 1000 ? 1000 : due > (int64_t)now ? (useconds_t)(due - (int64_t)now) : 1);
		} else {
			usleep(500);
			if (++idle > 40000) {
				snprintf(r->err, sizeof(r->err), "no picture for 20 s");
				rc = -1;
				break;
			}
		}
	}
	if (have_nxt)
		tvp9_release_picture(d, &nxt);
	if (have_cur) {
		if (show && cur_due && vshow_offer(&cur))
			have_cur = 0;               /* (the last one onto the screen as well) */
		else
			tvp9_release_picture(d, &cur);
	}
	if (show) {                         /* the display's last pictures back */
		const uint64_t w0 = sysGetSystemTime();

		while (started && sysGetSystemTime() - w0 < 100000)
			if (vshow_poll_at(&old, &t_flip)) {
				rt_flipped(r, &old, t_flip, T0, P0);
				tvp9_release_picture(d, &old);
			} else
				usleep(1000);
		while (vshow_drain_at(&old, &t_flip)) {
			if (started)
				rt_flipped(r, &old, t_flip, T0, P0);
			tvp9_release_picture(d, &old);
		}
	}
	F.stop = 1;
	tv9p_thread_join(th);
	fclose(F.f);
	if (F.err[0] && rc != -1) {
		snprintf(r->err, sizeof(r->err), "feeding: %s", F.err);
		rc = -1;
	}
	/* (frames skipped at the very end leave no gap in the numbers: no picture comes behind them) */
	r->blocks = F.blocks;
	r->tail = F.blocks - 1 - last_index;
	for (int k = 0; k < r->tail && nt + 1 < (int)sizeof(r->trace); k++)
		r->trace[nt++] = 'x';
	r->trace[nt] = 0;
	{                                   /* the screen's trace: one character a picture number */
		const int n = F.blocks < (int)sizeof(r->strace) - 1 ? F.blocks : (int)sizeof(r->strace) - 1;

		for (int k = 0; k < n; k++)
			if (r->strace[k] == '?')
				r->strace[k] = 'x';
		r->strace[n] = 0;
	}
	r->seconds = started ? (double)(now - T0) / 1e6 : 0;
	r->span_ms = (double)(Plast - P0);
	tvp9_get_stats(d, &r->st);
	return rc;
}

/* (3.79) a pass at the stream's pace into the log; 1 when its counts do not add up */
static int rt_log(const char *base, const char *what, const rt_result *q, int show)
{
	const double fps = q->seconds > 0 ? q->shown / q->seconds : 0;
	int wrong = 0;

	log_line("module %s at its pace, %s: %d pictures shown + %d skipped in %.2f s for %.2f s of video (%.1f shown "
	         "a second); late: %d more than 17 ms, %d more than 50, %d more than 100, the latest %.0f ms, the last "
	         "%.0f ms; %d frames decoded (%d with the RSX), entropy %.2f ms, pixel SPEs %.2f ms a frame", base, what,
	         q->shown, q->st.skipped, q->seconds, q->span_ms / 1000.0, fps, q->late17, q->late50, q->late100, q->late_max_ms,
	         q->late_last_ms, q->st.frames, q->st.rsx_frames, q->st.entropy_ms, q->st.pixel_ms);
	for (int at = 0, len = (int)strlen(q->trace); at < len; at += 100)
		log_line("module %s trace, %s: %4d %.100s", base, what, at, q->trace + at);
	if (show) {
		log_line("module %s on the screen, %s: %d pictures flipped onto it, %d left out (the next was due as well), %d not "
		         "taken (the display had no room), %d back without a flip; a flip a vertical blank or more after the picture's own: %d, two or more: "
		         "%d, a blank or more before it: %d (the latest %.1f ms after it); a picture a blank or more longer on the "
		         "screen than its time: %d, two or more: %d (at most %.1f ms longer); the first picture's flip %.1f ms after "
		         "it went to the display", base, what, q->screen, q->passed, q->refused, q->unshown, q->vb1, q->vb2, q->vbe, q->vb_max_ms,
		         q->held1, q->held2, q->held_max_ms, q->first_flip_ms);
		for (int at = 0, len = (int)strlen(q->strace); at < len; at += 100)
			log_line("module %s screen, %s: %4d %.100s", base, what, at, q->strace + at);
		if (q->screen + q->passed + q->refused + q->unshown != q->shown) {
			log_line("module %s on the screen: %d flipped + %d left out + %d not taken + %d back without a flip, but %d pictures "
			         "came  <== DIFFERS", base, q->screen, q->passed, q->refused, q->unshown, q->shown);
			wrong = 1;
		}
	}
	if (q->st.skipped != q->skipped + q->tail || q->shown + q->st.skipped != q->blocks) {
		log_line("module %s at its pace: the decoder counts %d skipped, the numbers of the pictures %d + %d at the end; "
		         "%d shown + %d skipped of %d blocks  <== DIFFERS", base, q->st.skipped, q->skipped, q->tail, q->shown,
		         q->st.skipped, q->blocks);
		wrong = 1;
	}
	return wrong;
}

/* one stream: (1) every frame no other refers to skipped, every picture that comes checked against ffmpeg's of its
   number - on the SPEs alone and with the RSX; (2) at the stream's pace from <base>.full (the whole passage, when it is
   there; else the IVF file) with tvp9_skip_before at several margins and never, in the configurations a player would
   take (4K: on the SPEs alone with 7 and 6 picture buffers, with the RSX with 7 and 6). ivf and md5 are freed here,
   after the checks: the passes at the stream's pace read the file as they go */
static int skip_stream(const char *dir, const char *base, uint8_t *ivf, size_t size, char (*md5)[33], int nmd5)
{
	static const int margins[] = { -1, 0, 100, 200 };
	static const struct {
		int rsx, tasks, pictures;
	} cf4k[] = { { 0, 4, 7 }, { 0, 3, 6 }, { 1, 3, 7 }, { 1, 3, 6 },
	             { 0, 4, 8 }, { 0, 5, 8 } },   /* (4.25, 4K60) TEE Vanced's 8 pictures, and with a fifth task */
	  cf[] = { { 0, 0, 0 }, { 1, 0, 0 } };
	char path[200], err[200];
	int wrong = 0, nonref = -1;
	FILE *t;

	snprintf(path, sizeof(path), "%s/%s.full", dir, base);
	if ((t = fopen(path, "rb")) != NULL)
		fclose(t);
	else
		snprintf(path, sizeof(path), "%s/%s.ivf", dir, base);
	for (int rsx = 0; rsx < 2 && !wrong; rsx++) {
		const char *how = rsx ? " with the RSX" : "";
		pass_result r;
		tvp9 *d;

		if ((rsx && tv9_test_norsx) || (!rsx && tv9_test_onlyrsx))
			continue;
		d = open_cfg(2, 4, 0, 0, rsx, err, sizeof(err));
		if (!d) {
			log_line("module %s skip check%s: the decoder did not open: %s", base, how, err);
			wrong = 1;
			break;
		}
		tvp9_skip_before(d, INT64_MAX);
		if (play(d, ivf, size, 0, 1, 2, md5, nmd5, &r) != 0) {
			log_line("module %s skip check%s: ERROR after %d pictures: %s", base, how, r.pictures, r.err);
			wrong = 1;
		} else {
			const int bad = r.differ || r.equal != r.pictures || r.pictures + r.st.skipped != nmd5 ||
			                (nonref >= 0 && r.st.skipped != nonref);

			log_line("module %s skip check%s, every frame no other refers to skipped: %d pictures handed out + %d skipped = %d "
			         "(ffmpeg has %d): %d equal, %d differ%s; %d frames decoded (%d with the RSX)", base, how, r.pictures,
			         r.st.skipped, r.pictures + r.st.skipped, nmd5, r.equal, r.differ, bad ? "  <== DIFFERS" : "", r.st.frames,
			         r.st.rsx_frames);
			wrong |= bad;
			nonref = r.st.skipped;
		}
		tvp9_close(d);
	}
	free(ivf);
	free(md5);
	if (wrong)
		return 1;
	log_line("module %s at its pace: %s (%d of the %d pictures of the IVF file can be skipped)", base, path, nonref, nmd5);
	for (unsigned c = 0; c < (big_w ? sizeof(cf4k) / sizeof(cf4k[0]) : sizeof(cf) / sizeof(cf[0])); c++) {
		const int rsx = big_w ? cf4k[c].rsx : cf[c].rsx, tasks = big_w ? cf4k[c].tasks : cf[c].tasks;
		const int pics = big_w ? cf4k[c].pictures : cf[c].pictures;

		if ((rsx && tv9_test_norsx) || (!rsx && tv9_test_onlyrsx))
			continue;
		/* (4.27) a stop ends this set-up's margins only, the stream's other set-ups still run: bmpc4k24 stops with 3
		   tasks at its 2.02 MB key frame (records pool), and the set-ups with 8 pictures after it went unmeasured */
		int stopped = 0;

		for (unsigned k = 0; k < sizeof(margins) / sizeof(margins[0]) && !stopped; k++) {
			const int m = margins[k];
			char what[120], conf[60];
			rt_result q;
			tvp9 *d;

			if (m >= 0 && nonref == 0)
				continue;               /* (nothing to skip: as never) */
			snprintf(conf, sizeof(conf), "%s, %d tasks, %d pictures", rsx ? "with the RSX" : "SPEs alone", tasks ? tasks : 5,
			         pics ? pics : 10);
			if (m < 0)
				snprintf(what, sizeof(what), "%s, never skipped", conf);
			else
				snprintf(what, sizeof(what), "%s, skipped before the clock + %d ms", conf, m);
			d = open_cfg(2, 4, tasks, pics, rsx, err, sizeof(err));
			if (!d) {
				log_line("module %s at its pace, %s: the decoder did not open: %s", base, what, err);
				continue;               /* (the test application's memory, not the stream's fault) */
			}
			if (play_rt(d, path, m, 0, &q) != 0) {
				log_line("module %s at its pace, %s: ERROR after %d pictures: %s", base, what, q.shown, q.err);
				wrong = stopped = 1;
			} else
				wrong |= rt_log(base, what, &q, 0);
			tvp9_close(d);
		}
	}
	if (big_w && !tv9_test_onlyrsx)
		rsx_mc_drop_prealloc();
	return wrong;
}

/* (3.79, a file SKIPSHOW) one stream at its pace with its pictures on the screen (vshow: the RSX draws them, scaled to
   the screen's size, while it predicts). (1) every frame no other refers to skipped, with the RSX, a frame drawn at
   every vertical blank, every picture that comes checked against ffmpeg's of its number: the display must not disturb
   the prediction; (2) from <base>.full at the stream's pace, without and with the screen, never skipped and skipped
   before the clock + 100 ms - 4K: on the SPEs alone with 7 picture buffers, 4 tasks and with the RSX with 6 and 3
   (TEE Vanced's memory); smaller streams: the defaults. ivf and md5 are freed here */
static int show_stream(const char *dir, const char *base, uint8_t *ivf, size_t size, char (*md5)[33], int nmd5)
{
	static const int margins[] = { -1, 100 };
	static const struct {
		int rsx, tasks, pictures, in_mb, e_mb, r_mb;
	} cf4k_[] = { { 0, 4, 7, 0, 0, 0 }, { 1, 3, 6, 0, 0, 0 } }, cf_[] = { { 0, 0, 0, 0, 0, 0 }, { 1, 0, 0, 0, 0, 0 } },
	  /* (3.92) VANCED: TEE Vanced's set-ups on the SPEs alone - 4K first 8 pictures, 4 tasks, 10 MB input, then 7;
	     1440p 12 pictures, 5 tasks, 20 MB input. (3.98) 4K also 9 pictures with small pools of records (6 MB an
	     entropy SPE, 12 MB the tasks: a 9th picture buffer in about the same memory), with 10 and with 6 MB input */
	  /* (4.25, 4K60: TEE 28 Nov 2026) and 8 pictures with 5 tasks, with the decoder's pools and with the small ones: a
	     fifth frame in the pixel stage (records pool 2.5 MB more) for a 4K60 stream that has no frame to skip */
	  cf4kv[] = { { 0, 4, 8, 10, 0, 0 }, { 0, 4, 7, 10, 0, 0 }, { 0, 4, 9, 10, 6, 12 }, { 0, 4, 9, 6, 6, 12 },
	              { 0, 5, 8, 10, 0, 0 }, { 0, 5, 8, 10, 6, 12 } },
	  cfv[] = { { 0, 5, 12, 20, 0, 0 } };
	const __typeof__(cf_[0]) *const cf4k = tv9_test_vanced ? cf4kv : cf4k_, *const cf = tv9_test_vanced ? cfv : cf_;
	const unsigned n4 = tv9_test_vanced ? 6 : 2, n1 = tv9_test_vanced ? 1 : 2;
	char path[200], err[200], label[160];
	int wrong = 0, nonref = -1;
	void *pbase;
	size_t pbytes;
	pass_result r;
	FILE *t;
	tvp9 *d;

	snprintf(path, sizeof(path), "%s/%s.full", dir, base);
	if ((t = fopen(path, "rb")) != NULL)
		fclose(t);
	else
		snprintf(path, sizeof(path), "%s/%s.ivf", dir, base);
	snprintf(label, sizeof(label), "module %s show check with the RSX", base);
	d = tv9_test_norsx ? NULL : open_cfg(2, 4, 0, 0, 1, err, sizeof(err));
	if (!tv9_test_norsx && !d) {
		log_line("%s: the decoder did not open: %s", label, err);
		wrong = 1;
	}
	if (d) {
		tvp9_skip_before(d, INT64_MAX);
		tvp9_picture_memory(d, &pbase, &pbytes);
		if (vshow_begin(pbase, pbytes, 1) != 0)
			wrong = 1;
		else {
			if (play_show(d, ivf, size, 0, 1, 2, md5, nmd5, &r, 1) != 0) {
				log_line("%s: ERROR after %d pictures: %s", label, r.pictures, r.err);
				wrong = 1;
			} else {
				const int bad = r.differ || r.equal != r.pictures || r.pictures + r.st.skipped != nmd5;

				log_line("%s, every frame no other refers to skipped, a frame drawn at every vertical blank: %d pictures handed "
				         "out + %d skipped = %d (ffmpeg has %d): %d equal, %d differ%s; %d frames decoded (%d with the RSX)", label,
				         r.pictures, r.st.skipped, r.pictures + r.st.skipped, nmd5, r.equal, r.differ, bad ? "  <== DIFFERS" : "",
				         r.st.frames, r.st.rsx_frames);
				wrong |= bad;
				nonref = r.st.skipped;
			}
			vshow_end(label);
		}
		tvp9_close(d);
	}
	free(ivf);
	free(md5);
	if (wrong)
		return 1;
	log_line("module %s at its pace with the screen: %s (%d of the %d pictures of the IVF file can be skipped)", base, path,
	         nonref, nmd5);
	for (unsigned c = 0; c < (big_w ? n4 : n1) && !wrong; c++) {
		const int rsx = big_w ? cf4k[c].rsx : cf[c].rsx, tasks = big_w ? cf4k[c].tasks : cf[c].tasks;
		const int pics = big_w ? cf4k[c].pictures : cf[c].pictures, in_mb = big_w ? cf4k[c].in_mb : cf[c].in_mb;
		const int e_mb = big_w ? cf4k[c].e_mb : cf[c].e_mb, r_mb = big_w ? cf4k[c].r_mb : cf[c].r_mb;

		if ((rsx && tv9_test_norsx) || (!rsx && tv9_test_onlyrsx))
			continue;
		for (unsigned k = 0; k < sizeof(margins) / sizeof(margins[0]) && !wrong; k++)
			for (int scr = 0; scr < 2 && !wrong; scr++) {
				const int m = margins[k];
				char what[200], conf[120], pools[40];
				rt_result q;

				if (m >= 0 && nonref == 0)
					continue;           /* (nothing to skip: as never) */
				pools[0] = 0;
				if (e_mb)
					snprintf(pools, sizeof(pools), ", records 2 x %d + %d MB", e_mb, r_mb);
				snprintf(conf, sizeof(conf), "%s, %d tasks, %d pictures%s%s", rsx ? "with the RSX" : "SPEs alone", tasks ? tasks : 5,
				         pics ? pics : 10, in_mb == 20 ? ", input 20 MB" : in_mb == 10 ? ", input 10 MB" : in_mb == 6 ? ", input 6 MB" : "",
				         pools);
				snprintf(what, sizeof(what), "%s, %s, %s", conf, scr ? "ON THE SCREEN" : "not shown",
				         m < 0 ? "never skipped" : "skipped before the clock + 100 ms");
				o_input = (uint32_t)in_mb << 20;
				o_epool = (uint32_t)e_mb << 20;
				o_rpool = (uint32_t)r_mb << 20;
				d = open_cfg(2, 4, tasks, pics, rsx, err, sizeof(err));
				o_epool = o_rpool = 0;
				o_input = 0;
				if (!d) {
					log_line("module %s at its pace, %s: the decoder did not open: %s", base, what, err);
					continue;           /* (the test application's memory, not the stream's fault) */
				}
				if (scr) {
					tvp9_picture_memory(d, &pbase, &pbytes);
					if (vshow_begin(pbase, pbytes, 0) != 0) {
						tvp9_close(d);
						wrong = 1;
						break;
					}
				}
				const int rc = play_rt(d, path, m, scr, &q);

				if (rc == -2)               /* (the display, not the decoder: the next passes go on) */
					log_line("module %s at its pace, %s: DISPLAY FAILED: %s", base, what, q.err);
				else if (rc != 0) {
					log_line("module %s at its pace, %s: ERROR after %d pictures: %s", base, what, q.shown, q.err);
					wrong = 1;
				} else
					wrong |= rt_log(base, what, &q, scr);
				if (scr) {
					snprintf(label, sizeof(label), "module %.40s display, %.100s", base, what);
					vshow_end(label);
				}
				tvp9_close(d);
			}
	}
	if (big_w && !tv9_test_onlyrsx)
		rsx_mc_drop_prealloc();
	return wrong;
}

int tv9_test_all(const char *dir, char (*names)[64], int n, int quick, int show)
{
	if (show & 4) {                     /* (0.2.2) only the size change test */
		const int bad = switch_test(dir);

		screen_line(1, bad ? COL_BAD : COL_GOOD, "Size change: %s. Press X to quit.", bad ? "CHECKS FAILED" : "all equal");
		return bad;
	}

	static const struct {
		int ent, pix, tasks, pictures, rsx;
		const char *what;
		int in_mb, vanced;              /* (3.92) input MB (0: the default); 1: run only with a file VANCED, which runs only these */
	} cfg[] = { { 2, 4, 0, 0, 0, "2 + 4 SPEs (the default: 5 tasks, 10 pictures)" },
		        { 2, 4, 0, 0, 1, "2 + 4 SPEs and the RSX" },
		        /* (3.74) the RSX with more frames in the pixel stage, within the test application's memory */
		        { 2, 4, 6, 10, 1, "2 + 4 SPEs and the RSX, 6 tasks, 10 pictures" },
		        { 2, 4, 7, 9, 1, "2 + 4 SPEs and the RSX, 7 tasks, 9 pictures" },
		        { 2, 4, 5, 12, 1, "2 + 4 SPEs and the RSX, 5 tasks, 12 pictures (TEE Vanced's count)" },
		        { 2, 4, 5, 12, 0, "2 + 4 SPEs, 5 tasks, 12 pictures, input 20 MB (TEE Vanced)", 20, 1 } };
	/* (3.76) 4K streams: the defaults of open_cfg for that size, and on the SPEs alone with the RSX's smaller counts
	   (what fits TEE Vanced's memory today) */
	/* (3.77) and the pools of records: 0.3.1's defaults (10 MB an entropy SPE; 9 MB + 2.5 MB a further task), 0.3.0's
	   sizes (15 MB and 9 MB a task), others; with the RSX three slots and two (the default) */
	static const struct {
		int ent, pix, tasks, pictures, rsx, e_mb, r_mb, slots;
		const char *what;
		int in_mb, vanced;              /* (3.92) as in cfg */
	} cfg4k[] = { { 2, 4, 0, 0, 0, 0, 0, 0, "2 + 4 SPEs, 4K: 4 tasks, 7 pictures" },
		          { 2, 4, 3, 6, 0, 0, 0, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures" },
		          { 2, 4, 3, 6, 0, 15, 27, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures, 0.3.0's records (2 x 15 + 27 MB)" },
		          { 2, 4, 3, 6, 0, 8, 14, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures, records 2 x 8 + 14 MB" },
		          { 2, 4, 3, 6, 0, 10, 17, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures, records 2 x 10 + 17 MB" },
		          { 2, 4, 3, 6, 0, 12, 17, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures, records 2 x 12 + 17 MB" },
		          { 2, 4, 3, 6, 0, 6, 12, 0, "2 + 4 SPEs, 4K: 3 tasks, 6 pictures, small records (2 x 6 + 12 MB)" },
		          { 2, 4, 0, 0, 1, 0, 0, 3, "2 + 4 SPEs and the RSX, 4K: 3 tasks, 6 pictures, 3 RSX slots" },
		          { 2, 4, 0, 0, 1, 0, 0, 2, "2 + 4 SPEs and the RSX, 4K: 3 tasks, 6 pictures, 2 RSX slots" },
		          { 2, 4, 4, 8, 0, 0, 0, 0, "2 + 4 SPEs, 4K: 4 tasks, 8 pictures, input 10 MB (TEE Vanced)", 10, 1 },
		          { 2, 4, 4, 7, 0, 0, 0, 0, "2 + 4 SPEs, 4K: 4 tasks, 7 pictures, input 10 MB (TEE Vanced)", 10, 1 },
		          /* (3.98) a 9th picture buffer in about the same memory: small pools of records */
		          { 2, 4, 4, 9, 0, 6, 12, 0, "2 + 4 SPEs, 4K: 4 tasks, 9 pictures, input 10 MB, records 2 x 6 + 12 MB (TEE Vanced)", 10, 1 },
		          { 2, 4, 4, 9, 0, 6, 12, 0, "2 + 4 SPEs, 4K: 4 tasks, 9 pictures, input 6 MB, records 2 x 6 + 12 MB (TEE Vanced)", 6, 1 },
		          /* (4.25, 4K60: TEE 28 Nov 2026) a fifth frame in the pixel stage: records pool 2.5 MB more */
		          { 2, 4, 5, 8, 0, 0, 0, 0, "2 + 4 SPEs, 4K: 5 tasks, 8 pictures, input 10 MB (TEE Vanced)", 10, 1 },
		          { 2, 4, 5, 8, 0, 6, 12, 0, "2 + 4 SPEs, 4K: 5 tasks, 8 pictures, input 10 MB, records 2 x 6 + 12 MB (TEE Vanced)", 10, 1 } };
	int bad = 0, tested = 0;

	log_line("MODUL: the building block tee_vp9 %s, %d streams", TEE_VP9_VERSION, n);
	for (int i = 0; i < n; i++) {
		char path[200], base[64], err[200];
		char (*md5)[33] = NULL;
		size_t size = 0;
		uint8_t *ivf;
		int nmd5, wrong = 0;
		pass_result r, r2;
		tvp9 *d;

		snprintf(base, sizeof(base), "%.*s", (int)strlen(names[i]) - 4, names[i]);
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		screen_line(1, COL_TEXT, "Building block: %s (%d/%d) ...", names[i], i + 1, n);
		ivf = read_all(path, &size);
		if (!ivf || size < 44 || memcmp(ivf, "DKIF", 4)) {
			log_line("module %s: not read (no memory or not an IVF file)", base);
			free(ivf);
			bad++;
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s.framemd5", dir, base);
		nmd5 = load_md5(path, &md5);
		tested++;
		{                                   /* (3.76) the IVF header's size: 4K streams get a decoder of their size */
			const int w = ivf[12] | ivf[13] << 8, h = ivf[14] | ivf[15] << 8;

			big_w = w > 2560 || h > 1440 ? w : 0;
			big_h = big_w ? h : 0;
			if (big_w)
				log_line("module %s: %d x %d, the decoder opened for that size (4 tasks, 7 pictures; with the RSX 3 and 6; unless the configuration "
				         "says otherwise); %u bytes of user memory left", base, w, h, tv9_user_memory_left());
		}

		if (show & 16) {                    /* (3.79) the same with the pictures on the screen */
			if (!md5 || nmd5 < 1) {
				log_line("module %s: no %s.framemd5 - not tested", base, base);
				wrong = 1;
				free(ivf);
				free(md5);
			} else
				wrong = show_stream(dir, base, ivf, size, md5, nmd5);   /* (it frees ivf and md5) */
			bad += wrong;
			continue;
		}
		if (show & 8) {                     /* (3.78) tvp9_skip_before, and the stream at its own pace */
			if (!md5 || nmd5 < 1) {
				log_line("module %s: no %s.framemd5 - not tested", base, base);
				wrong = 1;
				free(ivf);
				free(md5);
			} else
				wrong = skip_stream(dir, base, ivf, size, md5, nmd5);   /* (it frees ivf and md5) */
			bad += wrong;
			continue;
		}
		if (show & 2) {                     /* (3.72) the RSX part fails or stands still in the middle of the stream */
			static const struct {
				int fail_rows, stall_rows, stall_ms;
				const char *what;
			} fs[] = { { 3000, 0, 0, "the RSX part gives up after 3000 rows" },
				       { 0, 3000, 500, "the RSX stands still for 0.5 s after 3000 rows" },
				       { 0, 3000, 3000, "the RSX stands still for 3 s after 3000 rows" } };

			for (unsigned k = 0; k < sizeof(fs) / sizeof(fs[0]) && i < 2; k++) {
				int rc;

				d = open_cfg(2, 4, 0, 0, 1, err, sizeof(err));
				if (!d) {
					log_line("module %s rsxfail, %s: the decoder did not open: %s", base, fs[k].what, err);
					wrong = 1;
					break;
				}
				rsx_mc_test_inject(fs[k].fail_rows, fs[k].stall_rows, fs[k].stall_ms);
				rc = play(d, ivf, size, 0, 1, 2, md5, nmd5, &r);
				log_line("module %s rsxfail, %s: %d of %d pictures came out (the first gap at picture %d, the last one is "
				         "picture %d): %d equal to ffmpeg, %d differ%s; %d frames (%d with the RSX); %s%s", base, fs[k].what,
				         r.pictures, nmd5, r.gap_at, r.last_index, r.equal, r.differ, r.differ ? "  <== DIFFERS" : "",
				         r.st.frames, r.st.rsx_frames, rc ? "the decoder STOPPED: " : "the decoder went on to the end",
				         rc ? r.err : "");
				wrong |= r.differ != 0 || rc != 0;
				tvp9_close(d);
			}
			bad += wrong;
			free(ivf);
			free(md5);
			continue;
		}
		if (show) {                         /* (3.70) the RSX shared between the prediction and the display */
			static const struct {
				int rsx, shown, check;
				const char *what;
			} sp[] = { { 0, 0, 0, "SPUs alone" },
				       { 1, 0, 0, "the RSX" },
				       { 0, 1, 0, "SPUs alone, pictures shown" },
				       { 1, 1, 0, "the RSX, pictures shown" },
				       { 0, 2, 0, "SPUs alone, every picture shown in order (60 Hz)" },
				       { 1, 2, 0, "the RSX, every picture shown in order (60 Hz)" },
				       { 1, 1, 1, "the RSX, a frame drawn at every vertical blank, every picture checked" } };

			for (unsigned k = 0; k < sizeof(sp) / sizeof(sp[0]) && !wrong; k++) {
				char label[120];
				int rc;

				snprintf(label, sizeof(label), "module %s show, %s", base, sp[k].what);
				d = open_cfg(2, 4, 0, 0, sp[k].rsx, err, sizeof(err));
				if (!d) {
					log_line("%s: the decoder did not open: %s", label, err);
					wrong = 1;
					break;
				}
				if (sp[k].shown) {
					void *pbase;
					size_t pbytes;

					tvp9_picture_memory(d, &pbase, &pbytes);
					if (vshow_begin(pbase, pbytes, sp[k].check) != 0) {
						tvp9_close(d);
						wrong = 1;
						break;
					}
				}
				rc = play_show(d, ivf, size, 0, 1, sp[k].check, md5, nmd5, &r, sp[k].shown);
				if (rc != 0) {
					log_line("%s: ERROR after %d pictures: %s", label, r.pictures, r.err);
					wrong = 1;
				} else if (sp[k].check) {
					log_line("%s: %d pictures (ffmpeg has %d): %d equal, %d differ%s; %d frames (%d with the RSX)", label,
					         r.pictures, nmd5, r.equal, r.differ, r.differ || r.pictures != nmd5 || r.first_bad >= 0 ? "  <== DIFFERS" : "",
					         r.st.frames, r.st.rsx_frames);
					wrong |= r.differ || r.pictures != nmd5 || r.first_bad >= 0;
				} else {
					log_line("%s: %d pictures in %.2f s = %.1f pictures/s (%d frames, %d with the RSX: entropy %.2f ms, pixel SPEs "
					         "%.2f ms a frame)%s", label, r.pictures, r.seconds, r.seconds > 0 ? r.pictures / r.seconds : 0,
					         r.st.frames, r.st.rsx_frames, r.st.entropy_ms, r.st.pixel_ms, r.pictures != nmd5 ? "  <== PICTURES MISSING" : "");
					wrong |= r.pictures != nmd5;
				}
				tvp9_close(d);
				if (sp[k].shown)
					vshow_end(label);
			}
			bad += wrong;
			free(ivf);
			free(md5);
			continue;
		}

		/* check: every picture against ffmpeg - on the SPEs alone, then with the RSX */
		/* (3.77) a 4K stream also with small pools of records (6 MB an entropy SPE, 12 MB the tasks; frames wait for
		   room) and with the RSX on two slots - every picture must still be right */
		for (int pass = tv9_test_onlyrsx ? 1 : 0; pass < (big_w ? 4 : tv9_test_norsx ? 1 : 2) && !wrong; pass++) {
		const int rsx = pass == 1 || pass == 3;
		/* (3 slots before 2 at 4K: the larger surfaces first - the test application's heap never gives memory back, and
		   growing it for 36 MB after 24 left the system too little for the SPU groups: 0x80010004) */
		const int three = big_w && pass == 1;
		const char *how = three ? "check with the RSX on 3 slots" : pass == 2 ? "check with small pools" : rsx ? "check with the RSX" : "check";

		if ((rsx && tv9_test_norsx) || (!rsx && tv9_test_onlyrsx))
			continue;
		o_epool = pass == 2 ? 6u << 20 : 0;
		o_rpool = pass == 2 ? 12u << 20 : 0;
		o_slots = three ? 3 : 0;   /* (0.3.1's default at 4K: 2) */

		d = open_cfg(2, 4, 0, 0, rsx, err, sizeof(err));
		if (!d && rsx && big_w) {           /* (3.76) a 4K stream with the RSX: the test application's memory */
			log_line("module %s %s: the decoder did not open at %d x %d (not counted as a difference): %s", base, how, big_w,
			         big_h, err);
			continue;
		}
		if (!d) {
			log_line("module %s %s: the decoder did not open: %s", base, how, err);
			wrong = 1;
			break;
		}
		if (play(d, ivf, size, 0, 1, 1, md5, nmd5, &r) != 0) {
			log_line("module %s %s: ERROR after %d pictures: %s", base, how, r.pictures, r.err);
			wrong = 1;
		} else {
			log_line("module %s %s: %d pictures (ffmpeg has %d): %d equal, %d differ%s%s; %d frames (%d with the RSX), %d blocks "
			         "dropped at the start", base, how, r.pictures, nmd5, r.equal, r.differ,
			         r.differ || r.pictures != nmd5 ? "  <== DIFFERS" : "", r.first_bad >= 0 ? " (see the first one below)" : "",
			         r.st.frames, r.st.rsx_frames, r.st.dropped);
			if (r.first_bad >= 0)
				log_line("module %s %s: the first picture that differs or is out of order: %d", base, how, r.first_bad);
			wrong |= r.differ || r.pictures != nmd5 || r.first_bad >= 0;
		}
		/* flush: after the stream's end (the decoder takes a stream again); then, five times, some blocks fed and a
		   flush at once, while their frames are still in the SPEs; then the stream's first 90 blocks, which must give
		   the first 90 pictures */
		if (!wrong) {
			int rc = tvp9_flush(d), fetched = 0;
			const int n90 = nmd5 < 90 ? nmd5 : 90;   /* (3.76: the 4K fireworks clip has 69 pictures) */

			for (int k = 0; k < 5 && rc == 0; k++) {
				rc = play(d, ivf, size, 12 + 17 * k, -1, 1, md5, nmd5, &r);
				fetched += r.pictures;
				wrong |= r.differ != 0;
				if (rc == 0)
					rc = tvp9_flush(d);
			}
			if (rc != 0 || play(d, ivf, size, n90, 1, 1, md5, nmd5, &r2) != 0) {
				log_line("module %s flush%s: ERROR: %s%s", base, three ? " with the RSX on 3 slots" : pass == 2 ? " with small pools" : rsx ? " with the RSX" : "", r.err[0] ? r.err : r2.err,
				         tvp9_error(d) ? tvp9_error(d) : "");
				wrong = 1;
			} else {
				log_line("module %s flush%s: five flushes right after 12 - 80 blocks were fed (%d pictures fetched before them, "
				         "%s); then %d blocks from the start: %d pictures, %d equal, %d differ%s", base,
				         three ? " with the RSX on 3 slots" : pass == 2 ? " with small pools" : rsx ? " with the RSX" : "", fetched,
				         wrong ? "SOME DIFFER" : "all equal", n90, r2.pictures, r2.equal, r2.differ,
				         wrong || r2.differ || r2.pictures != n90 || r2.equal != r2.pictures ? "  <== DIFFERS" : "");
				wrong |= r2.differ || r2.pictures != n90 || r2.equal != r2.pictures;
			}
		}
		tvp9_close(d);
		if (big_w && !tv9_test_onlyrsx)     /* (3.76) a 4K pass with the RSX: its 38 MB back for the SPEs-alone passes */
			rsx_mc_drop_prealloc();
		}
		o_epool = o_rpool = 0;
		o_slots = 0;
		/* timing */
		const unsigned ncfg = big_w ? sizeof(cfg4k) / sizeof(cfg4k[0]) : quick ? 2 : sizeof(cfg) / sizeof(cfg[0]);

		for (unsigned k = 0; k < ncfg && !wrong; k++) {
			const int c_ent = big_w ? cfg4k[k].ent : cfg[k].ent, c_pix = big_w ? cfg4k[k].pix : cfg[k].pix;
			const int c_tasks = big_w ? cfg4k[k].tasks : cfg[k].tasks, c_pics = big_w ? cfg4k[k].pictures : cfg[k].pictures;
			const int c_rsx = big_w ? cfg4k[k].rsx : cfg[k].rsx;
			const char *const c_what = big_w ? cfg4k[k].what : cfg[k].what;
			const int c_van = big_w ? cfg4k[k].vanced : cfg[k].vanced, c_in = big_w ? cfg4k[k].in_mb : cfg[k].in_mb;

			if (c_van != tv9_test_vanced)
				continue;                       /* (3.92) VANCED: only TEE Vanced's set-ups; without it only the others */

			if ((c_rsx && tv9_test_norsx) || (!c_rsx && tv9_test_onlyrsx))
				continue;
			o_input = (uint32_t)c_in << 20;
			o_epool = big_w ? (uint32_t)cfg4k[k].e_mb << 20 : 0;
			o_rpool = big_w ? (uint32_t)cfg4k[k].r_mb << 20 : 0;
			o_slots = big_w ? cfg4k[k].slots : 0;
			d = open_cfg(c_ent, c_pix, c_tasks, c_pics, c_rsx, err, sizeof(err));
			o_epool = o_rpool = 0;
			o_input = 0;
			o_slots = 0;
			if (!d) {                       /* (3.74: not a failure of the stream - the application's memory) */
				log_line("module %s timing, %s: the decoder did not open: %s", base, c_what, err);
				continue;
			}
			if (play(d, ivf, size, 0, 1, 0, md5, nmd5, &r) != 0) {
				log_line("module %s timing, %s: ERROR after %d pictures: %s", base, c_what, r.pictures, r.err);
				wrong = 1;
			} else
				log_line("module %s timing, %s: %d pictures in %.2f s = %.1f pictures/s (%d frames, %d with the RSX: entropy "
				         "%.2f ms, pixel SPEs %.2f ms a frame; %d + %d frames waited for room for records)%s", base, c_what,
				         r.pictures, r.seconds, r.seconds > 0 ? r.pictures / r.seconds : 0, r.st.frames, r.st.rsx_frames,
				         r.st.entropy_ms, r.st.pixel_ms, r.st.entropy_waits, r.st.records_waits,
				         r.pictures != nmd5 ? "  <== PICTURES MISSING" : "");
			wrong |= r.pictures != nmd5;
			tvp9_close(d);
			if (big_w && !tv9_test_onlyrsx)
				rsx_mc_drop_prealloc();
		}
		bad += wrong;
		free(ivf);
		free(md5);
	}
	log_line("MODUL done: %d streams tested, %d with a difference or an error", tested, bad);
	screen_line(1, bad ? COL_BAD : COL_GOOD, "Building block: %d streams, %s. Press X to quit.", tested, bad ? "CHECKS FAILED" : "all equal");
	return tested ? bad : -1;
}
