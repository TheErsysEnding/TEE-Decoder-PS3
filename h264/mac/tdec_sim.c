/* tdec_sim - the TEE Decoder on the Mac: the building block (ps3/source/tee_decoder.c) over the PS3's decoder
   core (decoder.c) with simulated SPEs (plat_sim.c: one process each on shared memory, the real pixel SPU
   program), used the way an app uses it:
     a feeding thread splits the stream into access units (h264_next_au) and hands them to tdec_feed with a
       time stamp each - Annex B, or (-a 4) as an MP4 would: length-prefixed NAL units, the SPS and PPS left
       out of the samples and given once through tdec_feed_avcc_config (an avcC made from the stream's);
     the display takes every picture at once with tdec_get_picture, copies it out with tdec_copy_i420 and
       releases it.
   Checked per picture: the copy's hash equals the reference that mac/pixel_tool -d wrote (pixel_tool
   checks every picture against ffmpeg), the time stamp is its own access unit's, every picture comes out
   once, POC rises within each IDR period; the core's own check (its hash thread) runs as well.
   -k start: feeding starts at access unit k (as after a seek): the decoder drops what comes before the next
   IDR / I picture. -F n:k: after n pictures out, a seek - the feeder stops, tdec_flush, feeding goes on from
   access unit k (the parameter sets are kept: none are fed again).

   tdec_sim [-c cabac] [-p pixel] [-n max] [-s slots] [-l lead] [-r ring_mb] [-i input_kb] [-a 2|4] [-j]
            [-k start] [-F n:k] stream.264 stream.dref
   -j: the feeder sleeps at random (the decoder runs dry now and then). STUB_JITTER=1 in the environment adds
   random sleeps to the simulated DMA. */
#include "../ps3/source/decoder.h"
#include "../ps3/source/plat.h"
#include "../ps3/source/tee_decoder.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "h264_hdr.h"
#include "pichash.h"

int sim_arena_init(size_t bytes);
size_t sim_arena_used(void);

static uint8_t *read_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t)n + 64);
	if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
		free(b);
		b = NULL;
	}
	fclose(f);
	if (b) {
		memset(b + n, 0, 64);
		*size = (size_t)n;
	}
	return b;
}

/* the access units of the stream */
static const uint8_t **au_at;
static size_t *au_len;
static int nau;

static struct {
	tdec *d;
	int from, fmt, jitter, last;        /* last: the stream's end follows this segment */
	volatile int stop, fed, refused;
	uint8_t *buf;
	pthread_t thread;
} feeder;

static int64_t pts_of(int au)
{
	return 12345 + (int64_t)au * 1500;          /* 90 kHz at 60 pictures/s */
}

/* an access unit as an MP4 sample: every NAL unit but the parameter sets, with a big-endian length of fmt
   bytes in front */
static size_t to_avcc(const uint8_t *au, size_t len, int fmt, uint8_t *out)
{
	size_t pos = 0, nl, o = 0;
	const uint8_t *nal;
	int k;

	while ((nal = h264_next_nal(au, len, &pos, &nl)) != NULL) {
		if ((nal[0] & 31) == 7 || (nal[0] & 31) == 8)
			continue;
		if (fmt == 2 && nl > 0xFFFF)
			return 0;
		for (k = fmt - 1; k >= 0; k--)
			out[o++] = (uint8_t)(nl >> (8 * k));
		memcpy(out + o, nal, nl);
		o += nl;
	}
	return o;
}

