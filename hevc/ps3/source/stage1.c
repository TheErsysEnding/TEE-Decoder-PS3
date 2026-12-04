/* TEE HEVC SPU Test - stage 1 (stage1.h): the entropy side of HEVC on ONE SPE, measured per picture.

   The PPU side is hevc/common's decoder (hevc_dec, parse only) with the entropy hook: for every slice segment it
   copies the slice data into a 128-byte aligned buffer, makes the job (hevc_ejob_prepare - the code the Mac
   simulation hevc/mac/spu_entropy_sim.c runs too), sends its address to SPE 0 (spu_entropy) and waits for the answer;
   the SPE writes the records into the decoder's record buffer and the TMVP motion into the current picture's colmv
   array by DMA. No reconstruction, no loop filters. Per picture the FNV-1a 64 of its records is compared with the
   Mac's (<name>.rhash), its SPE time is the sum of its jobs' decrementer ticks (the SPU program counts from taking the
   job's address out of its mailbox to its result's DMA: DMA waits included, the PPU's work - this file, hevc_dec, the
   hash - outside).

   Streams are read piece by piece (READ_CHUNK, the buffer grows only for a NAL unit larger than it), so a 4K stream of
   125 MB needs no more memory than a short one.

   Log lines (log.h prefixes the time):
     STAGE1 start: ...                                     the program, the streams, the flags
     PIC <name> <decode#> poc=<POC> types=<I|P|B..> slices=<n> bytes=<slice data> rec=<record bytes> spu_us=<us>
         bins=<n> hash=<ok|BAD|NOREF>                      one per picture, in decoding order
     STAGE1 <name> pictures=<n> equal=<n> mbps=<input Mbit/s at the stream's rate> spu_ms_mean=<ms> p50=<ms>
         p99=<ms> max=<ms> imax=<ms of the slowest I picture> fps1spe=<1000 / mean> want=<pictures expected>
         size=<w>x<h> fps=<n>/<d> bins_mean=<n> jobs=<n> ctu_rec_max=<bytes> wait_pct=<DMA waits % of SPE time>
         stack_low=<lowest stack address of the SPU program, hex> status=<OK|FAILED> [why]
     STAGE1 DONE streams=<n> pictures=<n> mismatches=<n>  (mismatches: pictures not equal or missing)

   THP_COMMON: hevc_bits.c hevc_ps.c hevc_sh.c hevc_sei.c hevc_dpb.c hevc_dec.c md5.c hevc_avail.c hevc_cabac.c
   THP_COMMON: hevc_ctu.c hevc_mv.c hevc_bs.c hevc_recon.c hevc_intra.c hevc_tr.c hevc_inter.c hevc_dbk.c hevc_sao.c */
#include "stage1.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/file.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "log.h"
#include "thp_plat.h"
#include "spu_entropy_bin.h"                 /* spu_entropy_bin[]: the SPU program (build/spu/spu_entropy.bin) */

#define SPE              0
#define MAX_STREAMS      64
#define READ_CHUNK       (4u << 20)          /* bytes read from a stream at a time */
#define MAX_NAL          (96u << 20)         /* the read buffer grows up to this for one NAL unit */
#define REC_LIMIT        (32u << 20)         /* record buffer of a picture at most (the largest 4K one measured: 5 MB) */
#define ANSWER_WAIT_US   60000000            /* RPCS3 compiles the program's code on first use: be patient */

typedef struct {
	char name[96];                           /* without .hevc */
	uint64_t *hash;                          /* the Mac's per picture */
	uint32_t *rbytes;
	int n_ref;
	int fps_num, fps_den;
} stream_t;

static struct {
	const volatile int *cancel;
	char dir[160];
	uint32_t limit;
	double mhz;
	int hung;
	/* SPE side */
	hevc_ejob *job;
	hevc_eres *res;
	uint8_t *bnd;
	uint8_t *data;
	size_t data_cap;
	uint32_t seq, pic_seq;
	/* the current picture */
	uint64_t pic_ticks, pic_bins;
	uint32_t pic_bytes;
	/* the current stream */
	stream_t *st;
	uint32_t pictures, equal, jobs;
	double *us;
	uint8_t *intra;
	uint32_t cap;
	uint64_t nal_bytes, ticks, waits, bins;
	uint32_t ctu_rec_max, stack_low;
	int w, h;
} S;

