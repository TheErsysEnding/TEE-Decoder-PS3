/* TEE HEVC - unit tests of leaf "recon" (pixel side: intra prediction, scaling, transforms, record walker).
 *
 * Every check compares the module with an independent, literal transcription of the clauses of ITU-T H.265:
 *   matrices   transMatrix of 8.6.4.2 (typed in hevc_tr.c) against the structure of the DCT basis (cosine angle
 *              classes with the 16 / 8 / 4 / 2 / 1 distinct magnitudes); the DST matrix typed again here
 *   transforms hevc_tr_idct / idst4 / tskip4 against the two matrix products of 8.6.4.2 with the intermediate
 *              Clip3 and the bdShift of 8.6.2, for random, sparse, impulse and extreme coefficient blocks
 *   scaling    hevc_tr_scale against 8.6.3 for every qP 0 .. 51, every size, flat and scaling-list factors, and the
 *              factor / matrixId selection (Table 7-4, PPS over SPS lists, transform skip); Table 8-10 chroma QP
 *   intra      substitution (8.4.4.2.2), filtering (8.4.4.2.3, strong smoothing), PLANAR / DC / ANGULAR (8.4.4.2.4 -
 *              8.4.4.2.6) for every mode and size, luma and chroma, on random reference sample sets with random
 *              availability; the neighbour derivation (8.4.4.2.1 with 6.4.1 / 6.5.2 written again here and
 *              constrained_intra_pred) on synthetic pictures with several slices
 *   walker     hevc_recon_picture (hevc_recon.c is compiled into this test because the Makefile's test_recon rule
 *              does not link it) on generated record streams against a model that decodes the same content in the
 *              order of 8.4.1 (all luma blocks of a coding unit, then Cb, then Cr) with the transcriptions above;
 *              the filter info; strictness (malformed records -> HEVC_E_STATE) and random corruption (never a crash)
 * Prints RECON TESTS PASS only when every check passed. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc.h"
#include "hevc_avail.h"
#include "hevc_inter.h"
#include "hevc_intra.h"
#include "hevc_rec.h"
#include "hevc_recon.h"
#include "hevc_tr.h"

#include "../common/hevc_recon.c"

/* ---- test plumbing ------------------------------------------------------------------------------------------- */
static uint64_t rng = 0x243F6A8885A308D3ull;

static uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)(rng >> 11);
}

static int rint_in(int lo, int hi)
{
	return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

static long failures, checks;
static int shown;

#define CHECK(cond, ...)                                                                                     \
	do {                                                                                                     \
		checks++;                                                                                            \
		if (!(cond)) {                                                                                       \
			failures++;                                                                                      \
			if (shown++ < 40) {                                                                              \
				printf("FAIL %s:%d: ", __func__, __LINE__);                                                  \
				printf(__VA_ARGS__);                                                                         \
				printf("\n");                                                                                \
			}                                                                                                \
		}                                                                                                    \
	} while (0)

static int t_clip3(int lo, int hi, int v)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int t_abs(int v)
{
	return v < 0 ? -v : v;
}

/* floor(a / 2^s) without relying on >> of negative values */
static int64_t t_floor_shift(int64_t a, int s)
{
	const int64_t d = (int64_t)1 << s;
	int64_t q = a / d;

	if (a % d != 0 && a < 0)
		q--;
	return q;
}

/* ================================================================================================================
 * 8.6.4.2 matrices
 * ================================================================================================================ */

/* DCT basis function k at sample n of the 32-point matrix, from its structure: the angle (2n + 1) k pi / 64 reduced
   to [0, pi / 2] with its sign, and the magnitude by the angle's class (odd multiples of pi / 64, pi / 32, pi / 16,
   pi / 8, pi / 4) from the distinct values of the spec's matrix */
static int t_dct(int k, int n)
{
	static const int a32[16] = { 90, 90, 88, 85, 82, 78, 73, 67, 61, 54, 46, 38, 31, 22, 13, 4 };
	static const int a16[8] = { 90, 87, 80, 70, 57, 43, 25, 9 };
	static const int a8[4] = { 89, 75, 50, 18 };
	static const int a4[2] = { 83, 36 };
	int m, sign = 1;

	if (k == 0)
		return 64;
	m = ((2 * n + 1) * k) % 128;
	if (m > 64)
		m = 128 - m;
	if (m > 32) {
		m = 64 - m;
		sign = -1;
	}
	if (m & 1)
		return sign * a32[(m - 1) / 2];
	if (m & 2)
		return sign * a16[(m / 2 - 1) / 2];
	if (m & 4)
		return sign * a8[(m / 4 - 1) / 2];
	if (m & 8)
		return sign * a4[(m / 8 - 1) / 2];
	return sign * 64;                                         /* m == 16 */
}

/* 8.6.4.2: transMatrix for trType 1 */
static const int t_dst[4][4] = { { 29, 55, 74, 84 }, { 74, 74, 0, -74 }, { 84, -29, -74, 55 }, { 55, -84, 74, -29 } };

static void test_matrices(void)
{
	for (int k = 0; k < 32; k++)
		for (int n = 0; n < 32; n++)
			CHECK(hevc_tr_mat32[k][n] == t_dct(k, n), "transMatrix[%d][%d] = %d, structure says %d", k, n,
			      hevc_tr_mat32[k][n], t_dct(k, n));
	for (int k = 0; k < 4; k++)
		for (int n = 0; n < 4; n++)
			CHECK(hevc_tr_dst4[k][n] == t_dst[k][n], "DST matrix [%d][%d]", k, n);
	/* the rows of the integer matrix are nearly orthogonal with norm 64^2 * 32 (sanity of the structure itself; the
	   integer approximation leaves inner products of up to a few hundred) */
	for (int a = 0; a < 32; a++)
		for (int b = 0; b < 32; b++) {
			long dot = 0;

			for (int n = 0; n < 32; n++)
				dot += (long)t_dct(a, n) * t_dct(b, n);
			if (a == b)
				CHECK(dot > 131072 - 400 && dot < 131072 + 400, "row %d norm %ld", a, dot);
			else
				CHECK(dot > -400 && dot < 400, "rows %d, %d dot %ld", a, b, dot);
		}
}

/* ================================================================================================================
 * 8.6.4.2 / 8.6.2: transforms, transcribed literally (d[x][y] with x horizontal, stored row-major here)
 * ================================================================================================================ */
static int t_mat(int n, int tr_type, int j, int i)
{
	return tr_type ? t_dst[j][i] : t_dct(j * (32 / n), i);
}

/* r = residual after 8.6.2 step 4 */
static void t_transform(int n, int tr_type, const int16_t *d, int16_t *r)
{
	static int64_t e[32][32];
	static int64_t g[32][32];

	/* 1. each column x: e[x][y] = sum_j transMatrix[j][y] * d[x][j] */
	for (int x = 0; x < n; x++)
		for (int y = 0; y < n; y++) {
			int64_t s = 0;

			for (int j = 0; j < n; j++)
				s += (int64_t)t_mat(n, tr_type, j, y) * d[j * n + x];
			e[x][y] = s;
		}
	/* 2. g[x][y] = Clip3(coeffMin, coeffMax, (e[x][y] + 64) >> 7) */
	for (int x = 0; x < n; x++)
		for (int y = 0; y < n; y++) {
			int64_t v = t_floor_shift(e[x][y] + 64, 7);

			g[x][y] = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
		}
	/* 3. each row y: r[x][y] = sum_j transMatrix[j][x] * g[j][y]; 4. (r + (1 << (bdShift - 1))) >> bdShift */
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			int64_t s = 0;

			for (int j = 0; j < n; j++)
				s += (int64_t)t_mat(n, tr_type, j, x) * g[j][y];
			s = t_floor_shift(s + (1 << 11), 12);
			CHECK(s >= -32768 && s <= 32767, "residual %lld out of 16 bits", (long long)s);
			r[y * n + x] = (int16_t)s;
		}
}

/* fill a coefficient block of one of several kinds; returns the nonzero extent */
static void gen_block(int16_t *d, int n, int kind, int *nzw, int *nzh)
{
	const int i0 = rint_in(0, n - 1);
	int w = n, h = n;

	memset(d, 0, sizeof(*d) * (size_t)n * (size_t)n);
	switch (kind) {
	case 0:                                                   /* dense, full 16-bit range */
		for (int i = 0; i < n * n; i++)
			d[i] = (int16_t)rint_in(-32768, 32767);
		break;
	case 1:                                                   /* sparse, mostly small (typical) */
		w = rint_in(1, n);
		h = rint_in(1, n);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				if (rnd() % 3 == 0)
					d[y * n + x] = (int16_t)(rnd() % 8 ? rint_in(-300, 300) : rint_in(-32768, 32767));
		break;
	case 2:                                                   /* one impulse with an extreme value */
		{
			static const int ext[6] = { 1, -1, 32767, -32768, 32766, -32767 };

			d[rint_in(0, n - 1) * n + rint_in(0, n - 1)] = (int16_t)ext[rnd() % 6];
		}
		break;
	case 3:                                                   /* signs of one basis function: largest stage-1 sums */
		for (int y = 0; y < n; y++)
			for (int x = 0; x < n; x++) {
				const int sy = t_mat(n, 0, y, i0) < 0 ? -1 : 1, sx = t_mat(n, 0, x, i0) < 0 ? -1 : 1;

				d[y * n + x] = (int16_t)(sy * sx > 0 ? 32767 : -32768);
			}
		break;
	case 4:                                                   /* all max / all min / checkerboard */
		for (int y = 0; y < n; y++)
			for (int x = 0; x < n; x++)
				d[y * n + x] = (int16_t)(i0 % 3 == 0 ? 32767 : i0 % 3 == 1 ? -32768 : ((x + y) & 1 ? 32767 : -32768));
		break;
	default:                                                  /* random extremes in a random top-left rectangle */
		w = rint_in(1, n);
		h = rint_in(1, n);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				d[y * n + x] = (int16_t)(rnd() & 1 ? 32767 - (int)(rnd() % 4) : -32768 + (int)(rnd() % 4));
		break;
	}
	*nzw = 0;
	*nzh = 0;
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++)
			if (d[y * n + x]) {
				if (x + 1 > *nzw)
					*nzw = x + 1;
				if (y + 1 > *nzh)
					*nzh = y + 1;
			}
}