/* the stream's first SPS and PPS as an avcC box (MP4's AVCDecoderConfigurationRecord) */
static size_t make_avcc(int fmt, uint8_t *out)
{
	size_t pos = 0, nl, o = 6;
	const uint8_t *nal, *sps = NULL, *pps = NULL;
	size_t sps_len = 0, pps_len = 0;

	while ((nal = h264_next_nal(au_at[0], au_len[0], &pos, &nl)) != NULL) {
		if ((nal[0] & 31) == 7 && !sps) {
			sps = nal;
			sps_len = nl;
		} else if ((nal[0] & 31) == 8 && !pps) {
			pps = nal;
			pps_len = nl;
		}
	}
	if (!sps || !pps)
		return 0;
	out[0] = 1;
	out[1] = sps[1];
	out[2] = sps[2];
	out[3] = sps[3];
	out[4] = (uint8_t)(0xFC | (fmt - 1));
	out[5] = 0xE1;                              /* one SPS */
	out[o++] = (uint8_t)(sps_len >> 8);
	out[o++] = (uint8_t)sps_len;
	memcpy(out + o, sps, sps_len);
	o += sps_len;
	out[o++] = 1;                               /* one PPS */
	out[o++] = (uint8_t)(pps_len >> 8);
	out[o++] = (uint8_t)pps_len;
	memcpy(out + o, pps, pps_len);
	return o + pps_len;
}

static void *feed_thread(void *arg)
{
	int k;

	(void)arg;
	for (k = feeder.from; k < nau && !feeder.stop; k++) {
		const uint8_t *p = au_at[k];
		size_t len = au_len[k];
		int r;

		if (feeder.fmt) {
			len = to_avcc(au_at[k], au_len[k], feeder.fmt, feeder.buf);
			p = feeder.buf;
			if (!len) {
				fprintf(stderr, "access unit %d does not fit %d-byte lengths\n", k, feeder.fmt);
				feeder.refused++;
				break;
			}
		}
		while ((r = tdec_feed(feeder.d, p, len, feeder.fmt, pts_of(k))) == 0 && !feeder.stop)
			usleep(200);
		if (r < 0) {
			fprintf(stderr, "tdec_feed refused access unit %d (%zu bytes)\n", k, len);
			feeder.refused++;
			break;
		}
		feeder.fed += r;
		if (feeder.jitter && rand() % 8 == 0)
			usleep((useconds_t)(rand() % 40000));
	}
	if (feeder.last && !feeder.stop)
		tdec_end_of_stream(feeder.d);
	return NULL;
}

static int feed_start(int from, int last)
{
	feeder.from = from;
	feeder.last = last;
	feeder.stop = 0;
	return pthread_create(&feeder.thread, NULL, feed_thread, NULL);
}

static void feed_stop(void)
{
	feeder.stop = 1;
	pthread_join(feeder.thread, NULL);
}

/* the first access unit at or after k the decoder starts with: an IDR picture or an I slice */
static int start_au(int k)
{
	for (; k < nau; k++) {
		size_t pos = 0, nl;
		const uint8_t *nal;

		while ((nal = h264_next_nal(au_at[k], au_len[k], &pos, &nl)) != NULL) {
			uint8_t rb[64];
			size_t n;
			int t = nal[0] & 31, bit = 8, v, z;

			if (t == 5)
				return k;
			if (t != 1)
				continue;
			n = h264_unescape(nal, nl < 48 ? nl : 48, rb);
			for (v = 0; v < 2; v++) {               /* first_mb_in_slice, slice_type: Exp-Golomb */
				unsigned x = 0, zeros;

				for (z = 0; bit < (int)n * 8 && !((rb[bit >> 3] >> (7 - (bit & 7))) & 1); z++, bit++)
					;
				bit++;
				zeros = (unsigned)z;
				while (z-- > 0) {
					x = x << 1 | ((rb[bit >> 3] >> (7 - (bit & 7))) & 1);
					bit++;
				}
				x += (1u << zeros) - 1;
				if (v == 1 && (x % 5 == 2 || x % 5 == 4))
					return k;
			}
			break;
		}
	}
	return nau;
}

static void log_line(const char *line)
{
	fprintf(stderr, "%s\n", line);
}

