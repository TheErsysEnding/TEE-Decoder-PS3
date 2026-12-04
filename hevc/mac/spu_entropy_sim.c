/* spu_entropy_sim - TEE HEVC: the SPU entropy program (hevc/ps3/spu_entropy, built for the Mac in
 * hevc/mac/spu_stub/spe_program.c with stand-in SPU headers) against the Mac model, picture by picture.
 *
 *   spu_entropy_sim [-n max_pictures] [-v] [-dump DIR -dump-at D[,D...]] stream.hevc
 *
 * Two decoders take the same NAL units, one after the other: the reference (hevc_dec, parse only: the Mac model's
 * entropy side with the picture maps, hevc_mv_colmv_build) and the SPU decoder (hevc_dec, parse only, with the entropy
 * hook): every slice segment becomes a hevc_ejob exactly as the PS3 app's stage-1 flow makes it (hevc_ejob_prepare;
 * the slice data copied into a 128-byte aligned buffer, the boundary state and the result block of the picture) and
 * runs through the SPU program's job code (spe_sim_job: DMA in and out by the stand-in MFC, which checks the MFC's
 * rules, completes a DMA only at its tag wait and refuses DMA outside the job's buffers); hevc_ejob_finish takes the
 * result. The slice segments of every other picture run as on fresh SPEs (HEVC_EJOB_COLD: the window state comes
 * back by DMA from the boundary state; "cold" counts those jobs). For every decoded picture (in decoding order) the
 * SPU decoder's records and TMVP motion (written by the SPU program CTB by CTB) must equal the reference's byte for
 * byte, and its bins those of the reference.
 * (leaf 1.5.2) Every job has the progress lines of hevc_ejob.h: its picture's line (cur_prog_ea), which must say all
 * CTB rows once the picture is done, and - for a picture with TMVP - a line of the collocated picture to poll (it is
 * complete here: one poll a job), so that both paths of the program run here, in the dumps and in the emulator.
 *
 * The last line: "SIMRESULT stream=<name> pictures=<n> equal=<n> first_bad=<decode# or -1> records=<bytes>
 * bins=<n> jobs=<n> ctu_rec_max=<bytes> dma_in=<bytes> dma_out=<bytes> dmas=<n> ls_static=<bytes> prog_polls=<n>
 * prog_puts=<n> status=<OK|ERROR> <text>"; exit 0
 * only when every picture is equal, both decoders end without error and decode the same number of pictures.
 *
 * -dump DIR -dump-at D,...: the pictures of decode numbers D (0 = the first decoded picture) also go to
 * DIR/<stream>_<D>.hejd for the SPU emulator (hevc/tools/emu/spuemu.c): every job of the picture with the main
 * memory it reads, as the SPU sees it (big-endian: the job, the collocated picture's TMVP motion; the slice data as
 * they are), the regions it may reach, and what the Mac model (the reference decoder) made of the picture - its
 * records, its TMVP motion (big-endian) and its bins. The jobs are dumped as the console runs them (HEVC_EJOB_COLD
 * cleared). Format (header fields little-endian): see dump_write. */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "spu_stub/spe_program.h"
#include "thp_plat.h"

static void *alloc128(size_t n)
{
	void *p = NULL;

	return posix_memalign(&p, 128, n ? n : 128) ? NULL : p;
}

/* ---- the reference's pictures, waiting for the SPU decoder's -------------------------------------------------- */
typedef struct {
	int have;
	uint32_t decode_index;
	int poc;
	uint8_t *rec;
	size_t rec_size, rec_cap;
	uint8_t *col;
	size_t col_bytes, col_cap;
	uint64_t bins;
	uint64_t bins_ctx, bins_bypass, bins_term;
} ref_pic;

static ref_pic refp;

static void on_ref_pic(void *user, const hevc_pic_info *pi)
{
	ref_pic *r = user;
	const size_t col = (size_t)pi->pic->col_w * (size_t)((pi->pic->h + 15) / 16) * sizeof(hevc_colmv);

	if (r->rec_cap < pi->rec_size) {
		free(r->rec);
		r->rec_cap = pi->rec_size + (pi->rec_size >> 2);
		r->rec = malloc(r->rec_cap);
	}
	if (r->col_cap < col) {
		free(r->col);
		r->col_cap = col;
		r->col = malloc(col);
	}
	if (!r->rec || !r->col) {
		fprintf(stderr, "spu_entropy_sim: out of memory\n");
		exit(1);
	}
	memcpy(r->rec, pi->rec, pi->rec_size);
	memcpy(r->col, pi->pic->col, col);
	r->rec_size = pi->rec_size;
	r->col_bytes = col;
	r->decode_index = pi->decode_index;
	r->poc = pi->poc;
	r->bins = pi->bins_ctx + pi->bins_bypass + pi->bins_term;
	r->bins_ctx = pi->bins_ctx;
	r->bins_bypass = pi->bins_bypass;
	r->bins_term = pi->bins_term;
	r->have = 1;
}