static void test_transforms(void)
{
	static int16_t d[1024], r1[1024], r2[1024], r3[1024];

	for (int log2n = 2; log2n <= 5; log2n++) {
		const int n = 1 << log2n;
		const int iters = log2n == 5 ? 600 : 3000;

		for (int it = 0; it < iters; it++) {
			int nzw, nzh;

			gen_block(d, n, it % 6, &nzw, &nzh);
			t_transform(n, 0, d, r1);
			hevc_tr_idct(r2, d, log2n, n, n);
			hevc_tr_idct(r3, d, log2n, nzw ? nzw : 1, nzh ? nzh : 1);
			for (int i = 0; i < n * n; i++) {
				CHECK(r1[i] == r2[i], "IDCT %d kind %d sample %d: %d, matrix %d", n, it % 6, i, r2[i], r1[i]);
				CHECK(r1[i] == r3[i], "IDCT %d kind %d (extent %dx%d) sample %d: %d, matrix %d", n, it % 6, nzw, nzh,
				      i, r3[i], r1[i]);
			}
			if (log2n == 2) {
				t_transform(4, 1, d, r1);
				hevc_tr_idst4(r2, d);
				for (int i = 0; i < 16; i++)
					CHECK(r1[i] == r2[i], "IDST kind %d sample %d: %d, matrix %d", it % 6, i, r2[i], r1[i]);
				/* transform skip: r = d << 7, then (r + (1 << 11)) >> 12 */
				hevc_tr_tskip4(r2, d);
				for (int i = 0; i < 16; i++)
					CHECK(r2[i] == t_floor_shift((int64_t)d[i] * 128 + 2048, 12), "transform skip sample %d", i);
			}
		}
	}
	/* 8.6.7: Clip1(pred + res) */
	{
		uint8_t pic[8 * 8];
		int16_t res[16];

		for (int it = 0; it < 2000; it++) {
			uint8_t exp[16];

			for (int i = 0; i < 64; i++)
				pic[i] = (uint8_t)rnd();
			for (int i = 0; i < 16; i++) {
				res[i] = (int16_t)(rnd() & 1 ? rint_in(-300, 300) : rint_in(-32768, 32767));
				exp[i] = (uint8_t)t_clip3(0, 255, pic[(i / 4 + 2) * 8 + i % 4 + 3] + res[i]);
			}
			hevc_tr_add(pic + 2 * 8 + 3, 8, res, 2);
			for (int i = 0; i < 16; i++)
				CHECK(pic[(i / 4 + 2) * 8 + i % 4 + 3] == exp[i], "residual add sample %d", i);
		}
	}
}

/* ================================================================================================================
 * 8.6.3 scaling, 8.6.1 chroma QP
 * ================================================================================================================ */
static int t_scale(int level, int m, int qp, int log2n)
{
	static const int level_scale[6] = { 40, 45, 51, 57, 64, 72 };
	const int bd_shift = 8 + log2n - 5;
	int64_t v = (int64_t)level * m * level_scale[qp % 6];

	for (int i = 0; i < qp / 6; i++)
		v *= 2;                                               /* << (qP / 6) */
	v = t_floor_shift(v + ((int64_t)1 << (bd_shift - 1)), bd_shift);
	return v < -32768 ? -32768 : v > 32767 ? 32767 : (int)v;
}

/* Table 8-10 */
static int t_qpc(int qpi)
{
	static const int tab[] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37, 37 };

	if (qpi < 30)
		return qpi;
	if (qpi <= 43)
		return tab[qpi - 30];
	return qpi - 6;
}

static void test_scaling(void)
{
	static const int levels[] = { -32768, -32767, -32766, -20000, -4096, -1000, -257, -256, -255, -100, -17, -16, -15,
	                              -3, -2, -1, 1, 2, 3, 15, 16, 17, 100, 255, 256, 257, 1000, 4096, 20000, 32766,
	                              32767 };
	const int nl = (int)(sizeof(levels) / sizeof(levels[0]));

	for (int qp = 0; qp <= 51; qp++)
		for (int log2n = 2; log2n <= 5; log2n++) {
			for (int i = 0; i < nl; i++)
				for (int mi = 0; mi < 6; mi++) {
					const int m = mi == 0 ? 16 : mi == 1 ? 1 : mi == 2 ? 255 : rint_in(1, 255);

					CHECK(hevc_tr_scale(levels[i], m, qp, log2n) == t_scale(levels[i], m, qp, log2n),
					      "scale level %d m %d qp %d size %d: %d, 8.6.3 %d", levels[i], m, qp, 1 << log2n,
					      hevc_tr_scale(levels[i], m, qp, log2n), t_scale(levels[i], m, qp, log2n));
				}
			for (int it = 0; it < 300; it++) {
				const int level = rnd() & 1 ? rint_in(-32768, 32767) : rint_in(-64, 64);
				const int m = rnd() & 1 ? 16 : rint_in(1, 255);

				if (level)
					CHECK(hevc_tr_scale(level, m, qp, log2n) == t_scale(level, m, qp, log2n),
					      "scale level %d m %d qp %d size %d", level, m, qp, 1 << log2n);
			}
		}
	/* factor selection: m = 16 without lists or for transform skip > 4x4, else ScalingFactor[sizeId][matrixId] of
	   the PPS when it sends lists, else of the SPS; matrixId = 3 * (CuPredMode != MODE_INTRA) + cIdx */
	{
		static hevc_sps sps;
		static hevc_pps pps;

		for (int k = 0; k < 6; k++) {
			for (int i = 0; i < 16; i++)
				sps.scaling.f4[k][i] = (uint8_t)(10 + k), pps.scaling.f4[k][i] = (uint8_t)(110 + k);
			for (int i = 0; i < 64; i++)
				sps.scaling.f8[k][i] = (uint8_t)(20 + k), pps.scaling.f8[k][i] = (uint8_t)(120 + k);
			for (int i = 0; i < 256; i++)
				sps.scaling.f16[k][i] = (uint8_t)(30 + k), pps.scaling.f16[k][i] = (uint8_t)(130 + k);
			for (int i = 0; i < 1024; i++)
				sps.scaling.f32[k][i] = (uint8_t)(40 + k), pps.scaling.f32[k][i] = (uint8_t)(140 + k);
		}
		for (int en = 0; en < 2; en++)
			for (int pr = 0; pr < 2; pr++)
				for (int log2n = 2; log2n <= 5; log2n++)
					for (int cidx = 0; cidx < 3; cidx++)
						for (int intra = 0; intra < 2; intra++)
							for (int ts = 0; ts < 2; ts++) {
								const uint8_t *m;
								int expect;

								sps.scaling_list_enabled = en;
								pps.scaling_list_present = pr;
								m = hevc_tr_factors(&sps, &pps, log2n, cidx, intra, ts);
								if (!en || (ts && log2n > 2))
									expect = -1;
								else
									expect = (pr ? 100 : 0) + 10 * (log2n - 1) + 3 * !intra + cidx;
								CHECK(expect < 0 ? m == NULL : (m && m[0] == expect && m[(1 << (2 * log2n)) - 1] == expect),
								      "factors en %d pps %d size %d cIdx %d intra %d ts %d", en, pr, 1 << log2n, cidx,
								      intra, ts);
							}
	}
	/* 8.6.1 chroma QP (8 bit: QpBdOffsetC = 0) */
	for (int qpy = 0; qpy <= 51; qpy++)
		for (int off = -12; off <= 12; off++)
			CHECK(hevc_tr_chroma_qp(qpy, off) == t_qpc(t_clip3(0, 57, qpy + off)), "chroma QP of QpY %d offset %d",
			      qpy, off);
}

/* ================================================================================================================
 * 8.4.4.2: intra sample prediction, transcribed literally (p[x][y] with x, y = -1 .. 2 * nTbS - 1)
 * ================================================================================================================ */
typedef struct {
	int v[65][65];                           /* [x + 1][y + 1] */
	int a[65][65];                           /* 1: available for intra prediction */
} tref;
#define TP(r, x, y) ((r)->v[(x) + 1][(y) + 1])
#define TA(r, x, y) ((r)->a[(x) + 1][(y) + 1])

/* 6.5.2 / 6.4.1 for the tests (no tiles) */
typedef struct {
	int w, h, log2_ctb, log2_min_tb, w_ctb;
	const int32_t *slice_addr;               /* SliceAddrRs per CTB, -1: not decoded */
	const uint8_t *intra4;                   /* per 4x4 luma: CuPredMode == MODE_INTRA */
	int w4, cip;
} tgeo;

static uint32_t t_min_tb_addr_zs(const tgeo *g, int x, int y)
{
	const int d = g->log2_ctb - g->log2_min_tb;
	const int xt = (x >> g->log2_min_tb) & ((1 << d) - 1), yt = (y >> g->log2_min_tb) & ((1 << d) - 1);
	const uint32_t ctb_ts = (uint32_t)((y >> g->log2_ctb) * g->w_ctb + (x >> g->log2_ctb));   /* CtbAddrRsToTs */
	uint32_t z = 0;

	for (int i = 0; i < d; i++)
		z |= (uint32_t)((xt >> i) & 1) << (2 * i) | (uint32_t)((yt >> i) & 1) << (2 * i + 1);
	return (ctb_ts << (2 * d)) + z;
}

static int t_avail(const tgeo *g, int xc, int yc, int xn, int yn)
{
	int cn, cc;

	if (xn < 0 || yn < 0 || xn >= g->w || yn >= g->h)
		return 0;
	if (t_min_tb_addr_zs(g, xn, yn) > t_min_tb_addr_zs(g, xc, yc))
		return 0;
	cn = (yn >> g->log2_ctb) * g->w_ctb + (xn >> g->log2_ctb);
	cc = (yc >> g->log2_ctb) * g->w_ctb + (xc >> g->log2_ctb);
	if (g->slice_addr[cn] < 0 || g->slice_addr[cn] != g->slice_addr[cc])
		return 0;
	return 1;
}

/* 8.4.4.2.1: neighbouring samples and their marks */
static void t_neighbours(const tgeo *g, const uint8_t *plane, int stride, int cidx, int xtb, int ytb, int n, tref *p)
{
	const int sub = cidx ? 2 : 1;
	const int xtby = xtb * sub, ytby = ytb * sub;

	memset(p, 0, sizeof(*p));
	for (int k = -1; k < 2 * n; k++)
		for (int side = 0; side < 2; side++) {
			const int x = side ? k : -1, y = side ? -1 : k;
			const int xnb = xtb + x, ynb = ytb + y, xnby = xnb * sub, ynby = ynb * sub;
			const int avail = t_avail(g, xtby, ytby, xnby, ynby);

			if (side && k == -1)
				continue;                                     /* p[-1][-1] once */
			if (!avail || (g->cip && !g->intra4[(ynby >> 2) * g->w4 + (xnby >> 2)])) {
				TA(p, x, y) = 0;
			} else {
				TA(p, x, y) = 1;
				TP(p, x, y) = plane[ynb * stride + xnb];
			}
		}
}

/* 8.4.4.2.2 */
static void t_substitute(tref *p, int n)
{
	int any = 0;

	for (int y = -1; y <= 2 * n - 1; y++)
		any |= TA(p, -1, y);
	for (int x = 0; x <= 2 * n - 1; x++)
		any |= TA(p, x, -1);
	if (!any) {
		for (int y = -1; y <= 2 * n - 1; y++)
			TP(p, -1, y) = 1 << (8 - 1);
		for (int x = 0; x <= 2 * n - 1; x++)
			TP(p, x, -1) = 1 << (8 - 1);
		return;
	}
	if (!TA(p, -1, 2 * n - 1)) {
		int found = 0;

		for (int y = 2 * n - 1; y >= -1 && !found; y--)
			if (TA(p, -1, y)) {
				TP(p, -1, 2 * n - 1) = TP(p, -1, y);
				found = 1;
			}
		for (int x = 0; x <= 2 * n - 1 && !found; x++)
			if (TA(p, x, -1)) {
				TP(p, -1, 2 * n - 1) = TP(p, x, -1);
				found = 1;
			}
	}
	for (int y = 2 * n - 2; y >= -1; y--)
		if (!TA(p, -1, y))
			TP(p, -1, y) = TP(p, -1, y + 1);
	for (int x = 0; x <= 2 * n - 1; x++)
		if (!TA(p, x, -1))
			TP(p, x, -1) = TP(p, x - 1, -1);
}

