/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_intra.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - pixel side: intra sample prediction (8.4.4.2). See hevc_intra.h.
 *
 * Right shifts of negative values are arithmetic (two's complement), as the spec's ">>" and as clang / gcc /
 * spu-gcc implement them; "&" of a negative value is taken on its two's complement representation, as in the spec. */
#include "hevc_intra.h"

#include <string.h>

#define BITDEPTH 8                           /* BitDepthY = BitDepthC (version 1) */

/* Table 8-4: intraPredAngle by predModeIntra (0 and 1 unused) */
static const int8_t intra_pred_angle[35] = {
	0, 0,
	32, 26, 21, 17, 13, 9, 5, 2, 0, -2, -5, -9, -13, -17, -21, -26,            /* 2 .. 17 */
	-32, -26, -21, -17, -13, -9, -5, -2, 0, 2, 5, 9, 13, 17, 21, 26, 32         /* 18 .. 34 */
};

/* Table 8-5: invAngle by predModeIntra 11 .. 25 */
static const int16_t inv_angle[15] = {
	-4096, -1638, -910, -630, -482, -390, -315, -256, -315, -390, -482, -630, -910, -1638, -4096
};

static inline int clip1(int v)
{
	return v < 0 ? 0 : v > (1 << BITDEPTH) - 1 ? (1 << BITDEPTH) - 1 : v;
}

static inline int iabs(int v)
{
	return v < 0 ? -v : v;
}

/* availableN of 8.4.4.2.1 for the neighbouring luma location (x_nb, y_nb) of the block at luma (x_cur, y_cur):
   6.4.1, then "CuPredMode != MODE_INTRA and constrained_intra_pred_flag == 1" makes it unavailable. *bad is set
   when 6.4.1 calls the neighbour available but the pixel side has not reconstructed it. */
static int nb_available(const hevc_intra_ctx *c, int x_cur, int y_cur, int x_nb, int y_nb, int *bad)
{
	uint8_t m;

	if (!hevc_avail_zs(c->avail, c->ctb_slice_addr, x_cur, y_cur, x_nb, y_nb))
		return 0;
	m = c->m4[(size_t)(y_nb >> 2) * (size_t)c->w4 + (size_t)(x_nb >> 2)];
	if (!(m & HEVC_M4_DECODED)) {
		*bad = 1;
		return 0;
	}
	if (c->constrained_intra_pred && !(m & HEVC_M4_INTRA))
		return 0;
	return 1;
}

int hevc_intra_neighbours(const hevc_intra_ctx *c, const uint8_t *plane, int stride, int cidx, int x, int y,
                          int log2n, hevc_intra_ref *p)
{
	/* (xNbY, yNbY) = (xNbCmp * SubWidthC, yNbCmp * SubHeightC) for chroma, 4:2:0 */
	const int sub = cidx ? 2 : 1;
	/* every 4x4 luma block lies in one minimum transform block, one CTB and one coding unit (all of them are
	   aligned and at least that large) and wholly inside or outside the picture (whose size is a multiple of
	   MinCbSizeY >= 8), so the marks are constant over the 4 luma or 2 chroma samples of one 4x4 luma block */
	const int unit = 4 / sub;
	const int n2 = 2 << log2n;
	const int x_cur = x * sub, y_cur = y * sub;               /* (xTbY, yTbY) */
	int bad = 0, a;

	/* p[-1][-1] */
	a = nb_available(c, x_cur, y_cur, (x - 1) * sub, (y - 1) * sub, &bad);
	p->avl[0] = p->avt[0] = (uint8_t)a;
	if (a)
		p->left[0] = p->top[0] = plane[(ptrdiff_t)(y - 1) * stride + (x - 1)];
	/* p[-1][y'], y' = 0 .. 2 * nTbS - 1 */
	for (int k = 0; k < n2; k += unit) {
		a = nb_available(c, x_cur, y_cur, (x - 1) * sub, (y + k) * sub, &bad);
		for (int j = 0; j < unit; j++) {
			p->avl[1 + k + j] = (uint8_t)a;
			if (a)
				p->left[1 + k + j] = plane[(ptrdiff_t)(y + k + j) * stride + (x - 1)];
		}
	}
	/* p[x'][-1], x' = 0 .. 2 * nTbS - 1 */
	for (int k = 0; k < n2; k += unit) {
		a = nb_available(c, x_cur, y_cur, (x + k) * sub, (y - 1) * sub, &bad);
		for (int j = 0; j < unit; j++) {
			p->avt[1 + k + j] = (uint8_t)a;
			if (a)
				p->top[1 + k + j] = plane[(ptrdiff_t)(y - 1) * stride + (x + k + j)];
		}
	}
	return bad ? HEVC_E_STATE : HEVC_OK;
}

void hevc_intra_substitute(hevc_intra_ref *p, int log2n)
{
	const int n2 = 2 << log2n;
	int any = 0;

	for (int i = 0; i <= n2; i++)
		any |= p->avl[i] | p->avt[i];
	if (!any) {
		/* no sample available: 1 << (bitDepth - 1) for all of them */
		memset(p->left, 1 << (BITDEPTH - 1), (size_t)n2 + 1);
		memset(p->top, 1 << (BITDEPTH - 1), (size_t)n2 + 1);
		return;
	}
	/* 1. p[-1][2N - 1] unavailable: the first available sample from p[-1][2N - 1] up to p[-1][-1], then from p[0][-1]
	   to p[2N - 1][-1] */
	if (!p->avl[n2]) {
		int v = -1;

		for (int i = n2 - 1; i >= 0 && v < 0; i--)              /* left[i] = p[-1][i - 1]; i = 0: p[-1][-1] */
			if (p->avl[i])
				v = p->left[i];
		for (int i = 1; i <= n2 && v < 0; i++)
			if (p->avt[i])
				v = p->top[i];
		p->left[n2] = (uint8_t)v;
	}
	/* 2. y = 2N - 2 down to -1: an unavailable p[-1][y] takes p[-1][y + 1] */
	for (int i = n2 - 1; i >= 0; i--)
		if (!p->avl[i])
			p->left[i] = p->left[i + 1];
	p->top[0] = p->left[0];
	/* 3. x = 0 .. 2N - 1: an unavailable p[x][-1] takes p[x - 1][-1] */
	for (int i = 1; i <= n2; i++)
		if (!p->avt[i])
			p->top[i] = p->top[i - 1];
}

void hevc_intra_filter(hevc_intra_ref *p, int log2n, int mode, int cidx, int strong_intra_smoothing)
{
	const int n = 1 << log2n, n2 = 2 * n;
	int c;

	/* 8.4.4.2.1: the filtering process is invoked for cIdx 0 (or ChromaArrayType 3, not in version 1) */
	if (cidx != 0)
		return;
	/* filterFlag */
	if (mode == HEVC_INTRA_DC || n == 4)
		return;
	{
		const int dv = iabs(mode - 26), dh = iabs(mode - 10);
		const int min_dist_ver_hor = dv < dh ? dv : dh;
		/* Table 8-3: intraHorVerDistThres[nTbS] */
		const int thres = n == 8 ? 7 : n == 16 ? 1 : 0;

		if (min_dist_ver_hor <= thres)
			return;
	}
	c = p->left[0];                                           /* p[-1][-1] */
	/* biIntFlag: strong intra smoothing (luma 32x32 only), thresholds 1 << (BitDepthY - 5) */
	if (strong_intra_smoothing && cidx == 0 && n == 32 &&
	    iabs(c + p->top[n2] - 2 * p->top[n]) < (1 << (BITDEPTH - 5)) &&
	    iabs(c + p->left[n2] - 2 * p->left[n]) < (1 << (BITDEPTH - 5))) {
		const int l63 = p->left[64], t63 = p->top[64];

		/* pF[-1][-1], pF[-1][63], pF[63][-1] unchanged */
		for (int i = 0; i < 63; i++) {
			p->left[1 + i] = (uint8_t)(((63 - i) * c + (i + 1) * l63 + 32) >> 6);
			p->top[1 + i] = (uint8_t)(((63 - i) * c + (i + 1) * t63 + 32) >> 6);
		}
		return;
	}
	{
		/* [1 2 1] filter of the unfiltered samples; the two ends p[-1][2N - 1], p[2N - 1][-1] unchanged */
		uint8_t l[65], t[65];

		memcpy(l, p->left, (size_t)n2 + 1);
		memcpy(t, p->top, (size_t)n2 + 1);
		p->left[0] = p->top[0] = (uint8_t)((l[1] + 2 * c + t[1] + 2) >> 2);
		for (int i = 1; i < n2; i++) {
			p->left[i] = (uint8_t)((l[i + 1] + 2 * l[i] + l[i - 1] + 2) >> 2);
			p->top[i] = (uint8_t)((t[i + 1] + 2 * t[i] + t[i - 1] + 2) >> 2);
		}
	}
}

/* 8.4.4.2.4 */
static void pred_planar(uint8_t *dst, int stride, const uint8_t *left, const uint8_t *top, int log2n)
{
	const int n = 1 << log2n;

	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++)
			dst[(ptrdiff_t)y * stride + x] = (uint8_t)(((n - 1 - x) * left[y] + (x + 1) * top[n] +
			                                            (n - 1 - y) * top[x] + (y + 1) * left[n] + n) >> (log2n + 1));
}