/* ---- the reference -------------------------------------------------------------------------------------------- */
static void stream_free(stream_t *st)
{
	free(st->hash);
	free(st->rbytes);
	st->hash = NULL;
	st->rbytes = NULL;
}

/* <name>.rhash: "# ... fps=<n>/<d> ..." then "<16 hex> <record bytes> <POC>" per picture; 0 = ok */
static int rhash_read(stream_t *st)
{
	char path[300], line[256];
	FILE *f;
	int cap = 0;

	snprintf(path, sizeof(path), "%.159s/%.95s.rhash", S.dir, st->name);
	f = fopen(path, "r");
	if (!f)
		return -1;
	st->n_ref = 0;
	st->fps_num = 30;
	st->fps_den = 1;
	while (fgets(line, sizeof(line), f)) {
		unsigned long long h;
		unsigned long b;
		char *p;

		if (line[0] == '#') {
			if ((p = strstr(line, "fps=")) != NULL && sscanf(p, "fps=%d/%d", &st->fps_num, &st->fps_den) != 2)
				st->fps_den = 1;
			continue;
		}
		if (sscanf(line, "%16llx %lu", &h, &b) != 2)
			continue;
		if (st->n_ref == cap) {
			uint64_t *nh;
			uint32_t *nb;

			cap = cap ? cap * 2 : 1024;
			nh = realloc(st->hash, sizeof(*nh) * (size_t)cap);
			if (nh)
				st->hash = nh;
			nb = realloc(st->rbytes, sizeof(*nb) * (size_t)cap);
			if (nb)
				st->rbytes = nb;
			if (!nh || !nb) {
				fclose(f);
				return -1;
			}
		}
		st->hash[st->n_ref] = h;
		st->rbytes[st->n_ref] = (uint32_t)b;
		st->n_ref++;
	}
	fclose(f);
	if (st->fps_num < 1 || st->fps_den < 1) {
		st->fps_num = 30;
		st->fps_den = 1;
	}
	return st->n_ref > 0 ? 0 : -1;
}