/* 8.4.4.2.3 (invoked for cIdx 0 only in 4:2:0) */
static void t_filter(tref *p, int n, int mode, int cidx, int strong)
{
	static tref f;
	int filter_flag, bi_int_flag;

	if (cidx != 0)
		return;
	if (mode == 1 || n == 4) {
		filter_flag = 0;
	} else {
		const int min_dist_ver_hor = t_abs(mode - 26) < t_abs(mode - 10) ? t_abs(mode - 26) : t_abs(mode - 10);
		const int thres = n == 8 ? 7 : n == 16 ? 1 : 0;      /* Table 8-3 */

		filter_flag = min_dist_ver_hor > thres;
	}
	if (!filter_flag)
		return;
	bi_int_flag = strong && cidx == 0 && n == 32 &&
	              t_abs(TP(p, -1, -1) + TP(p, n * 2 - 1, -1) - 2 * TP(p, n - 1, -1)) < (1 << (8 - 5)) &&
	              t_abs(TP(p, -1, -1) + TP(p, -1, n * 2 - 1) - 2 * TP(p, -1, n - 1)) < (1 << (8 - 5));
	f = *p;
	if (bi_int_flag) {
		TP(&f, -1, -1) = TP(p, -1, -1);
		for (int y = 0; y <= 62; y++)
			TP(&f, -1, y) = ((63 - y) * TP(p, -1, -1) + (y + 1) * TP(p, -1, 63) + 32) >> 6;
		TP(&f, -1, 63) = TP(p, -1, 63);
		for (int x = 0; x <= 62; x++)
			TP(&f, x, -1) = ((63 - x) * TP(p, -1, -1) + (x + 1) * TP(p, 63, -1) + 32) >> 6;
		TP(&f, 63, -1) = TP(p, 63, -1);
	} else {
		TP(&f, -1, -1) = (TP(p, -1, 0) + 2 * TP(p, -1, -1) + TP(p, 0, -1) + 2) >> 2;
		for (int y = 0; y <= n * 2 - 2; y++)
			TP(&f, -1, y) = (TP(p, -1, y + 1) + 2 * TP(p, -1, y) + TP(p, -1, y - 1) + 2) >> 2;
		TP(&f, -1, n * 2 - 1) = TP(p, -1, n * 2 - 1);
		for (int x = 0; x <= n * 2 - 2; x++)
			TP(&f, x, -1) = (TP(p, x - 1, -1) + 2 * TP(p, x, -1) + TP(p, x + 1, -1) + 2) >> 2;
		TP(&f, n * 2 - 1, -1) = TP(p, n * 2 - 1, -1);
	}
	*p = f;
}

/* Table 8-4 / 8-5 by predModeIntra */
static const int t_angle[35] = { 0,   0,   32,  26,  21,  17,  13,  9,   5,   2,   0,   -2,
                                 -5,  -9,  -13, -17, -21, -26, -32, -26, -21, -17, -13, -9,
                                 -5,  -2,  0,   2,   5,   9,   13,  17,  21,  26,  32 };
static const int t_inv_angle[35] = { 0,     0,     0,    0,    0,    0,    0,    0,     0,    0,     0,    -4096,
                                     -1638, -910,  -630, -482, -390, -315, -256, -315,  -390, -482,  -630, -910,
                                     -1638, -4096, 0,    0,    0,    0,    0,    0,     0,    0,     0 };

/* 8.4.4.2.4 - 8.4.4.2.6: pred[y * n + x] = predSamples[x][y] */
static void t_predict(const tref *p, int n, int mode, int cidx, int *pred)
{
	int log2n = 0;

	while ((1 << log2n) < n)
		log2n++;
#define PRED(x, y) pred[(y) * n + (x)]
	if (mode == 0) {
		for (int x = 0; x < n; x++)
			for (int y = 0; y < n; y++)
				PRED(x, y) = ((n - 1 - x) * TP(p, -1, y) + (x + 1) * TP(p, n, -1) + (n - 1 - y) * TP(p, x, -1) +
				              (y + 1) * TP(p, -1, n) + n) >> (log2n + 1);
	} else if (mode == 1) {
		int sum = 0, dc_val;

		for (int x = 0; x < n; x++)
			sum += TP(p, x, -1);
		for (int y = 0; y < n; y++)
			sum += TP(p, -1, y);
		dc_val = (sum + n) >> (log2n + 1);
		for (int x = 0; x < n; x++)
			for (int y = 0; y < n; y++)
				PRED(x, y) = dc_val;
		if (cidx == 0 && n < 32) {
			PRED(0, 0) = (TP(p, -1, 0) + 2 * dc_val + TP(p, 0, -1) + 2) >> 2;
			for (int x = 1; x < n; x++)
				PRED(x, 0) = (TP(p, x, -1) + 3 * dc_val + 2) >> 2;
			for (int y = 1; y < n; y++)
				PRED(0, y) = (TP(p, -1, y) + 3 * dc_val + 2) >> 2;
		}
	} else {
		int ref_buf[200];
		int *ref = ref_buf + 70;
		const int angle = t_angle[mode], inv = t_inv_angle[mode];

		if (mode >= 18) {
			for (int x = 0; x <= n; x++)
				ref[x] = TP(p, -1 + x, -1);
			if (angle < 0) {
				if ((n * angle) >> 5 < -1)
					for (int x = (n * angle) >> 5; x <= -1; x++)
						ref[x] = TP(p, -1, -1 + ((x * inv + 128) >> 8));
			} else {
				for (int x = n + 1; x <= 2 * n; x++)
					ref[x] = TP(p, -1 + x, -1);
			}
			for (int x = 0; x < n; x++)
				for (int y = 0; y < n; y++) {
					const int i_idx = ((y + 1) * angle) >> 5, i_fact = ((y + 1) * angle) & 31;

					if (i_fact != 0)
						PRED(x, y) = ((32 - i_fact) * ref[x + i_idx + 1] + i_fact * ref[x + i_idx + 2] + 16) >> 5;
					else
						PRED(x, y) = ref[x + i_idx + 1];
				}
			if (mode == 26 && cidx == 0 && n < 32)
				for (int y = 0; y < n; y++)
					PRED(0, y) = t_clip3(0, 255, TP(p, 0, -1) + ((TP(p, -1, y) - TP(p, -1, -1)) >> 1));
		} else {
			for (int x = 0; x <= n; x++)
				ref[x] = TP(p, -1, -1 + x);
			if (angle < 0) {
				if ((n * angle) >> 5 < -1)
					for (int x = (n * angle) >> 5; x <= -1; x++)
						ref[x] = TP(p, -1 + ((x * inv + 128) >> 8), -1);
			} else {
				for (int x = n + 1; x <= 2 * n; x++)
					ref[x] = TP(p, -1, -1 + x);
			}
			for (int x = 0; x < n; x++)
				for (int y = 0; y < n; y++) {
					const int i_idx = ((x + 1) * angle) >> 5, i_fact = ((x + 1) * angle) & 31;

					if (i_fact != 0)
						PRED(x, y) = ((32 - i_fact) * ref[y + i_idx + 1] + i_fact * ref[y + i_idx + 2] + 16) >> 5;
					else
						PRED(x, y) = ref[y + i_idx + 1];
				}
			if (mode == 10 && cidx == 0 && n < 32)
				for (int x = 0; x < n; x++)
					PRED(x, 0) = t_clip3(0, 255, TP(p, -1, 0) + ((TP(p, x, -1) - TP(p, -1, -1)) >> 1));
		}
	}
#undef PRED
}

/* the module's array form of a tref */
static void to_mod(const tref *t, int n, hevc_intra_ref *p)
{
	memset(p, 0, sizeof(*p));
	p->left[0] = p->top[0] = (uint8_t)TP(t, -1, -1);
	p->avl[0] = p->avt[0] = (uint8_t)TA(t, -1, -1);
	for (int i = 0; i < 2 * n; i++) {
		p->left[1 + i] = (uint8_t)TP(t, -1, i);
		p->avl[1 + i] = (uint8_t)TA(t, -1, i);
		p->top[1 + i] = (uint8_t)TP(t, i, -1);
		p->avt[1 + i] = (uint8_t)TA(t, i, -1);
	}
}

static int same_samples(const tref *t, int n, const hevc_intra_ref *p)
{
	if (p->left[0] != TP(t, -1, -1) || p->top[0] != TP(t, -1, -1))
		return 0;
	for (int i = 0; i < 2 * n; i++)
		if (p->left[1 + i] != TP(t, -1, i) || p->top[1 + i] != TP(t, i, -1))
			return 0;
	return 1;
}

/* random reference samples of one of several kinds, with random availability */
static void gen_ref(tref *t, int n, int cidx, int kind, int akind)
{
	const int unit = cidx ? 2 : 4;
	const int c = rint_in(0, 255);

	memset(t, 0, sizeof(*t));
	for (int k = -1; k < 2 * n; k++)
		for (int side = 0; side < 2; side++) {
			const int x = side ? k : -1, y = side ? -1 : k;
			int v;

			if (side && k == -1)
				continue;
			switch (kind) {
			case 0:
				v = rint_in(0, 255);
				break;
			case 1:                                           /* smooth ramps: strong smoothing territory */
				{
					const int end = side ? (c + 40) : (c - 40);

					v = c + (end - c) * (k + 1) / (2 * n) + rint_in(-2, 2);
				}
				break;
			case 2:
				v = c;
				break;
			case 3:                                           /* near the biIntFlag thresholds (every value of
			                                                     |p[-1][-1] + p[2N-1][-1] - 2 p[N-1][-1]| around 8) */
				v = k == n - 1 ? c + rint_in(-5, 5) : k == 2 * n - 1 ? c + rint_in(-3, 3) : c;
				break;
			default:
				v = (k + side) & 1 ? 255 : 0;
				break;
			}
			TP(t, x, y) = t_clip3(0, 255, v);
		}
	/* availability */
	{
		const int nl = rint_in(0, 2 * n / unit), nt = rint_in(0, 2 * n / unit), corner = rnd() & 1;

		for (int k = -1; k < 2 * n; k++) {
			int al, at;

			switch (akind) {
			case 0:
				al = at = 1;
				break;
			case 1:
				al = at = 0;
				break;
			case 2:
				al = rnd() & 1;
				at = rnd() & 1;
				break;
			case 3:                                           /* per 4x4 luma block */
				{
					static int ul[40], ut[40];

					if (k == -1)
						for (int i = 0; i < 40; i++)
							ul[i] = rnd() & 1, ut[i] = rnd() & 1;
					al = k < 0 ? corner : ul[k / unit];
					at = k < 0 ? corner : ut[k / unit];
				}
				break;
			default:                                          /* typical prefixes */
				al = k < 0 ? corner : k / unit < nl;
				at = k < 0 ? corner : k / unit < nt;
				break;
			}
			if (k < 0)
				TA(t, -1, -1) = al;
			else {
				TA(t, -1, k) = al;
				TA(t, k, -1) = at;
			}
		}
	}
}

