/* TEE HEVC SPU Test - stage 2 (stage2.h): HEVC on the SPEs, picture by picture - the entropy side on SPE 0, then the
   pixel side on SPE 1 - every output picture's MD5 against the reference.

   The PPU side is hevc/common's decoder (hevc_dec) with both hooks: the entropy hook (as stage1.c: for every slice
   segment the slice data copied into a 128-byte aligned buffer, the job made by hevc_ejob_prepare and sent to SPE 0;
   the SPE writes the records and the TMVP motion), and the pixel hook (hevc_px.h: once a picture's records are complete,
   the job made by hevc_pjob_prepare - the code the Mac simulation hevc/mac/spu_pixel_sim.c runs too - and sent to SPE 1,
   which writes the picture's final samples into its DPB slot by DMA). The two SPEs take turns (one picture at a time:
   stage 3 overlaps them). The decoder's output callback computes each output picture's MD5 as hevcdec -md5 does (the
   cropped picture as ffmpeg's rawvideo yuv420p frame) and compares it with the reference's line of that output index.
   SPE times: each SPU program's decrementer from taking its job's address out of the mailbox to its result's DMA (DMA
   waits included), summed per picture for the entropy jobs; the PPU's work (this file, hevc_dec, the MD5s) outside.

   Streams are read piece by piece (READ_CHUNK). With LIMIT<n> a stream stops once n pictures are decoded (as stage 1:
   the decoder finishes a picture at the first slice segment of the next one, whose entropy jobs are made then), without
   flushing the DPB: the pictures output by then are a prefix of the stream's output order, and those are checked
   (pictures still in the DPB are not).

   Log lines (log.h prefixes the time):
     STAGE2 start: ...                                     the programs, the streams, the flags
     PIC <name> <out#> dec=<decode#> poc=<POC> types=<I|P|B..> slices=<n> bytes=<slice data> rec=<record bytes>
         entropy_us=<us> pixel_us=<us> md5=<ok|BAD|NOREF>  one per output picture, in output order
     STAGE2 <name> pictures=<decoded> output=<n> equal=<n> want=<decoded expected> mbps=<input Mbit/s>
         entropy_ms_mean=<ms> entropy_p99=<ms> entropy_max=<ms> pixel_ms_mean=<ms> p50=<ms> p99=<ms> max=<ms>
         imax=<ms of the slowest I picture's pixel job> fps1spe=<1000 / pixel_ms_mean> size=<w>x<h> fps=<n>/<d>
         boxes=<reference windows per picture> elems=<DMA list elements per picture> wait_pct=<the pixel program's DMA
         waits, % of its SPE time> stack_low=<hex> hash_checked=<n> hash_mismatch=<n> status=<OK|FAILED> [why]
     STAGE2 DONE streams=<n> pictures=<n> mismatches=<n>  (mismatches: output pictures not equal, missing pictures)

   THP_COMMON: hevc_bits.c hevc_ps.c hevc_sh.c hevc_sei.c hevc_dpb.c hevc_dec.c md5.c hevc_avail.c hevc_cabac.c
   THP_COMMON: hevc_ctu.c hevc_mv.c hevc_bs.c hevc_recon.c hevc_intra.c hevc_tr.c hevc_inter.c hevc_dbk.c hevc_sao.c */
#include "stage2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/file.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "hevc_pjob.h"
#include "hevc_px.h"
#include "log.h"
#include "md5.h"
#include "thp_plat.h"
#include "spu_entropy_bin.h"                 /* spu_entropy_bin[]: build/spu/spu_entropy.bin */
#include "spu_pixel_bin.h"                   /* spu_pixel_bin[]: build/spu/spu_pixel.bin */

#define SPE_E            0                   /* the entropy program's SPE */
#define SPE_P            1                   /* the pixel program's */
#define MAX_STREAMS      64
#define READ_CHUNK       (4u << 20)
#define MAX_NAL          (96u << 20)
#define REC_LIMIT        (32u << 20)
#define ANSWER_WAIT_US   60000000            /* RPCS3 compiles a program's code on first use: be patient */
#define PENDING          40                  /* pictures decoded and not output yet, at most (DPB 16 + margin) */

