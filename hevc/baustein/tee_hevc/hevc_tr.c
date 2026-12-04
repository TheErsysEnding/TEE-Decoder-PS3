/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_tr.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: scaling and transformation (8.6.1 - 8.6.4, 8.6.7). See hevc_tr.h.
 *
 * Right shifts of negative values are arithmetic (two's complement, as the spec's ">>" and as clang / gcc / spu-gcc
 * implement it); left shifts of possibly negative values are written as multiplications. */
#include "hevc_tr.h"

/* 8.6.4.2, transMatrix for nTbS = 32 (the spec lists it as transMatrixCol0to15 / transMatrixCol16to31; here one row
   per coefficient j, i.e. one basis function per row, sample i across) */
const int8_t hevc_tr_mat32[32][32] = {
	{ 64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,
	  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64,  64 },
	{ 90,  90,  88,  85,  82,  78,  73,  67,  61,  54,  46,  38,  31,  22,  13,   4,
	  -4, -13, -22, -31, -38, -46, -54, -61, -67, -73, -78, -82, -85, -88, -90, -90 },
	{ 90,  87,  80,  70,  57,  43,  25,   9,  -9, -25, -43, -57, -70, -80, -87, -90,
	 -90, -87, -80, -70, -57, -43, -25,  -9,   9,  25,  43,  57,  70,  80,  87,  90 },
	{ 90,  82,  67,  46,  22,  -4, -31, -54, -73, -85, -90, -88, -78, -61, -38, -13,
	  13,  38,  61,  78,  88,  90,  85,  73,  54,  31,   4, -22, -46, -67, -82, -90 },
	{ 89,  75,  50,  18, -18, -50, -75, -89, -89, -75, -50, -18,  18,  50,  75,  89,
	  89,  75,  50,  18, -18, -50, -75, -89, -89, -75, -50, -18,  18,  50,  75,  89 },
	{ 88,  67,  31, -13, -54, -82, -90, -78, -46,  -4,  38,  73,  90,  85,  61,  22,
	 -22, -61, -85, -90, -73, -38,   4,  46,  78,  90,  82,  54,  13, -31, -67, -88 },
	{ 87,  57,   9, -43, -80, -90, -70, -25,  25,  70,  90,  80,  43,  -9, -57, -87,
	 -87, -57,  -9,  43,  80,  90,  70,  25, -25, -70, -90, -80, -43,   9,  57,  87 },
	{ 85,  46, -13, -67, -90, -73, -22,  38,  82,  88,  54,  -4, -61, -90, -78, -31,
	  31,  78,  90,  61,   4, -54, -88, -82, -38,  22,  73,  90,  67,  13, -46, -85 },
	{ 83,  36, -36, -83, -83, -36,  36,  83,  83,  36, -36, -83, -83, -36,  36,  83,
	  83,  36, -36, -83, -83, -36,  36,  83,  83,  36, -36, -83, -83, -36,  36,  83 },
	{ 82,  22, -54, -90, -61,  13,  78,  85,  31, -46, -90, -67,   4,  73,  88,  38,
	 -38, -88, -73,  -4,  67,  90,  46, -31, -85, -78, -13,  61,  90,  54, -22, -82 },
	{ 80,   9, -70, -87, -25,  57,  90,  43, -43, -90, -57,  25,  87,  70,  -9, -80,
	 -80,  -9,  70,  87,  25, -57, -90, -43,  43,  90,  57, -25, -87, -70,   9,  80 },
	{ 78,  -4, -82, -73,  13,  85,  67, -22, -88, -61,  31,  90,  54, -38, -90, -46,
	  46,  90,  38, -54, -90, -31,  61,  88,  22, -67, -85, -13,  73,  82,   4, -78 },
	{ 75, -18, -89, -50,  50,  89,  18, -75, -75,  18,  89,  50, -50, -89, -18,  75,
	  75, -18, -89, -50,  50,  89,  18, -75, -75,  18,  89,  50, -50, -89, -18,  75 },
	{ 73, -31, -90, -22,  78,  67, -38, -90, -13,  82,  61, -46, -88,  -4,  85,  54,
	 -54, -85,   4,  88,  46, -61, -82,  13,  90,  38, -67, -78,  22,  90,  31, -73 },
	{ 70, -43, -87,   9,  90,  25, -80, -57,  57,  80, -25, -90,  -9,  87,  43, -70,
	 -70,  43,  87,  -9, -90, -25,  80,  57, -57, -80,  25,  90,   9, -87, -43,  70 },
	{ 67, -54, -78,  38,  85, -22, -90,   4,  90,  13, -88, -31,  82,  46, -73, -61,
	  61,  73, -46, -82,  31,  88, -13, -90,  -4,  90,  22, -85, -38,  78,  54, -67 },
	{ 64, -64, -64,  64,  64, -64, -64,  64,  64, -64, -64,  64,  64, -64, -64,  64,
	  64, -64, -64,  64,  64, -64, -64,  64,  64, -64, -64,  64,  64, -64, -64,  64 },
	{ 61, -73, -46,  82,  31, -88, -13,  90,  -4, -90,  22,  85, -38, -78,  54,  67,
	 -67, -54,  78,  38, -85, -22,  90,   4, -90,  13,  88, -31, -82,  46,  73, -61 },
	{ 57, -80, -25,  90,  -9, -87,  43,  70, -70, -43,  87,   9, -90,  25,  80, -57,
	 -57,  80,  25, -90,   9,  87, -43, -70,  70,  43, -87,  -9,  90, -25, -80,  57 },
	{ 54, -85,  -4,  88, -46, -61,  82,  13, -90,  38,  67, -78, -22,  90, -31, -73,
	  73,  31, -90,  22,  78, -67, -38,  90, -13, -82,  61,  46, -88,   4,  85, -54 },
	{ 50, -89,  18,  75, -75, -18,  89, -50, -50,  89, -18, -75,  75,  18, -89,  50,
	  50, -89,  18,  75, -75, -18,  89, -50, -50,  89, -18, -75,  75,  18, -89,  50 },
	{ 46, -90,  38,  54, -90,  31,  61, -88,  22,  67, -85,  13,  73, -82,   4,  78,
	 -78,  -4,  82, -73, -13,  85, -67, -22,  88, -61, -31,  90, -54, -38,  90, -46 },
	{ 43, -90,  57,  25, -87,  70,   9, -80,  80,  -9, -70,  87, -25, -57,  90, -43,
	 -43,  90, -57, -25,  87, -70,  -9,  80, -80,   9,  70, -87,  25,  57, -90,  43 },
	{ 38, -88,  73,  -4, -67,  90, -46, -31,  85, -78,  13,  61, -90,  54,  22, -82,
	  82, -22, -54,  90, -61, -13,  78, -85,  31,  46, -90,  67,   4, -73,  88, -38 },
	{ 36, -83,  83, -36, -36,  83, -83,  36,  36, -83,  83, -36, -36,  83, -83,  36,
	  36, -83,  83, -36, -36,  83, -83,  36,  36, -83,  83, -36, -36,  83, -83,  36 },
	{ 31, -78,  90, -61,   4,  54, -88,  82, -38, -22,  73, -90,  67, -13, -46,  85,
	 -85,  46,  13, -67,  90, -73,  22,  38, -82,  88, -54,  -4,  61, -90,  78, -31 },
	{ 25, -70,  90, -80,  43,   9, -57,  87, -87,  57,  -9, -43,  80, -90,  70, -25,
	 -25,  70, -90,  80, -43,  -9,  57, -87,  87, -57,   9,  43, -80,  90, -70,  25 },
	{ 22, -61,  85, -90,  73, -38,  -4,  46, -78,  90, -82,  54, -13, -31,  67, -88,
	  88, -67,  31,  13, -54,  82, -90,  78, -46,   4,  38, -73,  90, -85,  61, -22 },
	{ 18, -50,  75, -89,  89, -75,  50, -18, -18,  50, -75,  89, -89,  75, -50,  18,
	  18, -50,  75, -89,  89, -75,  50, -18, -18,  50, -75,  89, -89,  75, -50,  18 },
	{ 13, -38,  61, -78,  88, -90,  85, -73,  54, -31,   4,  22, -46,  67, -82,  90,
	 -90,  82, -67,  46, -22,  -4,  31, -54,  73, -85,  90, -88,  78, -61,  38, -13 },
	{  9, -25,  43, -57,  70, -80,  87, -90,  90, -87,  80, -70,  57, -43,  25,  -9,
	  -9,  25, -43,  57, -70,  80, -87,  90, -90,  87, -80,  70, -57,  43, -25,   9 },
	{  4, -13,  22, -31,  38, -46,  54, -61,  67, -73,  78, -82,  85, -88,  90, -90,
	  90, -90,  88, -85,  82, -78,  73, -67,  61, -54,  46, -38,  31, -22,  13,  -4 }
};