static void test_intra_core(void)
{
	static tref t;
	static hevc_intra_ref p;
	static int pred_ref[1024];
	static uint8_t pred_mod[34 * 40];
	long strong_hits = 0;

	for (int cidx = 0; cidx < 2; cidx++)
		for (int log2n = 2; log2n <= (cidx ? 4 : 5); log2n++) {
			const int n = 1 << log2n;

			for (int mode = 0; mode <= 34; mode++)
				for (int it = 0; it < (log2n == 5 ? 60 : 120); it++) {
					const int strong = it & 1;
					const int kind = (it >> 1) % 5, akind = (it / 10) % 5;
					tref t0;

					gen_ref(&t, n, cidx, kind, akind);
					t0 = t;
					to_mod(&t, n, &p);
					/* 8.4.4.2.2 */
					t_substitute(&t, n);
					hevc_intra_substitute(&p, log2n);
					CHECK(same_samples(&t, n, &p), "substitution n %d cIdx %d kind %d/%d", n, cidx, kind, akind);
					/* 8.4.4.2.3 */
					if (n == 32 && strong && cidx == 0 && mode != 1 && mode != 10 && mode != 26 &&
					    t_abs(TP(&t, -1, -1) + TP(&t, 63, -1) - 2 * TP(&t, 31, -1)) < 8 &&
					    t_abs(TP(&t, -1, -1) + TP(&t, -1, 63) - 2 * TP(&t, -1, 31)) < 8)
						strong_hits++;
					t_filter(&t, n, mode, cidx, strong);
					hevc_intra_filter(&p, log2n, mode, cidx, strong);
					CHECK(same_samples(&t, n, &p), "filtering n %d cIdx %d mode %d strong %d kind %d", n, cidx, mode,
					      strong, kind);
					/* 8.4.4.2.4 - 8.4.4.2.6 */
					t_predict(&t, n, mode, cidx, pred_ref);
					memset(pred_mod, 0xEE, sizeof(pred_mod));
					hevc_intra_predict(pred_mod + 40, 40, &p, log2n, mode, cidx);
					{
						int bad = 0;

						for (int y = 0; y < n; y++)
							for (int x = 0; x < n; x++)
								bad += pred_mod[40 + y * 40 + x] != pred_ref[y * n + x];
						for (int i = 0; i < 40; i++)
							bad += pred_mod[i] != 0xEE;              /* nothing written above the block */
						for (int y = 0; y < n; y++)
							for (int x = n; x < 40; x++)
								bad += pred_mod[40 + y * 40 + x] != 0xEE;   /* nor right of it */
						CHECK(bad == 0, "prediction n %d cIdx %d mode %d strong %d kind %d/%d: %d samples differ", n,
						      cidx, mode, strong, kind, akind, bad);
					}
					/* the whole chain once more from the unsubstituted samples */
					to_mod(&t0, n, &p);
					hevc_intra_substitute(&p, log2n);
					hevc_intra_filter(&p, log2n, mode, cidx, strong);
					hevc_intra_predict(pred_mod + 40, 40, &p, log2n, mode, cidx);
					for (int y = 0; y < n; y++)
						for (int x = 0; x < n; x++)
							CHECK(pred_mod[40 + y * 40 + x] == pred_ref[y * n + x], "chain n %d mode %d", n, mode);
				}
		}
	CHECK(strong_hits > 50, "strong intra smoothing exercised only %ld times", strong_hits);
}

/* neighbour derivation on synthetic pictures: hevc_intra_neighbours / hevc_intra_tb against 8.4.4.2.1 + 6.4.1 */
static void test_intra_neighbours(void)
{
	static const int cfg[][5] = {
		/* w, h, log2_ctb, log2_min_tb, cip */
		{ 72, 56, 4, 2, 0 }, { 72, 56, 4, 2, 1 }, { 136, 72, 5, 2, 0 }, { 136, 72, 5, 2, 1 }, { 200, 136, 6, 2, 1 },
		{ 200, 136, 6, 3, 0 }, { 96, 64, 5, 3, 1 }, { 64, 64, 6, 2, 0 }, { 8, 8, 4, 2, 1 }, { 264, 8, 6, 2, 1 },
	};

	for (size_t ci = 0; ci < sizeof(cfg) / sizeof(cfg[0]); ci++) {
		const int w = cfg[ci][0], h = cfg[ci][1], log2_ctb = cfg[ci][2], log2_min_tb = cfg[ci][3];
		const int w_ctb = (w + (1 << log2_ctb) - 1) >> log2_ctb, h_ctb = (h + (1 << log2_ctb) - 1) >> log2_ctb;
		const int nctb = w_ctb * h_ctb, w4 = w / 4, h4 = h / 4;
		hevc_sps sps;
		hevc_avail av;
		hevc_err err = { 0, "" };
		uint8_t *planes[3], *m4 = calloc((size_t)w4 * h4, 1), *intra4 = calloc((size_t)w4 * h4, 1);
		int32_t *slice_addr = malloc(sizeof(int32_t) * (size_t)nctb);
		uint32_t *ctb_slice_addr = malloc(sizeof(uint32_t) * (size_t)nctb);
		int32_t *slice_of = malloc(sizeof(int32_t) * (size_t)nctb);
		tgeo g;
		hevc_intra_ctx ic;

		memset(&sps, 0, sizeof(sps));
		sps.pic_w = w;
		sps.pic_h = h;
		sps.log2_ctb = log2_ctb;
		sps.log2_min_tb = log2_min_tb;
		sps.pic_w_ctb = w_ctb;
		sps.pic_h_ctb = h_ctb;
		if (hevc_avail_init(&av, &sps, &err)) {
			CHECK(0, "hevc_avail_init: %s", err.msg);
			return;
		}
		planes[0] = malloc((size_t)w * h);
		planes[1] = malloc((size_t)w * h / 4);
		planes[2] = malloc((size_t)w * h / 4);
		for (int it = 0; it < 400; it++) {
			/* slices: SliceAddrRs of each CTB (slice starts at random CTBs) */
			{
				int start = 0;

				for (int k = 0; k < nctb; k++) {
					if (k && rnd() % 4 == 0)
						start = k;
					slice_of[k] = start;
				}
			}
			for (int i = 0; i < w * h; i++)
				planes[0][i] = (uint8_t)rnd();
			for (int i = 0; i < w * h / 4; i++)
				planes[1][i] = (uint8_t)rnd(), planes[2][i] = (uint8_t)rnd();
			for (int y8 = 0; y8 < h / 8; y8++)                /* CuPredMode per 8x8 (coding units >= 8x8) */
				for (int x8 = 0; x8 < w / 8; x8++) {
					const uint8_t v = (uint8_t)(rnd() % 3 != 0);

					for (int j = 0; j < 2; j++)
						for (int i = 0; i < 2; i++)
							intra4[(y8 * 2 + j) * w4 + x8 * 2 + i] = v;
				}
			for (int tb = 0; tb < 24; tb++) {
				const int cidx = rint_in(0, 2);
				const int max_log2 = cidx ? (log2_ctb - 1 < 4 ? log2_ctb - 1 : 4) : (log2_ctb < 5 ? log2_ctb : 5);
				const int min_log2 = cidx ? 2 : log2_min_tb;
				const int log2n = rint_in(min_log2, max_log2), n = 1 << log2n;
				const int sub = cidx ? 2 : 1;
				const int cw = w / sub, ch = h / sub;
				int x, y, k, rv, bad = 0;
				uint32_t zc;
				tref t;
				hevc_intra_ref p;

				if (n > cw || n > ch)
					continue;
				x = rint_in(0, (cw - n) / n) * n;
				y = rint_in(0, (ch - n) / n) * n;
				k = ((y * sub) >> log2_ctb) * w_ctb + ((x * sub) >> log2_ctb);
				/* decoded: the CTBs up to the current one; inside, everything before the block in z-scan order */
				for (int i = 0; i < nctb; i++) {
					slice_addr[i] = i <= k ? slice_of[i] : -1;
					ctb_slice_addr[i] = i <= k ? (uint32_t)slice_of[i] : HEVC_NO_SLICE;
				}
				g.w = w;
				g.h = h;
				g.log2_ctb = log2_ctb;
				g.log2_min_tb = log2_min_tb;
				g.w_ctb = w_ctb;
				g.slice_addr = slice_addr;
				g.intra4 = intra4;
				g.w4 = w4;
				g.cip = cfg[ci][4];
				zc = t_min_tb_addr_zs(&g, x * sub, y * sub);
				for (int y4 = 0; y4 < h4; y4++)
					for (int x4 = 0; x4 < w4; x4++)
						m4[y4 * w4 + x4] = (uint8_t)((intra4[y4 * w4 + x4] ? HEVC_M4_INTRA : 0) |
						                             (t_min_tb_addr_zs(&g, x4 * 4, y4 * 4) < zc ? HEVC_M4_DECODED : 0));
				ic.avail = &av;
				ic.ctb_slice_addr = ctb_slice_addr;
				ic.m4 = m4;
				ic.w4 = w4;
				ic.constrained_intra_pred = g.cip;
				ic.strong_intra_smoothing = rnd() & 1;
				t_neighbours(&g, planes[cidx], cw, cidx, x, y, n, &t);
				rv = hevc_intra_neighbours(&ic, planes[cidx], cw, cidx, x, y, log2n, &p);
				CHECK(rv == 0, "neighbours returned %d", rv);
				for (int i = -1; i < 2 * n; i++) {
					const int ml = i < 0 ? p.avl[0] : p.avl[1 + i], mt = i < 0 ? p.avt[0] : p.avt[1 + i];

					bad += ml != TA(&t, -1, i) || (ml && (i < 0 ? p.left[0] : p.left[1 + i]) != TP(&t, -1, i));
					if (i >= 0)
						bad += mt != TA(&t, i, -1) || (mt && p.top[1 + i] != TP(&t, i, -1));
					else
						bad += mt != ml || (mt && p.top[0] != p.left[0]);
				}
				CHECK(bad == 0, "neighbours %dx%d CTB %d cfg %zu cIdx %d at (%d,%d) n %d: %d marks / samples differ",
				      w, h, 1 << log2_ctb, ci, cidx, x, y, n, bad);
				/* the whole of 8.4.4.2 in place */
				{
					const int mode = rint_in(0, 34);
					static int pred_ref[1024];
					static uint8_t copy[264 * 136];

					t_substitute(&t, n);
					t_filter(&t, n, mode, cidx, ic.strong_intra_smoothing);
					t_predict(&t, n, mode, cidx, pred_ref);
					memcpy(copy, planes[cidx], (size_t)cw * ch);
					rv = hevc_intra_tb(&ic, copy, cw, cidx, x, y, log2n, mode);
					CHECK(rv == 0, "hevc_intra_tb returned %d", rv);
					bad = 0;
					for (int yy = 0; yy < ch; yy++)
						for (int xx = 0; xx < cw; xx++) {
							const int in = xx >= x && xx < x + n && yy >= y && yy < y + n;

							bad += copy[yy * cw + xx] != (in ? pred_ref[(yy - y) * n + xx - x] : planes[cidx][yy * cw + xx]);
						}
					CHECK(bad == 0, "intra TB cfg %zu cIdx %d at (%d,%d) n %d mode %d: %d samples differ", ci, cidx, x,
					      y, n, mode, bad);
				}
				/* a neighbour that z-scan order calls available but that is not reconstructed: HEVC_E_STATE */
				{
					int xn = -1, yn = -1;

					if (t_avail(&g, x * sub, y * sub, (x - 1) * sub, y * sub))
						xn = (x - 1) * sub, yn = y * sub;
					else if (t_avail(&g, x * sub, y * sub, x * sub, (y - 1) * sub))
						xn = x * sub, yn = (y - 1) * sub;
					if (xn >= 0) {
						m4[(yn >> 2) * w4 + (xn >> 2)] &= (uint8_t)~HEVC_M4_DECODED;
						CHECK(hevc_intra_neighbours(&ic, planes[cidx], cw, cidx, x, y, log2n, &p) == HEVC_E_STATE,
						      "undecoded neighbour not reported");
					}
				}
			}
		}
		free(planes[0]);
		free(planes[1]);
		free(planes[2]);
		free(m4);
		free(intra4);
		free(slice_addr);
		free(ctb_slice_addr);
		free(slice_of);
		hevc_avail_free(&av);
	}
}

