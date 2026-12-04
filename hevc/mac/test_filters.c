/* TEE HEVC - unit tests of leaf "filters": boundary strength (hevc_bs_ctb, 8.7.2.2 - 8.7.2.4), deblocking
 * (hevc_deblock, 8.7.2.5) and sample adaptive offset (hevc_sao, 8.7.3).
 *
 * Each module is compared with a direct transcription of its clauses that lives only in this file: Tables 8-10,
 * 8-12 and 8-13 typed again from the spec, the spec's variable names (p[i][k], dE, dEp, dEq, nDp, edgeIdx,
 * bandTable, ...), its sample-by-sample order and its ">>" taken as floor division (so the test does not rely on
 * C's shift of negative numbers). The BS transcription starts from a coding-tree description (CUs, transform trees,
 * prediction blocks, motion) and runs 8.7.2 per coding unit (filterEdgeFlag, edgeFlags of 8.7.2.2 / 8.7.2.3, bS of
 * 8.7.2.4), while hevc_bs_ctb sees only the per-4x4 maps a parser derives from the same tree, CTB after CTB with the
 * later CTBs not decoded yet. Hand-built maps check named cases against BS values written by hand.
 *
 * Prints "FILTER TESTS PASS" only when every comparison is equal and every branch of the clauses was exercised. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc.h"
#include "hevc_avail.h"
#include "hevc_bs.h"
#include "hevc_filter.h"
#include "hevc_rec.h"

/* ================================================================================================================
 * harness
 * ================================================================================================================ */
static int failures;
static long compared_bs, compared_dbk, compared_sao;

#define EXPECT(cond, ...)                                                                                          \
	do {                                                                                                           \
		if (!(cond)) {                                                                                             \
			if (failures < 40) {                                                                                   \
				printf("FAIL (line %d): ", __LINE__);                                                              \
				printf(__VA_ARGS__);                                                                               \
				printf("\n");                                                                                      \
			}                                                                                                      \
			failures++;                                                                                            \
		}                                                                                                          \
	} while (0)

static uint64_t rng_state = 0x243F6A8885A308D3ull;

static uint32_t rnd32(void)
{
	rng_state ^= rng_state >> 12;
	rng_state ^= rng_state << 25;
	rng_state ^= rng_state >> 27;
	return (uint32_t)((rng_state * 0x2545F4914F6CDD1Dull) >> 32);
}

static int rr(int lo, int hi)
{
	return lo + (int)(rnd32() % (uint32_t)(hi - lo + 1));
}

static int chance(int percent)
{
	return (int)(rnd32() % 100u) < percent;
}

/* ---- mathematical functions of clause 5.8 (BitDepth 8) ---- */
static int Abs(int x)
{
	return x >= 0 ? x : -x;
}

static int Clip3(int x, int y, int z)
{
	return z < x ? x : (z > y ? y : z);
}

static int Clip1(int x)
{
	return Clip3(0, (1 << 8) - 1, x);
}

static int Sign(int x)
{
	return x > 0 ? 1 : (x == 0 ? 0 : -1);
}

/* x >> y of the spec (arithmetic right shift) = floor(x / 2^y), computed without C's >> of negative numbers */
static int Shr(int x, int y)
{
	const int d = 1 << y;

	return x >= 0 ? x / d : -((-x + d - 1) / d);
}

/* ---- pictures with margins (writes outside the picture and samples left unwritten are both detected) ---- */
#define MARGIN 8

typedef struct {
	hevc_pic pic;
	uint8_t *mem[3];
	size_t size[3];
} tbuf;

static void tbuf_new(tbuf *b, int w, int h)
{
	memset(b, 0, sizeof(*b));
	for (int c = 0; c < 3; c++) {
		const int pw = c ? w / 2 : w, ph = c ? h / 2 : h;
		const int stride = pw + 2 * MARGIN + rr(0, 9);

		b->size[c] = (size_t)stride * (size_t)(ph + 2 * MARGIN);
		b->mem[c] = malloc(b->size[c]);
		for (size_t i = 0; i < b->size[c]; i++)
			b->mem[c][i] = (uint8_t)(0x5A ^ (i * 7));
		b->pic.plane[c] = b->mem[c] + (size_t)MARGIN * (size_t)stride + MARGIN;
		b->pic.stride[c] = stride;
	}
	b->pic.w = w;
	b->pic.h = h;
}

static void tbuf_clone(tbuf *d, const tbuf *s)
{
	*d = *s;
	for (int c = 0; c < 3; c++) {
		d->mem[c] = malloc(s->size[c]);
		memcpy(d->mem[c], s->mem[c], s->size[c]);
		d->pic.plane[c] = d->mem[c] + (s->pic.plane[c] - s->mem[c]);
	}
}

static void tbuf_free(tbuf *b)
{
	for (int c = 0; c < 3; c++)
		free(b->mem[c]);
}

/* first difference of two pictures of the same geometry, margins included; 0 when equal */
static int tbuf_diff(const tbuf *a, const tbuf *b, char *where, size_t n)
{
	for (int c = 0; c < 3; c++)
		for (size_t i = 0; i < a->size[c]; i++)
			if (a->mem[c][i] != b->mem[c][i]) {
				const long st = a->pic.stride[c];

				snprintf(where, n, "plane %d x %ld y %ld: %d, transcription %d", c, (long)i % st - MARGIN,
				         (long)i / st - MARGIN, a->mem[c][i], b->mem[c][i]);
				return 1;
			}
	return 0;
}

static void fill_noise(tbuf *b)
{
	for (int c = 0; c < 3; c++) {
		const int pw = c ? b->pic.w / 2 : b->pic.w, ph = c ? b->pic.h / 2 : b->pic.h;

		for (int y = 0; y < ph; y++)
			for (int x = 0; x < pw; x++)
				b->pic.plane[c][(ptrdiff_t)y * b->pic.stride[c] + x] = (uint8_t)rr(0, 255);
	}
}

/* test content: blocks of blk x blk samples, each smooth (base + gradient + small noise) with steps of random size
   (up to step) between neighbouring blocks; some blocks sit at the ends of the range, a few are pure noise */
static void fill_plane(uint8_t *p, ptrdiff_t stride, int w, int h, int blk, int step)
{
	int above[1024], left = rr(0, 255);

	for (int by = 0; by < h; by += blk) {
		for (int bx = 0; bx < w; bx += blk) {
			const int kind = rr(0, 19), col = bx / blk;
			int base, gx = rr(-2, 2), gy = rr(-2, 2), noise = kind < 14 ? rr(0, 1) : rr(2, 10);

			if (kind == 0)
				base = rr(0, 4);
			else if (kind == 1)
				base = rr(251, 255);
			else
				base = Clip3(0, 255, (by ? (left + above[col]) / 2 : left) + rr(-step, step));
			if (kind == 2)
				gx = gy = noise = 0;
			for (int y = by; y < by + blk && y < h; y++)
				for (int x = bx; x < bx + blk && x < w; x++) {
					const int v = kind == 19 ? rr(0, 255)
					                         : base + (gx * (x - bx)) / 2 + (gy * (y - by)) / 2 + rr(-noise, noise);

					p[(ptrdiff_t)y * stride + x] = (uint8_t)Clip3(0, 255, v);
				}
			left = base;
			above[col] = base;
		}
		left = above[0];
	}
}

static void fill_content(tbuf *b, int step)
{
	fill_plane(b->pic.plane[0], b->pic.stride[0], b->pic.w, b->pic.h, chance(70) ? 8 : 4, step);
	for (int c = 1; c < 3; c++)
		fill_plane(b->pic.plane[c], b->pic.stride[c], b->pic.w / 2, b->pic.h / 2, chance(70) ? 4 : 8, step);
}

/* ---- parameter sets, slice tables, filter info ---- */
static void sps_setup(hevc_sps *sps, int w, int h, int log2_ctb, int log2_min_tb)
{
	memset(sps, 0, sizeof(*sps));
	sps->valid = 1;
	sps->profile_idc = 1;
	sps->chroma_format_idc = 1;
	sps->pic_w = w;
	sps->pic_h = h;
	sps->bit_depth = sps->bit_depth_c = 8;
	sps->log2_min_cb = 3;
	sps->log2_ctb = log2_ctb;
	sps->log2_min_tb = log2_min_tb;
	sps->log2_max_tb = log2_ctb < 5 ? log2_ctb : 5;
	sps->sao = 1;
	sps->ctb_size = 1 << log2_ctb;
	sps->pic_w_ctb = (w + sps->ctb_size - 1) >> log2_ctb;
	sps->pic_h_ctb = (h + sps->ctb_size - 1) >> log2_ctb;
	sps->pic_size_ctb = sps->pic_w_ctb * sps->pic_h_ctb;
	sps->min_cb_size = 8;
	sps->pic_w_min_cb = w / 8;
	sps->pic_h_min_cb = h / 8;
}

/* split the picture's CTBs (raster order) into 1..maxn slice segments; entry i covers [segment_addr, + num_ctb).
   With dep_pct a segment may continue the slice of the previous one (dependent slice segment: same SliceAddrRs). */
static int make_slices(hevc_slice_ent *sl, int16_t *ctb_slice, int nctb, int maxn, int dep_pct)
{
	const int n = rr(1, maxn < nctb ? maxn : nctb);
	int start = 0;

	for (int i = 0; i < n; i++) {
		const int end = i == n - 1 ? nctb : rr(start + 1, nctb - (n - 1 - i));

		memset(&sl[i], 0, sizeof(sl[i]));
		sl[i].segment_addr = (uint32_t)start;
		sl[i].slice_addr_rs = (i > 0 && chance(dep_pct)) ? sl[i - 1].slice_addr_rs : (uint32_t)start;
		sl[i].num_ctb = (uint32_t)(end - start);
		for (int c = start; c < end; c++)
			ctb_slice[c] = (int16_t)i;
		start = end;
	}
	return n;
}

/* a dependent slice segment carries the slice header values of its slice */
static void inherit_slices(hevc_slice_ent *sl, int n)
{
	for (int i = 1; i < n; i++)
		if (sl[i].slice_addr_rs != sl[i].segment_addr) {
			const uint32_t seg = sl[i].segment_addr, num = sl[i].num_ctb;

			sl[i] = sl[i - 1];
			sl[i].segment_addr = seg;
			sl[i].num_ctb = num;
		}
}

static void fi_new(hevc_filter_info *fi, const hevc_sps *sps)
{
	fi->w4 = sps->pic_w / 4;
	fi->h4 = sps->pic_h / 4;
	fi->w8 = sps->pic_w / 8;
	fi->h8 = sps->pic_h / 8;
	fi->bs_v = calloc((size_t)fi->h4 * (size_t)fi->w8, 1);
	fi->bs_h = calloc((size_t)fi->h8 * (size_t)fi->w4, 1);
	fi->qp4 = calloc((size_t)fi->h4 * (size_t)fi->w4, 1);
	fi->nofilt4 = calloc((size_t)fi->h4 * (size_t)fi->w4, 1);
	fi->ctb_slice = calloc((size_t)sps->pic_size_ctb, sizeof(int16_t));
	fi->sao = calloc((size_t)sps->pic_size_ctb, sizeof(hevc_sao_ctb));
}

static void fi_free(hevc_filter_info *fi)
{
	free(fi->bs_v);
	free(fi->bs_h);
	free(fi->qp4);
	free(fi->nofilt4);
	free(fi->ctb_slice);
	free(fi->sao);
}

/* per-4x4 map: v() per block, or per 8x8 block (CU granularity) when gran8 */
static void map4_qp(uint8_t *m, int w4, int h4, int gran8, int lo, int hi)
{
	for (int y = 0; y < h4; y++)
		for (int x = 0; x < w4; x++)
			m[y * w4 + x] = (uint8_t)((gran8 && ((x | y) & 1)) ? m[(y & ~1) * w4 + (x & ~1)] : rr(lo, hi));
}

static void map4_flag(uint8_t *m, int w4, int h4, int gran8, int pct)
{
	for (int y = 0; y < h4; y++)
		for (int x = 0; x < w4; x++)
			m[y * w4 + x] = (uint8_t)((gran8 && ((x | y) & 1)) ? m[(y & ~1) * w4 + (x & ~1)] : chance(pct));
}

/* ================================================================================================================
 * transcription of 8.7.2.5 (edge filtering), BitDepthY = BitDepthC = 8, ChromaArrayType 1
 * ================================================================================================================ */