/* 8.4.4.2.5 */
static void pred_dc(uint8_t *dst, int stride, const uint8_t *left, const uint8_t *top, int log2n, int cidx)
{
	const int n = 1 << log2n;
	int sum = n, dc;

	for (int i = 0; i < n; i++)
		sum += top[i] + left[i];
	dc = sum >> (log2n + 1);
	for (int y = 0; y < n; y++)
		memset(dst + (ptrdiff_t)y * stride, dc, (size_t)n);
	if (cidx == 0 && n < 32) {
		dst[0] = (uint8_t)((left[0] + 2 * dc + top[0] + 2) >> 2);
		for (int x = 1; x < n; x++)
			dst[x] = (uint8_t)((top[x] + 3 * dc + 2) >> 2);
		for (int y = 1; y < n; y++)
			dst[(ptrdiff_t)y * stride] = (uint8_t)((left[y] + 3 * dc + 2) >> 2);
	}
}

/* 8.4.4.2.6 */
static void pred_angular(uint8_t *dst, int stride, const uint8_t *left, const uint8_t *top, int log2n, int mode,
                         int cidx)
{
	const int n = 1 << log2n;
	const int angle = intra_pred_angle[mode];
	/* ref[-nTbS .. 2 * nTbS] */
	uint8_t ref_buf[32 + 1 + 64];
	uint8_t *const ref = ref_buf + 32;
	/* the main reference (top for modes >= 18, left below) and the side one, both indexed from -1 */
	const uint8_t *const main_ref = mode >= 18 ? top : left;
	const uint8_t *const side_ref = mode >= 18 ? left : top;

	for (int k = 0; k <= n; k++)
		ref[k] = main_ref[k - 1];
	if (angle < 0) {
		const int last = (n * angle) >> 5;

		if (last < -1)
			for (int k = last; k <= -1; k++)
				ref[k] = side_ref[-1 + ((k * inv_angle[mode - 11] + 128) >> 8)];
	} else {
		for (int k = n + 1; k <= 2 * n; k++)
			ref[k] = main_ref[k - 1];
	}
	/* modes >= 18: predSamples[x][y] from the row ref by (y + 1) * intraPredAngle; modes < 18: the transposed
	   process (iIdx / iFact from x + 1, ref along y) */
	for (int a = 0; a < n; a++) {
		const int i_idx = ((a + 1) * angle) >> 5;
		const int i_fact = ((a + 1) * angle) & 31;

		for (int b = 0; b < n; b++) {
			const int v = i_fact ? ((32 - i_fact) * ref[b + i_idx + 1] + i_fact * ref[b + i_idx + 2] + 16) >> 5
			                     : ref[b + i_idx + 1];

			if (mode >= 18)
				dst[(ptrdiff_t)a * stride + b] = (uint8_t)v;    /* y = a, x = b */
			else
				dst[(ptrdiff_t)b * stride + a] = (uint8_t)v;    /* x = a, y = b */
		}
	}
	/* boundary filters (disableIntraBoundaryFilter = 0 in version 1) */
	if (cidx == 0 && n < 32) {
		if (mode == HEVC_INTRA_VER)
			for (int y = 0; y < n; y++)
				dst[(ptrdiff_t)y * stride] = (uint8_t)clip1(top[0] + ((left[y] - left[-1]) >> 1));
		else if (mode == HEVC_INTRA_HOR)
			for (int x = 0; x < n; x++)
				dst[x] = (uint8_t)clip1(left[0] + ((top[x] - top[-1]) >> 1));
	}
}