/* ================================================================================================================
 * hevc_recon_picture against a model
 * ================================================================================================================ */

/* the inter prediction stand-in (hevc_inter.c is not part of this test): a deterministic function of every
   argument, so that the walker must pass the prediction units exactly */
static long inter_calls;

void hevc_inter_pu(hevc_pic *dst, int x_pb, int y_pb, int n_pb_w, int n_pb_h, int dir, const int16_t mv[2][2],
                   const hevc_pic *const ref[2], const int ref_idx[2], const hevc_slice_ent *se)
{
	(void)se;
	inter_calls++;
	for (int c = 0; c < 3; c++) {
		const int sh = c ? 1 : 0;
		const int pw = dst->w >> sh, ph = dst->h >> sh;

		for (int j = 0; j < n_pb_h >> sh; j++)
			for (int i = 0; i < n_pb_w >> sh; i++) {
				const int x = (x_pb >> sh) + i, y = (y_pb >> sh) + j;
				int v = 0, k = 0;

				for (int l = 0; l < 2; l++) {
					int xx, yy;

					if (!(dir & (1 << l)))
						continue;
					xx = t_clip3(0, pw - 1, x + (int)t_floor_shift(mv[l][0], 2 + sh));
					yy = t_clip3(0, ph - 1, y + (int)t_floor_shift(mv[l][1], 2 + sh));
					v += ref[l]->plane[c][yy * ref[l]->stride[c] + xx] + (mv[l][0] & 3) * 5 + (mv[l][1] & 3) * 3 +
					     ref_idx[l] * 11;
					k++;
				}
				dst->plane[c][y * dst->stride[c] + x] = (uint8_t)((v / (k ? k : 1) + dir * 7) & 255);
			}
	}
}

typedef struct {
	int x, y, log2, cbf[3], ts[3];
} ttu;

typedef struct {
	/* configuration */
	hevc_sps sps;
	hevc_pps pps;
	hevc_avail av;
	hevc_slice_ent se[8];
	int ns;
	int w, h;
	/* pictures */
	hevc_pic ref[2], cur, exp;
	hevc_pic *dpb[HEVC_MAX_DPB];
	/* the model's picture state */
	int32_t *slice_addr;
	uint8_t *intra4;
	tgeo g;
	/* filter info: expected and the module's */
	hevc_filter_info fe, fi;
	/* records */
	uint8_t *buf;
	hevc_recw wr;
	/* the current CTB / coding unit of the generator */
	int ctb, x_ctb, y_ctb, slice;
	int n_cu;
	int xcu, ycu, log2cb, pred, part, bypass, qp;
	int mode_y[4], mode_c;
	int16_t ly[64 * 64], lc[2][32 * 32];                      /* levels, coding unit relative positions */
	ttu tu[256];
	int ntu;
	/* offsets of fields for the strictness tests (0: none seen) */
	size_t off_cu_b0, off_cu_b1, off_tu_fl_blk0, off_tu_fl_8x8, off_level, off_nsb, off_mode_y, off_qp, off_dir, off_refidx;
	size_t off_bs, off_pcm;                  /* off_pcm: a luma PCM sample with PcmBitDepthY < 8 */
	int has_pcm;
	long model_inter_calls;
} wctx;

static void alloc_pic(hevc_pic *p, int w, int h, int slot)
{
	memset(p, 0, sizeof(*p));
	p->w = w;
	p->h = h;
	p->slot = slot;
	p->stride[0] = w;
	p->stride[1] = p->stride[2] = w / 2;
	p->plane[0] = malloc((size_t)w * h);
	p->plane[1] = malloc((size_t)w * h / 4);
	p->plane[2] = malloc((size_t)w * h / 4);
}

static void free_pic(hevc_pic *p)
{
	free(p->plane[0]);
	free(p->plane[1]);
	free(p->plane[2]);
}

static void alloc_fi(hevc_filter_info *f, int w, int h, int nctb)
{
	memset(f, 0, sizeof(*f));
	f->w4 = w / 4;
	f->h4 = h / 4;
	f->w8 = w / 8;
	f->h8 = h / 8;
	f->bs_v = calloc((size_t)f->h4 * f->w8, 1);
	f->bs_h = calloc((size_t)f->h8 * f->w4, 1);
	f->qp4 = calloc((size_t)f->h4 * f->w4, 1);
	f->nofilt4 = calloc((size_t)f->h4 * f->w4, 1);
	f->ctb_slice = calloc((size_t)nctb, sizeof(int16_t));
	f->sao = calloc((size_t)nctb, sizeof(hevc_sao_ctb));
}

static void free_fi(hevc_filter_info *f)
{
	free(f->bs_v);
	free(f->bs_h);
	free(f->qp4);
	free(f->nofilt4);
	free(f->ctb_slice);
	free(f->sao);
}

static const hevc_slice_ent *cur_se(const wctx *t)
{
	return &t->se[t->slice];
}

/* model: 8.4.4.2 on the expected picture */
static void model_intra(wctx *t, int cidx, int x, int y, int n, int mode)
{
	static tref p;
	static int pred[1024];
	const int stride = t->exp.stride[cidx];

	t_neighbours(&t->g, t->exp.plane[cidx], stride, cidx, x, y, n, &p);
	t_substitute(&p, n);
	t_filter(&p, n, mode, cidx, t->sps.strong_intra_smoothing);
	t_predict(&p, n, mode, cidx, pred);
	for (int j = 0; j < n; j++)
		for (int i = 0; i < n; i++)
			t->exp.plane[cidx][(y + j) * stride + x + i] = (uint8_t)pred[j * n + i];
}

/* model: 8.6.2 (+ 8.6.3, 8.6.4) and 8.6.7 of one transform block from the coding unit's level array */
static void model_residual(wctx *t, int cidx, int x, int y, int n, int ts, const int16_t *lev, int lstride)
{
	static int16_t d[1024], r[1024];
	const int intra = t->pred == HEVC_PRED_INTRA;
	const int stride = t->exp.stride[cidx];
	int log2n = 0, qp;

	while ((1 << log2n) < n)
		log2n++;
	qp = cidx == 0 ? t->qp : t_qpc(t_clip3(0, 57, t->qp + (cidx == 1 ? cur_se(t)->cb_qp_offset : cur_se(t)->cr_qp_offset)));
	for (int j = 0; j < n; j++)
		for (int i = 0; i < n; i++) {
			const int level = lev[j * lstride + i];
			int m = 16;

			if (t->bypass) {
				d[j * n + i] = (int16_t)level;
				continue;
			}
			if (t->sps.scaling_list_enabled && !(ts && n > 4)) {
				const hevc_scaling *sl = t->pps.scaling_list_present ? &t->pps.scaling : &t->sps.scaling;
				const int mid = 3 * !intra + cidx;

				m = n == 4 ? sl->f4[mid][j * n + i] : n == 8 ? sl->f8[mid][j * n + i] : n == 16 ? sl->f16[mid][j * n + i]
				                                                                              : sl->f32[mid][j * n + i];
			}
			d[j * n + i] = (int16_t)t_scale(level, m, qp, log2n);
		}
	if (t->bypass)
		memcpy(r, d, sizeof(d[0]) * (size_t)n * n);
	else if (ts)
		for (int i = 0; i < n * n; i++)
			r[i] = (int16_t)t_floor_shift((int64_t)d[i] * 128 + 2048, 12);
	else
		t_transform(n, intra && cidx == 0 && n == 4, d, r);
	for (int j = 0; j < n; j++)
		for (int i = 0; i < n; i++) {
			uint8_t *s = &t->exp.plane[cidx][(y + j) * stride + x + i];

			*s = (uint8_t)t_clip3(0, 255, *s + r[j * n + i]);
		}
}

/* a random coefficient block written to the record, its levels into lev (stride lstride) */
static void gen_coeffs(wctx *t, int log2n, int16_t *lev, int lstride)
{
	const int n = 1 << log2n, sbw = n >> 2;
	int order[64], nsb = 0, total = 0;
	uint16_t masks[64];

	for (int j = 0; j < n; j++)
		for (int i = 0; i < n; i++)
			lev[j * lstride + i] = 0;
	/* coded sub-blocks: a random subset (the DC one often), each with a random mask (possibly empty) */
	for (int s = 0; s < sbw * sbw; s++) {
		if (!(s == 0 ? rnd() % 4 != 0 : rnd() % (sbw * sbw > 4 ? 6 : 3) == 0))
			continue;
		order[nsb] = s;
		masks[nsb] = (uint16_t)(rnd() % 5 == 0 ? 0 : (rnd() & rnd() & 0xFFFF));
		total += masks[nsb] != 0;
		nsb++;
	}
	if (total == 0) {
		/* cbf = 1 means at least one nonzero level */
		const int sb = rint_in(0, sbw * sbw - 1);
		const uint16_t m = (uint16_t)(1u << rint_in(0, 15));
		int found = -1;

		for (int i = 0; i < nsb; i++)
			if (order[i] == sb)
				found = i;
		if (found >= 0) {
			masks[found] = m;
		} else {
			order[nsb] = sb;
			masks[nsb] = m;
			nsb++;
		}
	}
	/* random order of the sub-blocks */
	for (int i = nsb - 1; i > 0; i--) {
		const int j = rint_in(0, i);
		const int o = order[i];
		const uint16_t m = masks[i];

		order[i] = order[j];
		masks[i] = masks[j];
		order[j] = o;
		masks[j] = m;
	}
	if (!t->off_nsb)
		t->off_nsb = t->wr.pos;
	hevc_recw_u8(&t->wr, (unsigned)nsb);
	for (int i = 0; i < nsb; i++) {
		const int xs = order[i] % sbw, ys = order[i] / sbw;

		hevc_recw_u8(&t->wr, (unsigned)(ys << 3 | xs));
		hevc_recw_u16(&t->wr, masks[i]);
		for (int b = 0; b < 16; b++) {
			int v;

			if (!(masks[i] & (1u << b)))
				continue;
			do {
				const int r = (int)(rnd() % 16);

				v = t->bypass ? rint_in(-300, 300) : r < 10 ? rint_in(-4, 4) : r < 14 ? rint_in(-200, 200)
				                                                                      : rint_in(-32768, 32767);
			} while (v == 0);
			if (!t->off_level)
				t->off_level = t->wr.pos;
			hevc_recw_s16(&t->wr, v);
			lev[(ys * 4 + (b >> 2)) * lstride + xs * 4 + (b & 3)] = (int16_t)v;
		}
	}
}

