/* TEE Decoder - the test app and the building block's reference integration: streams (1080p60 H.264 High)
   from the hard disk, decoded by the own decoder on several SPEs (the building block, tee_decoder.h: CABAC
   SPE(s) + pixel SPEs) and shown at the display's 60 Hz from the picture buffers through the RSX (gfx.c), no
   sound, no network.

   (1.3) As an app uses the building block: a feeding thread cuts the stream into access units (h264_next_au)
   and hands them to tdec_feed with a time stamp each; the display takes the pictures with tdec_get_picture,
   draws them straight from the picture buffers (mapped for the RSX once) and releases each once the RSX has
   read it. Every picture's time stamp is checked.

   decoder.cfg (next to the streams in /dev_hdd0/tmp/teedecoder) lists streams and runs ("stream <file>
   [reference]" applies to the runs after it); every run decodes its stream
   with its SPE counts, either paced (one picture per vertical blank, a fixed timeline: late pictures
   and dropped ones are counted) or at full speed (the newest decoded picture at every vertical blank),
   with or without the check (every picture hashed and compared with the Mac's ffmpeg-checked
   reference). Everything goes to /dev_hdd0/tmp/teedecoder/decoder-*.log: per picture the time of every
   stage and SPE, display due / shown, the check; per run the SPEs' load, late and dropped pictures.
   X quits once the runs are done; START stops the current run. */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <io/pad.h>
#include <lv2/sysfs.h>
#include <lv2/systime.h>
#include <sys/file.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <sysutil/sysutil.h>

#include "bench.h"
#include "decoder.h"
#include "gfx.h"
#include "h264_hdr.h"
#include "log.h"
#include "plat.h"
#include "screen.h"
#include "tee_decoder.h"

#define APP_VERSION   "1.3.0"
#define DIR_MAIN      TEE_LOG_DIR
#define DIR_RPCS3     "/dev_hdd0/game/TEEDECOD1/USRDIR"     /* RPCS3 empties /dev_hdd0/tmp at boot */
#define PADS          7
#define MAX_RUNS      36
#define MAX_STREAMS   24

void plat_log_memory(const char *when);

typedef struct {
	char name[24];
	int ncabac, npixel, pace, check, pictures;
	int stream;                         /* index into cfg.streams */
	int bench;                          /* the CABAC benchmark instead of a decoder run (bench.h) */
	int lead;                           /* "lead <n>" on the run line, else the config's (0) */
} run_cfg;

typedef struct {
	char file[64], ref[64];
} stream_cfg;

static struct {
	char dir[64];
	stream_cfg streams[MAX_STREAMS];
	int nstreams;
	int slots, ring_mb, lead, preroll, timeout_ms, picture_lines, snapshot, snapshot_step;
	run_cfg run[MAX_RUNS];
	int nruns, autoquit;
} cfg;

/* a stream entry: the reference defaults to the stream's name with .dref */
static int add_stream(const char *file, const char *ref)
{
	stream_cfg *st;
	const char *dot;

	if (cfg.nstreams >= MAX_STREAMS) {     /* never fall back to another stream silently */
		log_line("config: more than %d streams, %s and the runs after it are left out", MAX_STREAMS, file);
		return -1;
	}
	st = &cfg.streams[cfg.nstreams];
	snprintf(st->file, sizeof(st->file), "%s", file);
	if (ref && *ref) {
		snprintf(st->ref, sizeof(st->ref), "%s", ref);
	} else {
		dot = strrchr(file, '.');
		snprintf(st->ref, sizeof(st->ref), "%.*s.dref", dot ? (int)(dot - file) : (int)strlen(file), file);
	}
	return cfg.nstreams++;
}

static volatile int exit_requested, cancel_run;

/* ---- the pad and the system ----------------------------------------------------------------------------- */

static void on_sysutil(u64 status, u64 param, void *user)
{
	(void)param;
	(void)user;
	if (status == SYSUTIL_EXIT_GAME)
		exit_requested = 1;
}

/* buttons newly pressed: bit 0 X, bit 1 START */
static int pad_edges(void)
{
	static int last;
	padInfo info;
	padData data;
	int now = 0, i;

	if (ioPadGetInfo(&info) != 0)
		return 0;
	for (i = 0; i < PADS; i++) {
		if (!info.status[i] || ioPadGetData(i, &data) != 0)
			continue;
		now |= (data.BTN_CROSS ? 1 : 0) | (data.BTN_START ? 2 : 0);
	}
	i = now & ~last;
	last = now;
	return i;
}

static void poll_system(void)
{
	sysUtilCheckCallback();
	if (pad_edges() & 2)
		cancel_run = 1;
	if (exit_requested)
		cancel_run = 1;
}

/* text mode for a while (the screen keeps its lines) */
static void text_frames(int n)
{
	while (n-- > 0 && !exit_requested) {
		sysUtilCheckCallback();
		screen_frame();
	}
}

/* ---- files ---------------------------------------------------------------------------------------------------- */

static uint8_t *read_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = n > 0 ? malloc((size_t)n + 64) : NULL;
	if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	if (buf) {
		memset(buf + n, 0, 64);
		*size = (size_t)n;
	}
	return buf;
}

static int file_exists(const char *path)
{
	sysFSStat st;

	return sysLv2FsStat(path, &st) == 0;
}