/* Table 8-12, row by row as printed in the spec */
static const int T812_beta[52] = {
	/* Q  0 .. 18 */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6, 7, 8,
	/* Q 19 .. 37 */ 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36,
	/* Q 38 .. 51 */ 38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64
};
static const int T812_tc[54] = {
	/* Q  0 .. 18 */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
	/* Q 19 .. 37 */ 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4,
	/* Q 38 .. 53 */ 5, 5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22, 24
};

/* Table 8-10: QpC as a function of qPi for ChromaArrayType 1 */
static int T810_QpC(int qPi)
{
	if (qPi < 30)
		return qPi;
	if (qPi > 43)
		return qPi - 6;
	switch (qPi) {
	case 30: return 29;
	case 31: return 30;
	case 32: return 31;
	case 33: return 32;
	case 34: return 33;
	case 35: return 33;
	case 36: return 34;
	case 37: return 34;
	case 38: return 35;
	case 39: return 35;
	case 40: return 36;
	case 41: return 36;
	case 42: return 37;
	default: return 37;                              /* 43 */
	}
}

static struct {
	long luma_seg, dE[3], dEpq[4], big_delta, clip1_normal, nofilt_p_only, nofilt_q_only;
	long beta_q_lo, beta_q_hi, tc_q_lo, tc_q_hi;
	long chroma_seg, chroma_moved, chroma_nofilt, chroma_qpi_neg, chroma_qpi_hi;
} cd;

typedef struct {
	hevc_pic *pic;
	const hevc_filter_info *fi;
	const hevc_sps *sps;
	const hevc_pps *pps;
	const hevc_slice_ent *slices;
} rctx;

static uint8_t *R_rec(const rctx *r, int cIdx, int x, int y)
{
	return &r->pic->plane[cIdx][(ptrdiff_t)y * r->pic->stride[cIdx] + x];
}

/* QpY of the coding unit covering luma sample (xL, yL) */
static int R_QpY(const rctx *r, int xL, int yL)
{
	return r->fi->qp4[(yL >> 2) * r->fi->w4 + (xL >> 2)];
}

/* pcm_loop_filter_disabled_flag && pcm_flag, or cu_transquant_bypass_flag, of the CU covering luma (xL, yL) */
static int R_bypass(const rctx *r, int xL, int yL)
{
	return r->fi->nofilt4[(yL >> 2) * r->fi->w4 + (xL >> 2)];
}

static const hevc_slice_ent *R_slice(const rctx *r, int xL, int yL)
{
	return &r->slices[r->fi->ctb_slice[(yL >> r->sps->log2_ctb) * r->sps->pic_w_ctb + (xL >> r->sps->log2_ctb)]];
}

/* bS of the luma edge segment containing luma sample q0 = (xL, yL) */
static int R_bS(const rctx *r, int xL, int yL, int ver)
{
	return ver ? r->fi->bs_v[(yL >> 2) * r->fi->w8 + (xL >> 3)] : r->fi->bs_h[(yL >> 3) * r->fi->w4 + (xL >> 2)];
}

/* 8.7.2.5.6 */
static int R_dSam(int p0, int p3, int q0, int q3, int dpq, int beta, int tC)
{
	if (dpq < (beta >> 2) && Abs(p3 - p0) + Abs(q0 - q3) < (beta >> 3) && Abs(p0 - q0) < Shr(5 * tC + 1, 1))
		return 1;
	return 0;
}

/* 8.7.2.5.7: one line; p[i], q[i] (i = 0..3), (xP0, yP0) / (xQ0, yQ0) the luma locations of p0 / q0 */
static void R_luma_sample(const rctx *r, const int p[4], const int q[4], int xP0, int yP0, int xQ0, int yQ0, int dE,
                          int dEp, int dEq, int tC, int *nDp, int *nDq, int pf[3], int qf[3])
{
	if (dE == 2) {
		pf[0] = Clip3(p[0] - 2 * tC, p[0] + 2 * tC, Shr(p[2] + 2 * p[1] + 2 * p[0] + 2 * q[0] + q[1] + 4, 3));
		pf[1] = Clip3(p[1] - 2 * tC, p[1] + 2 * tC, Shr(p[2] + p[1] + p[0] + q[0] + 2, 2));
		pf[2] = Clip3(p[2] - 2 * tC, p[2] + 2 * tC, Shr(2 * p[3] + 3 * p[2] + p[1] + p[0] + q[0] + 4, 3));
		qf[0] = Clip3(q[0] - 2 * tC, q[0] + 2 * tC, Shr(p[1] + 2 * p[0] + 2 * q[0] + 2 * q[1] + q[2] + 4, 3));
		qf[1] = Clip3(q[1] - 2 * tC, q[1] + 2 * tC, Shr(p[0] + q[0] + q[1] + q[2] + 2, 2));
		qf[2] = Clip3(q[2] - 2 * tC, q[2] + 2 * tC, Shr(p[0] + q[0] + q[1] + 3 * q[2] + 2 * q[3] + 4, 3));
		*nDp = 3;
		*nDq = 3;
	} else {
		int delta = Shr(9 * (q[0] - p[0]) - 3 * (q[1] - p[1]) + 8, 4);

		*nDp = 0;
		*nDq = 0;
		if (Abs(delta) < tC * 10) {
			delta = Clip3(-tC, tC, delta);
			pf[0] = Clip1(p[0] + delta);
			qf[0] = Clip1(q[0] - delta);
			if (p[0] + delta != pf[0] || q[0] - delta != qf[0])
				cd.clip1_normal++;
			if (dEp == 1) {
				const int deltap = Clip3(-(tC >> 1), tC >> 1, Shr(Shr(p[2] + p[0] + 1, 1) - p[1] + delta, 1));

				pf[1] = Clip1(p[1] + deltap);
			}
			if (dEq == 1) {
				const int deltaq = Clip3(-(tC >> 1), tC >> 1, Shr(Shr(q[2] + q[0] + 1, 1) - q[1] - delta, 1));

				qf[1] = Clip1(q[1] + deltaq);
			}
			*nDp = dEp + 1;
			*nDq = dEq + 1;
		} else
			cd.big_delta++;
	}
	if (R_bypass(r, xP0, yP0) && !R_bypass(r, xQ0, yQ0))
		cd.nofilt_p_only++;
	if (R_bypass(r, xQ0, yQ0) && !R_bypass(r, xP0, yP0))
		cd.nofilt_q_only++;
	if (R_bypass(r, xP0, yP0))
		*nDp = 0;
	if (R_bypass(r, xQ0, yQ0))
		*nDq = 0;
}

/* 8.7.2.5.3 (decisions) and 8.7.2.5.4 (filtering) of the luma edge segment whose sample q0,0 is (xQ, yQ) */
static void R_luma_edge(rctx *r, int xQ, int yQ, int ver, int bS)
{
	int p[4][4], q[4][4];                            /* p[i][k], q[i][k] */
	int Q, beta, tC, dE = 0, dEp = 0, dEq = 0;

	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 4; k++) {
			if (ver) {
				q[i][k] = *R_rec(r, 0, xQ + i, yQ + k);
				p[i][k] = *R_rec(r, 0, xQ - i - 1, yQ + k);
			} else {
				q[i][k] = *R_rec(r, 0, xQ + k, yQ + i);
				p[i][k] = *R_rec(r, 0, xQ + k, yQ - i - 1);
			}
		}
	{
		const int QpQ = R_QpY(r, xQ, yQ), QpP = ver ? R_QpY(r, xQ - 1, yQ) : R_QpY(r, xQ, yQ - 1);
		const int qPL = ((QpQ + QpP + 1) >> 1);
		const hevc_slice_ent *sl = R_slice(r, xQ, yQ);  /* the slice that contains sample q0,0 */
		const int rawb = qPL + sl->beta_offset_div2 * 2, rawt = qPL + 2 * (bS - 1) + sl->tc_offset_div2 * 2;

		Q = Clip3(0, 51, rawb);                      /* qPL + (slice_beta_offset_div2 << 1) */
		beta = T812_beta[Q] * (1 << (8 - 8));
		Q = Clip3(0, 53, rawt);                      /* qPL + 2 * (bS - 1) + (slice_tc_offset_div2 << 1) */
		tC = T812_tc[Q] * (1 << (8 - 8));
		cd.beta_q_lo += rawb < 0;
		cd.beta_q_hi += rawb > 51;
		cd.tc_q_lo += rawt < 0;
		cd.tc_q_hi += rawt > 53;
	}
	{
		const int dp0 = Abs(p[2][0] - 2 * p[1][0] + p[0][0]);
		const int dp3 = Abs(p[2][3] - 2 * p[1][3] + p[0][3]);
		const int dq0 = Abs(q[2][0] - 2 * q[1][0] + q[0][0]);
		const int dq3 = Abs(q[2][3] - 2 * q[1][3] + q[0][3]);
		const int dpq0 = dp0 + dq0, dpq3 = dp3 + dq3, dp = dp0 + dp3, dq = dq0 + dq3, d = dpq0 + dpq3;

		if (d < beta) {
			int dpq = 2 * dpq0;
			const int dSam0 = R_dSam(p[0][0], p[3][0], q[0][0], q[3][0], dpq, beta, tC);
			int dSam3;

			dpq = 2 * dpq3;
			dSam3 = R_dSam(p[0][3], p[3][3], q[0][3], q[3][3], dpq, beta, tC);
			dE = 1;
			if (dSam0 == 1 && dSam3 == 1)
				dE = 2;
			if (dp < ((beta + (beta >> 1)) >> 3))
				dEp = 1;
			if (dq < ((beta + (beta >> 1)) >> 3))
				dEq = 1;
		}
	}
	cd.luma_seg++;
	cd.dE[dE]++;
	if (dE == 1)
		cd.dEpq[dEp * 2 + dEq]++;
	if (dE == 0)
		return;
	for (int k = 0; k < 4; k++) {
		int pk[4], qk[4], pf[3], qf[3], nDp, nDq;

		for (int i = 0; i < 4; i++) {
			pk[i] = p[i][k];
			qk[i] = q[i][k];
		}
		if (ver)
			R_luma_sample(r, pk, qk, xQ - 1, yQ + k, xQ, yQ + k, dE, dEp, dEq, tC, &nDp, &nDq, pf, qf);
		else
			R_luma_sample(r, pk, qk, xQ + k, yQ - 1, xQ + k, yQ, dE, dEp, dEq, tC, &nDp, &nDq, pf, qf);
		for (int i = 0; i < nDp; i++)
			*(ver ? R_rec(r, 0, xQ - i - 1, yQ + k) : R_rec(r, 0, xQ + k, yQ - i - 1)) = (uint8_t)pf[i];
		for (int i = 0; i < nDq; i++)
			*(ver ? R_rec(r, 0, xQ + i, yQ + k) : R_rec(r, 0, xQ + k, yQ + i)) = (uint8_t)qf[i];
	}
}

/* 8.7.2.5.5 with 8.7.2.5.8: the chroma edge segment of component cIdx whose chroma sample q0,0 is (xQ, yQ) */
static void R_chroma_edge(rctx *r, int cIdx, int xQ, int yQ, int ver, int cQpPicOffset)
{
	const int SubWidthC = 2, SubHeightC = 2;
	int p[2][4], q[2][4], tC;

	for (int i = 0; i < 2; i++)
		for (int k = 0; k < 4; k++) {
			if (ver) {
				q[i][k] = *R_rec(r, cIdx, xQ + i, yQ + k);
				p[i][k] = *R_rec(r, cIdx, xQ - i - 1, yQ + k);
			} else {
				q[i][k] = *R_rec(r, cIdx, xQ + k, yQ + i);
				p[i][k] = *R_rec(r, cIdx, xQ + k, yQ - i - 1);
			}
		}
	{
		/* QpY of the CUs whose coding blocks contain q0,0 and p0,0 (luma location of a chroma sample: * SubWidthC) */
		const int QpQ = R_QpY(r, xQ * SubWidthC, yQ * SubHeightC);
		const int QpP = ver ? R_QpY(r, (xQ - 1) * SubWidthC, yQ * SubHeightC)
		                    : R_QpY(r, xQ * SubWidthC, (yQ - 1) * SubHeightC);
		const int qPi = ((QpQ + QpP + 1) >> 1) + cQpPicOffset;
		const int QpC = T810_QpC(qPi);
		const hevc_slice_ent *sl = R_slice(r, xQ * SubWidthC, yQ * SubHeightC);
		const int Q = Clip3(0, 53, QpC + 2 + sl->tc_offset_div2 * 2);   /* + (slice_tc_offset_div2 << 1) */

		tC = T812_tc[Q] * (1 << (8 - 8));
		cd.chroma_qpi_neg += qPi < 0;
		cd.chroma_qpi_hi += qPi > 43;
	}
	cd.chroma_seg++;
	for (int k = 0; k < 4; k++) {
		const int xP0 = ver ? xQ - 1 : xQ + k, yP0 = ver ? yQ + k : yQ - 1;
		const int xQ0 = ver ? xQ : xQ + k, yQ0 = ver ? yQ + k : yQ;
		const int delta = Clip3(-tC, tC, Shr((((q[0][k] - p[0][k]) * 4) + p[1][k] - q[1][k] + 4), 3));
		int p0f = Clip1(p[0][k] + delta), q0f = Clip1(q[0][k] - delta);

		if (R_bypass(r, xP0 * SubWidthC, yP0 * SubHeightC)) {
			p0f = p[0][k];
			cd.chroma_nofilt++;
		}
		if (R_bypass(r, xQ0 * SubWidthC, yQ0 * SubHeightC))
			q0f = q[0][k];
		cd.chroma_moved += delta != 0;
		*R_rec(r, cIdx, xP0, yP0) = (uint8_t)p0f;
		*R_rec(r, cIdx, xQ0, yQ0) = (uint8_t)q0f;
	}
}

