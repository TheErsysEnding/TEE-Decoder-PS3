/* module_sim - TEE HEVC: a stream through the building block tee_hevc (hevc/ps3/source/tee_hevc.c, the PS3's PPU side
 * unchanged) on the Mac, the SPEs worker processes running the SPU programs (hevc/mac/th_plat_mac.c, th_worker.c).
 *
 *   module_sim [-e N] [-p N] [-fixed] [-switch N] [-try] [-tryswing] [-noswing] [-colwait] [-ewait T] [-maxw W -maxh H]
 *              [-hold N] [-bands B]
 *              [-rows R] [-flight F] [-pics N] [-queue Q] [-pqueue Q] [-refwait] [-length] [-chunk N] [-delay US]
 *              [-seed S] [-hash] [-md5 FILE] [-n MAX] [-timeout MS] [-flushes K] [-v] stream.hevc
 *
 *   -e / -p      entropy / pixel SPEs at the start (thevc_default's 1 / 5); the split follows the load unless -fixed
 *   -switch N    an SPE switches its program every N decoded pictures (thevc_config.switch_every)
 *   -try         every look at the split tries the split one SPE away (thevc_config.split_try 1): the trial's
 *                switch and its verdict (kept / undone by the SPEs' measured use) - trials=, kept= in the summary
 *   -tryswing    every look tries a swinging SPE (split_try 2: one SPE turns to whichever side has work for it)
 *   -noswing     no swinging SPE (thevc_config.swing -1)
 *   -colwait     entropy waits for complete collocated pictures (thevc_config.col_wait; default: progress lines)
 *   -ewait T     the entropy program's limit of a wait on a progress line, decrementer ticks (col_wait_ticks; in the
 *                workers nanoseconds: small values make the waits give up - the slice segments run again)
 *   -maxw / -maxh  the decoder set up for this size (default: the stream's own): a larger one carves the picture
 *                block by the stream's size (as the PS3 app sets up every stream for 3840 x 2160)
 *   -hold N      the app holds the last N pictures it got (released when the N + 1st comes; at most 3)
 *   -bands / -rows   thevc_config.bands / band_rows (0 / 1)
 *   -flight      pictures in flight                      -pics            picture buffers
 *   -queue       jobs an entropy SPE holds at a time (2) -refwait         pixel jobs wait for complete references
 *   -pqueue      jobs a pixel SPE holds at a time (1)
 *   -length      the stream as MP4 / MKV would give it: access units of length-prefixed NAL units (4-byte lengths),
 *                the parameter sets before the first picture in an hvcC record (thevc_config.hvcc), every sample fed
 *                with its decoding order number as pts; checked: every output picture's pts is its decode index
 *   (default)    Annex B: the bytes fed in pieces of random sizes (1 .. -chunk, default 65536; seeded), so that NAL
 *                units and start codes are split anywhere
 *   -delay US    the workers' seeded random delays (THP_DELAY_US: before each job up to US, now and then in a job)
 *   -seed S      the seed of the pieces and the delays (1)
 *   -hash        every decoded picture hash SEI checked (thevc_config.check_hash)
 *   -md5 FILE    one line per output picture: the MD5 of the cropped picture as ffmpeg's rawvideo yuv420p frame (as
 *                hevcdec -md5)
 *   -n MAX       decode at most MAX pictures (thevc_config.max_pictures)
 *   -records B / -recpp B / -slicemem B / -input B   the pools (thevc_config.records_bytes, records_per_picture,
 *                slice_bytes, input_bytes): small ones make the decoder wait for room (a test of its order rules)
 *   -flushes K   (a seek test, Annex B) three times after K pictures out: thevc_flush, then the stream fed again from
 *                its start (a seek back to its first IRAP picture); the fourth pass runs to the end, and only its
 *                pictures count (-md5, output=): they must be the whole stream's again
 *   -v           the decoder's log on stderr
 *
 * The last stdout line: "MODULE stream=<name> mode=<annexb|length> spes=<e>+<p> bands=<b> output=<n> decoded=<n>
 * skipped=<n> hash_checked=<n> hash_mismatch=<n> retries=<n> eretries=<n> switches=<n> trials=<n> kept=<n> swings=<n>
 * final=<e>+<p> ent=<mean
 * entropy SPEs> pts=<ok|BAD|-> fps=<pictures a second> wait_buffers=<ms> wait_flight=<ms> wait_pools=<ms> (where the
 * decoder's thread waited, thevc_stats) flushes=<n> status=<OK|ERROR> <text>"; the exit code is 0 only
 * with status=OK (and with -hash no mismatch). The workers are found beside this executable (THP_WORKERS
 * overrides). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hevc_bits.h"
#include "md5.h"
#include "tee_hevc.h"

static int verbose;

static void on_log(const char *line)
{
	if (verbose)
		fprintf(stderr, "%s\n", line);
}

typedef struct {
	FILE *md5;
	char (*lines)[33];                       /* the MD5s of the pass (written at the end) */
	int nlines, cap;
	int outputs;
	int pts_bad;
	int last_index;
	int since_flush, flushes;
	int hold, nheld;                         /* -hold: the pictures the app keeps */
	thevc_picture held[4];
} out_ctx;