/* ---- the entropy hook: one slice segment on the SPE ----------------------------------------------------------- */
static int on_slice(void *user, const hevc_entropy_job *ej, hevc_err *err)
{
	const size_t dma = (ej->size + 15) & ~(size_t)15;
	hevc_ejob_mem m;
	thp_event ev;
	int r;

	(void)user;
	if (dma > S.data_cap) {
		thp_free(S.data);
		S.data_cap = dma + (dma >> 2) + 65536;
		S.data = thp_alloc(S.data_cap, 128);
		if (!S.data) {
			S.data_cap = 0;
			return hevc_fail(err, HEVC_E_MEMORY, "slice data buffer of %zu bytes", dma);
		}
	}
	memcpy(S.data, ej->data, ej->size);
	memset(S.data + ej->size, 0, dma - ej->size);
	if (ej->slice_idx == 0) {
		S.pic_seq++;
		S.pic_ticks = S.pic_bins = 0;
		S.pic_bytes = 0;
	}
	memset(&m, 0, sizeof(m));
	m.seq = ++S.seq;
	m.pic_seq = S.pic_seq;
	m.data_ea = thp_ea(S.data);
	m.data_dma = (uint32_t)dma;
	m.rec_ea = thp_ea(ej->rec->buf);
	m.col_ea = ej->col_pic ? thp_ea(ej->col_pic->col) : 0;
	m.cur_col_ea = thp_ea(ej->cur->col);
	m.bnd_ea = thp_ea(S.bnd);
	m.result_ea = thp_ea(S.res);
	if ((r = hevc_ejob_prepare(S.job, ej, &m, err)) < 0)
		return r;
	memset(S.res, 0, sizeof(*S.res));
	if (thp_spe_send(SPE, thp_ea(S.job)) != 0)
		return hevc_fail(err, HEVC_E_STATE, "job %u: the SPE's mailbox did not take it", S.seq);
	for (;;) {
		r = thp_wait(ANSWER_WAIT_US, &ev);
		if (r == THP_EV_SPE)
			break;
		if (r == THP_EV_NONE) {
			S.hung = 1;
			return hevc_fail(err, HEVC_E_STATE, "job %u: no answer of the SPE within %d s", S.seq,
			                 ANSWER_WAIT_US / 1000000);
		}
		if (r < 0)
			return hevc_fail(err, HEVC_E_STATE, "job %u: waiting for the answer failed", S.seq);
	}
	if (ev.spe != SPE || THP_ANSWER_SEQ(ev.word) != (S.seq & 0xFFFFu) || THP_ANSWER_STATUS(ev.word) != S.res->status)
		return hevc_fail(err, HEVC_E_STATE, "job %u: answer %06x from SPE %d, result status %u", S.seq,
		                 (unsigned)ev.word, ev.spe, S.res->status);
	S.jobs++;
	S.pic_ticks += S.res->ticks_total;
	S.pic_bins += (uint64_t)S.res->bins_ctx + S.res->bins_bypass + S.res->bins_term;
	S.pic_bytes += (uint32_t)ej->size;
	S.waits += (uint64_t)S.res->ticks_wait_data + S.res->ticks_wait_rec + S.res->ticks_wait_col + S.res->ticks_wait_bnd;
	if (S.res->ctu_rec_max > S.ctu_rec_max)
		S.ctu_rec_max = S.res->ctu_rec_max;
	if (S.res->stack_low && (!S.stack_low || S.res->stack_low < S.stack_low))
		S.stack_low = S.res->stack_low;
	return hevc_ejob_finish(S.res, S.job, ej, err);
}

/* ---- per picture ---------------------------------------------------------------------------------------------- */
static void on_picture(void *user, const hevc_pic_info *pi)
{
	stream_t *st = S.st;
	const uint64_t h = hevc_fnv1a64(pi->rec, pi->rec_size);
	const uint32_t i = S.pictures;
	const int have = (int)i < st->n_ref, eq = have && st->hash[i] == h;
	const double us = (double)S.pic_ticks / S.mhz;
	char types[4];
	int n = 0;

	(void)user;
	if (pi->slice_types & 4)
		types[n++] = 'I';
	if (pi->slice_types & 2)
		types[n++] = 'P';
	if (pi->slice_types & 1)
		types[n++] = 'B';
	types[n] = 0;
	if (i >= S.cap) {
		const uint32_t nc = S.cap ? S.cap * 2 : 1024;
		double *nu = realloc(S.us, sizeof(double) * nc);
		uint8_t *ni;

		if (nu)
			S.us = nu;
		ni = realloc(S.intra, nc);
		if (ni)
			S.intra = ni;
		if (nu && ni)
			S.cap = nc;
	}
	if (i < S.cap) {
		S.us[i] = us;
		S.intra[i] = pi->slice_types == 4;
	}
	S.pictures++;
	S.equal += eq;
	S.ticks += S.pic_ticks;
	S.bins += S.pic_bins;
	S.w = pi->pic->w;
	S.h = pi->pic->h;
	log_line("PIC %s %u poc=%d types=%s slices=%d bytes=%u rec=%u spu_us=%.0f bins=%llu hash=%s", st->name,
	         (unsigned)pi->decode_index, pi->poc, types, pi->nslices, S.pic_bytes, (unsigned)pi->rec_size, us,
	         (unsigned long long)S.pic_bins, eq ? "ok" : have ? "BAD" : "NOREF");
	if (have && !eq)
		log_line("PIC %s %u hash %016llx, the Mac's %016llx (records %u bytes, the Mac's %u)", st->name,
		         (unsigned)pi->decode_index, (unsigned long long)h, (unsigned long long)st->hash[i],
		         (unsigned)pi->rec_size, st->rbytes[i]);
}