void hevc_intra_predict(uint8_t *dst, int stride, const hevc_intra_ref *p, int log2n, int mode, int cidx)
{
	const uint8_t *const left = p->left + 1;                  /* left[y] = p[-1][y], left[-1] = p[-1][-1] */
	const uint8_t *const top = p->top + 1;                    /* top[x] = p[x][-1], top[-1] = p[-1][-1] */

	if (mode == HEVC_INTRA_PLANAR)
		pred_planar(dst, stride, left, top, log2n);
	else if (mode == HEVC_INTRA_DC)
		pred_dc(dst, stride, left, top, log2n, cidx);
	else
		pred_angular(dst, stride, left, top, log2n, mode, cidx);
}

int hevc_intra_tb(const hevc_intra_ctx *c, uint8_t *plane, int stride, int cidx, int x, int y, int log2n, int mode)
{
	hevc_intra_ref p;
	const int rv = hevc_intra_neighbours(c, plane, stride, cidx, x, y, log2n, &p);

	if (rv)
		return rv;
	hevc_intra_substitute(&p, log2n);
	hevc_intra_filter(&p, log2n, mode, cidx, c->strong_intra_smoothing);
	hevc_intra_predict(plane + (ptrdiff_t)y * stride + x, stride, &p, log2n, mode, cidx);
	return HEVC_OK;
}