typedef struct {
	char name[96];                           /* without .hevc */
	char ref[120];                           /* the reference file's name */
	char (*md5)[33];                         /* the reference's MD5s in output order */
	int n_ref;
	int fps_num, fps_den;
} stream_t;

/* a decoded picture waiting for its output */
typedef struct {
	int used, poc;
	uint32_t decode;
	char types[4];
	int slices;
	uint32_t bytes, rec;
	double eus, pus;
} pend_t;

static struct {
	const volatile int *cancel;
	char dir[160];
	uint32_t limit;
	int hashsei;
	double mhz;
	int hung;
	/* the entropy SPE */
	hevc_ejob *ejob;
	hevc_eres *eres;
	uint8_t *bnd;
	uint8_t *data;
	size_t data_cap;
	uint32_t seq, pic_seq;
	uint64_t pic_eticks;
	uint32_t pic_bytes;
	/* the pixel SPE */
	hevc_pjob *pjob;
	hevc_pres *pres;
	hevc_pslice *slices;
	hevc_pinter *inter;
	hevc_scaling *scaling;
	uint8_t *carry;
	size_t carry_cap;
	uint32_t pseq;
	/* the current stream */
	stream_t *st;
	uint32_t pictures, outputs, equal;
	double *eus, *pus;
	uint8_t *intra;
	uint32_t cap;
	pend_t pend[PENDING];
	uint64_t nal_bytes, pticks, pwaits;
	uint64_t boxes, elems;
	uint32_t stack_low;
	int w, h;
} S;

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

	snprintf(path, sizeof(path), "%.159s/%.119s", S.dir, st->ref);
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

/* ---- the entropy hook: one slice segment on SPE 0 (as stage1.c) ---------------------------------------------- */
static int wait_answer(int spe, uint32_t seq, const char *what, hevc_err *err)
{
	thp_event ev;
	int r;

	for (;;) {
		r = thp_wait(ANSWER_WAIT_US, &ev);
		if (r == THP_EV_SPE)
			break;
		if (r == THP_EV_NONE) {
			S.hung = 1;
			return hevc_fail(err, HEVC_E_STATE, "%s job %u: no answer of SPE %d within %d s", what, seq, spe,
			                 ANSWER_WAIT_US / 1000000);
		}
		if (r < 0)
			return hevc_fail(err, HEVC_E_STATE, "%s job %u: waiting for the answer failed", what, seq);
	}
	if (ev.spe != spe || THP_ANSWER_SEQ(ev.word) != (seq & 0xFFFFu))
		return hevc_fail(err, HEVC_E_STATE, "%s job %u: answer %06x from SPE %d", what, seq, (unsigned)ev.word, ev.spe);
	return (int)THP_ANSWER_STATUS(ev.word);
}

static int on_slice(void *user, const hevc_entropy_job *ej, hevc_err *err)
{
	const size_t dma = (ej->size + 15) & ~(size_t)15;
	hevc_ejob_mem m;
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
		S.pic_eticks = 0;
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
	m.result_ea = thp_ea(S.eres);
	if ((r = hevc_ejob_prepare(S.ejob, ej, &m, err)) < 0)
		return r;
	memset(S.eres, 0, sizeof(*S.eres));
	if (thp_spe_send(SPE_E, thp_ea(S.ejob)) != 0)
		return hevc_fail(err, HEVC_E_STATE, "entropy job %u: the SPE's mailbox did not take it", S.seq);
	r = wait_answer(SPE_E, S.seq, "entropy", err);
	if (r < 0)
		return r;
	if ((uint32_t)r != S.eres->status)
		return hevc_fail(err, HEVC_E_STATE, "entropy job %u: answer status %d, result %u", S.seq, r, S.eres->status);
	S.pic_eticks += S.eres->ticks_total;
	S.pic_bytes += (uint32_t)ej->size;
	return hevc_ejob_finish(S.eres, S.ejob, ej, err);
}