int main(int argc, char **argv)
{
	int ncabac = 1, npixel = 3, maxp = 0, slots = 16, lead = 24, ring_mb = 32, i, nref = 0, cap = 0, n, k, bad = 0, unchecked = 0;
	int in_kb = 8192, fmt = 0, jitter = 0, first = 0, start, seg_start, scap, pts_bad = 0, copy_bad = 0, flush_at = -1, flush_to = 0;
	int flushed = 0, out_seg = 0;
	const char *spath = NULL, *rpath = NULL;
	uint8_t *stream, *refs, *i420 = malloc(1920 * 1088 * 3 / 2);
	size_t size, rsize;
	uint32_t *ref = NULL;
	char err[200], *line;
	tdec *d;
	tdec_config c;
	decoder *core;
	const dec_picstat *st;
	int *seen, out = 0, last_period = -1, last_poc = 0, order_bad = 0, r;
	uint64_t t0, t1;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-c") && i + 1 < argc)
			ncabac = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-p") && i + 1 < argc)
			npixel = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			maxp = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-s") && i + 1 < argc)
			slots = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-l") && i + 1 < argc)
			lead = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-r") && i + 1 < argc)
			ring_mb = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-i") && i + 1 < argc)
			in_kb = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-a") && i + 1 < argc)
			fmt = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-k") && i + 1 < argc)
			first = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-F") && i + 1 < argc)
			sscanf(argv[++i], "%d:%d", &flush_at, &flush_to);
		else if (!strcmp(argv[i], "-j"))
			jitter = 1;
		else if (!spath)
			spath = argv[i];
		else
			rpath = argv[i];
	}
	if (!spath || !rpath) {
		fprintf(stderr, "usage: tdec_sim [-c cabac] [-p pixel] [-n max] [-s slots] [-l lead] [-r ring_mb] [-i input_kb] [-a 2|4] [-j] "
		        "[-k start] [-F n:k] stream.264 stream.dref\n");
		return 2;
	}
	stream = read_file(spath, &size);
	refs = read_file(rpath, &rsize);
	if (!stream || !refs || !i420) {
		fprintf(stderr, "cannot read %s or %s\n", spath, rpath);
		return 1;
	}
	refs[rsize] = 0;
	for (line = (char *)refs; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
		unsigned idx, type, h;

		if (*line == '#' || sscanf(line, "%u %u %x", &idx, &type, &h) != 3)
			continue;
		if ((int)idx >= cap) {
			cap = cap ? cap * 2 : 4096;
			ref = realloc(ref, sizeof(uint32_t) * (size_t)cap);
		}
		ref[idx] = h;
		if ((int)idx + 1 > nref)
			nref = (int)idx + 1;
	}
	/* the access units */
	{
		size_t pos = 0, len;
		const uint8_t *au;
		int acap = 0;

		while (tdec_next_au(stream, size, &pos, &au, &len)) {
			if (nau == acap) {
				acap = acap ? acap * 2 : 1024;
				au_at = realloc(au_at, sizeof(*au_at) * (size_t)acap);
				au_len = realloc(au_len, sizeof(*au_len) * (size_t)acap);
			}
			au_at[nau] = au;
			au_len[nau++] = len;
		}
	}
	start = start_au(first);
	if (start >= nau) {
		fprintf(stderr, "no IDR / I picture at or after access unit %d\n", first);
		return 1;
	}
	if (sim_arena_init((size_t)1 << 30) != 0) {
		fprintf(stderr, "no arena\n");
		return 1;
	}
	tdec_default(&c);
	c.ncabac = ncabac;
	c.npixel = npixel;
	c.pictures = slots;
	c.records_bytes = (uint32_t)ring_mb << 20;
	c.input_bytes = (uint32_t)in_kb << 10;
	c.lead = lead;
	c.max_pictures = maxp;
	c.timeout_ms = 60000;
	c.log = log_line;
	c.check = 1;
	if (flush_at < 0) {                         /* the core's own check: decode indices from the run's start */
		c.check_ref = start < nref ? ref + start : NULL;
		c.check_n = start < nref ? nref - start : 0;
	}
	c.stats_pictures = nau + 1;
	d = tdec_open(&c, err, sizeof(err));
	if (!d) {
		fprintf(stderr, "tdec_open: %s\n", err);
		return 1;
	}
	core = (decoder *)tdec_core(d);
	scap = dec_stats_cap(core);
	seen = calloc((size_t)nau + 1, sizeof(int));
	feeder.d = d;
	feeder.fmt = fmt;
	feeder.jitter = jitter;
	feeder.buf = malloc(4u << 20);
	if (fmt) {                                  /* MP4: the parameter sets come from the avcC */
		uint8_t avcc[1024];
		size_t alen = make_avcc(fmt, avcc);

		r = alen ? tdec_feed_avcc_config(d, avcc, alen) : -9;
		if (r != fmt) {
			fprintf(stderr, "tdec_feed_avcc_config: %d (expected %d)\n", r, fmt);
			return 1;
		}
	} else if (first > 0) {                     /* Annex B from the middle: the parameter sets first */
		size_t pos = 0, nl, o = 0;
		const uint8_t *nal;
		uint8_t ps[4096];

		while ((nal = h264_next_nal(au_at[0], au_len[0], &pos, &nl)) != NULL)
			if (((nal[0] & 31) == 7 || (nal[0] & 31) == 8) && o + nl + 4 <= sizeof(ps)) {
				memcpy(ps + o, "\0\0\0\1", 4);
				memcpy(ps + o + 4, nal, nl);
				o += nl + 4;
			}
		if (!o || tdec_feed(d, ps, o, TDEC_ANNEXB, -1) != 1) {
			fprintf(stderr, "the parameter sets could not be fed\n");
			return 1;
		}
	}
	t0 = plat_ticks();
	seg_start = start;
	if (feed_start(first, flush_at < 0) != 0) {
		fprintf(stderr, "no feeder thread\n");
		return 1;
	}
	/* the display: every picture at once, in display order */
	for (;;) {
		tdec_picture pic;

		r = tdec_get_picture(d, &pic);
		if (r < 0)
			break;
		if (r == 0) {
			usleep(50);
			continue;
		}
		{
			int au = seg_start + pic.decode_index;
			dec_picstat *s = &dec_stats_rw(core)[pic.decode_index % scap];
			uint32_t h;

			if (au < 0 || au >= nau || seen[au]++ || pic.index != out_seg)
				order_bad++;
			if (pic.pts != pts_of(au) && pts_bad++ < 5)
				fprintf(stderr, "output %d (picture %d): time stamp %lld, fed %lld\n", out, pic.decode_index, (long long)pic.pts,
				        (long long)pts_of(au));
			tdec_copy_i420(&pic, i420);
			h = pichash_picture(i420, pic.width, i420 + pic.width * pic.height, i420 + pic.width * pic.height * 5 / 4, pic.width / 2,
			                    pic.width, pic.height);
			if (au < nref && h != ref[au] && copy_bad++ < 5)
				fprintf(stderr, "output %d (access unit %d): copy hash %08x, reference %08x\n", out, au, h, ref[au]);
			s->vb_shown = out;
			tdec_release_picture(d, &pic);
			tdec_release_picture(d, &pic);      /* a second release does nothing */
			out++;
			out_seg++;
		}
		if (!flushed && flush_at >= 0 && out >= flush_at) {      /* a seek */
			feed_stop();
			if (tdec_flush(d) != 0) {
				fprintf(stderr, "tdec_flush: %s\n", tdec_error(d));
				return 1;
			}
			flushed = 1;
			memset(seen, 0, sizeof(int) * (size_t)(nau + 1));   /* a seek back shows pictures again */
			seg_start = start_au(flush_to);
			out_seg = 0;
			printf("  seek after %d pictures: flushed, feeding from access unit %d (the decoder starts at %d)\n", out, flush_to,
			       seg_start);
			if (feed_start(flush_to, 1) != 0)
				return 1;
		}
	}
	if (tdec_error(d)) {
		fprintf(stderr, "run failed: %s\n", tdec_error(d));
		return 1;
	}
	while (!dec_done(core))
		usleep(1000);
	t1 = plat_ticks();
	feed_stop();
	st = dec_stats(core, &n);
	if (n > scap) {
		fprintf(stderr, "statistics ring smaller than the run (%d / %d)\n", scap, n);
		return 1;
	}
	/* output order of the (last) run: the decode indices in output order, POC rising inside each IDR period */
	{
		int *by_out = malloc(sizeof(int) * (size_t)(n + 1)), period = -1;

		for (k = 0; k < n; k++)
			by_out[k] = -1;
		for (k = 0; k < n; k++) {
			if (st[k].out_idx < 0 || st[k].out_idx >= n || by_out[st[k].out_idx] >= 0)
				order_bad++;
			else
				by_out[st[k].out_idx] = k;
		}
		for (k = 0; k < n; k++) {
			int p = by_out[k];

			if (p < 0)
				continue;
			if (st[p].type == 2)
				period++;
			if (period == last_period && st[p].poc <= last_poc)
				order_bad++;
			last_period = period;
			last_poc = st[p].poc;
		}
		free(by_out);
	}
	for (k = 0; k < n; k++) {
		if (st[k].hash_ok < 0)
			unchecked++;
		else if (!st[k].hash_ok && bad++ < 5)
			fprintf(stderr, "picture %d (%c): hash %08x, reference %08x\n", k, "PBI"[st[k].type], st[k].hash,
			        start + k < nref ? ref[start + k] : 0);
	}
	{
		const dec_spestat *sp;
		int ns, j, expect = flush_at >= 0 ? flush_at + (nau - seg_start) : nau - start;
		double wall = (double)(t1 - t0) / 1e9;

		printf("%s: %d CABAC + %d pixel SPEs (simulated), %d pictures out in %.1f s (%.1f pictures/s on this Mac), "
		       "%d differ from the reference (copies), core check: %d differ, %d unchecked; output order errors %d, arena %zu MB\n",
		       spath, ncabac, npixel, out, wall, out / wall, copy_bad, bad, flush_at >= 0 ? 0 : unchecked, order_bad,
		       sim_arena_used() >> 20);
		printf("  input: %d access units, fed %d from %d (%s, input ring %d KB%s), the run starts at %d; time stamps wrong %d, "
		       "refused %d\n", nau, feeder.fed, first, fmt ? (fmt == 4 ? "MP4-like, 4-byte lengths, avcC" : "2-byte lengths, avcC") : "Annex B",
		       in_kb, jitter ? ", feeder with pauses" : "", start, pts_bad, feeder.refused);
		{
			uint64_t polls = 0, wait = 0, rows = 0, tot = 0;
			int types[3] = { 0 }, maxpo = 0;

			for (k = 0; k < n; k++) {
				polls += st[k].pix_polls;
				wait += st[k].parts[RT_REFWAIT];
				rows += st[k].pix_rows;
				tot += st[k].pix_ticks;
				types[st[k].type]++;
				if (st[k].pix_polls > (uint32_t)maxpo)
					maxpo = (int)st[k].pix_polls;
			}
			printf("  pixel jobs (last run): %.2f ms each (Mac, plain C), of that row ends %.2f ms, waiting for references %.3f ms; "
			       "%llu progress reads came too early (at most %d in one picture); P %d B %d I %d\n",
			       tot / 79.8e3 / n, rows / 79.8e3 / n, wait / 79.8e3 / n, (unsigned long long)polls, maxpo, types[0], types[1], types[2]);
		}
		sp = dec_spe_stats(core, &ns);
		for (j = 0; j < ns; j++)
			printf("  SPE %d (%s): %u jobs, busy %.0f%% of the run, of that waiting %.0f%%\n", j, sp[j].kind ? "pixel" : "CABAC",
			       (unsigned)sp[j].jobs, 100.0 * sp[j].busy / 79.8e6 / wall, sp[j].busy ? 100.0 * sp[j].waited / sp[j].busy : 0.0);
		tdec_close(d);
		if (!maxp && out != expect) {
			printf("  %d pictures out, %d expected\n", out, expect);
			return 1;
		}
	}
	return bad || copy_bad || (flush_at < 0 && unchecked) || order_bad || pts_bad || feeder.refused ? 1 : 0;
}