/* 8.7.2.1 order with the edges of 8.7.2.5.1 / 8.7.2.5.2 taken over the whole picture: every vertical edge of the
   8x8 luma grid with bS > 0 (the picture's left edge is not filtered), chroma every edgeSpacing = 8 / SubWidthC
   samples where the luma bS is 2 and the edge lies on the chroma 8x8 grid; then the horizontal edges. */
static void R_deblock(rctx *r)
{
	const int W = r->sps->pic_w, H = r->sps->pic_h;
	const int cqp[3] = { 0, r->pps->cb_qp_offset, r->pps->cr_qp_offset };

	for (int ver = 1; ver >= 0; ver--) {
		if (ver) {
			for (int xD = 8; xD < W; xD += 8)
				for (int yD = 0; yD < H; yD += 4)
					if (R_bS(r, xD, yD, 1) > 0)
						R_luma_edge(r, xD, yD, 1, R_bS(r, xD, yD, 1));
		} else {
			for (int yD = 8; yD < H; yD += 8)
				for (int xD = 0; xD < W; xD += 4)
					if (R_bS(r, xD, yD, 0) > 0)
						R_luma_edge(r, xD, yD, 0, R_bS(r, xD, yD, 0));
		}
		for (int cIdx = 1; cIdx <= 2; cIdx++) {
			const int edgeSpacing = 8 / 2;

			if (ver) {
				for (int xD = edgeSpacing; xD < W / 2; xD += edgeSpacing)
					for (int yD = 0; yD < H / 2; yD += 4)
						if (R_bS(r, xD * 2, yD * 2, 1) == 2 && ((xD >> 3) << 3) == xD)
							R_chroma_edge(r, cIdx, xD, yD, 1, cqp[cIdx]);
			} else {
				for (int yD = edgeSpacing; yD < H / 2; yD += edgeSpacing)
					for (int xD = 0; xD < W / 2; xD += 4)
						if (R_bS(r, xD * 2, yD * 2, 0) == 2 && ((yD >> 3) << 3) == yD)
							R_chroma_edge(r, cIdx, xD, yD, 0, cqp[cIdx]);
			}
		}
	}
}

static void run_deblock(const hevc_sps *sps, const hevc_pps *pps, const hevc_filter_info *fi,
                        const hevc_slice_ent *sl, tbuf *pic, const char *what)
{
	tbuf ref;
	rctx r;
	char where[200];

	tbuf_clone(&ref, pic);
	hevc_deblock(&pic->pic, fi, sps, pps, sl);
	r.pic = &ref.pic;
	r.fi = fi;
	r.sps = sps;
	r.pps = pps;
	r.slices = sl;
	R_deblock(&r);
	compared_dbk++;
	EXPECT(!tbuf_diff(pic, &ref, where, sizeof(where)), "deblocking %s (%dx%d, CTB %d): %s", what, sps->pic_w,
	       sps->pic_h, sps->ctb_size, where);
	tbuf_free(&ref);
}

/* BS map: 0 with p0 %, 1 with p1 %, else 2 (picture-edge segments too: hevc_deblock must ignore them) */
static void bs_maps(hevc_filter_info *fi, int p0, int p1)
{
	for (int i = 0; i < fi->h4 * fi->w8; i++) {
		const int v = rr(0, 99);

		fi->bs_v[i] = (uint8_t)(v < p0 ? 0 : v < p0 + p1 ? 1 : 2);
	}
	for (int i = 0; i < fi->h8 * fi->w4; i++) {
		const int v = rr(0, 99);

		fi->bs_h[i] = (uint8_t)(v < p0 ? 0 : v < p0 + p1 ? 1 : 2);
	}
}

/* every QP (qPL 0..51), every beta / tc offset -6..6, BS 1 and 2, on 32x32 pictures of one slice */
static void test_deblock_all_qp(void)
{
	static const int steps[6] = { 0, 2, 5, 12, 30, 80 };
	hevc_sps sps;
	hevc_pps pps;
	hevc_slice_ent sl[1];
	hevc_filter_info fi;

	for (int qp = 0; qp <= 51; qp++)
		for (int bo = -6; bo <= 6; bo++)
			for (int to = -6; to <= 6; to++) {
				tbuf pic;

				sps_setup(&sps, 32, 32, chance(50) ? 4 : 5, 2);
				fi_new(&fi, &sps);
				memset(&pps, 0, sizeof(pps));
				pps.cb_qp_offset = rr(-12, 12);
				pps.cr_qp_offset = rr(-12, 12);
				memset(sl, 0, sizeof(sl));
				sl[0].beta_offset_div2 = (int8_t)bo;
				sl[0].tc_offset_div2 = (int8_t)to;
				bs_maps(&fi, 0, 50);
				if (chance(50))
					memset(fi.qp4, qp, (size_t)fi.w4 * (size_t)fi.h4);
				else
					for (int i = 0; i < fi.w4 * fi.h4; i++)
						fi.qp4[i] = (uint8_t)Clip3(0, 51, qp + rr(-2, 2));
				if (chance(15))
					map4_flag(fi.nofilt4, fi.w4, fi.h4, chance(50), 30);
				tbuf_new(&pic, 32, 32);
				fill_content(&pic, steps[rr(0, 5)]);
				run_deblock(&sps, &pps, &fi, sl, &pic, "all-QP");
				tbuf_free(&pic);
				fi_free(&fi);
			}
}

/* random pictures: sizes with partial CTBs, several slices with their own offsets, QP maps per 4x4 or per 8x8,
   no-filter blocks, all chroma QP offsets */
static void test_deblock_random(int n)
{
	static const int steps[7] = { 0, 1, 3, 8, 20, 50, 120 };

	for (int t = 0; t < n; t++) {
		hevc_sps sps;
		hevc_pps pps;
		hevc_slice_ent sl[8];
		hevc_filter_info fi;
		tbuf pic;
		int nsl;

		sps_setup(&sps, 8 * rr(1, 25), 8 * rr(1, 25), rr(4, 6), 2);
		fi_new(&fi, &sps);
		memset(&pps, 0, sizeof(pps));
		pps.cb_qp_offset = rr(-12, 12);
		pps.cr_qp_offset = rr(-12, 12);
		nsl = make_slices(sl, fi.ctb_slice, sps.pic_size_ctb, 6, 20);
		for (int i = 0; i < nsl; i++) {
			sl[i].beta_offset_div2 = (int8_t)rr(-6, 6);
			sl[i].tc_offset_div2 = (int8_t)rr(-6, 6);
		}
		inherit_slices(sl, nsl);
		bs_maps(&fi, rr(0, 60), rr(0, 70));
		{
			const int lo = rr(0, 51), hi = rr(lo, 51);

			map4_qp(fi.qp4, fi.w4, fi.h4, chance(60), chance(30) ? 0 : lo, chance(30) ? 51 : hi);
		}
		if (chance(40))
			map4_flag(fi.nofilt4, fi.w4, fi.h4, chance(70), rr(5, 50));
		tbuf_new(&pic, sps.pic_w, sps.pic_h);
		if (chance(5))
			fill_noise(&pic);
		else
			fill_content(&pic, steps[rr(0, 6)]);
		run_deblock(&sps, &pps, &fi, sl, &pic, "random");
		tbuf_free(&pic);
		fi_free(&fi);
	}
}

/* ================================================================================================================
 * transcription of 8.7.3 (SAO) with 6.5.2 (MinTbAddrZs)
 * ================================================================================================================ */
static struct {
	long band_pos_hit[32], band_wrap, edge_idx[4][5], edge_pic[4], slice_cur_later, slice_nb_later, slice_allowed;
	long bypass, clip_lo, clip_hi, sao_off_slice;
} cs;

/* Table 8-13: hPos[0], hPos[1], vPos[0], vPos[1] per SaoEoClass */
static const int T813[4][4] = {
	{ -1, 1, 0, 0 },
	{ 0, 0, -1, 1 },
	{ -1, 1, -1, 1 },
	{ 1, -1, -1, 1 },
};

/* 6.5.2, equation (6-10), without tiles (CtbAddrRsToTs[ctbAddrRs] = ctbAddrRs) */
static uint32_t *R_MinTbAddrZs(const hevc_sps *sps, int *width)
{
	const int s = sps->log2_ctb - sps->log2_min_tb;
	const int W = sps->pic_w_ctb << s, H = sps->pic_h_ctb << s;
	uint32_t *t = malloc(sizeof(uint32_t) * (size_t)W * (size_t)H);

	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const int tbX = (x << sps->log2_min_tb) >> sps->log2_ctb;
			const int tbY = (y << sps->log2_min_tb) >> sps->log2_ctb;
			const int ctbAddrRs = sps->pic_w_ctb * tbY + tbX;
			uint32_t v = (uint32_t)ctbAddrRs << (s * 2);
			int p = 0;

			for (int i = 0; i < s; i++) {
				const int m = 1 << i;

				p += (m & x ? m * m : 0) + (m & y ? 2 * m * m : 0);
			}
			t[y * W + x] = v + (uint32_t)p;
		}
	*width = W;
	return t;
}

typedef struct {
	const hevc_pic *rec;
	hevc_pic *out;
	const hevc_filter_info *fi;
	const hevc_sps *sps;
	const hevc_slice_ent *slices;
	const uint32_t *zs;
	int zs_w;
} sctx;

static int S_rec(const sctx *s, int cIdx, int x, int y)
{
	return s->rec->plane[cIdx][(ptrdiff_t)y * s->rec->stride[cIdx] + x];
}

static const hevc_slice_ent *S_slice(const sctx *s, int xL, int yL)
{
	return &s->slices[s->fi->ctb_slice[(yL >> s->sps->log2_ctb) * s->sps->pic_w_ctb + (xL >> s->sps->log2_ctb)]];
}

static uint32_t S_zs(const sctx *s, int xL, int yL)
{
	return s->zs[(yL >> s->sps->log2_min_tb) * s->zs_w + (xL >> s->sps->log2_min_tb)];
}