/* ---- the pixel hook: the picture on SPE 1 ----------------------------------------------------------------------- */
static uint64_t ea64(const void *p)
{
	return thp_ea(p);
}

static pend_t *pend_put(int poc)
{
	pend_t *e = NULL;

	for (int i = 0; i < PENDING; i++)
		if (S.pend[i].used && S.pend[i].poc == poc)
			e = &S.pend[i];                  /* (a picture of an earlier CVS never output: replaced) */
	for (int i = 0; i < PENDING && !e; i++)
		if (!S.pend[i].used)
			e = &S.pend[i];
	if (!e) {
		/* (full: the oldest goes) */
		e = &S.pend[0];
		for (int i = 1; i < PENDING; i++)
			if (S.pend[i].decode < e->decode)
				e = &S.pend[i];
	}
	memset(e, 0, sizeof(*e));
	e->used = 1;
	e->poc = poc;
	return e;
}

static int on_pixels(void *user, const hevc_pixel_job *pj, hevc_err *err)
{
	const hevc_sps *sps = pj->sps;
	const uint32_t carry = HEVC_PCARRY_BYTES(sps->pic_w, sps->pic_w_ctb);
	hevc_pjob_mem m;
	unsigned types = 0;
	pend_t *e;
	int r;

	(void)user;
	if (carry > S.carry_cap) {
		thp_free(S.carry);
		S.carry = thp_alloc(carry, 128);
		S.carry_cap = S.carry ? carry : 0;
		if (!S.carry)
			return hevc_fail(err, HEVC_E_MEMORY, "carry area of %u bytes", carry);
	}
	memset(&m, 0, sizeof(m));
	m.seq = ++S.pseq;
	m.pic_seq = pj->decode_index;
	m.rec_ea = thp_ea(pj->rec);
	m.slices = S.slices;
	m.inter = S.inter;
	m.slices_ea = thp_ea(S.slices);
	m.inter_ea = thp_ea(S.inter);
	m.scaling = S.scaling;
	m.scaling_ea = thp_ea(S.scaling);
	m.carry_ea = thp_ea(S.carry);
	m.result_ea = thp_ea(S.pres);
	m.ea = ea64;
	if ((r = hevc_pjob_prepare(S.pjob, pj, &m, err)) < 0)
		return r;
	memset(S.pres, 0, sizeof(*S.pres));
	thp_sync();
	if (thp_spe_send(SPE_P, thp_ea(S.pjob)) != 0)
		return hevc_fail(err, HEVC_E_STATE, "pixel job %u: the SPE's mailbox did not take it", S.pseq);
	r = wait_answer(SPE_P, S.pseq, "pixel", err);
	if (r < 0)
		return r;
	if ((uint32_t)r != S.pres->status)
		return hevc_fail(err, HEVC_E_STATE, "pixel job %u: answer status %d, result %u", S.pseq, r, S.pres->status);
	if ((r = hevc_pjob_finish(S.pres, S.pjob, err)))
		return r;
	/* the picture's line waits for its output */
	for (int i = 0; i < pj->nslices; i++)
		types |= pj->slices[i].type == HEVC_SLICE_I ? 4u : pj->slices[i].type == HEVC_SLICE_P ? 2u : 1u;
	e = pend_put(pj->poc);
	e->decode = pj->decode_index;
	{
		int n = 0;

		if (types & 4)
			e->types[n++] = 'I';
		if (types & 2)
			e->types[n++] = 'P';
		if (types & 1)
			e->types[n++] = 'B';
		e->types[n] = 0;
	}
	e->slices = pj->nslices;
	e->bytes = S.pic_bytes;
	e->rec = (uint32_t)pj->rec_size;
	e->eus = (double)S.pic_eticks / S.mhz;
	e->pus = (double)S.pres->ticks_total / S.mhz;
	if (S.pictures >= S.cap) {
		const uint32_t nc = S.cap ? S.cap * 2 : 1024;
		double *ne = realloc(S.eus, sizeof(double) * nc), *np = ne ? realloc(S.pus, sizeof(double) * nc) : NULL;
		uint8_t *ni = np ? realloc(S.intra, nc) : NULL;

		if (ne)
			S.eus = ne;
		if (np)
			S.pus = np;
		if (ni) {
			S.intra = ni;
			S.cap = nc;
		}
	}
	if (S.pictures < S.cap) {
		S.eus[S.pictures] = e->eus;
		S.pus[S.pictures] = e->pus;
		S.intra[S.pictures] = types == 4;
	}
	S.pictures++;
	S.pticks += S.pres->ticks_total;
	S.pwaits += (uint64_t)S.pres->ticks_wait_rec + S.pres->ticks_wait_ref + S.pres->ticks_wait_carry +
	            S.pres->ticks_wait_out;
	S.boxes += S.pres->boxes;
	S.elems += S.pres->list_elems;
	if (S.pres->stack_low && (!S.stack_low || S.pres->stack_low < S.stack_low))
		S.stack_low = S.pres->stack_low;
	S.w = sps->pic_w;
	S.h = sps->pic_h;
	return 0;
}