/* ---- the job dumps for the SPU emulator (-dump) ------------------------------------------------------------------
   DIR/<stream>_<D>.hejd, header fields little-endian (the emulator runs on the Mac), main memory big-endian:
     "HEJD", u32 version 1, u32 n_jobs, u32 n_regions
     n_regions x { u64 ea, u64 size, u32 kind (HEJD_*), u32 0 }                the main memory the jobs may reach
     n_jobs x { u64 job_ea, u32 n_blocks, u32 0,                                a job and what to load before it:
                n_blocks x { u64 ea, u32 size, u32 kind, bytes[size] } }
     expected: u32 decode_index, i32 poc, u32 slice_types, u32 nslices, u32 pic_w, pic_h, log2_ctb, pic_size_ctb,
               u64 bins_ctx, bins_bypass, bins_term, u64 rec_ea, u32 rec_bytes, bytes[rec_bytes],
               u64 col_ea, u32 col_bytes, bytes[col_bytes] (big-endian hevc_colmv), char stream[64] */
enum { HEJD_JOB = 1, HEJD_RESULT = 2, HEJD_BND = 3, HEJD_DATA = 4, HEJD_REC = 5, HEJD_CUR_COL = 6, HEJD_COL_IN = 7,
       HEJD_PROG_IN = 8, HEJD_PROG_OUT = 9 };   /* (leaf 1.5.2: the collocated picture's progress line, its own) */

typedef struct {
	uint8_t *buf;
	size_t size, cap;
} dbuf;

static void db_put(dbuf *b, const void *p, size_t n)
{
	if (b->size + n > b->cap) {
		b->cap = (b->size + n) * 2 + 4096;
		b->buf = realloc(b->buf, b->cap);
		if (!b->buf) {
			fprintf(stderr, "spu_entropy_sim: out of memory (dump)\n");
			exit(1);
		}
	}
	memcpy(b->buf + b->size, p, n);
	b->size += n;
}

static void db_u32(dbuf *b, uint32_t v)
{
	db_put(b, &v, 4);                        /* (the Mac: little-endian) */
}

static void db_u64(dbuf *b, uint64_t v)
{
	db_put(b, &v, 8);
}

/* host (little-endian) values at p into the SPU's byte order */
static void sw16(uint8_t *p)
{
	const uint8_t t = p[0];

	p[0] = p[1];
	p[1] = t;
}

static void sw32(uint8_t *p)
{
	uint8_t t = p[0];

	p[0] = p[3];
	p[3] = t;
	t = p[1];
	p[1] = p[2];
	p[2] = t;
}

static void sw64(uint8_t *p)
{
	for (int i = 0; i < 4; i++) {
		const uint8_t t = p[i];

		p[i] = p[7 - i];
		p[7 - i] = t;
	}
}

#define SW16(b, base, type, f) sw16((b) + (base) + offsetof(type, f))
#define SW32(b, base, type, f) sw32((b) + (base) + offsetof(type, f))
#define SW64(b, base, type, f) sw64((b) + (base) + offsetof(type, f))