static void picture(out_ctx *o, const thevc_picture *p, int check_pts)
{
	hevc_md5 m;
	uint8_t dig[16];

	o->outputs++;
	o->since_flush++;
	if (p->index != o->last_index + 1)
		o->pts_bad++;                        /* (indices 0, 1, 2 ...) */
	o->last_index = p->index;
	if (check_pts && p->pts != (int64_t)p->decode_index)
		o->pts_bad++;
	if (!o->md5)
		return;
	hevc_md5_init(&m);
	for (int y = 0; y < p->height; y++)
		hevc_md5_update(&m, p->y + (size_t)y * p->stride_y, (size_t)p->width);
	for (int y = 0; y < (p->height + 1) / 2; y++)
		hevc_md5_update(&m, p->u + (size_t)y * p->stride_c, (size_t)(p->width + 1) / 2);
	for (int y = 0; y < (p->height + 1) / 2; y++)
		hevc_md5_update(&m, p->v + (size_t)y * p->stride_c, (size_t)(p->width + 1) / 2);
	hevc_md5_final(&m, dig);
	if (o->nlines == o->cap) {
		o->cap = o->cap ? o->cap * 2 : 1024;
		o->lines = realloc(o->lines, sizeof(*o->lines) * (size_t)o->cap);
		if (!o->lines)
			exit(1);
	}
	for (int i = 0; i < 16; i++)
		snprintf(o->lines[o->nlines] + 2 * i, 3, "%02x", dig[i]);
	o->nlines++;
}

/* the pictures ready now: 1, or -1 when the decoder says the end / an error. With -hold the app keeps the last ones it
   got (a display that shows a picture until the next one comes), released when they are hold pictures old - and
   all at the end, or when nothing comes while it holds them (a player gives back what it showed) */
static void release_held(thevc *d, out_ctx *o, int keep)
{
	while (o->nheld > keep) {
		thevc_release_picture(d, &o->held[0]);
		memmove(&o->held[0], &o->held[1], sizeof(o->held[0]) * (size_t)(o->nheld - 1));
		o->nheld--;
	}
}

static int drain(thevc *d, out_ctx *o, int check_pts)
{
	thevc_picture p;
	int r;

	while ((r = thevc_get_picture(d, &p)) == 1) {
		picture(o, &p, check_pts);
		if (o->hold > 0) {
			o->held[o->nheld++] = p;
			release_held(d, o, o->hold);
		} else
			thevc_release_picture(d, &p);
	}
	if (r < 0)
		release_held(d, o, 0);
	return r < 0 ? -1 : 1;
}