/* ---- the output: MD5 against the reference --------------------------------------------------------------------- */
static void on_output(void *user, const hevc_out_pic *p)
{
	stream_t *st = S.st;
	hevc_md5 m;
	uint8_t dig[16];
	char hex[33];
	const uint32_t i = S.outputs;
	pend_t *e = NULL;
	int have, eq;

	(void)user;
	hevc_md5_init(&m);
	for (int y = 0; y < p->h; y++)
		hevc_md5_update(&m, p->plane[0] + (size_t)y * p->stride[0], (size_t)p->w);
	for (int c = 1; c < 3; c++)
		for (int y = 0; y < (p->h + 1) / 2; y++)
			hevc_md5_update(&m, p->plane[c] + (size_t)y * p->stride[c], (size_t)(p->w + 1) / 2);
	hevc_md5_final(&m, dig);
	for (int k = 0; k < 16; k++)
		snprintf(hex + 2 * k, 3, "%02x", dig[k]);
	have = (int)i < st->n_ref;
	eq = have && !memcmp(hex, st->md5[i], 32);
	S.outputs++;
	S.equal += (uint32_t)eq;
	for (int k = 0; k < PENDING; k++)
		if (S.pend[k].used && S.pend[k].poc == p->poc)
			e = &S.pend[k];
	if (e) {
		log_line("PIC %s %u dec=%u poc=%d types=%s slices=%d bytes=%u rec=%u entropy_us=%.0f pixel_us=%.0f md5=%s",
		         st->name, i, (unsigned)e->decode, p->poc, e->types, e->slices, (unsigned)e->bytes, (unsigned)e->rec,
		         e->eus, e->pus, eq ? "ok" : have ? "BAD" : "NOREF");
		e->used = 0;
	} else
		log_line("PIC %s %u dec=? poc=%d md5=%s", st->name, i, p->poc, eq ? "ok" : have ? "BAD" : "NOREF");
	if (have && !eq)
		log_line("PIC %s %u md5 %s, the reference's %s", st->name, i, hex, st->md5[i]);
}