/* 8.7.3.2 */
static void R_ctb_modification(const sctx *s, int cIdx, int rx, int ry, int nCtbSw, int nCtbSh)
{
	const hevc_sao_ctb *sao = &s->fi->sao[ry * s->sps->pic_w_ctb + rx];
	const int SaoTypeIdx = sao->type[cIdx];
	const int SaoOffsetVal[5] = { 0, sao->offset[cIdx][0], sao->offset[cIdx][1], sao->offset[cIdx][2],
		                          sao->offset[cIdx][3] };
	const int bitDepth = 8, sub = cIdx ? 2 : 1;     /* SubWidthC = SubHeightC = 2 */
	const int Wc = s->sps->pic_w / sub, Hc = s->sps->pic_h / sub;
	const int xCtb = rx * nCtbSw, yCtb = ry * nCtbSh;

	for (int i = 0; i < nCtbSw; i++)
		for (int j = 0; j < nCtbSh; j++) {
			const int xSi = xCtb + i, ySj = yCtb + j, xYi = xSi * sub, yYj = ySj * sub;
			int v;

			if (xSi >= Wc || ySj >= Hc)
				continue;                            /* no such sample (CTB beyond the picture edge) */
			if (s->fi->nofilt4[(yYj >> 2) * s->fi->w4 + (xYi >> 2)] || SaoTypeIdx == 0) {
				cs.bypass += SaoTypeIdx != 0;
				continue;                            /* saoPicture[xSi][ySj] is not modified */
			}
			if (SaoTypeIdx == 2) {
				const int cls = sao->eo_class[cIdx];
				const int hPos[2] = { T813[cls][0], T813[cls][1] }, vPos[2] = { T813[cls][2], T813[cls][3] };
				int edgeIdx = -1;

				for (int k = 0; k < 2; k++) {
					const int xSik = xSi + hPos[k], ySjk = ySj + vPos[k];

					if (xSik < 0 || ySjk < 0 || xSik >= Wc || ySjk >= Hc) {
						edgeIdx = 0;                 /* outside the picture */
						cs.edge_pic[cls]++;
					} else {
						const hevc_slice_ent *sc = S_slice(s, xYi, yYj), *sk = S_slice(s, xSik * sub, ySjk * sub);

						if (sc->slice_addr_rs != sk->slice_addr_rs) {   /* belongs to a different slice */
							const uint32_t zk = S_zs(s, xSik * sub, ySjk * sub), zc = S_zs(s, xYi, yYj);

							if (zk < zc && sc->lf_across_slices == 0) {
								edgeIdx = 0;
								cs.slice_cur_later++;
							} else if (zc < zk && sk->lf_across_slices == 0) {
								edgeIdx = 0;
								cs.slice_nb_later++;
							} else
								cs.slice_allowed++;
						}
					}
				}
				if (edgeIdx != 0) {
					edgeIdx = 2 + Sign(S_rec(s, cIdx, xSi, ySj) - S_rec(s, cIdx, xSi + hPos[0], ySj + vPos[0])) +
					          Sign(S_rec(s, cIdx, xSi, ySj) - S_rec(s, cIdx, xSi + hPos[1], ySj + vPos[1]));
					if (edgeIdx == 0 || edgeIdx == 1 || edgeIdx == 2)
						edgeIdx = (edgeIdx == 2) ? 0 : (edgeIdx + 1);
				}
				cs.edge_idx[cls][edgeIdx]++;
				v = S_rec(s, cIdx, xSi, ySj) + SaoOffsetVal[edgeIdx];
			} else {
				const int bandShift = bitDepth - 5, saoLeftClass = sao->band_pos[cIdx];
				int bandTable[32], bandIdx;

				for (int k = 0; k < 32; k++)
					bandTable[k] = 0;
				for (int k = 0; k < 4; k++)
					bandTable[(k + saoLeftClass) & 31] = k + 1;
				bandIdx = bandTable[S_rec(s, cIdx, xSi, ySj) >> bandShift];
				if (bandIdx) {
					cs.band_pos_hit[saoLeftClass]++;
					cs.band_wrap += saoLeftClass + bandIdx - 1 > 31;
				}
				v = S_rec(s, cIdx, xSi, ySj) + SaoOffsetVal[bandIdx];
			}
			cs.clip_lo += v < 0;
			cs.clip_hi += v > (1 << bitDepth) - 1;
			s->out->plane[cIdx][(ptrdiff_t)ySj * s->out->stride[cIdx] + xSi] = (uint8_t)Clip3(0, (1 << bitDepth) - 1, v);
		}
}

/* 8.7.3.1 */
static void R_sao(const sctx *s)
{
	const int CtbSizeY = 1 << s->sps->log2_ctb;

	for (int c = 0; c < 3; c++) {                    /* saoPicture = recPicture */
		const int pw = c ? s->sps->pic_w / 2 : s->sps->pic_w, ph = c ? s->sps->pic_h / 2 : s->sps->pic_h;

		for (int y = 0; y < ph; y++)
			memcpy(s->out->plane[c] + (ptrdiff_t)y * s->out->stride[c], s->rec->plane[c] + (ptrdiff_t)y *
			       s->rec->stride[c], (size_t)pw);
	}
	if (!s->sps->sao)
		return;                                      /* sample_adaptive_offset_enabled_flag 0 */
	for (int ry = 0; ry < s->sps->pic_h_ctb; ry++)
		for (int rx = 0; rx < s->sps->pic_w_ctb; rx++) {
			const hevc_slice_ent *sl = &s->slices[s->fi->ctb_slice[ry * s->sps->pic_w_ctb + rx]];

			if (sl->sao_luma)
				R_ctb_modification(s, 0, rx, ry, CtbSizeY, CtbSizeY);
			else
				cs.sao_off_slice++;
			if (sl->sao_chroma) {
				R_ctb_modification(s, 1, rx, ry, CtbSizeY / 2, CtbSizeY / 2);
				R_ctb_modification(s, 2, rx, ry, CtbSizeY / 2, CtbSizeY / 2);
			}
		}
}

static void run_sao(const hevc_sps *sps, const hevc_filter_info *fi, const hevc_slice_ent *sl, const tbuf *src,
                    const char *what)
{
	tbuf keep, dst, ref;
	hevc_pps pps;
	hevc_avail av;
	sctx s;
	char where[200];
	const int use_avail = chance(80);

	memset(&pps, 0, sizeof(pps));
	tbuf_clone(&keep, src);
	tbuf_clone(&dst, src);
	fill_noise(&dst);                                /* every sample must be written */
	tbuf_clone(&ref, &dst);
	if (hevc_avail_init(&av, sps, NULL) != HEVC_OK) {
		EXPECT(0, "hevc_avail_init");
		return;
	}
	hevc_sao(&dst.pic, &src->pic, fi, sps, &pps, sl, use_avail ? &av : NULL);
	s.rec = &src->pic;
	s.out = &ref.pic;
	s.fi = fi;
	s.sps = sps;
	s.slices = sl;
	s.zs = R_MinTbAddrZs(sps, &s.zs_w);
	R_sao(&s);
	compared_sao++;
	EXPECT(!tbuf_diff(&dst, &ref, where, sizeof(where)), "SAO %s (%dx%d, CTB %d, avail %d): %s", what, sps->pic_w,
	       sps->pic_h, sps->ctb_size, use_avail, where);
	EXPECT(!tbuf_diff(&keep, src, where, sizeof(where)), "SAO %s changed its input: %s", what, where);
	free((void *)s.zs);
	hevc_avail_free(&av);
	tbuf_free(&keep);
	tbuf_free(&dst);
	tbuf_free(&ref);
}

static void sao_random_ctb(hevc_sao_ctb *p, int signs)
{
	p->type[0] = (uint8_t)rr(0, 2);
	p->type[1] = p->type[2] = (uint8_t)rr(0, 2);
	p->eo_class[0] = (uint8_t)rr(0, 3);
	p->eo_class[1] = p->eo_class[2] = (uint8_t)rr(0, 3);
	if (chance(10)) {                                /* beyond the syntax: components independent */
		p->type[2] = (uint8_t)rr(0, 2);
		p->eo_class[2] = (uint8_t)rr(0, 3);
	}
	for (int c = 0; c < 3; c++) {
		p->band_pos[c] = (uint8_t)(chance(30) ? rr(27, 31) : rr(0, 31));
		for (int k = 0; k < 4; k++) {
			int v = rr(-7, 7);

			if (signs && p->type[c] == 2)            /* edge offsets: categories 1, 2 positive, 3, 4 negative */
				v = k < 2 ? Abs(v) : -Abs(v);
			p->offset[c][k] = (int8_t)v;
		}
	}
}

/* random pictures: partial CTBs, slices with every combination of SAO flags and lf_across_slices, no-filter blocks */
static void test_sao_random(int n)
{
	for (int t = 0; t < n; t++) {
		hevc_sps sps;
		hevc_slice_ent sl[8];
		hevc_filter_info fi;
		tbuf src;
		int nsl;
		const int log2_ctb = rr(4, 6);

		sps_setup(&sps, 8 * rr(1, 26), 8 * rr(1, 26), log2_ctb, rr(2, 3));
		if (chance(3))
			sps.sao = 0;
		fi_new(&fi, &sps);
		nsl = make_slices(sl, fi.ctb_slice, sps.pic_size_ctb, 7, 15);
		for (int i = 0; i < nsl; i++) {
			sl[i].sao_luma = (uint8_t)chance(85);
			sl[i].sao_chroma = (uint8_t)chance(85);
			sl[i].lf_across_slices = (uint8_t)chance(50);
		}
		inherit_slices(sl, nsl);
		for (int i = 0; i < sps.pic_size_ctb; i++)
			sao_random_ctb(&fi.sao[i], chance(50));
		if (chance(35))
			map4_flag(fi.nofilt4, fi.w4, fi.h4, chance(70), rr(5, 40));
		tbuf_new(&src, sps.pic_w, sps.pic_h);
		if (chance(30))
			fill_noise(&src);
		else
			fill_content(&src, rr(0, 40));
		run_sao(&sps, &fi, sl, &src, "random");
		tbuf_free(&src);
		fi_free(&fi);
	}
}

/* band offset at every sao_band_position 0..31 (with the wrap of bands 29..31) on ramps through every value */
static void test_sao_bands(void)
{
	for (int pos = 0; pos < 32; pos++)
		for (int rep = 0; rep < 3; rep++) {
			hevc_sps sps;
			hevc_slice_ent sl[1];
			hevc_filter_info fi;
			tbuf src;

			sps_setup(&sps, 64, 64 + 8 * rep, rep == 2 ? 4 : 6, 2);
			fi_new(&fi, &sps);
			memset(sl, 0, sizeof(sl));
			sl[0].sao_luma = sl[0].sao_chroma = 1;
			for (int i = 0; i < sps.pic_size_ctb; i++) {
				hevc_sao_ctb *p = &fi.sao[i];

				for (int c = 0; c < 3; c++) {
					p->type[c] = 1;
					p->band_pos[c] = (uint8_t)pos;
					for (int k = 0; k < 4; k++)
						p->offset[c][k] = (int8_t)(rep == 0 ? (k & 1 ? -7 : 7) : rr(-7, 7));
				}
			}
			tbuf_new(&src, sps.pic_w, sps.pic_h);
			for (int c = 0; c < 3; c++) {
				const int pw = c ? sps.pic_w / 2 : sps.pic_w, ph = c ? sps.pic_h / 2 : sps.pic_h;

				for (int y = 0; y < ph; y++)
					for (int x = 0; x < pw; x++)
						src.pic.plane[c][(ptrdiff_t)y * src.pic.stride[c] + x] =
						    (uint8_t)((y * pw + x) * (c ? 4 : 1) + rep * 3);
			}
			run_sao(&sps, &fi, sl, &src, "band");
			tbuf_free(&src);
			fi_free(&fi);
		}
}

/* edge offset of every class on small pictures, so that most samples have a neighbour at a picture edge */
static void test_sao_edges(void)
{
	static const int sizes[6][3] = { { 8, 8, 4 }, { 16, 8, 4 }, { 8, 16, 4 }, { 24, 40, 4 }, { 40, 24, 5 },
		                             { 72, 16, 6 } };

	for (int z = 0; z < 6; z++)
		for (int cls = 0; cls < 4; cls++)
			for (int rep = 0; rep < 8; rep++) {
				hevc_sps sps;
				hevc_slice_ent sl[1];
				hevc_filter_info fi;
				tbuf src;

				sps_setup(&sps, sizes[z][0], sizes[z][1], sizes[z][2], 2);
				fi_new(&fi, &sps);
				memset(sl, 0, sizeof(sl));
				sl[0].sao_luma = sl[0].sao_chroma = 1;
				for (int i = 0; i < sps.pic_size_ctb; i++) {
					hevc_sao_ctb *p = &fi.sao[i];

					sao_random_ctb(p, 1);
					for (int c = 0; c < 3; c++) {
						p->type[c] = 2;
						p->eo_class[c] = (uint8_t)cls;
					}
				}
				tbuf_new(&src, sps.pic_w, sps.pic_h);
				if (rep & 1)
					fill_noise(&src);
				else
					fill_content(&src, 6);
				run_sao(&sps, &fi, sl, &src, "edge");
				tbuf_free(&src);
				fi_free(&fi);
			}
}

/* ================================================================================================================
 * boundary strength: hand-built maps
 * ================================================================================================================ */
#define HM_MAXB (32 * 32)