/* a hevc_ejob as the SPU reads it */
static void job_be(uint8_t *b, const hevc_ejob *j)
{
	const size_t p = offsetof(hevc_ejob, prm), s = offsetof(hevc_ejob, se);

	memcpy(b, j, sizeof(*j));
	SW32(b, 0, hevc_ejob, magic);
	SW32(b, 0, hevc_ejob, version);
	SW32(b, 0, hevc_ejob, seq);
	SW32(b, 0, hevc_ejob, flags);
	SW32(b, 0, hevc_ejob, slice_idx);
	SW32(b, 0, hevc_ejob, n_entry);
	SW32(b, 0, hevc_ejob, pic_seq);
	SW32(b, 0, hevc_ejob, pad0);
	SW64(b, 0, hevc_ejob, data_ea);
	SW32(b, 0, hevc_ejob, data_size);
	SW32(b, 0, hevc_ejob, data_dma);
	SW64(b, 0, hevc_ejob, rec_ea);
	SW32(b, 0, hevc_ejob, rec_pos);
	SW32(b, 0, hevc_ejob, rec_cap);
	SW64(b, 0, hevc_ejob, col_ea);
	SW64(b, 0, hevc_ejob, cur_col_ea);
	SW32(b, 0, hevc_ejob, col_w);
	SW32(b, 0, hevc_ejob, col_h);
	SW64(b, 0, hevc_ejob, bnd_ea);
	SW64(b, 0, hevc_ejob, result_ea);
	SW64(b, 0, hevc_ejob, col_prog_ea);
	SW64(b, 0, hevc_ejob, cur_prog_ea);
	SW32(b, 0, hevc_ejob, prog_limit);
	SW32(b, 0, hevc_ejob, pad1);
	SW16(b, p, hevc_eprm, pic_w);
	SW16(b, p, hevc_eprm, pic_h);
	SW16(b, p, hevc_eprm, pic_w_ctb);
	SW16(b, p, hevc_eprm, pic_h_ctb);
	SW32(b, p, hevc_eprm, pic_size_ctb);
	SW16(b, p, hevc_eprm, num_entry_points);
	SW32(b, p, hevc_eprm, segment_addr);
	SW32(b, p, hevc_eprm, cur_poc);
	SW32(b, p, hevc_eprm, col_poc);
	for (int i = 0; i < 2 * HEVC_MAX_REFS; i++) {
		sw32(b + s + offsetof(hevc_slice_ent, ref_poc) + 4 * i);
		sw16(b + s + offsetof(hevc_slice_ent, luma_w) + 2 * i);
		sw16(b + s + offsetof(hevc_slice_ent, luma_o) + 2 * i);
	}
	for (int i = 0; i < 4 * HEVC_MAX_REFS; i++) {
		sw16(b + s + offsetof(hevc_slice_ent, chroma_w) + 2 * i);
		sw16(b + s + offsetof(hevc_slice_ent, chroma_o) + 2 * i);
	}
	SW32(b, s, hevc_slice_ent, slice_addr_rs);
	SW32(b, s, hevc_slice_ent, segment_addr);
	SW32(b, s, hevc_slice_ent, num_ctb);
	for (int i = 0; i < HEVC_MAX_ENTRY; i++)
		sw32(b + offsetof(hevc_ejob, entry) + 4 * i);
}

/* n hevc_colmv as the SPU reads them */
static void colmv_be(uint8_t *b, const hevc_colmv *c, size_t n)
{
	memcpy(b, c, n * sizeof(*c));
	for (size_t i = 0; i < n; i++)
		for (int k = 0; k < 6; k++)
			sw16(b + i * sizeof(*c) + 2 * k);   /* mv[2][2], poc_diff[2]: the six halfwords in front */
}

_Static_assert(offsetof(hevc_colmv, mv) == 0 && offsetof(hevc_colmv, poc_diff) == 8 &&
               offsetof(hevc_colmv, flags) == 12, "hevc_colmv: six halfwords, then the flags");

typedef struct {
	const char *dir, *stream;
	long at[256];
	int n_at;
	long cur;                                /* the picture being dumped (-1: none) */
	dbuf regions, jobs;
	uint32_t n_regions, n_jobs;
	uint64_t last_rec_ea, last_col_ea;
	uint32_t pic_w, pic_h, log2_ctb, pic_size_ctb;
	uint32_t written;
} dump_ctx;

static dump_ctx dmp = { .cur = -1 };

static int dump_wanted(long pic)
{
	for (int i = 0; i < dmp.n_at; i++)
		if (dmp.at[i] == pic)
			return 1;
	return 0;
}

static void dump_region(const void *p, size_t size, uint32_t kind)
{
	const uint64_t ea = (uint64_t)(uintptr_t)p;

	if (!p || !size)
		return;
	for (size_t o = 0; o < dmp.regions.size; o += 24)
		if (!memcmp(dmp.regions.buf + o, &ea, 8)) {
			/* the same buffer for several jobs (the slice data copy): its largest use */
			uint64_t had;

			memcpy(&had, dmp.regions.buf + o + 8, 8);
			if (size > had) {
				const uint64_t sz = size;

				memcpy(dmp.regions.buf + o + 8, &sz, 8);
			}
			return;
		}
	db_u64(&dmp.regions, ea);
	db_u64(&dmp.regions, size);
	db_u32(&dmp.regions, kind);
	db_u32(&dmp.regions, 0);
	dmp.n_regions++;
}

static void dump_block(dbuf *b, const void *ea, const void *bytes, uint32_t size, uint32_t kind)
{
	db_u64(b, (uint64_t)(uintptr_t)ea);
	db_u32(b, size);
	db_u32(b, kind);
	db_put(b, bytes, size);
}