/* ---- the stream as MP4 would give it: access units, the parameter sets in an hvcC record ------------------------- */
typedef struct {
	const uint8_t *p;
	size_t n;
} nalu;

static int nal_type(const nalu *u)
{
	return u->n >= 2 ? (u->p[0] >> 1) & 63 : -1;
}

static int au_start_type(int t)
{
	return (t >= HEVC_NAL_VPS && t <= HEVC_NAL_AUD) || t == HEVC_NAL_SEI_PREFIX || (t >= 41 && t <= 44) ||
	       (t >= 48 && t <= 55);
}

/* the hvcC record of the parameter sets before the first VCL NAL unit (marked used[]) */
static uint8_t *make_hvcc(const nalu *u, int n, uint8_t *used, size_t *size)
{
	static const int types[3] = { HEVC_NAL_VPS, HEVC_NAL_SPS, HEVC_NAL_PPS };
	size_t cap = 64, len = 23;
	uint8_t *h;
	int arrays = 0;

	for (int i = 0; i < n && nal_type(&u[i]) >= HEVC_NAL_VPS; i++)
		cap += u[i].n + 8;
	h = calloc(1, cap);
	if (!h)
		return NULL;
	h[0] = 1;
	h[1] = 0x01;                             /* general_profile_idc 1 (the decoder reads none of these fields) */
	h[2] = 0x60;
	h[12] = 0x5D;
	h[13] = 0xF0;
	h[15] = 0xFC;
	h[16] = 0xFD;
	h[17] = 0xF8;
	h[18] = 0xF8;
	h[21] = 0x0F;                            /* numTemporalLayers 1, temporalIdNested 1, lengthSizeMinusOne 3 */
	for (int t = 0; t < 3; t++) {
		size_t at = len;
		int count = 0;

		len += 3;
		for (int i = 0; i < n; i++) {
			const int ty = nal_type(&u[i]);

			if (ty <= HEVC_NAL_CRA && (ty <= HEVC_NAL_RASL_R || ty >= HEVC_NAL_BLA_W_LP))
				break;                       /* (the first picture) */
			if (ty != types[t] || u[i].n > 0xFFFF)
				continue;
			h[len] = (uint8_t)(u[i].n >> 8);
			h[len + 1] = (uint8_t)u[i].n;
			memcpy(h + len + 2, u[i].p, u[i].n);
			len += 2 + u[i].n;
			used[i] = 1;
			count++;
		}
		if (!count) {
			len = at;
			continue;
		}
		h[at] = (uint8_t)(0x80 | types[t]);
		h[at + 1] = (uint8_t)(count >> 8);
		h[at + 2] = (uint8_t)count;
		arrays++;
	}
	h[22] = (uint8_t)arrays;
	*size = len;
	return h;
}

static const char *usage =
	"usage: module_sim [-e N] [-p N] [-fixed] [-switch N] [-try] [-tryswing] [-noswing] [-colwait] [-ewait T] "
	"[-maxw W -maxh H] [-hold N] [-bands B] "
	"[-rows R] [-flight F] [-pics N] [-queue Q] [-pqueue Q] [-refwait] [-length] [-chunk N] [-delay US] [-seed S] "
	"[-hash] "
	"[-md5 FILE] [-n MAX] [-timeout MS] [-flushes K] [-records B] [-recpp B] [-slicemem B] [-input B] [-v] "
	"stream.hevc\n";