/* a transform tree: TU records, levels and the TU list */
static void gen_tt(wctx *t, int x, int y, int log2, int depth, int blk)
{
	const int intra = t->pred == HEVC_PRED_INTRA;
	int split;

	if (log2 > t->sps.log2_max_tb || (intra && t->part == HEVC_PART_NxN && depth == 0))
		split = 1;
	else if (log2 == t->sps.log2_min_tb)
		split = 0;
	else
		split = rnd() % 100 < 40;
	if (split) {
		const int h = 1 << (log2 - 1);

		for (int i = 0; i < 4; i++)
			gen_tt(t, x + (i & 1) * h, y + (i >> 1) * h, log2 - 1, depth + 1, i);
		return;
	}
	{
		ttu *u = &t->tu[t->ntu++];
		const int chroma = log2 > 2 || blk == 3;
		const int log2c = log2 > 2 ? log2 - 1 : 2;
		unsigned fl;

		u->x = x;
		u->y = y;
		u->log2 = log2;
		u->cbf[0] = rnd() % 3 != 0;
		u->cbf[1] = chroma && rnd() % 2;
		u->cbf[2] = chroma && rnd() % 2;
		for (int c = 0; c < 3; c++)
			u->ts[c] = u->cbf[c] && t->pps.transform_skip && !t->bypass && (c ? log2c : log2) == 2 && rnd() % 3 == 0;
		fl = (unsigned)((log2 - 2) << 6 | u->cbf[0] << 5 | u->cbf[1] << 4 | u->cbf[2] << 3 | u->ts[0] << 2 |
		                u->ts[1] << 1 | u->ts[2]);
		hevc_recw_u8(&t->wr, (unsigned)(((x - t->x_ctb) / 4) << 4 | (y - t->y_ctb) / 4));
		if (log2 == 2 && blk == 0 && !t->off_tu_fl_blk0)
			t->off_tu_fl_blk0 = t->wr.pos;
		if (log2 == 3 && u->cbf[0] && !t->off_tu_fl_8x8)
			t->off_tu_fl_8x8 = t->wr.pos;
		hevc_recw_u8(&t->wr, fl);
		if (u->cbf[0])
			gen_coeffs(t, log2, &t->ly[(y - t->ycu) * 64 + (x - t->xcu)], 64);
		for (int c = 1; c <= 2; c++)
			if (u->cbf[c]) {
				const int xc = ((log2 > 2 ? x : x - 4) - t->xcu) / 2, yc = ((log2 > 2 ? y : y - 4) - t->ycu) / 2;

				gen_coeffs(t, log2c, &t->lc[c - 1][yc * 32 + xc], 32);
			}
	}
}

/* the model of one coding unit's transform units (after its prediction for inter) */
static void model_tus(wctx *t)
{
	const int intra = t->pred == HEVC_PRED_INTRA;
	const int cb = 1 << t->log2cb;

	/* 8.4.1 / 8.4.4.1: all luma blocks of the coding unit, then all Cb, then all Cr */
	for (int i = 0; i < t->ntu; i++) {
		const ttu *u = &t->tu[i];

		if (intra) {
			int mode = t->mode_y[0];

			if (t->part == HEVC_PART_NxN)
				mode = t->mode_y[(u->x - t->xcu >= cb / 2) + 2 * (u->y - t->ycu >= cb / 2)];
			model_intra(t, 0, u->x, u->y, 1 << u->log2, mode);
		}
		if (u->cbf[0])
			model_residual(t, 0, u->x, u->y, 1 << u->log2, u->ts[0], &t->ly[(u->y - t->ycu) * 64 + u->x - t->xcu], 64);
	}
	for (int c = 1; c <= 2; c++)
		for (int i = 0; i < t->ntu; i++) {
			const ttu *u = &t->tu[i];
			const int blk3 = u->log2 == 2 && (u->x & 4) && (u->y & 4);
			int xc, yc, n;

			if (u->log2 == 2 && !blk3)
				continue;
			xc = (u->log2 > 2 ? u->x : u->x - 4) / 2;
			yc = (u->log2 > 2 ? u->y : u->y - 4) / 2;
			n = u->log2 > 2 ? 1 << (u->log2 - 1) : 4;
			if (intra)
				model_intra(t, c, xc, yc, n, t->mode_c);
			if (u->cbf[c])
				model_residual(t, c, xc, yc, n, u->ts[c], &t->lc[c - 1][(yc - t->ycu / 2) * 32 + xc - t->xcu / 2], 32);
		}
}

static void gen_cu(wctx *t, int xa, int ya, int log2)
{
	const hevc_sps *sps = &t->sps;
	const hevc_slice_ent *se = cur_se(t);
	const int s = 1 << log2;
	int pcm = 0, tree;
	unsigned b0;

	t->n_cu++;
	t->xcu = xa;
	t->ycu = ya;
	t->log2cb = log2;
	t->part = HEVC_PART_2Nx2N;
	t->bypass = t->pps.transquant_bypass && rnd() % 3 == 0;
	t->qp = rnd() % 8 == 0 ? (rnd() & 1 ? 0 : 51) : rint_in(0, 51);
	t->pred = se->type == HEVC_SLICE_I ? HEVC_PRED_INTRA : rint_in(0, 2);
	if (t->pred == HEVC_PRED_INTRA) {
		if (sps->pcm && log2 >= sps->log2_min_pcm && log2 <= sps->log2_max_pcm && rnd() % 6 == 0)
			pcm = 1;
		else if (log2 == sps->log2_min_cb && log2 > sps->log2_min_tb && rnd() % 2)
			t->part = HEVC_PART_NxN;
	} else if (t->pred == HEVC_PRED_INTER) {
		int parts[8], np = 0;

		parts[np++] = HEVC_PART_2Nx2N;
		parts[np++] = HEVC_PART_2NxN;
		parts[np++] = HEVC_PART_Nx2N;
		if (log2 == sps->log2_min_cb && log2 > 3)
			parts[np++] = HEVC_PART_NxN;
		if (sps->amp && log2 > sps->log2_min_cb)
			for (int p = HEVC_PART_2NxnU; p <= HEVC_PART_nRx2N; p++)
				parts[np++] = p;
		t->part = parts[rnd() % (unsigned)np];
	}
	tree = t->pred == HEVC_PRED_INTRA ? !pcm : t->pred == HEVC_PRED_INTER ? rnd() % 4 != 0 : 0;
	b0 = (unsigned)(t->pred << 6 | t->part << 3 | t->bypass << 2 | pcm << 1 | tree);
	if (!t->off_cu_b0 && !pcm)
		t->off_cu_b0 = t->wr.pos;
	hevc_recw_u8(&t->wr, b0);
	if (!t->off_cu_b1)
		t->off_cu_b1 = t->wr.pos;
	hevc_recw_u8(&t->wr, (unsigned)(((xa - t->x_ctb) / 8) << 5 | ((ya - t->y_ctb) / 8) << 2 | (log2 - 3)));
	if (!t->off_qp)
		t->off_qp = t->wr.pos;
	hevc_recw_u8(&t->wr, (unsigned)t->qp);
	/* the model's maps and the expected filter info */
	for (int y4 = ya / 4; y4 < (ya + s) / 4; y4++)
		for (int x4 = xa / 4; x4 < (xa + s) / 4; x4++) {
			t->intra4[y4 * (t->w / 4) + x4] = t->pred == HEVC_PRED_INTRA;
			t->fe.qp4[y4 * t->fe.w4 + x4] = (uint8_t)t->qp;
			t->fe.nofilt4[y4 * t->fe.w4 + x4] = (uint8_t)(t->bypass || (pcm && sps->pcm_loop_filter_disabled));
		}
	if (pcm) {
		t->has_pcm = 1;
		for (int c = 0; c < 3; c++) {
			const int n = c ? s / 2 : s, x = c ? xa / 2 : xa, y = c ? ya / 2 : ya;

			for (int j = 0; j < n; j++)
				for (int i = 0; i < n; i++) {
					const uint8_t v = (uint8_t)(rnd() & (0xFF << (8 - (c ? sps->pcm_bit_depth_c : sps->pcm_bit_depth))));

					if (c == 0 && sps->pcm_bit_depth < 8 && !t->off_pcm)
						t->off_pcm = t->wr.pos;
					hevc_recw_u8(&t->wr, v);
					t->exp.plane[c][(y + j) * t->exp.stride[c] + x + i] = v;
				}
		}
		return;
	}
	t->ntu = 0;
	if (t->pred == HEVC_PRED_INTRA) {
		const int n = t->part == HEVC_PART_NxN ? 4 : 1;
		static const int fav[] = { 0, 1, 2, 10, 18, 26, 34, 11, 25, 9, 27 };

		for (int i = 0; i < n; i++) {
			t->mode_y[i] = rnd() % 3 == 0 ? fav[rnd() % 11] : rint_in(0, 34);
			if (!t->off_mode_y)
				t->off_mode_y = t->wr.pos;
			hevc_recw_u8(&t->wr, (unsigned)t->mode_y[i]);
		}
		t->mode_c = rnd() % 3 == 0 ? fav[rnd() % 11] : rint_in(0, 34);
		hevc_recw_u8(&t->wr, (unsigned)t->mode_c);
	} else {
		/* prediction units: write and predict (the model predicts every PU before any residual) */
		const int h = s / 2, q = s / 4;
		int pu[4][4], np = 0;

#define TPU(a, b, c, d) (pu[np][0] = (a), pu[np][1] = (b), pu[np][2] = (c), pu[np][3] = (d), np++)
		switch (t->part) {
		case HEVC_PART_2Nx2N: TPU(0, 0, s, s); break;
		case HEVC_PART_2NxN: TPU(0, 0, s, h); TPU(0, h, s, h); break;
		case HEVC_PART_Nx2N: TPU(0, 0, h, s); TPU(h, 0, h, s); break;
		case HEVC_PART_NxN: TPU(0, 0, h, h); TPU(h, 0, h, h); TPU(0, h, h, h); TPU(h, h, h, h); break;
		case HEVC_PART_2NxnU: TPU(0, 0, s, q); TPU(0, q, s, s - q); break;
		case HEVC_PART_2NxnD: TPU(0, 0, s, s - q); TPU(0, s - q, s, q); break;
		case HEVC_PART_nLx2N: TPU(0, 0, q, s); TPU(q, 0, s - q, s); break;
		default: TPU(0, 0, s - q, s); TPU(s - q, 0, q, s); break;
		}
#undef TPU
		for (int i = 0; i < np; i++) {
			int dir, ri[2] = { 0, 0 };
			int16_t mv[2][2] = { { 0, 0 }, { 0, 0 } };
			const hevc_pic *refs[2] = { NULL, NULL };

			do
				dir = se->type == HEVC_SLICE_B ? rint_in(1, 3) : 1;
			while (dir == 3 && pu[i][2] + pu[i][3] == 12);
			if (!t->off_dir)
				t->off_dir = t->wr.pos;
			hevc_recw_u8(&t->wr, (unsigned)dir);
			for (int l = 0; l < 2; l++)
				if (dir & (1 << l))
					ri[l] = rint_in(0, se->num_ref[l] - 1);
			if (!t->off_refidx)
				t->off_refidx = t->wr.pos;
			hevc_recw_u8(&t->wr, (unsigned)(ri[0] << 4 | ri[1]));
			for (int l = 0; l < 2; l++)
				if (dir & (1 << l)) {
					mv[l][0] = (int16_t)(rnd() % 8 ? rint_in(-80, 80) : rint_in(-32768, 32767));
					mv[l][1] = (int16_t)(rnd() % 8 ? rint_in(-80, 80) : rint_in(-32768, 32767));
					hevc_recw_s16(&t->wr, mv[l][0]);
					hevc_recw_s16(&t->wr, mv[l][1]);
					refs[l] = t->dpb[se->ref_slot[l][ri[l]]];
				}
			hevc_inter_pu(&t->exp, xa + pu[i][0], ya + pu[i][1], pu[i][2], pu[i][3], dir, (const int16_t (*)[2])mv,
			              refs, ri, se);
			t->model_inter_calls++;
		}
	}
	if (tree) {
		const size_t at = t->wr.pos;

		hevc_recw_u16(&t->wr, 0);
		gen_tt(t, xa, ya, log2, 0, 0);
		hevc_recw_put16(&t->wr, at, (unsigned)t->ntu);
		model_tus(t);
	}
}