/* a job of the picture being dumped, before it runs */
static void dump_job(const hevc_ejob *job, const hevc_eres *res, const uint8_t *bnd, const uint8_t *data, uint32_t dma,
                     const hevc_entropy_job *ej, size_t col)
{
	uint8_t *jb = malloc(sizeof(*job));
	dbuf blocks = { 0, 0, 0 };
	uint32_t nb = 0;

	if (!jb) {
		fprintf(stderr, "spu_entropy_sim: out of memory (dump)\n");
		exit(1);
	}
	job_be(jb, job);
	{
		/* as the console runs it: no forgetting of the window between jobs */
		uint32_t f;

		memcpy(&f, jb + offsetof(hevc_ejob, flags), 4);
		sw32((uint8_t *)&f);
		f &= ~HEVC_EJOB_COLD;
		sw32((uint8_t *)&f);
		memcpy(jb + offsetof(hevc_ejob, flags), &f, 4);
	}
	dump_region(job, sizeof(*job), HEJD_JOB);
	dump_region(res, sizeof(*res), HEJD_RESULT);
	dump_region(bnd, HEVC_EJOB_BND_BYTES, HEJD_BND);
	dump_region(data, dma, HEJD_DATA);
	dump_region(ej->rec->buf, ej->rec->cap, HEJD_REC);
	dump_region(ej->cur->col, col, HEJD_CUR_COL);
	dump_block(&blocks, job, jb, (uint32_t)sizeof(*job), HEJD_JOB);
	nb++;
	dump_block(&blocks, data, data, dma, HEJD_DATA);
	nb++;
	if (ej->col_pic && job->prm.tmvp) {
		uint8_t *cb = malloc(col);

		if (!cb) {
			fprintf(stderr, "spu_entropy_sim: out of memory (dump)\n");
			exit(1);
		}
		colmv_be(cb, ej->col_pic->col, col / sizeof(hevc_colmv));
		dump_region(ej->col_pic->col, col, HEJD_COL_IN);
		dump_block(&blocks, ej->col_pic->col, cb, (uint32_t)col, HEJD_COL_IN);
		nb++;
		free(cb);
	}
	if (job->col_prog_ea) {
		/* (leaf 1.5.2) the collocated picture's line as the SPU reads it (big-endian words) */
		uint8_t lb[sizeof(hevc_eprog)];
		const void *line = (const void *)(uintptr_t)job->col_prog_ea;

		memcpy(lb, line, sizeof(lb));
		for (size_t i = 0; i < sizeof(lb); i += 4)
			sw32(lb + i);
		dump_region(line, sizeof(hevc_eprog), HEJD_PROG_IN);
		dump_block(&blocks, line, lb, (uint32_t)sizeof(lb), HEJD_PROG_IN);
		nb++;
	}
	if (job->cur_prog_ea)
		dump_region((const void *)(uintptr_t)job->cur_prog_ea, sizeof(hevc_eprog), HEJD_PROG_OUT);
	db_u64(&dmp.jobs, (uint64_t)(uintptr_t)job);
	db_u32(&dmp.jobs, nb);
	db_u32(&dmp.jobs, 0);
	db_put(&dmp.jobs, blocks.buf, blocks.size);
	dmp.n_jobs++;
	dmp.last_rec_ea = (uint64_t)(uintptr_t)ej->rec->buf;
	dmp.last_col_ea = (uint64_t)(uintptr_t)ej->cur->col;
	dmp.pic_w = job->prm.pic_w;
	dmp.pic_h = job->prm.pic_h;
	dmp.log2_ctb = job->prm.log2_ctb;
	dmp.pic_size_ctb = job->prm.pic_size_ctb;
	free(blocks.buf);
	free(jb);
}