/* 8.6.4.2, transMatrix for trType 1 */
const int8_t hevc_tr_dst4[4][4] = {
	{ 29,  55,  74,  84 },
	{ 74,  74,   0, -74 },
	{ 84, -29, -74,  55 },
	{ 55, -84,  74, -29 }
};

/* ---- 8.6.1: chroma quantization parameters ------------------------------------------------------------------- */
int hevc_tr_qpc_table(int qpi)
{
	/* Table 8-10, qPi = 30 .. 43 */
	static const uint8_t qpc[14] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37, 37 };

	if (qpi < 30)
		return qpi;
	if (qpi > 43)
		return qpi - 6;
	return qpc[qpi - 30];
}

int hevc_tr_chroma_qp(int qpy, int offset)
{
	const int qp_bd_offset_c = 6 * (HEVC_TR_BITDEPTH - 8);
	int qpi = qpy + offset;

	if (qpi < -qp_bd_offset_c)
		qpi = -qp_bd_offset_c;
	if (qpi > 57)
		qpi = 57;
	return hevc_tr_qpc_table(qpi) + qp_bd_offset_c;
}

/* ---- 8.6.3: scaling process for transform coefficients ------------------------------------------------------- */
const uint8_t *hevc_tr_factors(const hevc_sps *sps, const hevc_pps *pps, int log2n, int cidx, int intra, int ts)
{
	const hevc_scaling *sl;
	const int matrix_id = (intra ? 0 : 3) + cidx;             /* Table 7-4 */

	if (!sps->scaling_list_enabled || (ts && log2n > 2))
		return NULL;
	sl = pps->scaling_list_present ? &pps->scaling : &sps->scaling;
	switch (log2n) {
	case 2:
		return sl->f4[matrix_id];
	case 3:
		return sl->f8[matrix_id];
	case 4:
		return sl->f16[matrix_id];
	default:
		return sl->f32[matrix_id];
	}
}