typedef struct {
	hevc_sps sps;
	hevc_pps pps;
	hevc_picmaps m;
	hevc_slice_ent sl[4];
	hevc_mvf mvf[HM_MAXB];
	uint8_t f4[HM_MAXB], qp4[HM_MAXB];
	int16_t cs[64];
} hmap;

static int bs_get(const uint8_t *bs, int n)
{
	return (bs[n >> 2] >> (6 - 2 * (n & 3))) & 3;
}

/* index of a segment in the packed map of a CTB of size S (hevc_rec.h): vertical edge column xr / 8, segment
   yr / 4; horizontal edge row yr / 8, segment xr / 4, after all vertical values */
static int bs_index(int size, int xr, int yr, int ver)
{
	return ver ? (xr >> 3) * (size >> 2) + (yr >> 2) : (size >> 3) * (size >> 2) + (yr >> 3) * (size >> 2) + (xr >> 2);
}

static void set_uni(hevc_mvf *v, int list, int slot, int idx, int mx, int my)
{
	memset(v, 0, sizeof(*v));
	v->pred = (uint8_t)(1 << list);
	v->ref_idx[list] = (int8_t)idx;
	v->ref_idx[!list] = -1;
	v->ref_slot[list] = (int8_t)slot;
	v->ref_slot[!list] = -1;
	v->mv[list][0] = (int16_t)mx;
	v->mv[list][1] = (int16_t)my;
}

static void set_bi(hevc_mvf *v, int s0, int x0, int y0, int s1, int x1, int y1)
{
	memset(v, 0, sizeof(*v));
	v->pred = 3;
	v->ref_idx[0] = 0;
	v->ref_idx[1] = 1;
	v->ref_slot[0] = (int8_t)s0;
	v->ref_slot[1] = (int8_t)s1;
	v->mv[0][0] = (int16_t)x0;
	v->mv[0][1] = (int16_t)y0;
	v->mv[1][0] = (int16_t)x1;
	v->mv[1][1] = (int16_t)y1;
}

/* w x h picture, CTB 1 << log2_ctb, one slice; every block inter (L0, slot 0, zero vector), no edge flags */
static void hm_init(hmap *h, int w, int hgt, int log2_ctb)
{
	memset(h, 0, sizeof(*h));
	sps_setup(&h->sps, w, hgt, log2_ctb, 2);
	h->m.w4 = w / 4;
	h->m.h4 = hgt / 4;
	h->m.mvf = h->mvf;
	h->m.f4 = h->f4;
	h->m.qp4 = h->qp4;
	h->m.ctb_slice = h->cs;
	h->m.slices = h->sl;
	h->sl[0].lf_across_slices = 1;
	for (int i = 0; i < h->m.w4 * h->m.h4; i++) {
		h->f4[i] = HEVC_F4_DECODED;
		set_uni(&h->mvf[i], 0, 0, 0, 0, 0);
	}
}

static uint8_t *hm_f(hmap *h, int x, int y)
{
	return &h->f4[(y >> 2) * h->m.w4 + (x >> 2)];
}

static hevc_mvf *hm_mv(hmap *h, int x, int y)
{
	return &h->mvf[(y >> 2) * h->m.w4 + (x >> 2)];
}

/* BS of the segment whose q0 is luma (x, y), from hevc_bs_ctb of the CTB containing it */
static int hm_bs(hmap *h, int x, int y, int ver)
{
	const int log2 = h->sps.log2_ctb, size = 1 << log2;
	uint8_t bs[64];

	hevc_bs_ctb(&h->sps, &h->pps, &h->m, (y >> log2) * h->sps.pic_w_ctb + (x >> log2), bs);
	compared_bs++;
	return bs_get(bs, bs_index(size, x & (size - 1), y & (size - 1), ver));
}

/* one hand case on the vertical edge q0 = (24, 8) and on the horizontal edge q0 = (20, 24) of a 64x64 picture
   (CTB 16): setup(h, ver, p, q) builds the case with p / q the 4x4 block positions of p0 / q0 */
typedef void (*hcase_fn)(hmap *h, int ver, int px, int py, int qx, int qy);

static void hand(const char *name, hcase_fn fn, int expect)
{
	for (int ver = 0; ver < 2; ver++) {
		hmap *h = malloc(sizeof(*h));
		const int qx = ver ? 24 : 20, qy = ver ? 8 : 24, px = ver ? qx - 4 : qx, py = ver ? qy : qy - 4;
		int got;

		hm_init(h, 64, 64, 4);
		fn(h, ver, px, py, qx, qy);
		got = hm_bs(h, qx, qy, ver);
		EXPECT(got == expect, "BS case '%s' (%s edge): %d, expected %d", name, ver ? "vertical" : "horizontal", got,
		       expect);
		free(h);
	}
}

#define EDGE_PU(ver) ((ver) ? HEVC_F4_PU_L : HEVC_F4_PU_T)
#define EDGE_TU(ver) ((ver) ? HEVC_F4_TU_L : HEVC_F4_TU_T)