static void read_config(void)
{
	char path[160], *text, *line;
	size_t n;

	memset(&cfg, 0, sizeof(cfg));
	cfg.slots = 16;
	cfg.ring_mb = 32;
	cfg.lead = 24;
	cfg.preroll = 8;
	cfg.timeout_ms = 5000;
	cfg.picture_lines = 1;
	snprintf(cfg.dir, sizeof(cfg.dir), "%s", DIR_MAIN);
	snprintf(path, sizeof(path), "%s/decoder.cfg", DIR_MAIN);
	if (!file_exists(path)) {
		snprintf(cfg.dir, sizeof(cfg.dir), "%s", DIR_RPCS3);
		snprintf(path, sizeof(path), "%s/decoder.cfg", DIR_RPCS3);
	}
	text = (char *)read_file(path, &n);
	if (text) {
		text[n] = 0;
		int cur = -1;

		for (line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
			run_cfg r;
			char lb[256], word[64], word2[64];
			int v, nw;
			size_t len = strcspn(line, "\r\n");

			/* one line at a time: sscanf's %s and %d would otherwise read on into the next line */
			if (len >= sizeof(lb))
				len = sizeof(lb) - 1;
			memcpy(lb, line, len);
			lb[len] = 0;
			if (*lb == '#')
				continue;
			word2[0] = 0;
			if ((nw = sscanf(lb, "stream %63s %63s", word, word2)) >= 1) {
				cur = add_stream(word, nw == 2 ? word2 : NULL);
				if (cur < 0)
					break;
			}
			else if (sscanf(lb, "ref %63s", word) == 1 && cur >= 0)
				snprintf(cfg.streams[cur].ref, sizeof(cfg.streams[cur].ref), "%s", word);
			else if (sscanf(lb, "slots %d", &v) == 1)
				cfg.slots = v;
			else if (sscanf(lb, "ring_mb %d", &v) == 1)
				cfg.ring_mb = v;
			else if (sscanf(lb, "lead %d", &v) == 1)
				cfg.lead = v;
			else if (sscanf(lb, "preroll %d", &v) == 1)
				cfg.preroll = v;
			else if (sscanf(lb, "timeout_ms %d", &v) == 1)
				cfg.timeout_ms = v;
			else if (sscanf(lb, "picture_lines %d", &v) == 1)
				cfg.picture_lines = v;
			else if (sscanf(lb, "autoquit %d", &v) == 1)
				cfg.autoquit = v;
			else if (sscanf(lb, "snapshot %d %d", &v, &cfg.snapshot_step) == 2)
				cfg.snapshot = v;
			else if (cfg.nruns < MAX_RUNS && sscanf(lb, "bench %23s", r.name) == 1) {
				if (cur < 0)
					cur = add_stream("yt299.264", NULL);
				memset((char *)&r + sizeof(r.name), 0, sizeof(r) - sizeof(r.name));
				r.ncabac = 3;
				r.bench = 1;
				r.stream = cur;
				if (sscanf(lb, "bench %*s pictures %d", &v) == 1)
					r.pictures = v;
				cfg.run[cfg.nruns++] = r;
			} else if (cfg.nruns < MAX_RUNS && sscanf(lb, "run %23s cabac %d pixel %d pace %d check %d pictures %d", r.name, &r.ncabac,
			                                         &r.npixel, &r.pace, &r.check, &r.pictures) >= 6) {
				if (cur < 0)
					cur = add_stream("yt299.264", NULL);
				r.stream = cur;
				r.bench = 0;
				r.lead = strstr(lb, " lead ") && sscanf(strstr(lb, " lead "), " lead %d", &v) == 1 ? v : 0;
				cfg.run[cfg.nruns++] = r;
			} else if (cfg.nruns < MAX_RUNS && sscanf(lb, "run %23s cabac %d pixel %d pace %d check %d", r.name, &r.ncabac, &r.npixel,
			                                           &r.pace, &r.check) == 5) {
				if (cur < 0)
					cur = add_stream("yt299.264", NULL);
				r.pictures = 0;
				r.stream = cur;
				r.bench = 0;
				r.lead = strstr(lb, " lead ") && sscanf(strstr(lb, " lead "), " lead %d", &v) == 1 ? v : 0;
				cfg.run[cfg.nruns++] = r;
			}
		}
		free(text);
	}
	if (!cfg.nstreams)
		add_stream("yt299.264", NULL);
	if (!cfg.nruns) {
		run_cfg r = { "default", 1, 3, 1, 1, 0, 0, 0, 0 };

		cfg.run[cfg.nruns++] = r;
	}
	{
		int k = 1;

		/* the ring is a power of two of at least 4 MB */
		while (k < cfg.ring_mb && k < 64)
			k <<= 1;
		cfg.ring_mb = k < 4 ? 4 : k;
	}
	snprintf(path, sizeof(path), "%s/AUTOQUIT", cfg.dir);
	if (file_exists(path))
		cfg.autoquit = 1;
	log_line("config from %s: %d streams (first %s, reference %s), %d picture buffers, records ring %d MB, lead %d, preroll %d, %d runs%s",
	         cfg.dir, cfg.nstreams, cfg.streams[0].file, cfg.streams[0].ref, cfg.slots, cfg.ring_mb, cfg.lead, cfg.preroll, cfg.nruns,
	         cfg.autoquit ? ", autoquit" : "");
}