int hevc_tr_scale(int level, int m, int qp, int log2n)
{
	static const int level_scale[6] = { 40, 45, 51, 57, 64, 72 };
	const int bd_shift = HEVC_TR_BITDEPTH + log2n - 5;
	/* |level * m * levelScale << (qP / 6)| < 2^15 * 2^8 * 2^7 * 2^8: needs 64 bits */
	const int64_t v = ((int64_t)level * m * level_scale[qp % 6] * ((int64_t)1 << (qp / 6)) +
	                   ((int64_t)1 << (bd_shift - 1))) >> bd_shift;

	if (v < HEVC_TR_COEFF_MIN)
		return HEVC_TR_COEFF_MIN;
	if (v > HEVC_TR_COEFF_MAX)
		return HEVC_TR_COEFF_MAX;
	return (int)v;
}

/* ---- 8.6.4.2: transformation process ------------------------------------------------------------------------- */
/* One-dimensional inverse DCT of size n = 1 << log2n: out[i] = sum_j transMatrix[j * 32 / n][i] * in[j * s],
   i = 0 .. n - 1. Even / odd decomposition (partial butterfly): the even inputs form the n / 2 point transform
   (transMatrix[2j * 32 / n][i] = transMatrix[j * 32 / (n / 2)][i]), and the basis functions are symmetric
   (transMatrix[j][n - 1 - i] = (-1)^j transMatrix[j][i] for the n-point matrix), so out[i] = E[i] + O[i] and
   out[n - 1 - i] = E[i] - O[i]. Integer sums, exact. The inputs in[j * s] with j >= nz must be zero (they are
   still read by the 4-point stage, never by the odd sums). */
static void idct_1d(int32_t *out, const int32_t *in, int s, int log2n, int nz)
{
	if (log2n == 2) {
		const int32_t e0 = 64 * in[0] + 64 * in[2 * s], e1 = 64 * in[0] - 64 * in[2 * s];
		const int32_t o0 = 83 * in[s] + 36 * in[3 * s], o1 = 36 * in[s] - 83 * in[3 * s];

		out[0] = e0 + o0;
		out[1] = e1 + o1;
		out[2] = e1 - o1;
		out[3] = e0 - o0;
		return;
	}
	{
		const int n = 1 << log2n, half = n >> 1, step = 32 >> log2n;
		int32_t e[16];

		idct_1d(e, in, 2 * s, log2n - 1, (nz + 1) >> 1);
		for (int i = 0; i < half; i++) {
			int32_t o = 0;

			for (int j = 1; j < nz; j += 2)
				o += hevc_tr_mat32[j * step][i] * in[j * s];
			out[i] = e[i] + o;
			out[n - 1 - i] = e[i] - o;
		}
	}
}