static void gen_cq(wctx *t, int x, int y, int log2)
{
	const int s = 1 << log2;
	int split;

	if (x >= t->w || y >= t->h)
		return;
	if (x + s > t->w || y + s > t->h)
		split = 1;
	else if (log2 == t->sps.log2_min_cb)
		split = 0;
	else
		split = rnd() % 100 < (log2 == 6 ? 70 : 45);
	if (split) {
		const int h = s / 2;

		gen_cq(t, x, y, log2 - 1);
		gen_cq(t, x + h, y, log2 - 1);
		gen_cq(t, x, y + h, log2 - 1);
		gen_cq(t, x + h, y + h, log2 - 1);
	} else {
		gen_cu(t, x, y, log2);
	}
}

static void gen_ctu(wctx *t, int k)
{
	const hevc_sps *sps = &t->sps;
	const hevc_slice_ent *se;
	size_t at_ncu;
	hevc_sao_ctb *sao = &t->fe.sao[k];

	while (t->slice + 1 < t->ns && (uint32_t)k >= t->se[t->slice + 1].segment_addr)
		t->slice++;
	se = cur_se(t);
	t->ctb = k;
	t->x_ctb = (k % sps->pic_w_ctb) << sps->log2_ctb;
	t->y_ctb = (k / sps->pic_w_ctb) << sps->log2_ctb;
	t->slice_addr[k] = (int32_t)se->slice_addr_rs;
	t->fe.ctb_slice[k] = (int16_t)t->slice;
	hevc_recw_u8(&t->wr, HEVC_REC_CTU);
	hevc_recw_u8(&t->wr, (unsigned)t->slice);
	hevc_recw_u16(&t->wr, (unsigned)k);
	at_ncu = t->wr.pos;
	hevc_recw_u8(&t->wr, 0);
	hevc_recw_u8(&t->wr, 0);
	memset(sao, 0, sizeof(*sao));
	for (int c = 0; c < 3; c++) {
		const int on = c ? se->sao_chroma : se->sao_luma;
		int type = on ? rint_in(0, 2) : 0, param = 0;

		if (c == 2)
			type = sao->type[1];
		if (type == 1)
			param = rint_in(0, 31);
		else if (type == 2)
			param = c == 2 ? sao->eo_class[1] : rint_in(0, 3);
		sao->type[c] = (uint8_t)type;
		if (type == 1)
			sao->band_pos[c] = (uint8_t)param;
		if (type == 2)
			sao->eo_class[c] = (uint8_t)param;
		for (int i = 0; i < 4; i++)
			sao->offset[c][i] = (int8_t)(type == 0 ? 0 : type == 1 ? rint_in(-7, 7) : i < 2 ? rint_in(0, 7) : rint_in(-7, 0));
		hevc_recw_u8(&t->wr, (unsigned)type);
		hevc_recw_u8(&t->wr, (unsigned)param);
		for (int i = 0; i < 4; i++)
			hevc_recw_u8(&t->wr, (unsigned)(uint8_t)sao->offset[c][i]);
	}
	t->n_cu = 0;
	gen_cq(t, t->x_ctb, t->y_ctb, sps->log2_ctb);
	hevc_recw_put8(&t->wr, at_ncu, (unsigned)t->n_cu);
	/* BS map */
	{
		const int s = sps->ctb_size;
		const size_t nbytes = hevc_rec_bs_bytes(sps->log2_ctb);
		uint8_t bs[64];
		int idx = 0;

		memset(bs, 0, sizeof(bs));
		for (int dir = 0; dir < 2; dir++)
			for (int e = 0; e < s / 8; e++)
				for (int j = 0; j < s / 4; j++, idx++) {
					const int x = t->x_ctb + (dir ? 4 * j : 8 * e), y = t->y_ctb + (dir ? 8 * e : 4 * j);
					const int inside = x < t->w && y < t->h;
					const int v = inside && (dir ? y : x) != 0 && !se->deblocking_disabled ? rint_in(0, 2) : 0;

					bs[idx >> 2] |= (uint8_t)(v << (6 - 2 * (idx & 3)));
					if (inside) {
						if (dir)
							t->fe.bs_h[(y / 8) * t->fe.w4 + x / 4] = (uint8_t)v;
						else
							t->fe.bs_v[(y / 4) * t->fe.w8 + x / 8] = (uint8_t)v;
					}
				}
		if (!t->off_bs)
			t->off_bs = t->wr.pos;
		for (size_t i = 0; i < nbytes; i++)
			hevc_recw_u8(&t->wr, bs[i]);
	}
}

/* one random configuration: picture, parameter sets, slices; returns 0 when not usable */
static int setup(wctx *t, int cfg)
{
	hevc_sps *sps = &t->sps;
	hevc_pps *pps = &t->pps;
	hevc_err err = { 0, "" };
	int log2_min_cb;

	memset(t, 0, sizeof(*t));
	sps->log2_ctb = cfg % 3 == 0 ? 4 : cfg % 3 == 1 ? 5 : 6;
	log2_min_cb = rnd() % 4 == 0 && sps->log2_ctb > 4 ? 4 : 3;
	sps->log2_min_cb = log2_min_cb;
	sps->log2_min_tb = rnd() % 5 == 0 ? 3 : 2;
	if (sps->log2_min_tb >= log2_min_cb)
		sps->log2_min_tb = log2_min_cb - 1;
	sps->log2_max_tb = rint_in(sps->log2_min_tb, sps->log2_ctb < 5 ? sps->log2_ctb : 5);
	if (cfg == 7)
		sps->log2_min_tb = 2, sps->log2_max_tb = 2;           /* --max-tu-size 4 */
	{
		const int mcb = 1 << log2_min_cb;

		t->w = mcb * rint_in(1, 200 / mcb);
		t->h = mcb * rint_in(1, 136 / mcb);
		if (cfg < 3)
			t->w = mcb * rint_in(8, 200 / mcb), t->h = mcb * rint_in(5, 136 / mcb);
	}
	sps->pic_w = t->w;
	sps->pic_h = t->h;
	sps->chroma_format_idc = 1;
	sps->bit_depth = sps->bit_depth_c = 8;
	sps->ctb_size = 1 << sps->log2_ctb;
	sps->pic_w_ctb = (t->w + sps->ctb_size - 1) >> sps->log2_ctb;
	sps->pic_h_ctb = (t->h + sps->ctb_size - 1) >> sps->log2_ctb;
	sps->pic_size_ctb = sps->pic_w_ctb * sps->pic_h_ctb;
	sps->min_cb_size = 1 << log2_min_cb;
	sps->amp = rnd() & 1;
	sps->sao = rnd() & 1;
	sps->pcm = rnd() & 1;
	sps->pcm_bit_depth = rint_in(1, 8);
	sps->pcm_bit_depth_c = rint_in(1, 8);
	sps->log2_min_pcm = rint_in(3, sps->log2_ctb < 5 ? sps->log2_ctb : 5);
	sps->log2_max_pcm = rint_in(sps->log2_min_pcm, sps->log2_ctb < 5 ? sps->log2_ctb : 5);
	sps->pcm_loop_filter_disabled = rnd() & 1;
	sps->strong_intra_smoothing = rnd() & 1;
	sps->scaling_list_enabled = rnd() % 3 == 0;
	for (int k = 0; k < 6; k++) {
		for (int i = 0; i < 16; i++)
			sps->scaling.f4[k][i] = (uint8_t)rint_in(1, 255), pps->scaling.f4[k][i] = (uint8_t)rint_in(1, 255);
		for (int i = 0; i < 64; i++)
			sps->scaling.f8[k][i] = (uint8_t)rint_in(1, 255), pps->scaling.f8[k][i] = (uint8_t)rint_in(1, 255);
		for (int i = 0; i < 256; i++)
			sps->scaling.f16[k][i] = (uint8_t)rint_in(1, 255), pps->scaling.f16[k][i] = (uint8_t)rint_in(1, 255);
		for (int i = 0; i < 1024; i++)
			sps->scaling.f32[k][i] = (uint8_t)rint_in(1, 255), pps->scaling.f32[k][i] = (uint8_t)rint_in(1, 255);
	}
	pps->scaling_list_present = sps->scaling_list_enabled && (rnd() & 1);
	pps->constrained_intra_pred = rnd() & 1;
	pps->transform_skip = rnd() & 1;
	pps->transquant_bypass = rnd() % 3 == 0;
	if (hevc_avail_init(&t->av, sps, &err))
		return 0;
	/* slices */
	{
		int k = 0;

		while (k < sps->pic_size_ctb && t->ns < 8) {
			hevc_slice_ent *se = &t->se[t->ns];
			const int len = t->ns == 7 ? sps->pic_size_ctb - k : rint_in(1, sps->pic_size_ctb - k);

			memset(se, 0, sizeof(*se));
			se->type = (uint8_t)(t->ns == 0 && cfg % 2 ? HEVC_SLICE_I : rint_in(0, 2));
			se->sao_luma = (uint8_t)(sps->sao && (rnd() & 1));
			se->sao_chroma = (uint8_t)(sps->sao && (rnd() & 1));
			se->deblocking_disabled = (uint8_t)(rnd() % 5 == 0);
			se->qp = 30;
			se->cb_qp_offset = (int8_t)rint_in(-12, 12);
			se->cr_qp_offset = (int8_t)rint_in(-12, 12);
			se->num_ref[0] = se->type == HEVC_SLICE_I ? 0 : (uint8_t)rint_in(1, 3);
			se->num_ref[1] = se->type == HEVC_SLICE_B ? (uint8_t)rint_in(1, 3) : 0;
			for (int l = 0; l < 2; l++)
				for (int i = 0; i < HEVC_MAX_REFS; i++)
					se->ref_slot[l][i] = (int8_t)(i < se->num_ref[l] ? (i + l) % 2 : -1);
			se->segment_addr = (uint32_t)k;
			/* SliceAddrRs: a new slice, or (dependent segments are not in version 1) its own address */
			se->slice_addr_rs = (uint32_t)k;
			se->num_ctb = (uint32_t)len;
			k += len;
			t->ns++;
		}
	}
	alloc_pic(&t->ref[0], t->w, t->h, 0);
	alloc_pic(&t->ref[1], t->w, t->h, 1);
	alloc_pic(&t->cur, t->w, t->h, 2);
	alloc_pic(&t->exp, t->w, t->h, 2);
	for (int c = 0; c < 3; c++) {
		const size_t n = c ? (size_t)t->w * t->h / 4 : (size_t)t->w * t->h;

		for (size_t i = 0; i < n; i++) {
			t->ref[0].plane[c][i] = (uint8_t)rnd();
			t->ref[1].plane[c][i] = (uint8_t)rnd();
		}
		memset(t->cur.plane[c], 0xA5, n);
		memset(t->exp.plane[c], 0x5A, n);
	}
	t->dpb[0] = &t->ref[0];
	t->dpb[1] = &t->ref[1];
	t->dpb[2] = &t->cur;
	t->slice_addr = malloc(sizeof(int32_t) * (size_t)sps->pic_size_ctb);
	for (int i = 0; i < sps->pic_size_ctb; i++)
		t->slice_addr[i] = -1;
	t->intra4 = calloc((size_t)(t->w / 4) * (t->h / 4), 1);
	t->g.w = t->w;
	t->g.h = t->h;
	t->g.log2_ctb = sps->log2_ctb;
	t->g.log2_min_tb = sps->log2_min_tb;
	t->g.w_ctb = sps->pic_w_ctb;
	t->g.slice_addr = t->slice_addr;
	t->g.intra4 = t->intra4;
	t->g.w4 = t->w / 4;
	t->g.cip = pps->constrained_intra_pred;
	alloc_fi(&t->fe, t->w, t->h, sps->pic_size_ctb);
	alloc_fi(&t->fi, t->w, t->h, sps->pic_size_ctb);
	t->buf = malloc(4u << 20);
	hevc_recw_init(&t->wr, t->buf, (4u << 20) - 16);
	return 1;
}

