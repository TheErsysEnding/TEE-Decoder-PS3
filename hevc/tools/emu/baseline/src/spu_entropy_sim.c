/* spu_entropy_sim - TEE HEVC: the SPU entropy program (hevc/ps3/spu_entropy, built for the Mac in
 * hevc/mac/spu_stub/spe_program.c with stand-in SPU headers) against the Mac model, picture by picture.
 *
 *   spu_entropy_sim [-n max_pictures] [-v] stream.hevc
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
 *
 * The last line: "SIMRESULT stream=<name> pictures=<n> equal=<n> first_bad=<decode# or -1> records=<bytes>
 * bins=<n> jobs=<n> ctu_rec_max=<bytes> dma_in=<bytes> dma_out=<bytes> dmas=<n> status=<OK|ERROR> <text>"; exit 0
 * only when every picture is equal, both decoders end without error and decode the same number of pictures. */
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
	r->have = 1;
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
	/* what the program may reach */
	stub_region_clear();
	stub_region_add(x->job, sizeof(*x->job));
	stub_region_add(x->res, sizeof(*x->res));
	stub_region_add(x->bnd, HEVC_EJOB_BND_BYTES);
	stub_region_add(x->data, dma);
	stub_region_add(ej->rec->buf, ej->rec->cap);
	stub_region_add(ej->cur->col, col);
	if (ej->col_pic && x->job->prm.tmvp)
		stub_region_add(ej->col_pic->col, col);
	memset(x->res, 0, sizeof(*x->res));
	word = spe_sim_job((uint64_t)(uintptr_t)x->job, &d1);
	x->jobs++;
	if (THP_ANSWER_SEQ(word) != (x->job->seq & 0xFFFF) || THP_ANSWER_STATUS(word) != x->res->status ||
	    d1 != x->res->ticks_total)
		return hevc_fail(err, HEVC_E_STATE, "job %u: answer %06x / %u does not match the result (status %u)",
		                 x->job->seq, word, d1, x->res->status);
	x->pic_bins += (uint64_t)x->res->bins_ctx + x->res->bins_bypass + x->res->bins_term;
	x->pic_ticks += x->res->ticks_total;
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
		else if (argv[i][0] == '-' || path) {
			fprintf(stderr, "usage: spu_entropy_sim [-n max_pictures] [-v] stream.hevc\n");
			return 2;
		} else
			path = argv[i];
	}
	if (!path) {
		fprintf(stderr, "usage: spu_entropy_sim [-n max_pictures] [-v] stream.hevc\n");
		return 2;
	}
	name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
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
	if (!x.job || !x.res || !x.bnd || !buf || !dref || !dspe) {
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
	       "dma_in=%llu dma_out=%llu dmas=%llu ls_static=%zu status=%s %s\n", name, c.pictures, c.equal, c.first_bad,
	       (unsigned long long)c.rec_bytes, (unsigned long long)c.bins, x.jobs, x.cold, x.ctu_rec_max,
	       (unsigned long long)dma_in, (unsigned long long)dma_out, (unsigned long long)dmas, spe_sim_ls_bytes(),
	       ret ? "ERROR" : "OK", text);
	hevc_dec_close(dref);
	hevc_dec_close(dspe);
	fclose(in);
	free(buf);
	return ret ? 1 : 0;
}