static uint32_t *read_ref(const char *path, int *nref)
{
	size_t n;
	char *text = (char *)read_file(path, &n), *line;
	uint32_t *ref = NULL;
	int cap = 0;

	*nref = 0;
	if (!text)
		return NULL;
	text[n] = 0;
	for (line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
		unsigned idx, type, h;

		if (*line == '#' || sscanf(line, "%u %u %x", &idx, &type, &h) != 3)
			continue;
		if ((int)idx >= cap) {
			cap = cap ? cap * 2 : 8192;
			ref = realloc(ref, sizeof(uint32_t) * (size_t)cap);
		}
		ref[idx] = h;
		if ((int)idx + 1 > *nref)
			*nref = (int)idx + 1;
	}
	free(text);
	return ref;
}

/* ---- the stream: its access units, fed by a thread of their own ---------------------------------------------- */

static struct {
	uint32_t *off, *len;            /* access unit k: [off, off + len) of the stream */
	int n, cap;
} aus;

/* cuts the stream into access units: 0 ok */
static int split_stream(const uint8_t *stream, size_t size)
{
	size_t pos = 0, len;
	const uint8_t *au;

	aus.n = 0;
	while (tdec_next_au(stream, size, &pos, &au, &len)) {
		if (aus.n == aus.cap) {
			int cap = aus.cap ? aus.cap * 2 : 1024;
			uint32_t *o = realloc(aus.off, sizeof(uint32_t) * (size_t)cap), *l;

			if (!o)
				return -1;
			aus.off = o;
			l = realloc(aus.len, sizeof(uint32_t) * (size_t)cap);
			if (!l)
				return -1;
			aus.len = l;
			aus.cap = cap;
		}
		aus.off[aus.n] = (uint32_t)(au - stream);
		aus.len[aus.n++] = (uint32_t)len;
	}
	return 0;
}

static int64_t pts_of(int au)
{
	return 1000 + (int64_t)au * 1500;           /* 90 kHz at 60 pictures/s */
}

static struct {
	tdec *d;
	const uint8_t *stream;
	int n;                              /* access units to feed */
	volatile int stop, fed, refused;
	volatile uint32_t full_waits;       /* the input was full: the decoder is ahead of the stream */
	void *thread;
} feeder;

static void feed_thread(void *arg)
{
	int k;

	(void)arg;
	for (k = 0; k < feeder.n && !feeder.stop; k++) {
		int r;

		while ((r = tdec_feed(feeder.d, feeder.stream + aus.off[k], aus.len[k], TDEC_ANNEXB, pts_of(k))) == 0 && !feeder.stop) {
			feeder.full_waits++;
			plat_sleep_us(1000);
		}
		if (r < 0) {
			log_line("feeder: access unit %d (%u bytes) refused", k, (unsigned)aus.len[k]);
			feeder.refused++;
			break;
		}
		feeder.fed += r;
	}
	if (!feeder.stop)
		tdec_end_of_stream(feeder.d);
}

static void dec_log(const char *line)
{
	log_line("%s", line);
}

/* ---- a run: the display loop ------------------------------------------------------------------------------- */

typedef struct {
	int pictures, shown, dropped, late, stall_vblanks, max_late, equal, differ, unchecked, failed, pts_bad;
	double seconds, decode_seconds;
	uint64_t vblanks;
	char error[200];
} run_result;

#define TB_MS(t) ((double)(t) / plat_tick_mhz() / 1000.0)
#define HOLD     48                     /* pictures taken from the decoder, not shown or dropped yet */

static void *dpb_base;                  /* the picture buffers' block, mapped for the RSX once */
static size_t dpb_size;

/* every picture the decoder has ready, in display order */
static void pull(tdec *d, tdec_picture *held, int *nheld, int *ended)
{
	while (*nheld < HOLD) {
		int r = tdec_get_picture(d, &held[*nheld]);

		if (r == 1) {
			(*nheld)++;
		} else {
			if (r < 0)
				*ended = 1;
			break;
		}
	}
}