static void teardown(wctx *t)
{
	free_pic(&t->ref[0]);
	free_pic(&t->ref[1]);
	free_pic(&t->cur);
	free_pic(&t->exp);
	free(t->slice_addr);
	free(t->intra4);
	free_fi(&t->fe);
	free_fi(&t->fi);
	free(t->buf);
	hevc_avail_free(&t->av);
}

static int run_recon(wctx *t, const uint8_t *rec, size_t size, hevc_err *err)
{
	hevc_recon_ctx rc;

	rc.sps = &t->sps;
	rc.pps = &t->pps;
	rc.avail = &t->av;
	rc.slices = t->se;
	rc.nslices = t->ns;
	rc.dpb = t->dpb;
	rc.cur = &t->cur;
	rc.fi = &t->fi;
	err->code = 0;
	err->msg[0] = 0;
	return hevc_recon_picture(&rc, rec, size, err);
}

static int same_bytes(const void *a, const void *b, size_t n, size_t *first)
{
	const uint8_t *x = a, *y = b;

	for (size_t i = 0; i < n; i++)
		if (x[i] != y[i]) {
			*first = i;
			return 0;
		}
	return 1;
}

/* a mutated copy of the records must be refused with HEVC_E_STATE */
static void expect_refused(wctx *t, size_t at, int value, const char *what)
{
	static uint8_t copy[4u << 20];
	hevc_err err;
	int rv;

	if (at >= t->wr.pos)
		return;
	memcpy(copy, t->buf, t->wr.pos);
	copy[at] = (uint8_t)value;
	rv = run_recon(t, copy, t->wr.pos, &err);
	CHECK(rv == HEVC_E_STATE, "%s (byte %zu = 0x%02x): returned %d (%s)", what, at, value & 0xFF, rv, err.msg);
}

static void test_walker(void)
{
	long pictures = 0, bytes_total = 0;

	for (int cfg = 0; cfg < 60; cfg++) {
		static wctx t;
		hevc_err err;
		int rv;
		size_t first;

		if (!setup(&t, cfg)) {
			CHECK(0, "setup %d", cfg);
			continue;
		}
		for (int k = 0; k < t.sps.pic_size_ctb; k++)
			gen_ctu(&t, k);
		CHECK(!t.wr.overflow, "record buffer overflow");
		bytes_total += (long)t.wr.pos;
		inter_calls = 0;
		rv = run_recon(&t, t.buf, t.wr.pos, &err);
		CHECK(rv == 0, "config %d (%dx%d CTB %d): hevc_recon_picture returned %d: %s", cfg, t.w, t.h, t.sps.ctb_size,
		      rv, err.msg);
		CHECK(inter_calls == t.model_inter_calls, "config %d: %ld prediction units, model %ld", cfg, inter_calls,
		      t.model_inter_calls);
		for (int c = 0; c < 3; c++) {
			const size_t n = c ? (size_t)t.w * t.h / 4 : (size_t)t.w * t.h;

			if (!same_bytes(t.cur.plane[c], t.exp.plane[c], n, &first))
				CHECK(0, "config %d (%dx%d CTB %d minTB %d maxTB %d cip %d sl %d/%d): plane %d differs first at "
				      "(%zu,%zu): %d, model %d", cfg, t.w, t.h, t.sps.ctb_size, 1 << t.sps.log2_min_tb,
				      1 << t.sps.log2_max_tb, t.pps.constrained_intra_pred, t.sps.scaling_list_enabled,
				      t.pps.scaling_list_present, c, first % (size_t)t.cur.stride[c], first / (size_t)t.cur.stride[c],
				      t.cur.plane[c][first], t.exp.plane[c][first]);
		}
		CHECK(same_bytes(t.fi.bs_v, t.fe.bs_v, (size_t)t.fe.h4 * t.fe.w8, &first), "config %d: bs_v at %zu", cfg, first);
		CHECK(same_bytes(t.fi.bs_h, t.fe.bs_h, (size_t)t.fe.h8 * t.fe.w4, &first), "config %d: bs_h at %zu", cfg, first);
		CHECK(same_bytes(t.fi.qp4, t.fe.qp4, (size_t)t.fe.h4 * t.fe.w4, &first), "config %d: qp4 at %zu", cfg, first);
		CHECK(same_bytes(t.fi.nofilt4, t.fe.nofilt4, (size_t)t.fe.h4 * t.fe.w4, &first), "config %d: nofilt4 at %zu",
		      cfg, first);
		CHECK(same_bytes(t.fi.ctb_slice, t.fe.ctb_slice, sizeof(int16_t) * (size_t)t.sps.pic_size_ctb, &first),
		      "config %d: ctb_slice", cfg);
		CHECK(same_bytes(t.fi.sao, t.fe.sao, sizeof(hevc_sao_ctb) * (size_t)t.sps.pic_size_ctb, &first),
		      "config %d: sao at byte %zu", cfg, first);
		pictures++;

		/* strictness: malformed records are refused */
		{
			static uint8_t copy[4u << 20];
			const size_t n = t.wr.pos;

			expect_refused(&t, 0, 0xC6, "CTU marker");
			expect_refused(&t, 1, t.ns, "slice index");
			expect_refused(&t, 3, t.buf[3] ^ 1, "ctb_addr_rs");
			expect_refused(&t, 4, 0, "n_cu 0");
			expect_refused(&t, 5, 1, "reserved byte");
			expect_refused(&t, 6, 3, "SAO type 3");
			/* Cr shares SaoTypeIdx with Cb (bytes 12 / 18 of the CTU header) */
			if (t.se[0].sao_chroma && t.sps.sao)
				expect_refused(&t, 18, (t.buf[12] + 1) % 3, "Cr SAO type other than Cb's");
			/* well-formed PCM coding units under an SPS without PCM */
			if (t.has_pcm) {
				t.sps.pcm = 0;
				rv = run_recon(&t, t.buf, n, &err);
				CHECK(rv == HEVC_E_STATE, "PCM coding unit with pcm_enabled_flag 0: %d", rv);
				t.sps.pcm = 1;
			}
			/* pcm_flag on a coding unit that may not be PCM (a transform tree follows, or inter / skip) */
			if (t.off_cu_b0 && ((t.buf[t.off_cu_b0] & 1) || (t.buf[t.off_cu_b0] >> 6) != HEVC_PRED_INTRA))
				expect_refused(&t, t.off_cu_b0, t.buf[t.off_cu_b0] | 2, "pcm_flag where not allowed");
			if (t.off_cu_b1)
				expect_refused(&t, t.off_cu_b1, t.buf[t.off_cu_b1] ^ 0x20, "coding unit x0");
			if (t.off_qp)
				expect_refused(&t, t.off_qp, 52, "QpY 52");
			if (t.off_tu_fl_blk0)
				expect_refused(&t, t.off_tu_fl_blk0, t.buf[t.off_tu_fl_blk0] | 0x10, "chroma cbf in blkIdx 0");
			if (t.off_tu_fl_8x8)
				expect_refused(&t, t.off_tu_fl_8x8, t.buf[t.off_tu_fl_8x8] | 0x04, "transform skip on 8x8");
			if (t.off_nsb)
				expect_refused(&t, t.off_nsb, 0, "no coded sub-block");
			if (t.off_nsb)
				expect_refused(&t, t.off_nsb, 65, "65 coded sub-blocks");
			if (t.off_mode_y)
				expect_refused(&t, t.off_mode_y, 35, "IntraPredModeY 35");
			if (t.off_dir)
				expect_refused(&t, t.off_dir, 0, "inter direction 0");
			if (t.off_refidx)
				expect_refused(&t, t.off_refidx, 0xF0, "refIdxL0 15");
			if (t.off_bs)
				expect_refused(&t, t.off_bs, 0xFF, "BS 3");
			if (t.off_pcm)
				expect_refused(&t, t.off_pcm, t.buf[t.off_pcm] | 1, "PCM sample without its bit depth shift");
			if (t.off_level) {
				memcpy(copy, t.buf, n);
				copy[t.off_level] = 0;
				copy[t.off_level + 1] = 0;
				rv = run_recon(&t, copy, n, &err);
				CHECK(rv == HEVC_E_STATE, "zero level: %d", rv);
			}
			rv = run_recon(&t, t.buf, n - 1, &err);
			CHECK(rv == HEVC_E_STATE, "truncated records: %d", rv);
			memcpy(copy, t.buf, n);
			copy[n] = 0;
			rv = run_recon(&t, copy, n + 1, &err);
			CHECK(rv == HEVC_E_STATE, "trailing byte: %d", rv);
			/* random corruption: refused or decoded, never anything else (and no crash) */
			for (int it = 0; it < 40; it++) {
				memcpy(copy, t.buf, n);
				for (int f = rint_in(1, 4); f > 0; f--)
					copy[rnd() % n] ^= (uint8_t)(1u << rint_in(0, 7));
				rv = run_recon(&t, copy, n, &err);
				CHECK(rv == 0 || rv == HEVC_E_STATE, "corrupted records: %d", rv);
			}
			/* the picture and filter info stay as decoded from the valid records after a rerun */
			rv = run_recon(&t, t.buf, n, &err);
			CHECK(rv == 0 && same_bytes(t.cur.plane[0], t.exp.plane[0], (size_t)t.w * t.h, &first),
			      "rerun after the strictness tests");
		}
		teardown(&t);
	}
	CHECK(pictures == 60, "pictures %ld", pictures);
	printf("walker: %ld pictures, %ld record bytes\n", pictures, bytes_total);
}

int main(void)
{
	test_matrices();
	printf("matrices: %ld checks, %ld failures\n", checks, failures);
	test_transforms();
	printf("transforms: %ld checks, %ld failures\n", checks, failures);
	test_scaling();
	printf("scaling: %ld checks, %ld failures\n", checks, failures);
	test_intra_core();
	printf("intra: %ld checks, %ld failures\n", checks, failures);
	test_intra_neighbours();
	printf("neighbours: %ld checks, %ld failures\n", checks, failures);
	test_walker();
	printf("walker: %ld checks, %ld failures\n", checks, failures);
	if (failures) {
		printf("RECON TESTS FAIL (%ld of %ld checks)\n", failures, checks);
		return 1;
	}
	printf("RECON TESTS PASS (%ld checks)\n", checks);
	return 0;
}