/* the picture is complete: the reference's records, TMVP motion and bins with the jobs into the file */
static int dump_write(const hevc_pic_info *pi, const ref_pic *r)
{
	char path[1024];
	FILE *f;
	dbuf e = { 0, 0, 0 };
	uint8_t *cb = malloc(r->col_bytes ? r->col_bytes : 16);
	char name[64];
	int ok;

	if (!cb)
		return -1;
	db_u32(&e, pi->decode_index);
	db_u32(&e, (uint32_t)pi->poc);
	db_u32(&e, pi->slice_types);
	db_u32(&e, (uint32_t)pi->nslices);
	db_u32(&e, dmp.pic_w);
	db_u32(&e, dmp.pic_h);
	db_u32(&e, dmp.log2_ctb);
	db_u32(&e, dmp.pic_size_ctb);
	db_u64(&e, r->bins_ctx);
	db_u64(&e, r->bins_bypass);
	db_u64(&e, r->bins_term);
	db_u64(&e, dmp.last_rec_ea);
	db_u32(&e, (uint32_t)r->rec_size);
	db_put(&e, r->rec, r->rec_size);
	colmv_be(cb, (const hevc_colmv *)(const void *)r->col, r->col_bytes / sizeof(hevc_colmv));
	db_u64(&e, dmp.last_col_ea);
	db_u32(&e, (uint32_t)r->col_bytes);
	db_put(&e, cb, r->col_bytes);
	memset(name, 0, sizeof(name));
	snprintf(name, sizeof(name), "%s", dmp.stream);
	db_put(&e, name, sizeof(name));
	snprintf(path, sizeof(path), "%s/%s_%u.hejd", dmp.dir, dmp.stream, pi->decode_index);
	f = fopen(path, "wb");
	if (!f) {
		free(cb);
		free(e.buf);
		return -1;
	}
	fwrite("HEJD", 1, 4, f);
	{
		const uint32_t h[3] = { 1, dmp.n_jobs, dmp.n_regions };

		fwrite(h, 4, 3, f);
	}
	fwrite(dmp.regions.buf, 1, dmp.regions.size, f);
	fwrite(dmp.jobs.buf, 1, dmp.jobs.size, f);
	fwrite(e.buf, 1, e.size, f);
	ok = !ferror(f);
	ok &= fclose(f) == 0;
	free(cb);
	free(e.buf);
	dmp.regions.size = dmp.jobs.size = 0;
	dmp.n_regions = dmp.n_jobs = 0;
	dmp.cur = -1;
	dmp.written++;
	fprintf(stderr, "spu_entropy_sim: dumped picture %u (POC %d, %d slice segments) to %s\n", pi->decode_index, pi->poc,
	        pi->nslices, path);
	return ok ? 0 : -1;
}

/* ---- the SPU decoder's entropy hook ------------------------------------------------------------------------- */
typedef struct {
	hevc_ejob *job;
	hevc_eres *res;
	uint8_t *bnd;                            /* the picture's boundary state */
	uint8_t *data;                           /* the slice data copy */
	size_t data_cap;
	uint32_t seq, pic_seq, jobs, cold;
	uint64_t pic_bins, pic_ticks;            /* of the picture's jobs so far */
	uint32_t ctu_rec_max;
	int verbose;
	/* (leaf 1.5.2) the progress lines: the picture's own (its rows after the picture), the collocated picture's
	   (complete: rows = its CTB rows) */
	hevc_eprog *line_cur, *line_col;
	uint32_t pic_h_ctb, prog_polls, prog_puts, line_bad;
} spe_ctx;