/* ---- statistics ------------------------------------------------------------------------------------------------ */
static int cmp_double(const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

/* the p-quantile (nearest rank) of v[0 .. n) (sorted in place) */
static double quantile(double *v, uint32_t n, double p)
{
	uint32_t k;

	if (!n)
		return 0;
	qsort(v, n, sizeof(*v), cmp_double);
	k = (uint32_t)(p * n + 0.999999);
	if (k < 1)
		k = 1;
	if (k > n)
		k = n;
	return v[k - 1];
}

/* ---- one stream --------------------------------------------------------------------------------------------- */
static const char *code_name(int code)
{
	switch (code) {
	case HEVC_E_BITSTREAM: return "HEVC_E_BITSTREAM";
	case HEVC_E_UNSUPPORTED: return "HEVC_E_UNSUPPORTED";
	case HEVC_E_MEMORY: return "HEVC_E_MEMORY";
	case HEVC_E_STATE: return "HEVC_E_STATE";
	default: return "HEVC_E_?";
	}
}

/* returns the stream's mismatches (pictures not equal or missing); *error set when it could not run to its end */
static uint32_t run_stream(stream_t *st, int *error)
{
	char path[300], why[260];
	hevc_dec_opts o;
	hevc_err err = { 0, { 0 } };
	hevc_dec *d = NULL;
	uint8_t *buf = NULL;
	size_t cap = READ_CHUNK, len = 0, pos = 0;
	uint32_t want, n_us;
	int eof = 0, ret = 0, limited = 0;
	s32 fd = -1;
	double mean = 0, p50, p99, mx = 0, imax = 0, mbps = 0;
	const double fps = (double)st->fps_num / st->fps_den;

	*error = 0;
	why[0] = 0;
	S.st = st;
	S.pictures = S.equal = S.jobs = 0;
	S.nal_bytes = S.ticks = S.waits = S.bins = 0;
	S.ctu_rec_max = 0;
	S.w = S.h = 0;
	want = S.limit && S.limit < (uint32_t)st->n_ref ? S.limit : (uint32_t)st->n_ref;
	snprintf(path, sizeof(path), "%.159s/%.95s.hevc", S.dir, st->name);
	if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0) {
		snprintf(why, sizeof(why), "cannot open %.200s", path);
		*error = 1;
		goto out;
	}
	buf = malloc(cap);
	memset(&o, 0, sizeof(o));
	o.parse_only = 1;
	o.entropy_slice = on_slice;
	d = buf ? hevc_dec_open(&o, NULL, NULL, &err) : NULL;
	if (!d) {
		snprintf(why, sizeof(why), "no memory for the decoder");
		*error = 1;
		goto out;
	}
	hevc_dec_set_pic_done(d, on_picture, NULL);
	hevc_dec_set_rec_limit(d, REC_LIMIT);
	/* Annex B: a NAL unit goes to the decoder once the start code after it (or the end of the file) is read */
	for (;;) {
		size_t s, e, next;

		if ((S.limit && S.pictures >= S.limit) || *S.cancel || S.hung) {
			limited = S.limit && S.pictures >= S.limit;
			break;
		}
		if (hevc_annexb_next(buf + pos, len - pos, eof, &s, &e, &next)) {
			S.nal_bytes += e - s;
			ret = hevc_dec_nal(d, buf + pos + s, e - s);
			pos += next;
			if (ret)
				break;
			continue;
		}
		pos += next;
		if (eof)
			break;
		memmove(buf, buf + pos, len - pos);
		len -= pos;
		pos = 0;
		if (len == cap) {
			uint8_t *nb = cap * 2 <= MAX_NAL ? realloc(buf, cap * 2) : NULL;

			if (!nb) {
				snprintf(why, sizeof(why), "a NAL unit larger than %zu bytes", cap);
				*error = 1;
				goto out;
			}
			buf = nb;
			cap *= 2;
		}
		{
			const size_t ask = cap - len < READ_CHUNK ? cap - len : READ_CHUNK;
			u64 got = 0;

			if (sysLv2FsRead(fd, buf + len, ask, &got) != 0) {
				snprintf(why, sizeof(why), "read error on %.200s", path);
				*error = 1;
				goto out;
			}
			len += (size_t)got;
			if (got == 0)
				eof = 1;
		}
	}
	if (!ret && !limited && !*S.cancel && !S.hung)
		ret = hevc_dec_flush(d);
	if (ret) {
		snprintf(why, sizeof(why), "%s %s", code_name(ret), hevc_dec_error(d)->msg);
		*error = 1;
	}
out:
	if (d)
		hevc_dec_close(d);
	free(buf);
	if (fd >= 0)
		sysLv2FsClose(fd);
	n_us = S.pictures < S.cap ? S.pictures : S.cap;
	for (uint32_t i = 0; i < n_us; i++) {
		mean += S.us[i];
		if (S.us[i] > mx)
			mx = S.us[i];
		if (S.intra[i] && S.us[i] > imax)
			imax = S.us[i];
	}
	mean = n_us ? mean / n_us : 0;
	p50 = quantile(S.us, n_us, 0.50);
	p99 = quantile(S.us, n_us, 0.99);
	if (S.pictures)
		mbps = (double)S.nal_bytes * 8.0 * fps / S.pictures / 1e6;
	if (!*error && S.pictures != want)
		snprintf(why, sizeof(why), "%u pictures decoded, %u expected", S.pictures, want);
	else if (!*error && S.equal != S.pictures)
		snprintf(why, sizeof(why), "%u pictures differ from the Mac's", S.pictures - S.equal);
	log_line("STAGE1 %s pictures=%u equal=%u mbps=%.2f spu_ms_mean=%.3f p50=%.3f p99=%.3f max=%.3f imax=%.3f "
	         "fps1spe=%.1f want=%u size=%dx%d fps=%d/%d bins_mean=%.0f jobs=%u ctu_rec_max=%u wait_pct=%.2f "
	         "stack_low=%x status=%s%s%s", st->name, S.pictures, S.equal, mbps, mean / 1000, p50 / 1000, p99 / 1000,
	         mx / 1000, imax / 1000, mean > 0 ? 1e6 / mean : 0.0, want, S.w, S.h, st->fps_num, st->fps_den,
	         S.pictures ? (double)S.bins / S.pictures : 0.0, S.jobs, S.ctu_rec_max,
	         S.ticks ? 100.0 * (double)S.waits / (double)S.ticks : 0.0, S.stack_low,
	         why[0] || *error ? "FAILED" : "OK", why[0] ? " " : "", why);
	return (want > S.equal ? want - S.equal : 0) + (S.pictures > want ? S.pictures - want : 0) +
	       (*error && S.equal >= want ? 1 : 0);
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

	snprintf(path, sizeof(path), "%.159s/%.120s", S.dir, name);
	return sysLv2FsStat(path, &st) == 0;
}