/* a run on its own decoder (*dp: still open afterwards for the log, NULL if it did not open) */
static int play(const run_cfg *r, const uint8_t *stream, const uint32_t *ref, int nref, tdec **dp, run_result *res)
{
	tdec_config c;
	tdec *d;
	decoder *core;
	dec_picstat *st;
	tdec_picture held[HOLD];
	struct { tdec_picture pic; uint32_t ticket; } drawn[8];
	int nheld = 0, ndrawn = 0, ended = 0, k = 0, flip_idx = -1, flip_dec = -1, given = 0, snapped = 0, cap, i;
	uint64_t vb, v0 = 0, t_start, t_vb, t_status;
	const int npics = r->pictures > 0 && r->pictures < aus.n ? r->pictures : aus.n;
	char err[200];

	memset(res, 0, sizeof(*res));
	*dp = NULL;
	tdec_default(&c);
	c.ncabac = r->ncabac;
	c.npixel = r->npixel;
	c.lead = r->lead > 0 ? r->lead : cfg.lead;
	c.timeout_ms = cfg.timeout_ms;
	c.pictures = cfg.slots;
	c.records_bytes = (uint32_t)cfg.ring_mb << 20;
	c.picture_memory = dpb_base;
	c.picture_memory_bytes = dpb_size;
	c.max_pictures = npics;
	c.stats_pictures = npics + 16;
	c.check = r->check;
	c.check_ref = r->check ? ref : NULL;
	c.check_n = r->check ? nref : 0;
	c.log = dec_log;
	d = tdec_open(&c, err, sizeof(err));
	if (!d) {
		log_line("run %s: %s", r->name, err);
		snprintf(res->error, sizeof(res->error), "%s", err);
		res->failed = 1;
		return -1;
	}
	*dp = d;
	core = (decoder *)tdec_core(d);
	st = dec_stats_rw(core);
	cap = dec_stats_cap(core);
	memset((void *)&feeder, 0, sizeof(feeder));
	feeder.d = d;
	feeder.stream = stream;
	feeder.n = npics;
	feeder.thread = plat_thread_start(feed_thread, NULL, 900, "teedfeed");
	if (!feeder.thread) {
		snprintf(res->error, sizeof(res->error), "the feeding thread did not start");
		res->failed = 1;
		return -1;
	}
	gfx_video_begin();
	t_start = plat_ticks();
	/* preroll: a few pictures in hand before the clock starts */
	for (;;) {
		pull(d, held, &nheld, &ended);
		if (nheld >= cfg.preroll || nheld >= npics || ended || cancel_run || TB_MS(plat_ticks() - t_start) > 3000)
			break;
		poll_system();
		usleep(500);
	}
	vb = gfx_vblank();
	v0 = vb + 2;                          /* display picture 0 is due at vertical blank v0 */
	t_vb = t_status = plat_ticks();
	for (;;) {
		int best = -1, due, j;
		uint64_t now;

		/* the next vertical blank */
		while ((now = gfx_vblank()) == vb) {
			usleep(200);
			if (TB_MS(plat_ticks() - t_vb) > 200)     /* no vblank counter (should not happen) */
				break;
		}
		if (now != vb) {
			res->vblanks += now - vb;
			vb = now;
			t_vb = plat_ticks();
		}
		poll_system();
		if (flip_idx >= 0 && !gfx_flip_pending()) {     /* the flip of the last shown picture happened at vb */
			st[flip_dec % cap].vb_shown = (int32_t)(vb - v0);
			if (cfg.snapshot > 0 && !snapped && flip_idx >= cfg.snapshot && r == &cfg.run[cfg.nruns - 1]) {   /* the last run: it stalls */
				char path[160];

				snprintf(path, sizeof(path), "%s/snapshot-%s-out%d-pic%d.ppm", TEE_LOG_DIR, r->name, flip_idx, flip_dec);
				log_line("snapshot of display picture %d (decode %d): %s: %s", flip_idx, flip_dec, path,
				         gfx_snapshot(path, cfg.snapshot_step > 0 ? cfg.snapshot_step : 2) == 0 ? "written" : "FAILED");
				snapped = 1;
			}
			if ((int64_t)(vb - v0) > flip_idx)
				res->late++;
			if ((int)((int64_t)(vb - v0) - flip_idx) > res->max_late)
				res->max_late = (int)((int64_t)(vb - v0) - flip_idx);
			flip_idx = -1;
		}
		/* give back what the RSX has read */
		for (i = 0; i < ndrawn; i++)
			if (gfx_drawn(drawn[i].ticket)) {
				tdec_release_picture(d, &drawn[i].pic);
				given++;
				drawn[i--] = drawn[--ndrawn];
			}
		pull(d, held, &nheld, &ended);
		if (ended && nheld == 0 && ndrawn == 0 && flip_idx < 0)
			break;
		if (TB_MS(plat_ticks() - t_status) > 5000) {
			t_status = plat_ticks();
			log_line("run %s: %.0f s: %d shown, %d dropped, %d stall blanks, next %d of %d, %d given back, %d pictures decoded, "
			         "%d fed%s", r->name, TB_MS(t_status - t_start) / 1000.0, res->shown, res->dropped, res->stall_vblanks, k,
			         dec_out_total(core), given, tdec_pictures_decoded(d), feeder.fed, ended ? ", decoder at its end" : "");
		}
		if (cancel_run || tdec_error(d))
			break;
		/* the picture for the next vertical blank: the newest one that is due */
		due = r->pace ? (int)(vb + 1 - v0) : 1 << 30;
		for (;;) {
			for (j = 0; j < nheld && held[j].index <= due; j++)
				best = j;
			if (best >= 0 || !r->pace || TB_MS(plat_ticks() - t_vb) > 11.0 || ended)
				break;
			usleep(250);                  /* the due picture may still come in time for this vertical blank */
			pull(d, held, &nheld, &ended);
		}
		if (best >= 0 && ndrawn < 8) {
			for (j = 0; j < best; j++) {  /* too late: never shown */
				st[held[j].decode_index % cap].vb_due = r->pace ? held[j].index : -1;
				st[held[j].decode_index % cap].vb_shown = -1;
				tdec_release_picture(d, &held[j]);
				given++;
				res->dropped++;
			}
			st[held[best].decode_index % cap].vb_due = r->pace ? held[best].index : -1;
			if (held[best].pts != pts_of(held[best].decode_index) && res->pts_bad++ < 3)
				log_line("run %s: display picture %d (decode %d): time stamp %lld, fed %lld", r->name, held[best].index,
				         held[best].decode_index, (long long)held[best].pts, (long long)pts_of(held[best].decode_index));
			drawn[ndrawn].pic = held[best];
			drawn[ndrawn].ticket = gfx_show(&held[best]);
			ndrawn++;
			flip_idx = held[best].index;
			flip_dec = held[best].decode_index;
			res->shown++;
			k = held[best].index + 1;
			nheld -= best + 1;
			memmove(held, held + best + 1, sizeof(held[0]) * (size_t)nheld);
		} else if (r->pace && due >= k && !(ended && nheld == 0)) {
			res->stall_vblanks++;         /* the due picture is not decoded yet: the last one stays */
		}
	}
	res->seconds = TB_MS(plat_ticks() - t_start) / 1000.0;
	/* everything back to the decoder; a finished run's decoder thread ends once it has all, a stopped one is
	   stopped by tdec_close */
	feeder.stop = cancel_run || tdec_error(d);
	{
		uint64_t t0 = plat_ticks();

		gfx_idle();
		for (i = 0; i < ndrawn; i++)
			tdec_release_picture(d, &drawn[i].pic);
		ndrawn = 0;
		while (!dec_done(core) && !feeder.stop && TB_MS(plat_ticks() - t0) < 10000) {
			int j;

			pull(d, held, &nheld, &ended);
			for (j = 0; j < nheld; j++)
				tdec_release_picture(d, &held[j]);
			nheld = 0;
			usleep(1000);
		}
		for (i = 0; i < nheld; i++)
			tdec_release_picture(d, &held[i]);
	}
	feeder.stop = 1;
	plat_thread_join(feeder.thread);
	res->decode_seconds = TB_MS(dec_run_ticks(core)) / 1000.0;
	{
		int n;
		const dec_picstat *s = dec_stats(core, &n);

		res->pictures = n;
		for (i = 0; i < n; i++) {
			if (s[i % cap].hash_ok == 1)
				res->equal++;
			else if (s[i % cap].hash_ok == 0)
				res->differ++;
			else
				res->unchecked++;
		}
	}
	if (feeder.refused && !tdec_error(d))
		snprintf(res->error, sizeof(res->error), "the feeder's access units were refused");
	else if (tdec_error(d))
		snprintf(res->error, sizeof(res->error), "%s", tdec_error(d));
	res->failed = res->error[0] != 0;
	log_line("run %s: feeder: %d access units fed, %u waits for room; time stamps wrong: %d", r->name, feeder.fed,
	         (unsigned)feeder.full_waits, res->pts_bad);
	return res->failed ? -1 : 0;
}