static int spe_entropy(void *user, const hevc_entropy_job *ej, hevc_err *err)
{
	spe_ctx *x = user;
	const size_t dma = (ej->size + 15) & ~(size_t)15;
	const size_t col = (size_t)ej->cur->col_w * (size_t)((ej->sps->pic_h + 15) / 16) * sizeof(hevc_colmv);
	hevc_ejob_mem m;
	uint32_t word, d1;
	int r;

	if (dma > x->data_cap) {
		free(x->data);
		x->data_cap = dma + (dma >> 2) + 4096;
		x->data = alloc128(x->data_cap);
		if (!x->data)
			return hevc_fail(err, HEVC_E_MEMORY, "slice data copy");
	}
	memcpy(x->data, ej->data, ej->size);
	memset(x->data + ej->size, 0, dma - ej->size);
	if (ej->slice_idx == 0) {
		x->pic_seq++;
		x->pic_bins = x->pic_ticks = 0;
		memset(x->line_cur, 0, sizeof(*x->line_cur));   /* (rows 0 before the picture's first job, as the PPU sets it) */
	}
	memset(&m, 0, sizeof(m));
	m.seq = ++x->seq;
	m.pic_seq = x->pic_seq;
	m.data_ea = (uint64_t)(uintptr_t)x->data;
	m.data_dma = (uint32_t)dma;
	m.rec_ea = (uint64_t)(uintptr_t)ej->rec->buf;
	m.col_ea = ej->col_pic ? (uint64_t)(uintptr_t)ej->col_pic->col : 0;
	m.cur_col_ea = (uint64_t)(uintptr_t)ej->cur->col;
	m.bnd_ea = (uint64_t)(uintptr_t)x->bnd;
	m.result_ea = (uint64_t)(uintptr_t)x->res;
	/* every other picture's slice segments as on fresh SPEs: the boundary state through main memory */
	m.flags = x->pic_seq & 1 ? HEVC_EJOB_COLD : 0;
	x->cold += ej->slice_idx > 0 && (x->pic_seq & 1);
	if ((r = hevc_ejob_prepare(x->job, ej, &m, err)) < 0)
		return r;
	/* (leaf 1.5.2) the progress lines: this picture's, and a complete one of the collocated picture to poll */
	x->pic_h_ctb = x->job->prm.pic_h_ctb;
	x->job->cur_prog_ea = (uint64_t)(uintptr_t)x->line_cur;
	if (ej->col_pic && x->job->prm.tmvp) {
		memset(x->line_col, 0, sizeof(*x->line_col));
		x->line_col->rows = x->job->prm.pic_h_ctb;
		x->job->col_prog_ea = (uint64_t)(uintptr_t)x->line_col;
	}
	/* what the program may reach */
	stub_region_clear();
	stub_region_add(x->job, sizeof(*x->job));
	stub_region_add(x->res, sizeof(*x->res));
	stub_region_add(x->bnd, HEVC_EJOB_BND_BYTES);
	stub_region_add(x->data, dma);
	stub_region_add(ej->rec->buf, ej->rec->cap);
	stub_region_add(ej->cur->col, col);
	stub_region_add(x->line_cur, sizeof(*x->line_cur));
	if (ej->col_pic && x->job->prm.tmvp) {
		stub_region_add(ej->col_pic->col, col);
		stub_region_add(x->line_col, sizeof(*x->line_col));
	}
	memset(x->res, 0, sizeof(*x->res));
	if (dmp.dir && dump_wanted((long)x->pic_seq - 1)) {
		dmp.cur = (long)x->pic_seq - 1;
		dump_job(x->job, x->res, x->bnd, x->data, (uint32_t)dma, ej, col);
	}
	word = spe_sim_job((uint64_t)(uintptr_t)x->job, &d1);
	x->jobs++;
	if (THP_ANSWER_SEQ(word) != (x->job->seq & 0xFFFF) || THP_ANSWER_STATUS(word) != x->res->status ||
	    d1 != x->res->ticks_total)
		return hevc_fail(err, HEVC_E_STATE, "job %u: answer %06x / %u does not match the result (status %u)",
		                 x->job->seq, word, d1, x->res->status);
	x->pic_bins += (uint64_t)x->res->bins_ctx + x->res->bins_bypass + x->res->bins_term;
	x->pic_ticks += x->res->ticks_total;
	x->prog_polls += x->res->prog_polls;
	x->prog_puts += x->res->prog_puts;
	if (x->res->ctu_rec_max > x->ctu_rec_max)
		x->ctu_rec_max = x->res->ctu_rec_max;
	if (x->verbose)
		fprintf(stderr, "JOB %u pic %u slice %u ctb %u+%u status %u rec %u bins %u\n", x->job->seq, x->pic_seq,
		        x->job->slice_idx, x->job->prm.segment_addr, x->res->num_ctb, x->res->status, x->res->rec_bytes,
		        x->res->bins_ctx + x->res->bins_bypass + x->res->bins_term);
	return hevc_ejob_finish(x->res, x->job, ej, err);
}

/* ---- the comparison --------------------------------------------------------------------------------------- */
typedef struct {
	spe_ctx *x;
	uint32_t pictures, equal;
	long first_bad;
	uint64_t rec_bytes, bins;
	char why[300];
} cmp_ctx;

/* the CTU record that holds byte off of a picture's records (for the message) */
static long ctu_at(const uint8_t *rec, size_t size, size_t off)
{
	(void)size;
	for (size_t p = off + 1; p-- > 0;)
		if (rec[p] == HEVC_REC_CTU && p + 3 < size)
			return (long)(rec[p + 2] << 8 | rec[p + 3]);
	return -1;
}