int main(int argc, char **argv)
{
	thevc_config c;
	thevc_stats st;
	thevc_info info;
	const char *path = NULL, *md5_path = NULL, *name;
	int length = 0, chunk = 65536, delay = 0, flushes = 0, r = 0, error = 0, maxw = 0, maxh = 0, hold = 0;
	unsigned seed = 1;
	char err[256] = "", text[400];
	out_ctx oc;
	uint8_t *data = NULL;
	size_t size = 0;
	FILE *in;
	thevc *d;

	thevc_default(&c);
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		const int more = i + 1 < argc;

		if (!strcmp(a, "-e") && more)
			c.entropy_spes = atoi(argv[++i]);
		else if (!strcmp(a, "-p") && more)
			c.pixel_spes = atoi(argv[++i]);
		else if (!strcmp(a, "-fixed"))
			c.fixed_split = 1;
		else if (!strcmp(a, "-switch") && more)
			c.switch_every = atoi(argv[++i]);
		else if (!strcmp(a, "-try"))
			c.split_try = 1;
		else if (!strcmp(a, "-tryswing"))
			c.split_try = 2;
		else if (!strcmp(a, "-noswing"))
			c.swing = -1;
		else if (!strcmp(a, "-colwait"))
			c.col_wait = 1;
		else if (!strcmp(a, "-ewait") && more)
			c.col_wait_ticks = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-maxw") && more)
			maxw = atoi(argv[++i]);
		else if (!strcmp(a, "-maxh") && more)
			maxh = atoi(argv[++i]);
		else if (!strcmp(a, "-hold") && more)
			hold = atoi(argv[++i]);
		else if (!strcmp(a, "-bands") && more)
			c.bands = atoi(argv[++i]);
		else if (!strcmp(a, "-rows") && more)
			c.band_rows = atoi(argv[++i]);
		else if (!strcmp(a, "-flight") && more)
			c.flight = atoi(argv[++i]);
		else if (!strcmp(a, "-pics") && more)
			c.pictures = atoi(argv[++i]);
		else if (!strcmp(a, "-queue") && more)
			c.queue = atoi(argv[++i]);
		else if (!strcmp(a, "-pqueue") && more)
			c.pixel_queue = atoi(argv[++i]);
		else if (!strcmp(a, "-refwait"))
			c.ref_wait = 1;
		else if (!strcmp(a, "-length"))
			length = 1;
		else if (!strcmp(a, "-chunk") && more)
			chunk = atoi(argv[++i]);
		else if (!strcmp(a, "-delay") && more)
			delay = atoi(argv[++i]);
		else if (!strcmp(a, "-seed") && more)
			seed = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-hash"))
			c.check_hash = 1;
		else if (!strcmp(a, "-md5") && more)
			md5_path = argv[++i];
		else if (!strcmp(a, "-n") && more)
			c.max_pictures = atoi(argv[++i]);
		else if (!strcmp(a, "-timeout") && more)
			c.timeout_ms = atoi(argv[++i]);
		else if (!strcmp(a, "-flushes") && more)
			flushes = atoi(argv[++i]);
		else if (!strcmp(a, "-records") && more)
			c.records_bytes = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-recpp") && more)
			c.records_per_picture = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-slicemem") && more)
			c.slice_bytes = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-input") && more)
			c.input_bytes = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(a, "-v"))
			verbose = 1;
		else if (a[0] == '-' || path) {
			fputs(usage, stderr);
			return 2;
		} else
			path = a;
	}
	if (!path || chunk < 1 || hold < 0 || hold > 3) {
		fputs(usage, stderr);
		return 2;
	}
	name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	in = fopen(path, "rb");
	if (!in) {
		fprintf(stderr, "module_sim: cannot open %s: %s\n", path, strerror(errno));
		return 1;
	}
	fseek(in, 0, SEEK_END);
	size = (size_t)ftell(in);
	fseek(in, 0, SEEK_SET);
	data = malloc(size ? size : 1);
	if (!data || fread(data, 1, size, in) != size) {
		fprintf(stderr, "module_sim: cannot read %s\n", path);
		return 1;
	}
	fclose(in);
	if (thevc_probe(data, size < (4u << 20) ? size : (4u << 20), 0, &info) != 1) {
		printf("MODULE stream=%s status=ERROR no SPS\n", name);
		return 1;
	}
	c.max_width = maxw > info.coded_width ? maxw : info.coded_width;
	c.max_height = maxh > info.coded_height ? maxh : info.coded_height;
	c.log = on_log;
	if (!c.timeout_ms)
		c.timeout_ms = 300000;               /* (the Mac's SPEs are slow while other processes run: the hang check
		                                         only) */
	{
		char b[32];

		snprintf(b, sizeof(b), "%d", delay);
		setenv("THP_DELAY_US", b, 1);
		snprintf(b, sizeof(b), "%u", seed);
		setenv("THP_SEED", b, 1);
	}
	memset(&oc, 0, sizeof(oc));
	oc.last_index = -1;
	oc.hold = hold;
	if (md5_path && !(oc.md5 = fopen(md5_path, "w"))) {
		fprintf(stderr, "module_sim: cannot write %s\n", md5_path);
		return 1;
	}

	if (length) {
		/* the access units, as length-prefixed samples; the first parameter sets in the hvcC record */
		nalu *u = NULL;
		uint8_t *used, *hvcc, *sample = NULL;
		int n = 0, cap = 0;
		size_t pos = 0, hsize = 0, scap = 0;
		int64_t au = 0;

		for (;;) {
			size_t s, e, next;

			if (!hevc_annexb_next(data + pos, size - pos, 1, &s, &e, &next))
				break;
			if (n == cap) {
				cap = cap ? cap * 2 : 4096;
				u = realloc(u, sizeof(*u) * (size_t)cap);
				if (!u)
					return 1;
			}
			u[n].p = data + pos + s;
			u[n].n = e - s;
			n++;
			pos += next;
		}
		used = calloc((size_t)n + 1, 1);
		hvcc = used ? make_hvcc(u, n, used, &hsize) : NULL;
		if (!hvcc) {
			printf("MODULE stream=%s status=ERROR no hvcC\n", name);
			return 1;
		}
		c.hvcc = hvcc;
		c.hvcc_size = hsize;
		d = thevc_open(&c, err, sizeof(err));
		if (!d) {
			printf("MODULE stream=%s mode=length status=ERROR open: %s\n", name, err);
			return 1;
		}
		for (size_t i = 0; i < (size_t)n;) {
			size_t len = 0, j = i;
			int vcl = 0;

			/* one access unit: up to the NAL unit that starts the next one (7.4.2.4.4) */
			for (; j < (size_t)n; j++) {
				const int t = nal_type(&u[j]);
				const int isvcl = t >= 0 && t <= 31;

				if (vcl && (au_start_type(t) || (isvcl && u[j].n > 2 && (u[j].p[2] & 0x80))))
					break;
				vcl |= isvcl;
				if (!used[j])
					len += 4 + u[j].n;
				if (t == HEVC_NAL_EOS || t == HEVC_NAL_EOB) {
					j++;
					break;
				}
			}
			if (len > scap) {
				free(sample);
				scap = len * 2;
				sample = malloc(scap);
				if (!sample)
					return 1;
			}
			len = 0;
			for (size_t k = i; k < j; k++) {
				if (used[k])
					continue;
				sample[len] = (uint8_t)(u[k].n >> 24);
				sample[len + 1] = (uint8_t)(u[k].n >> 16);
				sample[len + 2] = (uint8_t)(u[k].n >> 8);
				sample[len + 3] = (uint8_t)u[k].n;
				memcpy(sample + len + 4, u[k].p, u[k].n);
				len += 4 + u[k].n;
			}
			i = j;
			if (!len)
				continue;
			while ((r = thevc_feed(d, sample, len, vcl ? au : -1)) == 0) {
				if (drain(d, &oc, 1) < 0)
					break;
				usleep(500);
			}
			if (r < 0)
				break;
			au += vcl;
			if (drain(d, &oc, 1) < 0)
				break;
		}
		free(sample);
		free(u);
		free(used);
		free(hvcc);
	} else {
		/* Annex B in pieces of random sizes */
		size_t pos = 0;
		unsigned rng = seed * 2654435761u | 1u;
		int64_t piece = 0;

		d = thevc_open(&c, err, sizeof(err));
		if (!d) {
			printf("MODULE stream=%s mode=annexb status=ERROR open: %s\n", name, err);
			return 1;
		}
		while (pos < size) {
			size_t n;

			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;
			n = 1 + rng % (unsigned)chunk;
			if (n > size - pos)
				n = size - pos;
			while ((r = thevc_feed(d, data + pos, n, piece)) == 0) {
				if (drain(d, &oc, 0) < 0)
					break;
				usleep(500);
			}
			if (r < 0)
				break;
			pos += n;
			piece++;
			if (drain(d, &oc, 0) < 0)
				break;
			if (flushes > 0 && oc.since_flush >= flushes && oc.flushes < 3 && pos < size) {
				/* a seek back to the start: the pass so far does not count (every picture given back first) */
				release_held(d, &oc, 0);
				if (thevc_flush(d) != 0)
					break;
				oc.last_index = -1;
				oc.since_flush = 0;
				oc.flushes++;
				oc.outputs = 0;
				oc.nlines = 0;
				pos = 0;
				piece = 0;
			}
		}
	}
	if (r >= 0)
		thevc_end_of_stream(d);
	/* the rest */
	for (;;) {
		const int k = drain(d, &oc, length);

		if (k < 0)
			break;
		usleep(500);
	}
	thevc_get_stats(d, &st);
	if (thevc_error(d)) {
		snprintf(text, sizeof(text), "%s", thevc_error(d));
		error = 1;
	} else if (c.check_hash && st.hash_mismatch) {
		snprintf(text, sizeof(text), "picture hash mismatch in %d of %d checked pictures", st.hash_mismatch,
		         st.hash_checked);
		error = 1;
	} else if (oc.pts_bad && !flushes) {
		snprintf(text, sizeof(text), "%d output pictures with a wrong pts or index", oc.pts_bad);
		error = 1;
	} else
		snprintf(text, sizeof(text), "decoded");
	if (!error && flushes && oc.flushes != 3) {
		snprintf(text, sizeof(text), "%d flushes of 3", oc.flushes);
		error = 1;
	}
	printf("MODULE stream=%s mode=%s spes=%d+%d%s bands=%d output=%d decoded=%d skipped=%d hash_checked=%d "
	       "hash_mismatch=%d retries=%d follows=%d eretries=%d recgrow=%d switches=%d trials=%d kept=%d swings=%d "
	       "final=%d+%d ent=%.2f pts=%s "
	       "fps=%.1f wait_buffers=%.0f wait_flight=%.0f wait_pools=%.0f flushes=%d status=%s %s\n", name,
	       length ? "length" : "annexb", c.entropy_spes, c.pixel_spes,
	       c.fixed_split ? "" : "auto", c.bands, oc.outputs, st.decoded, st.skipped, st.hash_checked, st.hash_mismatch,
	       st.retries, st.entropy_follows, st.entropy_retries, st.rec_grows,
	       st.switches, st.split_trials, st.split_kept, st.swing_switches, st.entropy_spes, st.spes - st.entropy_spes,
	       st.entropy_spes_mean,
	       length ? (oc.pts_bad ? "BAD" : "ok") : "-", st.fps, st.wait_buffers_ms, st.wait_flight_ms, st.wait_pools_ms,
	       oc.flushes, error ? "ERROR" : "OK", text);
	fflush(stdout);
	thevc_close(d);
	free(data);
	if (oc.md5) {
		for (int i = 0; i < oc.nlines; i++)
			fprintf(oc.md5, "%s\n", oc.lines[i]);
		if (fclose(oc.md5) != 0)
			return 1;
	}
	free(oc.lines);
	return error ? 1 : 0;
}