static void c_noflag_intra(hmap *h, int ver, int px, int py, int qx, int qy)
{
	(void)ver;
	*hm_f(h, px, py) |= HEVC_F4_INTRA;
	*hm_f(h, qx, qy) |= HEVC_F4_INTRA | (ver ? HEVC_F4_PU_T | HEVC_F4_TU_T : HEVC_F4_PU_L | HEVC_F4_TU_L);
}
static void c_intra_p(hmap *h, int ver, int px, int py, int qx, int qy)
{
	*hm_f(h, px, py) |= HEVC_F4_INTRA;
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static void c_intra_q(hmap *h, int ver, int px, int py, int qx, int qy)
{
	(void)px, (void)py;
	*hm_f(h, qx, qy) |= HEVC_F4_INTRA | EDGE_TU(ver);
}
static void c_cbf_p(hmap *h, int ver, int px, int py, int qx, int qy)
{
	*hm_f(h, px, py) |= HEVC_F4_CBF;
	*hm_f(h, qx, qy) |= EDGE_TU(ver);
}
static void c_cbf_q(hmap *h, int ver, int px, int py, int qx, int qy)
{
	(void)px, (void)py;
	*hm_f(h, qx, qy) |= HEVC_F4_CBF | EDGE_TU(ver) | EDGE_PU(ver);
}
static void c_tu_nocbf(hmap *h, int ver, int px, int py, int qx, int qy)
{
	(void)px, (void)py;
	*hm_f(h, qx, qy) |= EDGE_TU(ver);
}
static void c_pu_in_tu_cbf(hmap *h, int ver, int px, int py, int qx, int qy)
{
	/* a prediction block edge inside one transform block with coefficients: motion rules only */
	*hm_f(h, px, py) |= HEVC_F4_CBF;
	*hm_f(h, qx, qy) |= HEVC_F4_CBF | EDGE_PU(ver);
}
static void c_cu_edge_skip_q(hmap *h, int ver, int px, int py, int qx, int qy)
{
	/* coded CU on the p side, CU without transform tree on the q side flagged only as a coding block edge */
	*hm_f(h, px, py) |= HEVC_F4_CBF;
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static int g_mx, g_my;
static void c_mv(hmap *h, int ver, int px, int py, int qx, int qy)
{
	set_uni(hm_mv(h, px, py), 0, 0, 0, 5, -3);
	set_uni(hm_mv(h, qx, qy), 0, 0, 0, 5 + g_mx, -3 + g_my);
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static void c_refdiff(hmap *h, int ver, int px, int py, int qx, int qy)
{
	set_uni(hm_mv(h, px, py), 0, 0, 0, 7, 7);
	set_uni(hm_mv(h, qx, qy), 0, 1, 1, 7, 7);
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static void c_same_pic_lists(hmap *h, int ver, int px, int py, int qx, int qy)
{
	/* the same picture through list 0 index 0 and list 1 index 1 */
	set_uni(hm_mv(h, px, py), 0, 2, 0, -9, 4);
	set_uni(hm_mv(h, qx, qy), 1, 2, 1, -9 + g_mx, 4 + g_my);
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static void c_uni_bi(hmap *h, int ver, int px, int py, int qx, int qy)
{
	set_uni(hm_mv(h, px, py), 0, 0, 0, 0, 0);
	set_bi(hm_mv(h, qx, qy), 0, 0, 0, 0, 0, 0);
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static int g_case;
static void c_bi2(hmap *h, int ver, int px, int py, int qx, int qy)
{
	/* p: slot 1 (10, 2), slot 2 (-6, 0) */
	set_bi(hm_mv(h, px, py), 1, 10, 2, 2, -6, 0);
	switch (g_case) {
	case 0: set_bi(hm_mv(h, qx, qy), 1, 13, -1, 2, -3, 3); break;    /* same order, all diffs 3 -> 0 */
	case 1: set_bi(hm_mv(h, qx, qy), 1, 14, 2, 2, -6, 0); break;     /* list 0 diff 4 -> 1 */
	case 2: set_bi(hm_mv(h, qx, qy), 1, 10, 2, 2, -6, -4); break;    /* list 1 diff 4 -> 1 */
	case 3: set_bi(hm_mv(h, qx, qy), 2, -6, 0, 1, 10, 2); break;     /* lists swapped, same vectors -> 0 */
	case 4: set_bi(hm_mv(h, qx, qy), 2, -6, 0, 1, 10, 6); break;     /* swapped, slot 1 vector diff 4 -> 1 */
	case 5: set_bi(hm_mv(h, qx, qy), 1, 10, 2, 3, -6, 0); break;     /* other second picture -> 1 */
	default: set_bi(hm_mv(h, qx, qy), 2, 10, 2, 2, -6, 0); break;    /* q: slot 2 twice -> different pictures, 1 */
	}
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}
static void c_twice(hmap *h, int ver, int px, int py, int qx, int qy)
{
	/* p: slot 3 twice, vectors A = (0, 0), B = (16, 0) */
	set_bi(hm_mv(h, px, py), 3, 0, 0, 3, 16, 0);
	switch (g_case) {
	case 0: set_bi(hm_mv(h, qx, qy), 3, 0, 0, 3, 16, 0); break;      /* equal -> 0 */
	case 1: set_bi(hm_mv(h, qx, qy), 3, 16, 0, 3, 0, 0); break;      /* swapped: straight far, cross equal -> 0 */
	case 2: set_bi(hm_mv(h, qx, qy), 3, 0, 8, 3, 16, 8); break;      /* both pairings far -> 1 */
	case 3: set_bi(hm_mv(h, qx, qy), 3, 0, 0, 3, 16, 4); break;      /* straight: L1 far; cross far -> 1 */
	case 4: set_bi(hm_mv(h, qx, qy), 3, 1, 1, 3, 15, 1); break;      /* straight near -> 0 */
	case 5: set_bi(hm_mv(h, qx, qy), 3, 15, 3, 3, 3, -3); break;     /* straight far, cross near (diffs 3) -> 0 */
	default: set_bi(hm_mv(h, qx, qy), 3, 0, 0, 4, 16, 0); break;     /* q uses another picture -> 1 */
	}
	*hm_f(h, qx, qy) |= EDGE_PU(ver);
}

static void test_bs_hand_cases(void)
{
	static const int mv_cases[8][3] = { { 3, 0, 0 }, { 4, 0, 1 }, { 0, 4, 1 }, { -4, 0, 1 }, { 0, -3, 0 },
		                                { 3, -3, 0 }, { -3, 3, 0 }, { 0, -4, 1 } };
	static const int bi2_expect[7] = { 0, 1, 1, 0, 1, 1, 1 };
	static const int twice_expect[7] = { 0, 0, 1, 1, 0, 0, 1 };

	hand("edge flag of neither kind, intra both", c_noflag_intra, 0);
	hand("intra on the p side", c_intra_p, 2);
	hand("intra on the q side", c_intra_q, 2);
	hand("transform edge, coefficients on p", c_cbf_p, 1);
	hand("transform edge, coefficients on q", c_cbf_q, 1);
	hand("transform edge, no coefficients, equal motion", c_tu_nocbf, 0);
	hand("prediction edge inside a coded transform block", c_pu_in_tu_cbf, 0);
	hand("coding block edge to a CU without transform tree", c_cu_edge_skip_q, 1);
	for (int i = 0; i < 8; i++) {
		char name[64];

		g_mx = mv_cases[i][0];
		g_my = mv_cases[i][1];
		snprintf(name, sizeof(name), "one vector each, difference (%d, %d)", g_mx, g_my);
		hand(name, c_mv, mv_cases[i][2]);
		snprintf(name, sizeof(name), "same picture via list 1, difference (%d, %d)", g_mx, g_my);
		hand(name, c_same_pic_lists, mv_cases[i][2]);
	}
	hand("different reference pictures, equal vectors", c_refdiff, 1);
	hand("one vector against two", c_uni_bi, 1);
	for (g_case = 0; g_case < 7; g_case++) {
		char name[64];

		snprintf(name, sizeof(name), "two pictures, case %d", g_case);
		hand(name, c_bi2, bi2_expect[g_case]);
		snprintf(name, sizeof(name), "same picture twice, case %d", g_case);
		hand(name, c_twice, twice_expect[g_case]);
	}
}

/* every block intra with every edge flag: BS 2 wherever an edge may be filtered */
static void hm_all_intra(hmap *h)
{
	for (int i = 0; i < h->m.w4 * h->m.h4; i++)
		h->f4[i] = HEVC_F4_DECODED | HEVC_F4_INTRA | HEVC_F4_TU_L | HEVC_F4_TU_T | HEVC_F4_PU_L | HEVC_F4_PU_T;
}

/* expected value of every segment of CTB ctb: fn(x, y, ver) for segments inside the picture, else 0 */
typedef int (*seg_rule)(const hmap *h, int x, int y, int ver);

static void check_ctb(hmap *h, int ctb, seg_rule rule, const char *name)
{
	const int log2 = h->sps.log2_ctb, size = 1 << log2;
	const int xc = (ctb % h->sps.pic_w_ctb) << log2, yc = (ctb / h->sps.pic_w_ctb) << log2;
	uint8_t bs[64];

	memset(bs, 0xEE, sizeof(bs));
	hevc_bs_ctb(&h->sps, &h->pps, &h->m, ctb, bs);
	for (int ver = 0; ver < 2; ver++)
		for (int a = 0; a < size; a += 8)
			for (int b = 0; b < size; b += 4) {
				const int xr = ver ? a : b, yr = ver ? b : a, x = xc + xr, y = yc + yr;
				const int in = x < h->sps.pic_w && y < h->sps.pic_h;
				const int want = in ? rule(h, x, y, ver) : 0, got = bs_get(bs, bs_index(size, xr, yr, ver));

				compared_bs++;
				EXPECT(got == want, "BS %s: CTB %d %s edge q0 (%d, %d): %d, expected %d", name, ctb,
				       ver ? "vertical" : "horizontal", x, y, got, want);
			}
	for (int i = (int)hevc_rec_bs_bytes(log2); i < 64; i++)
		EXPECT(bs[i] == 0xEE, "BS %s: CTB %d wrote byte %d beyond its map", name, ctb, i);
}

/* SliceAddrRs of the CTB containing luma (x, y) */
static uint32_t hm_slice_addr(const hmap *h, int x, int y)
{
	return h->sl[h->cs[(y >> h->sps.log2_ctb) * h->sps.pic_w_ctb + (x >> h->sps.log2_ctb)]].slice_addr_rs;
}

static const hevc_slice_ent *hm_slice(const hmap *h, int x, int y)
{
	return &h->sl[h->cs[(y >> h->sps.log2_ctb) * h->sps.pic_w_ctb + (x >> h->sps.log2_ctb)]];
}

/* all intra: 2 unless at the picture edge, in a slice with deblocking off, or at the left / top boundary of a
   slice with lf_across_slices 0 (the q side's slice) */
static int rule_intra_slices(const hmap *h, int x, int y, int ver)
{
	const int xp = ver ? x - 1 : x, yp = ver ? y : y - 1;
	const hevc_slice_ent *sq = hm_slice(h, x, y);

	if (xp < 0 || yp < 0 || sq->deblocking_disabled)
		return 0;
	if (hm_slice_addr(h, xp, yp) != sq->slice_addr_rs && !sq->lf_across_slices)
		return 0;
	return 2;
}

static void test_bs_slices_and_edges(void)
{
	hmap *h = malloc(sizeof(*h));

	/* 64x64, CTB 16 (4 x 4 CTBs): slice 0 = CTBs 0..5, slice 1 = CTBs 6..15 */
	for (int variant = 0; variant < 8; variant++) {
		hm_init(h, 64, 64, 4);
		hm_all_intra(h);
		memset(h->sl, 0, sizeof(h->sl));
		h->sl[0].slice_addr_rs = 0;
		h->sl[0].segment_addr = 0;
		h->sl[1].slice_addr_rs = 6;
		h->sl[1].segment_addr = 6;
		for (int i = 0; i < 16; i++)
			h->cs[i] = (int16_t)(i < 6 ? 0 : 1);
		h->sl[0].lf_across_slices = (uint8_t)(variant & 1);
		h->sl[1].lf_across_slices = (uint8_t)((variant >> 1) & 1);
		if (variant == 4)
			h->sl[1].deblocking_disabled = 1;        /* q side off: every edge of CTBs 6..15 is 0 */
		if (variant == 5)
			h->sl[0].deblocking_disabled = 1;        /* p side off: the boundary is still filtered from slice 1 */
		if (variant >= 6) {
			/* CTBs 10..15 form a dependent slice segment of slice 1: no slice boundary between 6 and 10 */
			h->sl[2] = h->sl[1];
			h->sl[2].segment_addr = 10;
			for (int i = 10; i < 16; i++)
				h->cs[i] = 2;
			if (variant == 7)
				h->sl[0].lf_across_slices = h->sl[1].lf_across_slices = h->sl[2].lf_across_slices = 0;
		}
		for (int ctb = 0; ctb < 16; ctb++) {
			char name[48];

			snprintf(name, sizeof(name), "slices variant %d", variant);
			check_ctb(h, ctb, rule_intra_slices, name);
		}
	}
	/* partial CTBs: 40x24 with CTB 16, 72x40 with CTB 64, 24x8 with CTB 32 */
	{
		static const int geo[3][3] = { { 40, 24, 4 }, { 72, 40, 6 }, { 24, 8, 5 } };

		for (int g = 0; g < 3; g++) {
			hm_init(h, geo[g][0], geo[g][1], geo[g][2]);
			hm_all_intra(h);
			for (int ctb = 0; ctb < h->sps.pic_size_ctb; ctb++)
				check_ctb(h, ctb, rule_intra_slices, "partial CTB");
		}
	}
	free(h);
}

/* exact bytes of the packed map (hevc_rec.h: 2 bits per value, first value in bits 7..6, vertical edges first) */
static void test_bs_packing(void)
{
	hmap *h = malloc(sizeof(*h));
	uint8_t bs[64];

	/* 32x32, CTB 16, every block intra, edges only at x, y = 0, 16 (16x16 CUs) */
	hm_init(h, 32, 32, 4);
	for (int y = 0; y < 32; y += 4)
		for (int x = 0; x < 32; x += 4)
			*hm_f(h, x, y) = (uint8_t)(HEVC_F4_DECODED | HEVC_F4_INTRA |
			                           ((x & 15) ? 0 : HEVC_F4_TU_L | HEVC_F4_PU_L) |
			                           ((y & 15) ? 0 : HEVC_F4_TU_T | HEVC_F4_PU_T));
	{
		static const uint8_t want[4][4] = { { 0, 0, 0, 0 }, { 0xAA, 0, 0, 0 }, { 0, 0, 0xAA, 0 },
			                                { 0xAA, 0, 0xAA, 0 } };

		for (int ctb = 0; ctb < 4; ctb++) {
			hevc_bs_ctb(&h->sps, &h->pps, &h->m, ctb, bs);
			compared_bs++;
			EXPECT(!memcmp(bs, want[ctb], 4), "BS packing CTB %d: %02x %02x %02x %02x", ctb, bs[0], bs[1], bs[2],
			       bs[3]);
		}
	}
	/* 64x32, CTB 32: the vertical edge x = 8 of CTB 0 with BS 2 1 0 2 1 1 0 0 down its 8 segments */
	hm_init(h, 64, 32, 5);
	*hm_f(h, 4, 0) |= HEVC_F4_INTRA;                 /* segment 0: intra p */
	*hm_f(h, 8, 0) |= HEVC_F4_PU_L;
	*hm_f(h, 8, 4) |= HEVC_F4_TU_L | HEVC_F4_CBF;    /* segment 1: coefficients */
	*hm_f(h, 8, 8) |= HEVC_F4_PU_L;                  /* segment 2: equal motion */
	*hm_f(h, 8, 12) |= HEVC_F4_PU_L | HEVC_F4_INTRA; /* segment 3: intra q */
	*hm_f(h, 8, 16) |= HEVC_F4_PU_L;                 /* segment 4: other picture */
	set_uni(hm_mv(h, 8, 16), 0, 1, 1, 0, 0);
	*hm_f(h, 8, 20) |= HEVC_F4_PU_L;                 /* segment 5: vector difference 4 */
	set_uni(hm_mv(h, 8, 20), 0, 0, 0, 0, 4);
	set_uni(hm_mv(h, 8, 24), 0, 0, 0, 40, 4);        /* segment 6: no edge flag */
	*hm_f(h, 8, 28) |= HEVC_F4_PU_L;                 /* segment 7: difference 3 */
	set_uni(hm_mv(h, 8, 28), 0, 0, 0, 3, -3);
	hevc_bs_ctb(&h->sps, &h->pps, &h->m, 0, bs);
	compared_bs++;
	{
		uint8_t want[16];

		memset(want, 0, sizeof(want));
		want[2] = 0x92;                              /* 10 01 00 10 */
		want[3] = 0x50;                              /* 01 01 00 00 */
		EXPECT(!memcmp(bs, want, 16), "BS packing CTB 32: bytes 2, 3 = %02x %02x, expected 92 50", bs[2], bs[3]);
	}
	free(h);
}

/* ================================================================================================================
 * boundary strength: random coding trees against a transcription of 8.7.2 per coding unit
 * ================================================================================================================ */
#define G_MAXW 128
#define G_MAXH 128
#define G_MAXB ((G_MAXW / 4) * (G_MAXH / 4))

typedef struct {
	int x, y, log2, pred, part;                      /* pred: 0 MODE_INTRA, 1 MODE_INTER, 2 MODE_SKIP */
	int tree;                                        /* a transform tree was coded */
	int pb0, npb, tb0, ntb;
} gcu;

typedef struct {
	int x, y, w, h;
	int pf[2], ref[2], idx[2], mv[2][2];             /* predFlagLX, the reference picture (slot), refIdxLX, mvLX */
} gpb;

typedef struct {
	int x, y, log2, cbf, inferred;                   /* inferred: leaf of a CU without transform tree */
} gtb;

typedef struct {
	hevc_sps sps;
	int max_tb, inter_split;
	gcu cu[G_MAXB];
	gpb pb[G_MAXB];
	gtb tb[G_MAXB];
	int ncu, npb, ntb;
	int16_t cu4[G_MAXB], pb4[G_MAXB], tb4[G_MAXB];
	gpb pal[8];
	hevc_slice_ent sl[8];
	int16_t ctb_slice[64];
} gpic;

static struct {
	long intra, cbf, nmv, refs, uni_far, bi_far, twice_far, twice_one_cond, zero, slice_edge, disabled_cu, pu_in_tu;
} cb;

static void g_random_motion(gpb *p)
{
	const int dir = rr(1, 3);

	for (int l = 0; l < 2; l++) {
		p->pf[l] = (dir >> l) & 1;
		p->ref[l] = rr(0, 3);
		p->idx[l] = rr(0, 3);
		for (int c = 0; c < 2; c++)
			p->mv[l][c] = chance(90) ? rr(-8, 8) : rr(-2000, 2000);
	}
	if (dir == 3 && chance(30))
		p->ref[1] = p->ref[0];                       /* the same picture twice */
}

static void g_motion(gpic *g, gpb *p)
{
	if (chance(75)) {
		const gpb *s = &g->pal[rr(0, 7)];

		memcpy(p->pf, s->pf, sizeof(p->pf));
		memcpy(p->ref, s->ref, sizeof(p->ref));
		memcpy(p->idx, s->idx, sizeof(p->idx));
		memcpy(p->mv, s->mv, sizeof(p->mv));
		if (chance(50))
			p->mv[rr(0, 1)][rr(0, 1)] += rr(-5, 5);
		if (chance(10))
			p->ref[rr(0, 1)] = rr(0, 3);
	} else
		g_random_motion(p);
}

static void g_add_pb(gpic *g, gcu *c, int x, int y, int w, int h, const gpb *copy)
{
	gpb *p = &g->pb[g->npb++];

	memset(p, 0, sizeof(*p));
	if (c->pred != 0) {
		if (copy && chance(30))
			*p = *copy;                              /* a neighbouring PB with the same motion */
		else
			g_motion(g, p);
	}
	p->x = x;
	p->y = y;
	p->w = w;
	p->h = h;
	c->npb++;
}

static void g_tb(gpic *g, gcu *c, int x, int y, int log2, int depth)
{
	int split;

	if (log2 > g->max_tb)
		split = 1;                                   /* inferred: log2TrafoSize > MaxTbLog2SizeY */
	else if (!c->tree)
		split = 0;
	else if (c->pred == 0 && c->part == HEVC_PART_NxN && depth == 0)
		split = 1;                                   /* IntraSplitFlag */
	else if (g->inter_split && c->pred == 1 && c->part != HEVC_PART_2Nx2N && depth == 0)
		split = 1;                                   /* interSplitFlag */
	else
		split = log2 > 2 && chance(35);
	if (split) {
		const int h = 1 << (log2 - 1);

		g_tb(g, c, x, y, log2 - 1, depth + 1);
		g_tb(g, c, x + h, y, log2 - 1, depth + 1);
		g_tb(g, c, x, y + h, log2 - 1, depth + 1);
		g_tb(g, c, x + h, y + h, log2 - 1, depth + 1);
		return;
	}
	g->tb[g->ntb].x = x;
	g->tb[g->ntb].y = y;
	g->tb[g->ntb].log2 = log2;
	g->tb[g->ntb].cbf = c->tree ? chance(50) : 0;
	g->tb[g->ntb].inferred = !c->tree;
	g->ntb++;
	c->ntb++;
}

static void g_cu(gpic *g, int x, int y, int log2)
{
	const int s = 1 << log2;
	gcu *c;

	if (x >= g->sps.pic_w || y >= g->sps.pic_h)
		return;
	if (log2 > 3 && (x + s > g->sps.pic_w || y + s > g->sps.pic_h || chance(45))) {
		const int h = s >> 1;

		g_cu(g, x, y, log2 - 1);
		g_cu(g, x + h, y, log2 - 1);
		g_cu(g, x, y + h, log2 - 1);
		g_cu(g, x + h, y + h, log2 - 1);
		return;
	}
	c = &g->cu[g->ncu++];
	memset(c, 0, sizeof(*c));
	c->x = x;
	c->y = y;
	c->log2 = log2;
	c->pred = rr(0, 99) < 30 ? 0 : (chance(70) ? 1 : 2);
	if (c->pred == 0)
		c->part = (log2 == 3 && chance(50)) ? HEVC_PART_NxN : HEVC_PART_2Nx2N;
	else if (c->pred == 2)
		c->part = HEVC_PART_2Nx2N;
	else
		c->part = log2 == 3 ? rr(0, 2) : rr(0, 7);
	c->tree = c->pred == 0 || (c->pred == 1 && chance(70));
	c->pb0 = g->npb;
	{
		const int q = s / 4, hh = s / 2;
		const gpb *first;

		switch (c->part) {
		case HEVC_PART_2Nx2N: g_add_pb(g, c, x, y, s, s, NULL); break;
		case HEVC_PART_2NxN: g_add_pb(g, c, x, y, s, hh, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x, y + hh, s, hh, first); break;
		case HEVC_PART_Nx2N: g_add_pb(g, c, x, y, hh, s, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x + hh, y, hh, s, first); break;
		case HEVC_PART_NxN: g_add_pb(g, c, x, y, hh, hh, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x + hh, y, hh, hh, first); g_add_pb(g, c, x, y + hh, hh, hh, first);
			g_add_pb(g, c, x + hh, y + hh, hh, hh, first); break;
		case HEVC_PART_2NxnU: g_add_pb(g, c, x, y, s, q, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x, y + q, s, s - q, first); break;
		case HEVC_PART_2NxnD: g_add_pb(g, c, x, y, s, s - q, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x, y + s - q, s, q, first); break;
		case HEVC_PART_nLx2N: g_add_pb(g, c, x, y, q, s, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x + q, y, s - q, s, first); break;
		default: g_add_pb(g, c, x, y, s - q, s, NULL); first = &g->pb[g->npb - 1];
			g_add_pb(g, c, x + s - q, y, q, s, first); break;
		}
	}
	c->tb0 = g->ntb;
	g_tb(g, c, x, y, log2, 0);
}

/* the coding tree of a whole picture, and the per-4x4 indices of CU, PB and TB */
static void g_build(gpic *g)
{
	const int w4 = g->sps.pic_w / 4, h4 = g->sps.pic_h / 4, log2 = g->sps.log2_ctb;

	g->ncu = g->npb = g->ntb = 0;
	g->max_tb = rr(3, log2 < 5 ? log2 : 5);
	g->inter_split = chance(30);
	for (int i = 0; i < 8; i++)
		g_random_motion(&g->pal[i]);
	for (int ry = 0; ry < g->sps.pic_h_ctb; ry++)
		for (int rx = 0; rx < g->sps.pic_w_ctb; rx++)
			g_cu(g, rx << log2, ry << log2, log2);
	for (int i = 0; i < w4 * h4; i++)
		g->tb4[i] = -1;
	for (int i = 0; i < g->ncu; i++) {
		const gcu *c = &g->cu[i];

		for (int y = c->y; y < c->y + (1 << c->log2); y += 4)
			for (int x = c->x; x < c->x + (1 << c->log2); x += 4)
				g->cu4[(y >> 2) * w4 + (x >> 2)] = (int16_t)i;
		for (int j = c->pb0; j < c->pb0 + c->npb; j++)
			for (int y = g->pb[j].y; y < g->pb[j].y + g->pb[j].h; y += 4)
				for (int x = g->pb[j].x; x < g->pb[j].x + g->pb[j].w; x += 4)
					g->pb4[(y >> 2) * w4 + (x >> 2)] = (int16_t)j;
		for (int j = c->tb0; j < c->tb0 + c->ntb; j++)
			for (int y = g->tb[j].y; y < g->tb[j].y + (1 << g->tb[j].log2); y += 4)
				for (int x = g->tb[j].x; x < g->tb[j].x + (1 << g->tb[j].log2); x += 4)
					g->tb4[(y >> 2) * w4 + (x >> 2)] = (int16_t)j;
	}
}

/* the maps a parser writes for this tree. variant 1: TU flags only inside coded transform trees (a CU without
   transform tree shows its edges as coding block edges only) */
static void g_maps(const gpic *g, int variant, uint8_t *f4, hevc_mvf *mvf)
{
	const int w4 = g->sps.pic_w / 4, h4 = g->sps.pic_h / 4;

	memset(f4, 0, (size_t)w4 * (size_t)h4);
	memset(mvf, 0, sizeof(*mvf) * (size_t)w4 * (size_t)h4);
	for (int i = 0; i < w4 * h4; i++) {
		const gcu *c = &g->cu[g->cu4[i]];
		const gpb *p = &g->pb[g->pb4[i]];

		f4[i] = (uint8_t)(HEVC_F4_DECODED | (c->pred == 0 ? HEVC_F4_INTRA : 0) |
		                  (g->tb4[i] >= 0 && g->tb[g->tb4[i]].cbf ? HEVC_F4_CBF : 0) | (chance(5) ? HEVC_F4_NOFILT : 0));
		mvf[i].ref_idx[0] = mvf[i].ref_idx[1] = -1;
		mvf[i].ref_slot[0] = mvf[i].ref_slot[1] = -1;
		if (c->pred != 0)
			for (int l = 0; l < 2; l++)
				if (p->pf[l]) {
					mvf[i].pred |= (uint8_t)(1 << l);
					mvf[i].ref_idx[l] = (int8_t)p->idx[l];
					mvf[i].ref_slot[l] = (int8_t)p->ref[l];
					mvf[i].mv[l][0] = (int16_t)p->mv[l][0];
					mvf[i].mv[l][1] = (int16_t)p->mv[l][1];
				}
	}
	for (int j = 0; j < g->ntb; j++) {
		const gtb *t = &g->tb[j];

		if (variant == 1 && t->inferred)
			continue;
		for (int k = 0; k < (1 << t->log2); k += 4) {
			f4[((t->y + k) >> 2) * w4 + (t->x >> 2)] |= HEVC_F4_TU_L;
			f4[(t->y >> 2) * w4 + ((t->x + k) >> 2)] |= HEVC_F4_TU_T;
		}
	}
	for (int j = 0; j < g->npb; j++) {
		const gpb *p = &g->pb[j];

		for (int k = 0; k < p->h; k += 4)
			f4[((p->y + k) >> 2) * w4 + (p->x >> 2)] |= HEVC_F4_PU_L;
		for (int k = 0; k < p->w; k += 4)
			f4[(p->y >> 2) * w4 + ((p->x + k) >> 2)] |= HEVC_F4_PU_T;
	}
}

static int far4(const int a[2], const int b[2])
{
	return Abs(a[0] - b[0]) >= 4 || Abs(a[1] - b[1]) >= 4;
}

/* 8.7.2.4 after the intra and transform coefficient conditions: the prediction blocks P (containing p0) and Q */
static int R_motion_bS(const gpb *P, const gpb *Q)
{
	const int nP = P->pf[0] + P->pf[1], nQ = Q->pf[0] + Q->pf[1];   /* number of motion vectors (NOTE 2) */
	int rP[2], rQ[2], a = 0, b = 0;
	const int *mP[2], *mQ[2];

	for (int l = 0; l < 2; l++) {
		if (P->pf[l]) {
			rP[a] = P->ref[l];
			mP[a++] = P->mv[l];
		}
		if (Q->pf[l]) {
			rQ[b] = Q->ref[l];
			mQ[b++] = Q->mv[l];
		}
	}
	if (nP != nQ) {
		cb.nmv++;
		return 1;
	}
	/* "different reference pictures": the pictures referenced, regardless of list and index (NOTE 1) */
	if ((nP == 1 && rP[0] != rQ[0]) ||
	    (nP == 2 && !((rP[0] == rQ[0] && rP[1] == rQ[1]) || (rP[0] == rQ[1] && rP[1] == rQ[0])))) {
		cb.refs++;
		return 1;
	}
	if (nP == 1) {
		cb.uni_far += far4(mP[0], mQ[0]);
		return far4(mP[0], mQ[0]);
	}
	if (rP[0] != rP[1]) {
		/* two different pictures: the vectors that refer to the same picture are compared */
		for (int i = 0; i < 2; i++)
			if (far4(mP[i], mQ[rQ[0] == rP[i] ? 0 : 1])) {
				cb.bi_far++;
				return 1;
			}
		return 0;
	}
	{
		/* both vectors of each block for the same picture: list 0 with list 0 / list 1 with list 1, and crosswise */
		const int c1 = far4(P->mv[0], Q->mv[0]) || far4(P->mv[1], Q->mv[1]);
		const int c2 = far4(P->mv[0], Q->mv[1]) || far4(P->mv[1], Q->mv[0]);

		cb.twice_far += c1 && c2;
		cb.twice_one_cond += c1 != c2;
		return c1 && c2;
	}
}

/* 8.7.2 per coding unit (filterEdgeFlag, 8.7.2.2, 8.7.2.3, 8.7.2.4) -> expected bS of every luma segment */
static void R_bs_picture(const gpic *g, uint8_t *expV, uint8_t *expH)
{
	static uint8_t edgeFlags[64][64], tbEdge[64][64];   /* [x][y] within the coding block */
	const int W = g->sps.pic_w, H = g->sps.pic_h, w4 = W / 4, w8 = W / 8, log2c = g->sps.log2_ctb;

	memset(expV, 0, (size_t)(H / 4) * (size_t)w8);
	memset(expH, 0, (size_t)(H / 8) * (size_t)w4);
	for (int i = 0; i < g->ncu; i++) {
		const gcu *cu = &g->cu[i];
		const int xCb = cu->x, yCb = cu->y, log2CbSize = cu->log2, nCbS = 1 << log2CbSize;
		const hevc_slice_ent *sl = &g->sl[g->ctb_slice[(yCb >> log2c) * g->sps.pic_w_ctb + (xCb >> log2c)]];

		if (sl->deblocking_disabled) {
			cb.disabled_cu++;
			continue;                                /* slice_deblocking_filter_disabled_flag 1 */
		}
		for (int ver = 1; ver >= 0; ver--) {
			int filterEdgeFlag = 1;

			if (ver ? xCb == 0 : yCb == 0)
				filterEdgeFlag = 0;                  /* the left / top edge of the picture */
			else {
				const int xn = ver ? xCb - 1 : xCb, yn = ver ? yCb : yCb - 1;
				const hevc_slice_ent *sn = &g->sl[g->ctb_slice[(yn >> log2c) * g->sps.pic_w_ctb + (xn >> log2c)]];

				if (sn->slice_addr_rs != sl->slice_addr_rs && sl->lf_across_slices == 0) {
					filterEdgeFlag = 0;              /* the left / upper boundary of the slice */
					cb.slice_edge++;
				}
			}
			memset(edgeFlags, 0, sizeof(edgeFlags));
			memset(tbEdge, 0, sizeof(tbEdge));
			/* 8.7.2.2: the leaves of the transform tree (or the inferred one of a CU without tree) */
			for (int j = cu->tb0; j < cu->tb0 + cu->ntb; j++) {
				const int xB0 = g->tb[j].x - xCb, yB0 = g->tb[j].y - yCb, n = 1 << g->tb[j].log2;

				for (int k = 0; k < n; k++) {
					if (ver) {
						edgeFlags[xB0][yB0 + k] = (uint8_t)(xB0 == 0 ? filterEdgeFlag : 1);
						tbEdge[xB0][yB0 + k] = 1;
					} else {
						edgeFlags[xB0 + k][yB0] = (uint8_t)(yB0 == 0 ? filterEdgeFlag : 1);
						tbEdge[xB0 + k][yB0] = 1;
					}
				}
			}
			/* 8.7.2.3 */
			for (int k = 0; k < nCbS; k++) {
				if (ver) {
					if (cu->part == HEVC_PART_Nx2N || cu->part == HEVC_PART_NxN)
						edgeFlags[nCbS / 2][k] = 1;
					else if (cu->part == HEVC_PART_nLx2N)
						edgeFlags[nCbS / 4][k] = 1;
					else if (cu->part == HEVC_PART_nRx2N)
						edgeFlags[nCbS * 3 / 4][k] = 1;
				} else {
					if (cu->part == HEVC_PART_2NxN || cu->part == HEVC_PART_NxN)
						edgeFlags[k][nCbS / 2] = 1;
					else if (cu->part == HEVC_PART_2NxnU)
						edgeFlags[k][nCbS / 4] = 1;
					else if (cu->part == HEVC_PART_2NxnD)
						edgeFlags[k][nCbS * 3 / 4] = 1;
				}
			}
			/* 8.7.2.4 */
			{
				const int xN = ver ? (1 << (log2CbSize - 3)) - 1 : (1 << (log2CbSize - 2)) - 1;
				const int yN = ver ? (1 << (log2CbSize - 2)) - 1 : (1 << (log2CbSize - 3)) - 1;

				for (int xi = 0; xi <= xN; xi++)
					for (int yj = 0; yj <= yN; yj++) {
						const int xDi = ver ? xi << 3 : xi << 2, yDj = ver ? yj << 2 : yj << 3;
						const int xq = xCb + xDi, yq = yCb + yDj, xp = ver ? xq - 1 : xq, yp = ver ? yq : yq - 1;
						int bS;

						if (edgeFlags[xDi][yDj] == 0)
							bS = 0;
						else {
							const int bp = (yp >> 2) * w4 + (xp >> 2), bq = (yq >> 2) * w4 + (xq >> 2);
							const gcu *cp = &g->cu[g->cu4[bp]], *cq = &g->cu[g->cu4[bq]];
							const int cbfp = g->tb4[bp] >= 0 && g->tb[g->tb4[bp]].cbf;
							const int cbfq = g->tb4[bq] >= 0 && g->tb[g->tb4[bq]].cbf;

							if (cp->pred == 0 || cq->pred == 0) {
								bS = 2;
								cb.intra++;
							} else if (tbEdge[xDi][yDj] && (cbfp || cbfq)) {
								bS = 1;
								cb.cbf++;
							} else {
								cb.pu_in_tu += !tbEdge[xDi][yDj] && cbfp && cbfq;
								bS = R_motion_bS(&g->pb[g->pb4[bp]], &g->pb[g->pb4[bq]]);
							}
						}
						cb.zero += bS == 0;
						if (ver)
							expV[(yq >> 2) * w8 + (xq >> 3)] = (uint8_t)bS;
						else
							expH[(yq >> 3) * w4 + (xq >> 2)] = (uint8_t)bS;
					}
			}
		}
	}
}

static void test_bs_random(int n)
{
	gpic *g = malloc(sizeof(*g));
	uint8_t *f4full = malloc(G_MAXB), *f4 = malloc(G_MAXB), *qp4 = calloc(G_MAXB, 1);
	hevc_mvf *mvfull = malloc(sizeof(hevc_mvf) * G_MAXB), *mvf = malloc(sizeof(hevc_mvf) * G_MAXB);
	uint8_t *expV = malloc(G_MAXB), *expH = malloc(G_MAXB);

	for (int t = 0; t < n; t++) {
		const int log2 = rr(4, 6);
		hevc_picmaps m;
		int nsl, w4, h4;

		sps_setup(&g->sps, 8 * rr(1, G_MAXW / 8), 8 * rr(1, G_MAXH / 8), log2, 2);
		w4 = g->sps.pic_w / 4;
		h4 = g->sps.pic_h / 4;
		g_build(g);
		nsl = make_slices(g->sl, g->ctb_slice, g->sps.pic_size_ctb, 5, 15);
		for (int i = 0; i < nsl; i++) {
			g->sl[i].lf_across_slices = (uint8_t)chance(50);
			g->sl[i].deblocking_disabled = (uint8_t)chance(15);
		}
		inherit_slices(g->sl, nsl);
		R_bs_picture(g, expV, expH);
		for (int variant = 0; variant < 2; variant++) {
			int16_t cs[64];

			g_maps(g, variant, f4full, mvfull);
			/* the parser's view: CTB after CTB, later CTBs not decoded yet */
			memset(f4, 0, (size_t)w4 * (size_t)h4);
			memset(mvf, 0, sizeof(hevc_mvf) * (size_t)w4 * (size_t)h4);
			for (int i = 0; i < g->sps.pic_size_ctb; i++)
				cs[i] = -1;
			m.w4 = w4;
			m.h4 = h4;
			m.mvf = mvf;
			m.f4 = f4;
			m.qp4 = qp4;
			m.ctb_slice = cs;
			m.slices = g->sl;
			for (int ctb = 0; ctb < g->sps.pic_size_ctb; ctb++) {
				const int size = 1 << log2, xc = (ctb % g->sps.pic_w_ctb) << log2, yc = (ctb / g->sps.pic_w_ctb) << log2;
				uint8_t bs[64];

				for (int y = yc; y < yc + size && y < g->sps.pic_h; y += 4)
					for (int x = xc; x < xc + size && x < g->sps.pic_w; x += 4) {
						f4[(y >> 2) * w4 + (x >> 2)] = f4full[(y >> 2) * w4 + (x >> 2)];
						mvf[(y >> 2) * w4 + (x >> 2)] = mvfull[(y >> 2) * w4 + (x >> 2)];
					}
				cs[ctb] = g->ctb_slice[ctb];
				hevc_bs_ctb(&g->sps, NULL, &m, ctb, bs);
				for (int ver = 0; ver < 2; ver++)
					for (int a = 0; a < size; a += 8)
						for (int b = 0; b < size; b += 4) {
							const int xr = ver ? a : b, yr = ver ? b : a, x = xc + xr, y = yc + yr;
							const int in = x < g->sps.pic_w && y < g->sps.pic_h;
							const int want = !in ? 0 : ver ? expV[(y >> 2) * (g->sps.pic_w / 8) + (x >> 3)]
							                                : expH[(y >> 3) * w4 + (x >> 2)];
							const int got = bs_get(bs, bs_index(size, xr, yr, ver));

							compared_bs++;
							EXPECT(got == want, "BS random %d variant %d (%dx%d CTB %d): %s edge q0 (%d, %d): %d, "
							       "expected %d", t, variant, g->sps.pic_w, g->sps.pic_h, size,
							       ver ? "vertical" : "horizontal", x, y, got, want);
						}
			}
		}
	}
	free(g);
	free(f4full);
	free(f4);
	free(qp4);
	free(mvfull);
	free(mvf);
	free(expV);
	free(expH);
}

/* ================================================================================================================ */
static void need(long count, const char *what)
{
	EXPECT(count > 0, "coverage: %s never happened", what);
}

int main(void)
{
	test_bs_hand_cases();
	test_bs_slices_and_edges();
	test_bs_packing();
	test_bs_random(1500);
	test_deblock_all_qp();
	test_deblock_random(1500);
	test_sao_bands();
	test_sao_edges();
	test_sao_random(1500);

	/* every branch of the clauses was taken */
	need(cb.intra, "BS 2 (intra)");
	need(cb.cbf, "BS 1 (transform edge with coefficients)");
	need(cb.nmv, "BS 1 (different number of motion vectors)");
	need(cb.refs, "BS 1 (different reference pictures)");
	need(cb.uni_far, "BS 1 (one vector each, difference >= 4)");
	need(cb.bi_far, "BS 1 (two pictures, difference >= 4)");
	need(cb.twice_far, "BS 1 (same picture twice, both conditions)");
	need(cb.twice_one_cond, "BS 0 (same picture twice, one condition only)");
	need(cb.zero, "BS 0");
	need(cb.slice_edge, "filterEdgeFlag 0 at a slice boundary");
	need(cb.disabled_cu, "CU of a slice with deblocking disabled");
	need(cb.pu_in_tu, "prediction edge inside a coded transform block");
	need(cd.dE[0], "luma dE 0");
	need(cd.dE[1], "luma dE 1 (normal filter)");
	need(cd.dE[2], "luma dE 2 (strong filter)");
	for (int i = 0; i < 4; i++)
		need(cd.dEpq[i], "luma normal filter with each dEp / dEq combination");
	need(cd.big_delta, "luma abs(delta) >= 10 * tC");
	need(cd.clip1_normal, "luma Clip1 in the normal filter");
	need(cd.nofilt_p_only, "no-filter samples on the p side only");
	need(cd.nofilt_q_only, "no-filter samples on the q side only");
	need(cd.beta_q_lo, "beta Q below 0 before Clip3");
	need(cd.beta_q_hi, "beta Q above 51 before Clip3");
	need(cd.tc_q_lo, "tC Q below 0 before Clip3");
	need(cd.tc_q_hi, "tC Q above 53 before Clip3");
	need(cd.chroma_seg, "chroma edges");
	need(cd.chroma_moved, "chroma samples changed");
	need(cd.chroma_nofilt, "chroma no-filter samples");
	need(cd.chroma_qpi_neg, "chroma qPi below 0");
	need(cd.chroma_qpi_hi, "chroma qPi above 43");
	for (int i = 0; i < 32; i++)
		need(cs.band_pos_hit[i], "SAO band offset at every sao_band_position");
	need(cs.band_wrap, "SAO bands wrapping past 31");
	for (int c = 0; c < 4; c++) {
		for (int e = 0; e < 5; e++)
			need(cs.edge_idx[c][e], "SAO edgeIdx 0..4 in every class");
		need(cs.edge_pic[c], "SAO neighbour outside the picture in every class");
	}
	need(cs.slice_cur_later, "SAO slice rule: current sample's slice later, across 0");
	need(cs.slice_nb_later, "SAO slice rule: neighbour's slice later, across 0");
	need(cs.slice_allowed, "SAO neighbour in another slice, allowed");
	need(cs.bypass, "SAO no-filter samples");
	need(cs.clip_lo, "SAO clip at 0");
	need(cs.clip_hi, "SAO clip at 255");
	need(cs.sao_off_slice, "SAO off in a slice");

	printf("BS segments compared %ld, deblocked pictures %ld (luma segments %ld: dE 0/1/2 %ld/%ld/%ld, chroma "
	       "segments %ld), SAO pictures %ld\n", compared_bs, compared_dbk, cd.luma_seg, cd.dE[0], cd.dE[1], cd.dE[2],
	       cd.chroma_seg, compared_sao);
	if (failures) {
		printf("FILTER TESTS FAILED: %d\n", failures);
		return 1;
	}
	printf("FILTER TESTS PASS\n");
	return 0;
}