static void on_spe_pic(void *user, const hevc_pic_info *pi)
{
	cmp_ctx *c = user;
	const ref_pic *r = &refp;
	const size_t col = (size_t)pi->pic->col_w * (size_t)((pi->pic->h + 15) / 16) * sizeof(hevc_colmv);
	int ok = 1;

	c->pictures++;
	c->rec_bytes += pi->rec_size;
	c->bins += c->x->pic_bins;
	if (!r->have || r->decode_index != pi->decode_index) {
		ok = 0;
		snprintf(c->why, sizeof(c->why), "picture %u: the reference has no picture there", pi->decode_index);
	} else if (r->rec_size != pi->rec_size || memcmp(r->rec, pi->rec, pi->rec_size)) {
		size_t k = 0;

		while (k < r->rec_size && k < pi->rec_size && r->rec[k] == pi->rec[k])
			k++;
		ok = 0;
		snprintf(c->why, sizeof(c->why), "picture %u (POC %d): records differ at byte %zu of %zu / %zu (CTU %ld)",
		         pi->decode_index, pi->poc, k, pi->rec_size, r->rec_size, ctu_at(r->rec, r->rec_size, k));
	} else if (r->col_bytes != col || memcmp(r->col, pi->pic->col, col)) {
		size_t k = 0;

		while (k < col && r->col[k] == ((const uint8_t *)pi->pic->col)[k])
			k++;
		ok = 0;
		snprintf(c->why, sizeof(c->why), "picture %u (POC %d): TMVP motion differs in 16x16 block %zu", pi->decode_index,
		         pi->poc, k / sizeof(hevc_colmv));
	} else if (r->bins != c->x->pic_bins) {
		ok = 0;
		snprintf(c->why, sizeof(c->why), "picture %u (POC %d): %llu bins, the reference %llu", pi->decode_index, pi->poc,
		         (unsigned long long)c->x->pic_bins, (unsigned long long)r->bins);
	} else if (c->x->line_cur->rows != c->x->pic_h_ctb || c->x->line_cur->seq != c->x->seq) {
		/* (leaf 1.5.2) the picture's progress line: every CTB row, written by its last job */
		ok = 0;
		c->x->line_bad++;
		snprintf(c->why, sizeof(c->why), "picture %u (POC %d): its progress line says %u of %u CTB rows (job %u, the "
		         "last %u)", pi->decode_index, pi->poc, c->x->line_cur->rows, c->x->pic_h_ctb, c->x->line_cur->seq,
		         c->x->seq);
	}
	if (dmp.dir && dmp.cur >= 0 && ok) {
		if (dmp.cur != (long)c->pictures - 1 || dmp.cur != (long)pi->decode_index) {
			ok = 0;
			snprintf(c->why, sizeof(c->why), "picture %u (POC %d): its jobs were dumped as picture %ld",
			         pi->decode_index, pi->poc, dmp.cur);
		} else if (dump_write(pi, r) < 0) {
			ok = 0;
			snprintf(c->why, sizeof(c->why), "picture %u: the dump could not be written", pi->decode_index);
		}
	}
	refp.have = 0;
	if (ok)
		c->equal++;
	else if (c->first_bad < 0)
		c->first_bad = (long)pi->decode_index;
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

int main(int argc, char **argv)
{
	const char *path = NULL, *name;
	long max_pictures = -1;
	int verbose = 0, ret = 0, ret_ref = 0, ret_spe = 0, eof = 0;
	hevc_dec_opts oref, ospe;
	hevc_err err = { 0, { 0 } };
	hevc_dec *dref, *dspe;
	spe_ctx x;
	cmp_ctx c;
	FILE *in;
	uint8_t *buf;
	size_t cap = (size_t)1 << 23, len = 0, pos = 0;
	uint64_t dma_in, dma_out, dmas;
	char text[400];

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-n") && i + 1 < argc)
			max_pictures = atol(argv[++i]);
		else if (!strcmp(argv[i], "-v"))
			verbose = 1;
		else if (!strcmp(argv[i], "-dump") && i + 1 < argc)
			dmp.dir = argv[++i];
		else if (!strcmp(argv[i], "-dump-at") && i + 1 < argc) {
			for (char *t = strtok(argv[++i], ","); t && dmp.n_at < 256; t = strtok(NULL, ","))
				dmp.at[dmp.n_at++] = atol(t);
		}
		else if (argv[i][0] == '-' || path) {
			fprintf(stderr, "usage: spu_entropy_sim [-n max_pictures] [-v] [-dump DIR -dump-at D[,D...]] stream.hevc\n");
			return 2;
		} else
			path = argv[i];
	}
	if (!path) {
		fprintf(stderr, "usage: spu_entropy_sim [-n max_pictures] [-v] [-dump DIR -dump-at D[,D...]] stream.hevc\n");
		return 2;
	}
	name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	{
		static char sn[64];
		const char *dot = strrchr(name, '.');
		const size_t n = dot ? (size_t)(dot - name) : strlen(name);

		snprintf(sn, sizeof(sn), "%.*s", (int)(n < 63 ? n : 63), name);
		dmp.stream = sn;
	}
	in = fopen(path, "rb");
	if (!in) {
		fprintf(stderr, "spu_entropy_sim: cannot open %s: %s\n", path, strerror(errno));
		return 1;
	}
	memset(&x, 0, sizeof(x));
	memset(&c, 0, sizeof(c));
	x.job = alloc128(sizeof(hevc_ejob));
	x.res = alloc128(sizeof(hevc_eres));
	x.bnd = alloc128(HEVC_EJOB_BND_BYTES);
	x.line_cur = alloc128(sizeof(hevc_eprog));
	x.line_col = alloc128(sizeof(hevc_eprog));
	x.verbose = verbose;
	c.x = &x;
	c.first_bad = -1;
	buf = malloc(cap);
	memset(&oref, 0, sizeof(oref));
	oref.parse_only = 1;
	ospe = oref;
	ospe.entropy_slice = spe_entropy;
	ospe.entropy_user = &x;
	dref = hevc_dec_open(&oref, NULL, NULL, &err);
	dspe = hevc_dec_open(&ospe, NULL, NULL, &err);
	if (!x.job || !x.res || !x.bnd || !x.line_cur || !x.line_col || !buf || !dref || !dspe) {
		fprintf(stderr, "spu_entropy_sim: out of memory\n");
		return 1;
	}
	memset(x.bnd, 0x5A, HEVC_EJOB_BND_BYTES);    /* (garbage: the program must not depend on it before storing) */
	hevc_dec_set_pic_done(dref, on_ref_pic, &refp);
	hevc_dec_set_pic_done(dspe, on_spe_pic, &c);

	/* Annex B, as hevcdec reads it */
	for (;;) {
		size_t s, e, next;

		if (max_pictures >= 0 && c.pictures >= (uint32_t)max_pictures)
			break;
		if (hevc_annexb_next(buf + pos, len - pos, eof, &s, &e, &next)) {
			ret_ref = hevc_dec_nal(dref, buf + pos + s, e - s);
			if (!ret_ref)
				ret_spe = hevc_dec_nal(dspe, buf + pos + s, e - s);
			pos += next;
			if (ret_ref || ret_spe)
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
			uint8_t *nb = realloc(buf, cap * 2);

			if (!nb) {
				fprintf(stderr, "spu_entropy_sim: out of memory\n");
				return 1;
			}
			buf = nb;
			cap *= 2;
		}
		{
			const size_t got = fread(buf + len, 1, cap - len, in);

			len += got;
			if (got == 0)
				eof = 1;
		}
	}
	if (!ret_ref && !ret_spe && (max_pictures < 0 || c.pictures < (uint32_t)max_pictures)) {
		ret_ref = hevc_dec_flush(dref);
		if (!ret_ref)
			ret_spe = hevc_dec_flush(dspe);
	}
	{
		hevc_dec_stats sr, ss;

		hevc_dec_get_stats(dref, &sr);
		hevc_dec_get_stats(dspe, &ss);
		spe_sim_dma_stats(&dma_in, &dma_out, &dmas);
		if (ret_ref)
			snprintf(text, sizeof(text), "reference: %s %s", code_name(ret_ref), hevc_dec_error(dref)->msg);
		else if (ret_spe)
			snprintf(text, sizeof(text), "SPU decoder: %s %s", code_name(ret_spe), hevc_dec_error(dspe)->msg);
		else if (c.first_bad >= 0)
			snprintf(text, sizeof(text), "%s", c.why);
		else if (sr.pictures_decoded != ss.pictures_decoded || c.pictures != ss.pictures_decoded)
			snprintf(text, sizeof(text), "%u pictures decoded, the reference %u, compared %u", ss.pictures_decoded,
			         sr.pictures_decoded, c.pictures);
		else
			snprintf(text, sizeof(text), "equal");
		ret = ret_ref || ret_spe || c.first_bad >= 0 || sr.pictures_decoded != ss.pictures_decoded ||
		      c.pictures != ss.pictures_decoded || c.equal != c.pictures;
	}
	printf("SIMRESULT stream=%s pictures=%u equal=%u first_bad=%ld records=%llu bins=%llu jobs=%u cold=%u ctu_rec_max=%u "
	       "dma_in=%llu dma_out=%llu dmas=%llu ls_static=%zu prog_polls=%u prog_puts=%u status=%s %s\n", name, c.pictures,
	       c.equal, c.first_bad,
	       (unsigned long long)c.rec_bytes, (unsigned long long)c.bins, x.jobs, x.cold, x.ctu_rec_max,
	       (unsigned long long)dma_in, (unsigned long long)dma_out, (unsigned long long)dmas, spe_sim_ls_bytes(),
	       x.prog_polls, x.prog_puts, ret ? "ERROR" : "OK", text);
	hevc_dec_close(dref);
	hevc_dec_close(dspe);
	fclose(in);
	free(buf);
	return ret ? 1 : 0;
}