/* ---- statistics --------------------------------------------------------------------------------------------------- */
static int cmp_double(const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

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

/* ---- one stream ---------------------------------------------------------------------------------------------------- */
/* returns the stream's mismatches; *error set when it could not run to its end */
static uint32_t run_stream(stream_t *st, int *error)
{
	char path[300], why[260];
	hevc_dec_opts o;
	hevc_err err = { 0, { 0 } };
	hevc_dec *d = NULL;
	hevc_dec_stats ds;
	uint8_t *buf = NULL;
	size_t cap = READ_CHUNK, len = 0, pos = 0;
	uint32_t want, n_us;
	int eof = 0, ret = 0, limited = 0;
	s32 fd = -1;
	double emean = 0, ep99, emax = 0, pmean = 0, p50, p99, pmax = 0, imax = 0, mbps = 0;
	const double fps = (double)st->fps_num / st->fps_den;

	*error = 0;
	why[0] = 0;
	memset(&ds, 0, sizeof(ds));
	S.st = st;
	S.pictures = S.outputs = S.equal = 0;
	S.nal_bytes = S.pticks = S.pwaits = S.boxes = S.elems = 0;
	S.stack_low = 0;
	S.w = S.h = 0;
	memset(S.pend, 0, sizeof(S.pend));
	want = S.limit && S.limit < (uint32_t)st->n_ref ? S.limit : (uint32_t)st->n_ref;
	snprintf(path, sizeof(path), "%.159s/%.95s.hevc", S.dir, st->name);
	if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0) {
		snprintf(why, sizeof(why), "cannot open %.200s", path);
		*error = 1;
		goto out;
	}
	buf = malloc(cap);
	memset(&o, 0, sizeof(o));
	o.entropy_slice = on_slice;
	o.check_hash = S.hashsei;
	d = buf ? hevc_dec_open(&o, on_output, NULL, &err) : NULL;
	if (!d) {
		snprintf(why, sizeof(why), "no memory for the decoder");
		*error = 1;
		goto out;
	}
	hevc_dec_set_pixel(d, on_pixels, NULL);
	hevc_dec_set_rec_limit(d, REC_LIMIT);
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
	hevc_dec_get_stats(d, &ds);
out:
	if (d)
		hevc_dec_close(d);
	free(buf);
	if (fd >= 0)
		sysLv2FsClose(fd);
	n_us = S.pictures < S.cap ? S.pictures : S.cap;
	for (uint32_t i = 0; i < n_us; i++) {
		emean += S.eus[i];
		pmean += S.pus[i];
		if (S.eus[i] > emax)
			emax = S.eus[i];
		if (S.pus[i] > pmax)
			pmax = S.pus[i];
		if (S.intra[i] && S.pus[i] > imax)
			imax = S.pus[i];
	}
	emean = n_us ? emean / n_us : 0;
	pmean = n_us ? pmean / n_us : 0;
	ep99 = quantile(S.eus, n_us, 0.99);
	p50 = quantile(S.pus, n_us, 0.50);
	p99 = quantile(S.pus, n_us, 0.99);
	if (S.pictures)
		mbps = (double)S.nal_bytes * 8.0 * fps / S.pictures / 1e6;
	/* a whole stream: every reference picture decoded and output (the streams output every picture they decode); with
	   LIMIT: some pictures decoded, at most the limit, the output so far equal */
	if (!*error && (limited ? S.pictures == 0 || S.pictures > want : S.pictures != want))
		snprintf(why, sizeof(why), "%u pictures decoded, %u expected", S.pictures, want);
	else if (!*error && !limited && S.outputs != (uint32_t)st->n_ref)
		snprintf(why, sizeof(why), "%u pictures output, the reference has %d", S.outputs, st->n_ref);
	else if (!*error && (S.equal != S.outputs || S.outputs == 0))
		snprintf(why, sizeof(why), "%u of %u output pictures differ from the reference", S.outputs - S.equal,
		         S.outputs);
	else if (!*error && ds.hash_mismatch)
		snprintf(why, sizeof(why), "%u pictures differ from their picture hash SEI", ds.hash_mismatch);
	log_line("STAGE2 %s pictures=%u output=%u equal=%u want=%u mbps=%.2f entropy_ms_mean=%.3f entropy_p99=%.3f "
	         "entropy_max=%.3f pixel_ms_mean=%.3f p50=%.3f p99=%.3f max=%.3f imax=%.3f fps1spe=%.1f size=%dx%d fps=%d/%d "
	         "boxes=%.0f elems=%.0f wait_pct=%.2f stack_low=%x hash_checked=%u hash_mismatch=%u status=%s%s%s",
	         st->name, S.pictures, S.outputs, S.equal, want, mbps, emean / 1000, ep99 / 1000, emax / 1000, pmean / 1000,
	         p50 / 1000, p99 / 1000, pmax / 1000, imax / 1000, pmean > 0 ? 1e6 / pmean : 0.0, S.w, S.h, st->fps_num,
	         st->fps_den, S.pictures ? (double)S.boxes / S.pictures : 0.0, S.pictures ? (double)S.elems / S.pictures : 0.0,
	         S.pticks ? 100.0 * (double)S.pwaits / (double)S.pticks : 0.0, S.stack_low, ds.hash_checked,
	         ds.hash_mismatch, why[0] || *error ? "FAILED" : "OK", why[0] ? " " : "", why);
	{
		uint32_t mm = S.outputs - S.equal;

		if (!limited && S.pictures < want)
			mm += want - S.pictures;
		if (!limited && S.outputs < (uint32_t)st->n_ref)
			mm += (uint32_t)st->n_ref - S.outputs;
		if (*error && mm == 0)
			mm = 1;
		return mm;
	}
}