static inline int32_t clip_coeff(int32_t v)
{
	return v < HEVC_TR_COEFF_MIN ? HEVC_TR_COEFF_MIN : v > HEVC_TR_COEFF_MAX ? HEVC_TR_COEFF_MAX : v;
}

void hevc_tr_idct(int16_t *r, const int16_t *d, int log2n, int nzw, int nzh)
{
	const int n = 1 << log2n;
	const int bd_shift = 20 - HEVC_TR_BITDEPTH;               /* 8.6.2 step 3 (version 1) */
	int32_t g[32 * 32];
	int32_t col[32], out[32];

	if (nzw < 1 || nzw > n)
		nzw = n;
	if (nzh < 1 || nzh > n)
		nzh = n;
	/* 1. each column x: e[x][y]; 2. g[x][y] = Clip3(coeffMin, coeffMax, (e[x][y] + 64) >> 7). Columns x >= nzw are
	   zero, so are their e and g. */
	for (int x = 0; x < n; x++) {
		if (x >= nzw) {
			for (int y = 0; y < n; y++)
				g[y * n + x] = 0;
			continue;
		}
		for (int y = 0; y < n; y++)
			col[y] = y < nzh ? d[y * n + x] : 0;
		idct_1d(out, col, 1, log2n, nzh);
		for (int y = 0; y < n; y++)
			g[y * n + x] = clip_coeff((out[y] + 64) >> 7);
	}
	/* 3. each row y: r[x][y]; 8.6.2 step 4: (r + (1 << (bdShift - 1))) >> bdShift. With |g| <= 2^15 the sums stay
	   below 1862 * 2^15 (1862 = the largest column sum of |transMatrix|), so the residual fits 16 bits. */
	for (int y = 0; y < n; y++) {
		idct_1d(out, &g[y * n], 1, log2n, nzw);
		for (int x = 0; x < n; x++)
			r[y * n + x] = (int16_t)((out[x] + (1 << (bd_shift - 1))) >> bd_shift);
	}
}

void hevc_tr_idst4(int16_t *r, const int16_t *d)
{
	const int bd_shift = 20 - HEVC_TR_BITDEPTH;
	int32_t g[16];

	for (int x = 0; x < 4; x++)
		for (int i = 0; i < 4; i++) {
			int32_t e = 0;

			for (int j = 0; j < 4; j++)
				e += hevc_tr_dst4[j][i] * d[j * 4 + x];
			g[i * 4 + x] = clip_coeff((e + 64) >> 7);
		}
	for (int y = 0; y < 4; y++)
		for (int i = 0; i < 4; i++) {
			int32_t v = 0;

			for (int j = 0; j < 4; j++)
				v += hevc_tr_dst4[j][i] * g[y * 4 + j];
			r[y * 4 + i] = (int16_t)((v + (1 << (bd_shift - 1))) >> bd_shift);
		}
}

void hevc_tr_tskip4(int16_t *r, const int16_t *d)
{
	const int bd_shift = 20 - HEVC_TR_BITDEPTH;

	/* r = d << 7 (transform skip, 8.6.2 step 2 of version 1; tsShift = 5 + Log2(nTbS) = 7 in later versions),
	   then step 4 */
	for (int i = 0; i < 16; i++)
		r[i] = (int16_t)((d[i] * 128 + (1 << (bd_shift - 1))) >> bd_shift);
}

/* ---- 8.6.7: picture construction prior to in-loop filtering ------------------------------------------------- */
void hevc_tr_add(uint8_t *dst, int stride, const int16_t *r, int log2n)
{
	const int n = 1 << log2n;
	const int max = (1 << HEVC_TR_BITDEPTH) - 1;

	for (int y = 0; y < n; y++) {
		uint8_t *row = dst + (ptrdiff_t)y * stride;

		for (int x = 0; x < n; x++) {
			const int v = row[x] + r[y * n + x];

			row[x] = (uint8_t)(v < 0 ? 0 : v > max ? max : v);
		}
	}
}