/* ---- the log of a run ------------------------------------------------------------------------------------------ */

static const char *part_names[PIX_PARTS] = { "A", "mc", "dma", "intra", "resid", "store", "bs", "dbk", "border", "rec",
                                              "refwait", "rowdma", "walk", "motion", "plan", "list" };

static double ms_ticks(uint64_t t)
{
	return (double)t / plat_tick_mhz() / 1000.0;
}

static void log_run(decoder *d, const run_cfg *r, const run_result *res)
{
	int n, k, ns, j, cap = d ? dec_stats_cap(d) : 1;
	const dec_picstat *s = d ? dec_stats(d, &n) : NULL;
	const dec_spestat *sp = d ? dec_spe_stats(d, &ns) : NULL;
	double wall = res->decode_seconds, parts[PIX_PARTS] = { 0 }, cab[3] = { 0 }, pix[3] = { 0 }, cabmax = 0, pixmax = 0;
	int ntype[3] = { 0 };
	uint64_t t0;

	if (!d) {
		log_line("run %s: FAILED: %s", r->name, res->error);
		return;
	}
	t0 = n ? s[0].t_parse : 0;
	if (cfg.picture_lines && n) {
		log_bulk(1);
		log_line("run %s: per picture (decode order). Times in ms; t_* since the first picture was parsed. cabac/pixel: SPE "
		         "and job time; pixel parts: %s %s %s %s %s %s %s %s %s %s %s %s; due/shown: vertical blanks (shown -1: dropped)",
		         r->name, part_names[0], part_names[1], part_names[2], part_names[3], part_names[4], part_names[5], part_names[6],
		         part_names[7], part_names[8], part_names[9], part_names[10], part_names[11]);
		for (k = 0; k < n; k++) {
			const dec_picstat *p = &s[k % cap];

			log_line("pic %d %c out %d poc %d slice %u rec %u | cabac %d %.2f wait %.2f try %u | pixel %d %.2f rows %.2f polls %u: "
			         "%.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f | t parse %.1f cabac %.1f-%.1f pixel %.1f-%.1f hash %.1f | "
			         "due %d shown %d | check %s",
			         k, "PBI"[p->type], p->out_idx, p->poc, (unsigned)p->slice_bytes, (unsigned)p->rec_bytes, p->cabac_spe,
			         ms_ticks(p->cabac_ticks), ms_ticks(p->cabac_wait), (unsigned)p->cabac_tries, p->pixel_spe, ms_ticks(p->pix_ticks),
			         ms_ticks(p->pix_rows), (unsigned)p->pix_polls, ms_ticks(p->parts[RT_MV]), ms_ticks(p->parts[RT_MC]),
			         ms_ticks(p->parts[RT_DMAWAIT]), ms_ticks(p->parts[RT_INTRA]), ms_ticks(p->parts[RT_RESID]),
			         ms_ticks(p->parts[RT_STORE]), ms_ticks(p->parts[RT_BS]), ms_ticks(p->parts[RT_DEBLOCK]),
			         ms_ticks(p->parts[RT_BORDER]), ms_ticks(p->parts[RT_OTHER]), ms_ticks(p->parts[RT_REFWAIT]),
			         ms_ticks(p->parts[RT_ROWDMA]), ms_ticks(p->t_parse - t0), ms_ticks(p->t_cabac_in - t0),
			         ms_ticks(p->t_cabac_out - t0), ms_ticks(p->t_pix_in - t0), ms_ticks(p->t_pix_out - t0),
			         p->t_hash ? ms_ticks(p->t_hash - t0) : -1.0, p->vb_due, p->vb_shown,
			         p->hash_ok < 0 ? "-" : p->hash_ok ? "ok" : "DIFFERS");
		}
		log_bulk(0);
	}
	for (k = 0; k < n; k++) {
		const dec_picstat *p = &s[k % cap];
		int t = p->type;

		ntype[t]++;
		cab[t] += ms_ticks(p->cabac_ticks);
		pix[t] += ms_ticks(p->pix_ticks);
		if (ms_ticks(p->cabac_ticks) > cabmax)
			cabmax = ms_ticks(p->cabac_ticks);
		if (ms_ticks(p->pix_ticks) > pixmax)
			pixmax = ms_ticks(p->pix_ticks);
		for (j = 0; j < PIX_PARTS; j++)
			parts[j] += ms_ticks(p->parts[j]);
	}
	log_line("run %s: %d CABAC + %d pixel SPEs, %s, check %s: %d pictures decoded in %.2f s = %.1f pictures/s", r->name, r->ncabac,
	         r->npixel, r->pace ? "paced at the display's vertical blank" : "full speed", r->check ? "on" : "off", res->pictures,
	         wall, wall > 0 ? res->pictures / wall : 0.0);
	if (r->pace)
		log_line("run %s: display: %d shown, %d late, %d dropped, %d vertical blanks without the due picture, worst %d blanks late; "
		         "%.2f s, %llu vertical blanks (%.3f Hz)", r->name, res->shown, res->late, res->dropped, res->stall_vblanks, res->max_late,
		         res->seconds, (unsigned long long)res->vblanks, res->seconds > 0 ? res->vblanks / res->seconds : 0.0);
	else
		log_line("run %s: display: %d of the pictures shown (the newest at each vertical blank), %.2f s", r->name, res->shown,
		         res->seconds);
	if (r->check)
		log_line("run %s: check: %d pictures equal to the reference, %d differ, %d not checked%s", r->name, res->equal, res->differ,
		         res->unchecked, res->differ ? "  <== DIFFERS" : "");
	for (k = 0; k < ns; k++)
		log_line("run %s: SPE %d (%s): %u jobs, busy %.1f%% of %.2f s, of that waiting %.1f%% (%s); %.2f ms per job", r->name, k,
		         sp[k].kind ? "pixel" : "CABAC", (unsigned)sp[k].jobs, wall > 0 ? 100.0 * ms_ticks(sp[k].busy) / 1000.0 / wall : 0.0, wall,
		         sp[k].busy ? 100.0 * (double)sp[k].waited / (double)sp[k].busy : 0.0, sp[k].kind ? "for references" : "for DMA",
		         sp[k].jobs ? ms_ticks(sp[k].busy) / sp[k].jobs : 0.0);
	if (n) {
		char buf[400];
		int at = 0;

		for (j = 0; j < PIX_PARTS; j++)
			at += snprintf(buf + at, sizeof(buf) - (size_t)at, " %s %.2f", part_names[j], parts[j] / n);
		log_line("run %s: CABAC ms per picture: P %.2f B %.2f I %.2f, all %.2f, worst %.2f", r->name, ntype[0] ? cab[0] / ntype[0] : 0,
		         ntype[1] ? cab[1] / ntype[1] : 0, ntype[2] ? cab[2] / ntype[2] : 0, (cab[0] + cab[1] + cab[2]) / n, cabmax);
		log_line("run %s: pixel ms per picture: P %.2f B %.2f I %.2f, all %.2f, worst %.2f; parts:%s", r->name,
		         ntype[0] ? pix[0] / ntype[0] : 0, ntype[1] ? pix[1] / ntype[1] : 0, ntype[2] ? pix[2] / ntype[2] : 0,
		         (pix[0] + pix[1] + pix[2]) / n, pixmax, buf);
		{
			/* stage A's motion by macroblock kind: ms per picture, macroblocks per picture, SPU cycles (3.2 GHz) per macroblock */
			static const char *kn[4] = { "P_Skip", "B_Skip/Direct16x16", "16x16/16x8/8x16", "8x8" };
			double t[5] = { 0 }, cnt[5] = { 0 };
			int q;

			at = 0;
			for (k = 0; k < n; k++)
				for (q = 0; q < 5; q++) {
					t[q] += ms_ticks(s[k % cap].aprof[q < 4 ? q : 8]);
					cnt[q] += s[k % cap].aprof[q < 4 ? 4 + q : 9];
				}
			for (q = 0; q < 4; q++)
				at += snprintf(buf + at, sizeof(buf) - (size_t)at, "%s %s %.0f MBs %.2f ms (%.0f cycles/MB)", q ? ";" : "", kn[q],
				               cnt[q] / n, t[q] / n, cnt[q] > 0 ? t[q] * 3.2e6 / cnt[q] : 0.0);
			log_line("run %s: stage A motion per picture:%s; colocated-field fetches not ahead %.1f, their waits %.3f ms", r->name, buf,
			         cnt[4] / n, t[4] / n);
		}
	}
	if (res->failed)
		log_line("run %s: FAILED: %s", r->name, res->error[0] ? res->error : "?");
}