/* ---- the run ------------------------------------------------------------------------------------------------------ */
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

int stage2_run(const char *dir, const volatile int *cancel)
{
	static stream_t streams[MAX_STREAMS];
	sysFSDirent e;
	u64 nread = 0;
	s32 dfd;
	int n = 0, skipped = 0, pe, pp, outcome = RUN_OK, errors = 0, exit_e = 0, exit_p = 0;
	uint32_t pictures = 0, mismatches = 0, done = 0;
	char list[512];
	size_t ll = 0;

	memset(&S, 0, sizeof(S));
	S.cancel = cancel;
	snprintf(S.dir, sizeof(S.dir), "%s", dir);
	if (sysLv2FsOpenDir(dir, &dfd) != 0) {
		log_line("STAGE2 FAILED: no folder %s", dir);
		return RUN_INCOMPLETE;
	}
	while (sysLv2FsReadDir(dfd, &e, &nread) == 0 && nread > 0) {
		const size_t l = strlen(e.d_name);

		if (!strncmp(e.d_name, "LIMIT", 5) && e.d_name[5] >= '0' && e.d_name[5] <= '9' && !strchr(e.d_name, '.')) {
			S.limit = (uint32_t)strtoul(e.d_name + 5, NULL, 10);
			continue;
		}
		if (!strcmp(e.d_name, "HASHSEI")) {
			S.hashsei = 1;
			continue;
		}
		if (l > 5 && !strcmp(e.d_name + l - 5, ".hevc") && l - 5 < sizeof(streams[0].name)) {
			char vt[120], fm[120];

			snprintf(vt, sizeof(vt), "%.*s.vt.framemd5", (int)(l - 5), e.d_name);
			snprintf(fm, sizeof(fm), "%.*s.framemd5", (int)(l - 5), e.d_name);
			if (!exists(vt) && !exists(fm)) {
				log_line("STAGE2 %s: no %s - skipped", e.d_name, fm);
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
	qsort(streams, (size_t)n, sizeof(streams[0]), cmp_name);
	for (int i = 0; i < n && ll < sizeof(list) - 100; i++)
		ll += (size_t)snprintf(list + ll, sizeof(list) - ll, "%s%s", i ? " " : "", streams[i].name);
	list[ll] = 0;
	log_line("STAGE2 start: spu_entropy (%u bytes) on SPE %d, spu_pixel (%u bytes) on SPE %d; %d streams with a "
	         "reference (%s)%s; LIMIT %u%s%s", (unsigned)spu_entropy_bin_size, SPE_E, (unsigned)spu_pixel_bin_size, SPE_P,
	         n, n ? list : "none", skipped ? ", some skipped" : "", S.limit,
	         S.limit ? " pictures per stream" : " (none: whole streams)", S.hashsei ? "; HASHSEI" : "");
	if (n == 0) {
		log_line("STAGE2 DONE streams=0 pictures=0 mismatches=0 (no streams)");
		return RUN_INCOMPLETE;
	}
	/* the SPEs first, then the memory (lv2 takes the SPU thread groups' contexts from the same user memory) */
	if (thp_init() != 0 || (pe = thp_program_add(spu_entropy_bin, "spu_entropy")) < 0 ||
	    (pp = thp_program_add(spu_pixel_bin, "spu_pixel")) < 0 || thp_spe_start(SPE_E, pe, NULL) != 0 ||
	    thp_spe_start(SPE_P, pp, NULL) != 0) {
		log_line("STAGE2 FAILED: the SPEs did not start");
		thp_shutdown();
		return RUN_INCOMPLETE;
	}
	S.mhz = thp_tick_mhz();
	S.ejob = thp_alloc(sizeof(hevc_ejob), 128);
	S.eres = thp_alloc(sizeof(hevc_eres), 128);
	S.bnd = thp_alloc(HEVC_EJOB_BND_BYTES, 128);
	S.pjob = thp_alloc(sizeof(hevc_pjob), 128);
	S.pres = thp_alloc(sizeof(hevc_pres), 128);
	S.slices = thp_alloc(sizeof(hevc_pslice) * HEVC_MAX_SLICES, 128);
	S.inter = thp_alloc(sizeof(hevc_pinter) * HEVC_MAX_SLICES, 128);
	S.scaling = thp_alloc(sizeof(hevc_scaling), 128);
	if (!S.ejob || !S.eres || !S.bnd || !S.pjob || !S.pres || !S.slices || !S.inter || !S.scaling) {
		log_line("STAGE2 FAILED: no memory for the jobs");
		outcome = RUN_INCOMPLETE;
		goto end;
	}
	memset(S.bnd, 0, HEVC_EJOB_BND_BYTES);
	for (int i = 0; i < n && !*cancel && !S.hung; i++) {
		int error;

		if (ref_read(&streams[i]) != 0) {
			log_line("STAGE2 %s pictures=0 equal=0 status=FAILED its reference %s has no picture", streams[i].name,
			         streams[i].ref);
			errors++;
			stream_free(&streams[i]);
			continue;
		}
		mismatches += run_stream(&streams[i], &error);
		pictures += S.pictures;
		errors += error;
		done++;
		stream_free(&streams[i]);
	}
	log_line("STAGE2 DONE streams=%u pictures=%u mismatches=%u%s", done, pictures, mismatches,
	         *cancel ? " (cancelled)" : S.hung ? " (an SPE hung)" : errors ? " (streams with errors)" : "");
	if (*cancel)
		outcome = RUN_CANCELLED;
	else if (S.hung)
		outcome = RUN_INCOMPLETE;
	else if (mismatches || errors)
		outcome = RUN_CHECKS_FAILED;
end:
	{
		const int re = thp_spe_stop(SPE_E, THP_STOP_WAIT_US, &exit_e);
		const int rp = thp_spe_stop(SPE_P, THP_STOP_WAIT_US, &exit_p);

		log_line("STAGE2 SPE %d %s (%d jobs), SPE %d %s (%d jobs)", SPE_E,
		         re == 0 ? "ended" : re == 1 ? "terminated" : "could not be stopped", re == 0 ? exit_e : -1, SPE_P,
		         rp == 0 ? "ended" : rp == 1 ? "terminated" : "could not be stopped", rp == 0 ? exit_p : -1);
	}
	thp_shutdown();
	thp_free(S.ejob);
	thp_free(S.eres);
	thp_free(S.bnd);
	thp_free(S.pjob);
	thp_free(S.pres);
	thp_free(S.slices);
	thp_free(S.inter);
	thp_free(S.scaling);
	thp_free(S.carry);
	thp_free(S.data);
	free(S.eus);
	free(S.pus);
	free(S.intra);
	return outcome;
}