int stage1_run(const char *dir, const volatile int *cancel)
{
	static stream_t streams[MAX_STREAMS];
	sysFSDirent e;
	u64 nread = 0;
	s32 dfd;
	int n = 0, skipped = 0, prog, outcome = RUN_OK, errors = 0, exit_status = 0;
	uint32_t pictures = 0, mismatches = 0, done = 0;
	char list[512];
	size_t ll = 0;

	memset(&S, 0, sizeof(S));
	S.cancel = cancel;
	snprintf(S.dir, sizeof(S.dir), "%s", dir);
	/* the streams with their reference, the flag LIMIT<n> */
	if (sysLv2FsOpenDir(dir, &dfd) != 0) {
		log_line("STAGE1 FAILED: no folder %s", dir);
		return RUN_INCOMPLETE;
	}
	while (sysLv2FsReadDir(dfd, &e, &nread) == 0 && nread > 0) {
		const size_t l = strlen(e.d_name);

		if (!strncmp(e.d_name, "LIMIT", 5) && e.d_name[5] >= '0' && e.d_name[5] <= '9' && !strchr(e.d_name, '.')) {
			S.limit = (uint32_t)strtoul(e.d_name + 5, NULL, 10);
			continue;
		}
		if (l > 5 && !strcmp(e.d_name + l - 5, ".hevc") && l - 5 < sizeof(streams[0].name)) {
			char rh[120];

			snprintf(rh, sizeof(rh), "%.*s.rhash", (int)(l - 5), e.d_name);
			if (!exists(rh)) {
				log_line("STAGE1 %s: no %s - skipped", e.d_name, rh);
				skipped++;
				continue;
			}
			if (n < MAX_STREAMS) {
				memset(&streams[n], 0, sizeof(streams[n]));
				snprintf(streams[n].name, sizeof(streams[n].name), "%.*s", (int)(l - 5), e.d_name);
				n++;
			}
		}
	}
	sysLv2FsCloseDir(dfd);
	qsort(streams, (size_t)n, sizeof(streams[0]), cmp_name);
	for (int i = 0; i < n && ll < sizeof(list) - 100; i++)
		ll += (size_t)snprintf(list + ll, sizeof(list) - ll, "%s%s", i ? " " : "", streams[i].name);
	list[ll] = 0;
	log_line("STAGE1 start: spu_entropy (%u bytes) on SPE %d; %d streams with a .rhash (%s)%s; LIMIT %u%s",
	         (unsigned)spu_entropy_bin_size, SPE, n, n ? list : "none", skipped ? ", some skipped" : "", S.limit,
	         S.limit ? " pictures per stream" : " (none: whole streams)");
	if (n == 0) {
		log_line("STAGE1 DONE streams=0 pictures=0 mismatches=0 (no streams)");
		return RUN_INCOMPLETE;
	}
	/* the SPE first, then the memory (lv2 takes the SPU thread group's context from the same user memory) */
	if (thp_init() != 0 || (prog = thp_program_add(spu_entropy_bin, "spu_entropy")) < 0 ||
	    thp_spe_start(SPE, prog, NULL) != 0) {
		log_line("STAGE1 FAILED: the SPE did not start");
		thp_shutdown();
		return RUN_INCOMPLETE;
	}
	S.mhz = thp_tick_mhz();
	S.job = thp_alloc(sizeof(hevc_ejob), 128);
	S.res = thp_alloc(sizeof(hevc_eres), 128);
	S.bnd = thp_alloc(HEVC_EJOB_BND_BYTES, 128);
	if (!S.job || !S.res || !S.bnd) {
		log_line("STAGE1 FAILED: no memory for the jobs");
		outcome = RUN_INCOMPLETE;
		goto end;
	}
	memset(S.bnd, 0, HEVC_EJOB_BND_BYTES);
	for (int i = 0; i < n && !*cancel && !S.hung; i++) {
		int error;
		uint32_t mm;

		if (rhash_read(&streams[i]) != 0) {
			log_line("STAGE1 %s pictures=0 equal=0 status=FAILED its .rhash has no picture", streams[i].name);
			errors++;
			stream_free(&streams[i]);
			continue;
		}
		mm = run_stream(&streams[i], &error);
		pictures += S.pictures;
		mismatches += mm;
		errors += error;
		done++;
		stream_free(&streams[i]);
	}
	log_line("STAGE1 DONE streams=%u pictures=%u mismatches=%u%s", done, pictures, mismatches,
	         *cancel ? " (cancelled)" : S.hung ? " (the SPE hung)" : errors ? " (streams with errors)" : "");
	if (*cancel)
		outcome = RUN_CANCELLED;
	else if (S.hung)
		outcome = RUN_INCOMPLETE;
	else if (mismatches || errors)
		outcome = RUN_CHECKS_FAILED;
end:
	{
		const int r = thp_spe_stop(SPE, THP_STOP_WAIT_US, &exit_status);

		log_line("STAGE1 SPE %d %s (%d jobs)", SPE, r == 0 ? "ended" : r == 1 ? "terminated" : "could not be stopped",
		         r == 0 ? exit_status : -1);
	}
	thp_shutdown();
	thp_free(S.job);
	thp_free(S.res);
	thp_free(S.bnd);
	thp_free(S.data);
	free(S.us);
	free(S.intra);
	return outcome;
}