/* ---- main ------------------------------------------------------------------------------------------------------ */

/* the run table below its header (lines 0-2) scrolls up when the screen is full */
static void table_room(int *line)
{
	if (*line >= SCREEN_LINES) {
		screen_scroll(3);
		*line = SCREEN_LINES - 1;
	}
}

int main(int argc, char **argv)
{
	char path[160];
	uint8_t *stream = NULL;
	uint32_t *ref = NULL;
	size_t size = 0;
	int nref = 0, r, line = 3, bad_runs = 0, loaded = -1, mem_logged = 0;
	static run_result res[MAX_RUNS];

	(void)argc;
	(void)argv;
	log_open();
	log_line("TEE Decoder %s - test app and reference integration of the building block %s", APP_VERSION, TEE_DECODER_VERSION);
	plat_set_log(dec_log);
	plat_log_memory("at start");
	ioPadInit(PADS);
	sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_sysutil, NULL);
	if (gfx_init() != 0) {
		log_line("gfx_init failed");
		log_close();
		return 1;
	}
	screen_init();
	screen_line(0, COL_HEAD, "TEE Decoder %s - H.264 1080p60 on the SPEs (building block %s)", APP_VERSION, TEE_DECODER_VERSION);
	screen_line(1, COL_TEXT, "Loading ...");
	text_frames(2);
	read_config();
	/* the picture buffers: one block for every run, mapped for the RSX once (1080p at most) */
	{
		tdec_config c;

		tdec_default(&c);
		c.pictures = cfg.slots;
		dpb_size = tdec_picture_memory_size(&c);
	}
	dpb_base = plat_alloc(dpb_size, 1u << 20);
	if (!dpb_base || gfx_map(dpb_base, (uint32_t)dpb_size) != 0) {
		screen_line(1, COL_BAD, "The picture buffers could not be set up for the RSX - see the log");
		goto wait_quit;
	}
	screen_line(1, COL_TEXT, "%d streams, %d runs (START stops a run)", cfg.nstreams, cfg.nruns);
	screen_line(2, COL_HEAD, "%-16s %-5s %-6s %-5s %8s %7s %6s %6s %6s %8s  %s", "run", "SPEs", "pace", "check", "pictures", "fps", "late",
	            "drop", "stall", "pixel ms", "check");
	for (r = 0; r < cfg.nruns && !exit_requested; r++) {
		const run_cfg *rc = &cfg.run[r];
		const stream_cfg *sc = &cfg.streams[rc->stream];
		tdec *d = NULL;
		int rcode;

		table_room(&line);
		if (rc->bench)
			screen_line(line, COL_DIM, "%-16s CABAC benchmark: frozen, tuned and profiled parser side by side ...", rc->name);
		else
			screen_line(line, COL_DIM, "%-16s %d+%d   %-6s %-5s  running ...", rc->name, rc->ncabac, rc->npixel, rc->pace ? "60 Hz" : "max",
			            rc->check ? "on" : "off");
		text_frames(30);
		if (rc->stream != loaded) {           /* the next stream */
			free(stream);
			free(ref);
			stream = NULL;
			ref = NULL;
			loaded = -1;
			snprintf(path, sizeof(path), "%s/%s", cfg.dir, sc->file);
			stream = read_file(path, &size);
			snprintf(path, sizeof(path), "%s/%s", cfg.dir, sc->ref);
			ref = read_ref(path, &nref);
			if (stream && split_stream(stream, size) != 0) {
				free(stream);
				stream = NULL;
			}
			log_line("stream %s/%s: %u bytes, %d access units; reference %s: %d pictures", cfg.dir, sc->file, (unsigned)size,
			         stream ? aus.n : 0, sc->ref, nref);
			if (!stream) {
				log_line("run %s: no stream %s in %s", rc->name, sc->file, cfg.dir);
				table_room(&line);
				screen_line(line++, COL_BAD, "%-16s no stream %s", rc->name, sc->file);
				bad_runs++;
				continue;
			}
			loaded = rc->stream;
		}
		if (rc->bench) {
			bench_result br;
			const char *dot = strrchr(sc->file, '.');
			int brc;

			snprintf(path, sizeof(path), "%s/%.*s.cref", cfg.dir, dot ? (int)(dot - sc->file) : (int)strlen(sc->file), sc->file);
			cancel_run = 0;
			log_line("bench %s: stream %s, %d pictures (0: all), reference %s", rc->name, sc->file, rc->pictures, path);
			if (plat_init() != 0) {
				brc = -1;
				memset(&br, 0, sizeof(br));
			} else {
				brc = bench_run(stream, size, file_exists(path) ? path : NULL, rc->pictures, &cancel_run, &br);
				plat_shutdown();
			}
			if (br.pictures) {
				int t;

				for (t = 0; t < 3; t++) {
					static const char *vn[3] = { "v0 (1.0.2)", "tuned", "tuned+profile" };

					log_line("bench %s: %s: %.2f ms per picture (P %.2f, B %.2f, I %.2f; worst P %.1f, B %.1f, I %.1f) = %.1f pictures/s on one SPE",
					         rc->name, vn[t], br.ms[t] / br.pictures, br.ntype[0] ? br.ms_type[t][0] / br.ntype[0] : 0.0,
					         br.ntype[1] ? br.ms_type[t][1] / br.ntype[1] : 0.0, br.ntype[2] ? br.ms_type[t][2] / br.ntype[2] : 0.0,
					         br.ms_max[t][0], br.ms_max[t][1], br.ms_max[t][2], br.ms[t] > 0 ? 1000.0 * br.pictures / br.ms[t] : 0.0);
				}
				log_line("bench %s: %d pictures (%d P, %d B, %d I) in %.1f s; tuned / v0 = %.3f (speed-up %.2fx); outputs: %d of %d differ from v0, "
				         "v0 checked against the Mac reference: %d, differing %d; failed %d", rc->name, br.pictures, br.ntype[0], br.ntype[1],
				         br.ntype[2], br.seconds, br.ms[0] > 0 ? br.ms[1] / br.ms[0] : 0.0, br.ms[1] > 0 ? br.ms[0] / br.ms[1] : 0.0,
				         br.differ, br.pictures, br.ref_checked, br.ref_differ, br.failed);
				log_line("bench %s: profile of the tuned parser, ms per picture: whole job %.2f, macroblock loop %.2f, of that parse_mb %.2f "
				         "(residual %.2f, inter prediction syntax %.2f, other macroblock syntax %.2f), loop rest %.2f; slice before the loop "
				         "%.2f, after it %.2f", rc->name,
				         br.ms[2] / br.pictures, br.prof_ms[0] / br.pictures, br.prof_ms[1] / br.pictures, br.prof_ms[2] / br.pictures,
				         br.prof_ms[3] / br.pictures, (br.prof_ms[1] - br.prof_ms[2] - br.prof_ms[3]) / br.pictures,
				         (br.prof_ms[0] - br.prof_ms[1]) / br.pictures, br.prof_ms[4] / br.pictures, br.prof_ms[5] / br.pictures);
			}
			table_room(&line);
			screen_line(line++, brc || br.differ || br.ref_differ || br.failed || !br.pictures ? COL_BAD : COL_GOOD,
			            "%-16s bench %5d pictures  v0 %6.2f ms  tuned %6.2f ms  x%.2f  %s", rc->name, br.pictures,
			            br.pictures ? br.ms[0] / br.pictures : 0.0, br.pictures ? br.ms[1] / br.pictures : 0.0,
			            br.ms[1] > 0 ? br.ms[0] / br.ms[1] : 0.0,
			            brc ? "FAILED" : br.differ || br.ref_differ ? "DIFFERS" : br.ref_checked ? "all equal" : "equal to v0");
			if (brc || br.differ || br.ref_differ || br.failed)
				bad_runs++;
			if (exit_requested)
				break;
			continue;
		}
		gfx_idle();
		cancel_run = 0;
		log_line("run %s: %d CABAC + %d pixel SPEs, %s, check %s, %d pictures, stream %s, lead %d", rc->name, rc->ncabac, rc->npixel,
		         rc->pace ? "paced" : "full speed", rc->check ? "on" : "off", rc->pictures, sc->file, rc->lead > 0 ? rc->lead : cfg.lead);
		rcode = play(rc, stream, ref, nref, &d, &res[r]);
		if (d && !mem_logged) {
			plat_log_memory("with the stream and the decoder's buffers");
			mem_logged = 1;
		}
		gfx_idle();
		log_line("run %s: RSX command buffer rewinds so far: %u", rc->name, (unsigned)gfx_rewinds());
		log_run(d ? (decoder *)tdec_core(d) : NULL, rc, &res[r]);
		{
			decoder *core = d ? (decoder *)tdec_core(d) : NULL;
			int n = 0, k, cap = core ? dec_stats_cap(core) : 1;
			const dec_picstat *s = core ? dec_stats(core, &n) : NULL;
			double pix = 0;

			for (k = 0; k < n; k++)
				pix += ms_ticks(s[k % cap].pix_ticks);
			table_room(&line);
			screen_line(line++, rcode || res[r].differ || res[r].pts_bad || (rc->pace && (res[r].dropped || res[r].late)) ? COL_BAD : COL_GOOD,
			            "%-16s %d+%d   %-6s %-5s %8d %7.1f %6d %6d %6d %8.2f  %s", rc->name, rc->ncabac, rc->npixel,
			            rc->pace ? "60 Hz" : "max", rc->check ? "on" : "off", res[r].pictures,
			            res[r].decode_seconds > 0 ? res[r].pictures / res[r].decode_seconds : 0.0, res[r].late, res[r].dropped,
			            res[r].stall_vblanks, n ? pix / n : 0.0,
			            rcode ? "FAILED" : !rc->check ? "-" : res[r].differ ? "DIFFERS" : res[r].unchecked ? "partly" : "all equal");
		}
		if (rcode || res[r].differ || res[r].pts_bad)
			bad_runs++;
		if (rcode && res[r].error[0]) {
			table_room(&line);
			screen_line(line++, COL_BAD, "  %s", res[r].error);
		}
		tdec_close(d);
		if (exit_requested)
			break;
	}
	screen_line(1, bad_runs ? COL_BAD : COL_GOOD, "Done: %d runs%s. Log in %s. Press X to quit.", r, bad_runs ? ", SOME FAILED" : "",
	            TEE_LOG_DIR);
	log_line("done: %d runs, %d with problems", r, bad_runs);
wait_quit:
	{
		uint64_t t0 = plat_ticks();

		for (;;) {
			sysUtilCheckCallback();
			if (exit_requested || (pad_edges() & 1))
				break;
			if (cfg.autoquit && TB_MS(plat_ticks() - t0) > 3000)
				break;
			screen_frame();
		}
	}
	gfx_shutdown();
	plat_free(dpb_base);
	free(stream);
	free(ref);
	free(aus.off);
	free(aus.len);
	log_line("bye");
	log_close();
	return 0;
}
